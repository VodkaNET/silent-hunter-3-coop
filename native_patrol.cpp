#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ui_text.h"
#include "native_patrol.h"
#include "armament.h"
#include "realism.h"
#include "time_control.h"
#include "lan_transport.h"
#include "patrol_share.h"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace sh3::patrol {
namespace {

using Path = std::filesystem::path;
using Fields = std::map<std::string, std::string>;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr const char* keys[]{"Z01","M01","A01","A02","S01","S02","S03","E01","E02","SNK",
                             "SNK_MASK","H01","H02","N01","R01","C01","BLD","ALB","TAR"};
constexpr std::string_view header = "[PLAYER_SUBMARINE]";

bool safeCharacter(char c, std::string_view extra) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           extra.find(c) != std::string_view::npos;
}

bool safe(std::string_view value, std::string_view extra = {}) {
    return !value.empty() && std::all_of(value.begin(), value.end(), [&](char c) { return safeCharacter(c, extra); });
}

bool emblemPath(std::string_view value) {
    constexpr std::string_view prefix = "data/emblems/subemblems/";
    constexpr std::string_view extension = ".tga";
    if (value.size() <= prefix.size() + extension.size() ||
        _strnicmp(value.data(), prefix.data(), prefix.size()) != 0 ||
        _strnicmp(value.data() + value.size() - extension.size(), extension.data(), extension.size()) != 0) {
        return false;
    }
    value.remove_prefix(prefix.size());
    while (!value.empty()) {
        const auto slash = value.find('/');
        const auto component = value.substr(0, slash);
        if (component.empty() || component.front() == '.' || component.front() == ' ') return false;
        if (!std::all_of(component.begin(), component.end(), [](char c) {
            return static_cast<unsigned char>(c) >= 128 || safeCharacter(c, " _-.!()'&");
        })) return false;
        if (slash == value.npos) return true;
        value.remove_prefix(slash + 1);
    }
    return false;
}

bool validEquipment(std::string_view key, std::string_view value) {
    if (value.empty()) return true;
    if (value.size() > 120 || value.find("..") != value.npos) return false;
    if ((key == "E01" || key == "E02") && value.find('/') != value.npos) return emblemPath(value);
    if (key == "Z01" && value.rfind("data/objects/", 0) == 0) value.remove_prefix(13);
    return safe(value, "_-.");
}

bool validBoat(std::string_view name, std::string_view type) {
    return name.size() <= 32 && safe(name, " ._-") && safe(name.substr(0, 1)) &&
        type.size() <= 32 && type.size() > 6 && type.rfind("SSType", 0) == 0 && safe(type);
}

bool validBoat(const Boat& boat) {
    if (!validBoat(boat.name, boat.type)) return false;
    for (size_t i = 0; i < boat.equipment.size(); ++i) {
        if (!validEquipment(keys[i], boat.equipment[i])) return false;
    }
    return true;
}

bool validGrid(std::string_view grid) {
    return grid.size() == 4 && grid[0] >= 'A' && grid[0] <= 'Z' &&
           grid[1] >= 'A' && grid[1] <= 'Z' && grid[2] >= '0' && grid[2] <= '9' &&
           grid[3] >= '0' && grid[3] <= '9';
}

bool validDeparture(std::string_view date, std::string_view grid) {
    return (date.empty() && grid.empty()) || (career::validDate(date) && validGrid(grid));
}

void writeScores(std::ostream& out, const Scoreboard& scores) {
    for (size_t i = 0; i < scores.size(); ++i) {
        const auto& score = scores.at(i);
        out << ' ' << score.merchantTonnage << ' ' << score.warshipTonnage << ' ' << score.renownHundredths;
    }
    if (scores.journal) {
        out << " C";
        for (size_t i=0; i<scores.size(); ++i) {
            const auto& row=scores.at(i);
            out << ' ' << row.merchants << ' ' << row.warships << ' ' << row.planes;
        }
    }
    if (scores.lostBoats) out << " L " << scores.lostBoats;
}

bool validExchange(const Exchange& data) {
    if (data.equipmentMode != EquipmentMode::full &&
        (data.orders != career::Orders::patrol || (data.equipmentMode != EquipmentMode::mounts &&
                                                   data.equipmentMode != EquipmentMode::stock))) return false;
    const auto& p = data.progress;
    if (data.orders != career::Orders::none) {
        const auto area = career::station(data.grid);
        if (data.date.empty() || !area || p.seconds < -1 || p.seconds > area->seconds ||
            (p.inside && (!p.located || p.seconds < 0))) return false;
    } else if (p.seconds != -1 || p.inside || p.located) return false;
    return data.id.size() == 12 && std::all_of(data.id.begin(), data.id.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
    }) && data.revision > 0 && data.revision <= 10000 &&
        data.realism >= -1 && data.realism <= realism::all &&
        validDeparture(data.date, data.grid) && validBoat(data.boat) &&
        (data.returnDate.empty() || (!data.date.empty() && career::validDate(data.returnDate) &&
                                     data.returnDate >= data.date)) &&
        (!data.scores || (!data.returnDate.empty() && validScore(data.scores->host) && validScore(data.scores->guest) &&
         data.scores->size() <= maxCaptains && (data.scores->lostBoats >> data.scores->size()) == 0 && std::all_of(data.scores->others.begin(), data.scores->others.end(), validScore)));
}

