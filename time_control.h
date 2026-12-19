#pragma once

#include <windows.h>
#include "mission_clock.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sh3 {

inline constexpr float normalScale = 1.0f;
inline constexpr float trialScale = 2.0f;
inline constexpr DWORD writeAccess = PROCESS_VM_WRITE | PROCESS_VM_OPERATION;

class Handle {
public:
    explicit Handle(HANDLE value);
    ~Handle();
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const { return value_; }

private:
    HANDLE value_;
};

struct ScaleFields {
    float appliedScale;
    float selectedScale;
    float previousLimit;
    float scaleLimit;
};

class TimeClient {
public:
    TimeClient(DWORD id, DWORD extraAccess, bool captureClock);

    bool exited() const;
    bool readScale(ScaleFields& fields) const;
    std::string readMissionTime(bool allowSearch = true) const;

    const DWORD pid;

private:
    bool writeSelectedScale(float scale) const;
    friend bool restoreNormalScale(const TimeClient&);
    friend class ScaleOverride;

    Handle process_;
    std::uintptr_t manager_;
    std::optional<MissionClock> clock_;
};

class WriteSlot {
public:
    explicit WriteSlot(DWORD pid);
    ~WriteSlot();

private:
    Handle mutex_;
};

class ScaleOverride {
public:
    explicit ScaleOverride(const TimeClient& client) : client_(client) {}
    ~ScaleOverride();
    ScaleOverride(const ScaleOverride&) = delete;
    ScaleOverride& operator=(const ScaleOverride&) = delete;

    void apply();
    bool restore();

private:
    const TimeClient& client_;
    bool armed_ = false;
};

std::vector<DWORD> gameProcesses();
void requireGame(DWORD pid, const std::vector<DWORD>& ids);
bool restoreNormalScale(const TimeClient& client);
void requireStableNormal(const TimeClient& client, ScaleFields& fields);

} // namespace sh3
