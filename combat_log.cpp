#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "combat_log.h"
#include "port_config.h"
#include "time_control.h"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <optional>
#include <sstream>

namespace sh3::combat {
namespace fs = std::filesystem;
namespace {
using namespace patrol::cfg;
int numberOr(std::string_view s, int fallback = -1) {
    if (s.empty()) return fallback;
    int n = 0;
    auto end = s.data()+s.size();
    auto result = std::from_chars(s.data(),end,n);
    return result.ec == std::errc{} && result.ptr == end ? n : fallback;
}
bool gridCode(std::string_view grid) {
    return grid.size()==4 && grid[0]>='A' && grid[0]<='Z' && grid[1]>='A' && grid[1]<='Z' &&
           grid[2]>='1' && grid[2]<='9' && grid[3]>='1' && grid[3]<='9';
}
bool shipType(int type) { return (type>=0 && type<=13) || (type>=101 && type<=104); }

std::string toUtf8(const std::string& raw, UINT code) {
    if (raw.empty() || MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,raw.c_str(),-1,nullptr,0)) return raw;
    std::wstring wide(raw.size(),0);
    int n = MultiByteToWideChar(code,0,raw.data(),int(raw.size()),wide.data(),int(wide.size()));
    std::string text(raw.size()*3,0);
    text.resize(WideCharToMultiByte(CP_UTF8,0,wide.data(),n,text.data(),int(text.size()),nullptr,nullptr));
    return text;
}

std::string key(const Event& e) {
    return e.grid + ":" + e.id + ":" + std::to_string(e.tons);
}
}

Catalog::Catalog(const Path& game) {
    if (game.empty()) return;
    struct Unit { int type, nominal, renown; };
    std::map<std::string,Unit> ships;
    std::map<std::string,int> aircraft;
    std::error_code ec;
    for (const auto& dir : fs::directory_iterator(game/"data/Sea",ec)) {
        if (!fs::is_directory(dir.symlink_status(ec))) continue;
        auto unit = parse(dir.path()/(dir.path().filename().wstring()+L".cfg"))["Unit"];
        const int type = numberOr(unit["UnitType"]);
        if (shipType(type) && !unit["ClassName"].empty())
            ships[unit["ClassName"]] = {type,numberOr(unit["Displacement"],0),numberOr(unit["RenownAwarded"],0)};
    }
    for (const auto& dir : fs::directory_iterator(game/"data/Air",ec)) {
        if (!fs::is_directory(dir.symlink_status(ec))) continue;
        auto unit=parse(dir.path()/(dir.path().filename().wstring()+L".cfg"))["Unit"];
        if (!unit["ClassName"].empty()) aircraft[unit["ClassName"]]=numberOr(unit["RenownAwarded"],0);
    }
    for (bool german : {false,true}) {
        const auto names = german ? "GermanNames.cfg" : "EnglishNames.cfg";
        std::ifstream menu(game/"data/Menu"/(german ? "de_menu.txt" : "en_menu.txt"));
        for (std::string line; std::getline(menu,line);) {
            if (line.rfind("4180=",0) && line.rfind("4181=",0)) continue;
            const bool air = line[3]=='1';
            const auto bar = line.find('|');
            const auto tons = line.rfind("%d");
            if (bar == line.npos || bar<8 || bar>100 || (!air && tons==line.npos)) continue;
            Pattern p{line.substr(5,bar-4),air ? "" : trim(line.substr(tons+2)),air,{}};
            const UINT page = !german && std::count_if(p.prefix.begin(),p.prefix.end(),
                [](unsigned char ch){return ch>=192;})>=3 ? 1251 : 1252;
            auto units = parse(game/"data"/(air ? "Air" : "Sea")/names)["Names"];
            for (const auto& [id, label] : units) {
                if (id.empty() || id.size()>64 || id.find_first_of(" \t|:")!=id.npos ||
                    label.empty() || label.size()>128 || label.find_first_of("\t|")!=label.npos) continue;
                if (!air && !ships.count(id)) continue;
                Event e;
                e.air = air;
                e.id = id;
                e.label = toUtf8(label,page);
                if (!air) {
                    e.type = ships.at(id).type;
                    e.nominal = ships.at(id).nominal;
                    e.renown = ships.at(id).renown;
                } else if (aircraft.count(id)) e.renown=aircraft.at(id);
                if (e.renown<0 || e.renown>100000) e.renown=0;
                auto [it,inserted] = p.units.emplace(label,e);
                if (!inserted && it->second.type!=e.type) it->second.id.clear();
            }
            if (!p.units.empty()) patterns_.push_back(std::move(p));
        }
    }
}

