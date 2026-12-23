#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "game_input.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>

namespace sh3 {
namespace {

constexpr unsigned long plusId = 0x3F010001;
constexpr unsigned long minusId = 0x3F010004;

struct MenuItem {
    unsigned long id = 0;
    unsigned long parent = 0;
    RECT position{};
    bool hasPosition = false;
};

using MenuItems = std::unordered_map<unsigned long, MenuItem>;

std::optional<RECT> buttonBounds(const MenuItems& items, unsigned long id) {
    const auto button = items.find(id);
    if (button == items.end() || !button->second.hasPosition) {
        return {};
    }
    RECT bounds = button->second.position;
    auto parent = button->second.parent;
    for (int level = 0; parent && level < 12; ++level) {
        const auto item = items.find(parent);
        if (item == items.end() || !item->second.hasPosition) {
            return {};
        }
        OffsetRect(&bounds, item->second.position.left, item->second.position.top);
        parent = item->second.parent;
    }
    if (parent) {
        return {};
    }
    return bounds;
}

bool fits(const RECT& bounds, SIZE canvas) {
    return bounds.left >= 0 && bounds.top >= 0 && bounds.right <= canvas.cx && bounds.bottom <= canvas.cy &&
           bounds.right > bounds.left && bounds.bottom > bounds.top;
}

std::filesystem::path gameFolder(DWORD pid) {
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        return {};
    }
    wchar_t file[32768]{};
    DWORD length = static_cast<DWORD>(std::size(file));
    const auto found = QueryFullProcessImageNameW(process, 0, file, &length);
    CloseHandle(process);
    return found ? std::filesystem::path(file).parent_path() : std::filesystem::path{};
}

} // namespace

std::optional<TimeHud> TimeHud::read(const std::filesystem::path& gameDirectory) {
    if (gameDirectory.empty()) {
        return {};
    }
    std::ifstream ini(gameDirectory / L"data/Menu/menu_1024_768.ini");
    if (!ini) {
        return {};
    }
    MenuItems items;
    MenuItem item;
    std::string line;
    auto saveItem = [&] {
        if (item.id) {
            items.emplace(item.id, item);
        }
    };
    while (std::getline(ini, line)) {
        const auto first = line.find_first_not_of(" \t");
        if (first == std::string::npos) {
            continue;
        }
        if (line[first] == '[') {
            saveItem();
            item = {};
        } else if (line.compare(first, 7, "ItemID=") == 0) {
            item.id = std::strtoul(line.c_str() + first + 7, nullptr, 0);
        } else if (line.compare(first, 9, "ParentID=") == 0) {
            item.parent = std::strtoul(line.c_str() + first + 9, nullptr, 0);
        } else if (line.compare(first, 4, "Pos=") == 0) {
            std::istringstream position(line.substr(first + 4));
            int x = 0, y = 0, width = 0, height = 0;
            char a = 0, b = 0, c = 0;
            if ((position >> x >> a >> y >> b >> width >> c >> height) && a == ',' && b == ',' && c == ',' &&
                std::abs(static_cast<long long>(x)) <= 10000 && std::abs(static_cast<long long>(y)) <= 10000 &&
                width >= 0 && width <= 10000 && height >= 0 && height <= 10000) {
                item.position = {x, y, x + width, y + height};
                item.hasPosition = true;
            }
        }
    }
    saveItem();
    const auto plus = buttonBounds(items, plusId);
    const auto minus = buttonBounds(items, minusId);
    if (!plus || !minus) {
        return {};
    }
    TimeHud result{*plus, *minus, {1024, 768}};
    if (!fits(result.plus, result.canvas) || !fits(result.minus, result.canvas)) {
        const auto wrapper = gameDirectory / L"d3d9.ini";
        result.canvas = {
            static_cast<LONG>(GetPrivateProfileIntW(L"ENGINE", L"DisplayWidth", 0, wrapper.c_str())),
            static_cast<LONG>(GetPrivateProfileIntW(L"ENGINE", L"DisplayHeight", 0, wrapper.c_str()))
        };
        if (!fits(result.plus, result.canvas) || !fits(result.minus, result.canvas)) {
            return {};
        }
    }
    RECT intersection{};
    return IntersectRect(&intersection, &result.plus, &result.minus) ? std::optional<TimeHud>{} : result;
}

int TimeHud::stepAt(POINT cursor, SIZE client) const {
    if (client.cx <= 0 || client.cy <= 0 || canvas.cx <= 0 || canvas.cy <= 0 ||
        cursor.x < 0 || cursor.y < 0 || cursor.x >= client.cx || cursor.y >= client.cy) {
        return 0;
    }
    const auto fit = static_cast<double>(client.cx) * canvas.cy / (static_cast<double>(client.cy) * canvas.cx);
    if (std::abs(fit - 1.0) > 0.02) {
        return 0;
    }
    const POINT native{MulDiv(cursor.x, canvas.cx, client.cx), MulDiv(cursor.y, canvas.cy, client.cy)};
    if (PtInRect(&plus, native)) {
        return 1;
    }
    return PtInRect(&minus, native) ? -1 : 0;
}

