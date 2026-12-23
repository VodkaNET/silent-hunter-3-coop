
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "career.h"
#include "career_return.h"
#include "career_panel.h"
#include "career_renown.h"
#include "realism.h"
#include "live_link.h"
#include "game_exit.h"
#include "native_patrol.h"
#include "patrol_share.h"
#include "port_save.h"
#include "armament.h"
#include "game_overlay.h"

#include <chrono>
#include <cctype>
#include <set>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
namespace career = sh3::career;
namespace patrol = sh3::patrol;

std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Action>
void rejects(Action action, const char* message) {
    try {
        action();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}

void write(const fs::path& file, const char* body) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << body;
}

class Workspace {
public:
    Workspace() : directory_(fs::temp_directory_path() / ("sh3-career-test-" + sh3::newRoomCode())) {
        fs::create_directory(directory_);
    }
    ~Workspace() {
        std::error_code ignored;
        fs::remove_all(directory_, ignored);
    }
    const fs::path& directory() const { return directory_; }

private:
    fs::path directory_;
};

void combatLog(const fs::path& root) {
    const auto game = root/"test-game";
    write(game/"data/Menu/en_menu.txt","4180=Ship sunk!|%s|%s, %d tons\n4181=Plane down!|%s|%s\n");
    write(game/"data/Sea/EnglishNames.cfg","[Names]\nKSQ=Coastal merchant\nCOFlower=Flower\n");
    write(game/"data/Air/EnglishNames.cfg","[Names]\nTBF=Avenger\n");
    write(game/"data/Sea/NKSQ/NKSQ.cfg","[Unit]\nClassName=KSQ\nUnitType=102\nDisplacement=1960\nRenownAwarded=60\n");
    write(game/"data/Sea/NCO/NCO.cfg","[Unit]\nClassName=COFlower\nUnitType=1\nDisplacement=950\n");
    const sh3::combat::Catalog catalog(game);
    const auto file = root/"test.clg";
    write(file,"[Log Entry 0]\nEntryText=Ship sunk!|Grid AN 43|Coastal merchant, 2042 tons\nDate=19390903\nTime=952\n"
               "[Log Entry 1]\nEntryText=Ship sunk!|Grid AM 52|Flower, 950 tons\nDate=19390910\nTime=1635\n"
               "[Log Entry 2]\nEntryText=Plane down!|Grid AM 52|Avenger\nDate=19390910\nTime=1640\n");
    auto events=catalog.log(file);
    check(events.size()==3 && events[0].date=="193909030952" && events[0].nominal==1960 &&
        events[0].tons==2042 && events[1].grid=="AM52" && events[2].air, "Bad combat log");
    check(catalog.messages("Ship sunk!|%s|%s, %d tons").empty() &&
          catalog.messages("Ship sunk!|Grid AN 43|Coastal merchant, -10 tons").empty() &&
          catalog.messages("Ship sunk!|Grid AN 43|Coastal merchant, 2042 to").empty() &&
          catalog.messages("Ship sunk!|Grid AN 43|Unknown, 2042 tons").empty(), "Invalid event");
    sh3::combat::History history;
    for (auto& e:events) history.append(e);
    check(history.merchantTons==2042 && history.warshipTons==950 && history.planes==1, "Combat totals");
    patrol::Exchange launch{"123456789ABC",1,"193909011040","AL36",false,false,{}};
    launch.returnDate="193909101958";
    launch.scores=patrol::Scoreboard{{2042,950,32125},{0,0,0}};
    using sh3::combat::FleetLog;
    FleetLog fleet,guest;
    fleet.start(8);
    guest.start(8);
    const auto first=FleetLog::report(0,&events[0],false);
    check(fleet.accept(7,first,launch.date) && !fleet.accept(7,first,launch.date) &&
          !fleet.accept(7,FleetLog::report(2,&events[1],false),launch.date),"Duplicate or skipped sequence");
    const auto stale=fleet.board();
    auto delayed=events[0];
    delayed.fromFile=false;
    delayed.date="193909031127";
    check(fleet.accept(1,FleetLog::report(0,&delayed,false),launch.date) &&
          fleet.accept(0,FleetLog::report(0,&events[1],false),launch.date) &&
          fleet.accept(2,FleetLog::report(0,&events[2],false),launch.date), "Guest events missing");
    check(fleet.credits().size()==3 && fleet.scores().at(7).renownHundredths==6000 &&
          fleet.scores().total().merchantTonnage==2042 && fleet.scores().total().planes==1,
          "Shared sinking counted twice or base reward missing");
    fleet.assign(0,1);
    check(fleet.scores().at(7).merchants==0 && fleet.scores().guest.renownHundredths==6000 &&
          guest.receive(fleet.board()) && !guest.receive(stale) && guest.scores().guest.merchants==1 &&
          guest.scores().total().warshipTonnage==950 && guest.ack(7)==1, "Stale or misassigned credit");
    fleet.closing=true;
    for (size_t i=0;i<8;++i) {
        check(!fleet.ready(),"Premature close");
        fleet.accept(i,FleetLog::report(fleet.ack(i),nullptr,true),launch.date);
    }
    check(fleet.ready() && guest.receive(fleet.board()) && guest.closing,"Missing end of journal");
    const auto session=root/"observed";
    write(session/"baseline.clg",read(file).c_str());
    {
        sh3::combat::Watch watch(game,session,{},session,GetCurrentProcessId(),launch,1);
        watch.clock(launch.returnDate);
        auto waitUntil=[](auto ready){
            for (int i=0;i<200 && !ready();++i) std::this_thread::sleep_for(25ms);
            return ready();
        };
        check(waitUntil([&]{return read(session/"combat.log").find("file_watch=on")!=std::string::npos;}),
              "File observer failed to start");
        std::this_thread::sleep_for(1100ms);
        check(watch.history().events.empty(),"Counted an old patrol");
        write(session/"new.clg",read(file).c_str());
        check(waitUntil([&]{return watch.history().events.size()==3;}),"Missed incremental log");
        const auto repeated=read(file)+"[Log Entry 3]\nEntryText=Ship sunk!|Grid AM 52|Flower, 950 tons\nDate=19390910\nTime=1645\n";
        write(session/"Log_0.cfg",repeated.c_str());
        check(waitUntil([&]{return watch.history().events.size()==4;}) &&
              watch.history().warshipTons==1900 && watch.history().merchantTons==2042,
              "Snapshot deduplication dropped a second ship or counted stale entries");
    }
    auto final=launch;
    final.scores->host.warshipTonnage=1900;
    const auto counts=sh3::combat::confirmed(session/"combat.tsv",final,1);
    check(counts.merchant==1 && counts.warship==2,"File observations not reconciled");
    const auto log=root/"combat.tsv";
    const std::string observed="SH3COMBAT-1 123456789ABC 1 1\n193909030952 live AN43 KSQ 102 2042 1960 Coastal merchant\n"
                               "193909101635 live AM52 COFlower 1 950 950 Flower\n";
    write(log,observed.c_str());
    check(sh3::combat::confirmed(log,launch,1).merchant==1 && !sh3::combat::confirmed(log,launch,2).warship,
          "Assigned other captain's credit");
    launch.scores->guest=launch.scores->host;
    check(!sh3::combat::confirmed(log,launch,1).merchant, "Ambiguous totals");
    launch.scores->guest={};
    launch.scores->host.merchantTonnage=1960;
    check(!sh3::combat::confirmed(log,launch,1).merchant, "Mismatched tonnage");
    launch.scores->host.merchantTonnage=2042;
    write(log,(observed+"193909030952 live AN43 KSQ 102 2042 1960 Coastal merchant\n").c_str());
    check(!sh3::combat::confirmed(log,launch,1).merchant, "Duplicate event accepted");
}

void cycle(const fs::path& root) {
    const auto source = root / "source" / "123.psc";
    const auto game = root / "game";
    write(source, "[PLAYER_SUBMARINE]\nClassName=SSTypeVIIB\nUnitName=U-45\n"
          "Z01=data/objects/Turm7b_2_hd\nA01=20mmShield_Single_UFlak_High\nS01=20mmVierling_High\n"
          "E01=data/emblems/subemblems/Das Schwein.tga\nE02=data/emblems/subemblems/Flotillas/7th flotilla.tga\n"
          "H01=NULL\nH02=KDB\nN01=SGerat\nR01=FuMO30\nC01=FuMB1Metox\n"
          "CrtYear=1939\nCrtMonth=9\nCrtDay=1\nCrtHour=10\nCrtMin=40\nPatrolArea=AL36\n"
          "DeparturePointLong=1218729.0\nDeparturePointLat=6521451.0\nDeparturePointHeading=50.251987\n");
    write(game / "sh3.exe", "");
    write(game / "data/Submarine/NSS_Uboat7/NSS_Uboat7.cfg",
          "[Unit]\nClassName=SSTypeVIIB\nUnitType=200\nHumanPlayable=YES\n");
    fs::create_directories(game / "data/MultiMissions/English");
    write(game / "data/Submarine/NSS_Uboat7c/NSS_Uboat7c.cfg",
          "[Unit]\nClassName=SSTypeVIIC\nMaxSpeed=17.0\nMaxSpeedSubmerged=7.6\nLength=67.4\nWidth=5.3\n"
          "[Properties]\nPeriscopeDepth=12;meters\nMaxDepth=300;meters\n");
    const auto specs = career::boatSpecs(game, "SSTypeVIIC");
    check(specs.length == "67,4" && specs.width == "5,3" && specs.surface == "17,0" &&
          specs.submerged == "7,6" && specs.depth == "300" && specs.periscope == "12" &&
          specs.preview.filename() == "Typ7_1.tga", "Wrong class or technical metrics");
    check(career::boatSpecs(game,"SSTypeXXI").preview.filename() == "Typ21_1.tga" &&
          career::boatSpecs(game,"SSTypeIIA").preview.filename() == "Typ2_1.tga" &&
          career::boatSpecs(game,"SSTypeIXD2").preview.filename() == "Typ9_1.tga" &&
          career::boatSpecs(game,"SSTypeVIIB").length.empty(), "Boat family fallback mixed classes");
    write(game / "data/Cfg/Basic.cfg", "[Z01]\nIdx0=7\nDummy0=data/objects/TestTower\n"
          "[M01]\nIdx0=1\nDummy0=TestGun\n");
    write(game / "data/Menu/cfg/game/conning_barracks_7.cfg",
          "[CT]\nPos=449,638,149,78\nMat 0=data/menu/data/damage/coning.tga\nCrop 0=0.1,0.2,0.3,0.4\n"
          "[M01]\nGunIdx0=1\nPos0=609,579,53,19\nMat0 0=data/menu/data/damage/guns.tga\n"
          "Crop0 0=0.1,0.2,0.3,0.4; gun\n");
    const auto layers = career::boatLayers(game, "SSTypeVIIC", {"data/objects/TestTower", "TestGun"});
    check(layers.size() == 2 && layers[0].tower && !layers[1].tower && layers[1].position[0] == 609,
          "Conning tower or gun failed to match local menu resources");
    check(career::boatLayers(game, "SSTypeVIIC", {"Unknown", "TestGun"}).empty(), "Unknown tower matched");
    const auto departure = career::importSave(source, "001122ABCDEF");
    check(departure.date == "193909011040" && departure.grid == "AL36", "Bad imported departure");
    check(!career::validDate("194102290000") && career::validDate("194002290000"), "Invalid calendar accepted");

    auto guest = departure;
    guest.boat = "U-46";
    career::installMission(departure, game, "English", guest, source);
    career::installMission(departure, game, "English", guest, source);
    const auto name = career::missionName(departure);
    const auto mission = game / "data/MultiMissions/English" / name / (name + ".mis");
    std::ifstream contents(mission, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(contents), {}};
    check(text.find("[Unit 1]\r\nName=U-45") != std::string::npos &&
          text.find("[Unit 2]\r\nName=U-46") != std::string::npos, "Both boats must exist in the LAN mission");
    check(text.find("Year=1939\r\nMonth=9\r\nDay=1") != std::string::npos, "Mission date mismatch");
    check(text.find("ZoneName=Coop_AL36") != std::string::npos &&
          text.find("Tonnage=") == std::string::npos, "Unexpected patrol orders");
    auto conflict = departure;
    conflict.heading = 70;
    rejects([&] { career::installMission(conflict, game, "English", guest, source); }, "Conflicting mission was overwritten");
    auto revised = departure;
    ++revised.revision;
    check(career::missionName(revised) != name, "Mission revisions must be unique");
}

void players(const fs::path& root) {
    check(sh3::validNickname("АБВГДЕЖЗИКЛМНО") && !sh3::validNickname("АБВГДЕЖЗИКЛМНОП") &&
          !sh3::validNickname(" ") && !sh3::validNickname("Joe\n") && !sh3::validNickname("\xff"), "Nickname bounds");
    const auto path = root / "player.dat";
    sh3::PlayerProfile profile{"Кэп 47", sh3::Avatar::custom, std::string(sh3::avatarBytes, '\0')};
    const sh3::PlayerProfile visitor{"Волк", sh3::Avatar::wolf, {}};
    const auto hostView = sh3::playerNames(false, profile, &visitor);
    const auto guestView = sh3::playerNames(true, visitor, &profile);
    check(hostView.host == profile.name && hostView.guest == visitor.name &&
          hostView.host == guestView.host && hostView.guest == guestView.guest, "Identical score row order");
    check(sh3::playerNames(true, visitor, nullptr).host == "Хост" &&
          sh3::playerNames(false, profile, nullptr).guest == "Гость", "Unknown peer fallback");
    for (size_t i = 0; i < profile.rgba.size(); ++i) profile.rgba[i] = static_cast<char>(i % 251);
    sh3::savePlayer(path, profile);
    const auto loaded = sh3::loadPlayer(path, false);
    check(profile.name == loaded.name && profile.rgba == loaded.rgba, "Avatar not persisted");
    sh3::ProfileExchange tx, rx;
    tx.connect(2);
    rx.connect(1);
    tx.setLocal(profile);
    rx.setLocal({"Клык", sh3::Avatar::wolf, {}});
    auto now = sh3::ProfileExchange::Clock::now();
    std::vector<std::string> frames;
    for (int i = 0; i < 14; ++i) {
        now += 60ms;
        frames.push_back(tx.next(1, now));
        check(!frames.back().empty() && frames.back().size() < 980, "Bad avatar datagram size");
    }
    for (size_t i = frames.size(); i-- > 1;) rx.receive(frames[i], 2);
    rx.receive(frames.front(), 3);
    rx.receive(frames.front().substr(0, frames.front().size() - 1), 2);
    check(!rx.remote(), "Incomplete avatar published");
    rx.receive(tx.next(1, now + 1s), 2);
    check(rx.remote() && rx.remote()->rgba == profile.rgba, "Missing fragment not recovered");
    tx.receive(rx.next(2, now + 1s), 1);
    rx.receive(tx.next(1, now + 1s), 2);
    check(tx.remote() && tx.remote()->name == "Клык" && tx.next(1, now + 3s).empty() &&
          rx.next(2, now + 3s).empty(), "Sender failed to stop after acknowledgement");
    tx.setLocal({"U-96", sh3::Avatar::shark, {}});
    rx.receive(tx.next(1, now + 4s), 2);
    for (const auto& frame : frames) rx.receive(frame, 2);
    check(rx.remote()->name == "U-96" && rx.remote()->rgba.empty(), "Outdated profile replaced current");
    rx.connect(3);
    check(!rx.remote(), "Previous player's avatar survived new session");
    profile.rgba.pop_back();
    rejects([&] { sh3::savePlayer(path, profile); }, "Bad dimensions saved");
}

