#pragma once

#include <windows.h>
#include "career.h"
#include "live_session.h"
#include "native_patrol.h"
#include "lan_score_image.h"

#include <array>
#include <chrono>
#include <future>

class PanelGraphics;

namespace sh3::ui {

enum class FileMode { careerSave, game, openArchive, saveArchive, patrol, scoreImage };
std::filesystem::path configDirectory();
std::filesystem::path selectFile(HWND owner, FileMode mode, const std::filesystem::path& initial = {});

} // namespace sh3::ui

class CareerPanel {
public:
    CareerPanel(std::filesystem::path directory, bool guest);
    void update(const sh3::LiveState& live, const std::string& received);
    void draw(HWND window, const PanelGraphics& graphics);
    void drawMultiplayer(HWND window);
    bool ordinaryInvite() const { return nativePeer_ && nativePeer_->date.empty(); }
    std::string outgoing() const;
    std::optional<sh3::career::PortView> score() const;

private:
    struct ReportFields {
        int tonnage = 0;
        std::array<char, 32> renown{};
        bool hasCounts = false;
        sh3::career::ShipCounts counts;
        void draw(const char* role);
        void set(const sh3::career::Result& result);
        std::optional<sh3::career::Result> read(bool requireRenown) const;
    };

    void importBoat(HWND window);
    void selectNativeMode(bool career);
    void drawNative(HWND window, bool career);
    void drawNativeScores(HWND window, const sh3::patrol::Exchange& local);
    std::optional<sh3::patrol::Exchange> nativeExchange() const;
    void drawHost(HWND window, const PanelGraphics& graphics);
    void drawGuest(HWND window);
    void drawSetup(HWND window, const PanelGraphics& graphics);
    void drawLocalSetup(HWND window, const sh3::career::Manifest& mission);
    void drawFinish();
    void drawProgress(const sh3::career::PortView& state, bool guest) const;
    void install(const sh3::career::Manifest& mission);
    void commit(sh3::career::Campaign campaign);
    void resetReports();
    const sh3::career::GuestUpdate* matchingGuest() const;

    std::filesystem::path directory_;
    std::filesystem::path file_;
    std::filesystem::path gamePath_;
    std::filesystem::path cfgPath_;
    bool guest_;
    bool german_ = false;
    bool fileError_ = false;
    bool editing_ = false;
    DWORD lastPid_ = 0;
    std::optional<sh3::career::Campaign> campaign_, draft_;
    std::optional<sh3::career::PortView> remote_;
    std::optional<sh3::career::GuestUpdate> request_;
    std::optional<sh3::career::Result> submitted_, hostReport_;
    std::string identity_;
    std::string lastMission_;
    std::string preparedMission_;
    std::string gameDate_;
    std::string message_, setupMessage_;
    std::array<char, 32> returnDate_{};
    ReportFields hostFields_, guestFields_;
    int outcome_ = 0;
    std::chrono::steady_clock::time_point nextLocalRead_{};
    std::string localClass_;
    std::optional<int> localRealism_;
    DWORD nativePid_ = 0;
    bool nativeInMission_ = false;
    std::optional<sh3::career::Manifest> nativeMission_;
    std::optional<sh3::patrol::Boat> nativeBoat_, installedGuest_;
    std::optional<sh3::patrol::Exchange> nativePeer_, nativeReturn_;
    std::string nativeDate_;
    std::filesystem::path scoreImageJournal_;
    std::future<sh3::patrol::ScoreImage> scoreReading_;
    std::optional<sh3::patrol::ScoreImage> scoreImage_;
    int scoreHostRow_ = -1;
    std::chrono::steady_clock::time_point nextReturnWrite_{};
    std::string nativeMessage_, lastNativeClock_, multiplayerId_;
    std::filesystem::path nativeJournal_, nativeSource_;
    sh3::career::SavedLoadout nativeLoadout_;
    bool nativeEnabled_ = false;
    bool nativeNeedsNewRevision_ = false;
    sh3::patrol::Startup nativeStartup_;
};
