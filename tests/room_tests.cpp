#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "live_link.h"
#include <iostream>
#include <thread>
#include <stdexcept>

using namespace std::chrono_literals;

// Use real UDP sockets and the production time handshake, without touching a game.
namespace sh3 {
static const LiveSession* loading = nullptr;
LiveSession::LiveSession(std::filesystem::path, bool) {
    state_.pid = 1;
    setAcceleration(1);
}
bool LiveSession::atScale(int speed) const { return state_.target == speed; }
bool LiveSession::scaleAllowed(int) const { return true; }
void LiveSession::setAcceleration(int speed) {
    state_.target = speed;
    state_.accelerated = speed > 1;
    state_.canEnable = speed == 1;
    state_.scale = ScaleFields{float(speed), float(speed), 1024, 1024};
}
void LiveSession::recordEvent(const char*, const std::string&) {}
void LiveSession::tick() {
    state_.missionTime = std::to_string(GetTickCount64());
    state_.canEnable = state_.target == 1 && this != loading;
}
}

int main() try {
    using namespace sh3;
    const auto code = newRoomCode();
    std::vector<std::unique_ptr<LiveLink>> links;
    std::vector<std::unique_ptr<LiveSession>> games;
    auto yes = [](DWORD){ return true; };
    auto join = [&] {
        const auto i = links.size();
        games.push_back(std::make_unique<LiveSession>("", i != 0));
        auto& link = links.emplace_back(std::make_unique<LiveLink>(
            LanSettings{i ? L"127.0.0.1" : L"", code, 36337}, yes, yes));
        link->setPlayer({"Wolf" + std::to_string(i), Avatar::custom, std::string(avatarBytes, char(i))});
        link->setCareerFrame("boat" + std::to_string(i));
    };
    auto wait = [&](auto condition, const char* message, int ms = 5000) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        do {
            for (size_t i = 0; i < links.size(); ++i) {
                if (!links[i]) continue;
                games[i]->tick();
                links[i]->tick(*games[i]);
            }
            if (condition()) return;
            std::this_thread::sleep_for(10ms);
        } while (std::chrono::steady_clock::now() < until);
        throw std::runtime_error(message);
    };
    auto allAt = [&](int speed) {
        for (size_t i = 0; i < links.size(); ++i)
            if (links[i] && !games[i]->atScale(speed)) return false;
        return true;
    };
    for (size_t i = 0; i < maxCaptains; ++i) join();
    auto& host = *links[0];
    wait([&]{
        if (!host.view().canStart) return false;
        for (size_t i = 0; i < links.size(); ++i) {
            const auto& roster = links[i]->view().roster;
            if (roster.size() != maxCaptains || !roster[i].self) return false;
            for (size_t j = 0; j < roster.size(); ++j) {
                if (roster[j].id != host.view().roster[j].id || !roster[j].profile ||
                    roster[j].profile->name != "Wolf"+std::to_string(j) ||
                    roster[j].profile->rgba != std::string(avatarBytes, char(j)) ||
                    (j != i && roster[j].career != "boat"+std::to_string(j))) return false;
            }
        }
        return true;
    }, "Eight-way roster/profile or career exchange failed");
    join();
    wait([&]{return !links.back()->view().connected && links.back()->view().message.find(L"8 / 8") != std::wstring::npos;},
         "Ninth captain was not rejected");
    links.pop_back();
    games.pop_back();
    loading = games[7].get();
    wait([&]{return !host.view().canStart;}, "Last guest readiness ignored");
    host.toggle(*games[0], 1024);
    host.tick(*games[0]);
    if (host.view().inProgress) throw std::runtime_error("Partial fleet started");
    loading = nullptr;
    wait([&]{return host.view().canStart;}, "Group never became ready");
    host.toggle(*games[0], 1024);
    wait([&]{return allAt(1024);}, "Map and synchronized start failed");
    host.setHostOptions({false, 500});
    host.step(*games[0], -1, false);
    wait([&]{return allAt(512);}, "Eight-player retarget failed");
    links[6]->stopForMap(*games[6]);
    wait([&]{return allAt(1) && host.view().canStart;}, "Map stop not propagated");
    host.toggle(*games[0], 2);
    wait([&]{return allAt(2);}, "Second start failed");
    links[4].reset();
    wait([&]{return allAt(1) && host.view().roster.size() == 7;}, "Missing guest failed to stop room");
    join();
    wait([&]{return host.view().roster.size() == 8 && links.back()->view().roster.size() == 8 &&
                     links.back()->view().roster.back().self && host.view().roster.back().profile &&
                     host.view().roster.back().profile->name == "Wolf8";}, "Vacant slot not reclaimed");
    host.setCareerFrame("boat0", true);
    Sleep(5500);
    host.tick(*games[0]);
    if (host.view().roster.size() != 8 || host.careerFrame().empty())
        throw std::runtime_error("Loading pause lost prepared captains");
    std::cout << "Eight captains, profile relay, limit, synchronized speeds, disconnect and rejoin passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
