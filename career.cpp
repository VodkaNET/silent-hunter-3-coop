#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "career.h"
#include "mission_cleanup.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace sh3::career {
namespace {

constexpr int maxPatrols = 10000;
constexpr int maxTonnage = 10000000;
constexpr int maxRenownTenths = 10000000;
constexpr int maxSinkings = 99999;
constexpr int maxRealism = (1 << 17) - 1;

bool idValid(std::string_view id) {
    return id.size() == 12 && std::all_of(id.begin(), id.end(),
        [](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'); });
}

bool digits(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool lettersAndDigits(std::string_view text, std::string_view extra = {}) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [&](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || extra.find(c) != std::string_view::npos;
    });
}

bool valid(const Manifest& mission) {
    return idValid(mission.id) && mission.patrol >= 1 && mission.patrol <= maxPatrols + 1 &&
           validDate(mission.date) && mission.boat.size() <= 32 &&
           lettersAndDigits(mission.boat, " ._-") && lettersAndDigits(mission.boat.substr(0, 1)) &&
           mission.boatClass.size() <= 32 && mission.boatClass.rfind("SSType", 0) == 0 &&
           mission.boatClass.size() > 6 && lettersAndDigits(mission.boatClass) &&
           mission.grid.size() == 4 && mission.grid[0] >= 'A' && mission.grid[0] <= 'Z' &&
           mission.grid[1] >= 'A' && mission.grid[1] <= 'Z' && digits(mission.grid.substr(2)) &&
           std::isfinite(mission.longitude) && std::isfinite(mission.latitude) &&
           (mission.longitude != 0 || mission.latitude != 0) &&
           std::abs(mission.longitude) <= 25000000 && std::abs(mission.latitude) <= 25000000 &&
           std::isfinite(mission.heading) && mission.heading >= 0 && mission.heading < 360 &&
           validSettings(mission);
}

std::string trim(std::string text) {
    const auto start = text.find_first_not_of(" \t\r");
    if (start == std::string::npos) return {};
    return text.substr(start, text.find_last_not_of(" \t\r") - start + 1);
}

std::map<std::string, std::string> ini(const std::filesystem::path& path, const std::string& section,
                                                  bool required = true) {
    std::ifstream input(path);
    if (!input && required) throw std::runtime_error("Cannot open the selected SH3 file.");
    std::map<std::string, std::string> fields;
    bool reading = false;
    for (std::string line; std::getline(input, line);) {
        line = trim(std::move(line));
        if (!line.empty() && line.front() == '[') {
            if (reading) break;
            reading = line == "[" + section + "]";
        } else if (reading) {
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const auto key = trim(line.substr(0, eq));
            if (!fields.emplace(key, trim(line.substr(eq + 1))).second) {
                if (!required) return {};
                throw std::runtime_error("The SH3 file contains duplicate fields.");
            }
        }
    }
    return fields;
}

template<class T>
T number(const std::map<std::string, std::string>& fields, const char* key) {
    const auto value = fields.find(key);
    if (value == fields.end()) throw std::runtime_error(std::string("Missing SH3 field: ") + key);
    std::istringstream input(value->second);
    input.imbue(std::locale::classic());
    T result{};
    if (!(input >> result) || !(input >> std::ws).eof()) {
        throw std::runtime_error(std::string("Invalid SH3 field: ") + key);
    }
    return result;
}

std::ostringstream writer() {
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    return stream;
}

std::string value(const std::map<std::string, std::string>& fields, std::string_view key) {
    const auto item = fields.find(std::string(key));
    return item != fields.end() ? item->second : std::string{};
}

template<class T>
std::optional<T> parseNumber(std::string_view text) {
    if (text.empty()) return {};
    T result{};
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, result);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return {};
    return result;
}

std::map<std::string, std::string> careerSection(const std::filesystem::path& save, bool patrol) {
    const auto folder = save.parent_path();
    const auto label = folder.filename().wstring();
    if (label.empty() || label.size() > 4 || label.find_first_not_of(L"0123456789") != std::wstring::npos) return {};
    const auto index = std::stoi(label);
    const auto file = folder.parent_path() / (patrol ? "Patrols_0.cfg" : "Careers_0.cfg");
    auto name = writer();
    name << (patrol ? "PATROL " : "CAREER ") << std::setfill('0') << std::setw(3) << index;
    return ini(file, name.str(), false);
}

std::map<std::string, std::string> menuStrings(const std::filesystem::path& game, std::string_view language) {
    // Preserve the installed game's legacy text encoding in the generated .mis.
    std::ifstream input(game / "data/Menu" / (language == "German" ? "de_menu.txt" : "en_menu.txt"));
    std::map<std::string, std::string> strings;
    for (std::string line; std::getline(input, line);) {
        const auto equals = line.find('=');
        if (equals != std::string::npos && digits(std::string_view(line).substr(0, equals))) {
            strings.emplace(line.substr(0, equals), trim(line.substr(equals + 1)));
        }
    }
    return strings;
}

std::string nativeBriefing(const Manifest& m, const std::filesystem::path& game,
                           std::string_view language, const std::filesystem::path& save) {
    const auto menu = menuStrings(game, language);
    const auto local = [&](std::string_view key, std::string_view fallback) {
        auto text = value(menu, key);
        return text.empty() ? std::string(fallback) : text;
    };
    const auto patrol = careerSection(save, true);
    const auto preparation = careerSection(save, false);
    std::string start = "?", end = "?";
    if (value(patrol, "PatrolArea") == m.grid && value(patrol, "SubName") == m.boat) {
        start = local(value(patrol, "StartLocation"), "?");
        end = local(value(patrol, "EndLocation"), "?");
    }

    auto x = m.longitude, y = m.latitude, heading = m.heading;
    // The career loading screen displays the preparation coordinates, which can be zero.
    // The scenario units retain the actual departure coordinates from the patrol save.
    const auto px = parseNumber<double>(value(preparation, "DeparturePointLong"));
    const auto py = parseNumber<double>(value(preparation, "DeparturePointLat"));
    const auto preparedHeading = parseNumber<double>(value(preparation, "DeparturePointHeading"));
    if (px && py && preparedHeading && std::abs(*px) <= 25000000 && std::abs(*py) <= 25000000 &&
        *preparedHeading >= 0 && *preparedHeading < 360) {
        x = *px;
        y = *py;
        heading = *preparedHeading;
    }
    const auto coordinate = [&](double position, const char* axis, const char* axisName, const char* direction, const char* fallback) {
        constexpr double metresPerMinute = 2000;
        const auto minutes = std::lround(std::abs(position) / metresPerMinute);
        auto text = writer();
        text << local(axis, axisName)
             << ' ' << std::setw(4) << minutes / 60 << "\xb0 " << std::setfill('0')
             << std::setw(2) << minutes % 60 << "' " << local(direction, fallback);
        return text.str();
    };
    const auto position = coordinate(x, "4270", "Longitude", x > 0 ? "2114" : "2122", x > 0 ? "East" : "West")
        + ", " + coordinate(y, "4271", "Latitude", y > 0 ? "2110" : "2118", y > 0 ? "North" : "South");
    auto course = writer();
    course << std::fixed << std::setprecision(0) << heading;
    const std::string fallback = "Submarine Class: %s|Departure coordinates: %s, heading %.0f\xb0|"
                                 "Patrol grid: %s|Departing from: %s|Returning to: %s";
    const auto format = [&](const std::string& pattern) {
        const std::array<std::string, 6> arguments{m.boatClass.substr(6), position, course.str(), m.grid, start, end};
        const std::array<std::string_view, 6> tokens{"%s", "%s", "%.0f", "%s", "%s", "%s"};
        std::string result;
        size_t cursor = 0;
        for (size_t i = 0; i < arguments.size(); ++i) {
            const auto token = pattern.find('%', cursor);
            if (token == std::string::npos || pattern.compare(token, tokens[i].size(), tokens[i]) != 0) return std::string{};
            result += pattern.substr(cursor, token - cursor);
            result += arguments[i];
            cursor = token + tokens[i].size();
        }
        if (pattern.find('%', cursor) != std::string::npos) return std::string{};
        return result + pattern.substr(cursor);
    };
    const auto translated = format(local("46", fallback));
    return translated.empty() ? format(fallback) : translated;
}

void atomicWrite(const std::filesystem::path& file, const std::string& content, bool replace) {
    std::filesystem::create_directories(file.parent_path());
    const auto temporary = std::filesystem::path(file.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
        output.close();
    }
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
    if (!MoveFileExW(temporary.c_str(), file.c_str(), flags)) {
        const auto error = GetLastError();
        DeleteFileW(temporary.c_str());
        throw std::system_error(static_cast<int>(error), std::system_category(), "Saving the CO-OP file");
    }
}

void writeManifest(std::ostream& out, const Manifest& m) {
    out << m.id << ' ' << m.patrol << ' ' << m.date << ' ' << std::quoted(m.boat) << ' ' << m.boatClass
        << ' ' << m.grid << ' ' << std::setprecision(17) << m.longitude << ' ' << m.latitude << ' ' << m.heading
        << ' ' << m.revision << ' ' << m.tonnageGoal << ' ' << m.realism << ' ' << m.zone.has_value();
    if (m.zone) out << ' ' << m.zone->longitude << ' ' << m.zone->latitude << ' ' << m.zone->radiusKm;
}

bool readFlag(std::istream& in, bool& flag);

bool readManifest(std::istream& in, Manifest& m, bool old = false) {
    if (!(in >> m.id >> m.patrol >> m.date >> std::quoted(m.boat) >> m.boatClass >> m.grid >>
            m.longitude >> m.latitude >> m.heading)) return false;
    bool zone = false;
    if (!old && (!(in >> m.revision >> m.tonnageGoal >> m.realism) || !readFlag(in, zone))) return false;
    if (zone) {
        auto& value = m.zone.emplace();
        if (!(in >> value.longitude >> value.latitude >> value.radiusKm)) return false;
    }
    return valid(m);
}

void writeResult(std::ostream& out, const Result& r) {
    out << r.tonnage << ' ' << r.renownTenths << ' ' << r.ships.has_value();
    if (r.ships) out << ' ' << r.ships->merchant << ' ' << r.ships->warship << ' ' << r.ships->other;
}

bool readResult(std::istream& in, Result& r, bool old = false) {
    bool ships = false;
    if (!(in >> r.tonnage >> r.renownTenths) || (!old && !readFlag(in, ships))) return false;
    if (ships) {
        auto& counts = r.ships.emplace();
        if (!(in >> counts.merchant >> counts.warship >> counts.other)) return false;
    }
    return validResult(r);
}

bool readTotals(std::istream& in, Totals& t) {
    return (in >> t.tonnage >> t.renownTenths) && t.tonnage >= 0 && t.renownTenths >= 0 &&
           t.tonnage <= static_cast<std::int64_t>(maxPatrols) * maxTonnage &&
           t.renownTenths <= static_cast<std::int64_t>(maxPatrols) * maxRenownTenths;
}

bool readEntry(std::istream& in, Entry& e, bool old = false) {
    if (!(in >> e.date) || !validDate(e.date) || !readResult(in, e.host, old) || !readResult(in, e.guest, old)) return false;
    int outcome = -1;
    if (!old && (!(in >> outcome) || outcome < -1 || outcome > 1)) return false;
    if (outcome >= 0) e.completed = outcome == 1;
    return true;
}

void writeEntry(std::ostream& out, const Entry& e) {
    out << e.date << ' ';
    writeResult(out, e.host);
    out << ' ';
    writeResult(out, e.guest);
    out << ' ' << (e.completed ? static_cast<int>(*e.completed) : -1);
}

bool readFlag(std::istream& in, bool& flag) {
    int value;
    if (!(in >> value) || (value != 0 && value != 1)) return false;
    flag = value == 1;
    return true;
}

bool readOptionalId(std::istream& in, std::string& id) {
    if (!(in >> id)) return false;
    if (id == "-") id.clear();
    return id.empty() || idValid(id);
}

void writeGuestId(std::ostream& out, const std::string& id) {
    out << (id.empty() ? "-" : id);
}

std::istringstream reader(std::string_view text) {
    std::istringstream stream{std::string(text)};
    stream.imbue(std::locale::classic());
    return stream;
}

} // namespace

