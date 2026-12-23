#pragma once

#include <windows.h>
#include <array>
#include <string>
#include <memory>
#include <cstdint>

class PanelGraphics;

struct OverlayAvatar {
    static constexpr int side = 50;
    std::array<std::uint32_t, side * side> bgra{};
};

struct OverlayContent {
    std::wstring caption;
    bool score = false;
    bool patrol = false;
    bool orders = false;
    bool combat = false;
    int count = 2;
    std::array<std::shared_ptr<const OverlayAvatar>, 8> avatars{};
    std::array<std::array<std::wstring, 6>, 9> rows{};
};

class GameOverlay {
public:
    explicit GameOverlay(const PanelGraphics& graphics) : graphics_(graphics) {}
    ~GameOverlay();
    static bool registerClass(HINSTANCE instance);
    void initialize(HINSTANCE instance);
    void update(HWND game, OverlayContent content);

private:
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void paint(HDC dc) const;

    const PanelGraphics& graphics_;
    HWND window_ = nullptr;
    OverlayContent content_;
};