std::string_view trimmed(std::string_view line) {
    const auto start = line.find_first_not_of(" \t\r");
    if (start == line.npos) return {};
    return line.substr(start, line.find_last_not_of(" \t\r") - start + 1);
}

std::optional<std::string> bytes(const Path& file) {
    std::ifstream input(file, std::ios::binary);
    if (!input) return {};
    std::array<char, 8192> data{};
    input.read(data.data(), data.size());
    if (input.bad() || !input.eof()) return {};
    return std::string(data.data(), static_cast<size_t>(input.gcount()));
}

struct ProfileSection {
    size_t start;
    size_t end;
    Fields fields;
};

ProfileSection readSection(std::string_view text) {
    ProfileSection result{text.npos, text.size(), {}};
    for (size_t at = 0; at < text.size();) {
        const auto eol = text.find('\n', at);
        const auto end = eol == text.npos ? text.size() : eol;
        const auto line = trimmed(text.substr(at, end - at));
        const auto next = eol == text.npos ? end : end + 1;
        if (line == header && result.start == text.npos) {
            result.start = at;
        } else if (result.start != text.npos && !line.empty()) {
            if (line.front() == '[') {
                result.end = at;
                break;
            }
            const auto eq = line.find('=');
            if (eq != text.npos && line.front() != ';' && line.front() != '#') {
                const auto key = std::string(trimmed(line.substr(0, eq)));
                const auto value = std::string(trimmed(line.substr(eq + 1)));
                if (!result.fields.emplace(key, value).second) {
                    throw std::runtime_error(l10n::textDuplicateSh3ProfileField() + key + ".");
                }
            }
        }
        at = next;
    }
    if (result.start == text.npos) throw std::runtime_error(l10n::textNoSh3BoatProfileFile());
    return result;
}

void write(const Path& path, const std::string& value) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.write(value.data(), static_cast<std::streamsize>(value.size()));
    out.close();
}

void log(const Path& file, const std::string& line) {
    SYSTEMTIME time{};
    GetSystemTime(&time);
    std::ofstream out(file, std::ios::app);
    out << std::setfill('0') << std::setw(2) << time.wHour << ':' << std::setw(2) << time.wMinute << ':'
        << std::setw(2) << time.wSecond << '.' << std::setw(3) << time.wMilliseconds << "Z " << line << '\n';
}

struct Target {
    Path file, temporary, rollback;
    FILETIME baseline{};
    std::string expected;
    std::optional<std::string> original;
    std::string generated, installed;
    bool changed = false;
};

FILETIME stamp(const Path& path) {
    WIN32_FILE_ATTRIBUTE_DATA attrs{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attrs)) return {};
    return attrs.ftLastWriteTime;
}

std::string generatedClass(Target& target) {
    const auto updated = stamp(target.file);
    if (CompareFileTime(&target.baseline, &updated) == 0) return {};
    const auto data = bytes(target.file);
    if (!data) return {};
    try {
        const auto fields = readSection(*data).fields;
        if (const auto type = fields.find("ClassName"); type != fields.end() &&
            fields.count("Z01") && fields.count("H01")) {
            target.generated = *data;
            return type->second;
        }
    } catch (const std::runtime_error&) {
        // The game can still be writing this file.
    }
    return {};
}

std::string equipmentDifferences(const Fields& seen, const Boat& expected) {
    std::string changed;
    for (size_t i = 0; i < expected.equipment.size(); ++i) {
        if (expected.equipment[i].empty()) continue;
        const auto field = seen.find(keys[i]);
        if (field == seen.end() || field->second != expected.equipment[i]) {
            if (!changed.empty()) changed += ',';
            changed += keys[i];
        }
    }
    return changed;
}

void replace(const Path& source, const Path& target, const Path* backup = nullptr) {
    if (!ReplaceFileW(target.c_str(), source.c_str(), backup ? backup->c_str() : nullptr, 0, nullptr, nullptr)) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), l10n::textWritingSh3Profile());
    }
}

} // namespace

bool Boat::operator==(const Boat& other) const {
    return name == other.name && type == other.type && equipment == other.equipment;
}