bool validManifest(const Manifest& mission) { return valid(mission); }

bool validDate(std::string_view date) {
    if (date.size() != 12 || !digits(date) || date < "193901010000" || date > "194512312359") return false;
    const auto field = [&](size_t offset, size_t width) {
        return static_cast<WORD>(std::stoi(std::string(date.substr(offset, width))));
    };
    SYSTEMTIME time{field(0, 4), field(4, 2), 0, field(6, 2), field(8, 2), field(10, 2), 0, 0};
    FILETIME converted{};
    return SystemTimeToFileTime(&time, &converted) != FALSE;
}

bool validResult(const Result& r) {
    return r.tonnage >= 0 && r.tonnage <= maxTonnage &&
           r.renownTenths >= 0 && r.renownTenths <= maxRenownTenths &&
           (!r.ships || (r.ships->merchant >= 0 && r.ships->merchant <= maxSinkings &&
                         r.ships->warship >= 0 && r.ships->warship <= maxSinkings &&
                         r.ships->other >= 0 && r.ships->other <= maxSinkings));
}

bool validSettings(const Manifest& m) {
    if (m.revision < 1 || m.revision > 10000 || m.realism < -1 || m.realism > maxRealism ||
        m.tonnageGoal < 0 || m.tonnageGoal > maxTonnage || (!m.tonnageGoal && !m.zone)) return false;
    if (!m.zone) return true;
    const auto& z = *m.zone;
    return std::isfinite(z.longitude) && std::isfinite(z.latitude) &&
           std::abs(z.longitude) <= 25000000 && std::abs(z.latitude) <= 25000000 &&
           std::isfinite(z.radiusKm) && z.radiusKm >= 0.1 && z.radiusKm <= 500;
}

