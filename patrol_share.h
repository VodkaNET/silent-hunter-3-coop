#pragma once
#include <functional>

#include "lan_transport.h"
#include "native_patrol.h"

#include <future>
#include <memory>

namespace sh3::share {

using Path = std::filesystem::path;
using Progress = std::atomic<int>;

// The receiver supplies the destination. Network data cannot select a game or config folder.
// Work only on a fresh staging copy. Publish with a non-replacing rename.
void publishContinuation(const std::filesystem::path& source, int index, const std::string& name,
                         bool guest, const std::function<void(const std::filesystem::path&)>& prepare);
std::string packCareer(const Path& source, int portIndex = -1);
Path installCareer(std::string_view packet, const Path& cfg, const patrol::Exchange& offer,
                   const Path& game = {}, int* portIndex = nullptr);
Path latestSave(const Path& root, bool required = true);
std::string packMission(const Path& game, const career::Manifest& mission, bool german);
// SH3 copies the selected LAN scenario to the local configuration folder.
bool lobbyMatches(const Path& cfg, std::string_view packet);
void archiveDeparture(std::string_view packet, const Path& logs, const patrol::Exchange& offer,
                      const patrol::Boat& guest, const patrol::Fleet& fleet = {});
void installMission(std::string_view packet, const Path& game, const patrol::Exchange& offer,
                    const patrol::Boat& guest, const patrol::Fleet& fleet = {});

class Publisher {
public:
    Publisher(const LanSettings& settings, std::string id, std::string career);
    ~Publisher();
    Publisher(const Publisher&) = delete;
    Publisher& operator=(const Publisher&) = delete;
    void setPeer(std::uint32_t ipv4);
    void setPeers(std::vector<std::uint32_t> addresses);
    void setMission(int revision, std::string mission);
private:
    struct Server;
    std::unique_ptr<Server> server_;
};

std::string fetch(const LanSettings& settings, const std::string& id, int revision, Progress& progress);

} // namespace sh3::share
