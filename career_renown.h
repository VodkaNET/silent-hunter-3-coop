#pragma once

#include <filesystem>

namespace sh3::renown {

constexpr int maxAdd = 1000000;

std::filesystem::path startingBackup(const std::filesystem::path& game);
int addStarting(const std::filesystem::path& game, int amount);
void restoreStarting(const std::filesystem::path& game);

struct PatrolGrant {
    int patrolNumber;
    double before;
    double after;
    std::filesystem::path backup;
};

PatrolGrant addPatrol(const std::filesystem::path& patrolFile, int amount);

} // namespace sh3::renown