Campaign importSave(const std::filesystem::path& file, std::string id) {
    if (_wcsicmp(file.extension().c_str(), L".psc") != 0) throw std::runtime_error("Select a career .psc save.");
    const auto fields = ini(file, "PLAYER_SUBMARINE");
    std::string date;
    auto time = writer();
    time << std::setfill('0') << std::setw(4) << number<int>(fields, "CrtYear");
    for (const auto* key : {"CrtMonth", "CrtDay", "CrtHour", "CrtMin"}) {
        const auto value = number<int>(fields, key);
        if (value < 0 || value > 99) throw std::runtime_error("Invalid career date.");
        time << std::setw(2) << value;
    }
    Campaign campaign;
    campaign.next = {std::move(id), 1, time.str(), fields.at("UnitName"), fields.at("ClassName"),
        fields.at("PatrolArea"), number<double>(fields, "DeparturePointLong"),
        number<double>(fields, "DeparturePointLat"), number<double>(fields, "DeparturePointHeading"), 1, 1000, -1, {}};
    if (!valid(campaign.next)) throw std::runtime_error("The career save has invalid departure data.");
    return campaign;
}

SavedLoadout readSavedLoadout(const std::filesystem::path& save) {
    SavedLoadout result;
    const auto configuration = careerSection(save, false);
    const std::array capacities{"ForeTubes", "AftTubes", "ForeResIntern", "ForeResExtern",
                                "ForeResExtra", "AftResIntern", "AftResExtern"};
    int configured = 0;
    bool complete = !configuration.empty();
    for (const std::string_view key : capacities) {
        const auto capacity = parseNumber<int>(value(configuration, key));
        if (!capacity || *capacity < 0 || *capacity > 64) {
            complete = false;
            break;
        }
        // The bow tube's indexed fields use the singular prefix.
        const std::string slot = key == "ForeTubes" ? "ForeTube" : std::string(key);
        for (int i = 0; i < *capacity; ++i) {
            const auto type = parseNumber<int>(value(configuration, slot + std::to_string(i)));
            if (!type) complete = false;
            else if (*type >= 0) ++configured;
        }
    }
    if (complete) result.torpedoes = configured;

    const auto stem = save.stem().wstring();
    if (stem.empty()) return result;
    std::ifstream crewFile(save.parent_path() / (L"crew_config_" + stem + L".cfg"));
    if (!crewFile) return result;
    SavedLoadout::Crew crew;
    bool member = false;
    for (std::string line; std::getline(crewFile, line);) {
        line = trim(std::move(line));
        if (line.empty()) continue;
        if (line.front() == '[') {
            member = line.rfind("[CREW_MEMBER_", 0) == 0;
            if (member) ++crew.roster;
        } else if (member) {
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const auto field = trim(line.substr(0, eq));
            const auto n = parseNumber<int>(trim(line.substr(eq + 1)));
            if (n && *n >= 0) {
                if (field == "NrComp") ++crew.aboard;
                if (field.rfind("MedalsInx", 0) == 0) ++crew.medals;
            }
        }
    }
    if (crew.roster) result.crew = crew;
    return result;
}