std::vector<Event> Catalog::messages(std::string_view data) const {
    std::vector<Event> events;
    for (const auto& p : patterns_) {
        for (size_t pos=0; (pos=data.find(p.prefix,pos))!=data.npos;) {
            pos+=p.prefix.size();
            auto line = data.substr(pos,256);
            const auto end = line.find_first_of("\r\n\0",0,3);
            // Reject incomplete messages (including split memory blocks).
            if (end==line.npos && pos+line.size()!=data.size()) continue;
            line = line.substr(0,end);
            const auto bar = line.find('|');
            if (bar==line.npos || bar<4 || bar>64) continue;
            std::string grid(line.substr(0,bar));
            grid.erase(std::remove(grid.begin(),grid.end(),' '),grid.end());
            if (grid.size()<4) continue;
            grid.erase(0,grid.size()-4);
            if (!gridCode(grid)) continue;
            auto unit = line.substr(bar+1);
            int tons = 0;
            if (!p.air) {
                const auto comma = unit.rfind(',');
                if (comma==unit.npos) continue;
                const auto amount = trim(std::string(unit.substr(comma+1)));
                const auto stop = amount.find_first_not_of("0123456789");
                if (stop==amount.npos || trim(amount.substr(stop))!=p.suffix) continue;
                tons = numberOr(amount.substr(0,stop));
                if (tons<=0 || tons>200000) continue;
                unit=unit.substr(0,comma);
            }
            auto it=p.units.find(trim(std::string(unit)));
            if (it==p.units.end() || it->second.id.empty()) continue;
            auto e=it->second;
            e.tons=tons;
            e.grid=grid;
            events.push_back(std::move(e));
        }
    }
    return events;
}

std::vector<Event> Catalog::log(const Path& file) const {
    std::vector<Event> result;
    std::error_code ec;
    if (fs::file_size(file,ec)>4*1024*1024 || ec) return result;
    for (const auto& [section,fields] : patrol::cfg::parse(file)) {
        if (section.rfind("Log Entry ",0) || !fields.count("Date") || !fields.count("Time") ||
            !fields.count("EntryText")) continue;
        auto time = fields.at("Time");
        if (time.empty() || time.size()>4) continue;
        auto stamp = fields.at("Date")+std::string(4-time.size(),'0')+time;
        if (!career::validDate(stamp)) continue;
        const auto& text=fields.at("EntryText");
        auto events = messages(text);
        if (events.size()!=1) continue;
        events.front().date=stamp;
        events.front().fromFile=true;
        result.push_back(std::move(events.front()));
    }
    std::stable_sort(result.begin(),result.end(),[](const Event& a,const Event& b){return a.date<b.date;});
    return result;
}

void History::append(Event e) {
    if (events.size()>=4096) return;
    if (e.air) ++planes;
    else if (e.type>=100) { ++merchants; merchantTons+=e.tons; }
    else { ++warships; warshipTons+=e.tons; }
    events.push_back(std::move(e));
}

