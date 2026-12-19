#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "native_lan_probe.h"
#include "time_control.h"

#include <shlobj.h>
#include <tlhelp32.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

namespace sh3 {
namespace {

using Address = std::uintptr_t;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr DWORD multiplayerTimestamp = 0x42ae99ff;
constexpr DWORD multiplayerImageSize = 0x74000;
constexpr DWORD clientPrimaryTable = 0x4e820;
constexpr DWORD clientStartTable = 0x4e79c;
constexpr DWORD clientRosterTable = 0x4e730;
constexpr DWORD startGameCode = 0x26b0;
constexpr size_t maxPlayers = 8;
constexpr size_t wordsPerSlot = 8;
constexpr size_t countOffset = 0x1cc;
constexpr size_t phaseOffset = 0x398;
constexpr size_t rosterOffset = 0xcc;

template<class T>
bool read(HANDLE process, Address address, T& value) {
    SIZE_T size = 0;
    return ReadProcessMemory(process, reinterpret_cast<const void*>(address), &value, sizeof(value), &size) &&
           size == sizeof(value);
}

std::optional<MODULEENTRY32W> multiplayerModule(DWORD pid) {
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid));
    if (snapshot.get() == INVALID_HANDLE_VALUE) return {};
    MODULEENTRY32W item{};
    item.dwSize = sizeof(item);
    if (!Module32FirstW(snapshot.get(), &item)) return {};
    do {
        if (_wcsicmp(item.szModule, L"Multiplayer.act") == 0) return item;
    } while (Module32NextW(snapshot.get(), &item));
    return {};
}

bool supported(HANDLE process, const MODULEENTRY32W& module) {
    if (module.modBaseSize != multiplayerImageSize) return false;
    const auto base = reinterpret_cast<Address>(module.modBaseAddr);
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS32 pe{};
    Address startEntry = 0;
    return read(process, base, dos) && dos.e_magic == IMAGE_DOS_SIGNATURE && dos.e_lfanew > 0 &&
           static_cast<DWORD>(dos.e_lfanew) <= module.modBaseSize - sizeof(pe) &&
           read(process, base + dos.e_lfanew, pe) && pe.Signature == IMAGE_NT_SIGNATURE &&
           pe.FileHeader.Machine == IMAGE_FILE_MACHINE_I386 &&
           pe.FileHeader.TimeDateStamp == multiplayerTimestamp &&
           pe.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC &&
           pe.OptionalHeader.SizeOfImage == multiplayerImageSize &&
           read(process, base + clientStartTable + 6 * sizeof(Address), startEntry) &&
           startEntry == base + startGameCode;
}

using Slot = std::array<std::uint32_t, wordsPerSlot>;
struct Lobby {
    std::uint32_t phase = 0;
    std::vector<Slot> players;
};

std::optional<Lobby> readLobby(HANDLE process, Address address, Address base) {
    std::array<std::uint32_t, phaseOffset / sizeof(std::uint32_t) + 1> data{};
    if (!read(process, address, data) ||
        data[0] != base + clientPrimaryTable ||
        data[0x1c / sizeof(std::uint32_t)] != base + clientStartTable ||
        data[0x28 / sizeof(std::uint32_t)] != base + clientRosterTable) return {};

    const auto count = data[countOffset / sizeof(std::uint32_t)];
    if (count > maxPlayers) return {};
    Lobby result;
    result.phase = data[phaseOffset / sizeof(std::uint32_t)];
    result.players.resize(count);
    auto source = data.begin() + rosterOffset / sizeof(std::uint32_t);
    for (auto& player : result.players) {
        std::copy_n(source, player.size(), player.begin());
        source += player.size();
    }
    return result;
}

Address findLobby(HANDLE process, Address base) {
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    Address cursor = reinterpret_cast<Address>(system.lpMinimumApplicationAddress);
    const auto maximum = reinterpret_cast<Address>(system.lpMaximumApplicationAddress);
    std::vector<std::uint32_t> block(65536);
    const SIZE_T capacity = block.size() * sizeof(block.front());

    while (cursor < maximum) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQueryEx(process, reinterpret_cast<const void*>(cursor), &region, sizeof(region))) break;
        const auto start = reinterpret_cast<Address>(region.BaseAddress);
        const auto next = start + region.RegionSize;
        if (next <= cursor) break;
        if (region.State == MEM_COMMIT && region.Type == MEM_PRIVATE && region.Protect == PAGE_READWRITE) {
            for (auto at = start; at < next;) {
                const auto length = std::min<SIZE_T>(next - at, capacity);
                SIZE_T size = 0;
                if (ReadProcessMemory(process, reinterpret_cast<const void*>(at), block.data(), length, &size)) {
                    for (SIZE_T i = 0; i < size / sizeof(block.front()); ++i) {
                        if (block[i] != base + clientPrimaryTable) continue;
                        const auto candidate = at + i * sizeof(block.front());
                        if (readLobby(process, candidate, base)) return candidate;
                    }
                }
                at += length;
            }
        }
        cursor = next;
    }
    return 0;
}