std::optional<Campaign> load(const std::filesystem::path& file) {
    if (!std::filesystem::exists(file)) return {};
    std::ifstream in(file, std::ios::binary);
    in.imbue(std::locale::classic());
    Campaign campaign;
    std::string version;
    in >> version;
    const bool old = version == "SH3COOP-PORT-1";
    bool validFile = (old || version == "SH3COOP-PORT-2") && readManifest(in, campaign.next, old) &&
                     readOptionalId(in, campaign.guestId) && readFlag(in, campaign.underway);
    for (int patrol = 1; validFile && patrol < campaign.next.patrol; ++patrol) {
        Entry entry;
        validFile = readEntry(in, entry, old) && (campaign.history.empty() || entry.date >= campaign.history.back().date);
        if (validFile) campaign.history.push_back(std::move(entry));
    }
    if (!validFile || !(in >> std::ws).eof() || (campaign.underway && campaign.next.patrol > maxPatrols) ||
        ((campaign.underway || !campaign.history.empty()) && campaign.guestId.empty()) ||
        (!campaign.history.empty() && campaign.history.back().date != campaign.next.date)) {
        throw std::runtime_error("The saved CO-OP campaign is unreadable.");
    }
    return campaign;
}

void save(const std::filesystem::path& file, const Campaign& campaign) {
    auto out = writer();
    out << "SH3COOP-PORT-2\n";
    writeManifest(out, campaign.next);
    out << '\n';
    writeGuestId(out, campaign.guestId);
    out << ' ' << campaign.underway << '\n';
    for (const auto& entry : campaign.history) {
        writeEntry(out, entry);
        out << '\n';
    }
    atomicWrite(file, out.str(), true);
}

Campaign prepare(const Campaign& campaign, const GuestUpdate& request) {
    if (campaign.underway || campaign.next.patrol > maxPatrols || !request.ready || !idValid(request.identity) ||
        request.campaign != campaign.next.id || request.patrol != campaign.next.patrol || request.revision != campaign.next.revision ||
        (!campaign.guestId.empty() && campaign.guestId != request.identity)) {
        throw std::runtime_error("The invited captain must be ready for this patrol.");
    }
    auto updated = campaign;
    updated.underway = true;
    updated.guestId = request.identity;
    return updated;
}

Campaign finish(const Campaign& campaign, std::string endDate, Result host, Result guest, std::optional<bool> completed) {
    if (!campaign.underway || !validDate(endDate) || endDate < campaign.next.date ||
        !validResult(host) || !validResult(guest)) {
        throw std::runtime_error("Check the patrol date, tonnage and renown.");
    }
    auto updated = campaign;
    updated.history.push_back({endDate, host, guest, completed});
    updated.next.date = std::move(endDate);
    ++updated.next.patrol;
    updated.underway = false;
    updated.next.revision = 1;
    return updated;
}

PortView view(const Campaign& campaign) {
    PortView result;
    result.mission = campaign.next;
    result.guestId = campaign.guestId;
    result.underway = campaign.underway;
    for (const auto& e : campaign.history) {
        result.host.tonnage += e.host.tonnage;
        result.host.renownTenths += e.host.renownTenths;
        result.guest.tonnage += e.guest.tonnage;
        result.guest.renownTenths += e.guest.renownTenths;
    }
    if (!campaign.history.empty()) result.last = campaign.history.back();
    return result;
}

std::string missionName(const Manifest& manifest) {
    return "Coop_" + manifest.id + "_" + std::to_string(manifest.patrol) + "_R" + std::to_string(manifest.revision);
}

