#pragma once

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <string>

class MissionClock {
public:
    MissionClock(HANDLE process, DWORD pid) : process_(process), pid_(pid) {}
    std::string read(bool allowSearch = true) const;

private:
    HANDLE process_;
    DWORD pid_;
    mutable std::uintptr_t controller_ = 0;
    mutable std::uintptr_t vtable_ = 0;
    mutable std::chrono::steady_clock::time_point nextSearch_{};
};

