#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "career_saves.h"
#include "port_config.h"
#include <algorithm>
#include <cmath>
#include <tuple>

namespace sh3::saves {
namespace {
namespace fs = std::filesystem;
using namespace patrol::cfg;

bool regular(const Path& path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

bool careerRoot(const Path& path) {
    return regular(path / "Careers.cfg") || regular(path / "Careers_0.cfg") || regular(path / "Patrols_0.cfg");
}

const Fields& row(const Config& cfg, const std::string& key) {
    static const Fields empty;
    const auto it = cfg.find(key);
    return it == cfg.end() ? empty : it->second;
}

std::string get(const Fields& f, const std::string& name, const std::string& fallback = {}) {
    const auto it = f.find(name);
    return it == f.end() || it->second.empty() ? fallback : it->second;
}

int integer(const std::string& value, int fallback = -1) {
    int n = 0;
    const auto end = value.data() + value.size();
    auto result = std::from_chars(value.data(), end, n);
    return result.ec == std::errc{} && result.ptr == end && n >= 0 ? n : fallback;
}

std::string decimal(const std::string& value) {
    double n = 0;
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, n);
    if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(n) || std::abs(n) > 1e15) return {};
    char text[32]{};
    sprintf_s(text, "%.2f", n);
    return text;
}

std::string timestamp(const Fields& f, const std::string& prefix) {
    const int y = integer(get(f, prefix+"Year")), m = integer(get(f, prefix+"Month"));
    const int d = integer(get(f, prefix+"Day")), h = integer(get(f, prefix+"Hour","0"));
    const int minute = integer(get(f, prefix+"Min","0"));
    if (y < 1601 || y > 9999 || m < 1 || m > 12 || d < 1 || d > 31 ||
        h < 0 || h > 23 || minute < 0 || minute > 59) return {};
    SYSTEMTIME time{WORD(y),WORD(m),0,WORD(d),WORD(h),WORD(minute),0,0};
    FILETIME ft{};
    if (!SystemTimeToFileTime(&time, &ft)) return {};
    char text[16]{};
    sprintf_s(text, "%04d%02d%02d%02d%02d", y,m,d,h,minute);
    return text;
}

std::string modified(const Path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    SYSTEMTIME utc{}, local{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) ||
        !FileTimeToSystemTime(&data.ftLastWriteTime, &utc) ||
        !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return {};
    char text[16]{};
    sprintf_s(text, "%04d%02d%02d%02d%02d", local.wYear,local.wMonth,local.wDay,local.wHour,local.wMinute);
    return text;
}

// The original menu and career INIs are ANSI. Mods may use UTF-8 instead.
std::string utf8(const std::string& raw) {
    if (raw.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.c_str(), -1, nullptr, 0)) return raw;
    const UINT page = std::count_if(raw.begin(), raw.end(), [](unsigned char ch){return ch >= 0xc0;}) >= 3 ? 1251 : 1252;
    std::wstring wide(raw.size(), L' ');
    const int count = MultiByteToWideChar(page, 0, raw.data(), int(raw.size()), wide.data(), int(wide.size()));
    std::string value(raw.size()*3, ' ');
    value.resize(WideCharToMultiByte(CP_UTF8, 0, wide.data(), count, value.data(), int(value.size()), nullptr, nullptr));
    return value;
}

Fields menuLabels(const Path& game) {
    Fields menu;
    if (game.empty()) return menu;
    std::ifstream in(game / "data/Menu/en_menu.txt");
    for (std::string line; std::getline(in, line);) {
        const auto eq = line.find('=');
        if (eq == line.npos) continue;
        const auto label = trim(line.substr(0,line.find(';',eq)).substr(eq+1));
        if (!label.empty()) menu[trim(line.substr(0,eq))] = utf8(label);
    }
    return menu;
}