std::vector<BoatLayer> boatLayers(const std::filesystem::path& game, const std::string& type,
                                  const std::array<std::string, 19>& equipment) {
    std::vector<BoatLayer> result;
    if (game.empty()) return result;
    const auto list = [](std::string input, std::array<float, 4>& values) {
        if (const auto comment = input.find(';'); comment != input.npos) input.resize(comment);
        std::replace(input.begin(), input.end(), ',', ' ');
        std::istringstream parser(input);
        parser.imbue(std::locale::classic());
        for (auto& v : values)
            if (!(parser >> v) || !std::isfinite(v) || v < 0) return false;
        return (parser >> std::ws).eof() && values[2] > 0 && values[3] > 0;
    };
    constexpr const char* slots[]{"Z01", "M01", "A01", "A02", "S01", "S02", "S03"};
    std::filesystem::path layout;
    for (size_t i = 0; i < std::size(slots); ++i) {
        const auto& id = equipment[i];
        if (i && layout.empty()) break;
        if ((id.empty() || id == "NULL") && (i || type != "SSTypeXXI")) continue;
        const auto catalog = ini(game / "data/Cfg/Basic.cfg", slots[i], false);
        std::string index;
        for (const auto& [key, raw] : catalog) {
            if (key.rfind("Dummy", 0) != 0 || !digits(key.substr(5))) continue;
            const auto part = trim(raw.substr(0, raw.find(';')));
            if (_stricmp(part.c_str(), id.c_str()) == 0 || (!i && type == "SSTypeXXI" && part == "NULL")) {
                index = value(catalog, "Idx" + key.substr(5));
                break;
            }
        }
        if (!digits(index) || index.size() > 3) continue;
        if (!i) layout = game / "data/Menu/cfg/game" / ("conning_barracks_" + index + ".cfg");
        const auto fields = ini(layout, i ? slots[i] : "CT", false);
        std::string suffix;
        if (i) {
            for (const auto& [key, raw] : fields) {
                if (key.rfind("GunIdx", 0) == 0 && digits(key.substr(6)) && raw == index) {
                    suffix = key.substr(6);
                    break;
                }
            }
            if (suffix.empty()) continue;
        }
        BoatLayer layer;
        layer.tower = !i;
        const auto material = value(fields, "Mat" + suffix + " 0");
        if (_stricmp(material.c_str(), i ? "data/menu/data/damage/guns.tga" : "data/menu/data/damage/coning.tga") ||
            !list(value(fields, "Pos" + suffix), layer.position) ||
            !list(value(fields, "Crop" + suffix + " 0"), layer.crop)) continue;
        const auto& pos = layer.position;
        const auto& uv = layer.crop;
        if (pos[0] + pos[2] > 1024 || pos[1] > 672 || pos[1] - pos[3] < 525 ||
            uv[0] + uv[2] > 1.001f || uv[1] + uv[3] > 1.001f) continue;
        result.push_back(layer);
    }
    return result;
}

BoatSpecs boatSpecs(const std::filesystem::path& game, std::string_view type) {
    BoatSpecs specs;
    if (game.empty() || type.rfind("SSType", 0) != 0 || !lettersAndDigits(type)) return specs;
    const auto model = type.substr(6);
    const auto family = model.rfind("XXI", 0) == 0 ? "21" : model.rfind("VII", 0) == 0 ? "7" :
                        model.rfind("IX", 0) == 0 ? "9" : model.rfind("II", 0) == 0 ? "2" : "";
    if (*family) specs.preview = game / "data/Menu/Data" / ("Typ" + std::string(family) + "_1.tga");

    const auto metric = [](const auto& fields, const char* key) {
        auto raw = value(fields, key);
        raw = trim(raw.substr(0, raw.find(';')));
        const auto n = parseNumber<double>(raw);
        if (!n || !std::isfinite(*n) || *n <= 0 || *n >= 10000 || raw.size() > 8) return std::string{};
        std::replace(raw.begin(), raw.end(), '.', ',');
        return raw;
    };
    std::error_code ec;
    const auto root = game / "data/Submarine";
    for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().wstring();
        if (name.rfind(L"NSS_Uboat", 0) != 0) continue;
        const auto file = it->path() / (name + L".cfg");
        const auto unit = ini(file, "Unit", false);
        if (value(unit, "ClassName") != type) continue;
        const auto properties = ini(file, "Properties", false);
        specs.length = metric(unit, "Length");
        specs.width = metric(unit, "Width");
        specs.surface = metric(unit, "MaxSpeed");
        specs.submerged = metric(unit, "MaxSpeedSubmerged");
        specs.depth = metric(properties, "MaxDepth");
        specs.periscope = metric(properties, "PeriscopeDepth");
        break;
    }
    return specs;
}

std::string boatDisplayName(const Manifest& m, const std::filesystem::path& game) {
    if (!game.empty()) {
        const auto file = game / "data/Roster/German/Submarine" / (m.boatClass + ".cfg");
        if (std::filesystem::is_regular_file(file)) {
            const auto unit = ini(file, "UnitClass");
            const auto name = unit.find("DisplayName");
            if (name != unit.end() && lettersAndDigits(name->second, " ._-/()")) return name->second;
        }
    }
    return m.boatClass;
}

bool Station::contains(double east, double north) const {
    return std::abs(east - x) <= halfWidth && std::abs(north - y) <= halfHeight;
}

