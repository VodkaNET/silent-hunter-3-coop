#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "time_control.h"
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <stdexcept>
#include <system_error>

namespace sh3 {

Handle::Handle(HANDLE value) : value_(value) {
    if (value == nullptr || value == INVALID_HANDLE_VALUE) {
        throw std::system_error(GetLastError(), std::system_category(), "Opening handle");
    }
}

Handle::~Handle() { CloseHandle(value_); }

namespace {

template<typename T>
bool readMemory(HANDLE process, std::uintptr_t address, T& value) {
    SIZE_T bytesRead = 0;
    return ReadProcessMemory(process, reinterpret_cast<const void*>(address),
                             &value, sizeof(value), &bytesRead) && bytesRead == sizeof(value);
}

MODULEENTRY32W utilsModule(DWORD pid) {
    constexpr DWORD flags = TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32;
    HANDLE raw = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 5; ++attempt) {
        raw = CreateToolhelp32Snapshot(flags, pid);
        if (raw != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH) {
            break;
        }
    }
    Handle snapshot(raw);
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Module32FirstW(snapshot.get(), &entry)) {
        do {
            if (_wcsicmp(entry.szModule, L"Utils.dll") == 0) {
                return entry;
            }
        } while (Module32NextW(snapshot.get(), &entry));
    }
    throw std::runtime_error("Utils.dll is not visible. Start SH3 and wait for the main menu.");
}

// Verified against the installed x86 Utils.dll. GetTimeComprManager returns
// the static manager, and its update routines read/write the two float fields.
constexpr DWORD utilsTimestamp = 0x42AE9933;
constexpr DWORD utilsImageSize = 0x13000;
constexpr std::uintptr_t managerGetterRva = 0x6430;
constexpr std::uintptr_t managerRva = 0x10D8C;
constexpr std::uintptr_t appliedScaleOffset = 0x04;
constexpr std::uintptr_t selectedScaleOffset = 0x08;
constexpr std::uintptr_t applyScaleRva = 0x6998;
constexpr std::array<std::uint8_t, 12> applyScaleSignature{
    0x8B, 0x4F, 0x10, 0x8B, 0x47, 0x08, 0x8B, 0x57, 0x4C, 0x89, 0x47, 0x04
};
constexpr std::uintptr_t scaleLimitOffset = 0x10;

std::uintptr_t locateManager(HANDLE process, const MODULEENTRY32W& module) {
    const auto base = reinterpret_cast<std::uintptr_t>(module.modBaseAddr);
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS32 pe{};
    std::array<std::uint8_t, 6> getter{};

    if (module.modBaseSize != utilsImageSize ||
        !readMemory(process, base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew < static_cast<LONG>(sizeof(dos)) ||
        static_cast<DWORD>(dos.e_lfanew) > module.modBaseSize - sizeof(pe) ||
        !readMemory(process, base + dos.e_lfanew, pe) ||
        pe.Signature != IMAGE_NT_SIGNATURE || pe.FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        pe.FileHeader.TimeDateStamp != utilsTimestamp ||
        pe.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        pe.OptionalHeader.SizeOfImage != utilsImageSize ||
        !readMemory(process, base + managerGetterRva, getter)) {
        throw std::runtime_error("Unsupported or unreadable Utils.dll build.");
    }

    // x86 MOV EAX, <relocated manager address>; RET.
    std::uint32_t operand = 0;
    std::memcpy(&operand, getter.data() + 1, sizeof(operand));
    if (getter.front() != 0xB8 || getter.back() != 0xC3 || operand != base + managerRva) {
        throw std::runtime_error("Utils.dll time manager does not match the known layout.");
    }
    // The per-frame update copies the selected value at +8 into the applied
    // value at +4. Check the relevant instructions before trusting the layout.
    std::array<std::uint8_t, applyScaleSignature.size()> applyScale{};
    if (!readMemory(process, base + applyScaleRva, applyScale) ||
        applyScale != applyScaleSignature) {
        throw std::runtime_error("Utils.dll time update does not match the known layout.");
    }
    return operand;
}


static_assert(offsetof(ScaleFields, selectedScale) == selectedScaleOffset - appliedScaleOffset);
static_assert(offsetof(ScaleFields, scaleLimit) == scaleLimitOffset - appliedScaleOffset);

} // namespace

std::uintptr_t verifiedUtilsBase(HANDLE process) {
    const auto pid = GetProcessId(process);
    requireGame(pid, gameProcesses());
    const auto module = utilsModule(pid);
    locateManager(process, module);
    return reinterpret_cast<std::uintptr_t>(module.modBaseAddr);
}

