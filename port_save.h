#pragma once
#include "native_patrol.h"

namespace sh3::patrol {

struct PortSave {
    std::filesystem::path root;
    int index = 0;
    bool after = false;
    Boat boat;
    career::Manifest mission;
    std::string error;
    // The existing briefing and loadout readers use the patrol folder number.
    std::filesystem::path patrolFolder() const { return root / std::to_string(index) / ""; }
};

std::vector<PortSave> portSaves(const std::filesystem::path& root, const std::filesystem::path& game);
PortSave portDeparture(const std::filesystem::path& root, const std::filesystem::path& game, int index);
} // namespace sh3::patrol
