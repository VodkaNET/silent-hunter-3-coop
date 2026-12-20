#pragma once

#include "panel_images.h"
#include "player_profile.h"

class PlayerPanel {
public:
    PlayerPanel(const std::filesystem::path& directory, bool guest);
    const sh3::PlayerProfile& local() const { return local_; }
    bool drawProfile(HWND window, const PanelGraphics& graphics, float scale);
    void drawRoster(const PanelGraphics& graphics, float scale, bool connected,
                    const std::shared_ptr<const sh3::PlayerProfile>& peer);

private:
    bool editor(HWND window, const PanelGraphics& graphics, float scale);
    const bool guest_;
    const std::filesystem::path path_;
    sh3::PlayerProfile local_, draft_;
    std::shared_ptr<const sh3::PlayerProfile> peer_;
    PanelImage localImage_, remoteImage_, draftImage_, previousImage_;
    std::array<char, 64> name_{};
    std::string error_;
};