Counts confirmed(const Path& file, const patrol::Exchange& result, int slot) {
    if (!result.scores || slot<1 || size_t(slot)>result.scores->size()) return {};
    const auto& scores=*result.scores;
    const auto& personal=scores.at(slot-1);
    if (!personal.merchantTonnage && !personal.warshipTonnage) return {};
    for (size_t i=0;i<scores.size();++i)
        if (int(i)+1!=slot && scores.at(i).merchantTonnage==personal.merchantTonnage &&
            scores.at(i).warshipTonnage==personal.warshipTonnage) return {};
    std::ifstream in(file);
    std::string line;
    const auto header="SH3COMBAT-1 "+result.id+" "+std::to_string(result.revision)+" "+std::to_string(slot);
    if (!std::getline(in,line) || line!=header) return {};
    std::set<std::string> seen;
    History observed;
    while (std::getline(in,line)) {
        if (line.size()>512 || observed.events.size()>=4096) return {};
        std::istringstream row(line);
        Event e;
        std::string source;
        if (!(row>>e.date>>source>>e.grid>>e.id>>e.type>>e.tons>>e.nominal) ||
            !career::validDate(e.date) || e.date<result.date || e.date>result.returnDate ||
            !gridCode(e.grid) || (source!="file" && source!="live") || !seen.insert((source=="file" ? e.date : "")+key(e)).second) return {};
        if (e.type==-1 && !e.tons) continue;
        if (!shipType(e.type) || e.tons<=0 || e.tons>200000) return {};
        observed.append(std::move(e));
    }
    if (!in.eof() || observed.merchantTons!=personal.merchantTonnage ||
        observed.warshipTons!=personal.warshipTonnage) return {};
    return {observed.merchants, observed.warships};
}

namespace {
// SH3 sometimes retains logbook entries without flushing them to disk.
// Limit reads to verified SH3, with a pause between blocks. No raw bytes,
// addresses, or unmatched text ever leave the reader.
template<class Callback>
void sampleLogbook(HANDLE game, const Catalog& catalog, const std::atomic<bool>& end, Callback receive) {
    using namespace std::chrono_literals;
    constexpr size_t block=1024*1024, overlap=384;
    std::vector<char> buffer(block+overlap);
    MEMORY_BASIC_INFORMATION region{};
    size_t readSincePause=0;
    for (uintptr_t cursor=0; !end && VirtualQueryEx(game,reinterpret_cast<void*>(cursor),&region,sizeof region);) {
        const auto start=reinterpret_cast<uintptr_t>(region.BaseAddress);
        const auto limit=start+region.RegionSize;
        if (limit<=cursor) break;
        cursor=limit;
        if (region.State!=MEM_COMMIT || region.Type!=MEM_PRIVATE || region.Protect!=PAGE_READWRITE) continue;
        for (auto at=start; at<limit && !end;) {
            const auto length=std::min<size_t>(limit-at,buffer.size());
            SIZE_T bytes=0;
            if (ReadProcessMemory(game,reinterpret_cast<void*>(at),buffer.data(),length,&bytes)) {
                for (auto& event : catalog.messages({buffer.data(),bytes})) receive(std::move(event));
            }
            at+=std::min<size_t>(limit-at,block);
            readSincePause+=length;
            if (readSincePause>=block) {
                std::this_thread::sleep_for(6ms);
                readSincePause=0;
            }
        }
    }
}

using Stamps=std::map<Path,fs::file_time_type>;
Stamps files(const Path& cfg, const Path& career) {
    Stamps found;
    auto scan=[&](const Path& folder){
        if (folder.empty()) return;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(folder,ec)) {
            const auto& file=entry.path();
            auto ext=file.extension().wstring();
            if (_wcsicmp(ext.c_str(),L".clg") && (_wcsicmp(ext.c_str(),L".cfg") ||
                _wcsnicmp(file.filename().c_str(),L"Log_",4))) continue;
            if (!fs::is_regular_file(entry.symlink_status(ec))) continue;
            auto time=entry.last_write_time(ec);
            if (!ec) found.emplace(file,time);
        }
    };
    scan(cfg);
    if (!career.empty()) {
        scan(career);
        std::error_code ec;
        for (const auto& entry:fs::directory_iterator(career,ec)) {
            const auto name=entry.path().filename().wstring();
            if (name.size()<=3 && name.find_first_not_of(L"0123456789")==name.npos &&
                fs::is_directory(entry.symlink_status(ec))) scan(entry.path());
        }
    }
    return found;
}
}

void FleetLog::start(size_t size) {
    *this={};
    if (size<2 || size>8) return;
    scores_.others.resize(size-2);
    scores_.journal=true;
}

std::string FleetLog::report(size_t ack, const Event* e, bool finished) {
    std::ostringstream out;
    if (!e) out << (finished ? 'F' : 'I') << ' ' << ack;
    else out << "E " << ack+1 << ' ' << e->date << ' ' << e->grid << ' ' << e->id << ' '
             << e->type << ' ' << e->tons << ' ' << e->renown << ' ' << e->fromFile;
    return out.str();
}

