#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#include "live_link.h"
#include "lan_dialog.h"
#include "game_input.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;
constexpr UINT timerId = 1;
constexpr int toggleHotkey = 1;
constexpr UINT gameStepMessage = WM_APP + 12;
constexpr UINT gameMapStopMessage = WM_APP + 13;
constexpr int clientWidth = 740;
constexpr int clientHeight = 498;
constexpr COLORREF background = RGB(246, 248, 251);
constexpr COLORREF card = RGB(255, 255, 255);
constexpr COLORREF foreground = RGB(19, 34, 57);
constexpr COLORREF secondary = RGB(71, 87, 107);
constexpr COLORREF accent = RGB(11, 89, 169);

enum class Action { attach, toggle, mark, close };

struct PanelSettings {
    std::filesystem::path logs;
    std::filesystem::path shared;
    sh3::LinkRole role = sh3::LinkRole::host;
    std::optional<sh3::LanSettings> lan;
};

struct Command {
    Action action;
    DWORD pid = 0;
    std::wstring note;
};

struct View {
    sh3::LiveState live;
    sh3::LinkView link;
    bool pending = false;
    bool stopped = false;
};

class Controller {
public:
    explicit Controller(const PanelSettings& settings)
        : session_(settings.logs, settings.role == sh3::LinkRole::guest) {
        if (settings.lan) {
            link_.emplace(*settings.lan);
        } else if (!settings.shared.empty()) {
            link_.emplace(settings.shared, settings.role);
        }
        thread_ = std::thread([this] { run(); });
    }

    ~Controller() {
        {
            std::lock_guard lock(mutex_);
            shutdown_ = true;
        }
        changed_.notify_one();
        thread_.join();
    }

    bool submit(Command command) {
        {
            std::lock_guard lock(mutex_);
            if (view_.pending || view_.stopped) {
                return false;
            }
            command_ = std::move(command);
            view_.pending = true;
        }
        changed_.notify_one();
        return true;
    }

    void submitStep(int direction, bool fromHud) {
        {
            std::lock_guard lock(mutex_);
            if (shutdown_ || view_.stopped || steps_.size() >= 16) {
                return;
            }
            steps_.emplace_back(direction, fromHud);
        }
        changed_.notify_one();
    }

    void submitMapStop() {
        {
            std::lock_guard lock(mutex_);
            if (shutdown_ || view_.stopped) {
                return;
            }
            mapStop_ = true;
        }
        changed_.notify_one();
    }

    View view() const {
        std::lock_guard lock(mutex_);
        return view_;
    }

private:
    void disconnect() {
        if (link_) {
            link_->disconnect(session_);
        }
        session_.disconnect();
    }

    void run() {
        auto nextSample = std::chrono::steady_clock::now();
        for (;;) {
            std::optional<Command> command;
            std::vector<std::pair<int, bool>> steps;
            bool mapStop = false;
            {
                std::unique_lock lock(mutex_);
                const bool fast = link_ && sh3::highScale(link_->view().target);
                changed_.wait_for(lock, fast ? 16ms : link_ ? 45ms : 250ms,
                                  [this] { return command_.has_value() || !steps_.empty() || mapStop_ || shutdown_; });
                if (shutdown_) {
                    lock.unlock();
                    try { disconnect(); } catch (const std::exception&) {}
                    return;
                }
                command.swap(command_);
                steps.swap(steps_);
                mapStop = std::exchange(mapStop_, false);
            }

            bool stopped = false;
            try {
                if (command) {
                    switch (command->action) {
                    case Action::attach:
                        disconnect();
                        session_.connect(command->pid);
                        break;
                    case Action::toggle:
                        if (link_) {
                            link_->toggle(session_);
                        } else {
                            session_.setAcceleration(session_.state().accelerated ? 1 : static_cast<int>(sh3::trialScale));
                        }
                        break;
                    case Action::mark: session_.mark(command->note); break;
                    case Action::close: disconnect(); stopped = true; break;
                    }
                }
                const auto now = std::chrono::steady_clock::now();
                if (!stopped && (now >= nextSample || sh3::highScale(session_.state().target))) {
                    session_.tick();
                    nextSample = now + 250ms;
                }
                if (!stopped && link_) {
                    if (mapStop) {
                        link_->stopForMap(session_);
                        steps.clear();
                    }
                    for (const auto& [direction, fromHud] : steps) {
                        link_->step(session_, direction, fromHud);
                    }
                    link_->tick(session_);
                }
            } catch (const std::exception& error) {
                if (link_) {
                    try { link_->disconnect(session_); } catch (const std::exception&) {}
                }
                session_.reportFailure(error.what());
            }

            {
                std::lock_guard lock(mutex_);
                view_.live = session_.state();
                if (link_) {
                    view_.link = link_->view();
                }
                view_.pending = command_.has_value();
                view_.stopped = stopped;
            }
            if (stopped) {
                return;
            }
        }
    }

