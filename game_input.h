#pragma once

#include <windows.h>
#include <filesystem>
#include <optional>
#include <array>
#include <string>

namespace sh3 {

struct TimeHud {
    RECT plus{};
    RECT minus{};
    SIZE canvas{};
    static std::optional<TimeHud> read(const std::filesystem::path& gameDirectory);
    int stepAt(POINT cursor, SIZE client) const;
};

// Local to one panel. Keep fractional pixels across packets, including
// direction changes, so a slow hand can still move a single pixel.
class MouseSensitivity {
public:
    static constexpr int minimum = 10, maximum = 200, normal = 100;
    static int load(const std::filesystem::path& ini, bool host);
    static bool save(const std::filesystem::path& ini, bool host, int percent);
    void reset() { remainder_ = {}; }
    void set(int percent);
    int percent() const { return percent_; }
    // Consume a physical move only if the game owns the whole move and
    // either this packet is subpixel or we actually placed the cursor.
    template<class Inside, class Move>
    bool filter(POINT from, POINT to, Inside inside, Move move) {
        if (percent_ == normal) return false;
        if (inside(from) && inside(to)) {
            const auto target = scale(from, to);
            if (target.x == to.x && target.y == to.y) return false;
            if (target.x == from.x && target.y == from.y) return true;
            if (inside(target) && move(target)) return true;
        }
        reset();
        return false;
    }

private:
    POINT scale(POINT from, POINT to);
    int percent_ = normal;
    POINT remainder_{};
};

struct GameKeys {
    enum Action { camera, faster, slower, count };
    std::array<UINT,count> keys{VK_F12,VK_ADD,VK_SUBTRACT};
    static GameKeys load(const std::filesystem::path& ini, bool host);
    bool save(const std::filesystem::path& ini, bool host) const;
    static bool allowed(UINT vk);
    bool bind(int action, UINT vk);
    static std::wstring name(UINT vk);
};

class DoubleTap {
public:
    bool down(DWORD now);
    void up() { held_=false; }
    void interrupt() { waiting_=false; }
    void reset() { *this={}; }
    bool held() const { return held_; }
private:
    DWORD last_=0;
    bool held_=false, waiting_=false;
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
    void setKeys(GameKeys bindings, UINT cameraMessage);
    void enableCamera(bool enabled);
    void setSensitivity(int percent) { sensitivity_.set(percent); }
    bool mouseReady() const { return mouse_ != nullptr; }
    bool hasHud() const { return mouse_ && hud_.has_value(); }

private:
    static LRESULT CALLBACK onKey(int code, WPARAM message, LPARAM data);
    static LRESULT CALLBACK onMouse(int code, WPARAM message, LPARAM data);
    HWND foregroundGame() const;
    int hudStepAt(HWND window, POINT position) const;
    bool handleKey(WPARAM message, const KBDLLHOOKSTRUCT& key);
    bool moveMouse(const MSLLHOOKSTRUCT& event);
    bool handleMouse(WPARAM message, POINT position);

    static GameInput* active_;
    HWND receiver_ = nullptr;
    HHOOK keyboard_ = nullptr;
    HHOOK mouse_ = nullptr;
    UINT message_ = 0;
    UINT mapStopMessage_ = 0;
    UINT tabMessage_ = 0;
    UINT scoreMessage_ = 0, cameraMessage_ = 0;
    GameKeys bindings_;
    DoubleTap tap_;
    bool cameraEnabled_ = false, consumedCamera_ = false;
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
    MouseSensitivity sensitivity_;
    bool positioning_ = false;
};

} // namespace sh3
