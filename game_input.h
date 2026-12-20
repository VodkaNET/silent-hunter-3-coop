#pragma once

#include <windows.h>
#include <filesystem>
#include <optional>

namespace sh3 {

struct TimeHud {
    RECT plus{};
    RECT minus{};
    SIZE canvas{};
    static std::optional<TimeHud> read(const std::filesystem::path& gameDirectory);
    int stepAt(POINT cursor, SIZE client) const;
};

class GameInput {
public:
    GameInput() = default;
    ~GameInput();
    GameInput(const GameInput&) = delete;
    GameInput& operator=(const GameInput&) = delete;
    bool start(HWND receiver, UINT message, UINT mapStopMessage, UINT tabMessage, UINT scoreMessage, bool host);
    void stop();
    void setGame(DWORD pid, bool enabled, bool mapBlocked);
    bool hasHud() const { return mouse_ && hud_.has_value(); }

private:
    static LRESULT CALLBACK onKey(int code, WPARAM message, LPARAM data);
    static LRESULT CALLBACK onMouse(int code, WPARAM message, LPARAM data);
    HWND foregroundGame() const;
    int hudStepAt(HWND window, POINT position) const;
    bool handleKey(WPARAM message, const KBDLLHOOKSTRUCT& key);
    bool handleMouse(WPARAM message, POINT position);

    static GameInput* active_;
    HWND receiver_ = nullptr;
    HHOOK keyboard_ = nullptr;
    HHOOK mouse_ = nullptr;
    UINT message_ = 0;
    UINT mapStopMessage_ = 0;
    UINT tabMessage_ = 0;
    UINT scoreMessage_ = 0;
    bool captureHeld_ = false, acceptHeld_ = false;
    DWORD pid_ = 0;
    bool host_ = false;
    bool enabled_ = false;
    bool mapBlocked_ = false;
    bool tabHeld_ = false;
    bool plusHeld_ = false;
    bool minusHeld_ = false;
    int pressedHud_ = 0;
    unsigned pressedMapButtons_ = 0;
    std::optional<TimeHud> hud_;
};

} // namespace sh3
