#include "port_config.h"
#include "armament.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <map>
#include <stdexcept>

namespace sh3::patrol {
namespace {
constexpr const char* mounts[]{"Z01","M01","A01","A02","S01","S02","S03"};
using namespace cfg;
std::string equipment(const Config& catalog, const Fields& gear, const std::string& key,
                      const std::string& section, int type, bool mount = false) {
    const int id = number(gear, key);
    if (id == -100 || id == -1) return "NULL";
    const auto& group = catalog.at(section);
    const std::string prefix = mount ? "Idx" : "NameIdx";
    for (const auto& [name, value] : group) {
        if (name.rfind(prefix, 0) || value != std::to_string(id)) continue;
        const auto n = name.substr(prefix.size());
        if (mount) return field(group, "Dummy" + n);
        if (group.count("Name" + n)) return field(group, "Name" + n);
        const int count = number(group, "NbSub" + n);
        for (int i = 0; i < count && i < 32; ++i) {
            const auto v = n + std::to_string(i);
            if (number(group, "Sub" + v) == type) return field(group, "Name" + v);
        }
    }
    throw std::runtime_error("В Basic.cfg нет соответствия для " + key + "=" + std::to_string(id));
}

Boat resolve(const Config& catalog, const Fields& gear, const Fields& patrol, bool after) {
    const auto& hull = after ? gear : patrol;
    const int type = number(hull, "SubType"), version = number(hull, "SubVersion");
    if (type < 0 || version < 0) throw std::runtime_error("Не указан класс лодки.");
    const auto& model = field(catalog.at("SUBMARINE" + std::to_string(type)), "Name" + std::to_string(version));
    Boat b{field(patrol, "SubName"), "SSType" + model.substr(0, model.find('/')), {}};
    auto& e = b.equipment;
    e.fill("NULL");
    for (size_t i = 0; i < 7; ++i) e[i] = equipment(catalog, gear, mounts[i], mounts[i], type, true);
    e[7] = field(gear, "E01");
    e[8] = field(gear, "E02");
    for (int i : {0, 7, 8}) std::replace(e[i].begin(), e[i].end(), '\\', '/');
    e[9] = equipment(catalog, gear, "SnorkelUpg", "EQUIP0", model == "IXD2" ? 3 : type);
    for (const auto& [section, row] : catalog) {
        if (section.rfind("SUBMARINE_AMMO", 0) || !row.count("SNK_MASK")) continue;
        if (number(row, "Type") == type && number(row, "Version") == version)
            e[10] = field(row, "SNK_MASK");
    }
    const auto hydro = equipment(catalog, gear, "HydrophoneUpg", "EQUIP2", type);
    e[hydro.rfind("KDB", 0) == 0 ? 12 : 11] = hydro;
    e[13] = equipment(catalog, gear, "SonarUpg", "EQUIP3", type);
    e[14] = equipment(catalog, gear, "RadarUpg", "EQUIP4", type);
    e[15] = equipment(catalog, gear, "RadarWarningReceiverUpg", "EQUIP5", type);
    e[16] = equipment(catalog, gear, "Decoy_LauncherUpg", "EQUIP6", type);
    e[17] = equipment(catalog, gear, "ALB", "SPECIAL0", type);
    e[18] = equipment(catalog, gear, "TAR", "SPECIAL1", type);
    const auto payload = encode({"123456789ABC", 1, {}, {}, false, false, b});
    if (payload.empty() || payload.size() > 640) throw std::runtime_error("Оснащение несовместимо с LAN.");
    return b;
}

} // namespace

ArmamentPlan armamentPlan(const Path& game, const Boat& local) {
    const auto catalog = parse(game / "data/Cfg/Basic.cfg");
    ArmamentPlan plan{};
    plan.local.fill(-100);
    for (size_t i = 0; i < plan.local.size(); ++i) {
        const auto& wanted = local.equipment[i];
        if (wanted.empty()) throw std::runtime_error("incomplete boat profile");
        if (wanted == "NULL") continue;
        const auto& group = catalog.at(mounts[i]);
        for (auto [key, name] : group) {
            if (key.rfind("Dummy", 0)) continue;
            std::replace(name.begin(), name.end(), '\\', '/');
            if (_stricmp(name.c_str(), wanted.c_str())) continue;
            const auto idx = number(group, "Idx" + key.substr(5));
            if (idx < 0 || idx > (i ? 10 : 12) || plan.local[i] != -100)
                throw std::runtime_error("ambiguous or unsupported mount");
            plan.local[i] = idx;
        }
        if (plan.local[i] < 0) throw std::runtime_error(std::string("unknown mount ") + mounts[i]);
    }
    const auto tower = std::to_string(plan.local[0]);
    const auto& layout = catalog.at("CONING_TYPE" + tower);
    if (number(layout, "Idx") != plan.local[0]) throw std::runtime_error("unknown tower");
    const auto crew = parse(game / "data/Menu/cfg/game" / ("conning_barracks_" + tower + ".cfg"));
    for (size_t i = 1; i < plan.local.size(); ++i) {
        const auto id = plan.local[i];
        if (id == -100) {
            if (layout.count(mounts[i])) plan.local[i] = -1;
            continue;
        }
        const auto& station = crew.at(mounts[i]);
        const auto& ammo = catalog.at("AMMO_TYPE" + std::to_string(id));
        if (number(ammo, "Idx") != id || !std::any_of(station.begin(), station.end(), [id](const auto& pair) {
                return !pair.first.rfind("GunIdx", 0) && pair.second == std::to_string(id);
            })) throw std::runtime_error("gun missing from crew layout or ammo catalog");
    }
    constexpr const char* keys[]{"Type","Version","ForeTubes","AftTubes","ForeResIntern",
        "ForeResExtern","ForeResExtra","AftResIntern","AftResExtern","NbYears"};
    for (unsigned index = 0; index < 11; ++index) {
        const auto row = catalog.find("SUBMARINE_AMMO" + std::to_string(index));
        if (row == catalog.end()) continue;
        const auto& hull = row->second;
        const int type = number(hull, "Type"), version = number(hull, "Version");
        const auto& model = field(catalog.at("SUBMARINE" + std::to_string(type)), "Name" + std::to_string(version));
        if ("SSType" + model.substr(0, model.find('/')) != local.type) continue;
        bool compatible = false;
        for (int i = 0; i < number(layout, "SubNb") && i < 16; ++i) {
            if (number(layout, "SubType" + std::to_string(i)) == type &&
                number(layout, "SubVersion" + std::to_string(i)) == version) compatible = true;
        }
        if (!compatible) continue;
        HullPresets presets{};
        presets.index = index;
        for (size_t i = 0; i < presets.header.size(); ++i) presets.header[i] = number(hull, keys[i]);
        const auto count = presets.header.back();
        if (count < 1 || count > 10) throw std::runtime_error("unsupported year count");
        for (int j = 0; j < count; ++j) {
            const auto year = number(hull, "Year" + std::to_string(j));
            if (year < 1939 || year > 1945) throw std::runtime_error("unsupported preset year");
            presets.years.push_back(year);
            Mounts stock{};
            for (size_t i = 0; i < stock.size(); ++i) {
                const auto key = std::string(mounts[i]) + "_" + std::to_string(j) + "0";
                stock[i] = hull.count(key) ? number(hull, key) : -100;
            }
            presets.stock.push_back(stock);
        }
        plan.hulls.push_back(std::move(presets));
    }
    if (plan.hulls.empty()) throw std::runtime_error("tower incompatible with hull");
    return plan;
}

std::vector<PortSave> portSaves(const Path& root, const Path& game) {
    if (game.empty()) throw std::runtime_error("Сначала запусти SH3.");
    const auto catalog = parse(game / "data/Cfg/Basic.cfg");
    if (catalog.empty()) throw std::runtime_error("Запусти SH3 для чтения data/Cfg/Basic.cfg.");
    const auto careers = parse(root / "Careers_0.cfg"), orders = parse(root / "Patrols_0.cfg");
    const auto current = parse(root / "Careers.cfg"), past = parse(root / "Patrols.cfg");
    std::vector<PortSave> slots;
    auto add = [&](int index, bool after, const Fields& patrol) {
        PortSave slot;
        slot.root = root;
        slot.index = index;
        slot.after = after;
        try {
            const auto& gear = after ? current.at("CAREER 000") : careers.at("CAREER " + suffix(index));
            slot.boat = resolve(catalog, gear, patrol, after);
            auto& m = slot.mission;
            m.boat = slot.boat.name;
            m.boatClass = slot.boat.type;
            m.date = date(patrol, after ? "End" : "Start");
            if (!after) {
                // Some saves retain the previous return time as the start of the refit.
                const auto previous = past.find("PATROL " + suffix(index - 1));
                if (index && previous != past.end() && patrol.count("NbDaysInBase") &&
                    date(previous->second, "End") == m.date)
                    m.date = date(patrol, "Start", number(patrol, "NbDaysInBase"));
                m.grid = field(patrol, "PatrolArea");
                m.longitude = number<double>(gear, "DeparturePointLong");
                m.latitude = number<double>(gear, "DeparturePointLat");
                m.heading = number<double>(gear, "DeparturePointHeading");
            }
        } catch (const std::out_of_range&) {
            slot.error = "Нет раздела в карьере или Basic.cfg";
        } catch (const std::exception& e) { slot.error = e.what(); }
        slots.push_back(std::move(slot));
    };
    for (const auto& [section, row] : orders) {
        if (section.size() == 10 && section.rfind("PATROL ", 0) == 0 &&
            section.find_first_not_of("0123456789", 7) == section.npos)
            add(std::stoi(section.substr(7)), false, row);
    }
    // Only the most recent return has a matching current equipment record.
    if (current.count("CAREER 000") && current.at("CAREER 000").count("Patrols")) {
        const auto n = number(current.at("CAREER 000"), "Patrols");
        if (n > 0 && n <= 1000 && past.count("PATROL " + suffix(n - 1)))
            add(n - 1, true, past.at("PATROL " + suffix(n - 1)));
    }
    std::reverse(slots.begin(), slots.end());
    return slots;
}

PortSave portDeparture(const Path& root, const Path& game, int index) {
    for (auto& slot : portSaves(root, game)) {
        if (slot.index != index || slot.after) continue;
        if (!slot.error.empty()) throw std::runtime_error(slot.error);
        auto m = slot.mission;
        m.id = "123456789ABC";
        if (!career::validManifest(m)) throw std::runtime_error("Нет действительного приказа или точки выхода. Выбери .psc.");
        return slot;
    }
    throw std::runtime_error("Нет портового сохранения перед этим походом.");
}
} // namespace sh3::patrol
