#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mission_clock.h"
#include <tlhelp32.h>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace {

using Address = std::uintptr_t;

// EnvSim.act's environment controller supplies the GMT date printed by the
// engine. The consecutive timestamp fields include seconds at offset 0x60.
constexpr DWORD envSimSize = 0x24000;
constexpr DWORD envSimTimestamp = 0x42AE9A52;
constexpr Address vtableRva = 0x18650;
constexpr Address firstVirtualMethodRva = 0xB7F0;
constexpr Address calendarOffset = 0x4C;

struct DateTime {
    std::uint32_t year;
    std::uint32_t month;
    std::uint32_t day;
    std::uint32_t hour;
    std::uint32_t minute;
    std::uint32_t second;
};

static_assert(sizeof(DateTime) == 6 * sizeof(std::uint32_t));

template<class T>
bool readMemory(HANDLE process, Address address, T& data) {
    SIZE_T size = 0;
    return ReadProcessMemory(process, reinterpret_cast<const void*>(address),
                             &data, sizeof(data), &size) && size == sizeof(data);
}

Address findEnvBase(DWORD pid) {
    HANDLE snapshot = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 5; ++attempt) {
        snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snapshot != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH) {
            break;
        }
    }
    if (snapshot == INVALID_HANDLE_VALUE) {
        return 0;
    }

    Address base = 0;
    MODULEENTRY32W module{};
    module.dwSize = sizeof(module);
    if (Module32FirstW(snapshot, &module)) {
        do {
            if (_wcsicmp(module.szModule, L"EnvSim.act") == 0 && module.modBaseSize == envSimSize) {
                base = reinterpret_cast<Address>(module.modBaseAddr);
                break;
            }
        } while (Module32NextW(snapshot, &module));
    }
    CloseHandle(snapshot);
    return base;
}

Address verifiedVtable(HANDLE process, DWORD pid) {
    const auto base = findEnvBase(pid);
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS32 pe{};
    Address firstMethod = 0;
    if (!base || !readMemory(process, base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew < static_cast<LONG>(sizeof(dos)) ||
        static_cast<DWORD>(dos.e_lfanew) > envSimSize - sizeof(pe) ||
        !readMemory(process, base + dos.e_lfanew, pe) || pe.Signature != IMAGE_NT_SIGNATURE ||
        pe.FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        pe.FileHeader.TimeDateStamp != envSimTimestamp ||
        pe.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        pe.OptionalHeader.SizeOfImage != envSimSize ||
        !readMemory(process, base + vtableRva, firstMethod) ||
        firstMethod != base + firstVirtualMethodRva) {
        return 0;
    }
    return base + vtableRva;
}

bool readCalendar(HANDLE process, Address controller, Address expectedVtable, DateTime& date) {
    Address actualVtable = 0;
    if (!controller || !readMemory(process, controller, actualVtable) ||
        actualVtable != expectedVtable || !readMemory(process, controller + calendarOffset, date) ||
        date.year < 1900 || date.year > 1999 || date.month < 1 || date.month > 12 ||
        date.day < 1 || date.day > 31 || date.hour > 23 || date.minute > 59 || date.second > 59) {
        return false;
    }

    SYSTEMTIME time{};
    time.wYear = static_cast<WORD>(date.year);
    time.wMonth = static_cast<WORD>(date.month);
    time.wDay = static_cast<WORD>(date.day);
    time.wHour = static_cast<WORD>(date.hour);
    time.wMinute = static_cast<WORD>(date.minute);
    time.wSecond = static_cast<WORD>(date.second);
    FILETIME verified{};
    return SystemTimeToFileTime(&time, &verified) != FALSE;
}

Address findController(HANDLE process, Address vtable) {
    Address candidate = 0;
    std::vector<Address> words(0x40000 / sizeof(Address));
    MEMORY_BASIC_INFORMATION region{};
    for (Address cursor = 0; VirtualQueryEx(process, reinterpret_cast<const void*>(cursor),
                                           &region, sizeof(region));) {
        const auto start = reinterpret_cast<Address>(region.BaseAddress);
        const auto end = start + region.RegionSize;
        if (end <= cursor) {
            break;
        }
        cursor = end;
        const DWORD protection = region.Protect & 0xFF;
        if (region.State != MEM_COMMIT || region.Type != MEM_PRIVATE ||
            (region.Protect & PAGE_GUARD) != 0 ||
            (protection != PAGE_READWRITE && protection != PAGE_EXECUTE_READWRITE)) {
            continue;
        }

        for (auto address = start; address < end;) {
            const auto length = std::min<Address>(end - address, words.size() * sizeof(Address));
            SIZE_T read = 0;
            if (ReadProcessMemory(process, reinterpret_cast<const void*>(address),
                                  words.data(), length, &read)) {
                for (std::size_t offset = 0; offset < read / sizeof(Address); ++offset) {
                    if (words[offset] != vtable) {
                        continue;
                    }
                    const auto match = address + offset * sizeof(Address);
                    DateTime date{};
                    if (readCalendar(process, match, vtable, date)) {
                        if (candidate) {
                            return 0;
                        }
                        candidate = match;
                    }
                }
            }
            address += length;
        }
    }
    return candidate;
}

} // namespace

std::string MissionClock::read(bool allowSearch) const {
    DateTime date{};
    if (!readCalendar(process_, controller_, vtable_, date)) {
        using namespace std::chrono_literals;
        const auto now = std::chrono::steady_clock::now();
        if (!allowSearch || now < nextSearch_) {
            return {};
        }
        nextSearch_ = now + 2s;
        vtable_ = verifiedVtable(process_, pid_);
        controller_ = vtable_ ? findController(process_, vtable_) : 0;
        if (!readCalendar(process_, controller_, vtable_, date)) {
            return {};
        }
    }

    char buffer[21]{};
    std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02uT%02u:%02u:%02uZ",
                  date.year, date.month, date.day, date.hour, date.minute, date.second);
    return buffer;
}

