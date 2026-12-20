#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <evntcons.h>
#include <evntrace.h>
#include <tdh.h>
#include <tlhelp32.h>

#include <array>
#include <climits>
#include <cstddef>
#include <memory>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

constexpr GUID fileProvider = {0xedd08927, 0x9cc4, 0x4e65, {0xb9,0x70,0xc2,0x56,0x0f,0xb5,0xc2,0x89}};
constexpr ULONG64 fileKeywords = 0x3f0; // File name, file I/O, completion, create, read, and write.

struct Module {
    std::wstring name;
    ULONG64 base;
    DWORD size;
};

struct PendingRead {
    std::wstring name;
    LONGLONG time;
};

struct TraceState {
    DWORD pid;
    std::vector<Module> modules;
    bool career;
    std::unordered_map<ULONG64, std::wstring> targetFiles;
    std::unordered_map<ULONG64, PendingRead> reads;
    LONGLONG first = 0;
    ULONG matchingEvents = 0;
    bool callbackFailed = false;
};

struct TraceProperties {
    EVENT_TRACE_PROPERTIES props{};
    wchar_t name[128]{};
};

void check(ULONG result, const char* action) {
    if (result != ERROR_SUCCESS) {
        throw std::runtime_error(std::string(action) + " failed with Win32 status " + std::to_string(result));
    }
}

std::vector<Module> modulesFor(DWORD pid) {
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot == INVALID_HANDLE_VALUE) check(GetLastError(), "Module snapshot");
    MODULEENTRY32W module{};
    module.dwSize = sizeof(module);
    std::vector<Module> modules;
    if (Module32FirstW(snapshot, &module)) {
        do {
            modules.push_back({module.szModule, reinterpret_cast<ULONG_PTR>(module.modBaseAddr), module.modBaseSize});
        } while (Module32NextW(snapshot, &module));
    }
    CloseHandle(snapshot);
    return modules;
}

std::vector<BYTE> property(EVENT_RECORD& event, const wchar_t* name) {
    PROPERTY_DATA_DESCRIPTOR descriptor{};
    descriptor.PropertyName = reinterpret_cast<ULONG_PTR>(name);
    descriptor.ArrayIndex = ULONG_MAX;
    ULONG size = 0;
    if (TdhGetPropertySize(&event, 0, nullptr, 1, &descriptor, &size) != ERROR_SUCCESS ||
        size == 0 || size > 65536) return {};
    std::vector<BYTE> value(size);
    if (TdhGetProperty(&event, 0, nullptr, 1, &descriptor, size, value.data()) != ERROR_SUCCESS) return {};
    return value;
}

ULONG64 number(EVENT_RECORD& event, const wchar_t* name) {
    const auto bytes = property(event, name);
    ULONG64 value = 0;
    if (bytes.size() == sizeof(ULONG) || bytes.size() == sizeof(ULONG64)) {
        std::memcpy(&value, bytes.data(), bytes.size());
    }
    return value;
}

std::wstring path(EVENT_RECORD& event) {
    const auto bytes = property(event, L"FileName");
    std::wstring result(bytes.size() / sizeof(wchar_t), L'\0');
    if (!result.empty()) std::memcpy(result.data(), bytes.data(), result.size() * sizeof(wchar_t));
    if (const auto zero = result.find(L'\0'); zero != result.npos) result.resize(zero);
    return result;
}

std::wstring targetName(EVENT_RECORD& event, bool career) {
    const auto fullPath = path(event);
    const auto separator = fullPath.find_last_of(L"\\/");
    if (separator == fullPath.npos) return {};
    auto lower = fullPath;
    CharLowerBuffW(lower.data(), static_cast<DWORD>(lower.size()));
    const auto submarine = lower.find(L"\\data\\submarine\\");
    if (submarine != lower.npos) return fullPath.substr(submarine + 6);
    const auto base = fullPath.substr(separator + 1);
    const auto filename = std::wstring_view(lower).substr(separator + 1);
    if (career) {
        const auto extensionOffset = filename.find_last_of(L'.');
        const auto extension = extensionOffset == filename.npos ? std::wstring_view{} : filename.substr(extensionOffset);
        const bool config = lower.find(L"\\data\\cfg\\") != lower.npos;
        const bool savedCareer = lower.find(L"\\data\\cfg\\careers\\") != lower.npos;
        if (savedCareer && (extension == L".cfg" || extension == L".psc" || extension == L".clg" ||
                            extension == L".crp" || extension == L".isf" || extension == L".sav")) return base;
        if (config && (filename == L"basic.cfg" || filename == L"save.tmp" || filename == L"replay.tmp" ||
                       (filename.rfind(L"crew_config_", 0) == 0 && extension == L".cfg"))) return base;
        if (lower.find(L"\\data\\multimissions\\") != lower.npos && extension == L".mis") return base;
        if (filename == L"game.log" || extension == L".rep") return base;
    }
    if (_wcsicmp(base.c_str(), L"PlayerSettings.cfg") == 0) return L"PlayerSettings.cfg";
    constexpr wchar_t pattern[] = L"PlayerSettings0.cfg";
    constexpr size_t numberIndex = 14;
    if (base.size() != std::size(pattern) - 1 || base[numberIndex] < L'0' || base[numberIndex] > L'7') return {};
    auto normal = base;
    normal[numberIndex] = L'0';
    return _wcsicmp(normal.c_str(), pattern) == 0 ? base : std::wstring{};
}