void FleetLog::update(size_t slot, const Event& e, int sign) {
    auto& score=scores_.at(slot);
    score.renownHundredths+=sign*e.renown*100;
    if (e.air) score.planes+=sign;
    else if (e.type>=100) {
        score.merchants+=sign;
        score.merchantTonnage+=sign*e.tons;
    } else {
        score.warships+=sign;
        score.warshipTonnage+=sign*e.tons;
    }
}

bool FleetLog::accept(size_t slot, const std::string& report, const std::string& start) {
    if (!scores_.journal || slot>=scores_.size()) return false;
    std::istringstream in(report);
    char kind;
    size_t sequence=0;
    if (!(in>>kind>>sequence)) return false;
    const auto bit=1u<<slot;
    if (kind=='F' && closing && sequence==ack_[slot] && (in>>std::ws).eof()) finished_|=bit;
    if (kind!='E' || sequence!=ack_[slot]+1 || sequence>4096) return false;
    Event e;
    if (!(in>>e.date>>e.grid>>e.id>>e.type>>e.tons>>e.renown>>e.fromFile) || !(in>>std::ws).eof() ||
        !career::validDate(e.date) || e.date<start || !gridCode(e.grid) || e.id.size()>64 ||
        e.id.find_first_of(":\t\r\n|")!=e.id.npos || e.renown<0 || e.renown>100000) return false;
    e.air=e.type==-1;
    if (e.air ? e.tons!=0 : (!shipType(e.type) || e.tons<=0 || e.tons>200000)) return false;
    // The game message contains no attacker. Pair each observation at most
    // once per captain. Live timestamps reflect detection, not the sinking.
    auto copy=std::find_if(credits_.begin(),credits_.end(),[&](const Credit& c){
        return !(c.observers&bit) && c.event.id==e.id && c.event.grid==e.grid && c.event.tons==e.tons &&
               (!c.event.fromFile || !e.fromFile || c.event.date==e.date);
    });
    if (copy!=credits_.end()) {
        copy->observers|=bit;
        if (e.fromFile && !copy->event.fromFile) copy->event=e;
    } else {
        update(slot,e,1);
        if (!patrol::validScore(scores_.at(slot))) { update(slot,e,-1); return false; }
        credits_.push_back({std::move(e),slot,bit});
    }
    finished_&=~bit;
    ack_[slot]=sequence;
    return true;
}

void FleetLog::assign(size_t index, size_t slot) {
    auto& c=credits_.at(index);
    if (slot==c.owner || slot>=scores_.size()) return;
    update(slot,c.event,1);
    if (!patrol::validScore(scores_.at(slot))) { update(slot,c.event,-1); return; }
    update(c.owner,c.event,-1);
    c.owner=slot;
}

bool FleetLog::ready() const {
    return closing && finished_==(1u<<scores_.size())-1;
}

std::string FleetLog::board() const {
    std::ostringstream out;
    out<<"H "<<closing<<' '<<scores_.size();
    for (size_t i=0;i<scores_.size();++i) {
        const auto& s=scores_.at(i);
        out<<' '<<ack_[i]<<' '<<s.merchantTonnage<<' '<<s.warshipTonnage<<' '
           <<s.merchants<<' '<<s.warships<<' '<<s.planes;
    }
    return out.str();
}

bool FleetLog::receive(const std::string& frame) {
    std::istringstream in(frame);
    char tag;
    bool close;
    size_t count;
    if (!scores_.journal || !(in>>tag>>close>>count) || tag!='H' || count!=scores_.size() ||
        (closing && !close)) return false;
    auto scores=scores_;
    auto ack=ack_;
    for (size_t i=0;i<count;++i) {
        auto& s=scores.at(i);
        if (!(in>>ack[i]>>s.merchantTonnage>>s.warshipTonnage>>s.merchants>>s.warships>>s.planes) ||
            ack[i]<ack_[i] || ack[i]>4096 || !patrol::validScore(s)) return false;
    }
    if (!(in>>std::ws).eof()) return false;
    closing=close;
    scores_=std::move(scores);
    ack_=ack;
    return true;
}

