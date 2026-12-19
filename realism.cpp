#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "realism.h"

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
    if (mask < 0 || mask >= (1 << options.size())) throw std::runtime_error("Invalid realism settings.");
    std::ifstream input(file, std::ios::binary);
    if (!input) throw std::runtime_error("GameplaySettings.cfg отсутствует. Один раз запусти SH3 и выйди из игры.");
    std::vector<std::string> lines;
    for (std::string line; std::getline(input, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
    }
    if (input.bad()) throw std::runtime_error("Cannot read GameplaySettings.cfg.");
    input.close();

    const auto first = std::find_if(lines.begin(), lines.end(), [](const auto& line) { return trim(line) == "[Current]"; });
    if (first == lines.end()) throw std::runtime_error("В GameplaySettings.cfg отсутствует раздел [Current].");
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
        throw std::system_error(static_cast<int>(error), std::system_category(), "Saving SH3 realism");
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