std::optional<Station> station(std::string_view grid) {
    if (grid.size() != 4 || grid.substr(2).find_first_not_of("123456789") != grid.npos) return {};
    // Rectangular chart approximations for SH3 career destinations. Each strip
    // starts at its NW corner, with consecutive sector letters from west to east.
    // SH3_MAP.jpg and Gridmap.tga use different projections. Keep the North
    // Sea and Mediterranean strips separate from the open Atlantic bands.
    struct Strip {
        char first;
        std::string_view sectors;
        double west, north, width, height;
    };
    static constexpr Strip chart[]{
        {'A',"DEFG",-44.5,67.2,20.25,6.3},
        {'A',"HJ",-67,59.1,13.5,8.1},
        {'A',"K",-40,60.9,13.5,9.9},
        {'A',"L",-26.5,60.9,10.8,9.9},
        {'A',"MN",-15.7,60.9,13.5,9.9},
        {'B',"ABCDEF",-78.8,51,13.5,8.1},
        {'C',"ABCDE",-78.5,42.9,10.8,8.1},
        {'C',"F",-24.5,42.9,9.6,8.1},
        {'C',"GH",-14.9,42.9,10.8,8.1},
        {'C',"J",6.7,45.6,10.8,8.1},
        {'C',"NO",6.7,37.5,10.8,8.1},
        {'D',"ABCDEFGHJ",-98.9,34.8,10.8,8.1},
        {'D',"KLMNOPQRSTU",-100.6,26.7,8.1,8.1},
        {'E',"ABCDEFGHJK",-92.5,18.6,8.1,8.1},
        {'E',"LMNOPQRSTUVW",-84.4,10.5,8.1,8.1},
        {'F',"ABCDEFGH",-52,2.4,8.1,8.1},
        {'F',"JKLMNOP",-42.1,-5.7,8.1,8.1},
        {'F',"QRSTUVW",-42.1,-13.8,8.1,8.1},
        {'G',"ABCDEFGHJ",-52,-21.9,8.1,8.1},
        {'G',"KLMNOPQR",-63.7,-30,10.8,8.1}
    };
    for (const auto& b : chart) {
        if (grid[0] != b.first) continue;
        const auto sector = b.sectors.find(grid[1]);
        if (sector == b.sectors.npos) continue;
        // Two nested 3x3 keypads, numbered from the north-west corner.
        const int major = grid[2] - '1', minor = grid[3] - '1';
        const double col = 3 * (major % 3) + minor % 3 + .5;
        const double row = 3 * (major / 3) + minor / 3 + .5;
        const double width = b.width / 9, height = b.height / 9;
        constexpr double metres = 120000;
        return Station{(b.west + sector * b.width + col * width) * metres, (b.north - row * height) * metres,
                       width * metres / 2, height * metres / 2, patrolSeconds};
    }
    return {};
}

// SH3 only accepts a circular Reach Zone. Use a central waypoint, never
// mistake its completion for time spent patrolling the surrounding square.
std::string reachSection(const Station& area, std::string_view name, std::string_view grid) {
    auto out = writer();
    out << std::fixed << std::setprecision(6)
        << "[MapZone 1]\r\nName=Coop_" << grid << "\r\nRadius=" << std::min(area.halfWidth, area.halfHeight)/1000
        << "\r\nLong=" << area.x << "\r\nLat=" << area.y << "\r\nHeight=0.000000\r\n\r\n"
        << "[Objective 1]\r\nObjName=" << name
        << "\r\nObj=1\r\nObjType=0\r\nRenownAwarded=0\r\nZoneName=Coop_" << grid << "\r\n\r\n";
    return out.str();
}

std::vector<std::string> unitNames(std::vector<std::string> names) {
    for (size_t i = 1; i < names.size(); ++i) {
        const auto duplicate = [&](const std::string& value, size_t count) {
            for (size_t j = 0; j < count; ++j)
                if (i != j && !_stricmp(value.c_str(), names[j].c_str())) return true;
            return false;
        };
        if (!duplicate(names[i], i)) continue;
        // Reserve original names of later captains, even if they already have a suffix.
        for (size_t n = i + 1; ; ++n) {
            const auto suffix = "-" + std::to_string(n);
            auto alias = names[i].substr(0, 32 - suffix.size()) + suffix;
            if (duplicate(alias, names.size())) continue;
            names[i] = std::move(alias);
            break;
        }
    }
    return names;
}

