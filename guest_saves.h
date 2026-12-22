#pragma once

#include "port_save.h"
#include <chrono>

namespace sh3::patrol {

// The guest only publishes a Boat. Save files and personnel stay on this PC.
struct GuestLoadout {
    Boat boat;
    std::filesystem::path source;
    std::optional<PortSave> port;
    career::SavedLoadout loadout;
};

class GuestSaveWatch {
public:
    using Clock = std::chrono::steady_clock;
    using Path = std::filesystem::path;
    void start(const Path& root, const Path& game);
    bool pending() const { return pending_; }
    std::optional<GuestLoadout> poll(const Path& root, const Path& game, bool choosing,
                                     Clock::time_point now);
private:
    using Stamp = std::pair<std::filesystem::file_time_type, std::uintmax_t>;
    struct Snapshot {
        std::array<Stamp, 2> before{}, after{}, sea{};
        Path save;
        bool operator==(const Snapshot& other) const {
            return before == other.before && after == other.after && sea == other.sea && save == other.save;
        }
    };
    using Ports = std::array<std::optional<PortSave>, 2>;
    static Snapshot inspect(const Path& root);
    static Ports latestPorts(const Path& root, const Path& game);
    Snapshot accepted_, observed_;
    Ports ports_;
    Clock::time_point next_{}, stableAt_{};
    bool pending_ = false;
};

} // namespace sh3::patrol