int MouseSensitivity::load(const std::filesystem::path& ini, bool host) {
    const auto value = GetPrivateProfileIntW(host ? L"Host" : L"Guest", L"MouseSensitivity",
                                             normal, ini.c_str());
    return value >= minimum && value <= maximum ? static_cast<int>(value) : normal;
}

bool MouseSensitivity::save(const std::filesystem::path& ini, bool host, int percent) {
    return percent >= minimum && percent <= maximum &&
        WritePrivateProfileStringW(host ? L"Host" : L"Guest", L"MouseSensitivity",
                                   std::to_wstring(percent).c_str(), ini.c_str()) != FALSE;
}

void MouseSensitivity::set(int percent) {
    if (percent < minimum || percent > maximum) percent = normal;
    if (percent_ != percent) reset();
    percent_ = percent;
}

POINT MouseSensitivity::scale(POINT from, POINT to) {
    const auto axis = [this](LONG start, LONG end, LONG& remainder) {
        const auto value = (static_cast<long long>(end) - start) * percent_ + remainder;
        remainder = static_cast<LONG>(value % normal);
        return static_cast<LONG>(start + value / normal);
    };
    return {axis(from.x, to.x, remainder_.x), axis(from.y, to.y, remainder_.y)};
}

bool DoubleTap::down(DWORD now) {
    if (held_) return false;
    held_=true;
    const bool twice=waiting_ && now-last_<=350;
    waiting_=!twice;
    last_=now;
    return twice;
}

bool GameKeys::allowed(UINT key) {
    return (key>='A' && key<='Z') || (key>='0' && key<='9') ||
        (key>=VK_F1 && key<=VK_F24) || (key>=VK_NUMPAD0 && key<=VK_DIVIDE && key!=VK_SEPARATOR) ||
        (key>=VK_PRIOR && key<=VK_DOWN) || key==VK_INSERT || key==VK_DELETE || key==VK_SPACE ||
        (key>=VK_OEM_1 && key<=VK_OEM_3) || (key>=VK_OEM_4 && key<=VK_OEM_8) || key==VK_OEM_102;
}

bool GameKeys::bind(int action, UINT key) {
    if (action<0 || action>=count || !allowed(key)) return false;
    for (int i=0;i<count;++i) if (action!=i && keys[i]==key) return false;
    keys[action]=key;
    return true;
}

GameKeys GameKeys::load(const std::filesystem::path& ini, bool host) {
    const auto packed=GetPrivateProfileIntW(host?L"Host":L"Guest",L"GameKeys",0,ini.c_str());
    GameKeys result;
    for (int i=0;i<count;++i) result.keys[i]=(packed>>(8*i))&255u;
    for (int i=0;i<count;++i) if (!result.bind(i,result.keys[i])) return {};
    return result;
}

bool GameKeys::save(const std::filesystem::path& ini, bool host) const {
    // Store all three as one value so swapped keys are never half-written.
    const auto packed=keys[camera] | (keys[faster]<<8) | (keys[slower]<<16);
    return WritePrivateProfileStringW(host?L"Host":L"Guest",L"GameKeys",
                                      std::to_wstring(packed).c_str(),ini.c_str())!=FALSE;
}

std::wstring GameKeys::name(UINT key) {
    if (key==VK_ADD) return L"Num +";
    if (key==VK_SUBTRACT) return L"Num -";
    if (key>=VK_F1 && key<=VK_F24) return L"F"+std::to_wstring(1+key-VK_F1);
    auto scan=MapVirtualKeyW(key,MAPVK_VK_TO_VSC_EX);
    wchar_t text[64]{};
    const LONG param=((scan&255)<<16) | ((scan&0xff00)?1<<24:0);
    if (GetKeyNameTextW(param,text,64)>0) return text;
    return L"VK "+std::to_wstring(key);
}

void GameInput::setKeys(GameKeys bindings, UINT cameraMessage) {
    bindings_=bindings;
    cameraMessage_=cameraMessage;
    tap_.reset();
    consumedCamera_=plusHeld_=minusHeld_=false;
}

void GameInput::enableCamera(bool enabled) {
    if (cameraEnabled_!=enabled || (enabled && !foregroundGame())) tap_.interrupt();
    cameraEnabled_=enabled;
}

GameInput* GameInput::active_ = nullptr;