void printStack(const TraceState& state, const EVENT_RECORD& event) {
    for (USHORT i = 0; i < event.ExtendedDataCount; ++i) {
        const auto& item = event.ExtendedData[i];
        const size_t width = item.ExtType == EVENT_HEADER_EXT_TYPE_STACK_TRACE64 ? 8 :
                             item.ExtType == EVENT_HEADER_EXT_TYPE_STACK_TRACE32 ? 4 : 0;
        if (!width || item.DataSize < 8) continue;
        const auto* data = reinterpret_cast<const BYTE*>(static_cast<ULONG_PTR>(item.DataPtr));
        for (size_t j = 8; j + width <= item.DataSize; j += width) {
            ULONG64 address = 0;
            std::memcpy(&address, data + j, width);
            for (const auto& module : state.modules) {
                if (address < module.base || address - module.base >= module.size) continue;
                std::wcout << L' ' << module.name << L"+0x" << std::hex << (address - module.base) << std::dec;
                break;
            }
        }
        break;
    }
}

void onFileEvent(TraceState& state, EVENT_RECORD& event) {
    const auto& header = event.EventHeader;
    const auto id = header.EventDescriptor.Id;
    if (id < 12 || (id > 16 && id != 24 && id != 30)) return;
    if (state.first == 0) state.first = header.TimeStamp.QuadPart;
    const auto us = (header.TimeStamp.QuadPart - state.first) / 10;
    if (id == 24) {
        const auto pending = state.reads.find(number(event, L"Irp"));
        if (pending == state.reads.end()) return;
        if (header.TimeStamp.QuadPart - pending->second.time < 10000000) {
            std::wcout << us << L'\t' << header.ThreadId << L"\tread-complete\t" << pending->second.name
                       << L"\tbytes=" << number(event, L"ExtraInformation") << L" status=0x"
                       << std::hex << number(event, L"Status") << std::dec << std::endl;
        }
        state.reads.erase(pending);
        return;
    }
    const auto object = number(event, L"FileObject");
    const wchar_t* action = nullptr;
    if (id == 12 || id == 30) {
        auto file = targetName(event, state.career);
        if (file.empty()) {
            state.targetFiles.erase(object);
            return;
        }
        if (!object) return;
        state.targetFiles[object] = std::move(file);
        action = L"open";
    }
    const auto found = state.targetFiles.find(object);
    if (found == state.targetFiles.end()) return;
    if (!action) {
        constexpr std::array actions{L"cleanup", L"close", L"read", L"write"};
        action = actions[id - 13];
    }
    if (id == 15) state.reads[number(event, L"Irp")] = {found->second, header.TimeStamp.QuadPart};
    std::wcout << us << L'\t' << header.ThreadId << L'\t' << action << L'\t' << found->second;
    if (id == 12 || id == 30) std::wcout << L"\toptions=0x" << std::hex << number(event, L"CreateOptions") << std::dec;
    if (id == 15 || id == 16) std::wcout << L"\tbytes=" << number(event, L"IOSize");
    printStack(state, event);
    std::wcout << std::endl;
    ++state.matchingEvents;
    if (id == 14) state.targetFiles.erase(found);
}

void WINAPI record(PEVENT_RECORD event) noexcept {
    auto& state = *static_cast<TraceState*>(event->UserContext);
    if (state.callbackFailed || event->EventHeader.ProcessId != state.pid ||
        !IsEqualGUID(event->EventHeader.ProviderId, fileProvider)) return;
    try {
        onFileEvent(state, *event);
    } catch (...) {
        state.callbackFailed = true;
    }
}