Boat readBoat(const Path& path) {
    if (_wcsicmp(path.extension().c_str(), L".psc") != 0) throw std::runtime_error(l10n::textSelectPscFileFromSh3Career());
    const auto file = bytes(path);
    if (!file) throw std::runtime_error(l10n::textNotReadPscFile());
    auto fields = readSection(*file).fields;
    Boat boat{fields["UnitName"], fields["ClassName"], {}};
    if (!validBoat(boat.name, boat.type)) throw std::runtime_error(l10n::textUnsupportedBoatNameOrClass());
    for (size_t i = 0; i < boat.equipment.size(); ++i) {
        auto& value = boat.equipment[i];
        const std::string_view key = keys[i];
        value = fields[keys[i]];
        if (key == "Z01" || key == "E01" || key == "E02") std::replace(value.begin(), value.end(), '\\', '/');
        if (!validEquipment(key, value)) {
            throw std::runtime_error(std::string(l10n::textUnsupportedPscEquipmentField()) + keys[i] + ".");
        }
    }
    return boat;
}

bool Score::operator==(const Score& other) const {
    return merchantTonnage == other.merchantTonnage && warshipTonnage == other.warshipTonnage &&
        renownHundredths == other.renownHundredths && merchants == other.merchants &&
        warships == other.warships && planes == other.planes;
}

bool Scoreboard::operator==(const Scoreboard& other) const {
    return host == other.host && guest == other.guest && others == other.others && lostBoats == other.lostBoats && journal == other.journal;
}

Score Scoreboard::total() const {
    Score result{};
    for (size_t i = 0; i < size(); ++i) {
        result.merchantTonnage += at(i).merchantTonnage;
        result.warshipTonnage += at(i).warshipTonnage;
        result.renownHundredths += at(i).renownHundredths;
        result.merchants += at(i).merchants;
        result.warships += at(i).warships;
        result.planes += at(i).planes;
    }
    return result;
}

bool validScore(const Score& score) {
    constexpr int maxTonnage = 10000000;
    constexpr int maxRenown = 100000000;
    return score.merchants >= 0 && score.merchants <= 4096 && score.warships >= 0 &&
        score.warships <= 4096 && score.planes >= 0 && score.planes <= 4096 &&
        score.merchantTonnage >= 0 && score.warshipTonnage >= 0 &&
        static_cast<std::int64_t>(score.merchantTonnage) + score.warshipTonnage <= maxTonnage &&
        score.renownHundredths >= -maxRenown && score.renownHundredths <= maxRenown;
}

bool samePatrol(const Exchange& first, const Exchange& second) {
    return first.id == second.id && first.revision == second.revision &&
        first.date == second.date && first.grid == second.grid && first.realism == second.realism && first.orders == second.orders &&
        first.equipmentMode == second.equipmentMode;
}

std::string encode(const Exchange& data) {
    if (!validExchange(data)) return {};
    std::ostringstream out;
    out << "P9 " << data.id << ' ' << data.revision << ' '
        << (data.date.empty() ? "~" : data.date) << ' ' << (data.grid.empty() ? "~" : data.grid) << ' '
        << data.installed << ' ' << data.armed << ' ' << std::quoted(data.boat.name) << ' ' << data.boat.type;
    for (const auto& value : data.boat.equipment) {
        out << ' ';
        if (value.empty()) out << '~';
        else if (value.find(' ') != value.npos) out << std::quoted(value);
        else out << value;
    }
    if (data.realism >= 0) out << " R" << data.realism;
    if (data.equipmentMode == EquipmentMode::mounts) out << " E1";
    if (data.equipmentMode == EquipmentMode::stock) out << " E2";
    if (data.orders != career::Orders::none)
        out << " Q1 " << data.progress.seconds << ' '
            << (data.progress.inside ? 2 : data.progress.located ? 1 : 0);
    if (!data.combatFrame.empty() && data.returnDate.empty()) out << " B " << std::quoted(data.combatFrame);
    if (!data.returnDate.empty()) out << ' ' << data.returnDate;
    if (data.scores) {
        if (data.scores->size() > 2) out << " N " << data.scores->size();
        writeScores(out, *data.scores);
    }
    const auto frame = out.str();
    return frame.size() <= maxCareerFrameSize ? frame : std::string{};
}