TimeClient::TimeClient(DWORD id, DWORD extraAccess, bool captureClock)
    : pid(id),
      process_(OpenProcess(PROCESS_VM_READ | SYNCHRONIZE | extraAccess |
                           (captureClock ? PROCESS_QUERY_INFORMATION : 0), FALSE, id)),
      manager_(locateManager(process_.get(), utilsModule(id))) {
    if (captureClock) {
        clock_.emplace(process_.get(), pid);
    }
}

bool TimeClient::exited() const {
    return WaitForSingleObject(process_.get(), 0) == WAIT_OBJECT_0;
}

std::optional<DWORD> TimeClient::exitCode() const {
    DWORD code{};
    if (!GetExitCodeProcess(process_.get(), &code)) return {};
    return code;
}

ULONGLONG TimeClient::creationTime() const {
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(process_.get(), &creation, &exit, &kernel, &user)) return 0;
    return (static_cast<ULONGLONG>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
}

bool TimeClient::readScale(ScaleFields& fields) const {
    return readMemory(process_.get(), manager_ + appliedScaleOffset, fields) &&
           std::isfinite(fields.selectedScale) && fields.selectedScale >= 0 &&
           std::isfinite(fields.appliedScale) && fields.appliedScale >= 0 &&
           std::isfinite(fields.scaleLimit) && fields.scaleLimit >= 0;
}

bool allowsScale(const ScaleFields& fields, float scale) {
    // Utils.dll copies the evaluated cap here before resetting scaleLimit for the next update.
    return fields.scaleLimit >= scale &&
           (scale <= trialScale || (std::isfinite(fields.previousLimit) && fields.previousLimit >= scale));
}

bool TimeClient::writeSelectedScale(float scale) const {
    SIZE_T written = 0;
    return WriteProcessMemory(process_.get(), reinterpret_cast<void*>(manager_ + selectedScaleOffset),
                              &scale, sizeof(scale), &written) && written == sizeof(scale);
}

std::string TimeClient::readMissionTime(bool allowSearch) const {
    return clock_ ? clock_->read(allowSearch) : std::string{};
}

WriteSlot::WriteSlot(DWORD pid)
    : mutex_(CreateMutexW(nullptr, FALSE,
                         (L"Local\\SH3CoopTimePulse-" + std::to_wstring(pid)).c_str())) {
    const auto result = WaitForSingleObject(mutex_.get(), 0);
    if (result != WAIT_OBJECT_0 && result != WAIT_ABANDONED) {
        throw std::runtime_error("Another time experiment is active, or its lock is unavailable.");
    }
}

WriteSlot::~WriteSlot() { ReleaseMutex(mutex_.get()); }

bool restoreNormalScale(const TimeClient& client, float scale) {
    if (client.exited()) {
        return true;
    }

    float selected = 0;
    if (!readMemory(client.process_.get(), client.manager_ + selectedScaleOffset, selected)) {
        return false;
    }
    const bool owned = selected == scale || (scale > trialScale && selected > normalScale && selected <= scale);
    return !owned || client.writeSelectedScale(normalScale);
}

ScaleOverride::~ScaleOverride() { restore(); }

void ScaleOverride::apply() {
    armed_ = true;
    if (!client_.writeSelectedScale(scale_)) {
        throw std::runtime_error("Could not write the selected time scale.");
    }
}

void ScaleOverride::retarget(float scale) {
    if (!armed_ || !client_.writeSelectedScale(scale)) {
        throw std::runtime_error("Could not change the selected time scale.");
    }
    scale_ = scale;
}

bool ScaleOverride::restore() {
    if (armed_ && !restoreNormalScale(client_, scale_)) {
        return false;
    }
    armed_ = false;
    return true;
}

std::vector<DWORD> gameProcesses() {
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot.get(), &entry)) {
        throw std::system_error(GetLastError(), std::system_category(), "Listing processes");
    }

    std::vector<DWORD> ids;
    do {
        if (_wcsicmp(entry.szExeFile, L"sh3.exe") == 0) {
            ids.push_back(entry.th32ProcessID);
        }
    } while (Process32NextW(snapshot.get(), &entry));
    return ids;
}

void requireStableNormal(const TimeClient& client, ScaleFields& fields, float scale) {
    requireStableScale(client, fields, normalScale, scale);
}

void requireStableScale(const TimeClient& client, ScaleFields& fields, float current, float target) {
    if (!client.readScale(fields) || fields.selectedScale != current ||
        fields.appliedScale != current || !allowsScale(fields, target)) {
        throw std::runtime_error("The game has not stabilized or does not allow the requested scale.");
    }
}

void requireGame(DWORD pid, const std::vector<DWORD>& ids) {
    if (std::find(ids.begin(), ids.end(), pid) == ids.end()) {
        throw std::runtime_error("Each PID must belong to a visible sh3.exe.");
    }
}

} // namespace sh3