void installMission(const Manifest& m, const std::filesystem::path& game, std::string_view language,
                    const Manifest* guest, const std::filesystem::path& careerSave,
                    const std::vector<Manifest>& additional) {
    if (additional.size() > 6 || (!guest && !additional.empty()) ||
        std::any_of(additional.begin(), additional.end(), [](const auto& entry) {return !valid(entry);}))
        throw std::runtime_error("Invalid submarine roster.");
    if (!valid(m) || (guest && !valid(*guest)) || (language != "English" && language != "German") ||
        !std::filesystem::is_regular_file(game / L"sh3.exe")) {
        throw std::runtime_error("Select the correct SH3 installation.");
    }
    const auto missions = game / "data" / "MultiMissions" / std::string(language);
    if (!std::filesystem::is_directory(missions)) throw std::runtime_error("The SH3 multiplayer folder is missing.");
    std::map<std::string, double> lengths;
    std::vector<std::string> missing{m.boatClass};
    if (guest) missing.push_back(guest->boatClass);
    for (const auto& boat : additional) missing.push_back(boat.boatClass);
    for (const auto& entry : std::filesystem::recursive_directory_iterator(game / "data" / "Submarine")) {
        const auto name = entry.path().filename().wstring();
        if (!entry.is_regular_file() || name.rfind(L"NSS_Uboat", 0) != 0 || entry.path().extension() != L".cfg") continue;
        const auto unit = ini(entry.path(), "Unit");
        auto has = [&](const char* key, const std::string& value) {
            const auto field = unit.find(key);
            return field != unit.end() && field->second == value;
        };
        if (!has("HumanPlayable", "YES") || !has("UnitType", "200")) continue;
        const auto rawLength = value(unit, "Length");
        const auto length = parseNumber<double>(trim(rawLength.substr(0, rawLength.find(';'))));
        if (length && *length > 0 && *length < 500) lengths[value(unit, "ClassName")] = *length;
        missing.erase(std::remove_if(missing.begin(), missing.end(),
            [&](const auto& type){ return has("ClassName", type); }), missing.end());
        if (missing.empty()) break;
    }
    if (!missing.empty()) throw std::runtime_error("This boat class is unavailable in the selected SH3 installation.");
    auto out = writer();
    out << "\r\n[Mission]\r\nTitle=" << missionName(m) << "\r\nMissionType=1\r\nMissionDataType=0\r\n"
        << "Year=" << m.date.substr(0, 4) << "\r\nMonth=" << std::stoi(m.date.substr(4, 2))
        << "\r\nDay=" << std::stoi(m.date.substr(6, 2)) << "\r\nHour=" << std::stoi(m.date.substr(8, 2))
        << "\r\nMinute=" << std::stoi(m.date.substr(10, 2)) << "\r\n"
        << "Fog=0\r\nFogRand=0\r\nClouds=1\r\nCloudsRand=0\r\nPrecip=0\r\nPrecipRand=0\r\n"
        << "WindHeading=0\r\nWindSpeed=4.000000\r\nWeatherRndInterval=5\r\nSeaType=0\r\n"
        << "Briefing=";
    const auto area = careerSave.empty() ? std::optional<Station>{} : station(m.grid);
    if (!careerSave.empty() && !area) throw std::runtime_error("Unsupported patrol area: " + m.grid);
    std::string reach;
    if (careerSave.empty()) {
        out << "CO-OP Career||Patrol grid: " << m.grid << "|Required submarine: " << m.boatClass
            << (guest ? "|Guest submarine: " + guest->boatClass : "")
            << "|See Orders for the objectives.";
    } else {
        out << nativeBriefing(m, game, language, careerSave);
        const auto menu = menuStrings(game, language);
        const auto order = [&](const char* key, std::string fallback) {
            auto line = value(menu, key);
            if (line.empty() || line.size() > 85 || line.find_first_of("[]\r\n|") != line.npos ||
                line.find("%s") == line.npos) line = fallback;
            line.replace(line.find("%s"), 2, m.grid);
            if (auto t = line.find("%d"); t != line.npos) line.replace(t, 2, "24");
            if (line.find('%') != line.npos) {
                line = fallback;
                line.replace(line.find("%s"), 2, m.grid);
            }
            return line;
        };
        reach = order("4212", "Reach patrol grid %s");
        out << "||" << reach << '|' << order("4213", "Patrol grid %s for 24 hours");
    }
    out << "\r\n\r\n";
    std::vector<std::string> labels{m.boat, guest ? guest->boat : m.boat == "Coop Guest" ? "Second Boat" : "Coop Guest"};
    for (const auto& entry : additional) labels.push_back(entry.boat);
    if (!careerSave.empty()) labels = unitNames(std::move(labels));
    const auto boat = [&](int slot, const std::string& boatClass,
                          double longitude, double latitude) {
        out << "[Unit " << slot << "]\r\nName=" << labels.at(slot - 1) << "\r\nClass=" << boatClass
            << "\r\nType=200\r\nOrigin=German\r\nSide=2\r\nCommander=1\r\nCargoExt=-1\r\nCargoInt=-1\r\n"
            << "CfgDate=" << m.date.substr(0, 8) << "\r\nDeleteOnLastWaypoint=false\r\nGameEntryDate=19380101\r\n"
            << "GameEntryTime=0\r\nGameExitDate=19451231\r\nGameExitTime=0\r\nEvolveFromEntryDate=false\r\n"
            << std::fixed << std::setprecision(6) << "Long=" << longitude << "\r\nLat=" << latitude
            << "\r\nHeight=0.000000\r\nHeading=" << m.heading << "\r\nSpeed=0.000000\r\nCrewRating=3\r\n"
            << "DelayMin=0\r\nReportPosMin=-1\r\nReportPosProbability=100\r\nRandStartRadius=0.000000\r\nNextWP=0\r\n\r\n";
    };
    const double heading = m.heading * 3.14159265358979323846 / 180;
    boat(1, m.boatClass, m.longitude, m.latitude);
    // Keep at least three metres of clearance even for oversized modded hulls.
    double distance = 0;
    double previousLength = lengths[m.boatClass];
    const auto nextBoat = [&](int slot, const std::string& type) {
        const double current = lengths[type];
        distance += std::max(120.0, (previousLength + current) / 2 + 3.0);
        previousLength = current;
        boat(slot, type, m.longitude + distance * std::sin(heading),
             m.latitude + distance * std::cos(heading));
    };
    nextBoat(2, guest ? guest->boatClass : m.boatClass);
    for (size_t i = 0; i < additional.size(); ++i)
        nextBoat(static_cast<int>(i + 3), additional[i].boatClass);
    if (area) out << reachSection(*area, reach, m.grid);
    int objective = 1;
    if (careerSave.empty() && m.zone) {
        out << "[MapZone 1]\r\nName=CoopPatrolZone\r\nRadius=" << m.zone->radiusKm
            << "\r\nMaxHeight=1000.000000\r\nMinHeight=-1000.000000\r\nLong=" << m.zone->longitude
            << "\r\nLat=" << m.zone->latitude << "\r\nHeight=0.000000\r\n\r\n"
            << "[Objective " << objective++ << "]\r\nObjName=Reach patrol area " << m.grid
            << "\r\nObj=1\r\nObjType=0\r\nRenownAwarded=0\r\nZoneName=CoopPatrolZone\r\n\r\n";
    }
    if (careerSave.empty() && m.tonnageGoal) {
        out << "[Objective " << objective << "]\r\nObjName=Sink " << m.tonnageGoal
            << " tons of enemy shipping\r\nObj=2\r\nObjType=0\r\nRenownAwarded=0\r\nTonnage="
            << m.tonnageGoal << "\r\nTonnageType=0\r\n\r\n";
    }
    const auto name = missionName(m);
    const auto file = missions / name / (name + ".mis");
    const auto content = out.str();
    if (std::filesystem::exists(file)) {
        std::ifstream existing(file, std::ios::binary);
        const std::string previous{std::istreambuf_iterator<char>(existing), {}};
        if (previous != content) throw std::runtime_error("A different mission already has this name.");
        return;
    }
    atomicWrite(file, content, false);
    sh3::missions::installed(game, file.parent_path(), content);
}