void lan(const fs::path& root) {
    const auto code = sh3::newRoomCode();
    constexpr std::uint16_t port = 36331;
    sh3::LiveLink host({L"", code, port});
    sh3::LiveLink guest({L"127.0.0.1", code, port});
    sh3::LiveSession first(root / "logs-host");
    sh3::LiveSession second(root / "logs-guest", true);
    const auto mission = career::importSave(root / "source/123.psc", "001122ABCDEF");
    patrol::Exchange launch{mission.id, mission.revision, mission.date, mission.grid,
                            true, true, patrol::readBoat(root / "source/123.psc")};
    const auto state = "C10 " + patrol::encode(launch);
    const auto info = "B10 " + launch.id;
    host.setPlayer({"Моряк", sh3::Avatar::custom, std::string(sh3::avatarBytes, '\0')});
    guest.setPlayer({"Wolf", sh3::Avatar::wolf, {}});
    host.setCareerFrame(state);
    guest.setCareerFrame(info);
    const auto wait = [&](auto condition) {
        const auto limit = std::chrono::steady_clock::now() + 2400ms;
        while (std::chrono::steady_clock::now() < limit) {
            host.tick(first);
            guest.tick(second);
            if (condition()) return true;
            std::this_thread::sleep_for(15ms);
        }
        return false;
    };
    check(wait([&] { return host.careerFrame() == info && guest.careerFrame() == state; }),
          "Career did not synchronize in the port without SH3 running");
    check(wait([&] { return host.view().connected && guest.view().connected && host.view().player &&
        guest.view().player && host.view().player->name == "Wolf" && guest.view().player->name == "Моряк" &&
        guest.view().player->rgba.size() == sh3::avatarBytes; }), "Guest and host did not exchange profiles");
    guest.setPlayer({"Кабан", sh3::Avatar::boar, {}});
    check(wait([&] { return host.view().player && host.view().player->name == "Кабан" &&
        host.careerFrame() == info; }), "Live profile change disturbed career");
    guest.setCareerFrame({});
    check(wait([&] { return host.careerFrame().empty() && guest.careerFrame() == state; }),
          "Outdated guest readiness did not expire while time packets kept flowing");
    const auto legacy = patrol::encode(launch);
    check(patrol::decode(legacy)->realism == -1, "Legacy LAN override");
    for (const auto& malformed : {" R", " R-1", " R131072", " R2x", " R1 R0", " R999999999999"})
        check(!patrol::decode(legacy + malformed), "Invalid LAN realism accepted");
    launch.realism = sh3::realism::all + 1;
    check(patrol::encode(launch).empty(), "Invalid realism sent");
    launch.realism = 0;
    check(!patrol::samePatrol(launch, *patrol::decode(legacy)), "Mismatched realism acknowledged");
    launch.orders = career::Orders::patrol;
    launch.progress = {3600, true, true};
    auto reply = launch;
    reply.boat = {"U-6", "SSTypeIIA", {}};
    reply.installed = false;
    host.setCareerFrame(patrol::encode(launch));
    guest.setCareerFrame(patrol::encode(reply));
    check(wait([&] {
        const auto seenByHost = patrol::decode(host.careerFrame());
        const auto seenByGuest = patrol::decode(guest.careerFrame());
        return seenByHost && seenByHost->boat == reply.boat && seenByHost->armed &&
            seenByGuest && seenByGuest->boat == launch.boat && seenByGuest->installed &&
            seenByGuest->date == launch.date && seenByHost->realism == 0 && seenByGuest->realism == 0;
    }), "The native departure profiles did not travel over the LAN link");
    launch.progress = {86400, true, true};
    launch.returnDate = "193909062025";
    host.setCareerFrame(patrol::encode(launch));
    check(wait([&] {
        const auto returned = patrol::decode(guest.careerFrame());
        if (!returned || returned->realism != 0 || returned->returnDate != launch.returnDate) return false;
        if (returned->progress.seconds != 86400) return false;
        reply.progress = returned->progress;
        reply.returnDate = returned->returnDate;
        guest.setCareerFrame(patrol::encode(reply));
        const auto confirmed = patrol::decode(host.careerFrame());
        return confirmed && confirmed->returnDate == launch.returnDate &&
            confirmed->progress.seconds == launch.progress.seconds;
    }), "The guest did not receive and confirm the host's return date");
    launch.scores = patrol::Scoreboard{{22068, 0, 65000}, {6396, 950, -7025}};
    host.setCareerFrame(patrol::encode(launch));
    const auto guestLog = root / "logs-guest";
    fs::create_directories(guestLog);
    check(wait([&] {
        const auto result = patrol::decode(guest.careerFrame());
        if (!result || !result->scores) return false;
        patrol::recordScores(guestLog, *result);
        reply.scores = result->scores;
        guest.setCareerFrame(patrol::encode(reply));
        const auto confirmed = patrol::decode(host.careerFrame());
        return confirmed && confirmed->scores == launch.scores;
    }), "The guest did not persist both players' scores before confirming");
    const auto hostLog = root / "logs-host";
    fs::create_directories(hostLog);
    patrol::recordScores(hostLog, launch);
    check(read(hostLog / "patrol.state") == read(guestLog / "patrol.state") &&
          read(guestLog / "patrol.state").find("PatrolGridObjCompleted=Yes") != std::string::npos,
          "The guest saved a different watch");
    std::ifstream saved(guestLog / "results.state");
    std::string version, id, grid, departure, returned;
    int revision = 0, hostTrade = 0, hostWar = 0, hostPoints = 0, guestTrade = 0, guestWar = 0, guestPoints = 0;
    saved >> version >> id >> revision >> grid >> departure >> returned >>
        hostTrade >> hostWar >> hostPoints >> guestTrade >> guestWar >> guestPoints;
    check(version == "SH3COOP-SCORES-1" && id == launch.id && revision == launch.revision && grid == launch.grid &&
          departure == launch.date && returned == launch.returnDate && hostTrade == 22068 && hostWar == 0 &&
          hostPoints == 65000 && guestTrade == 6396 && guestWar == 950 && guestPoints == -7025,
          "The final individual stats must share a date and retain roles and signed renown");
    auto conflict = launch;
    ++conflict.scores->host.merchantTonnage;
    rejects([&] { patrol::recordScores(guestLog, conflict); }, "A finalized report was overwritten");
    auto invalidScore = launch;
    invalidScore.scores->guest.warshipTonnage = -1;
    check(patrol::encode(invalidScore).empty(), "Invalid shipping totals accepted");
    launch.returnDate.clear();
    check(patrol::encode(launch).empty(), "A scoreboard without a return date was accepted");
    launch.scores.reset();
    launch.date.clear();
    launch.grid.clear();
    check(patrol::encode(launch).empty(), "Standard LAN accepted career objectives");
    launch.orders = career::Orders::none;
    launch.progress = {};
    host.setCareerFrame(patrol::encode(launch));
    check(wait([&] {
        const auto ordinary = patrol::decode(guest.careerFrame());
        return ordinary && ordinary->date.empty() && ordinary->grid.empty() && ordinary->boat == launch.boat &&
            ordinary->armed && ordinary->installed && !patrol::samePatrol(*ordinary, reply);
    }), "The ordinary mission profile did not travel without a career calendar");
}

void missionCleanup(const fs::path& root) {
    const auto game = root / "cleanup";
    const auto folders = game / "data/MultiMissions";
    const auto english = folders / "English";
    const auto german = folders / "German";
    fs::create_directories(german);
    write(game / "sh3.exe", "");
    write(game / "data/Submarine/NSS_Uboat7/NSS_Uboat7.cfg",
          "[Unit]\nClassName=SSTypeVIIB\nUnitType=200\nHumanPlayable=YES\n");
    write(english / "Storm/Storm.mis", "stock");
    const auto source = root / "source/123.psc";
    auto mission = career::importSave(source, "112233445566");
    const auto install = [&](int revision, const char* language) {
        mission.revision = revision;
        career::installMission(mission, game, language, mission, source);
        const auto name = career::missionName(mission);
        return folders / language / name / (name + ".mis");
    };
    const auto old = install(1, "English");
    const auto duplicate = install(1, "English");
    check(old == duplicate && fs::exists(old), "Repeated installation removed its own mission");
    auto invalid = mission;
    invalid.boatClass = "SSTypeMissing";
    ++invalid.revision;
    rejects([&] { career::installMission(invalid, game, "English", mission, source); }, "Unavailable class accepted");
    check(fs::exists(old), "Failed install pruned previous scenario");
    const auto changed = install(2, "German");
    check(!fs::exists(old.parent_path()) && fs::exists(changed), "Cross-language cleanup failed");
    write(changed, "manual revision");
    const auto extras = install(3, "English");
    write(extras.parent_path() / "Notes.txt", "keep me");
    const auto locked = install(4, "English");
    const auto handle = CreateFileW(locked.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, 0, nullptr);
    check(handle != INVALID_HANDLE_VALUE, "Could not hold mission open");
    const auto interim = install(5, "English");
    check(fs::exists(locked), "An in-use mission was removed");
    CloseHandle(handle);
    const auto keep = install(6, "English");
    check(!fs::exists(locked.parent_path()) && !fs::exists(interim.parent_path()), "Cleanup did not retry");
    fs::remove(keep.parent_path() / "SH3-Coop.generated");
    install(6, "English");
    mission.id = "ABCDEF123456";
    const auto latest = install(1, "English");
    check(fs::exists(latest) && fs::exists(keep) && read(changed) == "manual revision" &&
          fs::exists(extras) && read(extras.parent_path() / "Notes.txt") == "keep me" &&
          read(english / "Storm/Storm.mis") == "stock", "Cleanup touched unowned or edited content");
}

