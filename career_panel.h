#pragma once

#include <windows.h>
#include "career.h"
#include "live_session.h"

#include <array>

class CareerPanel {
public:
    CareerPanel(std::filesystem::path directory, bool guest);
    void update(const sh3::LiveState& live, const std::string& received);
    void draw(HWND window);
    std::string outgoing() const;

private:
    void drawHost(HWND window);
    void drawGuest(HWND window);
    void drawGameFolder(HWND window);
    void drawFinish();
    void drawProgress(const sh3::career::PortView& state, bool guest) const;
    void install(const sh3::career::Manifest& mission);
    void commit(sh3::career::Campaign campaign);

    std::filesystem::path directory_;
    std::filesystem::path file_;
    std::filesystem::path gamePath_;
    bool guest_;
    bool german_ = false;
    bool fileError_ = false;
    DWORD lastPid_ = 0;
    std::optional<sh3::career::Campaign> campaign_;
    std::optional<sh3::career::PortView> remote_;
    std::optional<sh3::career::GuestUpdate> request_;
    std::optional<sh3::career::Result> submitted_;
    std::string identity_;
    std::string lastMission_;
    std::string preparedMission_;
    std::string gameDate_;
    std::string message_;
    std::array<char, 32> returnDate_{};
    std::array<char, 32> hostRenown_{}, guestRenown_{};
    int hostTonnage_ = 0, guestTonnage_ = 0;
};
