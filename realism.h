#pragma once

#include "ui_text.h"
#include <array>
#include <filesystem>
#include <optional>
#include <memory>
#include <string>

namespace sh3::realism {

struct Option {
    const char* key;
    l10n::Text label;
};

inline constexpr std::array<Option, 17> options{{
    {"LimitedBatteries", l10n::textLimitedBatteries},
    {"LimitedCompressedAir", l10n::textLimitedCompressedAir},
    {"LimitedO2", l10n::textLimitedOxygen},
    {"LimitedFuel", l10n::textLimitedFuel},
    {"RealisticVulnerability", l10n::textRealisticDamage},
    {"RealisticRepairTime", l10n::textRealisticRepairTime},
    {"RealisticShipSinkingTime", l10n::textRealisticSinkingTime},
    {"ManualTargetingSystem", l10n::textManualTargeting},
    {"NoMapUpdate", l10n::textNoMapContacts},
    {"RealisticSensors", l10n::textRealisticSensors},
    {"DudTorpedoes", l10n::textDudTorpedoes},
    {"RealisticReload", l10n::textRealisticReloadTime},
    {"NoEventCamera", l10n::textNoEventCamera},
    {"NoExternalView", l10n::textNoExternalCamera},
    {"NoStabilizeView", l10n::textNoViewStabilization},
    {"NoNoiseMeter", l10n::textNoNoiseMeter},
    {"NoWeaponOfficerAssist", l10n::textNoWeaponsOfficerAssistance}
}};

inline constexpr int all = (1 << options.size()) - 1;

// One local SH3 launch. The lobby is read-only until the full fleet matches.
class Match {
public:
    Match(unsigned long pid, int wanted);
    ~Match();
    Match(const Match&) = delete;
    Match& operator=(const Match&) = delete;
    int current() const;
    bool sync(int observed);
    bool restore();
#ifdef SH3_ARMAMENT_TEST
    static void testTable();
#endif
private:
    struct Table;
    std::unique_ptr<Table> table_;
    int wanted_, original_ = -1;
#ifdef SH3_ARMAMENT_TEST
    Match(void* fixture, int wanted);
#endif
};

std::optional<int> read(const std::filesystem::path& file);
void apply(const std::filesystem::path& file, int mask);
std::string selectedClass(const std::filesystem::path& directory, unsigned slot);

} // namespace sh3::realism