std::string describe(const std::optional<Lobby>& lobby) {
    if (!lobby) return R"("clientPresent":false)";
    std::ostringstream line;
    line << R"("clientPresent":true,"phaseCode":)" << lobby->phase << R"(,"slots":[)";
    bool first = true;
    for (const auto& slot : lobby->players) {
        if (!first) line << ',';
        first = false;
        line << R"({"id":)" << (slot[0] & 0xFFFFu)
             << R"(,"startIndex":)" << ((slot[0] >> 16) & 0xFFu)
             << R"(,"rawFields":[)" << slot[5] << ',' << slot[6] << ',' << slot[7] << "]}";
    }
    line << ']';
    return line.str();
}


using ProfileWrites = std::array<std::optional<FILETIME>, maxPlayers + 1>;

std::filesystem::path profileDirectory() {
    wchar_t documents[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, documents))) return {};
    return std::filesystem::path(documents) / L"SH3" / L"data" / L"cfg";
}

// The unnumbered file represents the active local profile. Numbered files can
// survive earlier missions, so tag the initial contents separately from writes.
void observeProfileWrites(const std::filesystem::path& directory, ProfileWrites& previous, bool baseline,
                          long long elapsed) {
    if (directory.empty()) return;
    for (size_t i = 0; i < previous.size(); ++i) {
        const auto suffix = i == 0 ? std::wstring{} : std::to_wstring(i - 1);
        const auto path = directory / (L"PlayerSettings" + suffix + L".cfg");
        WIN32_FILE_ATTRIBUTE_DATA first{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &first)) continue;
        auto& observed = previous[i];
        if (observed && CompareFileTime(&*observed, &first.ftLastWriteTime) == 0) continue;

        wchar_t value[64]{};
        const auto length = GetPrivateProfileStringW(L"PLAYER_SUBMARINE", L"ClassName", L"", value,
                                                     static_cast<DWORD>(std::size(value)), path.c_str());
        std::string boatClass;
        for (auto c : std::wstring_view(value, length)) {
            if ((c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'_') {
                boatClass.push_back(static_cast<char>(c));
            }
        }
        if (boatClass.empty() || boatClass.size() != length || length == std::size(value) - 1) continue;
        WIN32_FILE_ATTRIBUTE_DATA second{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &second) ||
            CompareFileTime(&first.ftLastWriteTime, &second.ftLastWriteTime) != 0) continue;

        std::cout << R"({"elapsedMs":)" << elapsed << R"(,"profileFile":"PlayerSettings)";
        if (i != 0) std::cout << i - 1;
        std::cout << R"(.cfg","initial":)" << (baseline ? "true" : "false")
                  << R"(,"boatClass":")" << boatClass << R"("})" << std::endl;
        observed = second.ftLastWriteTime;
    }
}

} // namespace

int observeNativeLan(DWORD pid, std::chrono::seconds duration) {
    requireGame(pid, gameProcesses());
    Handle process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE, FALSE, pid));
    if (!process.get()) throw std::runtime_error("Could not read the SH3 process.");
    const auto module = multiplayerModule(pid);
    if (!module || !supported(process.get(), *module)) {
        throw std::runtime_error("The supported stock Multiplayer.act module is not loaded.");
    }
    const auto base = reinterpret_cast<Address>(module->modBaseAddr);
    Address address = 0;
    Clock::time_point nextSearch{};
    const auto start = Clock::now();
    std::string previous;
    const auto profiles = profileDirectory();
    ProfileWrites profileWrites{};
    bool firstSample = true;
    while (WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT && Clock::now() - start < duration) {
        const auto now = Clock::now();
        auto lobby = address ? readLobby(process.get(), address, base) : std::nullopt;
        if (!lobby) {
            address = 0;
            if (now >= nextSearch) {
                address = findLobby(process.get(), base);
                nextSearch = Clock::now() + 2s;
            }
            if (address) lobby = readLobby(process.get(), address, base);
        }
        const auto current = describe(lobby);
        const auto time = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
        if (current != previous) {
            std::cout << R"({"elapsedMs":)" << time << ',' << current << '}' << std::endl;
            previous = current;
        }
        observeProfileWrites(profiles, profileWrites, firstSample, time);
        firstSample = false;
        std::this_thread::sleep_until(std::min(start + duration, Clock::now() + 100ms));
    }
    return 0;
}

} // namespace sh3
