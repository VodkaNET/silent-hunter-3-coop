#include "port_save.h"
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
using Path = std::filesystem::path;
using Fields = std::map<std::string, std::string>;
using Config = std::map<std::string, Fields>;

std::string trim(std::string s) {
    s.erase(0, s.find_first_not_of(" \t\r"));
    s.erase(s.find_last_not_of(" \t\r") + 1);
    return s;
}

Config parse(const Path& path) {
    std::ifstream input(path);
    Config data;
    Fields* fields = nullptr;
    for (std::string line; std::getline(input, line);) {
        line = trim(line.substr(0, line.find(';')));
        if (line.empty()) continue;
        if (line.front() == '[' && line.back() == ']') {
            fields = &data[line.substr(1, line.size() - 2)];
        } else if (const auto eq = line.find('='); fields && eq != line.npos) {
            (*fields)[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
        }
    }
    return data;
}

const std::string& field(const Fields& row, const std::string& key) {
    const auto it = row.find(key);
    if (it == row.end() || it->second.empty()) throw std::runtime_error("Нет поля " + key);
    return it->second;
}

template<class T = int>
T number(const Fields& row, const std::string& key) {
    const auto& text = field(row, key);
    T value{};
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end) throw std::runtime_error("Проверь поле " + key);
    return value;
}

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

std::string date(const Fields& row, const std::string& prefix, int days = 0) {
    std::string text;
    for (const auto key : {"Year","Month","Day","Hour","Min"}) {
        const auto v = number(row, prefix + key);
        text += (v < 10 ? "0" : "") + std::to_string(v);
    }
    if (!career::validDate(text) || days < 0 || days > 3650) throw std::runtime_error("Проверь дату похода.");
    if (!days) return text;
    SYSTEMTIME t{};
    t.wYear = WORD(number(row, prefix+"Year"));
    t.wMonth = WORD(number(row, prefix+"Month"));
    t.wDay = WORD(number(row, prefix+"Day"));
    FILETIME ft{};
    if (!SystemTimeToFileTime(&t, &ft)) throw std::runtime_error("Проверь дату выхода.");
    ULARGE_INTEGER ticks{};
    ticks.LowPart = ft.dwLowDateTime;
    ticks.HighPart = ft.dwHighDateTime;
    ticks.QuadPart += 864000000000ULL * days;
    ft = {ticks.LowPart, ticks.HighPart};
    if (!FileTimeToSystemTime(&ft, &t)) throw std::runtime_error("Проверь срок в порту.");
    char buffer[16]{};
    sprintf_s(buffer, "%04u%02u%02u", unsigned(t.wYear), unsigned(t.wMonth), unsigned(t.wDay));
    return buffer + text.substr(8);
}

std::string suffix(int index) { return std::to_string(1000 + index).substr(1); }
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
