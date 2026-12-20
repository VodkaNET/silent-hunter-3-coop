#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace sh3::discord {

// Only public, displayable state crosses into the IPC worker.
struct Activity {
    bool underway = false;
    std::string grid;
    size_t players = 1;
    std::int64_t start = 0;
};

class Presence {
public:
    explicit Presence(std::wstring pipePrefix = L"discord-ipc-");
    ~Presence();
    void update(bool enabled, std::uint32_t gamePid, bool missionClock,
                const std::string& grid, size_t players);

private:
    void run(const std::wstring& prefix);

    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false, enabled_ = false;
    Activity activity_;
    std::uint32_t pid_ = 0;
    std::chrono::steady_clock::time_point lastClock_{};
    std::thread worker_;
};

} // namespace sh3::discord