std::optional<Exchange> decode(std::string_view text) {
    if (text.size() > maxCareerFrameSize || text.rfind("P9 ", 0) != 0) return {};
    std::istringstream in{std::string(text.substr(3))};
    Exchange exchange;
    int installed = -1, armed = -1;
    if (!(in >> exchange.id >> exchange.revision >> exchange.date >> exchange.grid >> installed >> armed
          >> std::quoted(exchange.boat.name) >> exchange.boat.type) ||
        (installed != 0 && installed != 1) || (armed != 0 && armed != 1)) return {};
    if (exchange.date == "~") exchange.date.clear();
    if (exchange.grid == "~") exchange.grid.clear();
    exchange.installed = installed == 1;
    exchange.armed = armed == 1;
    for (auto& value : exchange.boat.equipment) {
        if (!(in >> std::quoted(value))) return {};
        if (value == "~") value.clear();
    }
    if (!(in >> std::ws).eof() && in.peek() == 'R') {
        std::string option;
        if (!(in >> option) || option.size() < 2 || option.size() > 7 ||
            option.find_first_not_of("0123456789", 1) != std::string::npos) return {};
        exchange.realism = std::stoi(option.substr(1));
    }
    if (!(in >> std::ws).eof() && in.peek() == 'E') {
        std::string token;
        if (!(in >> token) || (token != "E1" && token != "E2")) return {};
        exchange.equipmentMode = token == "E1" ? EquipmentMode::mounts : EquipmentMode::stock;
    }
    if (!(in >> std::ws).eof() && in.peek() == 'Q') {
        std::string tag;
        int status = -1;
        if (!(in >> tag >> exchange.progress.seconds >> status) || tag != "Q1" ||
            status < 0 || status > 2) return {};
        exchange.orders = career::Orders::patrol;
        exchange.progress.located = status != 0;
        exchange.progress.inside = status == 2;
    }
    if (!(in >> std::ws).eof() && in.peek() == 'B') {
        in.get();
        if (!(in >> std::quoted(exchange.combatFrame)) || exchange.combatFrame.size()>400 ||
            !(in >> std::ws).eof()) return {};
    }
    if (!(in >> std::ws).eof()) {
        if (!(in >> exchange.returnDate)) return {};
        if (!(in >> std::ws).eof()) {
            auto& scores = exchange.scores.emplace();
            size_t count = 2;
            if (in.peek() == 'N') {
                in.get();
                if (!(in >> count) || count < 3 || count > maxCaptains) return {};
            }
            scores.others.resize(count - 2);
            for (size_t i = 0; i < count; ++i) {
                auto* score = !i ? &scores.host : i == 1 ? &scores.guest : &scores.others[i-2];
                if (!(in >> score->merchantTonnage >> score->warshipTonnage >> score->renownHundredths)) return {};
            }
            if (!(in >> std::ws).eof() && in.peek() == 'C') {
                in.get();
                scores.journal=true;
                for (size_t i=0; i<count; ++i) {
                    auto& row=scores.at(i);
                    if (!(in >> row.merchants >> row.warships >> row.planes)) return {};
                }
            }
            if (!(in >> std::ws).eof()) {
                std::string tag;
                if (!(in >> tag >> scores.lostBoats) || tag != "L" || !scores.lostBoats) return {};
            }
        }
    }
    return (in >> std::ws).eof() && validExchange(exchange) ? std::optional{exchange} : std::nullopt;
}

namespace {

void writeReceipt(const Path& file, const std::string& content) {
    const auto existing = bytes(file);
    if (existing == content) return;
    if (existing) throw std::runtime_error(l10n::textDifferentRecordAlreadyExistsThisPatrol());

    const Path temp = file.wstring() + L"-" + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    write(temp, content);
    if (!MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_WRITE_THROUGH)) {
        const auto error = GetLastError();
        DeleteFileW(temp.c_str());
        if (bytes(file) == content) return;
        throw std::system_error(static_cast<int>(error), std::system_category(), l10n::textRecordingPatrolResults());
    }
}

} // namespace

void recordReturn(const Path& directory, const Exchange& patrol) {
    if (directory.empty() || patrol.returnDate.empty() || !validExchange(patrol)) {
        throw std::runtime_error(l10n::textInvalidReturnDateOrPatrol());
    }
    std::ostringstream line;
    line << "SH3COOP-RETURN-1 " << patrol.id << ' ' << patrol.revision << ' ' << patrol.grid << ' '
         << patrol.date << ' ' << patrol.returnDate << '\n';
    writeReceipt(directory / "return.state", line.str());
    if (patrol.orders == career::Orders::patrol) {
        const int seconds = patrol.progress.seconds;
        std::ostringstream result;
        result << "[Patrol]\nPatrolArea=" << patrol.grid << "\nSeconds=" << std::max(seconds, 0)
               << "\nReachGridObjCompleted=" << (seconds >= 0 ? "Yes" : "No")
               << "\nPatrolGridObjCompleted=" << (seconds == career::patrolSeconds ? "Yes" : "No") << '\n';
        writeReceipt(directory / "patrol.state", result.str());
    }
}

void recordScores(const Path& directory, const Exchange& patrol) {
    if (directory.empty() || !patrol.scores || !validExchange(patrol)) {
        throw std::runtime_error(l10n::textInvalidPatrolResultsOrDate());
    }
    recordReturn(directory, patrol);
    std::ostringstream line;
    if (patrol.scores->size() > 2) line << "SH3COOP-SCORES-2 " << patrol.scores->size() << ' ';
    else line << "SH3COOP-SCORES-1 ";
    line << patrol.id << ' ' << patrol.revision << ' ' << patrol.grid << ' '
         << patrol.date << ' ' << patrol.returnDate;
    writeScores(line, *patrol.scores);
    line << '\n';
    writeReceipt(directory / "results.state", line.str());
}