void sharePatrol(const fs::path& root, const fs::path& careerSave, const fs::path& guestSave,
                 const career::Manifest& mission, const patrol::Exchange& launch, const std::string& briefing) {
    const auto game = root / "game";
    const auto stock = career::missionName(mission);
    const auto careerFolder = careerSave.parent_path().parent_path();
    const auto hostBoat = launch.boat;
    const auto guest = patrol::readBoat(guestSave);
    write(careerFolder / "Careers.cfg", "[CAREER 000]\nPlayerName=native-career\n");
    write(careerFolder / "0/potopil5.sav", "save bytes");
    write(careerFolder / "0/potopil5.rms", "");
    write(careerFolder / "0/unrelated.exe", "skip");
    write(careerFolder / "Careers.cfg.bak", "backup");
    auto shared = launch;
    shared.orders = career::Orders::patrol;
    shared.revision = mission.revision;
    const auto guestCfg = root / "guest-config";
    const auto destination = guestCfg / "Careers/native-career";
    fs::create_directories(guestCfg);
    const auto guestGame = root / "guest-game";
    write(guestGame / "sh3.exe", "");
    const auto missions = guestGame / "data/MultiMissions/English";
    fs::create_directories(missions);
    const auto snapshot = sh3::share::packCareer(careerSave);
    const auto scenario = sh3::share::packMission(game, mission, false);
    const auto code = sh3::newRoomCode();
    const sh3::LanSettings hostRoom{L"", code, 36332}, guestRoom{L"127.0.0.1", code, 36332};
    sh3::share::Publisher server(hostRoom, mission.id, snapshot);
    sh3::share::Progress progress{0};
    rejects([&] { sh3::share::fetch(guestRoom, mission.id, 0, progress); }, "Sent to an unpaired guest");
    server.setPeer(0x0100007f); // 127.0.0.1, network byte order on x86.
    auto wrong = guestRoom;
    wrong.roomCode = sh3::newRoomCode();
    rejects([&] { sh3::share::fetch(wrong, mission.id, 0, progress); }, "Wrong room got a career");
    const auto incoming = sh3::share::fetch(guestRoom, mission.id, 0, progress);
    check(progress == 100 && incoming == snapshot, "Career changed in transit");
    rejects([&] { sh3::share::installCareer(incoming.substr(0, incoming.size() - 1), guestCfg, shared); },
            "Truncated career accepted");
    auto traversal = incoming;
    traversal.replace(4, 13, "../danger.exe");
    rejects([&] { sh3::share::installCareer(traversal, guestCfg, shared); }, "Traversal accepted");
    auto mismatch = shared;
    mismatch.grid = "AF87";
    rejects([&] { sh3::share::installCareer(incoming, guestCfg, mismatch); }, "Wrong departure accepted");
    check(!fs::exists(destination), "Failed transfer published a partial save");
    write(root / "conflict/Careers/native-career/Careers.cfg", "mine");
    rejects([&] { sh3::share::installCareer(incoming, root / "conflict", shared); }, "Existing career overwritten");
    const auto copy = sh3::share::installCareer(incoming, guestCfg, shared);
    check(copy == destination / "0/potopil5.psc" && patrol::readBoat(copy) == hostBoat &&
          read(destination / "0/potopil5.sav") == "save bytes" && !fs::exists(destination / "0/unrelated.exe") &&
          !fs::exists(destination / "Careers.cfg.bak"), "Wrong career installation");
    fs::copy_file(guestSave, destination / "0/guest.psc");
    write(destination / "0/guest.sav", "guest");
    fs::last_write_time(copy, fs::file_time_type::clock::now() - 10s);
    const auto next = sh3::share::installCareer(incoming, guestCfg, shared);
    check(patrol::readBoat(next) == guest, "Reconnect replaced guest customization");
    server.setMission(mission.revision, scenario);
    rejects([&] { sh3::share::fetch(guestRoom, mission.id, 1, progress); }, "Outdated mission sent");
    std::vector<std::future<std::string>> downloads;
    for (int i = 0; i < 7; ++i) {
        downloads.push_back(std::async(std::launch::async, [&, i] {
            sh3::share::Progress received{0};
            return sh3::share::fetch(guestRoom, mission.id, i % 2 ? mission.revision : 0, received);
        }));
    }
    for (size_t i = 0; i < downloads.size(); ++i)
        check(downloads[i].get() == (i % 2 ? scenario : snapshot), "Parallel download mixed two file types");
    const auto packet = sh3::share::fetch(guestRoom, mission.id, mission.revision, progress);
    rejects([&] { sh3::share::installMission(packet, guestGame, shared, hostBoat); }, "Wrong guest boat installed");
    sh3::share::installMission(packet, guestGame, shared, guest);
    sh3::share::installMission(packet, guestGame, shared, guest);
    check(!sh3::share::lobbyMatches(guestCfg, packet), "Missing LAN map armed the patrol");
    write(guestCfg / "themap.map", briefing.c_str());
    check(sh3::share::lobbyMatches(guestCfg, packet), "Selected patrol was not detected");
    write(guestCfg / "themap.map", (briefing + "changed").c_str());
    check(!sh3::share::lobbyMatches(guestCfg, packet), "Edited LAN map armed the patrol");
    const auto logs = root / "departure-log";
    fs::create_directory(logs);
    rejects([&] { sh3::share::archiveDeparture(packet, logs, shared, hostBoat); }, "Archived incompatible boat");
    sh3::share::archiveDeparture(packet, logs, shared, guest);
    const auto departure = logs / "departure";
    const auto archivedHost = patrol::decode(read(departure / "host.state"));
    const auto archivedGuest = patrol::decode(read(departure / "guest.state"));
    check(archivedHost && archivedGuest && archivedHost->boat == hostBoat && archivedGuest->boat == guest &&
          patrol::samePatrol(*archivedGuest, shared) && !archivedHost->armed && !archivedGuest->armed &&
          read(departure / (stock + ".mis")) == briefing && read(departure / "language.txt") == "English",
          "Departure snapshot differs from the original mission or profiles");
    rejects([&] { sh3::share::archiveDeparture(packet, logs, shared, guest); }, "Departure was replaced");
    const auto target = missions / stock / (stock + ".mis");
    check(read(target) == briefing, "Mission bytes differ");
    auto updated = mission;
    ++updated.revision;
    auto revisedOffer = shared;
    revisedOffer.revision = updated.revision;
    auto revisedPacket = packet;
    const auto revisedName = career::missionName(updated);
    check(revisedName.size() == stock.size(), "Fixture revision must fit the packet");
    revisedPacket.replace(revisedPacket.find(stock), stock.size(), revisedName);
    rejects([&] { sh3::share::installMission(revisedPacket, guestGame, shared, guest); }, "Wrong revision accepted");
    check(read(target) == briefing, "Rejected packet deleted guest mission");
    sh3::share::installMission(revisedPacket, guestGame, revisedOffer, guest);
    check(!fs::exists(target.parent_path()) && fs::exists(missions / revisedName / (revisedName + ".mis")),
          "Guest did not replace previous generated mission");
    sh3::share::installMission(packet, guestGame, shared, guest);
    write(target, "guest edits");
    rejects([&] { sh3::share::installMission(packet, guestGame, shared, guest); }, "Mission overwritten");
}

void patrolWatch() {
    using namespace sh3::patrol;
    using career::Orders;
    HostTrack::testPositions();
    const auto area = career::station("BD39");
    const auto nw = career::station("BD11");
    const auto se = career::station("BD99");
    check(area && nw && se && area->seconds == 86400 && !area->contains(-286145,5673412) &&
          std::abs(area->x - se->x) < .001 && nw->y > area->y && area->y > se->y &&
          !career::station("XX11") && !career::station("BD01"),
          "Wrong chart bounds or unsupported square accepted");
    const auto gibraltar = career::station("CH74");
    check(gibraltar && gibraltar->contains(-442300,4323900), "Gibraltar chart reference");
    for (auto grid : {"BE52", "BD39", "AL36", "AM24", "AN82", "AF87", "CN21", "GR11"}) {
        const auto square = career::station(grid);
        check(square && square->seconds == 86400 && !square->contains(-286145,5673412) &&
              square->contains(square->x, square->y), "Career grid lookup");
    }
    const Position centre{area->x, area->y}, outside{area->x + area->halfWidth + 1, area->y};
    auto t = gmtSeconds("1944-02-28T23:59:59Z");
    check(t && gmtSeconds("1944-03-01T00:00:00Z")-t == 86401 && !gmtSeconds("1900-01-01T00:00:00Z"),
          "GMT conversion");
    Watch timer;
    timer.sample(*area,t,outside);
    timer.sample(*area,t+=90000,outside);
    check(timer.progress.seconds == -1, "Transit credited");
    timer.sample(*area,++t,centre);
    check(timer.progress.inside && timer.progress.seconds == 0, "Arrival");
    timer.sample(*area,t+=512,centre);
    timer.sample(*area,t,centre);
    timer.sample(*area,t+=3,outside);
    timer.sample(*area,t+=200,centre);
    timer.sample(*area,t+=20,{});
    timer.sample(*area,t+=50,centre);
    timer.sample(*area,t+=1800,centre);
    check(timer.progress.seconds == 512, "Counted pause, exit, clock jump or missing fix");
    while (timer.progress.seconds < 86399)
        timer.sample(*area, t+=std::min(512, 86399-timer.progress.seconds),centre);
    timer.sample(*area,++t,centre);
    timer.sample(*area,++t,centre);
    check(timer.progress.seconds == 86400, "24 hours not capped");
    timer.sample(*area,t-5000,centre);
    check(timer.progress.seconds == 0, "Rewind credited");
    const career::Station pierArea{-286145, 5673412, 500, 500, 120};
    check(pierArea.contains(-286145,5673412) &&
          !pierArea.contains(-286145,5673913), "Test area extent");
    // Replay the 27 missing-fix intervals of the BE52 harbour run (seconds
    // since first entry). Keep the boat stationary for the entire replay.
    constexpr int gaps[][2] = {
        {2,3},{16,17},{21,25},{26,30},{36,38},{53,54},{56,57},{60,64},{65,68},
        {70,72},{77,79},{81,83},{86,89},{92,94},{96,99},{101,104},{107,109},
        {112,114},{117,119},{122,125},{128,129},{133,134},{138,139},{143,144},
        {148,149},{159,160},{174,175}
    };
    Watch harbour, station;
    const Position pier{pierArea.x, pierArea.y};
    int completedAt = -1;
    for (int i = 0; i <= 204; ++i) {
        bool missing = false;
        for (const auto& gap : gaps) missing |= gap[0] <= i && i < gap[1];
        const auto full = station.sample(*area, t+i, missing ? std::nullopt : std::optional{centre});
        check(full == (i ? StationEvent::none : StationEvent::entered) && station.progress.inside,
              "Transient position loss toggled patrol notifications");
        if (!missing) check(station.progress.seconds == i, "Short gap in centre lost patrol time");
        if (completedAt < 0) {
            const auto event = harbour.sample(pierArea, t+i, missing ? std::nullopt : std::optional{pier});
            if (event == StationEvent::completed) completedAt = i;
        }
    }
    check(completedAt == 120 && harbour.progress.seconds == 120, "Stationary counter timing");
    const Position edge{pierArea.x + 499, pierArea.y}, beyond{pierArea.x + 501, pierArea.y};
    Watch border;
    border.sample(pierArea,t,edge);
    border.sample(pierArea,t+1,{});
    check(border.sample(pierArea,t+3,edge) == StationEvent::none && border.progress.seconds == 0,
          "Unverified gap near boundary credited");
    check(border.sample(pierArea,t+15,{}) == StationEvent::none && !border.progress.located &&
          border.sample(pierArea,t+16,edge) == StationEvent::none && border.progress.seconds == 0,
          "Long outage credited or announced as movement");
    check(border.sample(pierArea,t+17,{}) == StationEvent::none &&
          border.sample(pierArea,t+18,beyond) == StationEvent::exited &&
          border.sample(pierArea,t+19,beyond) == StationEvent::none &&
          border.sample(pierArea,t+20,edge) == StationEvent::entered,
          "Confirmed exit or return notification missing");
    border.sample(pierArea,0,{});
    check(border.sample(pierArea,t+22,pier) == StationEvent::none && border.progress.seconds == 0,
          "Missing clock credited or announced a second entry");
    Exchange e{"123456789ABC", 1, "194306020429", "BD39", true, true, {"U-707","SSTypeVIIC",{}}};
    e.realism = 0;
    auto old = e;
    e.orders = Orders::patrol;
    e.progress = {86399,true,true};
    const auto packet = decode(encode(e));
    check(packet && packet->progress.seconds == 86399 && packet->progress.inside &&
          packet->realism == 0 && !samePatrol(old, *packet), "Order exchange");
    check(packet->equipmentMode == EquipmentMode::full, "Legacy loadout changed");
    for (auto mode : {EquipmentMode::mounts, EquipmentMode::stock}) {
        auto changed = e;
        changed.equipmentMode = mode;
        auto wire = encode(changed);
        auto reply = decode(wire);
        check(reply && reply->equipmentMode == mode && !samePatrol(e, *reply), "Stale loadout accepted");
        wire.replace(wire.find(" E"), 3, " E3");
        check(!decode(wire), "Invalid equipment selection");
    }
    const auto names = career::unitNames({"U-707", "u-707", "U-707-2"});
    check(names[1] == "u-707-3" && names[2] == "U-707-2", "Hull alias collision");
    auto retired = encode(e);
    retired.replace(retired.find(" Q1 "), 4, " Q2 ");
    check(!decode(retired), "Retired harbour mode accepted");
    e.progress.seconds = 86401;
    check(encode(e).empty(), "Overlong patrol accepted");
    e.progress = {-1,true,true};
    check(encode(e).empty(), "Inconsistent arrival");
}

