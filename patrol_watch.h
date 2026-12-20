#pragma once
#include "native_patrol.h"
#include "time_control.h"

namespace sh3::patrol {

struct Position { double x, y; };
std::int64_t gmtSeconds(const std::string& gmt);

class Watch {
public:
    Progress progress;
    void sample(const career::Station& area, std::int64_t now, std::optional<Position> point);
private:
    std::int64_t last_ = 0;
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
private:
#ifdef SH3_ARMAMENT_TEST
    explicit HostTrack(Position start);
#endif
    struct Copy {
        std::uintptr_t address;
        unsigned stride;
        bool wide, reversed;
        Position last;
    };
    Handle game_;
    Position departure_;
    std::vector<Copy> copies_;
    std::int64_t last_ = 0;
    bool acquired_ = false;
};

} // namespace sh3::patrol
