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
    int merchants = 0, warships = 0, planes = 0;

    bool operator==(const Score& other) const;
};

struct Scoreboard {
    Score host, guest;
    std::vector<Score> others{};
    unsigned lostBoats = 0; // bit per departure slot, independent of the order on the SH3 scoreboard
    bool journal = false;
    size_t size() const { return 2 + others.size(); }
    Score& at(size_t i) { return !i ? host : i == 1 ? guest : others.at(i - 2); }
    const Score& at(size_t i) const { return !i ? host : i == 1 ? guest : others.at(i - 2); }
    Score total() const;

    bool operator==(const Scoreboard& other) const;
};

bool validScore(const Score& score);

struct Progress {
    int seconds = -1; // -1 has never entered the patrol area
    bool located = false;
    bool inside = false;
};
enum class EquipmentMode { full, mounts, stock };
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
    career::Orders orders = career::Orders::none;
    Progress progress;
    EquipmentMode equipmentMode = EquipmentMode::full;
    int realism = -1; // -1 leaves LAN in control. Zero disables every restriction.
    std::string combatFrame;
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
    int liveRealism = -1;
    bool realismReleased = false;
};

// Index zero is the host. PlayerSettings.cfg is local, numbered files follow LAN join order.
using Fleet = std::vector<Boat>;
Fleet profilePlan(const Fleet& boats, size_t localSlot);
Fleet missionProfiles(Fleet fleet, EquipmentMode mode);

class Startup {
public:
    ~Startup();
    void arm(DWORD pid, const std::filesystem::path& config, const std::filesystem::path& log,
             const Exchange& host, const Boat& guest, bool guestSide, const Fleet& boats = {}, size_t localSlot = 1,
             const std::string& missionPacket = {});
    bool followHost(DWORD pid, const std::filesystem::path& config, const std::filesystem::path& log,
                    const std::optional<Exchange>& host, const std::optional<Boat>& guest,
                    const Fleet& boats = {}, size_t localSlot = 1,
                    const std::string& missionPacket = {});
    void observePeer(const std::optional<Exchange>& peer);
    bool armedFor(const Exchange& mission) const;
    bool appliedFor(const Exchange& mission) const;
    std::string appliedGrid() const {
        return plan_ && applied_ && status().state == State::applied ? plan_->grid : std::string{};
    }
    bool peerReady() const { return peerReady_; }
    void missionRunning() { running_ = true; }
    void endRealism() { endRealism_ = true; }
    void menuDetected() { if (running_) endRealism(); }
    void cancel();
    Status status() const;

private:
    void publish(State state, std::string detail);

    mutable std::mutex mutex_;
    Status status_;
    std::atomic<bool> running_{false};
    std::atomic<bool> endRealism_{false};
    std::atomic<bool> stop_{false};
    std::atomic<bool> applied_{false};
    std::atomic<bool> peerReady_{false};
    std::optional<Exchange> plan_, guestRequest_;
    Boat peerBoat_;
    bool guestSide_ = false;
    std::thread worker_;
};

} // namespace sh3::patrol