std::string applyBoat(std::string_view generated, const Boat& boat, std::string_view date, std::string_view grid) {
    if (!validBoat(boat) || !validDeparture(date, grid)) {
        throw std::runtime_error(l10n::textCheckBoatDateHostGrid());
    }
    const auto section = readSection(generated);
    if (const auto type = section.fields.find("ClassName"); type == section.fields.end() || type->second != boat.type) throw std::runtime_error(l10n::textLobbyBoatClassDiffersFromProfile());
    Fields revisions{{"UnitName", boat.name}};
    for (size_t i = 0; i < boat.equipment.size(); ++i) {
        if (!boat.equipment[i].empty()) revisions[keys[i]] = boat.equipment[i];
    }
    if (!date.empty()) {
        const auto field = [&](size_t offset, size_t width) {
            return std::to_string(std::stoi(std::string(date.substr(offset, width))));
        };
        revisions["CrtYear"] = field(0, 4);
        revisions["CrtMonth"] = field(4, 2);
        revisions["CrtDay"] = field(6, 2);
        revisions["CrtHour"] = field(8, 2);
        revisions["CrtMin"] = field(10, 2);
        revisions["PatrolArea"] = grid;
    }
    std::string output(generated.substr(0, section.start));
    for (auto at = section.start; at < section.end;) {
        const auto newline = generated.find('\n', at);
        const auto next = newline == generated.npos ? section.end : newline + 1;
        const auto raw = generated.substr(at, next - at);
        const auto line = trimmed(raw.substr(0, raw.find('\n')));
        const auto equal = line.find('=');
        const auto key = std::string(trimmed(line.substr(0, equal)));
        const auto entry = revisions.find(key);
        if (equal != line.npos && entry != revisions.end()) {
            output += key + '=' + entry->second + "\r\n";
            revisions.erase(entry);
        } else {
            output += raw;
        }
        at = next;
    }
    if (!output.empty() && output.back() != '\n') output += "\r\n";
    for (const auto& [key, value] : revisions) output += key + '=' + value + "\r\n";
    output += "\r\n";
    output += generated.substr(section.end);
    return output;
}

Startup::~Startup() { cancel(); }

Status Startup::status() const {
    const std::lock_guard lock(mutex_);
    return status_;
}

void Startup::publish(State state, std::string detail) {
    const std::lock_guard lock(mutex_);
    status_.state = state;
    status_.detail = std::move(detail);
}

bool Startup::followHost(DWORD pid, const Path& config, const Path& logFolder,
                         const std::optional<Exchange>& host, const std::optional<Boat>& guest,
                         const Fleet& boats, size_t localSlot, const std::string& missionPacket) {
    if (!host) return false;
    if (!host->installed || !host->armed || !host->returnDate.empty()) {
        guestRequest_.reset();
        return false;
    }
    const auto state = status().state;
    if (!pid || !guest || state == State::waiting || state == State::applied ||
        (guestRequest_ && samePatrol(*guestRequest_, *host))) return false;
    arm(pid, config, logFolder, *host, *guest, true, boats, localSlot, missionPacket);
    guestRequest_ = *host;
    observePeer(host);
    return true;
}

void Startup::observePeer(const std::optional<Exchange>& peer) {
    peerReady_ = plan_ && peer && peer->armed && samePatrol(*plan_, *peer) &&
        peer->installed == guestSide_ && peer->boat == peerBoat_;
}

bool Startup::armedFor(const Exchange& mission) const {
    const auto state = status().state;
    return plan_ && samePatrol(*plan_, mission) && (state == State::waiting || state == State::applied);
}

bool Startup::appliedFor(const Exchange& mission) const {
    return applied_ && plan_ && status().state != State::failed && samePatrol(*plan_, mission);
}

void Startup::cancel() {
    stop_ = true;
    peerReady_ = false;
    if (worker_.joinable()) worker_.join();
}

Fleet missionProfiles(Fleet fleet, EquipmentMode mode) {
    std::vector<std::string> names;
    for (const auto& boat : fleet) names.push_back(boat.name);
    names = career::unitNames(std::move(names));
    for (size_t i = 0; i < fleet.size(); ++i) {
        auto& boat = fleet[i];
        boat.name = names[i];
        // Empty means preserve SH3's generated field. "NULL" explicitly removes
        // a device. Never combine one saved sensor slot with the LAN set.
        if (mode == EquipmentMode::mounts)
            std::fill(boat.equipment.begin() + 9, boat.equipment.end(), std::string{});
        else if (mode == EquipmentMode::stock) boat.equipment = {};
    }
    return fleet;
}