void nativeDeparture(const fs::path& root) {
    const auto hostSave = root / "source/123.psc";
    const auto guestSave = root / "source/guest.psc";
    write(guestSave, "[PLAYER_SUBMARINE]\nClassName=SSTypeIIA\nUnitName=U-6\n"
          "Z01=data/objects/Turm2a_1_hd\nH01=GHG_2\nCrtYear=1939\nCrtMonth=9\nCrtDay=1\n"
          "CrtHour=10\nCrtMin=44\nPatrolArea=AF87\nDeparturePointLong=973140.0\n"
          "DeparturePointLat=6420918.0\nDeparturePointHeading=160.709961\n");
    const auto hostBoat = patrol::readBoat(hostSave);
    const auto guest = patrol::readBoat(guestSave);
    auto mission = career::importSave(hostSave, "AAAA11BBBB22");
    const auto guestMission = career::importSave(guestSave, mission.id);
    const patrol::Exchange launch{mission.id, 1, mission.date, mission.grid, true, true, hostBoat};
    const auto payload = patrol::encode(launch);
    const auto decoded = patrol::decode(payload);
    check(!payload.empty() && decoded && decoded->boat == hostBoat && decoded->date == mission.date && decoded->armed &&
          payload.find("\"data/emblems/subemblems/Das Schwein.tga\"") != std::string::npos,
          "The equipped host profile and emblem with spaces could not round-trip");
    auto returned = launch;
    returned.returnDate = "193909032025";
    const auto receipt = root / "return-receipt";
    fs::create_directory(receipt);
    patrol::recordReturn(receipt, returned);
    patrol::recordReturn(receipt, returned);
    check(read(receipt / "return.state") == "SH3COOP-RETURN-1 AAAA11BBBB22 1 AL36 193909011040 193909032025\n",
          "The receipt must contain the same mission and calendar on duplicate deliveries");
    check(!fs::exists(receipt / "results.state"), "Date-only receipt invented scores");
    returned.scores = patrol::Scoreboard{};
    const auto zero = patrol::decode(patrol::encode(returned));
    check(zero && zero->scores == returned.scores, "Confirmed zero scores lost in transit");
    patrol::recordScores(receipt, *zero);
    patrol::recordScores(receipt, *zero);
    check(fs::exists(receipt / "results.state"), "Zero scores missing after date-only return");
    returned.scores.reset();
    returned.returnDate = "193909032026";
    rejects([&] { patrol::recordReturn(receipt, returned); }, "The return date was overwritten");
    returned.returnDate = "193909011039";
    check(patrol::encode(returned).empty() && !patrol::decode(payload + " 193909011039"),
          "A return before departure was accepted");
    returned.date.clear();
    returned.grid.clear();
    returned.returnDate = "193909032025";
    check(patrol::encode(returned).empty(), "An ordinary LAN mission accepted a career return date");
    auto invalid = launch;
    for (auto& field : invalid.boat.equipment) {
        if (field == "data/emblems/subemblems/Das Schwein.tga") field = "data/emblems/subemblems/../Other.tga";
    }
    check(patrol::encode(invalid).empty(), "An out-of-tree emblem path was accepted");
    auto reply = launch;
    reply.boat = guest;
    const auto guestPayload = patrol::encode(reply);
    const auto decodedGuest = patrol::decode(guestPayload);
    check(guestPayload.size() < 650 && decodedGuest && decodedGuest->boat == guest &&
          !patrol::decode(guestPayload + " trailing"), "Malformed profile or packet size");
    reply.boat.equipment[0] = "data/objects/../../../test";
    check(patrol::encode(reply).empty(), "An out-of-tree asset path was accepted");

    const auto game = root / "game";
    write(game / "data/Submarine/NSS_Uboat2A/NSS_Uboat2A.cfg",
          "[Unit]\nClassName=SSTypeIIA\nUnitType=200\nHumanPlayable=YES\n");
    career::installMission(mission, game, "English", guestMission, hostSave);
    const auto name = career::missionName(mission);
    const auto content = read(game / "data/MultiMissions/English" / name / (name + ".mis"));
    check(content.find("Name=U-45\r\nClass=SSTypeVIIB") != std::string::npos &&
          content.find("Name=U-6\r\nClass=SSTypeIIA") != std::string::npos &&
          content.find("Hour=10\r\nMinute=40") != std::string::npos,
          "Host mission time and both intended boats must be emitted");

    const auto careerFolder = root / "native-career";
    const auto careerSave = careerFolder / "0/potopil5.psc";
    fs::create_directories(careerSave.parent_path());
    fs::copy_file(hostSave, careerSave);
    write(careerFolder / "Patrols_0.cfg", "[PATROL 000]\nPatrolArea=AL36\nSubName=U-45\n"
          "StartLocation=754\nEndLocation=755\n[PATROL 001]\nPatrolArea=AF87\nStartLocation=900\n");
    write(careerFolder / "Careers_0.cfg", "[CAREER 000]\nDeparturePointLong=0\nDeparturePointLat=0\n"
          "DeparturePointHeading=0\nForeTubes=2\nForeTube0=0\nForeTube1=-1\nAftTubes=1\nAftTubes0=3\n"
          "ForeResIntern=0\nForeResExtern=0\nForeResExtra=0\nAftResIntern=0\nAftResExtern=0\n");
    write(careerSave.parent_path() / "crew_config_potopil5.cfg", "[CREW_MEMBER_0]\nNrComp=0\nMedalsInx0=4\nMedalsInx1=-1\n"
          "[CREW_MEMBER_1]\nNrComp=-1\nMedalsInx0=-1\n");
    write(game / "data/Menu/en_menu.txt", "46=Boat Series: %s|Departure: %s, heading %.0f\xb0|"
          "Patrol sector %s|Departing from: %s|Returning to: %s\n"
          "4270=Longitude\n4271=Latitude\n2122=West\n2118=South\n754=Saint-Nazaire\n755=Lorient\n900=Wrong Port\n");
    ++mission.revision;
    career::installMission(mission, game, "English", guestMission, careerSave);
    const auto stock = career::missionName(mission);
    const auto briefing = read(game / "data/MultiMissions/English" / stock / (stock + ".mis"));
    check(briefing.find("Briefing=Boat Series: VIIB|Departure: Longitude    0\xb0 00' West, Latitude    0\xb0 00' South, "
                        "heading 0\xb0|Patrol sector AL36|Departing from: Saint-Nazaire|Returning to: Lorient"
                        "||Reach patrol grid AL36|Patrol grid AL36 for 24 hours\r\n")
              != std::string::npos && briefing.find("[Objective 1]") != std::string::npos &&
          briefing.find("Long=1218729.000000") != std::string::npos,
          "Career briefing must use localized stock labels, the selected patrol's ports and preparation coordinates");
    sharePatrol(root, careerSave, guestSave, mission, launch, briefing);
    auto expanded = mission;
    ++expanded.revision;
    patrol::Fleet boats{hostBoat, guest};
    std::vector<career::Manifest> extra;
    for (int i = 2; i < 8; ++i) {
        auto slot = guestMission;
        slot.boat = "U-" + std::to_string(90+i);
        extra.push_back(slot);
        boats.push_back(guest);
        boats.back().name = slot.boat;
    }
    career::installMission(expanded, game, "English", guestMission, careerSave, extra);
    auto eight = launch;
    eight.orders = career::Orders::patrol;
    eight.revision = expanded.revision;
    const auto packet = sh3::share::packMission(game, expanded, false);
    check(packet.find("[Unit 8]\r\nName=U-97") != packet.npos &&
          packet.find("[Unit 9]") == packet.npos, "Wrong number of playable slots");
    const auto checkSpacing = [](const std::string& map, int count, double gap) {
        double x = 0, y = 0;
        for (int i = 1; i <= count; ++i) {
            const auto start = map.find("[Unit " + std::to_string(i) + "]");
            const auto nx = std::stod(map.substr(map.find("Long=", start) + 5));
            const auto ny = std::stod(map.substr(map.find("Lat=", start) + 4));
            if (i > 1) check(std::abs(std::hypot(nx-x, ny-y) - gap) < .00001, "Wrong fleet spacing");
            x = nx;
            y = ny;
        }
    };
    checkSpacing(packet, 8, 120);
    auto longBoat = mission;
    longBoat.revision = 42;
    longBoat.boatClass = "SSTypeIXD2";
    write(game / "data/Submarine/NSS_Uboat9d2/NSS_Uboat9d2.cfg",
          "[Unit]\nClassName=SSTypeIXD2\nUnitType=200\nHumanPlayable=YES\nLength=87.7\n");
    career::installMission(longBoat, game, "English", longBoat, careerSave);
    checkSpacing(sh3::share::packMission(game, longBoat, false), 2, 120);
    ++longBoat.revision;
    write(game / "data/Submarine/NSS_Uboat9d2/NSS_Uboat9d2.cfg",
          "[Unit]\nClassName=SSTypeIXD2\nUnitType=200\nHumanPlayable=YES\nLength=130.0\n");
    career::installMission(longBoat, game, "English", longBoat, careerSave);
    checkSpacing(sh3::share::packMission(game, longBoat, false), 2, 133);
    const auto eightGame = root / "guest-game";
    check(packet.find("[Objective 1]\r\nObjName=Reach patrol grid AL36") != packet.npos &&
          packet.find("Patrol grid AL36 for 24 hours") != packet.npos, "Missing patrol order");
    auto shifted = packet;
    const auto zone = shifted.find("[MapZone 1]");
    check(zone != shifted.npos, "Missing patrol zone");
    shifted[shifted.find("Radius=", zone)+7] = '9';
    rejects([&]{ sh3::share::installMission(shifted, eightGame, eight, boats[1], boats); }, "Altered zone accepted");
    auto wrongFleet = boats;
    std::swap(wrongFleet[3], wrongFleet[7]);
    rejects([&]{ sh3::share::installMission(packet, eightGame, eight, boats[1], wrongFleet); },
            "Reordered profiles accepted");
    for (size_t i = 1; i < boats.size(); ++i) {
        sh3::share::installMission(packet, eightGame, eight, boats[i], boats);
        const auto plan = patrol::profilePlan(boats, i);
        check(plan.size() == 9 && plan.front() == boats[i] && plan.at(8) == boats[7],
              "Wrong local or numbered profile");
    }
    const auto archive = root / "group-log";
    fs::create_directory(archive);
    sh3::share::archiveDeparture(packet, archive, eight, boats[7], boats);
    const auto last = patrol::decode(read(archive / "departure/guest-7.state"));
    check(last && last->boat == boats[7], "Last profile not archived");
    extra.push_back(guestMission);
    rejects([&]{career::installMission(expanded, game, "English", guestMission, careerSave, extra);},
            "A ninth captain was allowed to sail");
    eight.returnDate = "193909032025";
    eight.progress = {86400, true, true};
    eight.scores = patrol::Scoreboard{{100,0,500}, {200,300,0}};
    for (int i = 2; i < 8; ++i) eight.scores->others.push_back({i, 1, -25});
    eight.scores->lostBoats = 256;
    check(patrol::encode(eight).empty(), "Unknown captain lost a boat");
    eight.scores->lostBoats = 130;
    eight.scores->journal = true;
    eight.scores->at(7).planes = 3;
    eight.scores->guest.warships = 1;
    const auto totals = eight.scores->total();
    const auto parsed = patrol::decode(patrol::encode(eight));
    check(parsed && parsed->scores == eight.scores && totals.merchantTonnage == 327 &&
          totals.warshipTonnage == 306 && totals.renownHundredths == 350, "Fleet totals or encoding incorrect");
    check(parsed && parsed->progress.seconds == 86400, "Final watch lost in transfer");
    patrol::recordScores(archive, eight);
    patrol::recordScores(archive, *parsed);
    check(read(archive / "patrol.state") == "[Patrol]\nPatrolArea=AL36\nSeconds=86400\n"
          "ReachGridObjCompleted=Yes\nPatrolGridObjCompleted=Yes\n", "Missing final orders");
    auto partial = eight;
    partial.progress = {300, true, false};
    rejects([&]{patrol::recordReturn(archive, partial);}, "Changed finalized patrol progress");
    const auto early = root / "early-return";
    fs::create_directory(early);
    patrol::recordReturn(early, partial);
    check(read(early / "patrol.state").find("Seconds=300\nReachGridObjCompleted=Yes\nPatrolGridObjCompleted=No")
          != std::string::npos, "Transit and partial watch confused");
    check(read(archive / "results.state").find("SH3COOP-SCORES-2 8 ") == 0,
          "Missing eight-player receipt");
    eight.scores->others.push_back({});
    check(patrol::encode(eight).empty(), "Oversized scoreboard accepted");
    const auto loadout = career::readSavedLoadout(careerSave);
    check(loadout.torpedoes == 2 && loadout.crew && loadout.crew->roster == 2 && loadout.crew->aboard == 1 &&
          loadout.crew->medals == 1, "The dated crew snapshot and saved torpedo slots must be counted separately");
    const auto detached = career::readSavedLoadout(hostSave);
    check(!detached.torpedoes && !detached.crew, "A detached .psc must not acquire another patrol's gear");

    const std::string config = "[PLAYER_SUBMARINE]\r\nClassName=SSTypeIIA\r\nUnitName=Coop Guest\r\n"
                               "Z01=data/objects/Original\r\nH01=Other\r\nCrtMin=44\r\n"
                               "TemporaryFlag=keep\r\n\r\n[Other]\r\nValue=Keep\r\n";
    const auto installed = patrol::applyBoat(config, guest, mission.date, mission.grid);
    check(installed.find("UnitName=U-6") != std::string::npos &&
          installed.find("CrtMin=40") != std::string::npos && installed.find("CrtMin=44") == std::string::npos &&
          installed.find("PatrolArea=AL36") != std::string::npos &&
          installed.find("Z01=data/objects/Turm2a_1_hd") != std::string::npos &&
          installed.find("H01=GHG_2") != std::string::npos &&
          installed.find("TemporaryFlag=keep") != std::string::npos &&
          installed.find("[Other]\r\nValue=Keep") != std::string::npos &&
          installed.find("DeparturePoint") == std::string::npos,
          "Only the prepared boat and the shared calendar should be applied");
    const auto ordinary = patrol::applyBoat(config, guest, {}, {});
    check(ordinary.find("UnitName=U-6") != std::string::npos &&
          ordinary.find("H01=GHG_2") != std::string::npos &&
          ordinary.find("CrtMin=44") != std::string::npos &&
          ordinary.find("CrtYear=") == std::string::npos &&
          ordinary.find("PatrolArea=") == std::string::npos &&
          ordinary.find("[Other]\r\nValue=Keep") != std::string::npos,
          "Ordinary LAN import added career metadata or lost existing mission settings");
    const auto generatedWithGrid = config.substr(0, config.find("TemporaryFlag")) + "PatrolArea=AF87\r\n";
    check(patrol::applyBoat(generatedWithGrid, guest, {}, {}).find("PatrolArea=AF87") != std::string::npos,
          "Ordinary LAN import altered the mission's patrol area");
    rejects([&] { patrol::applyBoat(config, guest, mission.date, {}); },
            "An incomplete career calendar was accepted");
    rejects([&] { patrol::applyBoat(config, hostBoat, mission.date, mission.grid); },
            "A different class from the lobby was written");

    // Exercise the file substitution and restoration with a disposable process named sh3.exe.
    wchar_t image[32768]{};
    check(GetModuleFileNameW(nullptr, image, static_cast<DWORD>(std::size(image))) != 0, "Test executable path");
    const auto fixture = root / "fixture" / "sh3.exe";
    fs::create_directories(fixture.parent_path());
    fs::copy_file(image, fixture);
    const auto cfg = root / "native-cfg";
    const auto localCfg = cfg / "PlayerSettings.cfg";
    const auto hostCfg = cfg / "PlayerSettings0.cfg";
    const auto guestCfg = cfg / "PlayerSettings1.cfg";
    write(localCfg, "original local");
    write(hostCfg, "original host");
    write(guestCfg, "original guest");
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    std::wstring command = L"sh3.exe --profile-fixture";
    check(CreateProcessW(fixture.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                         nullptr, nullptr, &startup, &process) != FALSE, "Could not launch startup fixture");
    sh3::Handle gameHandle(process.hProcess), thread(process.hThread);
    const char* stockHost = "[PLAYER_SUBMARINE]\r\nClassName=SSTypeVIIB\r\nUnitName=OldHost\r\n"
                            "Z01=data/objects/Stock7b\r\nH01=GHG\r\n";
    patrol::Startup watcher;
    watcher.arm(process.dwProcessId, cfg, root / "launch-logs", launch, guest, false);
    auto guestReply = launch;
    guestReply.boat = guest;
    guestReply.installed = false;
    guestReply.armed = false;
    watcher.observePeer(guestReply);
    check(!watcher.peerReady(), "An unarmed guest was counted as ready");
    guestReply.armed = true;
    ++guestReply.revision;
    watcher.observePeer(guestReply);
    check(!watcher.peerReady() && !watcher.armedFor(guestReply), "Readiness leaked into a different mission revision");
    --guestReply.revision;
    guestReply.boat.equipment[0] = "data/objects/Other";
    watcher.observePeer(guestReply);
    check(!watcher.peerReady(), "A changed profile was counted as ready");
    std::this_thread::sleep_for(30ms);
    write(localCfg, stockHost);
    write(guestCfg, config.c_str());
    write(hostCfg, stockHost);
    const auto blockedUntil = std::chrono::steady_clock::now() + 700ms;
    while (watcher.status().state == patrol::State::waiting && std::chrono::steady_clock::now() < blockedUntil) {
        std::this_thread::sleep_for(20ms);
    }
    const auto blocked = watcher.status();
    check(blocked.state == patrol::State::failed &&
          read(blocked.journal).find("startup_blocked peer_not_armed") != std::string::npos &&
          read(localCfg) == stockHost && read(hostCfg) == stockHost && read(guestCfg) == config,
          "The host changed profiles without confirmed guest readiness");

    write(localCfg, "original local");
    write(guestCfg, "original guest");
    write(hostCfg, "original host");
    const auto launchLogs = root / "launch-logs";
    auto noRequest = launch;
    noRequest.armed = false;
    check(!watcher.followHost(process.dwProcessId, cfg, launchLogs, noRequest, guest),
          "An installed mission without a host request armed the guest");
    check(!watcher.followHost(0, cfg, launchLogs, launch, guest),
          "A host request armed the guest before it attached to the game");
    check(watcher.followHost(process.dwProcessId, cfg, launchLogs, launch, guest) &&
          watcher.peerReady() && watcher.armedFor(launch), "The host request did not arm the guest automatically");
    check(!watcher.followHost(process.dwProcessId, cfg, launchLogs, launch, guest),
          "A repeated request armed the guest twice");
    std::this_thread::sleep_for(30ms);
    write(localCfg, config.c_str());
    write(guestCfg, config.c_str());
    write(hostCfg, stockHost);
    patrol::Startup fleetWatcher;
    const auto groupCfg = root / "group-cfg";
    write(groupCfg / "PlayerSettings.cfg", "slot eight original");
    check(fleetWatcher.followHost(process.dwProcessId, groupCfg, root / "eight-logs",
                                  launch, boats.back(), boats, 7), "Last captain failed to arm");
    write(groupCfg / "PlayerSettings.cfg", config.c_str());
    for (int i = 0; i < 8; ++i)
        write(groupCfg / ("PlayerSettings" + std::to_string(i) + ".cfg"), i ? config.c_str() : stockHost);
    const auto end = std::chrono::steady_clock::now() + 2100ms;
    while ((watcher.status().state == patrol::State::waiting || fleetWatcher.status().state == patrol::State::waiting) &&
           std::chrono::steady_clock::now() < end) {
        std::this_thread::sleep_for(20ms);
    }
    const auto result = watcher.status();
    if (result.state != patrol::State::applied) throw std::runtime_error("Startup fixture: " + result.detail);
    check(read(localCfg) == installed && read(guestCfg) == installed &&
          read(hostCfg).find("ClassName=SSTypeVIIB") != std::string::npos &&
          read(hostCfg).find("CrtMin=40") != std::string::npos, "Both numbered profiles and local alias must agree");
    check(fleetWatcher.status().state == patrol::State::applied &&
          read(groupCfg / "PlayerSettings.cfg") == read(groupCfg / "PlayerSettings7.cfg") &&
          read(groupCfg / "PlayerSettings.cfg").find("UnitName=U-97") != std::string::npos &&
          read(groupCfg / "PlayerSettings3.cfg").find("UnitName=U-93") != std::string::npos,
          "Eight-player substitution did not match join order");
    const auto loadedHost = read(hostCfg);
    check(loadedHost.find("Z01=data/objects/Turm7b_2_hd\r\n") != std::string::npos &&
          loadedHost.find("E01=data/emblems/subemblems/Das Schwein.tga\r\n") != std::string::npos &&
          loadedHost.find("S01=20mmVierling_High\r\n") != std::string::npos &&
          loadedHost.find("R01=FuMO30\r\n") != std::string::npos &&
          loadedHost.find("H01=NULL\r\n") != std::string::npos, "Saved equipment did not reach the numbered profile");

    write(localCfg, config.c_str());
    const auto diagnose = std::chrono::steady_clock::now() + 700ms;
    while (read(result.journal).find("equipment_rewritten PlayerSettings.cfg") == std::string::npos &&
           std::chrono::steady_clock::now() < diagnose) {
        std::this_thread::sleep_for(20ms);
    }
    check(read(result.journal).find("equipment_rewritten PlayerSettings.cfg fields=Z01,H01") != std::string::npos,
          "Rewritten equipment was not reported");
    write(localCfg, installed.c_str());
    check(WaitForSingleObject(gameHandle.get(), 6000) == WAIT_OBJECT_0, "Fixture did not exit");
    const auto restore = std::chrono::steady_clock::now() + 2s;
    while ((watcher.status().state == patrol::State::applied || fleetWatcher.status().state == patrol::State::applied) &&
           std::chrono::steady_clock::now() < restore) {
        std::this_thread::sleep_for(20ms);
    }
    check(fleetWatcher.status().state == patrol::State::finished &&
          read(groupCfg / "PlayerSettings.cfg") == "slot eight original" &&
          !fs::exists(groupCfg / "PlayerSettings7.cfg"), "Eight-player restoration failed");
    check(watcher.status().state == patrol::State::finished && read(localCfg) == "original local" &&
          read(hostCfg) == "original host" && read(guestCfg) == "original guest", "Restoration must keep original profiles");
}