void trace(DWORD pid, DWORD seconds, bool career) {
    TraceState state{pid, modulesFor(pid), career};
    const auto game = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!game) check(GetLastError(), "Open target");
    const auto gameHandle = std::unique_ptr<void, decltype(&CloseHandle)>(game, &CloseHandle);
    wchar_t image[MAX_PATH]{};
    DWORD length = MAX_PATH;
    if (!QueryFullProcessImageNameW(game, 0, image, &length)) check(GetLastError(), "Read target path");
    if (const auto* name = wcsrchr(image, L'\\'); !name || _wcsicmp(name + 1, L"sh3.exe") != 0) {
        throw std::runtime_error("Expected a Silent Hunter III (sh3.exe) process.");
    }

    auto loggerName = L"SH3ProfileFiles-" + std::to_wstring(GetCurrentProcessId());
    TraceProperties storage{};
    auto& props = storage.props;
    props.Wnode.BufferSize = sizeof(storage);
    props.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    props.Wnode.ClientContext = 2;  // 100 ns units.
    props.LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    props.LoggerNameOffset = offsetof(TraceProperties, name);
    props.FlushTimer = 1;

    TRACEHANDLE session = 0;
    check(StartTraceW(&session, loggerName.c_str(), &props), "StartTrace");
    TRACEHANDLE reader = INVALID_PROCESSTRACE_HANDLE;
    try {
        EVENT_FILTER_DESCRIPTOR filter{};
        filter.Type = EVENT_FILTER_TYPE_PID;
        filter.Ptr = reinterpret_cast<ULONG_PTR>(&pid);
        filter.Size = sizeof(pid);
        ENABLE_TRACE_PARAMETERS enable{};
        enable.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
        enable.EnableProperty = EVENT_ENABLE_PROPERTY_STACK_TRACE;
        enable.EnableFilterDesc = &filter;
        enable.FilterDescCount = 1;
        check(EnableTraceEx2(session, &fileProvider, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION,
                             fileKeywords, 0, 0, &enable), "EnableTraceEx2");
        EVENT_TRACE_LOGFILEW input{};
        input.LoggerName = loggerName.data();
        input.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
        input.EventRecordCallback = record;
        input.Context = &state;
        reader = OpenTraceW(&input);
        if (reader == INVALID_PROCESSTRACE_HANDLE) check(GetLastError(), "OpenTrace");

        ULONG processStatus = ERROR_SUCCESS;
        std::thread consume([&] { processStatus = ProcessTrace(&reader, 1, nullptr, nullptr); });
        std::wcout << L"offset_us\tthread\toperation\tfile\tdetails and module RVAs" << std::endl;
        const auto waitResult = WaitForSingleObject(game, seconds * 1000);
        const auto stopResult = ControlTraceW(session, loggerName.c_str(), &props, EVENT_TRACE_CONTROL_STOP);
        if (stopResult != ERROR_SUCCESS) CloseTrace(reader);
        consume.join();
        if (stopResult == ERROR_SUCCESS) CloseTrace(reader);
        reader = INVALID_PROCESSTRACE_HANDLE;
        check(stopResult, "ControlTrace stop");
        check(processStatus, "ProcessTrace");
        if (waitResult == WAIT_FAILED || state.callbackFailed) throw std::runtime_error("Trace did not complete.");
        std::wcout << L"Matched " << state.matchingEvents << L" file events. Lost events: " << props.EventsLost << std::endl;
    } catch (...) {
        ControlTraceW(session, loggerName.c_str(), &props, EVENT_TRACE_CONTROL_STOP);
        if (reader != INVALID_PROCESSTRACE_HANDLE) CloseTrace(reader);
        throw;
    }
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const bool career = argc == 4 && std::wstring_view(argv[3]) == L"--career";
    if (argc != 3 && !career) {
        std::wcerr << L"Usage: sh3_profile_file_trace PID SECONDS [--career]\n";
        return 2;
    }
    try {
        const auto pid = std::stoul(argv[1]);
        const auto seconds = std::stoul(argv[2]);
        if (pid == 0 || seconds == 0 || seconds > (career ? 900ul : 300ul)) {
            throw std::runtime_error("Invalid PID or duration.");
        }
        trace(pid, seconds, career);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
