#pragma once

#include "panel_images.h"
#include "player_profile.h"

struct OverlayContent;
struct OverlayAvatar;

class PlayerPanel {
public:
    PlayerPanel(const std::filesystem::path& directory, bool guest);
    const sh3::PlayerProfile& local() const { return local_; }
    void fillScoreAvatars(OverlayContent& content, const PanelGraphics& graphics, const sh3::Roster& roster);
    bool drawProfile(HWND window, const PanelGraphics& graphics, float scale);
    void drawRoster(const PanelGraphics& graphics, float scale, bool connected,
                    const sh3::Roster& roster);

private:
    bool editor(HWND window, const PanelGraphics& graphics, float scale);
    const bool guest_;
    const std::filesystem::path path_;
    sh3::PlayerProfile local_, draft_;
    std::array<std::shared_ptr<const sh3::PlayerProfile>, 8> peers_;
    std::array<PanelImage, 8> remoteImages_;
    PanelImage localImage_, draftImage_, previousImage_;
    std::array<char, 64> name_{};
    struct CachedAvatar {
        sh3::Avatar kind{};
        std::string rgba;
        std::shared_ptr<const OverlayAvatar> image;
    };
    std::array<CachedAvatar, 8> scoreAvatars_{};
    std::string error_;
};