    sh3::LiveSession session_;
    std::optional<sh3::LiveLink> link_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    View view_;
    std::optional<Command> command_;
    std::vector<std::pair<int, bool>> steps_;
    bool mapStop_ = false;
    bool shutdown_ = false;
    std::thread thread_;
};

std::filesystem::path executablePath() {
    wchar_t file[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, file, static_cast<DWORD>(std::size(file)));
    if (!length || length >= std::size(file)) {
        throw std::runtime_error("Could not locate the panel executable.");
    }
    return std::filesystem::path(file);
}

INT_PTR CALLBACK connectionDialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(dialog, DWLP_USER, lParam);
        SendDlgItemMessageW(dialog, IDC_SH3_LAN_ADDRESS, EM_SETLIMITTEXT, 15, 0);
        SendDlgItemMessageW(dialog, IDC_SH3_LAN_CODE, EM_SETLIMITTEXT, 24, 0);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wParam) == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (message != WM_COMMAND || LOWORD(wParam) != IDOK) {
        return FALSE;
    }
    wchar_t address[16]{};
    wchar_t code[25]{};
    GetDlgItemTextW(dialog, IDC_SH3_LAN_ADDRESS, address, static_cast<int>(std::size(address)));
    GetDlgItemTextW(dialog, IDC_SH3_LAN_CODE, code, static_cast<int>(std::size(code)));
    const auto parsedCode = sh3::parseRoomCode(code);
    if (!sh3::validIpv4Address(address) || parsedCode.empty()) {
        MessageBoxW(dialog, L"Введи IPv4 хоста и 12 символов кода из его панели.", L"Подключение по LAN",
                    MB_OK | MB_ICONINFORMATION);
        return TRUE;
    }
    auto* settings = reinterpret_cast<sh3::LanSettings*>(GetWindowLongPtrW(dialog, DWLP_USER));
    settings->address = address;
    settings->roomCode = parsedCode;
    EndDialog(dialog, IDOK);
    return TRUE;
}

std::optional<PanelSettings> panelSettings(HINSTANCE instance) {
    const auto executable = executablePath();
    int count = 0;
    auto* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!arguments) {
        throw std::runtime_error("Could not read the panel arguments.");
    }
    PanelSettings result{executable.parent_path() / L"logs", {}, sh3::LinkRole::host, {}};
    if (count == 3 && (std::wcscmp(arguments[1], L"--host") == 0 ||
                       std::wcscmp(arguments[1], L"--guest") == 0) && arguments[2][0]) {
        result.role = std::wcscmp(arguments[1], L"--guest") == 0
                    ? sh3::LinkRole::guest : sh3::LinkRole::host;
        result.shared = arguments[2];
        result.logs = result.shared / L"logs";
    } else if (count != 1) {
        LocalFree(arguments);
        throw std::runtime_error("Usage: sh3_sync_panel_v5 [--host SHARED_FOLDER | --guest SHARED_FOLDER]");
    }
    LocalFree(arguments);
    if (count == 1 && _wcsicmp(executable.filename().c_str(), L"SH3-LAN-Host.exe") == 0) {
        result.lan.emplace();
        result.lan->roomCode = sh3::newRoomCode();
    } else if (count == 1 && _wcsicmp(executable.filename().c_str(), L"SH3-LAN-Guest.exe") == 0) {
        result.role = sh3::LinkRole::guest;
        result.lan.emplace();
        const auto answer = DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_SH3_LAN_GUEST), nullptr,
                                            connectionDialog, reinterpret_cast<LPARAM>(&*result.lan));
        if (answer == -1) {
            throw std::runtime_error("Could not open the LAN connection dialog.");
        }
        if (answer != IDOK) {
            return {};
        }
    }
    if (!result.shared.empty()) {
        std::filesystem::create_directories(result.shared);
    }
    return result;
}

