#pragma once

#include <windows.h>
#include "career.h"

#include <array>
#include <atomic>
#include <mutex>
#include <thread>

namespace sh3::patrol {

struct Boat {
    std::string name;
    std::string type;
    std::array<std::string, 19> equipment;
    bool operator==(const Boat& other) const;
};

struct Score {
    int merchantTonnage = 0;
    int warshipTonnage = 0;
    int renownHundredths = 0;

    bool operator==(const Score& other) const;
};

struct Scoreboard {
    Score host, guest;

    bool operator==(const Scoreboard& other) const;
};

bool validScore(const Score& score);

struct Exchange {
    std::string id;
    int revision = 1;
    std::string date;
    std::string grid;
    bool installed = false;
    bool armed = false;
    Boat boat;
    std::string returnDate;
    std::optional<Scoreboard> scores;
};

Boat readBoat(const std::filesystem::path& path);
bool samePatrol(const Exchange& first, const Exchange& second);
void recordReturn(const std::filesystem::path& directory, const Exchange& patrol);
void recordScores(const std::filesystem::path& directory, const Exchange& patrol);
std::string encode(const Exchange& exchange);
std::optional<Exchange> decode(std::string_view text);
std::string applyBoat(std::string_view generated, const Boat& boat, std::string_view date,
                      std::string_view grid);

enum class State { idle, waiting, applied, finished, failed };
struct Status {
    State state = State::idle;
    std::string detail;
    std::filesystem::path journal;
};

class Startup {
public:
    ~Startup();
    void arm(DWORD pid, const std::filesystem::path& config, const std::filesystem::path& log,
             const Exchange& host, const Boat& guest, bool guestSide);
    bool followHost(DWORD pid, const std::filesystem::path& config, const std::filesystem::path& log,
                    const std::optional<Exchange>& host, const std::optional<Boat>& guest);
    void observePeer(const std::optional<Exchange>& peer);
    bool armedFor(const Exchange& mission) const;
    bool appliedFor(const Exchange& mission) const;
    bool peerReady() const { return peerReady_; }
    void cancel();
    Status status() const;

private:
    void publish(State state, std::string detail);

    mutable std::mutex mutex_;
    Status status_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> applied_{false};
    std::atomic<bool> peerReady_{false};
    std::optional<Exchange> plan_, guestRequest_;
    Boat peerBoat_;
    bool guestSide_ = false;
    std::thread worker_;
};

} // namespace sh3::patrol
