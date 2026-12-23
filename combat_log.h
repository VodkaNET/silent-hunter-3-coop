#pragma once
#include "native_patrol.h"
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace sh3::combat {
using Path = std::filesystem::path;

struct Event {
    std::string date, grid, id, label;
    int type = -1, tons = 0, nominal = 0;
    bool air = false, fromFile = false;
    int renown = 0;
};
struct History {
    std::vector<Event> events;
    int merchants = 0, warships = 0, planes = 0;
    int merchantTons = 0, warshipTons = 0;
    void append(Event event);
};

class Catalog {
public:
    explicit Catalog(const Path& game);
    // Interpret only recognized SH3 log messages. Never expose the input buffer.
    std::vector<Event> messages(std::string_view bytes) const;
    std::vector<Event> log(const Path& path) const;
    bool empty() const { return patterns_.empty(); }
private:
    struct Pattern {
        std::string prefix, suffix;
        bool air;
        std::map<std::string, Event> units;
    };
    std::vector<Pattern> patterns_;
};

// A local observation is not a kill credit. Only an unambiguous personal
// scoreboard match may add ship counters to a continuation.
struct Counts {
    int merchant = 0, warship = 0;
    bool operator==(const Counts& c) const { return merchant == c.merchant && warship == c.warship; }
};
Counts confirmed(const Path& file, const patrol::Exchange& result, int slot);

// The departure slot, not the current room position, identifies a sender.
// Guests resend the oldest unacknowledged observation until the host includes
// its sequence in the next cumulative board.
struct Credit {
    Event event;
    size_t owner;
    unsigned observers;
};
class FleetLog {
public:
    void start(size_t size);
    bool accept(size_t slot, const std::string& report, const std::string& start);
    std::string board() const;
    bool receive(const std::string& frame);
    static std::string report(size_t ack, const Event* event, bool finished);
    void assign(size_t index, size_t slot);
    const auto& credits() const { return credits_; }
    const auto& scores() const { return scores_; }
    size_t ack(size_t slot) const { return ack_.at(slot); }
    bool ready() const;
    bool closing = false;
private:
    void update(size_t slot, const Event& event, int sign);
    patrol::Scoreboard scores_;
    std::array<size_t,8> ack_{};
    unsigned finished_ = 0;
    std::vector<Credit> credits_;
};

class Watch {
public:
    Watch(const Path& game, const Path& cfg, const Path& career, const Path& logs,
          DWORD pid, const patrol::Exchange& mission, int slot);
    ~Watch();
    void clock(const std::string& value);
    History history() const;
    void stop() { end_ = true; }
    void finish() { finish_ = true; }
    std::string report(size_t ack) const;
private:
    mutable std::mutex mutex_;
    History history_;
    std::string now_;
    std::atomic<bool> end_{false}, finish_{false}, finished_{false};
    std::thread worker_;
};
} // namespace sh3::combat