Fleet profilePlan(const Fleet& boats, size_t localSlot) {
    if (boats.size() < 2 || boats.size() > maxCaptains || localSlot >= boats.size() ||
        !std::all_of(boats.begin(), boats.end(), [](const Boat& b){ return validBoat(b); }))
        throw std::runtime_error(l10n::textCheckRosterSh3LobbySlot());
    Fleet result{boats[localSlot]};
    result.insert(result.end(), boats.begin(), boats.end());
    return result;
}

void Startup::arm(DWORD pid, const Path& config, const Path& logFolder, const Exchange& host,
                  const Boat& guest, bool guestSide, const Fleet& roster, size_t localSlot, const std::string& missionPacket) {
    if (status().state == State::waiting || status().state == State::applied) {
        throw std::runtime_error(l10n::textProfileSubstitutionAlreadyRunningThisGame());
    }
    requireGame(pid, gameProcesses());
    if (!validExchange(host) || !validBoat(guest) || !std::filesystem::is_directory(config)) {
        throw std::runtime_error(l10n::textCheckBoatProfilesSh3DocumentsFolder());
    }
    const auto fleet = roster.empty() ? Fleet{host.boat, guest} : roster;
    const auto slot = guestSide ? localSlot : 0;
    auto boats = profilePlan(fleet, slot);
    if (!(boats[1] == host.boat) || !(boats[guestSide ? 0 : 2] == guest))
        throw std::runtime_error(l10n::textBoatSelectionChangedPreparePatrolAgain());
    if (host.orders == career::Orders::patrol)
        boats = profilePlan(missionProfiles(fleet, host.equipmentMode), slot);
    cancel();
    stop_ = false;
    applied_ = false;
    running_ = false;
    endRealism_ = false;
    std::filesystem::create_directories(logFolder);
    const auto suffix = L".coop-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const auto tag = (guestSide ? "guest-" : "host-") + host.id + "-" + std::to_string(host.revision) +
        "-" + std::to_string(GetTickCount64());
    const auto evidence = logFolder / tag;
    std::filesystem::create_directory(evidence);
    const auto journal = evidence / "launch.log";
    std::vector<std::wstring> names{L"PlayerSettings.cfg"};
    for (size_t i = 1; i < boats.size(); ++i)
        names.push_back(L"PlayerSettings" + std::to_wstring(i-1) + L".cfg");
    std::vector<Target> targets;
    for (size_t i = 0; i < names.size(); ++i) {
        Target target;
        target.file = config / names[i];
        target.temporary = target.file.wstring() + suffix + L".tmp";
        target.rollback = target.file.wstring() + suffix + L".bak";
        target.baseline = stamp(target.file);
        target.expected = boats[i].type;
        target.original = bytes(target.file);
        if (GetFileAttributesW(target.file.c_str()) != INVALID_FILE_ATTRIBUTES && !target.original) {
            throw std::runtime_error(l10n::textSh3ProfileFileBusyOrHas());
        }
        if (target.original) write(evidence / (std::wstring(names[i]) + L".original"), *target.original);
        targets.push_back(std::move(target));
    }
    // Each PC has its own local crew. Never install a remote captain's
    // presets just because their numbered profile has the same hull class.
    const bool stock = host.equipmentMode == EquipmentMode::stock;
    log(journal, std::string("equipment_mode=") + (stock ? "stock" :
        host.equipmentMode == EquipmentMode::mounts ? "mounts_emblems" : "full"));
    auto armament = stock ? nullptr : std::make_unique<LobbyArmament>(pid, boats.front(), journal);
    plan_ = host;
    guestSide_ = guestSide;
    peerBoat_ = guestSide ? host.boat : guest;
    {
        const std::lock_guard lock(mutex_);
        status_ = {State::waiting, stock ? l10n::textUsingDefaultSh3Equipment() : armament->active()
            ? l10n::textAaStationsPreparedReselectClassSh3()
            : l10n::textOnlyProfileTransferAvailableAaSetup(), journal};
    }
    const bool verifiedLobby = share::lobbyMatches(config, missionPacket);
    worker_ = std::thread([this, pid, host, boats, targets = std::move(targets), evidence, journal,
                           config, missionPacket, verifiedLobby, armament = std::move(armament)]() mutable {
        try {
            Handle game(OpenProcess(SYNCHRONIZE, FALSE, pid));
            if (!game.get()) throw std::runtime_error(l10n::textSh3ClosedOrUnavailable());
            const auto gameOpen = [&] { return WaitForSingleObject(game.get(), 0) == WAIT_TIMEOUT; };
            log(journal, "armed pid=" + std::to_string(pid) + (host.date.empty() ? " mode=multiplayer" :
                " mode=career date=" + host.date + " grid=" + host.grid));
            std::optional<realism::Match> settings;
            auto logMask = [&](const char* phase, int value) {
                log(journal, std::string("realism phase=") + phase + " mask=" + std::to_string(value) +
                    " LimitedBatteries=" + (value < 0 ? "unknown" : value & 1 ? "true" : "false") +
                    " requested=" + std::to_string(host.realism));
            };
            try {
                settings.emplace(pid, host.realism);
                logMask("lobby", settings->current());
            } catch (const std::exception& error) {
                log(journal, std::string("realism unavailable: ") + error.what());
            }
            const auto deadline = Clock::now() + 10min;
            bool matched = false;
            while (!stop_ && gameOpen() && Clock::now() < deadline) {
                std::vector<std::string> written(targets.size());
                for (size_t i = 0; i < targets.size(); ++i) written[i] = generatedClass(targets[i]);
                if (std::all_of(written.begin(), written.end(), [](const auto& type) { return !type.empty(); })) {
                    for (size_t i = 0; i < targets.size(); ++i) {
                        if (written[i] != targets[i].expected) {
                            throw std::runtime_error(l10n::textClass() + targets[i].file.filename().string() +
                                ": " + written[i] + l10n::textThisSlotSelect() + targets[i].expected + ".");
                        }
                    }
                    matched = true;
                    break;
                }
                std::this_thread::sleep_for(20ms);
            }
            if (!matched) {
                if (stop_) {
                    publish(State::finished, l10n::textProfileSubstitutionCancelled());
                    log(journal, "cancelled");
                    return;
                }
                throw std::runtime_error(l10n::textNoLaunchWithExpectedClassesAll());
            }
            for (size_t i = 0; i < targets.size(); ++i) {
                auto& target = targets[i];
                target.installed = applyBoat(target.generated, boats[i], host.date, host.grid);
                write(target.temporary, target.installed);
            }
            for (auto& target : targets) {
                if (bytes(target.file) != std::optional{target.generated}) {
                    throw std::runtime_error(l10n::textSh3ProfileChangedAgainBeforeBe());
                }
            }
            if (stop_) throw std::runtime_error(l10n::textProfileSubstitutionCancelled());
            if (!peerReady_) {
                log(journal, "startup_blocked peer_not_armed");
                throw std::runtime_error(l10n::textSomePanelsDidNotConfirmTheir());
            }
            if (verifiedLobby && !share::lobbyMatches(config, missionPacket))
                throw std::runtime_error(l10n::textAnotherSh3ScenarioSelectedSetupCancelled());
            for (auto& target : targets) {
                replace(target.temporary, target.file, &target.rollback);
                target.changed = true;
            }
            // Only a verified start with all players ready may change gameplay.
            // Recheck on load because SH3 can overwrite the lobby settings again.
            int lastMask = -2, attempts = 0;
            constexpr int maxAttempts = 4; // Never fight a continuously changing preset.
            auto checkUntil = Clock::now() + 90s;
            bool seenRunning = false;
            auto checkSettings = [&] {
                if (!settings) return;
                const auto now = Clock::now();
                const bool firstTick = running_ && !seenRunning;
                if (firstTick) {
                    seenRunning = true;
                    checkUntil = now + 2s;
                }
                int value = settings->current();
                if (firstTick || lastMask != value) {
                    logMask(firstTick ? "running" : lastMask == -2 ? "loading" : "changed", value);
                }
                if (!stop_ && !endRealism_ && now < checkUntil && attempts < maxAttempts && host.realism >= 0 &&
                    value >= 0 && value != host.realism && (firstTick || lastMask != value)) {
                    ++attempts;
                    const bool ok = settings->sync(value);
                    value = settings->current();
                    logMask(ok ? "applied" : "write_failed", value);
                }
                if (value != lastMask) {
                    const std::lock_guard lock(mutex_);
                    status_.liveRealism = value;
                    lastMask = value;
                }
            };
            auto releaseSettings = [&] {
                if (!settings) return;
                const bool restored = settings->restore();
                logMask(restored ? "released" : "restore_skipped", settings->current());
                settings.reset();
                const std::lock_guard lock(mutex_);
                status_.liveRealism = -1;
                status_.realismReleased = true;
            };
            checkSettings();
            applied_ = true;
            // Inspect the untouched local profile, not the file our fallback just installed.
            const auto generated = readSection(targets.front().generated).fields;
            std::string mismatch;
            for (size_t i = 0; i < 7; ++i) {
                if (boats.front().equipment[i].empty()) continue;
                const auto found = generated.find(keys[i]);
                if (found != generated.end() && found->second == boats.front().equipment[i]) continue;
                if (!mismatch.empty()) mismatch += ',';
                mismatch += keys[i];
            }
            log(journal, "armament generated_local=" + (!armament ? std::string("stock") : mismatch.empty() ? std::string("match") : "different fields=" + mismatch));
            publish(State::applied, !armament ? l10n::textDefaultSh3LoadoutWithOriginalTower() : mismatch.empty()
                ? l10n::textSh3CreatedExpectedTowerGunsCheck()
                : l10n::textOriginalSh3WeaponsDifferProfilesApplied());
            const auto releaseBy = Clock::now() + 90s;
            for (size_t i = 0; i < targets.size(); ++i) {
                const auto& target = targets[i];
                log(journal, "installed " + target.file.filename().string() + " " + boats[i].type + " " + boats[i].name);
                const auto source = readSection(target.generated).fields;
                const auto changes = equipmentDifferences(source, boats[i]);
                log(journal, "equipment_changes " + target.file.filename().string() +
                    " fields=" + (changes.empty() ? "none" : changes));
                write(evidence / (target.file.filename().wstring() + L".generated"), target.generated);
                write(evidence / (target.file.filename().wstring() + L".applied"), target.installed);
            }
            std::vector<bool> rewriteLogged(targets.size());
            const bool canReload = !missionPacket.empty() && std::any_of(targets.begin(), targets.end(),
                [](const Target& t){ return t.generated != t.installed; });
            bool reportedMismatch = false;
            while (!stop_ && gameOpen()) {
                // Keep the presets only through initialisation. A stale menu
                // clock cannot release them until it actually advances.
                if (armament && armament->active() && (running_ || Clock::now() >= releaseBy)) armament->restore();
                if (endRealism_) releaseSettings();
                else checkSettings();
                // Restarting the same LAN match regenerates the entire stock profile set.
                // Never overwrite one changed field, a different lobby or another fleet.
                if (canReload && peerReady_ &&
                    std::all_of(targets.begin(), targets.end(), [](const Target& t) {
                        return bytes(t.file) == std::optional{t.generated};
                    })) {
                    if (share::lobbyMatches(config, missionPacket)) {
                        for (const auto& target : targets) write(target.temporary, target.installed);
                        for (const auto& target : targets) {
                            if (stop_ || !peerReady_ || bytes(target.file) != std::optional{target.generated})
                                throw std::runtime_error(l10n::textRosterChangedReload());
                            replace(target.temporary, target.file);
                        }
                        rewriteLogged.assign(targets.size(), false);
                        reportedMismatch = false;
                        if (settings) {
                            lastMask = -2;
                            attempts = 0;
                            checkUntil = Clock::now() + 90s;
                            checkSettings();
                        }
                        log(journal, "reapplied matching_lobby all_profiles");
                        publish(State::applied, l10n::textMissionRestartedProfilesRestored());
                    } else if (!reportedMismatch) {
                        releaseSettings();
                        log(journal, "reload_skipped different_lobby");
                        reportedMismatch = true;
                    }
                }
                for (size_t i = 0; i < targets.size(); ++i) {
                    const auto& target = targets[i];
                    if (rewriteLogged[i]) continue;
                    const auto current = bytes(target.file);
                    if (!current || *current == target.installed) continue;
                    try {
                        const auto changed = equipmentDifferences(readSection(*current).fields, boats[i]);
                        if (changed.empty()) continue;
                        const auto name = target.file.filename();
                        write(evidence / (name.wstring() + L".rewritten"), *current);
                        log(journal, "equipment_rewritten " + name.string() + " fields=" + changed);
                        rewriteLogged[i] = true;
                        publish(State::applied, l10n::textSh3RewroteEquipmentFieldsOpenLaunch());
                    } catch (const std::runtime_error&) {
                        // A file that is still being written can be checked on the next pass.
                    }
                }
                std::this_thread::sleep_for(80ms);
            }
            if (!gameOpen()) {
                for (auto& target : targets) {
                    if (bytes(target.file) != std::optional{target.installed}) continue;
                    if (target.original) {
                        write(target.temporary, *target.original);
                        replace(target.temporary, target.file);
                    } else if (!DeleteFileW(target.file.c_str())) {
                        throw std::runtime_error(l10n::textNotRemoveTemporarySh3Profile());
                    }
                    log(journal, "restored " + target.file.filename().string());
                }
            } else {
                releaseSettings();
                log(journal, "panel closed while game was running; originals retained in log folder");
            }
            publish(State::finished, l10n::textCheckCompleteLogSaved());
        } catch (const std::exception& e) {
            if (armament) armament->restore();
            for (const auto& target : targets) {
                if (target.changed && bytes(target.file) == std::optional{target.installed}) {
                    if (!MoveFileExW(target.rollback.c_str(), target.file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                        log(journal, "rollback failed for " + target.file.filename().string());
                    }
                }
            }
            log(journal, std::string("failed ") + e.what());
            publish(State::failed, e.what());
        }
        for (const auto& target : targets) {
            DeleteFileW(target.temporary.c_str());
            if (!target.changed || bytes(target.file) != std::optional{target.installed}) DeleteFileW(target.rollback.c_str());
        }
    });
}

} // namespace sh3::patrol
