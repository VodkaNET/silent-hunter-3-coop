#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sh3::career {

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
};

struct Result {
    int tonnage = 0;
    int renownTenths = 0;
};

struct Totals {
    std::int64_t tonnage = 0;
    std::int64_t renownTenths = 0;
};

struct Entry {
    std::string date;
    Result host;
    Result guest;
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
};

struct GuestUpdate {
    std::string identity;
    std::string campaign;
    int patrol = 0;
    bool ready = false;
    std::optional<Result> report;
};

bool validDate(std::string_view date);
bool validResult(const Result& result);
Campaign importSave(const std::filesystem::path& save, std::string id);
std::optional<Campaign> load(const std::filesystem::path& file);
void save(const std::filesystem::path& file, const Campaign& campaign);
Campaign prepare(const Campaign& campaign, const GuestUpdate& request);
Campaign finish(const Campaign& campaign, std::string endDate, Result host, Result guest);
PortView view(const Campaign& campaign);
std::string missionName(const Manifest& manifest);
void installMission(const Manifest& manifest, const std::filesystem::path& game, std::string_view language);
std::string encode(const PortView& view);
std::string encode(const GuestUpdate& guest);
std::optional<PortView> decodeHost(std::string_view text);
std::optional<GuestUpdate> decodeGuest(std::string_view text);
std::string guestIdentity(const std::filesystem::path& file, std::string fresh);

} // namespace sh3::career