void collect(const Path& root, const Path& game, const Fields& menu, std::vector<Record>& out) {
    const auto before = parse(root/"Careers_0.cfg"), current = parse(root/"Careers.cfg");
    const auto orders = parse(root/"Patrols_0.cfg"), past = parse(root/"Patrols.cfg");
    const auto& latest = row(current,"CAREER 000");
    auto start = timestamp(row(orders,"PATROL 000"),"Start");
    if (start.empty()) start = timestamp(latest,"Start");
    std::vector<patrol::PortSave> ports;
    std::string portError;
    try { ports = patrol::portSaves(root, game); }
    catch (const std::exception& e) { portError = e.what(); }

    auto add = [&](int index, Stage stage, const Path& source) {
        const auto key = "PATROL " + suffix(index);
        const bool after = stage == Stage::after;
        const auto& order = row(after ? past : orders,key);
        const auto& gear = row(before, "CAREER " + suffix(index));
        const int completed = index + int(after);
        const bool lastReturn = after && completed == integer(get(latest,"Patrols"));
        const auto& stats = lastReturn ? latest : row(before, "CAREER " + suffix(completed));
        Record s;
        s.root = root;
        s.source = source;
        std::error_code error;
        s.stamp = fs::last_write_time(source,error);
        s.index = index;
        s.stage = stage;
        s.name = utf8(get(stats,"PlayerName",get(gear,"PlayerName",get(latest,"PlayerName"))));
        if (s.name.empty()) s.name = root.filename().u8string();
        const int rank = integer(get(stats,"PlayerRank",get(gear,"PlayerRank")));
        if (rank >= 0 && rank <= 14) s.rank = get(menu,std::to_string(160+rank),std::to_string(rank));
        s.start = start;
        s.date = timestamp(order,after ? "End" : "Start");
        s.saved = timestamp(order,"Real");
        s.boat = utf8(get(order,"SubName"));
        s.grid = get(order,"PatrolArea");
        const auto flot = get(order,"Flotilla",get(stats,"CrtFlotilla"));
        if (integer(flot) >= 0) s.flotilla = get(menu,flot,flot);
        const auto base = get(order, after ? "EndLocation" : "StartLocation", get(stats,"CrtBase"));
        s.base = get(menu,base,utf8(get(stats,"PortName",base)));
        s.renown = decimal(get(stats,"Renown"));
        // Pre-departure records often reset all cumulative counters to zero.
        const auto& totals = completed == integer(get(latest,"Patrols")) ? latest : stats;
        s.ships = get(totals,"ShipsSunkNb");
        s.tonnage = decimal(get(totals,"TonnageSunk"));
        if (stage == Stage::sea) {
            const auto data = parse(source);
            const auto& p = row(data,"PLAYER_SUBMARINE");
            const auto date = timestamp(p,"Crt");
            if (!date.empty()) s.date = date;
            s.boat = utf8(get(p,"UnitName",s.boat));
            s.type = get(p,"ClassName");
            s.grid = get(p,"PatrolArea",s.grid);
            s.saved = modified(Path(source).replace_extension(".sav"));
            if (!p.count("UnitName") || s.boat.empty() || s.type.empty()) s.error = l10n::textNotReadPscFile();
        } else {
            for (auto& port : ports) {
                if (port.index != index || port.after != after) continue;
                s.port = port;
                s.error = port.error;
                s.type = port.boat.type;
                if (s.date.empty()) s.date = port.mission.date;
                break;
            }
            if (!s.port) s.error = portError.empty() ? l10n::saveNoLoadout() : portError;
            if (s.saved.empty() && s.port) s.saved = modified(source);
        }
        s.end = s.date;
        if (s.type.rfind("SSType",0)==0) s.type.erase(0,6);
        out.push_back(std::move(s));
    };

    for (const auto* cfg : {&orders, &past}) {
        const bool after = cfg == &past;
        for (const auto& [key, record] : *cfg) {
            if (key.size()!=10 || key.rfind("PATROL ",0)!=0) continue;
            const int index = integer(key.substr(7));
            if (index >= 0) add(index,after ? Stage::after : Stage::before,
                                root / (after ? "Careers.cfg" : "Careers_0.cfg"));
        }
    }
    std::error_code ec;
    for (const auto& folder : fs::directory_iterator(root,ec)) {
        const int n = integer(folder.path().filename().u8string());
        if (n < 0 || n > 999 || !fs::is_directory(folder.symlink_status(ec))) continue;
        for (const auto& file : fs::directory_iterator(folder.path(),ec)) {
            const auto& p = file.path();
            if (!_wcsicmp(p.extension().c_str(),L".psc") && fs::is_regular_file(file.symlink_status(ec)) &&
                regular(Path(p).replace_extension(".sav"))) add(n,Stage::sea,p);
        }
    }
}
} // namespace

bool Record::departure() const {
    if (stage != Stage::before || !port || !error.empty()) return false;
    auto mission = port->mission;
    mission.id = "123456789ABC";
    return career::validManifest(mission) && career::station(mission.grid).has_value();
}

Path resolveFolder(const Path& folder) {
    if (folder.empty() || careerRoot(folder)) return folder;
    for (const auto& child : {"Careers","cfg/Careers","data/cfg/Careers","SH3/data/cfg/Careers"}) {
        std::error_code ec;
        if (fs::is_directory(folder/child,ec)) return folder/child;
    }
    return folder;
}

std::vector<Record> list(const Path& folder, const Path& game) {
    std::vector<Record> result;
    if (folder.empty()) return result;
    const auto menu = menuLabels(game);
    if (careerRoot(folder)) collect(folder,game,menu,result);
    else {
        std::error_code ec;
        for (const auto& dir : fs::directory_iterator(folder,ec))
            if (fs::is_directory(dir.symlink_status(ec)) && careerRoot(dir.path()))
                collect(dir.path(),game,menu,result);
    }
    std::sort(result.begin(),result.end(),[](const Record& a, const Record& b){
        return std::tie(a.root,a.index,a.stage,a.saved,a.stamp,a.source) < std::tie(b.root,b.index,b.stage,b.saved,b.stamp,b.source);
    });
    return result;
}
} // namespace sh3::saves