std::wstring lanSummary(const std::optional<sh3::LanSettings>& settings) {
    if (!settings) {
        return {};
    }
    if (!settings->host()) {
        return L"Хост: " + settings->address + L":" + std::to_wstring(settings->port) + L" (UDP)";
    }
    const auto addresses = sh3::localIpv4Addresses();
    std::wstring summary = L"Код: " + std::wstring(settings->roomCode.begin(), settings->roomCode.end()) +
                           L"  |  UDP " + std::to_wstring(settings->port) + L"  |  IPv4: ";
    std::wstring separator;
    for (const auto& address : addresses) {
        summary += separator + address;
        separator = L", ";
    }
    if (addresses.empty()) {
        summary += L"Подключи ПК к локальной сети";
    }
    return summary;
}

std::wstring scaleText(float scale) {
    wchar_t value[32]{};
    std::swprintf(value, std::size(value), L"×%.3g", static_cast<double>(scale));
    return value;
}

void setText(HWND child, const std::wstring& value) {
    if (GetWindowTextLengthW(child) == static_cast<int>(value.size())) {
        std::vector<wchar_t> previous(value.size() + 1);
        GetWindowTextW(child, previous.data(), static_cast<int>(previous.size()));
        if (value == previous.data()) {
            return;
        }
    }
    SetWindowTextW(child, value.c_str());
}