GameInput::~GameInput() { stop(); }

bool GameInput::start(HWND receiver, UINT message, UINT mapStopMessage, UINT tabMessage, UINT scoreMessage, bool host) {
    if (active_) {
        return false;
    }
    receiver_ = receiver;
    message_ = message;
    mapStopMessage_ = mapStopMessage;
    tabMessage_ = tabMessage;
    scoreMessage_ = scoreMessage;
    host_ = host;
    active_ = this;
    const auto module = GetModuleHandleW(nullptr);
    keyboard_ = SetWindowsHookExW(WH_KEYBOARD_LL, onKey, module, 0);
    mouse_ = SetWindowsHookExW(WH_MOUSE_LL, onMouse, module, 0);
    return keyboard_ != nullptr;
}

void GameInput::stop() {
    if (keyboard_) {
        UnhookWindowsHookEx(keyboard_);
        keyboard_ = nullptr;
    }
    if (mouse_) {
        UnhookWindowsHookEx(mouse_);
        mouse_ = nullptr;
    }
    if (active_ == this) {
        active_ = nullptr;
    }
}

void GameInput::setGame(DWORD pid, bool enabled, bool mapBlocked) {
    if (pid != pid_) {
        sensitivity_.reset();
        pid_ = pid;
        tap_.reset();
        consumedCamera_=plusHeld_=minusHeld_=false;
        tabHeld_ = false;
        if (host_) {
            hud_ = TimeHud::read(gameFolder(pid_));
        }
    }
    enabled_ = enabled;
    mapBlocked_ = mapBlocked;
}

HWND GameInput::foregroundGame() const {
    if (!pid_) {
        return nullptr;
    }
    const auto window = GetForegroundWindow();
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    return owner == pid_ ? window : nullptr;
}

int GameInput::hudStepAt(HWND window, POINT position) const {
    if (!window || !hud_ || GetAncestor(WindowFromPoint(position), GA_ROOT) != window) {
        return 0;
    }
    RECT client{};
    if (!ScreenToClient(window, &position) || !GetClientRect(window, &client)) {
        return 0;
    }
    return hud_->stepAt(position, {client.right, client.bottom});
}

bool GameInput::handleKey(WPARAM message, const KBDLLHOOKSTRUCT& key) {
    if (!(key.flags & LLKHF_INJECTED) && key.vkCode!=bindings_.keys[GameKeys::camera] &&
        (message==WM_KEYDOWN || message==WM_SYSKEYDOWN)) tap_.interrupt();
    if (host_ && (key.vkCode == VK_F8 || key.vkCode == VK_F9) &&
        (captureHeld_ || acceptHeld_ || (GetAsyncKeyState(VK_CONTROL) & GetAsyncKeyState(VK_SHIFT) & 0x8000))) {
        auto& held = key.vkCode == VK_F8 ? captureHeld_ : acceptHeld_;
        if (message == WM_KEYUP || message == WM_SYSKEYUP) {
            const bool consumed = held;
            held = false;
            return consumed;
        }
        if (!held && message == WM_KEYDOWN && foregroundGame() &&
            (GetAsyncKeyState(VK_CONTROL) & GetAsyncKeyState(VK_SHIFT) & 0x8000)) {
            held = PostMessageW(receiver_, scoreMessage_, key.vkCode == VK_F9, 0) != FALSE;
        }
        return held;
    }
    if (key.vkCode == VK_TAB) {
        if (message == WM_KEYUP || message == WM_SYSKEYUP) {
            if (tabHeld_) PostMessageW(receiver_, tabMessage_, FALSE, 0);
            tabHeld_ = false;
        } else if (message == WM_KEYDOWN && !tabHeld_ && foregroundGame() &&
                   !(GetAsyncKeyState(VK_CONTROL) & 0x8000)) {
            tabHeld_ = PostMessageW(receiver_, tabMessage_, TRUE, 0) != FALSE;
        }
        return false;
    }
    if (key.flags & LLKHF_INJECTED) return false;
    if (key.vkCode==bindings_.keys[GameKeys::camera]) {
        if (message==WM_KEYUP || message==WM_SYSKEYUP) {
            tap_.up();
            const bool consumed=consumedCamera_;
            consumedCamera_=false;
            return consumed;
        }
        if (tap_.held()) return consumedCamera_;
        if (!cameraEnabled_ || message!=WM_KEYDOWN || !foregroundGame() ||
            ((GetAsyncKeyState(VK_CONTROL)|GetAsyncKeyState(VK_SHIFT)|GetAsyncKeyState(VK_MENU)|
              GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN)) & 0x8000)) {
            tap_.reset();
            return false;
        }
        const bool jump=tap_.down(key.time);
        // F12 goes to the game immediately. Only swallow the second tap.
        // For a remap, request one ordinary F12 on the first tap.
        consumedCamera_=(jump || key.vkCode!=VK_F12) &&
            PostMessageW(receiver_,cameraMessage_,jump,pid_)!=FALSE;
        return consumedCamera_;
    }
    if (!host_ || (key.vkCode!=bindings_.keys[GameKeys::faster] &&
                   key.vkCode!=bindings_.keys[GameKeys::slower])) return false;
    const bool plus = key.vkCode == bindings_.keys[GameKeys::faster];
    auto& held = plus ? plusHeld_ : minusHeld_;
    if (message == WM_KEYUP || message == WM_SYSKEYUP) {
        const bool consumed = held;
        held = false;
        return consumed;
    }
    if (held || (message != WM_KEYDOWN && message != WM_SYSKEYDOWN) || !enabled_ || !foregroundGame()) {
        return held;
    }
    if ((GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) {
        return false;
    }
    held = PostMessageW(receiver_, message_, plus ? 1 : 0, FALSE) != FALSE;
    return held;
}

