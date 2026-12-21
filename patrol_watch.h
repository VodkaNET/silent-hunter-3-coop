#pragma once
#include "native_patrol.h"
#include "time_control.h"

namespace sh3::patrol {

struct Position { double x, y; };
std::int64_t gmtSeconds(const std::string& gmt);

enum class StationEvent { none, entered, exited, completed };

class Watch {
public:
    Progress progress;
    StationEvent sample(const career::Station& area, std::int64_t now, std::optional<Position> point);
private:
    std::int64_t lastTime_ = 0, lastFix_ = 0;
    double clearance_ = 0;
    bool gap_ = false, lastInside_ = false;
};

// Read only. Bind to the host spawn from Unit 1 while the boat is stopped.
class HostTrack {
public:
    HostTrack(DWORD pid, Position departure);
    std::optional<Position> sample(std::int64_t now);
#ifdef SH3_ARMAMENT_TEST
    static void testPositions();
#endif
    size_t count() const { return copies_.size(); }
    const char* status() const { return status_; }
    size_t plausible() const { return plausible_; }
private:
#ifdef SH3_ARMAMENT_TEST
    explicit HostTrack(Position start);
#endif
    struct Copy {
        std::uintptr_t address;
        unsigned stride;
        bool wide, reversed;
        bool confirmed = false;
    };
    Handle game_;
    Position departure_;
    std::vector<Copy> copies_;
    Position anchor_{};
    std::int64_t last_ = 0, lastConfirmed_ = 0;
    const char* status_ = "waiting";
    size_t plausible_ = 0;
    bool acquired_ = false;
};

} // namespace sh3::patrol
