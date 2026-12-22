#pragma once
#include "port_save.h"
#include "combat_log.h"

namespace sh3::patrol {
struct ReturnPlan {
    std::filesystem::path logs, source, game;
    std::string name, grid, start, end, nextDate, nextGrid, boat, replacement;
    int slot = 0, index = 0, seconds = -1;
    Score score;
    combat::Counts counts;
    bool lost = false;
    int badges = 0, crosses = 0, medals = 0, crew = 0;
    double balance = 0;
    std::string receipt;
};
ReturnPlan planReturn(const std::filesystem::path& logs, bool guest, const std::filesystem::path& source,
                      const std::filesystem::path& game, bool legacyLoss = false);
void applyReturn(const ReturnPlan& preview);
} // namespace sh3::patrol
