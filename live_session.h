#pragma once

#include "ui_text.h"
#include "time_control.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <optional>
#include <string>

namespace sh3 {

struct LiveState {
    DWORD pid = 0;
    bool accelerated = false;
    bool recording = false;
    bool canEnable = false;
    int target = 1;
    std::optional<ScaleFields> scale;
    std::string missionTime;
    std::wstring message = l10n::overlayStartSh3OpenMission();
    std::filesystem::path journal;
};

class LiveSession {
public:
    explicit LiveSession(std::filesystem::path journalDirectory, bool guest = false);

    const LiveState& state() const { return state_; }
    void connect(DWORD pid);
    void disconnect();
    void tick();
    void setAcceleration(int scale);
    bool atScale(int scale) const;
    bool scaleAllowed(int scale) const;
    void mark(const std::wstring& text);
    void recordEvent(const char* event, const std::string& detail);
    void reportFailure(const std::string& message);

private:
    void stopAcceleration();
    void sample(bool allowClockSearch = true);
    void updateAvailability();
    void record(const char* event, const std::string& detail = {});

    std::filesystem::path directory_;
    const char* role_;
    LiveState state_;
    std::optional<TimeClient> client_;
    std::optional<WriteSlot> writeSlot_;
    std::optional<ScaleOverride> override_;
    std::ofstream journal_;
    std::future<void> faultQuery_;
    std::chrono::steady_clock::time_point started_;
    std::string lastClock_;
    float lastApplied_ = 0, lastSelected_ = 0;
    std::chrono::steady_clock::time_point lastAdvance_{};
    bool appliedLogged_ = false;
    bool awaitingNormal_ = false;
};

} // namespace sh3