HFONT createFont(int size, int weight, UINT dpi) {
    return CreateFontW(-MulDiv(size, dpi, 96), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

class Panel {
public:
    explicit Panel(const PanelSettings& settings)
        : directory_(settings.logs), paired_(settings.lan || !settings.shared.empty()),
          guest_(settings.role == sh3::LinkRole::guest), lanSummary_(lanSummary(settings.lan)),
          controller_(settings) {}

    ~Panel() {
        for (auto font : {normalFont_, titleFont_, valueFont_}) {
            if (font) { DeleteObject(font); }
        }
        for (auto brush : {backgroundBrush_, cardBrush_}) {
            if (brush) { DeleteObject(brush); }
        }
    }

    void create(HWND window) {
        window_ = window;
        dpi_ = GetDpiForWindow(window_);
        backgroundBrush_ = CreateSolidBrush(background);
        cardBrush_ = CreateSolidBrush(card);
        normalFont_ = createFont(15, FW_NORMAL, dpi_);
        titleFont_ = createFont(29, FW_SEMIBOLD, dpi_);
        valueFont_ = createFont(25, FW_SEMIBOLD, dpi_);
        make(L"STATIC", L"Управление временем SH3", 0, 0, 24, 19, 690, 41, titleFont_);
        make(L"STATIC", guest_ ? L"Процесс гостя" : L"Процесс хоста", 0, 0, 24, 78, 118, 22);
        processes_ = make(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                          0, 145, 75, 235, 190);
        make(L"BUTTON", L"Обновить список", WS_TABSTOP, refreshId, 395, 73, 145, 30);
        attach_ = make(L"BUTTON", L"Подключить", WS_TABSTOP, attachId, 556, 73, 160, 30);

        make(L"STATIC", L"Применено", 0, 0, 38, 133, 188, 21, nullptr, true);
        applied_ = make(L"STATIC", L"—", 0, 0, 38, 155, 188, 34, valueFont_, true);
        selected_ = make(L"STATIC", L"", 0, 0, 38, 192, 188, 21, nullptr, true);
        make(L"STATIC", L"Игровые часы GMT", 0, 0, 267, 133, 227, 21, nullptr, true);
        clock_ = make(L"STATIC", L"—", 0, 0, 267, 155, 227, 34, valueFont_, true);
        date_ = make(L"STATIC", L"", 0, 0, 267, 192, 227, 21, nullptr, true);
        make(L"STATIC", L"Предел менеджера", 0, 0, 535, 133, 166, 21, nullptr, true);
        limit_ = make(L"STATIC", L"—", 0, 0, 535, 155, 166, 34, valueFont_, true);

        if (!guest_) {
            toggle_ = make(L"BUTTON", L"Включить ×2", WS_TABSTOP,
                           toggleId, 24, 246, 204, 42);
            shortcut_ = make(L"STATIC", L"", 0, 0, 250, 250, 462, 46);
            if (!paired_) {
                constexpr UINT modifiers = MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT;
                const bool base = RegisterHotKey(window_, toggleHotkey, modifiers, VK_F8) != FALSE;
                setText(shortcut_, base ? L"Ctrl + Shift + F8  ·  ×2 / стоп" : L"Клавиша ×2 / стоп занята");
            }
        }
        if (paired_) {
            keyboardReady_ = input_.start(window_, gameStepMessage, gameMapStopMessage, !guest_);
            linkStatus_ = make(L"STATIC", L"", 0, 0, 24, guest_ ? 258 : 300, 692, 23);
            trialStatus_ = make(L"STATIC", L"", 0, 0, 24, 326, 692, 23);
            gameNotice_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                           L"STATIC", L"", WS_POPUP | WS_BORDER | SS_CENTER | SS_CENTERIMAGE,
                                           0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (gameNotice_) {
                SetLayeredWindowAttributes(gameNotice_, 0, 230, LWA_ALPHA);
                SendMessageW(gameNotice_, WM_SETFONT, reinterpret_cast<WPARAM>(normalFont_), TRUE);
            }
        }
        status_ = make(L"STATIC", L"", 0, 0, 24, 357, 692, 35);

        make(L"STATIC", L"Пометка", 0, 0, 24, 411, 80, 22);
        note_ = make(L"EDIT", L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL,
                     noteId, 107, 406, 428, 31);
        SendMessageW(note_, EM_SETLIMITTEXT, 240, 0);
        SendMessageW(note_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Например, момент выстрела"));
        noteButton_ = make(L"BUTTON", L"Записать пометку", WS_TABSTOP, markId,
                           550, 405, 166, 32);
        journal_ = make(L"STATIC", L"", SS_PATHELLIPSIS, 0, 24, 460, 492, 23);
        folder_ = make(L"BUTTON", L"Папка журналов", WS_TABSTOP, folderId, 550, 451, 166, 32);
        if (!lanSummary_.empty()) {
            make(L"EDIT", lanSummary_.c_str(), WS_BORDER | WS_TABSTOP | ES_READONLY | ES_AUTOHSCROLL,
                 0, 24, 495, 692, 29);
        }

        refresh();
        update();
        SetTimer(window_, timerId, 150, nullptr);
    }

    void destroy() {
        KillTimer(window_, timerId);
        UnregisterHotKey(window_, toggleHotkey);
        input_.stop();
        if (gameNotice_) {
            DestroyWindow(gameNotice_);
            gameNotice_ = nullptr;
        }
    }

    void close() {
        closing_ = true;
        update();
    }

    void refresh() {
        refreshAt_ = std::chrono::steady_clock::now() + 1s;
        std::vector<DWORD> detected;
        try {
            detected = sh3::gameProcesses();
        } catch (const std::exception&) {}
        if (detected == ids_) {
            return;
        }
        ids_ = std::move(detected);
        const auto old = selectedPid();
        SendMessageW(processes_, CB_RESETCONTENT, 0, 0);
        int selected = -1;
        for (const DWORD id : ids_) {
            const auto text = L"sh3.exe  ·  PID " + std::to_wstring(id);
            const auto index = SendMessageW(processes_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
            if (index != CB_ERR && index != CB_ERRSPACE) {
                SendMessageW(processes_, CB_SETITEMDATA, index, static_cast<LPARAM>(id));
                if (id == old || selected == -1) {
                    selected = static_cast<int>(index);
                }
            }
        }
        SendMessageW(processes_, CB_SETCURSEL, selected, 0);
    }

    void shortcut() {
        const auto view = controller_.view();
        if (!guest_ && !closing_ && !view.pending && canToggle(view)) {
            controller_.submit({Action::toggle, 0, {}});
            update();
        }
    }

    void gameStep(int direction, bool fromHud) {
        if (paired_ && !guest_ && !closing_) {
            controller_.submitStep(direction, fromHud);
        }
    }

    void gameMapStop() {
        if (paired_ && !closing_) {
            controller_.submitMapStop();
        }
    }

    void command(int id) {
        switch (id) {
        case refreshId: refresh(); break;
        case attachId:
            if (const DWORD pid = selectedPid()) {
                autoPid_ = pid;
                controller_.submit({Action::attach, pid, {}});
            }
            break;
        case toggleId: shortcut(); return;
        case markId: {
            wchar_t text[241]{};
            GetWindowTextW(note_, text, static_cast<int>(std::size(text)));
            if (text[0] && controller_.submit({Action::mark, 0, text})) {
                SetWindowTextW(note_, L"");
            }
            break;
        }
        case folderId:
            ShellExecuteW(window_, L"open", directory_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
        update();
    }

    void update() {
        const auto view = controller_.view();
        if (view.stopped) {
            DestroyWindow(window_);
            return;
        }
        if (closing_) {
            if (!closePosted_) {
                closePosted_ = controller_.submit({Action::close, 0, {}});
            } else if (!view.pending) {
                closing_ = false;
                closePosted_ = false;
            }
        }
        if (!closing_ && std::chrono::steady_clock::now() >= refreshAt_ && !view.pending) {
            refresh();
        }
        if (!closing_ && !view.pending && !view.live.pid) {
            if (ids_.empty()) {
                autoPid_ = 0;
            } else if (ids_.size() == 1 && autoPid_ != ids_.front()) {
                autoPid_ = ids_.front();
                controller_.submit({Action::attach, autoPid_, {}});
            }
        }

        const auto& live = view.live;
        const bool available = !closing_ && !view.pending;
        if (paired_) {
            input_.setGame(live.pid, !guest_ && available && canToggle(view), view.link.mapBlocked);
            updateGameNotice(view);
        }
        if (paired_ && !guest_) {
            std::wstring keys = keyboardReady_ ? L"Numpad + / Numpad − во время игры" :
                                                L"Перехват Numpad недоступен";
            if (input_.hasHud()) {
                keys += L"\r\nМожно нажимать + / − на панели SH3.";
            }
            setText(shortcut_, keys);
        }
        EnableWindow(attach_, available && selectedPid() != 0 && selectedPid() != live.pid);
        if (toggle_) {
            EnableWindow(toggle_, available && canToggle(view));
            setText(toggle_, live.accelerated ? L"Вернуть ×1" :
                    view.link.inProgress ? L"Отменить старт" :
                    paired_ ? L"Включить ×2 синхронно" : L"Включить ×2");
        }
        EnableWindow(noteButton_, available && live.recording);
        EnableWindow(note_, available && live.recording);
        EnableWindow(folder_, !live.journal.empty());
        if (linkStatus_) {
            setText(linkStatus_, view.link.message);
            setText(trialStatus_, view.link.lastTrial);
        }
        setText(applied_, live.scale ? scaleText(live.scale->appliedScale) : L"—");
        setText(limit_, live.scale ? scaleText(live.scale->previousLimit) : L"—");
        setText(selected_, live.scale ? L"Запрошено " + scaleText(live.scale->selectedScale) : L"");
        const std::wstring calendar(live.missionTime.begin(), live.missionTime.end());
        setText(clock_, calendar.size() >= 19 ? calendar.substr(11, 8) : L"—");
        setText(date_, calendar.size() >= 19 ? calendar.substr(0, 10) : L"");
        setText(status_, closing_ ? L"Сохраняю журнал и возвращаю ×1…" :
                 view.pending ? L"Обрабатываю команду…" : live.message);
        setText(journal_, live.journal.empty() ? L"Журнал появится после подключения." :
                (live.recording ? L"●  " : L"Сохранён  ") + live.journal.filename().wstring());
    }

    LRESULT colorStatic(HDC dc, HWND child) const {
        SetBkMode(dc, TRANSPARENT);
        const bool isCard = std::find(cardControls_.begin(), cardControls_.end(), child) != cardControls_.end();
        SetTextColor(dc, child == applied_ ? accent : child == status_ || child == clock_ || child == limit_
            ? foreground : secondary);
        return reinterpret_cast<LRESULT>(isCard ? cardBrush_ : backgroundBrush_);
    }

    void paint() const {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window_, &paint);
        FillRect(dc, &paint.rcPaint, backgroundBrush_);
        drawCard(dc, 24, 117, 215, 106);
        drawCard(dc, 253, 117, 254, 106);
        drawCard(dc, 521, 117, 195, 106);
        EndPaint(window_, &paint);
    }

private:
    enum { refreshId = 100, attachId, toggleId, noteId, markId, folderId };

    int px(int logical) const { return MulDiv(logical, dpi_, 96); }

    bool canToggle(const View& view) const {
        return paired_ ? !view.link.mapStopPending && (view.link.inProgress || view.link.canStart)
                       : view.live.accelerated || view.live.canEnable;
    }

    void updateGameNotice(const View& view) {
        if (!gameNotice_) {
            return;
        }
        std::wstring text;
        if (view.link.mapStopPending) {
            text = L"Карта · обе игры переходят к ×1";
        } else if (view.link.mapReadyToEdit) {
            text = L"Карта · ×1, повтори действие";
        } else if (view.link.preview) {
            text = L"Выбрано ×" + std::to_wstring(view.link.preview);
        }
        const auto game = GetForegroundWindow();
        DWORD owner = 0;
        GetWindowThreadProcessId(game, &owner);
        POINT corner{0, 0};
        if (!owner || owner != view.live.pid || text.empty() || !ClientToScreen(game, &corner)) {
            if (IsWindowVisible(gameNotice_)) {
                ShowWindow(gameNotice_, SW_HIDE);
            }
            return;
        }
        setText(gameNotice_, text);
        SetWindowPos(gameNotice_, HWND_TOPMOST, corner.x + px(22), corner.y + px(54), px(278), px(32),
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    HWND make(const wchar_t* type, const wchar_t* label, DWORD style, int id,
              int x, int y, int width, int height, HFONT font = nullptr, bool useCard = false) {
        HWND child = CreateWindowExW(0, type, label, WS_CHILD | WS_VISIBLE | style,
                                    px(x), px(y), px(width), px(height), window_,
                                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                    GetModuleHandleW(nullptr), nullptr);
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font ? font : normalFont_), TRUE);
        if (useCard) {
            cardControls_.push_back(child);
        }
        return child;
    }

    void drawCard(HDC dc, int x, int y, int width, int height) const {
        RECT bounds{px(x), px(y), px(x + width), px(y + height)};
        FillRect(dc, &bounds, cardBrush_);
        FrameRect(dc, &bounds, GetSysColorBrush(COLOR_3DLIGHT));
    }

    DWORD selectedPid() const {
        const auto index = SendMessageW(processes_, CB_GETCURSEL, 0, 0);
        if (index == CB_ERR) {
            return 0;
        }
        return static_cast<DWORD>(SendMessageW(processes_, CB_GETITEMDATA, index, 0));
    }

    std::filesystem::path directory_;
    bool paired_, guest_;
    std::wstring lanSummary_;
    Controller controller_;
    sh3::GameInput input_;
    HWND window_ = nullptr;
    HWND gameNotice_ = nullptr;
    HWND processes_ = nullptr, attach_ = nullptr, toggle_ = nullptr, shortcut_ = nullptr;
    HWND applied_ = nullptr, selected_ = nullptr, clock_ = nullptr, date_ = nullptr, limit_ = nullptr;
    HWND status_ = nullptr, linkStatus_ = nullptr, trialStatus_ = nullptr, note_ = nullptr, noteButton_ = nullptr;
    HWND journal_ = nullptr, folder_ = nullptr;
    UINT dpi_ = 96;
    HFONT normalFont_ = nullptr, titleFont_ = nullptr, valueFont_ = nullptr;
    HBRUSH backgroundBrush_ = nullptr, cardBrush_ = nullptr;
    std::vector<HWND> cardControls_;
    std::vector<DWORD> ids_;
    std::chrono::steady_clock::time_point refreshAt_{};
    DWORD autoPid_ = 0;
    bool keyboardReady_ = false;
    bool closing_ = false, closePosted_ = false;
};

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* panel = reinterpret_cast<Panel*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (panel) {
        switch (message) {
        case WM_CREATE: panel->create(window); return 0;
        case WM_PAINT: panel->paint(); return 0;
        case WM_CTLCOLORSTATIC:
            return panel->colorStatic(reinterpret_cast<HDC>(wParam), reinterpret_cast<HWND>(lParam));
        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED) { panel->command(LOWORD(wParam)); }
            return 0;
        case WM_HOTKEY: panel->shortcut(); return 0;
        case gameStepMessage: panel->gameStep(wParam ? 1 : -1, lParam != 0); return 0;
        case gameMapStopMessage: panel->gameMapStop(); return 0;
        case WM_TIMER: panel->update(); return 0;
        case WM_CLOSE: panel->close(); return 0;
        case WM_DESTROY: panel->destroy(); PostQuitMessage(0); return 0;
        }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
        INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
        InitCommonControlsEx(&controls);
        const auto settings = panelSettings(instance);
        if (!settings) {
            return 0;
        }
        Panel panel(*settings);
        const wchar_t* name = L"Sh3CoopTimePanel";
        WNDCLASSW definition{};
        definition.lpfnWndProc = windowProc;
        definition.hInstance = instance;
        definition.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        definition.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        definition.lpszClassName = name;
        if (!RegisterClassW(&definition)) {
            throw std::runtime_error("Could not register the panel window.");
        }

        const UINT dpi = GetDpiForSystem();
        constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        const int height = clientHeight + (settings->lan ? 45 : 0);
        RECT size{0, 0, MulDiv(clientWidth, dpi, 96), MulDiv(height, dpi, 96)};
        AdjustWindowRectExForDpi(&size, style, FALSE, WS_EX_CONTROLPARENT, dpi);
        const auto title = settings->role == sh3::LinkRole::guest ? L"Silent Hunter III — панель гостя" :
                           settings->shared.empty() && !settings->lan ? L"Silent Hunter III — панель хоста" :
                           L"Silent Hunter III — синхронная панель хоста";
        HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, name, title,
                                     style, CW_USEDEFAULT, CW_USEDEFAULT, size.right - size.left,
                                     size.bottom - size.top, nullptr, nullptr, instance, &panel);
        if (!window) {
            throw std::runtime_error("Could not create the panel window.");
        }
        ShowWindow(window, show);
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (!IsDialogMessageW(window, &message)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        return static_cast<int>(message.wParam);
    } catch (const std::exception& error) {
        MessageBoxA(nullptr, error.what(), "Silent Hunter III", MB_OK | MB_ICONERROR);
        return 1;
    }
}

