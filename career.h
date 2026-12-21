#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sh3::career {

struct PatrolZone {
    double longitude = 0;
    double latitude = 0;
    double radiusKm = 0;
};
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
    int tonnageGoal = 1000;
    int realism = -1;
    std::optional<PatrolZone> zone;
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

struct ShipCounts {
    int merchant = 0;
    int warship = 0;
    int other = 0;
};
struct Result {
    int tonnage = 0;
    int renownTenths = 0;
    std::optional<ShipCounts> ships;
};

struct Totals {
    std::int64_t tonnage = 0;
    std::int64_t renownTenths = 0;
};

struct Entry {
    std::string date;
    Result host;
    Result guest;
    std::optional<bool> completed;
};

struct Campaign {
    Manifest next;
    std::string guestId;
    bool underway = false;
    std::vector<Entry> history;
};

struct PortView {
    Manifest mission;
    std::string guestId;
    bool underway = false;
    Totals host;
    Totals guest;
    std::optional<Entry> last;
    std::optional<Result> hostReport, guestReport;
};

struct GuestUpdate {
    std::string identity;
    std::string campaign;
    int patrol = 0;
    bool ready = false;
    std::optional<Result> report;
    int revision = 1;
};

bool validManifest(const Manifest& mission);
bool validDate(std::string_view date);
bool validResult(const Result& result);
bool validSettings(const Manifest& manifest);
Campaign importSave(const std::filesystem::path& save, std::string id);
SavedLoadout readSavedLoadout(const std::filesystem::path& save);
std::optional<Campaign> load(const std::filesystem::path& file);
void save(const std::filesystem::path& file, const Campaign& campaign);
Campaign prepare(const Campaign& campaign, const GuestUpdate& request);
Campaign finish(const Campaign& campaign, std::string endDate, Result host, Result guest,
                std::optional<bool> completed = std::nullopt);
PortView view(const Campaign& campaign);
std::string missionName(const Manifest& manifest);
std::string boatDisplayName(const Manifest& manifest, const std::filesystem::path& game);
void installMission(const Manifest& manifest, const std::filesystem::path& game, std::string_view language,
                    const Manifest* guest = nullptr, const std::filesystem::path& careerSave = {},
                    const std::vector<Manifest>& additional = {});
std::string encode(const PortView& view);
std::string encode(const GuestUpdate& guest);
std::optional<PortView> decodeHost(std::string_view text);
std::optional<GuestUpdate> decodeGuest(std::string_view text);
std::string guestIdentity(const std::filesystem::path& file, std::string fresh);

} // namespace sh3::career
