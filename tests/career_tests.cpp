
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "career.h"
#include "live_link.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
namespace career = sh3::career;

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

void cycle(const fs::path& root) {
    const auto source = root / "source" / "123.psc";
    const auto game = root / "game";
    write(source, "[PLAYER_SUBMARINE]\nClassName=SSTypeVIIB\nUnitName=U-45\n"
          "CrtYear=1939\nCrtMonth=9\nCrtDay=1\nCrtHour=10\nCrtMin=40\nPatrolArea=AL36\n"
          "DeparturePointLong=1218729.0\nDeparturePointLat=6521451.0\nDeparturePointHeading=50.251987\n");
    write(game / "sh3.exe", "");
    write(game / "data/Submarine/NSS_Uboat7/NSS_Uboat7.cfg",
          "[Unit]\nClassName=SSTypeVIIB\nUnitType=200\nHumanPlayable=YES\n");
    fs::create_directories(game / "data/MultiMissions/English");
    const auto file = root / "host" / "campaign.state";
    const auto guestFile = root / "guest" / "guest.id";
    check(!career::load(file), "Missing campaign should allow import");
    const auto identity = career::guestIdentity(guestFile, "FEDCBA987654");
    check(career::guestIdentity(guestFile, "ABCDEF012345") == identity, "Guest identity changed across restarts");
    auto campaign = career::importSave(source, "001122ABCDEF");
    check(campaign.next.date == "193909011040" && campaign.next.grid == "AL36", "Bad imported departure");
    check(!career::validDate("194102290000") && career::validDate("194002290000"), "Invalid calendar accepted");

    auto request = career::GuestUpdate{identity, campaign.next.id, campaign.next.patrol, false, {}};
    rejects([&] { career::prepare(campaign, request); }, "Unready captain started a patrol");
    request.ready = true;
    const auto start = career::decodeGuest(career::encode(request));
    check(start.has_value(), "Guest ready did not round-trip");
    campaign = career::prepare(campaign, *start);
    career::installMission(campaign.next, game, "English");
    career::installMission(campaign.next, game, "English");
    const auto name = career::missionName(campaign.next);
    const auto mission = game / "data/MultiMissions/English" / name / (name + ".mis");
    std::ifstream contents(mission, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(contents), {}};
    check(text.find("[Unit 1]\r\nName=U-45") != std::string::npos &&
          text.find("[Unit 2]\r\nName=Coop Guest") != std::string::npos, "Both boats must exist in the LAN mission");
    check(text.find("Year=1939\r\nMonth=9\r\nDay=1") != std::string::npos, "Mission date mismatch");
    auto conflict = campaign.next;
    conflict.heading = 70;
    rejects([&] { career::installMission(conflict, game, "English"); }, "Conflicting mission was overwritten");

    career::save(file, campaign);
    campaign = career::load(file).value();
    check(campaign.underway && campaign.next.patrol == 1, "Open patrol status did not survive restart");
    rejects([&] { career::finish(campaign, "193909010000", {100, 10}, {400, 50}); }, "Calendar moved backwards");
    campaign = career::finish(campaign, "193909032025", {22068, 6500}, {6396, 700});
    career::save(file, campaign);
    rejects([&] { career::finish(campaign, "193909032025", {22068, 6500}, {6396, 700}); }, "Duplicate award accepted");
    campaign = career::load(file).value();
    const auto guest = career::decodeHost(career::encode(career::view(campaign)));
    check(guest && guest->mission.date == "193909032025" && guest->mission.patrol == 2 &&
          guest->guest.tonnage == 6396 && guest->guest.renownTenths == 700 &&
          guest->host.tonnage == 22068 && guest->host.renownTenths == 6500, "First result did not match across peers");
    rejects([&] { career::prepare(campaign, request); }, "Obsolete readiness accepted");
    request.patrol = 2;
    auto impostor = request;
    impostor.identity = "998877ABCDEF";
    rejects([&] { career::prepare(campaign, impostor); }, "Another guest took the existing captain slot");
    campaign = career::prepare(campaign, request);
    career::installMission(campaign.next, game, "English");
    check(career::missionName(campaign.next) != name, "Patrol IDs must be unique");
    campaign = career::finish(campaign, "193909051109", {10, 15}, {20, 25});
    career::save(file, campaign);
    campaign = career::load(file).value();
    const auto result = career::view(campaign);
    check(result.mission.patrol == 3 && result.mission.date == "193909051109" &&
          result.host.tonnage == 22078 && result.host.renownTenths == 6515 &&
          result.guest.tonnage == 6416 && result.guest.renownTenths == 725, "Second patrol totals did not persist");
    check(!career::decodeHost(career::encode(result) + " unexpected"), "Extra host data was accepted");
    check(!career::decodeGuest("G FEDCBA987654 001122ABCDEF 3 1 1 -10 70"), "Invalid guest report accepted");
}

void lan(const fs::path& root) {
    const auto code = sh3::newRoomCode();
    constexpr std::uint16_t port = 36331;
    sh3::LiveLink host({L"", code, port});
    sh3::LiveLink guest({L"127.0.0.1", code, port});
    sh3::LiveSession first(root / "logs-host");
    sh3::LiveSession second(root / "logs-guest", true);
    const auto campaign = career::load(root / "host/campaign.state").value();
    const auto state = career::encode(career::view(campaign));
    const auto info = career::encode(career::GuestUpdate{campaign.guestId, campaign.next.id, 3, true, {}});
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
    guest.setCareerFrame({});
    check(wait([&] { return host.careerFrame().empty() && guest.careerFrame() == state; }),
          "Outdated guest readiness did not expire while time packets kept flowing");
}
} // namespace

int main() {
    try {
        Workspace workspace;
        cycle(workspace.directory());
        lan(workspace.directory());
        std::cout << "Career import, two persisted patrols, awards, missions and LAN synchronization passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
