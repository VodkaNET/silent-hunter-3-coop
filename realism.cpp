#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ui_text.h"
#include <windows.h>
#include "realism.h"
#include "time_control.h"
#include <cstring>

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <vector>

namespace sh3::realism {
namespace {

std::string_view trim(std::string_view value) {
    const auto start = value.find_first_not_of(" \t\r");
    if (start == std::string_view::npos) return {};
    return value.substr(start, value.find_last_not_of(" \t\r") - start + 1);
}

int optionIndex(std::string_view key) {
    const auto found = std::find_if(options.begin(), options.end(),
                                    [key](const auto& option) { return option.key == key; });
    return found == options.end() ? -1 : static_cast<int>(found - options.begin());
}

std::pair<std::string_view, std::string_view> assignment(std::string_view line) {
    const auto end = line.find_first_of(";#");
    line = trim(line.substr(0, end));
    const auto equals = line.find('=');
    return equals == std::string_view::npos ? std::pair<std::string_view, std::string_view>{} :
        std::make_pair(trim(line.substr(0, equals)), trim(line.substr(equals + 1)));
}

} // namespace

namespace {
using Flags = std::array<std::uint32_t, options.size()>;

template<class T>
bool fetch(HANDLE game, std::uintptr_t address, T& data) {
    SIZE_T size{};
    return ReadProcessMemory(game, reinterpret_cast<const void*>(address), &data, sizeof(data), &size) &&
           size == sizeof(data);
}

std::uintptr_t settingsAddress(HANDLE game) {
    const auto base = verifiedUtilsBase(game);
    // Utils.dll 1.4 GetGameplaySettings returns the address of 17 DWORDs.
    // The percentage table immediately following them is unrelated.
    const auto address = base + 0xd0a0;
    std::array<unsigned char, 6> getter{};
    Flags keys{};
    MEMORY_BASIC_INFORMATION region{};
    if (!fetch(game, base + 0x13f0, getter) || getter.front() != 0xb8 || getter.back() != 0xc3 ||
        std::memcmp(&address, getter.data() + 1, 4) != 0 || !fetch(game, base + 0xd058, keys) ||
        !VirtualQueryEx(game, reinterpret_cast<void*>(address), &region, sizeof(region)) ||
        region.Type != MEM_IMAGE || region.Protect != PAGE_READWRITE ||
        reinterpret_cast<std::uintptr_t>(region.AllocationBase) != base ||
        address + sizeof(Flags) > reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize)
        throw std::runtime_error(l10n::textUnrecognizedGameplayTable());
    for (size_t i = 0; i < keys.size(); ++i) {
        char key[32]{};
        if (keys[i] < base + 0x9000 || keys[i] > base + 0x9fff ||
            !fetch(game, keys[i], key) || !std::memchr(key, 0, sizeof(key)) ||
            std::strcmp(key, options[i].key) != 0)
            throw std::runtime_error(l10n::textGameplayKeyOrderMismatch());
    }
    return address;
}
} // namespace

struct Match::Table {
    Handle game;
    std::uintptr_t address;
    Table(DWORD pid, bool writable)
        : game(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | (writable ? writeAccess : 0), FALSE, pid)),
          address(settingsAddress(game.get())) {}
#ifdef SH3_ARMAMENT_TEST
    explicit Table(void* fixture)
        : game(OpenProcess(PROCESS_VM_READ | writeAccess, FALSE, GetCurrentProcessId())),
          address(reinterpret_cast<std::uintptr_t>(fixture)) {}
#endif

    int readMask() const {
        Flags flags{};
        if (!fetch(game.get(), address, flags)) return -1;
        int result = 0;
        for (size_t i = 0; i < flags.size(); ++i) {
            if (flags[i] > 1) return -1;
            if (flags[i]) result |= 1 << i;
        }
        return result;
    }

    bool replace(int expected, int desired) {
        if (expected < 0 || desired < 0 || desired > all || readMask() != expected) return false;
        Flags flags{};
        for (size_t i = 0; i < flags.size(); ++i) flags[i] = (desired >> i) & 1;
        SIZE_T size{};
        return WriteProcessMemory(game.get(), reinterpret_cast<void*>(address), &flags, sizeof(flags), &size)
            && size == sizeof(flags) && readMask() == desired;
    }
};

Match::Match(unsigned long pid, int wanted)
    : table_(std::make_unique<Table>(pid, wanted >= 0)), wanted_(wanted) {}
Match::~Match() { restore(); }
int Match::current() const { return table_->readMask(); }

bool Match::sync(int observed) {
    if (observed < 0 || wanted_ < 0) return false;
    if (observed == wanted_) return current() == wanted_;
    if (!table_->replace(observed, wanted_)) return false;
    // If LAN supplied a new preset during load, that is the last local value to restore.
    original_ = observed;
    return true;
}

