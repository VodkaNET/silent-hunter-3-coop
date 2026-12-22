#pragma once
#include "ui_text.h"
#include "port_save.h"
#include <charconv>
#include <cstdio>
#include <fstream>
#include <map>
#include <stdexcept>

namespace sh3::patrol::cfg {
using Path = std::filesystem::path;
using Fields = std::map<std::string, std::string>;
using Config = std::map<std::string, Fields>;

inline std::string trim(std::string s) {
    s.erase(0, s.find_first_not_of(" \t\r"));
    s.erase(s.find_last_not_of(" \t\r") + 1);
    return s;
}

inline Config parse(const Path& path) {
    std::ifstream input(path);
    Config data;
    Fields* fields = nullptr;
    for (std::string line; std::getline(input, line);) {
        line = trim(line.substr(0, line.find(';')));
        if (line.empty()) continue;
        if (line.front() == '[' && line.back() == ']') {
            fields = &data[line.substr(1, line.size() - 2)];
        } else if (const auto eq = line.find('='); fields && eq != line.npos) {
            (*fields)[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
        }
    }
    return data;
}

inline const std::string& field(const Fields& row, const std::string& key) {
    const auto it = row.find(key);
    if (it == row.end() || it->second.empty()) throw std::runtime_error(l10n::textMissingField() + key);
    return it->second;
}

template<class T = int>
T number(const Fields& row, const std::string& key) {
    const auto& text = field(row, key);
    T value{};
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end) throw std::runtime_error(l10n::textCheckField() + key);
    return value;
}

inline std::string date(const Fields& row, const std::string& prefix, int days = 0) {
    std::string text;
    for (const auto key : {"Year","Month","Day","Hour","Min"}) {
        const auto v = number(row, prefix + key);
        text += (v < 10 ? "0" : "") + std::to_string(v);
    }
    if (!career::validDate(text) || days < 0 || days > 3650) throw std::runtime_error(l10n::textCheckPatrolDate());
    if (!days) return text;
    SYSTEMTIME t{};
    t.wYear = WORD(number(row, prefix+"Year"));
    t.wMonth = WORD(number(row, prefix+"Month"));
    t.wDay = WORD(number(row, prefix+"Day"));
    FILETIME ft{};
    if (!SystemTimeToFileTime(&t, &ft)) throw std::runtime_error(l10n::textCheckDepartureDate());
    ULARGE_INTEGER ticks{};
    ticks.LowPart = ft.dwLowDateTime;
    ticks.HighPart = ft.dwHighDateTime;
    ticks.QuadPart += 864000000000ULL * days;
    ft = {ticks.LowPart, ticks.HighPart};
    if (!FileTimeToSystemTime(&ft, &t)) throw std::runtime_error(l10n::textCheckTimePort());
    char buffer[16]{};
    sprintf_s(buffer, "%04u%02u%02u", unsigned(t.wYear), unsigned(t.wMonth), unsigned(t.wDay));
    return buffer + text.substr(8);
}

inline std::string suffix(int index) { return std::to_string(1000 + index).substr(1); }
} // namespace sh3::patrol::cfg
