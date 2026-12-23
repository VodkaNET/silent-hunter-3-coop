#define NOMINMAX
#include "ui_text.h"
#include "career_return.h"
#include "port_config.h"
#include "patrol_share.h"
#include <algorithm>
#include <cmath>
#include <sstream>

namespace sh3::patrol {
namespace {
using namespace cfg;
using std::string;
using std::to_string;
namespace fs = std::filesystem;

void check(bool valid, const char* message = l10n::textIncompatibleOrIncompletePatrolReport()) {
    if (!valid) throw std::runtime_error(message);
}

string read(const Path& f) {
    std::ifstream in(f, std::ios::binary | std::ios::ate);
    const auto size = in.tellg();
    check(in && size > 0 && size <= 4 * 1024 * 1024, l10n::textSaveOrPatrolResultsFileNot());
    string data(static_cast<size_t>(size), '\0');
    in.seekg(0);
    check(bool(in.read(data.data(), data.size())));
    return data;
}

void store(const Path& f, const string& data) {
    std::ofstream out(f, std::ios::binary | std::ios::trunc);
    out.write(data.data(), data.size());
    out.close();
    check(bool(out), l10n::textNotWriteCareerCopy());
}

// Preserve line endings, legacy Cyrillic bytes, field order and unknown mod fields.
string edit(const string& data, const Config& edits) {
    std::istringstream input(data);
    string result, section;
    auto pending = edits;
    for (string line; std::getline(input, line);) {
        const auto text = trim(line);
        if (!text.empty() && text.front() == '[' && text.back() == ']') section = text.substr(1, text.size() - 2);
        const auto eq = line.find('=');
        if (eq != string::npos && edits.count(section)) {
            const auto key = trim(line.substr(0, eq));
            const auto& row = edits.at(section);
            if (row.count(key)) {
                check(pending[section].erase(key) == 1, l10n::textDuplicateFieldSave());
                line = line.substr(0, eq + 1) + row.at(key) + (line.back() == '\r' ? "\r" : "");
            }
        }
        result += line + "\n";
    }
    for (const auto& pair : pending)
        if (!pair.second.empty())
            throw std::runtime_error(l10n::textMissingField() + pair.first + " / " + pair.second.begin()->first);
    return result;
}

string clone(const string& data, const string& from, const string& to, const Fields& changes) {
    const auto header = "[" + from + "]";
    const auto pos = data.find(header);
    check(pos != string::npos && data.find(header, pos + 1) == string::npos);
    const auto block = data.substr(pos, data.find("\n[", pos) - pos);
    return "\r\n[" + to + "]" + edit(block, {{from, changes}}).substr(header.size());
}

void setDate(Fields& row, const string& key, const string& date, bool time) {
    int pos = 0;
    for (const auto part : {"Year", "Month", "Day", "Hour", "Min"}) {
        const int length = pos ? 2 : 4;
        row[key + part] = to_string(std::stoi(date.substr(pos, length)));
        pos += length;
        if (!time && pos == 8) break;
    }
}

Exchange receipt(const Path& logs, bool guest, ReturnPlan& plan) {
    const auto saved = read(logs / "results.state");
    plan.receipt = saved;
    std::istringstream in(saved);
    string tag, id, grid, start, end;
    int count = 2, revision = 0;
    in >> tag;
    if (tag == "SH3COOP-SCORES-2") {
        in >> count;
        check(count >= 3 && count <= 8);
    } else
        check(tag == "SH3COOP-SCORES-1");
    check(bool(in >> id >> revision >> grid >> start >> end));
    const auto prefix = id + " " + to_string(revision) + " " + grid + " " + start + " " + end;
    check(read(logs / "return.state") == "SH3COOP-RETURN-1 " + prefix + "\n", l10n::textReturnDateDiffersFromReport());
    const auto orders = parse(logs / "patrol.state").at("Patrol");
    const auto seconds = number(orders, "Seconds");
    const auto reached = field(orders, "ReachGridObjCompleted");
    check(field(orders, "PatrolArea") == grid && seconds >= 0 && seconds <= career::patrolSeconds &&
          (reached == "Yes" || (reached == "No" && !seconds)) &&
          field(orders, "PatrolGridObjCompleted") == (seconds == career::patrolSeconds ? "Yes" : "No"));
    plan.seconds = reached == "Yes" ? seconds : -1;
    std::istringstream log(read(logs / "patrol.log"));
    for (string line; std::getline(log, line);) {
        string stamp, slot, side;
        std::istringstream row(line);
        if (!(row >> stamp >> slot >> side) || side != "local" || slot.rfind("slot=", 0) != 0) continue;
        check(!plan.slot && slot.size() == 6 && slot[5] >= '1' && slot[5] < '1' + count);
        plan.slot = slot[5] - '0';
    }
    check(plan.slot && (plan.slot > 1) == guest, l10n::textSelectPanelLog());
    const auto file = plan.slot == 1   ? "host.state"
                      : plan.slot == 2 ? "guest.state"
                                       : "guest-" + to_string(plan.slot - 1) + ".state";
    const auto profile = read(logs / "departure" / file);
    string scores;
    std::getline(in, scores);
    check((in >> std::ws).eof());
    // Reuse the LAN decoder to validate the date, crew count, amounts and loss mask.
    const auto parsed = decode(profile + " " + end + (count == 2 ? "" : " N " + to_string(count)) + scores);
    check(parsed && parsed->orders == career::Orders::patrol && parsed->id == id && parsed->revision == revision &&
              parsed->grid == grid && parsed->date == start && parsed->returnDate == end && parsed->scores &&
              parsed->scores->size() == static_cast<size_t>(count),
          l10n::textDepartureResultsDoNotMatch());
    plan.name = "COOP_" + id.substr(0, 9);
    plan.start = start;
    plan.end = end;
    plan.grid = grid;
    plan.score = parsed->scores->at(plan.slot - 1);
    plan.lost = (parsed->scores->lostBoats & (1u << (plan.slot - 1))) != 0;
    plan.boat = parsed->boat.name;
    plan.counts = parsed->scores->journal ? combat::Counts{plan.score.merchants,plan.score.warships} :
        combat::confirmed(logs / "combat.tsv", *parsed, plan.slot);
    return *parsed;
}

void nextOrder(ReturnPlan& plan, const Fields& patrol, const Fields& flotilla) {
    string flot, period, hull;
    int latest = 0, matching = 0;
    const int month = std::stoi(plan.nextDate.substr(4, 2));
    const int when = std::stoi(plan.nextDate.substr(0, 6));
    for (int i = 0; i < 100; ++i) {
        const auto key = "Flotilla" + to_string(i);
        if (flotilla.count(key) && field(flotilla, key) == field(patrol, "Flotilla")) {
            flot = to_string(i);
            break;
        }
    }
    check(!flot.empty(), l10n::textCareerFlotillaMissingFromFlotillaCfg());
    const auto dates = number(flotilla, "NbDate" + flot);
    check(dates > 0 && dates <= 100);
    for (int j = 0; j < dates; ++j) {
        const auto key = flot + to_string(j);
        const auto at = 100LL * number(flotilla, "Date" + key) + number(flotilla, "Month" + key);
        if (at > when || at <= 0) continue;
        if (at > latest) {
            period = key;
            latest = static_cast<int>(at);
        }
        if (at > matching && field(flotilla, "TypeSub" + key) == field(patrol, "SubType") &&
            field(flotilla, "VersionSub" + key) == field(patrol, "SubVersion")) {
            hull = key;
            matching = static_cast<int>(at);
        }
    }
    check(!period.empty(), l10n::textNoFlotillaOrdersThisDate());
    static const char* months[]{"Jan",  "Febr", "March", "April", "May", "June",
                                "July", "Aug",  "Sept",  "Oct",   "Nov", "Dec"};
    std::vector<string> grids;
    for (int i = 0; i < 100; ++i) {
        const auto key = months[month - 1] + period + suffix(i).substr(1);
        const auto it = flotilla.find(key);
        if (it != flotilla.end() && it->second != plan.grid && career::station(it->second))
            grids.push_back(it->second);
    }
    // All clients with the same fleet calendar and SH3 data use the same seed.
    check(!grids.empty(), l10n::textNoMatchingGridFlotillaCfg());
    plan.nextGrid = grids[std::stoul(plan.name.substr(5, 7), nullptr, 16) % grids.size()];
    if (!plan.lost) return;
    if (hull.empty()) hull = period;
    std::vector<string> names;
    for (int i = 0; i < 10; ++i) {
        const auto it = flotilla.find("Name" + hull + to_string(i));
        if (it != flotilla.end() && it->second != plan.boat && it->second.rfind("U-", 0) == 0)
            names.push_back(it->second);
    }
    check(!names.empty(), l10n::textNoReplacementBoatNumberThisFlotilla());
    plan.replacement = names[(plan.slot - 1) % names.size()];
}

struct Changes {
    Fields current, gear, completed, next;
    Config crew;
};

Changes rewards(ReturnPlan& plan, const Config& basic, const Fields& current, const Fields& gear, const Fields& order,
                const Config& roster) {
    Changes out;
    auto& p = out.completed;
    auto& now = out.current;
    auto& next = out.next;
    const auto& score = plan.score;
    const auto tons = score.merchantTonnage + score.warshipTonnage;
    const auto points = score.renownHundredths / 100.;
    // SH3 stores the whole pre-departure balance in Patrols_0 and only
    // this patrol's earnings in Patrols. Never credit a shared team total.
    const auto balance = number<double>(order, "DeltaRenown");
    plan.balance = balance + points;
    const auto experience = number<double>(gear, "Experience") + std::max(0., points);
    check(std::isfinite(plan.balance) && std::abs(plan.balance) < 1e9 && std::isfinite(experience) &&
              std::abs(experience) < 1e9,
          l10n::textCheckCareerBalance());
    now["PlayerName"] = out.gear["PlayerName"] = plan.name;
    now["Renown"] = out.gear["Renown"] = next["DeltaRenown"] = to_string(plan.balance);
    now["Experience"] = out.gear["Experience"] = to_string(experience);
    // Co-op uses the local positive score as XP, with installed medal thresholds.
    const auto& thresholds = basic.at("PLAYER_RENOWN");
    for (int i = 0; i < 7; ++i) {
        const auto key = "Medal" + to_string(i);
        const auto threshold = number(thresholds, "MedalScore" + to_string(i));
        if (points > 0 && threshold > 0 && experience >= threshold && field(gear, key) == "-1") {
            now[key] = out.gear[key] = to_string(i + 4);
            ++plan.medals;
        }
    }
    const auto& rules = basic.at("MEDALS_CREW");
    auto award = [&](const char* key, const char* rule, int amount) {
        const auto step = number(rules, rule);
        check(step > 0, l10n::textInvalidAwardThresholdBasicCfg());
        const int earned = std::max(0, amount) / step;
        const auto available = number(order, key);
        check(available >= 0 && available <= 10000 && earned <= 10000);
        p[key] = next[key] = to_string(available + earned);
        return earned;
    };
    plan.badges = award("NbMedalsFront", "SunkInPatrol", tons);
    plan.crosses = award("NbMedals2ndCross", "RenownStep2ndClass", tons);
    award("NbMedals1stCross", "SunkInPatrol1stClass", tons);
    award("NbMedalsGerman", "SunkInPatrolGerman", tons);
    award("NbMedalsKnights", "SunkInPatrolKnights", tons);
    award("NbMedalsUboat", "RenownStep", score.renownHundredths / 100);
    for (const auto& [section, member] : roster) {
        if (section.rfind("CREW_MEMBER_", 0) || number(member, "NrComp") < 0) continue;
        const auto n = number(member, "Patrols");
        check(n >= 0 && n < 10000);
        out.crew[section]["Patrols"] = to_string(n + 1);
        ++plan.crew;
    }
    check(plan.crew > 0, l10n::textPreDepartureCrewNotFound());
    p["AssignQual"] = next["AssignQual"] = "Yes";
    p["PatrolNumber"] = to_string(plan.index);
    p["DeltaRenown"] = to_string(points);
    p["TonnageSunk"] = to_string(double(tons));
    p["MerchantTonnageSunk"] = to_string(double(score.merchantTonnage));
    p["WarshipTonnageSunk"] = to_string(double(score.warshipTonnage));
    // Journal receipts already contain the personal tonnes and renown.
    const auto addCount = [&](const char* patrolKey, const char* totalKey, int count) {
        if (!count) return;
        if (order.count(patrolKey)) p[patrolKey] = to_string(count);
        if (current.count(totalKey))
            now[totalKey] = to_string(number(current, totalKey) + static_cast<long long>(count));
    };
    addCount("PlanesDownNb", "PlanesDownNb", score.planes);
    addCount("ShipsSunkNb", "ShipsSunkNb", plan.counts.merchant + plan.counts.warship);
    addCount("MerchantShipsSunkNb", "MerchantTotalShipsSunk", plan.counts.merchant);
    addCount("WarShipsSunkNb", "WarshipsTotalShipsSunk", plan.counts.warship);
    p["NbDaysInBase"] = "0";
    p["ReachGridObjCompleted"] = plan.seconds >= 0 ? "Yes" : "No";
    p["PatrolGridObjCompleted"] = plan.seconds == career::patrolSeconds ? "Yes" : "No";
    p["CompletedPatrol"] = plan.seconds == career::patrolSeconds && !plan.lost ? "Yes" : "No";
    p["HullIntegrity"] = plan.lost ? "0.000000" : "100.000000";
    setDate(p, "Start", plan.start, true);
    setDate(p, "End", plan.end, true);
    setDate(next, "Start", plan.end, true);
    next["PatrolArea"] = plan.nextGrid;
    next["NbDaysInBase"] = field(basic.at("TIME"), "NbDaysInBase");
    next["SubName"] = plan.lost ? plan.replacement : plan.boat;
    next["NbSaves"] = "0";
    next["CompletedPatrol"] = next["ReachGridObjCompleted"] = next["PatrolGridObjCompleted"] = "No";
    next["HullIntegrity"] = "100.000000";
    now["Patrols"] = to_string(plan.index + 1);
    setDate(now, "Crt", plan.end, false);
    now["TonnageSunk"] = to_string(number<double>(current, "TonnageSunk") + tons);
    now["MerchantTotalTonnage"] = to_string(number<double>(current, "MerchantTotalTonnage") + score.merchantTonnage);
    now["WarshipsTotalTonnage"] = to_string(number<double>(current, "WarshipsTotalTonnage") + score.warshipTonnage);
    const int flotillas = number(current, "NbFlot");
    check(flotillas >= 1 && flotillas < 100);
    const auto fk = "NbPatrolsInFlotilla" + to_string(flotillas - 1);
    now[fk] = to_string(number(current, fk) + 1LL);
    // Keep the personal equipment selected before sailing, including torpedo slots.
    for (const auto& [key, value] : gear) {
        const auto live = current.find(key);
        if (live == current.end() || now.count(key) || live->second == value) continue;
        if (key.size() == 3 || key.find("Upg") != string::npos || !key.rfind("Fore", 0) || !key.rfind("Aft", 0) ||
            key == "Decoy_LauncherUpg")
            now[key] = value;
    }
    now["SubType"] = field(order, "SubType");
    now["SubVersion"] = field(order, "SubVersion");
    return out;
}

void generate(const Path& root, ReturnPlan& plan, bool write) {
    const auto curr = parse(root / "Careers.cfg"), gears = parse(root / "Careers_0.cfg");
    const auto orders = parse(root / "Patrols_0.cfg"), history = parse(root / "Patrols.cfg");
    const auto& current = curr.at("CAREER 000");
    const int n = number(current, "Patrols");
    check(n >= 1 && n < 999 && number(history.at("INIT"), "Patrols") == n && current.at("Finished") == "false" &&
              current.at("WarOver") == "false",
          l10n::textActiveCareerWithReturnBaseRequired());
    plan.index = n;
    const auto careerKey = "CAREER " + suffix(n), patrolKey = "PATROL " + suffix(n);
    const auto nextCareer = "CAREER " + suffix(n + 1), nextPatrol = "PATROL " + suffix(n + 1);
    check(!gears.count(nextCareer) && !orders.count(nextPatrol) && !history.count(patrolKey) &&
              gears.count(careerKey) && orders.count(patrolKey) && history.count("PATROL " + suffix(n - 1)),
          l10n::textSelectLatestOpenDepartureOrderFrom());
    const auto& order = orders.at(patrolKey);
    const auto& gear = gears.at(careerKey);
    check(number(order, "EndYear") == 0 && number<double>(order, "TonnageSunk") == 0 &&
              number(order, "ShipsSunkNb") == 0 && field(order, "Flotilla") == field(current, "CrtFlotilla"),
          l10n::textCheckLastOrderFlotilla());
    const auto basic = parse(plan.game / "data/Cfg/Basic.cfg");
    Fields calendar;
    setDate(calendar, "Start", plan.end, true);
    plan.nextDate = date(calendar, "Start", number(basic.at("TIME"), "NbDaysInBase"));
    nextOrder(plan, order, parse(plan.game / "data/Cfg/Flotilla.cfg").at("Flotilla"));
    const auto crewFile = root / ("Crew_Career_" + to_string(n) + "0.cfg");
    auto changes = rewards(plan, basic, current, gear, order, parse(crewFile));
    if (!write) return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    for (auto* row : {&changes.completed, &changes.next}) {
        if (order.count("RealYear")) {
            (*row)["RealYear"] = to_string(now.wYear);
            (*row)["RealMonth"] = to_string(now.wMonth);
            (*row)["RealDay"] = to_string(now.wDay);
            (*row)["RealHour"] = to_string(now.wHour);
            (*row)["RealMin"] = to_string(now.wMinute);
        }
    }
    const auto pastFile = root / "Patrols.cfg", ordersFile = root / "Patrols_0.cfg",
               gearsFile = root / "Careers_0.cfg";
    const auto original = read(ordersFile), equipment = read(gearsFile);
    store(root / "Careers.cfg", edit(read(root / "Careers.cfg"), {{"CAREER 000", changes.current}}));
    store(pastFile, edit(read(pastFile), {{"INIT", {{"Patrols", to_string(n + 1)}}}}) +
                        clone(original, patrolKey, patrolKey, changes.completed));
    store(ordersFile, edit(original, {{"INIT", {{"Patrols", to_string(n + 1)}}}}) +
                          clone(original, patrolKey, nextPatrol, changes.next));
    Config rename;
    for (const auto& [section, values] : gears)
        if (values.count("PlayerName")) rename[section]["PlayerName"] = plan.name;
    store(gearsFile, edit(equipment, rename) + clone(equipment, careerKey, nextCareer, changes.gear));
    const auto crew = edit(read(crewFile), changes.crew);
    store(root / "Crew_Career_0.cfg", crew);
    const auto nextCrew = root / ("Crew_Career_" + to_string(n + 1) + "0.cfg");
    check(!fs::exists(nextCrew), l10n::textNextPatrolAlreadyHasCrew());
    store(nextCrew, crew);
    const auto next = portDeparture(root, plan.game, n + 1);
    check(next.mission.date == plan.nextDate && next.mission.grid == plan.nextGrid &&
              next.boat.name == (plan.lost ? plan.replacement : plan.boat),
          l10n::textNextDepartureVerificationFailed());
    const auto slots = portSaves(root, plan.game);
    check(!slots.empty() && slots.front().after && slots.front().error.empty() &&
              slots.front().mission.date == plan.end && slots.front().index == n,
          l10n::textReturnBaseVerificationFailed());
    store(root / ".sh3coop-return", plan.receipt + "slot=" + to_string(plan.slot) + "\nboat=" + plan.boat +
                                        "\nreplacement=" + plan.replacement + "\nnext=" + plan.nextDate + " " +
                                        plan.nextGrid + "\n");
}
} // namespace

ReturnPlan planReturn(const std::filesystem::path& logs, bool guest, const std::filesystem::path& source,
                      const std::filesystem::path& game, bool legacyLoss) {
    ReturnPlan plan;
    plan.logs = logs;
    plan.source = source;
    plan.game = game;
    const auto launch = receipt(logs, guest, plan);
    plan.lost = plan.lost || legacyLoss;
    generate(source, plan, false);
    const auto slot = portDeparture(source, game, plan.index);
    check(slot.mission.date == plan.start && slot.mission.grid == plan.grid && slot.boat == launch.boat,
          l10n::textDateGridOrLoadoutDiffersFrom());
    return plan;
}

void applyReturn(const ReturnPlan& preview) {
    auto fresh = planReturn(preview.logs, preview.slot != 1, preview.source, preview.game, preview.lost);
    check(preview.receipt == fresh.receipt && preview.slot == fresh.slot && preview.name == fresh.name &&
              preview.index == fresh.index && preview.seconds == fresh.seconds && preview.balance == fresh.balance &&
              preview.nextGrid == fresh.nextGrid && preview.nextDate == fresh.nextDate &&
              preview.replacement == fresh.replacement && preview.counts == fresh.counts,
          l10n::textDataChangedRefreshPreview());
    share::publishContinuation(fresh.source, fresh.index, fresh.name, fresh.slot != 1, [&](const auto& stage) {
        auto checkPlan = planReturn(fresh.logs, fresh.slot != 1, stage, fresh.game, fresh.lost);
        check(checkPlan.receipt == fresh.receipt && checkPlan.balance == fresh.balance &&
              checkPlan.slot == fresh.slot && checkPlan.name == fresh.name && checkPlan.seconds == fresh.seconds && checkPlan.counts == fresh.counts);
        checkPlan.crew = checkPlan.medals = 0;
        generate(stage, checkPlan, true);
    });
}
} // namespace sh3::patrol