bool Match::restore() {
    if (original_ < 0) return true;
    if (!table_->replace(wanted_, original_)) return false;
    original_ = -1;
    return true;
}

#ifdef SH3_ARMAMENT_TEST
Match::Match(void* fixture, int wanted) : table_(std::make_unique<Table>(fixture)), wanted_(wanted) {}
void Match::testTable() {
    struct { Flags flags{}; unsigned guard = 0x12345678; } data;
    for (int i : {0, 2, 5, 9, 10}) data.flags[i] = 1;
    const auto original = data.flags;
    auto verify = [](bool ok) { if (!ok) throw std::runtime_error(l10n::textRealismTableInvariant()); };
    {
        Match disabled(&data.flags, -1);
        verify(!disabled.sync(1573) && data.flags == original);
        Match host(&data.flags, 0);
        verify(host.current() == 1573 && !host.sync(1) && host.sync(1573));
        verify(host.current() == 0 && !data.flags.front());
        data.flags = original; // SH3 reloads the LAN preset.
        verify(host.sync(1573) && host.current() == 0);
    }
    verify(data.flags == original);
    {
        Match guest(&data.flags, all);
        verify(guest.sync(1573) && guest.current() == all);
        data.flags[0] = 0;
        verify(!guest.restore() && guest.current() == all - 1);
        data.flags[5] = 2;
        verify(guest.current() == -1 && !guest.sync(-1));
    }
    verify(data.flags[5] == 2 && data.guard == 0x12345678);
}
#endif

std::optional<int> read(const std::filesystem::path& file) {
    std::ifstream input(file);
    int flags = 0, seen = 0;
    bool current = false;
    for (std::string line; std::getline(input, line);) {
        const auto text = trim(line);
        if (!text.empty() && text.front() == '[') {
            if (current) break;
            current = text == "[Current]";
            continue;
        }
        if (!current) continue;
        const auto [key, value] = assignment(text);
        const int index = optionIndex(key);
        if (index < 0) continue;
        if (value != "true" && value != "false") return {};
        const int bit = 1 << index;
        seen |= bit;
        if (value == "true") flags |= bit;
        else flags &= ~bit;
    }
    return seen == (1 << options.size()) - 1 ? std::optional<int>{flags} : std::nullopt;
}

void apply(const std::filesystem::path& file, int mask) {
    if (mask < 0 || mask >= (1 << options.size())) throw std::runtime_error(l10n::textInvalidRealismSettings());
    std::ifstream input(file, std::ios::binary);
    if (!input) throw std::runtime_error(l10n::textGameplaysettingsCfgMissingStartSh3Once());
    std::vector<std::string> lines;
    for (std::string line; std::getline(input, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
    }
    if (input.bad()) throw std::runtime_error(l10n::textCannotReadGameplaysettingsCfg());
    input.close();

    const auto first = std::find_if(lines.begin(), lines.end(), [](const auto& line) { return trim(line) == "[Current]"; });
    if (first == lines.end()) throw std::runtime_error(l10n::textMissingCurrentSectionGameplaysettingsCfg());
    auto end = std::find_if(first + 1, lines.end(), [](const auto& line) {
        const auto text = trim(line);
        return !text.empty() && text.front() == '[';
    });
    int seen = 0;
    auto setting = [&](size_t i) { return std::string(options[i].key) + ((mask & (1 << i)) ? "=true" : "=false"); };
    for (auto line = first + 1; line != end; ++line) {
        const auto index = optionIndex(assignment(*line).first);
        if (index < 0) continue;
        seen |= 1 << index;
        *line = setting(static_cast<size_t>(index));
    }
    for (size_t i = 0; i < options.size(); ++i) {
        if (!(seen & (1 << i))) end = lines.insert(end, setting(i)) + 1;
    }

    const auto temporary = std::filesystem::path(file.wstring() + L".coop-" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        for (const auto& line : lines) output << line << "\r\n";
        output.close();
    }
    if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const auto error = GetLastError();
        DeleteFileW(temporary.c_str());
        throw std::system_error(static_cast<int>(error), std::system_category(), l10n::textSavingSh3Realism());
    }
}

std::string selectedClass(const std::filesystem::path& directory, unsigned slot) {
    std::ifstream input(directory / ("PlayerSettings" + std::to_string(slot) + ".cfg"));
    bool current = false;
    for (std::string line; std::getline(input, line);) {
        const auto text = trim(line);
        if (!text.empty() && text.front() == '[') {
            if (current) break;
            current = text == "[PLAYER_SUBMARINE]";
        } else if (current) {
            const auto [key, value] = assignment(text);
            if (key == "ClassName" && value.size() <= 32 && value.rfind("SSType", 0) == 0) {
                return std::string(value);
            }
        }
    }
    return {};
}

} // namespace sh3::realism