void crewArmament(const fs::path& root) {
    const auto cfg = root / "data/Cfg/Basic.cfg";
    const auto crew = root / "data/Menu/cfg/game";
    write(cfg, "[SUBMARINE1]\nName1=VIIC\n[SUBMARINE_AMMO3]\nType=1\nVersion=1\nForeTubes=4\nAftTubes=1\n"
          "ForeResIntern=4\nForeResExtern=1\nForeResExtra=2\nAftResIntern=1\nAftResExtern=1\nNbYears=2\n"
          "Year0=1939\nZ01_00=5\nM01_00=1\nA01_00=8\nYear1=1943\nZ01_10=6\nM01_10=-1\nA01_10=6\nA02_10=6\n"
          "[Z01]\nIdx7=7\nDummy7=Tower3\nIdx8=8\nDummy8=Tower4\n"
          "[CONING_TYPE7]\nIdx=7\nSubNb=1\nSubType0=1\nSubVersion0=1\nM01=1\nA01=7\nA02=7\nS01=4\n"
          "[CONING_TYPE8]\nIdx=8\nSubNb=1\nSubType0=1\nSubVersion0=1\nS01=4\nS02=5\nS03=5\n"
          "[M01]\nIdx1=1\nDummy1=Deck\n[A01]\nIdx2=7\nDummy2=Single\n[A02]\nIdx2=7\nDummy2=Single\n"
          "[S01]\nIdx0=4\nDummy0=Heavy\nIdx1=5\nDummy1=Quad\n[S02]\nIdx1=5\nDummy1=Quad\n"
          "[S03]\nIdx0=4\nDummy0=Heavy\n[AMMO_TYPE1]\nIdx=1\n[AMMO_TYPE4]\nIdx=4\n"
          "[AMMO_TYPE5]\nIdx=5\n[AMMO_TYPE7]\nIdx=7\n");
    write(crew/"conning_barracks_7.cfg", "[M01]\nGunIdx1=1\n[A01]\nGunIdx1=7\n[A02]\nGunIdx1=7\n[S01]\nGunIdx3=5\n");
    write(crew/"conning_barracks_8.cfg", "[S01]\nGunIdx2=4\n[S02]\nGunIdx3=5\n[S03]\nGunIdx2=4\n");
    patrol::Boat host{"U-707","SSTypeVIIC",{"Tower3","Deck","Single","Single","Quad","NULL","NULL"}};
    patrol::Boat guest{"U-707","SSTypeVIIC",{"Tower4","NULL","NULL","NULL","Heavy","Quad","Heavy"}};
    const auto a = patrol::armamentPlan(root, patrol::profilePlan({host, guest}, 0).front());
    const auto b = patrol::armamentPlan(root, patrol::profilePlan({host, guest}, 1).front());
    check(a.local == patrol::Mounts{7,1,7,7,5,-100,-100} &&
          b.local == patrol::Mounts{8,-100,-100,-100,4,5,4}, "Host/guest stations mixed up");
    check(a.hulls.size() == 1 && a.hulls.front().stock.at(1) == patrol::Mounts{6,-1,6,6,-100,-100,-100},
          "Wrong stock mounts");
    patrol::LobbyArmament::testRestoration(root/"armament.log", a.local);
    host.equipment[1] = "NULL";
    check(patrol::armamentPlan(root, host).local[1] == -1, "Removed gun confused with absent station");
    guest.equipment[4] = "Quad";
    rejects([&]{patrol::armamentPlan(root, guest);}, "Missing crew station was accepted");
    host.equipment[2] = "Unknown";
    rejects([&]{patrol::armamentPlan(root, host);}, "Unknown mount was accepted");
}

void renownDebug(const fs::path& root) {
    const auto game = root / "renown-game";
    const auto config = game / "data/Cfg/Flotilla.cfg";
    const std::string original = "[Flotilla]\r\nPlayerStartRenown00=500\r\n"
                                 "PlayerStartRenown71 = 600 ; 1943\r\nNbStartingFlotilla=6\r\n"
                                 "[Other]\r\nPlayerStartRenown00=17\r\n";
    write(game / "sh3.exe", "");
    write(config, original.c_str());
    check(sh3::renown::addStarting(game, 4500) == 2, "Starting option count");
    const auto active = read(config);
    check(active == "[Flotilla]\r\nPlayerStartRenown00=5000\r\n"
                    "PlayerStartRenown71 = 5100 ; 1943\r\nNbStartingFlotilla=6\r\n"
                    "[Other]\r\nPlayerStartRenown00=17\r\n" &&
          read(sh3::renown::startingBackup(game)) == original, "Starting edits changed unrelated data");
    rejects([&] { sh3::renown::addStarting(game, 1); }, "Active starting boost was applied a second time");
    write(config, (active + "ExternalChange=Yes\r\n").c_str());
    rejects([&] { sh3::renown::restoreStarting(game); }, "Restoration discarded external changes");
    write(config, active.c_str());
    sh3::renown::restoreStarting(game);
    check(read(config) == original && !fs::exists(sh3::renown::startingBackup(game)),
          "Starting renown restoration did not restore original bytes");

    const auto patrol = root / "renown-career/Patrols_0.cfg";
    const std::string earlier = "[PATROL 000]\nEndYear=1939\nEndMonth=9\nEndDay=8\nDeltaRenown=201.125000\n";
    const std::string latest = "[PATROL 001]\nEndYear=1939\nEndMonth=10\nEndDay=2\n";
    const std::string patrols = earlier + latest + "DeltaRenown = -10.125000 ; keep\nShipsSunkNb=0";
    write(patrol, patrols.c_str());
    const auto grant = sh3::renown::addPatrol(patrol, 6000);
    check(grant.patrolNumber == 1 && grant.before == -10.125 && grant.after == 5989.875 &&
          read(patrol) == earlier + latest + "DeltaRenown = 5989.875000 ; keep\nShipsSunkNb=0" &&
          read(grant.backup) == patrols, "Grant did not target only the latest completed patrol");
    sh3::renown::addPatrol(patrol, 5);
    check(read(grant.backup) == patrols, "Repeated grant overwrote the first backup");
    const auto underway = read(patrol) + "\n[PATROL 002]\nEndYear=0\nEndMonth=0\nEndDay=0\nDeltaRenown=0.0\n";
    write(patrol, underway.c_str());
    rejects([&] { sh3::renown::addPatrol(patrol, 60); }, "Grant modified an unfinished latest patrol");
    check(read(patrol) == underway, "Rejected grant modified the file");
}

void faultFilter() {
    const std::wstring xml = L"<Data Name='AppName'>SH3.exe</Data><Data Name='ProcessId'>0xc30</Data>"
        L"<Data Name='ProcessCreationTime'>0x1234</Data><Data Name='ModuleName'>ntdll.dll</Data>"
        L"<Data Name='ExceptionCode'>c0000005</Data><Data Name='AppPath'>private</Data>";
    const auto line = sh3::gameFault(xml, 3120, 0x1234);
    check(line.find("module=ntdll.dll") != line.npos && line.find("exception=c0000005") != line.npos &&
          line.find("private") == line.npos, "Wrong fault summary");
    check(sh3::gameFault(xml, 3120, 2).empty() && sh3::gameFault(xml, 25, 0x1234).empty() &&
          sh3::gameFault(xml.substr(xml.find(L"</Data>")), 3120, 0x1234).empty(), "Unrelated fault recorded");
}

void clockWatch() {
    sh3::ClockWatch watch;
    sh3::LiveState live;
    live.accelerated = true;
    live.missionTime = "1943-06-03T18:13:06Z";
    auto sample = [&](int ms, int scale) {
        live.target = scale;
        const float applied = static_cast<float>(scale);
        live.scale = sh3::ScaleFields{applied, applied, 1024, 1024};
        return watch.stalled(live, sh3::ClockWatch::Clock::time_point{} + std::chrono::milliseconds(ms));
    };
    for (int i = 0; i <= 1500; i += 250) check(!sample(i, 32), "Guard tripped at normal view speed");
    for (int i = 1600; i <= 2500; i += 100) check(!sample(i, 1024), "Guard tripped too early");
    check(sample(2600, 1024), "Frozen high-speed clock missed");
    live.missionTime = "1943-06-03T18:14:00Z";
    check(!sample(2700, 1024) && !sample(3100, 1024) && !sample(3500, 1024) &&
          !sample(3700, 512), "Clock movement or retarget ignored");
    check(!sample(4800, 512), "Sampling gap counted as stalled game time");
    live.missionTime.clear();
    check(!sample(4900, 512) && !sample(5400, 512) && sample(5900, 512), "Missing clock not detected");
    live.accelerated = false;
    check(!sample(6000, 512), "Guard remained active after release");
}

void realismSettings(const fs::path& root) {
    const auto cfg = root / "legacy" / "GameplaySettings.cfg";
    write(cfg, "[Current]\r\nLimitedBatteries=false\r\nCustom=Yes\r\n\r\n[MiscSettings]\r\nAlwaysAutotargeting=0\r\n");
    sh3::realism::apply(cfg, 343);
    check(sh3::realism::read(cfg) == 343, "Realism did not round-trip");
    std::ifstream input(cfg);
    const std::string contents{std::istreambuf_iterator<char>(input), {}};
    check(contents.find("AlwaysAutotargeting=0") != std::string::npos &&
          contents.find("Custom=Yes") != std::string::npos, "Realism damaged unrelated settings");
    const auto file = cfg.parent_path() / "PlayerSettings0.cfg";
    write(file, "[PLAYER_SUBMARINE]\nClassName=SSTypeIIA\n");
    check(sh3::realism::selectedClass(cfg.parent_path(), 0) == "SSTypeIIA", "LAN selection was not recognized");
}
} // namespace