std::string encode(const PortView& state) {
    auto out = writer();
    out << "H ";
    writeManifest(out, state.mission);
    out << ' ' << state.underway << ' ';
    writeGuestId(out, state.guestId);
    out << ' ' << state.host.tonnage << ' ' << state.host.renownTenths << ' '
        << state.guest.tonnage << ' ' << state.guest.renownTenths << ' ' << state.last.has_value();
    if (state.last) {
        out << ' ';
        writeEntry(out, *state.last);
    }
    for (const auto* report : {&state.hostReport, &state.guestReport}) {
        out << ' ' << report->has_value();
        if (*report) {
            out << ' ';
            writeResult(out, **report);
        }
    }
    return out.str();
}

std::string encode(const GuestUpdate& guest) {
    auto out = writer();
    out << "G " << guest.identity << ' ' << guest.campaign << ' ' << guest.patrol << ' ' << guest.revision << ' ' << guest.ready
        << ' ' << guest.report.has_value();
    if (guest.report) {
        out << ' ';
        writeResult(out, *guest.report);
    }
    return out.str();
}

std::optional<PortView> decodeHost(std::string_view text) {
    auto in = reader(text);
    PortView state;
    char role = 0;
    bool last = false;
    if (!(in >> role) || role != 'H' || !readManifest(in, state.mission) || !readFlag(in, state.underway) ||
        !readOptionalId(in, state.guestId) || !readTotals(in, state.host) || !readTotals(in, state.guest) ||
        !readFlag(in, last) || (state.underway && state.guestId.empty()) || last != (state.mission.patrol > 1)) return {};
    if (last && !readEntry(in, state.last.emplace())) return {};
    for (auto* report : {&state.hostReport, &state.guestReport}) {
        bool present = false;
        if (!readFlag(in, present) || (present && !readResult(in, report->emplace()))) return {};
    }
    if (!(in >> std::ws).eof() || (state.last && state.last->date != state.mission.date)) return {};
    return state;
}

std::optional<GuestUpdate> decodeGuest(std::string_view text) {
    auto in = reader(text);
    GuestUpdate guest;
    char role = 0;
    bool report = false;
    if (!(in >> role >> guest.identity >> guest.campaign >> guest.patrol >> guest.revision) || role != 'G' ||
        !idValid(guest.identity) || !idValid(guest.campaign) || guest.patrol < 1 || guest.patrol > maxPatrols || guest.revision < 1 || guest.revision > 10000 ||
        !readFlag(in, guest.ready) || !readFlag(in, report) ||
        (report && !readResult(in, guest.report.emplace())) || !(in >> std::ws).eof()) return {};
    return guest;
}

std::string guestIdentity(const std::filesystem::path& file, std::string fresh) {
    if (std::filesystem::exists(file)) {
        std::ifstream in(file);
        std::string id;
        if (!(in >> id) || !idValid(id) || !(in >> std::ws).eof()) {
            throw std::runtime_error("The saved guest profile ID is unreadable.");
        }
        return id;
    }
    if (!idValid(fresh)) throw std::runtime_error("Invalid new guest profile ID.");
    atomicWrite(file, fresh + "\n", false);
    return fresh;
}

} // namespace sh3::career
