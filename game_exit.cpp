#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "game_exit.h"
#include <windows.h>
#include <winevt.h>
#include <charconv>
#include <fstream>
#include <vector>

namespace sh3 {
namespace {
struct EventHandle {
    EVT_HANDLE value;
    ~EventHandle() { if (value) EvtClose(value); }
};

std::string field(std::wstring_view xml, std::wstring_view key) {
    const auto at = xml.find(key);
    if (at == xml.npos) return {};
    auto value = xml.substr(at + key.size());
    const auto end = value.find_first_of(L"<'\"\r\n");
    if (end == value.npos || end > 256) return {};
    const int n = static_cast<int>(end);
    std::string result(end * 4, '\0');
    const int used = WideCharToMultiByte(CP_UTF8, 0, value.data(), n, result.data(), n * 4, nullptr, nullptr);
    result.resize(used);
    return result;
}

bool matches(std::string_view text, unsigned long long expected) {
    if (text.empty() || !expected) return false;
    const bool hex = text.substr(0, 2) == "0x";
    unsigned long long value = 0;
    const char* end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data() + (hex ? 2 : 0), end, value, hex ? 16 : 10);
    return parsed.ec == std::errc{} && parsed.ptr == end && value == expected;
}
} // namespace

std::string gameFault(std::wstring_view xml, unsigned long pid, unsigned long long creation) {
    if (_stricmp(field(xml, L"<Data Name='AppName'>").c_str(), "sh3.exe") ||
        !matches(field(xml, L"<Data Name='ProcessId'>"), pid) ||
        !matches(field(xml, L"<Data Name='ProcessCreationTime'>"), creation)) return {};
    return field(xml, L"<TimeCreated SystemTime='") + " event=1000 pid=" + std::to_string(pid) +
        " app=" + field(xml, L"<Data Name='AppVersion'>") +
        " module=" + field(xml, L"<Data Name='ModuleName'>") +
        " version=" + field(xml, L"<Data Name='ModuleVersion'>") +
        " exception=" + field(xml, L"<Data Name='ExceptionCode'>") +
        " offset=" + field(xml, L"<Data Name='FaultingOffset'>");
}

void collectGameFault(std::filesystem::path csv, unsigned long pid, unsigned long long creation,
                      std::string snapshot) {
    std::ofstream out(csv.replace_extension(".exit.log"), std::ios::binary);
    if (!out) return;
    out << "pid=" << pid << ' ' << snapshot << '\n';
    if (!creation) {
        out << "process_creation_time_unavailable\n";
        return;
    }
    EventHandle query{EvtQuery(nullptr, L"Application",
        L"*[System[Provider[@Name='Application Error'] and EventID=1000 and TimeCreated[timediff(@SystemTime)<=300000]]]",
        EvtQueryChannelPath | EvtQueryReverseDirection)};
    if (!query.value) {
        const auto error = GetLastError();
        out << "event_query_error=" << error << '\n';
        return;
    }
    int matched = 0;
    for (int i = 0; i < 64; ++i) {
        EventHandle event{};
        DWORD count = 0, used = 0, properties = 0;
        if (!EvtNext(query.value, 1, &event.value, 3000, 0, &count)) {
            const auto code = GetLastError();
            if (code != ERROR_NO_MORE_ITEMS) out << "event_read_error=" << code << '\n';
            break;
        }
        EvtRender(nullptr, event.value, EvtRenderEventXml, 0, nullptr, &used, &properties);
        if (!used || used > 128 * 1024) continue;
        std::vector<wchar_t> xml(used / sizeof(wchar_t) + 1);
        if (!EvtRender(nullptr, event.value, EvtRenderEventXml, used, xml.data(), &used, &properties)) continue;
        const auto fault = gameFault(xml.data(), pid, creation);
        if (fault.empty()) continue;
        out << fault << '\n';
        ++matched;
    }
    out << "matching_events=" << matched << '\n';
}
} // namespace sh3