// Drive the actual host and guest panels without a renderer or a real game.
struct CareerPanelFixture {
    // Exercise the real departure widgets without SH3, a graphics device or a visible window.
    static void departureView(CareerPanel& panel, const fs::path& report) {
        ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {765,620};
        unsigned char* pixels;
        int width, height;
        io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
        PanelGraphics graphics;
        for (int frame=0; frame<4; ++frame) {
            ImGui::NewFrame();
            ImGui::SetNextWindowSize(io.DisplaySize);
            ImGui::SetNextWindowPos({0,0});
            ImGui::Begin("departure",nullptr,ImGuiWindowFlags_NoDecoration);
            if (frame==3) ImGui::LogToFile(0,report.u8string().c_str());
            panel.drawNative(nullptr,true,graphics);
            if (frame==3) ImGui::LogFinish();
            ImGui::End();
            ImGui::Render();
        }
        ImGui::DestroyContext();
        const auto text=read(report);
        const auto boat=text.find("U-707");
        const auto brief=text.find(l10n::patrolBrief());
        const auto gear=text.find(l10n::patrolGeneration());
        const auto realism=text.find(l10n::patrolRealism(),gear);
        check(boat<brief && brief<gear && gear<realism && realism!=std::string::npos &&
              text.find("BD39")!=std::string::npos, "Missing departure cards");
        const auto create=text.find(l10n::textCreateSendMission());
        const auto manual=text.find(l10n::patrolManual());
        check(panel.guest_ ? create==text.npos && manual==text.npos :
              realism<create && create<manual && manual!=text.npos, "Wrong departure controls");
        check(text.find("24:00:00")==text.npos && text.find(l10n::textCheckLoadout())==text.npos,
              "Old checklist or progress before departure");
    }

    static void portFiles(const fs::path& root, bool guest) {
        const std::string gear =
            "E01=NULL\nE02=NULL\nM01=-1\nA01=7\nA02=-100\nS01=-100\nS02=-100\nS03=-100\n"
            "SnorkelUpg=-1\nHydrophoneUpg=1271\nSonarUpg=-1\nRadarWarningReceiverUpg=-1\n"
            "Decoy_LauncherUpg=-1\nALB=-1\nTAR=-1\nDeparturePointLong=-286145\n"
            "DeparturePointLat=5673412\nDeparturePointHeading=180\n";
        write(root/"Careers.cfg", ("[CAREER 000]\nPatrols=1\nSubType=1\nSubVersion=1\nZ01=7\nRadarUpg=-1\n" + gear).c_str());
        write(root/"Patrols.cfg", "[PATROL 000]\nSubName=U-707\nEndYear=1943\nEndMonth=5\nEndDay=5\nEndHour=4\nEndMin=29\n");
        write(root/"Patrols_0.cfg", "[PATROL 001]\nSubType=1\nSubVersion=1\nSubName=U-707\nPatrolArea=BD39\n"
              "StartYear=1943\nStartMonth=5\nStartDay=5\nStartHour=4\nStartMin=29\nNbDaysInBase=28\n");
        write(root/"Careers_0.cfg", ("[CAREER 001]\n" + gear + (guest ? "Z01=8\nRadarUpg=1277\n" :
            "Z01=7\nRadarUpg=1276\n")).c_str());
    }

    static void browser(const fs::path& root) {
        using namespace sh3::saves;
        const auto game = root/"SH3";
        const auto folder = root/"Documents/SH3/data/cfg/Careers";
        const auto dir = folder/L"Тест";
        check(list(folder,game).empty(), "Missing Documents should allow manual selection");
        portFiles(dir,false);
        const auto first = dir/"Careers_0.cfg";
        const auto orders = dir/"Patrols_0.cfg";
        auto before = read(first);
        before.replace(before.find("001"),3,"000");
        write(first,(before+"Renown=42.25\n"+read(first)).c_str());
        auto patrol = read(orders);
        patrol.replace(patrol.find("001"),3,"000");
        write(orders,(patrol+"Flotilla=904\nRealYear=2026\nRealMonth=12\nRealDay=21\nRealHour=1\nRealMin=24\n"+read(orders)).c_str());
        write(game/"data/Menu/en_menu.txt","904=7th\n");
        const auto sea = dir/"0/1.psc";
        write(sea,"[PLAYER_SUBMARINE]\nUnitName=U-99\nClassName=SSTypeVIIB\nCrtYear=1943\nCrtMonth=5\nCrtDay=6\n");
        write(dir/"0/1.sav","test");
        write(dir/"0/incomplete.psc","[PLAYER_SUBMARINE]");
        check(resolveFolder(root/"Documents")==folder && resolveFolder(dir)==dir,"Manual folder resolution");
        const auto saves = list(folder,game);
        check(saves.size()==4 && saves[0].stage==Stage::before && saves[1].stage==Stage::sea &&
              saves[2].stage==Stage::after && saves[3].stage==Stage::before && saves[3].index==1,
              "Saved career order or unpaired save");
        check(saves[0].saved=="202612210124" && saves[0].flotilla=="7th" && saves[0].renown=="42.25" &&
              saves[1].boat=="U-99" && saves[1].type=="VIIB" && saves[1].date=="194305060000" &&
              !saves[1].departure() && !saves[2].departure(),"Wrong career summary");
        CareerPanel guest(root/"guest/career", {L"127.0.0.1", "001122ABCDEF", 36339});
        rejects([&]{ guest.applySave(saves[1],true); }, "Foreign guest career accepted");
        guest.applySave(saves[1],false);
        check(guest.nativeBoat_->name=="U-99", "At-sea multiplayer import failed");
        fs::last_write_time(sea,saves[1].stamp+5s);
        rejects([&]{ guest.applySave(saves[1],false); }, "Stale selection was used");
    }

    static void continuation(const fs::path& root) {
        const auto game = root / "SH3";
        write(game / "data/Cfg/Basic.cfg",
              "[SUBMARINE1]\nName1=VIIC\n[SUBMARINE_AMMO3]\nType=1\nVersion=1\nSNK_MASK=Mask7\n"
              "[Z01]\nIdx7=7\nDummy7=data/objects/Turm7c_3_hd\nIdx8=8\nDummy8=data/objects/Turm7c_4_hd\n"
              "[A01]\nIdx2=7\nDummy2=Shield\n[EQUIP2]\nNameIdx1=1271\nNbSub1=1\nSub10=1\nName10=KDB\n"
              "[EQUIP4]\nNameIdx1=1276\nNbSub1=1\nSub10=1\nName10=FuMO30\nNameIdx2=1277\nName2=FuMO61\n"
              "[TIME]\nNbDaysInBase=28\n[PLAYER_RENOWN]\nMedalScore0=3000\nMedalScore1=6000\n"
              "MedalScore2=10000\nMedalScore3=15000\nMedalScore4=20000\nMedalScore5=25000\nMedalScore6=30000\n"
              "[MEDALS_CREW]\nSunkInPatrol=5000\nRenownStep2ndClass=20000\nSunkInPatrol1stClass=30000\n"
              "SunkInPatrolGerman=40000\nSunkInPatrolKnights=50000\nRenownStep=500\n");
        write(game / "data/Cfg/Flotilla.cfg",
              "[Flotilla]\nFlotilla0=904\nNbDate0=1\nDate00=1943\nMonth00=1\nTypeSub00=1\nVersionSub00=1\n"
              "Name000=U-211\nJuly0000=BF15\n");
        auto append = [](const fs::path& path, const std::string& tail) { write(path, (read(path) + tail).c_str()); };
        const auto source = root / "cfg/Careers/ORIGINAL", logs = root / "reports";
        fs::create_directories(logs / "departure");
        portFiles(source, true);
        const std::string medals = "PlayerName=ORIGINAL\nExperience=2950\nRenown=1200\nMedal0=-1\nMedal1=-1\n"
                                   "Medal2=-1\nMedal3=-1\nMedal4=-1\nMedal5=-1\nMedal6=-1\n";
        append(source / "Careers.cfg", medals + "Finished=false\nWarOver=false\nCrtYear=1943\nCrtMonth=5\nCrtDay=5\n"
                                                "CrtFlotilla=904\nNbFlot=1\nNbPatrolsInFlotilla0=1\nTonnageSunk="
                                                "90\nMerchantTotalTonnage=0\nWarshipsTotalTonnage=90\nShipsSunkNb=1\nMerchantTotalShipsSunk=0\nWarshipsTotalShipsSunk=1\nPlanesDownNb=3\n");
        append(source / "Careers_0.cfg", medals);
        append(source / "Patrols.cfg", "[INIT]\nPatrols=1\n");
        append(source / "Patrols_0.cfg",
               "EndYear=0\nEndMonth=0\nEndDay=0\nEndHour=0\nEndMin=0\nFlotilla=904\n"
               "TonnageSunk=0\nMerchantTonnageSunk=0\nWarshipTonnageSunk=0\nShipsSunkNb=0\nWarShipsSunkNb=0\nMerchantShipsSunkNb=0\nPlanesDownNb=0\nDeltaRenown=1200\n"
               "PatrolNumber=0\nNbSaves=0\nReachGridObjCompleted=No\nPatrolGridObjCompleted=No\nCompletedPatrol=No\n"
               "HullIntegrity=100\nAssignQual=No\nNbMedalsFront=2\nNbMedals2ndCross=0\nNbMedals1stCross=0\n"
               "NbMedalsGerman=0\nNbMedalsKnights=0\nNbMedalsUboat=0\n[INIT]\nPatrols=1\n");
        write(source / "Crew_Career_10.cfg", "[CREW_MEMBER_0]\nNrComp=0\nPatrols=1\nMedal4=Yes\n"
                                             "[CREW_MEMBER_1]\nNrComp=-1\nPatrols=4\n");
        const auto original = sh3::share::packCareer(source, 1);
        auto slot = patrol::portDeparture(source, game, 1);
        patrol::Exchange launch{"123456789ABC", 1, slot.mission.date, slot.mission.grid, false, false, slot.boat};
        launch.orders = career::Orders::patrol;
        write(logs / "departure/guest.state", patrol::encode(launch).c_str());
        write(logs / "patrol.log", "123 slot=2 local Commander U-707 SSTypeVIIC\n");
        launch.progress = {86400, true, true};
        launch.returnDate = "194307031958";
        launch.scores = patrol::Scoreboard{{1000, 0, 5000}, {24394, 950, 32125}};
        launch.scores->lostBoats = 2;
        launch.scores->journal=true;
        launch.scores->guest.merchants=6;
        launch.scores->guest.warships=1;
        launch.scores->guest.planes=2;
        patrol::recordScores(logs, launch);
        const auto direct=patrol::planReturn(logs,true,source,game);
        check(direct.counts.merchant==6 && direct.counts.warship==1 && direct.score.planes==2,
              "Journal result required a screen or local log");
        write(logs/"combat.tsv","SH3COMBAT-1 123456789ABC 1 2\n"
              "194306050952 file AN43 KSQ 102 2042 1960 Coastal merchant\n"
              "194306051000 file AF78 KSQ 102 2043 1960 Coastal merchant\n"
              "194306051015 file AF78 KSQ 102 2045 1960 Coastal merchant\n"
              "194306051100 file AM52 COFlower 1 950 950 Flower\n"
              "194306051110 file AM52 OTSF 101 4276 4130 Small tanker\n"
              "194306051200 file AM52 KSS 102 2335 2325 Small cargo\n"
              "194306051230 file AM52 OTMS 101 11653 11335 Tanker\n");
        auto plan = patrol::planReturn(logs, true, source, game);
        check(plan.counts.merchant==6 && plan.counts.warship==1,"Personal counts missing");
        check(plan.lost && plan.replacement == "U-211" && plan.nextGrid == "BF15" && plan.balance == 1521.25 &&
                  plan.badges == 5 && plan.crosses == 1 && plan.medals == 1 && plan.crew == 1,
              "Incorrect projected rewards");
        auto stale = plan;
        stale.receipt.clear();
        rejects([&] { patrol::applyReturn(stale); }, "Stale receipt accepted");
        patrol::applyReturn(plan);
        const auto copy = source.parent_path() / plan.name;
        const auto order = patrol::portDeparture(copy, game, 2);
        check(order.mission.date == "194307311958" && order.boat.name == "U-211" &&
                  order.boat.equipment == slot.boat.equipment && read(copy / ".sh3coop-origin") == plan.name,
              "Guest lost equipment, calendar or identity");
        check(read(copy / "Patrols.cfg").find("PlanesDownNb=2") != std::string::npos &&
                  read(copy / "Careers.cfg").find("PlanesDownNb=5") != std::string::npos &&
                  read(copy / "Patrols.cfg").find("ShipsSunkNb=7") != std::string::npos &&
                  read(copy / "Patrols.cfg").find("WarShipsSunkNb=1") != std::string::npos &&
                  read(copy / "Patrols.cfg").find("MerchantShipsSunkNb=6") != std::string::npos &&
                  read(copy / "Careers.cfg").find("ShipsSunkNb=8") != std::string::npos &&
                  read(copy / "Careers.cfg").find("MerchantTotalShipsSunk=6") != std::string::npos &&
                  read(copy / "Careers.cfg").find("WarshipsTotalShipsSunk=2") != std::string::npos,
              "Ship counts missing");
        check(read(copy / "Careers.cfg").find("TonnageSunk=25434.000000") != std::string::npos &&
                  read(copy / "Careers.cfg").find("Medal0=4") != std::string::npos &&
                  read(copy / "Patrols.cfg").find("PatrolGridObjCompleted=Yes") != std::string::npos &&
                  read(copy / "Patrols.cfg").find("NbMedalsFront=7") != std::string::npos &&
                  read(copy / "Crew_Career_20.cfg").find("Patrols=2\nMedal4=Yes") != std::string::npos &&
                  read(copy / "Crew_Career_20.cfg").find("Patrols=4") != std::string::npos,
              "Progress mismatch");
        rejects([&] { patrol::applyReturn(plan); }, "Repeated award");
        rejects([&] { patrol::planReturn(logs, true, copy, game); }, "Previous departure reused");
        check(original == sh3::share::packCareer(source, 1), "Original changed");
    }