Watch::Watch(const Path& game, const Path& cfg, const Path& career, const Path& logs,
             DWORD pid, const patrol::Exchange& mission, int slot) : now_(mission.date) {
    worker_=std::thread([this,game,cfg,career,logs,pid,mission,slot] {
        using namespace std::chrono_literals;
        try {
            struct Done {
                std::atomic<bool>& flag;
                ~Done() { flag=true; }
            } done{finished_};
            SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
            std::ofstream trace(logs/"combat.log",std::ios::app);
            auto original=files(cfg,career);
            std::ofstream out(logs/"combat.tsv");
            out<<"SH3COMBAT-1 "<<mission.id<<' '<<mission.revision<<' '<<slot<<std::endl;
            if (!out) { trace<<"journal_unavailable\n"; return; }
            Catalog catalog(game);
            if (catalog.empty()) { trace<<"no_matching_game_catalog\n"; return; }
            std::optional<Handle> process;
            bool live=false;
            try {
                process.emplace(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE,FALSE,pid));
                verifiedUtilsBase(process->get());
                live=true;
            } catch (const std::exception&) {}
            trace<<"file_watch=on live="<<live<<std::endl;
            std::set<std::string> seen, dated, liveKeys;
            unsigned fileEvents=0, liveEvents=0;
            bool baseline=true;
            auto record=[&](Event e) {
                const bool fromFile=!e.date.empty();
                const auto k=key(e);
                if (!fromFile && seen.count(k)) return;
                {
                    std::lock_guard lock(mutex_);
                    if (!fromFile) e.date=now_;
                    if (e.date<mission.date || e.date>now_ || history_.events.size()>=4096) return;
                    if (fromFile) {
                        // Copies of the same logbook repeat old entries. Distinct
                        // minutes can still identify two identical ships.
                        if (!dated.insert(e.date+k).second || liveKeys.erase(k)) return;
                        ++fileEvents;
                    } else {
                        if (seen.size()>=4096) return;
                        if (!baseline) {
                            liveKeys.insert(k);
                            ++liveEvents;
                        }
                    }
                    seen.insert(k);
                    if (baseline && !fromFile) return;
                    history_.append(e);
                }
                out<<e.date<<'\t'<<(fromFile?"file":"live")<<'\t'<<e.grid<<'\t'<<e.id<<'\t'
                   <<e.type<<'\t'<<e.tons<<'\t'<<e.nominal<<'\t'<<e.label<<std::endl;
            };
            unsigned rounds=0;
            while (!end_) {
                if (process && WaitForSingleObject(process->get(),0)==WAIT_OBJECT_0) break;
                const bool finalPass=finish_;
                if (live && (finalPass || rounds%4==0)) {
                    sampleLogbook(process->get(),catalog,end_,record);
                    if (baseline) trace<<"baseline="<<seen.size()<<std::endl;
                }
                baseline=false;
                const auto current=files(cfg,career);
                for (const auto& [path,time] : current) {
                    if (original.count(path) && original.at(path)==time) continue;
                    for (auto& e:catalog.log(path)) record(std::move(e));
                }
                if (++rounds%30==0)
                    trace<<"polls="<<rounds<<" file_events="<<fileEvents<<" live_events="<<liveEvents<<std::endl;
                if (finalPass) break;
                for (int i=0;i<20 && !end_ && !finish_;++i) std::this_thread::sleep_for(50ms);
            }
            trace<<"polls="<<rounds<<" observed="<<history_.events.size()<<std::endl;
        } catch (const std::exception&) {
            std::ofstream(logs/"combat.log",std::ios::app)<<"observer_stopped\n";
        }
    });
}

void Watch::clock(const std::string& value) {
    std::lock_guard lock(mutex_);
    if (career::validDate(value)) now_=value;
}
std::string Watch::report(size_t ack) const {
    std::lock_guard lock(mutex_);
    return FleetLog::report(ack, ack<history_.events.size() ? &history_.events[ack] : nullptr, finished_);
}
History Watch::history() const {
    std::lock_guard lock(mutex_);
    return history_;
}
Watch::~Watch() {
    stop();
    if (worker_.joinable()) worker_.join();
}
} // namespace sh3::combat