bool GameInput::moveMouse(const MSLLHOOKSTRUCT& event) {
    if (positioning_ || sensitivity_.percent() == MouseSensitivity::normal ||
        (event.flags & LLMHF_INJECTED)) return false;

    const auto window = foregroundGame();
    const auto bypass = [this] { sensitivity_.reset(); return false; };
    if (!window) return bypass();

    // The hook gives the proposed physical position. Read the actual cursor
    // for every packet: SH3 can re-centre it between camera movements.
    POINT from{};
    if (!GetPhysicalCursorPos(&from)) return bypass();
    const auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!previous) return bypass();
    WINDOWINFO info{sizeof(WINDOWINFO)};
    const bool valid = GetWindowInfo(window, &info) != FALSE;
    SetThreadDpiAwarenessContext(previous);
    const auto inside = [&](POINT p) {
        return PtInRect(&info.rcClient, p) &&
            GetAncestor(WindowFromPhysicalPoint(p), GA_ROOT) == window;
    };
    if (!valid) return bypass();
    return sensitivity_.filter(from, event.pt, inside, [&](POINT target) {
        if (foregroundGame() != window) return false;
        positioning_ = true;
        const bool moved = SetPhysicalCursorPos(target.x, target.y) != FALSE;
        positioning_ = false;
        return moved;
    });
}

bool GameInput::handleMouse(WPARAM message, POINT position) {
    if (message == WM_LBUTTONDOWN && enabled_) {
        pressedHud_ = hudStepAt(foregroundGame(), position);
        if (pressedHud_) {
            return true;
        }
    }
    if (message == WM_LBUTTONUP && pressedHud_) {
        if (enabled_ && hudStepAt(foregroundGame(), position) == pressedHud_) {
            PostMessageW(receiver_, message_, pressedHud_ > 0 ? 1 : 0, TRUE);
        }
        pressedHud_ = 0;
        return true;
    }
    unsigned button = 0;
    bool down = false;
    switch (message) {
    case WM_LBUTTONDOWN: button = 1; down = true; break;
    case WM_LBUTTONUP: button = 1; break;
    case WM_RBUTTONDOWN: button = 2; down = true; break;
    case WM_RBUTTONUP: button = 2; break;
    case WM_MBUTTONDOWN: button = 4; down = true; break;
    case WM_MBUTTONUP: button = 4; break;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: down = true; break;
    default: return false;
    }
    if (!down) {
        const bool consumed = (pressedMapButtons_ & button) != 0;
        pressedMapButtons_ &= ~button;
        return consumed;
    }
    const auto window = foregroundGame();
    if (!mapBlocked_ || !window || GetAncestor(WindowFromPoint(position), GA_ROOT) != window) {
        return false;
    }
    RECT client{};
    if (!ScreenToClient(window, &position) || !GetClientRect(window, &client) || !PtInRect(&client, position)) {
        return false;
    }
    if (PostMessageW(receiver_, mapStopMessage_, 0, 0) == FALSE) {
        return false;
    }
    pressedMapButtons_ |= button;
    return true;
}

LRESULT CALLBACK GameInput::onKey(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && active_ && active_->handleKey(message, *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data))) {
        return 1;
    }
    return CallNextHookEx(nullptr, code, message, data);
}

LRESULT CALLBACK GameInput::onMouse(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && active_) {
        const auto& event = *reinterpret_cast<const MSLLHOOKSTRUCT*>(data);
        if (message == WM_MOUSEMOVE ? active_->moveMouse(event) : active_->handleMouse(message, event.pt))
            return 1;
    }
    return CallNextHookEx(nullptr, code, message, data);
}

} // namespace sh3
