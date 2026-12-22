#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sh3::career {

enum class Orders { none, patrol };
inline constexpr int patrolSeconds = 24 * 60 * 60;
struct Station {
    double x, y, halfWidth, halfHeight;
    int seconds;
    bool contains(double east, double north) const;
};
std::optional<Station> station(std::string_view grid);
std::string reachSection(const Station& area, std::string_view name, std::string_view grid);
// Stable, case-insensitive unit identifiers for SH3 only. Save names never change.
std::vector<std::string> unitNames(std::vector<std::string> names);
struct Manifest {
    std::string id;
    int patrol = 1;
    std::string date;
    std::string boat;
    std::string boatClass;
    std::string grid;
    double longitude = 0;
    double latitude = 0;
    double heading = 0;
    int revision = 1;
};

struct BoatLayer {
    bool tower = false;
    std::array<float, 4> position{}, crop{};
};

std::vector<BoatLayer> boatLayers(const std::filesystem::path& game, const std::string& type,
                                  const std::array<std::string, 19>& equipment);

struct BoatSpecs {
    std::string length, width, surface, submerged, depth, periscope;
    std::filesystem::path preview;
};

BoatSpecs boatSpecs(const std::filesystem::path& game, std::string_view type);

struct SavedLoadout {
    std::optional<int> torpedoes;
    struct Crew {
        int roster = 0;
        int aboard = 0;
        int medals = 0;
    };
    std::optional<Crew> crew;
};

bool validManifest(const Manifest& mission);
bool validDate(std::string_view date);
Manifest importSave(const std::filesystem::path& save, std::string id);
SavedLoadout readSavedLoadout(const std::filesystem::path& save);
std::string missionName(const Manifest& manifest);
std::string boatDisplayName(const Manifest& manifest, const std::filesystem::path& game);
void installMission(const Manifest& manifest, const std::filesystem::path& game, std::string_view language,
                    const Manifest& guest, const std::filesystem::path& careerSave,
                    const std::vector<Manifest>& additional = {});

} // namespace sh3::career