    static void run(const fs::path& root, bool port = false, bool stock = false) {
        const auto code = sh3::newRoomCode();
        CareerPanel host(root/"host/career", {L"", code, 36339});
        CareerPanel guest(root/"guest/career", {L"127.0.0.1", code, 36339});
        for (auto panel : {&host, &guest}) {
            const auto dir = panel->directory_.parent_path();
            panel->cfgPath_ = dir / "cfg";
            panel->gamePath_ = dir / "game";
            fs::create_directories(panel->cfgPath_);
            fs::create_directories(panel->gamePath_ / "data/MultiMissions/English");
            write(panel->gamePath_ / "sh3.exe", "");
            write(panel->gamePath_ / "data/Submarine/NSS_Uboat7c/NSS_Uboat7c.cfg",
                  "[Unit]\nClassName=SSTypeVIIC\nUnitType=200\nHumanPlayable=YES\nLength=67.4\n");
        }
        if (stock) for (auto panel : {&host,&guest}) {
            const auto data=panel->gamePath_/"data";
            write(data/"Menu/en_menu.txt","4180=Ship sunk!|%s|%s, %d tons\n4181=Plane down!|%s|%s\n");
            write(data/"Sea/EnglishNames.cfg","[Names]\nKSQ=Merchant\n");
            write(data/"Sea/NKSQ/NKSQ.cfg","[Unit]\nClassName=KSQ\nUnitType=102\nDisplacement=1960\nRenownAwarded=60\n");
            write(data/"Air/EnglishNames.cfg","[Names]\nTBF=Avenger\n");
            write(data/"Air/TBF/TBF.cfg","[Unit]\nClassName=TBF\nRenownAwarded=25\n");
        }
        const auto save = host.cfgPath_ / "Careers/COOP_TEST/0/1.psc";
        const std::string base = "[PLAYER_SUBMARINE]\nClassName=SSTypeVIIC\nUnitName=U-707\nH01=GHG\n";
        const auto shared = base + "Z01=data/objects/Turm7c_3_hd\nR01=FuMO30\nCrtYear=1943\nCrtMonth=6\n"
            "CrtDay=2\nCrtHour=4\nCrtMin=29\nPatrolArea=BD39\nDeparturePointLong=-286145\n"
            "DeparturePointLat=5673412\nDeparturePointHeading=180\n";
        if (port) {
            for (auto panel : {&host, &guest})
                write(panel->gamePath_ / "data/Cfg/Basic.cfg",
                      "[SUBMARINE1]\nName1=VIIC\n[SUBMARINE_AMMO3]; VII\nType=1\nVersion=1\nSNK_MASK=Mask7\n"
                      "[Z01]\nIdx7=7\nDummy7=data/objects/Turm7c_3_hd\nIdx8=8\nDummy8=data/objects/Turm7c_4_hd\n"
                      "[A01]\nIdx2=7\nDummy2=Shield\n[EQUIP2]\nNameIdx1=1271\nNbSub1=1\nSub10=1\nName10=KDB\n"
                      "[EQUIP4]\nNameIdx1=1276\nNbSub1=1\nSub10=1\nName10=FuMO30\nNameIdx2=1277\nName2=FuMO61\n");
            const auto dir = save.parent_path().parent_path();
            portFiles(dir, false);
            auto slots = patrol::portSaves(dir, host.gamePath_);
            check(slots.size() == 2 && slots.front().after && slots.front().error.empty() &&
                  slots.front().boat.equipment[14] == "NULL", "Post-patrol equipment");
            rejects([&]{host.choosePort(slots.front(), true);}, "Previous return supplied new orders");
            const auto saves = sh3::saves::list(dir,host.gamePath_);
            check(saves.size()==2 && !saves[0].departure() && saves[1].departure(), "Incorrect REC markers");
            host.applySave(saves.back(),true);
            const auto& gear = host.nativeBoat_->equipment;
            check(host.nativeMission_->date == "194306020429" && gear[2] == "Shield" &&
                  gear[10] == "Mask7" && gear[11] == "NULL" && gear[12] == "KDB", "Port catalog or date");
        } else {
            write(save, shared.c_str());
            write(save.parent_path() / "1.sav", "host");
            write(save.parent_path().parent_path() / "Careers.cfg", "[CAREER 000]\n");
            const auto saves = sh3::saves::list(host.cfgPath_/"Careers",host.gamePath_);
            check(saves.size()==1 && saves[0].source==save, "Missing save at sea");
            host.applySave(saves[0],true);
        }
        sh3::LiveState live;
        const auto step = [&] {
            auto h = host.outgoing(), g = guest.outgoing();
            host.update(live, g, {{11,true}, {22,false,0x0100007f,{},g}});
            guest.update(live, h, {{11,false,0,{},h}, {22,true}});
        };
        const auto wait = [&](auto ready, const char* message) {
            const auto end = std::chrono::steady_clock::now() + 4s;
            do {
                step();
                if (ready()) return;
                std::this_thread::sleep_for(25ms);
            } while (std::chrono::steady_clock::now() < end);
            throw std::runtime_error(std::string(message) + " " + host.nativeMessage_ + " " +
                guest.transferError_ + " " + guest.nativeMessage_);
        };
        wait([&]{return guest.guestChoosing_;}, "Guest did not receive seed");
        step();
        check(host.fleet_.empty() && !host.nativePeer_, "Seed was used as the guest's choice");
        if (port) {
            check(sh3::share::latestSave(guest.seedRoot_, false).empty(), "Unexpected sea save");
            // The installed host seed is not the guest's choice. Simulate SH3
            // truncating the port file and then saving a customized tower.
            const auto directory = guest.seedRoot_;
            const auto gear = directory / "Careers_0.cfg";
            auto& watch = guest.guestSaves_;
            watch.start(directory, guest.gamePath_);
            const auto now = patrol::GuestSaveWatch::Clock::now() - 15s;
            check(!watch.poll(directory, guest.gamePath_, true, now) && !watch.pending(),
                  "Installation triggered automatic acceptance");
            write(gear, "[CAREER 001]\nZ01=8\n");
            check(!watch.poll(directory, guest.gamePath_, true, now + 1s) && watch.pending(), "Missing debounce");
            rejects([&]{ watch.poll(directory, guest.gamePath_, true, now + 3s); }, "Incomplete port save accepted");
            check(guest.outgoing() == "B10 " + host.nativeMission_->id, "Unfinished profile leaked to host");
            portFiles(directory, true);
            check(!watch.poll(directory, guest.gamePath_, true, now + 5s), "Resumed save bypassed debounce");
            {
                std::ofstream writer(gear, std::ios::app);
                check(writer.good(), "Cannot simulate SH3 writer");
                rejects([&]{ watch.poll(directory, guest.gamePath_, true, now + 7s); }, "Open writer ignored");
                check(watch.pending(), "Active writer released guest readiness");
            }
            // Let the regular update loop recover without restarting the watcher.
            wait([&]{return guest.port_.has_value() && host.fleet_.size() == 2;}, "Menu save was not sent automatically");
            check(!guest.guestChoosing_ && guest.port_->index == 1 && !guest.port_->after &&
                  guest.nativeBoat_->equipment[0] == "data/objects/Turm7c_4_hd", "Wrong automatic slot or tower");
            check(host.nativeBoat_->equipment[14] == "FuMO30", "Guest replaced host equipment");
            int index = -1;
            const auto existing = sh3::share::installCareer(sh3::share::packCareer(host.seedRoot_, 1),
                guest.cfgPath_, *host.nativeExchange(), guest.gamePath_, &index);
            check(index == 1 && patrol::portDeparture(existing, guest.gamePath_, 1).boat == *guest.nativeBoat_,
                  "Guest build overwritten on reconnect");
        } else {
            const auto dir = guest.seedRoot_ / "1";
            write(dir / "custom.psc", (base + "Z01=data/objects/Turm7c_4_hd\nR01=FuMO61\n").c_str());
            write(dir / "custom.sav", "guest");
        }
        wait([&]{return host.fleet_.size() == 2;}, "Custom guest save not sent");
        check(host.fleet_[1].equipment[14] == "FuMO61", "Wrong guest radar");
        check(host.nativeExchange()->orders == career::Orders::patrol &&
              guest.nativeExchange()->orders == career::Orders::patrol, "Missing automatic orders");
        using patrol::EquipmentMode;
        check(host.nativeExchange()->equipmentMode == EquipmentMode::mounts &&
              guest.nativeExchange()->equipmentMode == EquipmentMode::mounts, "Unsafe default gear");
        for (auto mode : {EquipmentMode::stock, EquipmentMode::mounts}) {
            if (stock && mode == EquipmentMode::mounts) break;
            host.equipmentMode_ = mode;
            step();
            check(host.fleet_.empty(), "Stale equipment reply kept fleet ready");
            wait([&]{return host.fleet_.size() == 2 && guest.nativeExchange() &&
                           guest.nativeExchange()->equipmentMode == mode;}, "Loadout not echoed");
        }
        host.lanRealism_ = port ? 0 : sh3::realism::all;
        step();
        check(host.fleet_.empty(), "Stale realism reply kept fleet ready");
        wait([&]{return host.fleet_.size() == 2 && guest.nativeExchange() &&
                       guest.nativeExchange()->realism == host.lanRealism_;}, "Realism not echoed");
        if (port) {
            departureView(host,root/"host-ui.txt");
            departureView(guest,root/"guest-ui.txt");
        }
        host.prepareMission();
        wait([&]{return host.peerInstalled_;}, "Mission not installed");
        if (port) {
            // A second edit to the current post-patrol record supersedes the
            // installed mission. The host retains its own orders and boat.
            const auto rev = host.nativeMission_->revision;
            const auto current = guest.seedRoot_ / "Careers.cfg";
            auto changed = read(current);
            changed.replace(changed.find("RadarUpg=-1"), 11, "RadarUpg=1276");
            write(current, changed.c_str());
            wait([&]{return !host.installedGuest_ && host.fleet_.size() == 2;}, "Old mission not withdrawn");
            check(guest.port_ && guest.port_->after && guest.missionRevision_ == 0 &&
                  host.fleet_[1].equipment[14] == "FuMO30" && host.nativeMission_->grid == "BD39",
                  "Post-patrol edit lost or changed host orders");
            portFiles(guest.seedRoot_, false);
            wait([&]{return guest.port_ && !guest.port_->after && host.fleet_.size() == 2;}, "Repeated save lost");
            portFiles(guest.seedRoot_, true);
            wait([&]{return host.fleet_.size() == 2 && host.fleet_[1].equipment[14] == "FuMO61";},
                 "Last edit did not reach host");
            host.prepareMission();
            wait([&]{return host.peerInstalled_;}, "Updated mission not installed");
            check(host.nativeMission_->revision == rev + 1 && guest.missionRevision_ == rev + 1,
                  "New loadout reused obsolete mission");
        }
        const auto name = career::missionName(*host.nativeMission_);
        const auto map = read(host.gamePath_ / "data/MultiMissions/English" / name / (name + ".mis"));
        check(map.find("[Objective 1]") != map.npos && map.find("ZoneName=Coop_BD39") != map.npos &&
              map.find("CO-OP TEST") == map.npos && map.find("Patrol grid BD39 for 24 hours") != map.npos, "Wrong group orders");
        check(map.find("[Unit 2]\r\nName=U-707-2\r\n") != map.npos, "Duplicate mission name");
        check(map.find("Lat=5673292.000000") != map.npos, "Wrong second VIIC spawn");
        wchar_t image[32768]{};
        check(GetModuleFileNameW(nullptr, image, 32768) != 0, "Test image");
        const auto fixture = root / "sh3.exe";
        fs::copy_file(image, fixture);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        std::wstring command = L"sh3.exe --profile-fixture";
        check(CreateProcessW(fixture.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                             nullptr, nullptr, &startup, &process) != FALSE, "Test process");
        sh3::Handle gameHandle(process.hProcess), thread(process.hThread);
        live.pid = process.dwProcessId;
        live.missionTime = "1943-06-30T22:04:00Z"; // Stale solo clock in the LAN lobby.
        write(host.cfgPath_ / "themap.map", "ordinary mission");
        host.nextMapRead_ = {};
        step();
        check(host.patrolGrid().empty() && !host.autoAttempted_, "Unrelated lobby armed");
        for (auto panel : {&host, &guest}) write(panel->cfgPath_ / "themap.map", map.c_str());
        wait([&]{return host.nativeStartup_.peerReady() && guest.nativeStartup_.peerReady();}, "Not armed");
        OverlayContent notice;
        host.noticeUntil_ = {};
        host.overlay(notice, false);
        check(notice.caption.find(L"Все панели готовы") == 0, "Missing lobby notice before loading");
        check(!host.inMission() && !guest.inMission(), "Stale solo clock mistaken for gameplay");
        check(host.patrolGrid() == "BD39" && guest.patrolGrid() == "BD39", "Missing Discord grid before apply");
        for (auto panel : {&host, &guest}) {
            for (auto file : {"PlayerSettings.cfg", "PlayerSettings0.cfg", "PlayerSettings1.cfg"})
                write(panel->cfgPath_ / file, (base + "Z01=data/objects/Turm7c_2_hd\nR01=NULL\n").c_str());
        }
        live.missionTime = "1943-06-02T04:29:00Z";
        wait([&]{return host.nativeStartup_.status().state == patrol::State::applied &&
                       guest.nativeStartup_.status().state == patrol::State::applied;}, "Not applied");
        for (auto panel : {&host, &guest}) {
            const auto& cfg = panel->cfgPath_;
            const auto first = read(cfg / "PlayerSettings0.cfg");
            const auto second = read(cfg / "PlayerSettings1.cfg");
            check(second.find("UnitName=U-707-2") != second.npos &&
                  first.find("H01=GHG") != first.npos && first.find("H02=KDB") == first.npos &&
                  first.find("R01=NULL") != first.npos && second.find("R01=NULL") != second.npos,
                  "Changed LAN sensors or missed hull alias");
            check(first.find(stock ? "Turm7c_2_hd" : "Turm7c_3_hd") != first.npos &&
                  second.find(stock ? "Turm7c_2_hd" : "Turm7c_4_hd") != second.npos &&
                  first.find("PatrolArea=BD39") != first.npos && second.find("PatrolArea=BD39") != second.npos &&
                  read(cfg / "PlayerSettings.cfg") == (panel == &host ? first : second),
                  "Same class and hull name mixed up two captains");
        }
        for (auto panel : {&host, &guest}) {
            const auto journal = read(panel->nativeStartup_.status().journal);
            check(journal.find("realism unavailable") != std::string::npos &&
                  panel->nativeStartup_.status().liveRealism == -1 &&
                  !fs::exists(panel->cfgPath_ / "GameplaySettings.cfg"),
                  "Unsupported game bypassed the realism guard or changed the local config");
            if (stock) {
                check(journal.find("armament generated_local=stock") != std::string::npos &&
                      journal.find("armament skipped") == std::string::npos, "Stock preset touched armament");
                continue;
            }
            check(journal.find("armament skipped unsupported game image") != std::string::npos &&
                  journal.find("armament generated_local=different fields=Z01") != std::string::npos,
                  "Unsupported build or stock mount mismatch was not reported");
        }
        // Feed the same confirmed fixes the real tracker supplies, then
        // exercise both panels and Tab through the normal room exchange.
        const auto square = *career::station(host.nativeMission_->grid);
        auto now = patrol::gmtSeconds(live.missionTime);
        const patrol::Position centre{square.x, square.y};
        host.watch_.sample(square, now, centre);
        host.watch_.sample(square, now += 512, centre);
        step();
        OverlayContent hostTab, guestTab;
        host.overlay(hostTab, true);
        guest.overlay(guestTab, true);
        check(hostTab.orders && guestTab.orders && hostTab.caption == guestTab.caption &&
              guestTab.caption.find(L"00:08:32") != std::wstring::npos, "Guest Tab did not follow host");
        for (int i = 512; i < 86400; i += 512)
            host.watch_.sample(square, now += std::min(512, 86400-i), centre);
        step();
        host.overlay(hostTab, true);
        guest.overlay(guestTab, true);
        check(hostTab.caption == guestTab.caption && guestTab.caption.find(L"Обе задачи выполнены") !=
              std::wstring::npos, "Guest did not see completion");
        for (auto panel : {&host, &guest}) {
            const auto logs = panel->nativeJournal_.parent_path();
            check(read(logs / "patrol.partial").find("Seconds=86400\nReached=1\nComplete=1") != std::string::npos &&
                  !fs::exists(logs / "patrol.state"), "Missing progress or premature return");
        }
        if (stock) {
            wait([&]{return read(host.nativeJournal_.parent_path()/"combat.log").find("file_watch=on")!=std::string::npos &&
                             read(guest.nativeJournal_.parent_path()/"combat.log").find("file_watch=on")!=std::string::npos;},
                 "Combat watches not started");
            const auto ship="[Log Entry 0]\nEntryText=Ship sunk!|Grid AN 43|Merchant, 2042 tons\nDate=19430602\nTime=429\n";
            write(guest.cfgPath_/"hit.clg",ship);
            wait([&]{return guest.fleetLog_.scores().guest.merchants==1;},"Guest kill not broadcast");
            write(host.cfgPath_/"hit.clg",(std::string(ship)+
                "[Log Entry 1]\nEntryText=Plane down!|Grid AM 52|Avenger\nDate=19430602\nTime=429\n").c_str());
            host.overlay(hostTab,true);
            guest.overlay(guestTab,true);
            check(hostTab.combat && guestTab.combat && hostTab.rows==guestTab.rows &&
                  guestTab.rows[1][1]==L"2042" && guestTab.rows[2][3]==L"1" &&
                  !fs::exists(host.nativeJournal_.parent_path()/"results.state"),"Live Tab missing before return");
            host.returnClock_=host.lastPatrolDate_;
            host.lostBoats_=2;
            host.fleetLog_.closing=true;
            wait([&]{return host.scoresAcknowledged_;},"Journal did not close without screenshot");
            host.overlay(hostTab,true);
            guest.overlay(guestTab,true);
            check(hostTab.combat && guestTab.combat && hostTab.rows==guestTab.rows &&
                  guestTab.rows[1][1]==L"2042" && guestTab.rows[2][1]==L"2042" &&
                  guestTab.rows[0][5]==L"1" && guestTab.rows[2][2]==L"1" &&
                  guest.nativeReturn_->scores->host.renownHundredths==2500 &&
                  guest.nativeReturn_->scores->guest.renownHundredths==6000 &&
                  guest.nativeReturn_->scores->lostBoats==2 &&
                  read(host.nativeJournal_.parent_path()/"results.state")==read(guest.nativeJournal_.parent_path()/"results.state"),
                  "End-of-patrol duplicate or wrong Tab/receipt");
            check(WaitForSingleObject(gameHandle.get(),6000)==WAIT_OBJECT_0,"Fixture did not exit");
            return;
        }
        auto restart = [&] {
            for (auto file : {"PlayerSettings.cfg", "PlayerSettings0.cfg", "PlayerSettings1.cfg"})
                write(guest.cfgPath_ / file, (base + "Z01=data/objects/Turm7c_2_hd\nR01=NULL\n").c_str());
        };
        restart();
        wait([&]{return read(guest.cfgPath_ / "PlayerSettings1.cfg").find("UnitName=U-707-2") != std::string::npos;},
             "Repeated start lost the guest profile");
        write(guest.cfgPath_ / "themap.map", "different mission");
        restart();
        guest.nextMapRead_ = {};
        step();
        std::this_thread::sleep_for(300ms);
        check(guest.patrolGrid().empty() && read(guest.cfgPath_ / "PlayerSettings1.cfg").find("Turm7c_2_hd") != std::string::npos,
              "Another lobby inherited patrol equipment or Discord grid");
        check(WaitForSingleObject(gameHandle.get(), 6000) == WAIT_OBJECT_0, "Fixture did not exit");
    }
};

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--profile-fixture") {
        Sleep(3100);
        return 0;
    }
    try {
        if (argc == 4 && std::string_view(argv[1]) == "--check-armament") {
            std::cout << patrol::checkArmament(std::stoul(argv[2]), patrol::readBoat(argv[3])) << '\n';
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--check-grids") {
            std::ifstream input(argv[2]);
            std::set<std::string> grids;
            for (std::string line; std::getline(input, line);) {
                const auto eq = line.find('=');
                if (eq == line.npos) continue;
                const auto pos = line.find_first_not_of(" \t", eq + 1);
                if (pos == line.npos || pos + 4 > line.size()) continue;
                const auto grid = line.substr(pos, 4);
                if (grid.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ", 0) != 2 ||
                    grid.find_first_not_of("0123456789", 2) != grid.npos ||
                    (pos+4 < line.size() && std::isalnum(static_cast<unsigned char>(line[pos+4])))) continue;
                const auto area = career::station(grid);
                if (!area || !area->contains(area->x, area->y) || area->seconds != 86400 ||
                    career::reachSection(*area, grid, grid).find("ZoneName=Coop_" + grid) == std::string::npos)
                    throw std::runtime_error("Missing patrol square " + grid);
                grids.insert(grid);
            }
            check(!grids.empty(), "No patrol squares in Flotilla.cfg");
            std::cout << grids.size() << " unique patrol squares resolved\n";
            return 0;
        }
        Workspace workspace;
        if (argc == 2 && std::string_view(argv[1]) == "--return") {
            CareerPanelFixture::continuation(workspace.directory());
            std::cout << "Personal return, medals, replacement, calendar and replay guards passed\n";
            return 0;
        }
        if ((argc == 6 || (argc == 7 && std::string_view(argv[6]) == "--keep-host")) &&
            std::string_view(argv[1]) == "--check-return") {
            const fs::path game = argv[2], source = argv[3];
            std::string nextDate, nextGrid, seed;
            std::optional<patrol::PortSave> host;
            fs::path hostCopy;
            for (int i = 0; i < 2; ++i) {
                const auto local = workspace.directory() / std::to_string(i) / "Careers" / "COPY";
                fs::create_directories(local);
                fs::copy(source, local, fs::copy_options::recursive);
                const auto before = sh3::share::packCareer(local, 1);
                const auto plan = patrol::planReturn(argv[4 + i], i == 1, local, game, i == 1);
                std::cout << plan.slot << " " << plan.name << " " << plan.nextDate << " " << plan.nextGrid << " "
                          << plan.balance << " crew=" << plan.crew << " badges=" << plan.badges
                          << " medals=" << plan.medals << " new=" << plan.replacement << '\n';
                patrol::applyReturn(plan);
                rejects([&] { patrol::applyReturn(plan); }, "Double credit");
                rejects([&] { patrol::planReturn(argv[4 + i], i == 0, local, game); }, "Wrong captain");
                check(sh3::share::packCareer(local, 1) == before, "Original career changed");
                const auto copy = local.parent_path() / plan.name;
                const auto slots = patrol::portSaves(copy, game);
                const auto next = patrol::portDeparture(copy, game, plan.index + 1);
                check(slots.front().after && slots.front().mission.date == plan.end &&
                          next.mission.date == plan.nextDate && next.mission.grid == plan.nextGrid &&
                          ((next.boat.name != plan.boat) == bool(i)),
                      "Incorrect port save");
                check(read(copy / "Careers.cfg").find("Renown=" + std::to_string(plan.balance)) !=
                              std::string::npos &&
                          read(copy / "Patrols.cfg")
                                  .find("DeltaRenown=" + std::to_string(plan.score.renownHundredths / 100.)) !=
                              std::string::npos,
                      "Personal balance or patrol reward changed");
                if (!i) {
                    nextGrid = plan.nextGrid;
                    nextDate = plan.nextDate;
                    seed = sh3::share::packCareer(copy, plan.index + 1);
                    host = next;
                    hostCopy = copy;
                    continue;
                }
                const auto personal = sh3::share::packCareer(copy, plan.index + 1);
                int portIndex = -1;
                patrol::Exchange offer{"123456789DEF", 1, nextDate, nextGrid, false, false, host->boat};
                offer.orders = career::Orders::patrol;
                const auto installed =
                    sh3::share::installCareer(seed, local.parent_path().parent_path(), offer, game, &portIndex);
                check(installed == copy && portIndex == plan.index + 1 &&
                          sh3::share::packCareer(installed, portIndex) == personal,
                      "Next lobby overwrote personal results");
                check(nextGrid == plan.nextGrid && nextDate == plan.nextDate, "Different next patrol");
                auto m = host->mission;
                m.id = "123456789DEF";
                const auto target = workspace.directory() / std::to_string(i) / "game";
                fs::create_directories(target / "data/MultiMissions/English");
                write(target / "sh3.exe", "");
                for (const auto& entry : fs::recursive_directory_iterator(game / "data/Submarine"))
                    if (entry.is_regular_file() && entry.path().extension() == ".cfg") {
                        const auto dest = target / entry.path().lexically_relative(game);
                        fs::create_directories(dest.parent_path());
                        fs::copy_file(entry.path(), dest);
                    }
                auto second = next.mission;
                second.id = m.id;
                career::installMission(m, target, "English", second, host->patrolFolder());
                const auto name = career::missionName(m);
                const auto map = read(target / "data/MultiMissions/English" / name / (name + ".mis"));
                check(map.find("Name=" + host->boat.name) != std::string::npos &&
                          map.find("Name=" + next.boat.name) != std::string::npos &&
                          map.find("ZoneName=Coop_" + nextGrid) != std::string::npos,
                      "Next LAN mission missing");
            }
            if (argc == 7) {
                const auto dest = fs::current_path() / hostCopy.filename();
                check(fs::create_directory(dest), "Export destination already exists");
                fs::copy(hostCopy, dest, fs::copy_options::recursive);
            }
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--check-profile") {
            // Replay a captured generated/applied pair in the isolated test directory.
            const auto temp = workspace.directory() / "boat.psc";
            const auto parse = [&](const std::string& data) {
                write(temp, data.c_str());
                return patrol::readBoat(temp);
            };
            const auto data = read(argv[2]);
            const auto generated = parse(data), saved = parse(read(argv[3]));
            using patrol::EquipmentMode;
            for (auto mode : {EquipmentMode::mounts, EquipmentMode::stock, EquipmentMode::full}) {
                const auto plan = patrol::missionProfiles({saved}, mode);
                const auto result = parse(patrol::applyBoat(data, plan.front(), "194306020429", "BE52"));
                for (size_t i = 0; i < saved.equipment.size(); ++i) {
                    const bool retain = mode == EquipmentMode::stock || (mode == EquipmentMode::mounts && i >= 9);
                    check(result.equipment[i] == (retain || saved.equipment[i].empty() ?
                          generated : saved).equipment[i], "Equipment replay mismatch");
                }
            }
            std::cout << "All modes passed for " << saved.name << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--watch") {
            patrolWatch();
            std::cout << "Patrol orders, transit, gaps, re-entry and 24 hours passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--realism") {
            sh3::realism::Match::testTable();
            const auto cfg = workspace.directory() / "GameplaySettings.cfg";
            write(cfg, "[Current]\nLimitedBatteries=false\n");
            check(!sh3::realism::read(cfg), "Incomplete realism read as zero");
            sh3::realism::apply(cfg, 0);
            check(sh3::realism::read(cfg) == 0, "Failed to read all-off profile");
            std::cout << "LAN realism and restoration passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--crew") {
            crewArmament(workspace.directory());
            std::cout << "Crew presets and restoration passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--stock-lobby") {
            CareerPanelFixture::run(workspace.directory(), false, true);
            std::cout << "Stock equipment lobby passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--port-lobby") {
            CareerPanelFixture::run(workspace.directory(), true);
            std::cout << "Port-only lobby preparation passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--lobby") {
            CareerPanelFixture::run(workspace.directory());
            std::cout << "Host and guest lobby preparation passed\n";
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--combat") {
            combatLog(workspace.directory());
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "--check-combat") {
            sh3::combat::Catalog catalog(fs::u8path(argv[2]));
            sh3::combat::History h;
            for (const auto& event:catalog.log(fs::u8path(argv[3]))) {
                std::cout << event.date << ' ' << event.grid << ' ' << event.id << ' ' << event.tons
                          << " nominal=" << event.nominal << '\n';
                h.append(event);
            }
            std::cout << "merchants=" << h.merchants << " tons=" << h.merchantTons
                      << " warships=" << h.warships << " tons=" << h.warshipTons << " planes=" << h.planes << '\n';
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--browser") {
            CareerPanelFixture::browser(workspace.directory());
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--renown-debug") {
            renownDebug(workspace.directory());
            std::cout << "Career renown grants and restoration passed\n";
            return 0;
        }
        faultFilter();
        clockWatch();
        cycle(workspace.directory());
        missionCleanup(workspace.directory());
        players(workspace.directory());
        lan(workspace.directory());
        realismSettings(workspace.directory());
        nativeDeparture(workspace.directory());
        std::cout << "Career import, two persisted patrols, awards, missions and LAN synchronization passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
