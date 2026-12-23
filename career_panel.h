#pragma once

#include "ui_text.h"
#include "ally_camera.h"
#include <windows.h>
#include "career.h"
#include "career_return.h"
#include "panel_images.h"
#include "live_session.h"
#include "native_patrol.h"
#include "patrol_watch.h"
#include "guest_saves.h"
#include "career_saves.h"
#include "patrol_share.h"
#include "lan_score_image.h"
#include "player_profile.h"

#include <array>
#include <chrono>
#include <future>

class PanelGraphics;
struct OverlayContent;

namespace sh3::ui {

enum class FileMode { careerSave, game, patrol, results, scoreImage };
std::filesystem::path configDirectory();
std::filesystem::path selectFile(HWND owner, FileMode mode, const std::filesystem::path& initial = {});

} // namespace sh3::ui

class ReturnPanel {
public:
    void draw(HWND window, bool guest, const std::filesystem::path& logs,
              const std::filesystem::path& detectedGame);
private:
    std::filesystem::path game_, selected_, source_;
    bool opened_ = false, lost_ = false;
    std::string notice_;
    std::optional<sh3::patrol::ReturnPlan> plan_;
};

class CareerPanel {
    friend struct CareerPanelFixture;
public:
    CareerPanel(std::filesystem::path directory, const sh3::LanSettings& room);
    void update(const sh3::LiveState& live, const std::string& received, const sh3::Roster& room);
    bool preparing() const { return nativeStartup_.status().state == sh3::patrol::State::waiting; }
    bool inMission() const { return nativeInMission_; }
    std::string patrolGrid() const {
        if (nativeReturn_ || (verifiedLobby_ && lobbyGrid_.empty())) return {};
        const auto applied = nativeStartup_.appliedGrid();
        return applied.empty() ? lobbyGrid_ : applied;
    }
    const sh3::Roster& patrolRoster() const { return departureRoster_; }
    void draw(HWND window, const PanelGraphics& graphics, ReturnPanel& returns);
    void scoreShortcut(bool confirm, bool automatic = false);
    bool cameraAvailable() const { return cameraAvailable_; }
    void cameraKey(bool jump);
    void overlay(OverlayContent& content, bool tab) const;
    void drawMultiplayer(HWND window, const PanelGraphics& graphics);
    void playerNames(std::string host, std::string guest);
    bool ordinaryInvite() const { return nativePeer_ && nativePeer_->date.empty(); }
    std::string outgoing() const;

private:
    void choosePort(sh3::patrol::PortSave slot, bool career);
    void drawSavePicker(HWND window, bool career);
    void applySave(const sh3::saves::Record& record, bool career);
    std::optional<sh3::patrol::PortSave> port_;
    std::vector<sh3::saves::Record> saves_;
    std::filesystem::path pickerFolder_, manualFolder_, pickerGame_;
    std::string pickerError_;
    size_t saveIndex_ = 0;
    bool scrollToSave_ = false;
    void loadBoat(const std::filesystem::path& source);
    void startSharing();
    void prepareMission();
    void updateShare(bool offered);
    void drawTransfer();
    void drawFleet(const PanelGraphics& graphics, const sh3::patrol::Exchange& order, bool started);
    void drawOrders(const sh3::patrol::Exchange& order, bool installed, bool started);
    bool drawGeneration(HWND window, bool locked, const sh3::patrol::Exchange& order);
    void drawLaunch(HWND window, const sh3::patrol::Exchange& order, const sh3::patrol::Status& state, bool ready);
    void drawRealismState(const sh3::patrol::Exchange& order, const sh3::patrol::Status& state);
    void drawBoatDetails(const sh3::patrol::Boat& boat, bool own);
    bool drawPreview(const PanelGraphics& graphics, const sh3::patrol::Boat& boat, size_t index, bool compact);
    void resetShare();
    void selectNativeMode(bool career);
    void drawNative(HWND window, bool career, const PanelGraphics& graphics);
    void drawBoat(const PanelGraphics& graphics);
    void logPatrol(const std::string& line) const;
    void updateScores();
    void saveScores(sh3::patrol::Exchange local);
    void notify(std::wstring text, int seconds = 5);
    void drawNativeScores(HWND window, const sh3::patrol::Exchange& local);
    std::optional<sh3::patrol::Exchange> nativeExchange() const;
    std::filesystem::path directory_;
    std::filesystem::path gamePath_;
    std::filesystem::path cfgPath_;
    bool guest_;
    sh3::LanSettings room_;
    std::unique_ptr<sh3::share::Publisher> publisher_;
    bool sharing_ = false, peerInstalled_ = false, peerError_ = false;
    std::string seedId_, transferId_, transferError_, shareText_;
    std::filesystem::path seedRoot_;
    int missionRevision_ = 0, transferRevision_ = 0;
    sh3::share::Progress receivedPercent_{0};
    std::future<std::string> download_;
    std::chrono::steady_clock::time_point retryAt_{};
    sh3::patrol::GuestSaveWatch guestSaves_;
    std::string saveError_;
    void acceptGuestBoat(bool changed);
    bool guestEditing() const { return guestChoosing_ || guestSaves_.pending() || !saveError_.empty(); }
    std::string pendingPacket_, departurePacket_;
    std::wstring transferNotice_;
    bool german_ = false;
    DWORD lastPid_ = 0;
    int lanRealism_ = -1;
    sh3::patrol::EquipmentMode equipmentMode_ = sh3::patrol::EquipmentMode::mounts;
    sh3::patrol::Watch watch_;
    sh3::camera::Camera camera_;
    bool cameraAvailable_=false, cameraRestricted_=false, cameraPending_=false;
    bool cameraStarted_=false, cameraRetry_=false;
    std::chrono::steady_clock::time_point cameraDeadline_{}, cameraStart_{};
    void updateCamera(bool sailing, const sh3::patrol::Status& state, const sh3::LiveState& live);
    std::unique_ptr<sh3::combat::Watch> combat_;
    bool combatStarted_ = false, finishError_ = false;
    size_t combatSlot_ = 0;
    sh3::combat::FleetLog fleetLog_;
    std::string returnClock_;
    std::chrono::steady_clock::time_point forceReturnAt_{};
    void updateCombat();
    void saveCombat();
    void drawCombatReturn();
    std::future<std::unique_ptr<sh3::patrol::HostTrack>> locating_;
    std::unique_ptr<sh3::patrol::HostTrack> track_;
    bool searchStarted_ = false;
    std::int64_t lastSample_ = 0, lastTransitLog_ = 0;
    DWORD departurePid_ = 0;
    std::chrono::steady_clock::time_point nextCheckpoint_{};
    std::string checkpointClock_;
    sh3::patrol::Progress checkpointProgress_;
    void checkpoint(const sh3::LiveState& live);
    void updateWatch(const sh3::LiveState& live, sh3::patrol::State state);
    DWORD nativePid_ = 0;
    bool nativeInMission_ = false;
    std::optional<sh3::career::Manifest> nativeMission_;
    std::optional<sh3::patrol::Boat> nativeBoat_, installedGuest_;
    sh3::Roster roomRoster_, departureRoster_;
    sh3::patrol::Fleet fleet_, preparedFleet_;
    std::vector<std::uint64_t> preparedIds_;
    size_t localSlot_ = 0;
    void readFleet();
    void freezeFleet();
    void armHost(sh3::patrol::Exchange request, bool automatic);
    void updateLobby();
    bool autoAttempted_ = false, autoWaiting_ = false, readyNotice_ = false;
    bool guestChoosing_ = false, verifiedLobby_ = false;
    std::string lobbyGrid_;
    std::chrono::steady_clock::time_point nextMapRead_{};
    std::string captainLabel(size_t slot) const;
    unsigned lostBoats_ = 0;
    std::optional<sh3::patrol::Exchange> nativePeer_, nativeReturn_;
    std::string nativeDate_;
    std::filesystem::path scoreImageJournal_;
    std::future<sh3::patrol::ScoreImage> scoreReading_;
    std::optional<sh3::patrol::ScoreImage> scoreImage_;
    std::wstring notice_;
    std::string lastPatrolDate_, scoreDate_;
    bool automaticCapture_ = false;
    bool scoresAcknowledged_ = false;
    std::string lastAutoError_;
    std::chrono::steady_clock::time_point noticeUntil_{}, nextCapture_{}, previewUntil_{};
    std::vector<int> scoreRows_;
    bool scoreReady() const;
    sh3::patrol::Scoreboard matchedScores() const;
    std::chrono::steady_clock::time_point nextReturnWrite_{};
    std::string nativeMessage_, lastNativeClock_, multiplayerId_;
    std::filesystem::path nativeJournal_, nativeSource_;
    sh3::career::SavedLoadout nativeLoadout_;
    std::string hostName_ = l10n::textHost(), guestName_ = l10n::textGuest();
    struct BoatPreview {
        std::string type;
        sh3::career::BoatSpecs specs;
        std::array<std::string, 19> equipment{};
        std::vector<sh3::career::BoatLayer> layers;
        PanelImage hull;
    };
    std::filesystem::path previewGame_;
    std::array<BoatPreview,8> previews_;
    PanelImage towerImage_, gunImage_;
    bool atlasLoaded_ = false;
    bool nativeEnabled_ = false;
    bool nativeNeedsNewRevision_ = false;
    sh3::patrol::Startup nativeStartup_;
};
