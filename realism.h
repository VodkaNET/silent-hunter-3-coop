#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <memory>
#include <string>

namespace sh3::realism {

struct Option {
    const char* key;
    const char* label;
};

inline constexpr std::array<Option, 17> options{{
    {"LimitedBatteries", "Расход батарей"},
    {"LimitedCompressedAir", "Расход сжатого воздуха"},
    {"LimitedO2", "Расход кислорода"},
    {"LimitedFuel", "Расход топлива"},
    {"RealisticVulnerability", "Реалистичные повреждения"},
    {"RealisticRepairTime", "Реалистичное время ремонта"},
    {"RealisticShipSinkingTime", "Реалистичное затопление"},
    {"ManualTargetingSystem", "Ручной ввод данных стрельбы"},
    {"NoMapUpdate", "Без контактов на карте"},
    {"RealisticSensors", "Реалистичные средства обнаружения"},
    {"DudTorpedoes", "Отказы торпед"},
    {"RealisticReload", "Реалистичная перезарядка"},
    {"NoEventCamera", "Без камеры событий"},
    {"NoExternalView", "Без внешней камеры"},
    {"NoStabilizeView", "Без стабилизации вида"},
    {"NoNoiseMeter", "Без индикатора шума"},
    {"NoWeaponOfficerAssist", "Без помощи офицера вооружения"}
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
