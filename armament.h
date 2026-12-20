#pragma once
#include "native_patrol.h"
#include <memory>

namespace sh3::patrol {

// Basic.cfg order: conning tower, deck gun, light AA pair, heavy AA trio.
// SH3 distinguishes a mount with no gun (-1) from an absent mount (-100).
using Mounts = std::array<int, 7>;
struct HullPresets {
    unsigned index;
    std::array<int, 10> header;
    std::vector<int> years;
    std::vector<Mounts> stock;
};
struct ArmamentPlan {
    Mounts local;
    std::vector<HullPresets> hulls;
};
ArmamentPlan armamentPlan(const std::filesystem::path& game, const Boat& local);

// Read-only check used by the diagnostics and by the launch guard.
std::string checkArmament(DWORD pid, const Boat& local);
class LobbyArmament {
public:
    LobbyArmament(DWORD pid, const Boat& local, const std::filesystem::path& journal);
    ~LobbyArmament();
    LobbyArmament(const LobbyArmament&) = delete;
    LobbyArmament& operator=(const LobbyArmament&) = delete;
#ifdef SH3_ARMAMENT_TEST
    static void testRestoration(const std::filesystem::path& journal, const Mounts& desired);
#endif
    bool active() const { return bool(state_); }
    void restore() noexcept;
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace sh3::patrol
