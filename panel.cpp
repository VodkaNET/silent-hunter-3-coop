#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ui_text.h"
#include <windows.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <array>
#include <cstdio>
#include <memory>


#include "live_link.h"
#include "discord_presence.h"
#include "career_panel.h"
#include "career_renown.h"
#include "game_overlay.h"
#include "panel_graphics.h"
#include "player_panel.h"
#include "panel_assets.h"
#include "panel_version.h"
#include "panel_footer.h"
#include "panel_tabs.h"
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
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
constexpr UINT gameScoreMessage = WM_APP + 15;
constexpr UINT gameTabMessage = WM_APP + 14;
constexpr UINT gameCameraMessage = WM_APP + 16;

enum class Action { attach, toggle, mark, close };

struct PanelSettings {
    std::filesystem::path logs;
    std::filesystem::path shared;
    sh3::LinkRole role = sh3::LinkRole::host;
    std::optional<sh3::LanSettings> lan;
    std::filesystem::path profile;
    sh3::HostOptions hostOptions;
    bool lanGuest = false;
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
    std::string careerFrame;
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
        if (link_ && settings.role == sh3::LinkRole::host) {
            link_->setHostOptions(settings.hostOptions);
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

    void submitOptions(sh3::HostOptions options) {
        {
            std::lock_guard lock(mutex_);
            options_ = options;
        }
        changed_.notify_one();
    }

    void submitPlayer(const sh3::PlayerProfile& player) {
        {
            std::lock_guard lock(mutex_);
            player_ = player;
        }
        changed_.notify_one();
    }

    void submitCareerFrame(std::string frame, bool preparing) {
        {
            std::lock_guard lock(mutex_);
            career_.emplace(std::move(frame), preparing);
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
            std::optional<sh3::HostOptions> options;
            std::optional<std::pair<std::string, bool>> career;
            std::optional<sh3::PlayerProfile> player;
            std::vector<std::pair<int, bool>> steps;
            bool mapStop = false;
            {
                std::unique_lock lock(mutex_);
                const bool fast = link_ && sh3::highScale(link_->view().target);
                changed_.wait_for(lock, fast ? 16ms : link_ ? 45ms : 250ms,
                                  [this] { return command_.has_value() || !steps_.empty() || mapStop_ || options_.has_value() || career_.has_value() || player_.has_value() || shutdown_; });
                if (shutdown_) {
                    lock.unlock();
                    try { disconnect(); } catch (const std::exception&) {}
                    return;
                }
                command.swap(command_);
                options.swap(options_);
                career.swap(career_);
                player.swap(player_);
                steps.swap(steps_);
                mapStop = std::exchange(mapStop_, false);
            }

            bool stopped = false;
            try {
                if (player && link_) link_->setPlayer(*player);
                if (career && link_) link_->setCareerFrame(std::move(career->first), career->second);
                if (options && link_) {
                    link_->setHostOptions(*options);
                }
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
                    view_.careerFrame = link_->careerFrame();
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
    std::optional<sh3::HostOptions> options_;
    std::optional<std::pair<std::string, bool>> career_;
    std::optional<sh3::PlayerProfile> player_;
    std::vector<std::pair<int, bool>> steps_;
    bool mapStop_ = false;
    bool shutdown_ = false;
    std::thread thread_;
};

std::filesystem::path executablePath() {
    wchar_t file[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, file, static_cast<DWORD>(std::size(file)));
    if (!length || length >= std::size(file)) {
        throw std::runtime_error(l10n::textNotLocatePanelExecutable());
    }
    return std::filesystem::path(file);
}


constexpr wchar_t panelClass[] = L"SH3CoopPanelV8";
constexpr ImVec4 muted{0.62f, 0.71f, 0.76f, 1};
constexpr ImVec4 teal{0.42f, 0.81f, 0.77f, 1};
constexpr ImVec4 warning{1.0f, 0.71f, 0.45f, 1};

std::string utf8(std::wstring_view value) {
    if (value.empty()) return {};
    const auto length = static_cast<int>(value.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), length, nullptr, 0, nullptr, nullptr);
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), length, result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring wide(std::string_view value) {
    if (value.empty()) return {};
    const auto length = static_cast<int>(value.size());
    const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(), length, nullptr, 0);
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), length, result.data(), size);
    return result;
}

PanelSettings readSettings() {
    const auto executable = executablePath();
    int count = 0;
    const auto freeArgs = [](wchar_t** argv) { LocalFree(argv); };
    const std::unique_ptr<wchar_t*, decltype(freeArgs)> args(
        CommandLineToArgvW(GetCommandLineW(), &count), freeArgs);
    auto** argv = args.get();
    if (!argv) throw std::runtime_error(l10n::textNotReadPanelArguments());

    PanelSettings result;
    result.logs = executable.parent_path() / L"logs";
    result.profile = executable.parent_path() / L"sh3-coop.ini";
    l10n::load(result.profile.c_str());
    if (count == 3 && (std::wcscmp(argv[1], L"--host") == 0 || std::wcscmp(argv[1], L"--guest") == 0) &&
        argv[2][0]) {
        if (std::wcscmp(argv[1], L"--guest") == 0) result.role = sh3::LinkRole::guest;
        result.shared = argv[2];
        result.logs = result.shared / L"logs";
        std::filesystem::create_directories(result.shared);
    } else if (count != 1) {
        throw std::runtime_error(executable.filename().u8string() + " [--host SHARED_FOLDER | --guest SHARED_FOLDER]");
    } else if (_wcsicmp(executable.filename().c_str(), L"SH3-LAN-Host.exe") == 0) {
        result.lan.emplace();
        result.lan->roomCode = sh3::newRoomCode();
    } else if (_wcsicmp(executable.filename().c_str(), L"SH3-LAN-Guest.exe") == 0) {
        result.role = sh3::LinkRole::guest;
        result.lanGuest = true;
    }

    if (result.role == sh3::LinkRole::host) {
        const auto* path = result.profile.c_str();
        result.hostOptions.allowFastMap = GetPrivateProfileIntW(L"Host", L"AllowFastMap", 0, path) == 1;
        const auto delay = GetPrivateProfileIntW(L"Host", L"SelectionDelayMs", 2000, path);
        if (delay == 500 || delay == 1000) result.hostOptions.stepDelayMs = static_cast<int>(delay);
    }
    return result;
}

std::string scaleText(float scale) {
    char value[32]{};
    std::snprintf(value, sizeof(value), "×%.4g", static_cast<double>(scale));
    return value;
}

ImFont* setupStyle(float scale) {
    ImGui::StyleColorsDark();
    auto& style = ImGui::GetStyle();
    style.WindowPadding = {22, 19};
    style.ChildRounding = 7;
    style.PopupRounding = 7;
    style.ChildBorderSize = 1;
    style.FramePadding = {10, 7};
    style.FrameRounding = 4;
    style.ItemSpacing = {10, 8};
    style.CellPadding = {8, 3};
    auto* colors = style.Colors;
    colors[ImGuiCol_WindowBg] = {0.054f, 0.058f, 0.061f, 1};
    colors[ImGuiCol_ChildBg] = {0.084f, 0.091f, 0.094f, 1};
    colors[ImGuiCol_PopupBg] = colors[ImGuiCol_ChildBg];
    colors[ImGuiCol_Border] = {0.19f, 0.25f, 0.28f, 1};
    colors[ImGuiCol_Text] = {0.90f, 0.94f, 0.95f, 1};
    colors[ImGuiCol_TextDisabled] = muted;
    colors[ImGuiCol_FrameBg] = {0.12f, 0.15f, 0.16f, 1};
    colors[ImGuiCol_FrameBgHovered] = {0.17f, 0.24f, 0.27f, 1};
    colors[ImGuiCol_FrameBgActive] = colors[ImGuiCol_FrameBgHovered];
    colors[ImGuiCol_Button] = {0.15f, 0.26f, 0.29f, 1};
    colors[ImGuiCol_ButtonHovered] = {0.20f, 0.36f, 0.38f, 1};
    colors[ImGuiCol_ButtonActive] = {0.23f, 0.43f, 0.43f, 1};
    colors[ImGuiCol_TitleBgActive] = colors[ImGuiCol_Button];
    colors[ImGuiCol_TitleBg] = colors[ImGuiCol_FrameBg];
    colors[ImGuiCol_ModalWindowDimBg] = {0, 0, 0, .54f};
    colors[ImGuiCol_Header] = colors[ImGuiCol_Button];
    colors[ImGuiCol_HeaderHovered] = colors[ImGuiCol_ButtonHovered];
    colors[ImGuiCol_HeaderActive] = colors[ImGuiCol_ButtonActive];
    colors[ImGuiCol_Tab] = colors[ImGuiCol_FrameBg];
    colors[ImGuiCol_TabHovered] = colors[ImGuiCol_ButtonHovered];
    colors[ImGuiCol_TabSelected] = colors[ImGuiCol_ButtonActive];
    colors[ImGuiCol_CheckMark] = teal;
    colors[ImGuiCol_NavCursor] = teal;
    style.ScaleAllSizes(scale);

    wchar_t windows[MAX_PATH]{};
    if (!GetWindowsDirectoryW(windows, MAX_PATH)) throw std::runtime_error(l10n::textWindowsDirectoryUnavailable());
    const auto font = std::filesystem::path(windows) / L"Fonts" / L"segoeui.ttf";
    auto& io = ImGui::GetIO();

    static ImVector<ImWchar> glyphs;
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
    builder.AddText("—…−→’“”№");
    builder.BuildRanges(&glyphs);

    const auto fontPath = utf8(font.wstring());
    if (!io.Fonts->AddFontFromFileTTF(fontPath.c_str(), 16.0f * scale, nullptr, glyphs.Data)) {
        throw std::runtime_error(l10n::textNotLoadSegoeUi());
    }
    return io.Fonts->AddFontFromFileTTF(fontPath.c_str(), 26.0f * scale);
}

void beginCard(const char* id, const char* heading) {
    ImGui::BeginChild(id, {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    ImGui::TextColored(teal, "%s", heading);
}

void copyAddressRow(const std::string& value) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(value.c_str());
    ImGui::TableNextColumn();
    ImGui::PushID(value.c_str());
    if (ImGui::SmallButton(l10n::textCopy())) ImGui::SetClipboardText(value.c_str());
    ImGui::PopID();
}

class Panel {
public:
    explicit Panel(PanelSettings settings)
        : settings_(std::move(settings)), guest_(settings_.role == sh3::LinkRole::guest),
          paired_(settings_.lanGuest || settings_.lan || !settings_.shared.empty()) {
        if (paired_) {
            keys_=sh3::GameKeys::load(settings_.profile,!guest_);
            input_.setKeys(keys_,gameCameraMessage);
            mousePercent_ = sh3::MouseSensitivity::load(settings_.profile, !guest_);
            input_.setSensitivity(mousePercent_);
        }
        if (settings_.lanGuest || settings_.lan) {
            discordEnabled_ = GetPrivateProfileIntW(L"Discord", L"Enabled", 1, settings_.profile.c_str()) != 0;
            discord_.emplace();
        }
        if (!settings_.lanGuest) controller_ = std::make_unique<Controller>(settings_);
        if (settings_.lan && !guest_) {
            addresses_ = sh3::localIpv4Addresses();
            controller_->submitPlayer(players_.local());
        }
        std::array<wchar_t, 32768> game{};
        if (GetPrivateProfileStringW(L"Debug", L"GameDirectory", L"", game.data(),
                                     static_cast<DWORD>(game.size()), settings_.profile.c_str())) {
            renownGame_ = game.data();
        }
    }

    ~Panel() {
        input_.stop();
        if (mouseDirty_) saveMouse();
        if (renderReady_) ImGui_ImplDX11_Shutdown();
        if (platformReady_) ImGui_ImplWin32_Shutdown();
        if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
    }

    void initialize(HWND window, HINSTANCE instance) {
        window_ = window;
        scale_ = static_cast<float>(GetDpiForWindow(window)) / 96.0f;
        if (!graphics_.initialize(window)) throw std::runtime_error(l10n::textNotInitializeDirect3D11());
        if (!graphics_.loadLogo()) throw std::runtime_error(l10n::textNotLoadEmbeddedSilentHunterIii());

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        roomCodeFont_ = setupStyle(scale_);
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animateIcons_, 0);
        platformReady_ = ImGui_ImplWin32_Init(window);
        renderReady_ = platformReady_ && ImGui_ImplDX11_Init(graphics_.device(), graphics_.context());
        if (!renderReady_) throw std::runtime_error(l10n::textNotInitializeDearImgui());

        if (paired_) {
            input_.start(window, gameStepMessage, gameMapStopMessage, gameTabMessage, gameScoreMessage, !guest_);
            overlay_.initialize(instance);
        } else {
            hotkeyReady_ = RegisterHotKey(window_, toggleHotkey, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F8) != FALSE;
        }
        SetTimer(window_, timerId, 100, nullptr);
    }

    void close() {
        closing_ = true;
        update();
    }

    void resize(WPARAM showState, LPARAM dimensions) {
        minimized_ = showState == SIZE_MINIMIZED;
        if (!minimized_) {
            width_ = LOWORD(dimensions);
            height_ = HIWORD(dimensions);
        }
    }

    bool minimized() const { return minimized_; }
    bool joining() const { return !controller_; }

    void update() {
        if (!controller_) {
            // A guest may already be setting up a boat before joining a room.
            if (mousePercent_ != sh3::MouseSensitivity::normal && !closing_) {
                if (std::chrono::steady_clock::now() >= refreshAt_) refresh();
                input_.setGame(ids_.size() == 1 ? ids_.front() : 0, false, false);
            } else input_.setGame(0, false, false);
            if (discord_) discord_->update(discordEnabled_, 0, false, {}, 1);
            if (closing_) DestroyWindow(window_);
            return;
        }
        view_ = controller_->view();
        if (view_.stopped) {
            DestroyWindow(window_);
            return;
        }
        if (closing_ && (!closePosted_ || !view_.pending)) {
            closePosted_ = controller_->submit({Action::close, 0, {}});
        }
        if (!closing_ && !view_.pending && std::chrono::steady_clock::now() >= refreshAt_) refresh();
        if (!closing_ && !view_.pending && !view_.live.pid) {
            if (ids_.empty()) {
                autoPid_ = 0;
            } else if (ids_.size() == 1 && (autoPid_ != ids_.front() || std::chrono::steady_clock::now() >= retryAttach_)) {
                autoPid_ = ids_.front();
                retryAttach_ = std::chrono::steady_clock::now() + 5s;
                controller_->submit({Action::attach, autoPid_, {}});
            }
        }
        if (settings_.lan && !closing_) {
            if (!career_) career_.emplace(settings_.profile.parent_path() / "career", *settings_.lan);
            const auto names = playerNames();
            career_->playerNames(names.host, names.guest);
            career_->update(view_.live, view_.careerFrame, view_.link.roster);
            discord_->update(discordEnabled_, view_.live.pid, career_->inMission(),
                             career_->patrolGrid(), view_.link.roster.size());
            const bool preparing = career_->preparing();
            if (const auto output = career_->outgoing(); output != lastCareerFrame_ || preparing != lastPreparing_) {
                lastPreparing_ = preparing;
                lastCareerFrame_ = output;
                controller_->submitCareerFrame(output, preparing);
            }
        }
        if (paired_) {
            input_.setGame(closing_ ? 0 : view_.live.pid, available() && !guest_ && canToggle(), view_.link.mapBlocked);
            input_.enableCamera(!closing_ && career_ && career_->cameraAvailable());
            updateNotice();
        }
    }

    void frame() {
        if (width_ && height_) {
            if (!graphics_.resize(std::exchange(width_, 0), std::exchange(height_, 0))) {
                throw std::runtime_error(l10n::textNotResizeDirect3DWindow());
            }
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        const auto* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize({viewport->WorkSize.x, viewport->WorkSize.y - sh3::ui::footerHeight(scale_)});
        ImGui::Begin("##panel", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings);
        drawHeader();
        if (ImGui::BeginTabBar("mainTabs")) {
            if (beginPanelTab(l10n::textRoom(), PanelTabIcon::hydrophone, animateIcons_ != FALSE)) {
                if (!controller_) drawJoin();
                else {
                    if (settings_.lan) drawConnection();
                    drawSessionStatus();
                }
                ImGui::EndTabItem();
            }
            if (career_) {
                const bool multiplayerInvite = career_->ordinaryInvite();
                const bool invited = guest_ && !view_.careerFrame.empty();
                const bool openInvite = invited && multiplayerInviteShown_ != multiplayerInvite;
                if (invited) multiplayerInviteShown_ = multiplayerInvite;
                const auto multiplayerFlags = openInvite && multiplayerInvite ?
                    ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
                if (beginPanelTab(l10n::textMultiplayer(), PanelTabIcon::multiplayer, false, multiplayerFlags)) {
                    career_->drawMultiplayer(window_, graphics_);
                    ImGui::EndTabItem();
                }
                const auto careerFlags = openInvite && !multiplayerInvite ?
                    ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
                if (beginPanelTab(l10n::textCareerLabel(), PanelTabIcon::captain, false, careerFlags)) {
                    career_->draw(window_, graphics_, returns_);
                    ImGui::EndTabItem();
                }
            }
            if (!career_ && settings_.lanGuest && beginPanelTab(l10n::textCareerLabel(), PanelTabIcon::captain)) {
                if (ImGui::BeginTabBar("careerTabs")) {
                    if (ImGui::BeginTabItem(l10n::returnTab())) {
                        returns_.draw(window_,true,settings_.logs,renownGame_);
                        ImGui::EndTabItem();
                    }
                    ImGui::EndTabBar();
                }
                ImGui::EndTabItem();
            }
            if (paired_ && beginPanelTab(l10n::textOptions(), PanelTabIcon::gear)) {
                drawKeyOptions();
                drawMouseOptions();
                if (controller_ && !guest_) drawHostOptions();
                ImGui::EndTabItem();
            } else cancelBinding();
            if (beginPanelTab(l10n::debugTab(), PanelTabIcon::bug)) {
                if (controller_) drawJournal();
                drawRenown();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::End();
        const auto* link = sh3::ui::drawProjectFooter(scale_);
        ImGui::Render();
        if (!graphics_.render(ImGui::GetDrawData())) throw std::runtime_error(l10n::textDirect3DDeviceLost());
        if (link) {
            const auto url = wide(link->url);
            const auto result = ShellExecuteW(window_, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(result) <= 32) {
                const auto message = std::wstring(l10n::projectLinkError()) + L"\n\n" + url;
                MessageBoxW(window_, message.c_str(), SH3_TOOLS_TITLE, MB_OK | MB_ICONWARNING);
            }
        }
    }

    void shortcut() {
        if (controller_ && !guest_ && available() && canToggle()) {
            controller_->submit({Action::toggle, 0, {}});
        }
    }

    void gameStep(int direction, bool fromHud) {
        if (controller_ && paired_ && !guest_ && !closing_) controller_->submitStep(direction, fromHud);
    }

    void gameCamera(bool jump, DWORD pid) {
        if (!closing_ && career_ && pid==view_.live.pid) career_->cameraKey(jump);
    }
    void cancelBinding() { captureKey_=-1; keyConflict_=false; }
    bool captureBinding(UINT vk, LPARAM flags) {
        if (captureKey_<0) return false;
        if (flags & (1u<<30)) return true;
        if (vk==VK_ESCAPE) { cancelBinding(); return true; }
        if ((GetKeyState(VK_CONTROL)|GetKeyState(VK_SHIFT)|GetKeyState(VK_MENU))&0x8000 ||
            !keys_.bind(captureKey_,vk)) {
            keyConflict_=true;
            return true;
        }
        applyKeys();
        return true;
    }

    void gameScore(bool confirm) {
        if (career_ && !closing_) career_->scoreShortcut(confirm);
    }

    void gameTab(bool held) {
        tabHeld_ = held;
        updateNotice();
    }

    void gameMapStop() {
        if (controller_ && paired_ && !closing_) controller_->submitMapStop();
    }

private:
    bool available() const { return !closing_ && !view_.pending; }

    bool canToggle() const {
        return paired_ ? !view_.link.mapStopPending && (view_.link.inProgress || view_.link.canStart)
                       : view_.live.accelerated || view_.live.canEnable;
    }

    void refresh() {
        refreshAt_ = std::chrono::steady_clock::now() + 1s;
        try { ids_ = sh3::gameProcesses(); } catch (const std::exception&) { return; }

    }


    void expandJoinedWindow() {
        RECT bounds{};
        MONITORINFO display{sizeof(MONITORINFO)};
        if (IsZoomed(window_) || !GetWindowRect(window_, &bounds) ||
            !GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &display)) return;
        const auto dpi = GetDpiForWindow(window_);
        const auto& area = display.rcWork;
        const auto height = std::min<LONG>(MulDiv(820, dpi, 96), area.bottom - area.top);
        if (bounds.bottom - bounds.top >= height) return;
        const auto top = std::clamp(bounds.top, area.top, area.bottom - height);
        SetWindowPos(window_, nullptr, bounds.left, top, bounds.right - bounds.left, height,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void drawDiscord() {
        if (!discord_) return;
        if (ImGui::Checkbox("Discord Rich Presence", &discordEnabled_)) {
            discordSaveFailed_ = !WritePrivateProfileStringW(L"Discord", L"Enabled",
                discordEnabled_ ? L"1" : L"0", settings_.profile.c_str());
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(l10n::textShowStatusPatrolGridPlayerCount());
        if (discordSaveFailed_) ImGui::TextColored(warning, l10n::textThisSettingLastsUntilYouClose());
    }

    void drawJoin() {
        beginCard("join", l10n::textJoinViaLan());
        ImGui::SetNextItemWidth(-1);
        const bool enterAddress = ImGui::InputTextWithHint("##ip", l10n::textHostIpv4(),
            address_.data(), address_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SetNextItemWidth(-1);
        const bool enterCode = ImGui::InputTextWithHint("##code", l10n::textRoomCode(),
            roomCode_.data(), roomCode_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::TextWrapped(l10n::textTrustedRoomHint());
        if (ImGui::Button(l10n::textConnect()) || enterCode || (enterAddress && roomCode_[0])) {
            auto address = wide(address_.data());
            const auto code = sh3::parseRoomCode(wide(roomCode_.data()));
            if (!sh3::validIpv4Address(address) || code.empty()) {
                joinError_ = l10n::textEnterHostIpv4Address12Character();
            } else {
                settings_.lan = sh3::LanSettings{std::move(address), code};
                controller_ = std::make_unique<Controller>(settings_);
                controller_->submitPlayer(players_.local());
                expandJoinedWindow();
                refreshAt_ = {};
                update();
            }
        }
        drawDiscord();
        if (!joinError_.empty()) ImGui::TextColored(warning, "%s", l10n::display(joinError_).c_str());
        ImGui::EndChild();
    }

    void drawConnection() {
        const auto& lan = *settings_.lan;
        if (!ImGui::BeginTable("roomLayout", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoPadOuterX)) return;
        ImGui::TableSetupColumn(l10n::textRoomCode(), ImGuiTableColumnFlags_WidthFixed, 276.0f * scale_);
        ImGui::TableSetupColumn(l10n::textHostIpv4(), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextColumn();
        beginCard("roomCodeCard", l10n::textRoomCode());
        ImGui::PushFont(roomCodeFont_);
        ImGui::TextUnformatted(lan.roomCode.c_str());
        ImGui::PopFont();
        if (ImGui::Button(l10n::textCopyCode())) ImGui::SetClipboardText(lan.roomCode.c_str());
        ImGui::EndChild();

        players_.drawRoster(graphics_, scale_, view_.link.connected, view_.link.roster);
        ImGui::TableNextColumn();
        beginCard("addressCard", l10n::textHostIpv4());
        if (!guest_ && addresses_.empty()) {
            ImGui::TextWrapped(l10n::textConnectPcLocalNetwork());
        } else if (ImGui::BeginTable("addresses", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoPadOuterX)) {
            ImGui::TableSetupColumn(l10n::textAddress(), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(l10n::textAction(), ImGuiTableColumnFlags_WidthFixed);
            if (guest_) copyAddressRow(utf8(lan.address));
            else for (const auto& address : addresses_) copyAddressRow(utf8(address));
            ImGui::EndTable();
        }
        ImGui::TextColored(muted, "UDP / TCP  %u", static_cast<unsigned>(lan.port));
        ImGui::EndChild();
        ImGui::EndTable();
    }

    void applyKeys() {
        cancelBinding();
        input_.setKeys(keys_,gameCameraMessage);
        keySaveFailed_=!keys_.save(settings_.profile,!guest_);
    }

    void drawKeyOptions() {
        beginCard("bindings",l10n::keyControls());
        const char* labels[]={l10n::keyCamera(),l10n::keyFaster(),l10n::keySlower()};
        if (ImGui::BeginTable("keys",2,ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("",ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("",ImGuiTableColumnFlags_WidthFixed,160*scale_);
            for (int i=0;i<(guest_ ? 1 : sh3::GameKeys::count);++i) {
                ImGui::PushID(i);
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(labels[i]);
                ImGui::TableNextColumn();
                const auto name=utf8(sh3::GameKeys::name(keys_.keys[i]));
                if (ImGui::Button(captureKey_==i ? l10n::keyCapture() : name.c_str(),{-1,0})) {
                    captureKey_=captureKey_==i ? -1 : i;
                    keyConflict_=false;
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (captureKey_>=0) ImGui::TextColored(keyConflict_ ? warning : teal,"%s",
            keyConflict_ ? l10n::keyBusy() : l10n::keyCancel());
        else ImGui::TextWrapped("%s",l10n::keyHint());
        if (guest_) ImGui::TextDisabled("%s",l10n::keyGuest());
        if (ImGui::SmallButton(l10n::textReset())) { keys_={}; applyKeys(); }
        if (keySaveFailed_) ImGui::TextColored(warning,l10n::textThisSettingLastsUntilYouClose());
        ImGui::EndChild();
    }

    void saveMouse() {
        mouseSaveFailed_ = !sh3::MouseSensitivity::save(settings_.profile, !guest_, mousePercent_);
        mouseDirty_ = false;
    }

    void drawMouseOptions() {
        using Mouse = sh3::MouseSensitivity;
        beginCard("mouse", l10n::textSh3Controls());
        ImGui::TextUnformatted(l10n::textMouseSensitivity());
        const auto reset = l10n::textReset();
        const float button = ImGui::CalcTextSize(reset).x + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SetNextItemWidth(std::max(80.f * scale_, std::min(360.f * scale_,
            ImGui::GetContentRegionAvail().x - button - ImGui::GetStyle().ItemSpacing.x)));
        if (ImGui::SliderInt("##mouseSensitivity", &mousePercent_, Mouse::minimum, Mouse::maximum,
                             "%d %%", ImGuiSliderFlags_AlwaysClamp)) {
            input_.setSensitivity(mousePercent_);
            mouseDirty_ = true;
        }
        if (mouseDirty_ && !ImGui::IsItemActive()) saveMouse();
        ImGui::SameLine();
        if (ImGui::Button(reset)) {
            mousePercent_ = Mouse::normal;
            input_.setSensitivity(mousePercent_);
            saveMouse();
        }
        ImGui::TextWrapped(l10n::textSensitivityHint());
        if (!input_.mouseReady()) ImGui::TextColored(warning, l10n::textMouseControlUnavailable());
        if (mouseSaveFailed_) ImGui::TextColored(warning, l10n::textThisSettingLastsUntilYouClose());
        ImGui::EndChild();
    }

    void drawHostOptions() {
        ImGui::BeginChild("options", {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
        const auto start = ImGui::GetCursorScreenPos();
        drawPanelTabIcon(*ImGui::GetWindowDrawList(), PanelTabIcon::torpedo,
                         {start.x, start.y - 3*scale_}, 22*scale_);
        ImGui::Dummy({22*scale_, ImGui::GetTextLineHeight()});
        ImGui::SameLine();
        ImGui::TextColored(teal, l10n::textExperimentalOptions());
        auto& options = settings_.hostOptions;
        bool changed = ImGui::Checkbox(l10n::textFreeMap(),
                                        &options.allowFastMap);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(l10n::textAllowMapControlsAtHighTime());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(l10n::textDelayBeforeAcceleration());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(116 * scale_);
        constexpr std::array delays{500, 1000, 2000};
        const char* labels[]{l10n::textHalfSecond(), l10n::textOneSecond(), l10n::textTwoSeconds()};
        int selected = options.stepDelayMs == 500 ? 0 : options.stepDelayMs == 1000 ? 1 : 2;
        if (ImGui::Combo("##accumulation", &selected, labels, static_cast<int>(std::size(labels)))) {
            options.stepDelayMs = delays[selected];
            changed = true;
        }
        if (changed) {
            controller_->submitOptions(options);
            const auto* path = settings_.profile.c_str();
            const auto delay = std::to_wstring(options.stepDelayMs);
            const bool savedMap = WritePrivateProfileStringW(L"Host", L"AllowFastMap",
                                                             options.allowFastMap ? L"1" : L"0", path) != FALSE;
            const bool savedDelay = WritePrivateProfileStringW(L"Host", L"SelectionDelayMs", delay.c_str(), path) != FALSE;
            saveFailed_ = !savedMap || !savedDelay;
        }
        if (saveFailed_) ImGui::TextColored(warning, l10n::textTheseSettingsLastUntilYouClose());
        ImGui::EndChild();
    }

    void drawHeader() {
        const float width = ImGui::GetContentRegionAvail().x;
        const bool profile = settings_.lanGuest || settings_.lan.has_value();
        const float profileWidth = profile ? std::clamp(ImGui::CalcTextSize(players_.local().name.c_str()).x + 6*scale_,
                                                        62*scale_, width*.24f) : 0.f;
        const float logo = std::min({218.f*scale_, width*.30f, std::max(110.f*scale_, width-profileWidth-315*scale_)});
        if (!ImGui::BeginTable("header", profile ? 3 : 2, ImGuiTableFlags_NoPadOuterX)) return;
        ImGui::TableSetupColumn("Logo", ImGuiTableColumnFlags_WidthFixed, logo + 6*scale_);
        ImGui::TableSetupColumn("SH3", ImGuiTableColumnFlags_WidthStretch);
        if (profile) ImGui::TableSetupColumn("Profile", ImGuiTableColumnFlags_WidthFixed, profileWidth);
        ImGui::TableNextColumn();
        graphics_.drawLogo(logo);
        ImGui::TextColored(muted, "%s", !paired_ ? l10n::textSh3Diagnostics() :
                                    guest_ ? l10n::textCoopToolsGuest() : l10n::textCoopToolsHost());
        ImGui::TableNextColumn();
        const float buttonX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - 80 * scale_;
        const auto top = ImGui::GetCursorPos();
        ImGui::SetCursorPosX(buttonX);
        if (drawLanguageSwitch(scale_)) languageSaveFailed_ = !l10n::save(settings_.profile.c_str());
        if (controller_) {
            ImGui::SetCursorPos(top);
            drawProcess();
        }
        if (profile) {
            ImGui::TableNextColumn();
            if (players_.drawProfile(window_, graphics_, scale_) && controller_)
                controller_->submitPlayer(players_.local());
        }
        ImGui::EndTable();
        if (languageSaveFailed_) ImGui::TextColored(warning, "%s", l10n::languageSaveError());
        ImGui::Spacing();
    }

    void drawProcess() {
        const auto& live = view_.live;
        const auto dot = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled({dot.x+4*scale_,dot.y+ImGui::GetTextLineHeight()/2},
            3.5f*scale_,ImGui::GetColorU32(live.pid ? teal : muted));
        ImGui::Dummy({8*scale_, ImGui::GetTextLineHeight()});
        ImGui::SameLine();
        if (ids_.size() > 1) {
            const auto selected = live.pid ? "sh3.exe  ·  PID " + std::to_string(live.pid) : l10n::textSelectSh3Process();
            ImGui::BeginDisabled(!available());
            ImGui::SetNextItemWidth(std::min(200*scale_, ImGui::GetContentRegionAvail().x - 90*scale_));
            if (ImGui::BeginCombo("##game-process", selected.c_str())) {
                for (auto pid : ids_) {
                    const auto label = "sh3.exe  ·  PID " + std::to_string(pid);
                    if (ImGui::Selectable(label.c_str(), live.pid == pid) && live.pid != pid)
                        controller_->submit({Action::attach, pid, {}});
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
        } else if (live.pid) ImGui::TextColored(teal, "sh3.exe  ·  PID %lu", live.pid);
        else ImGui::TextColored(muted, "%s", view_.pending ? l10n::textConnectingSh3() : l10n::textWaitingSh3ExeLabel());
        if (ImGui::BeginTable("metrics", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoPadOuterX)) {
            ImGui::TableSetupColumn("applied", ImGuiTableColumnFlags_WidthStretch, .8f);
            ImGui::TableSetupColumn("limit", ImGuiTableColumnFlags_WidthStretch, 1.15f);
            ImGui::TableSetupColumn("gmt", ImGuiTableColumnFlags_WidthStretch, 1.5f);
            const auto metric = [](const char* label, const std::string& value) {
                ImGui::TableNextColumn();
                ImGui::TextColored(muted, "%s", label);
                ImGui::TextWrapped("%s", value.c_str());
            };
            metric(l10n::textApplied(), live.scale ? scaleText(live.scale->appliedScale) : "—");
            metric(l10n::textSelectedLimit(), view_.link.preview ?
                   scaleText(static_cast<float>(view_.link.preview)) :
                   live.scale ? scaleText(live.scale->selectedScale) + " / " + scaleText(live.scale->previousLimit) : "—");
            const auto& time = live.missionTime;
            metric(l10n::textGmt(), time.size() < 19 ? "—" :
                time.substr(8,2) + "." + time.substr(5,2) + "." + time.substr(0,4) + "  " + time.substr(11,8));
            ImGui::EndTable();
        }
    }

    void drawSessionStatus() {
        beginCard("session", l10n::textSessionStatus());
        const auto& live = view_.live;
        const auto status = closing_ ? std::string(l10n::textSavingLogRestoring1()) :
                            view_.pending ? std::string(l10n::textProcessingCommand()) : utf8(l10n::display(live.message));
        ImGui::TextWrapped("%s", status.c_str());
        if (!view_.link.message.empty()) ImGui::TextWrapped("%s", utf8(l10n::display(view_.link.message)).c_str());
        if (!view_.link.lastTrial.empty()) ImGui::TextColored(muted, "%s", utf8(l10n::display(view_.link.lastTrial)).c_str());

        drawDiscord();
        if (!paired_ && !guest_) {
            ImGui::BeginDisabled(!available() || !canToggle());
            if (ImGui::Button(live.accelerated ? l10n::textRestoreNormalSpeed() : l10n::textEnableDoubleSpeed())) shortcut();
            ImGui::EndDisabled();
            if (hotkeyReady_) {
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(muted, "Ctrl + Shift + F8");
            }
        }
        ImGui::EndChild();
    }

    void drawJournal() {
        beginCard("journal", l10n::textLog());
        const auto& live = view_.live;
        ImGui::TextColored(muted, "%s", live.journal.empty() ? l10n::textLoggingStartsWhenConnected() :
                           utf8(live.journal.filename().wstring()).c_str());
        ImGui::BeginDisabled(!available() || !live.recording);
        const float button = ImGui::CalcTextSize(l10n::textRecord()).x + 2 * ImGui::GetStyle().FramePadding.x;
        ImGui::SetNextItemWidth(-(button + ImGui::GetStyle().ItemSpacing.x));
        const auto enter = ImGui::InputTextWithHint("##note", l10n::textLogNote(),
            note_.data(), note_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if ((ImGui::Button(l10n::textRecord()) || enter) && note_[0]) {
            auto value = wide(note_.data());
            if (value.size() > 240) {
                value.resize(240);
                if (value.back() >= 0xD800 && value.back() <= 0xDBFF) value.pop_back();
            }
            if (controller_->submit({Action::mark, 0, std::move(value)})) note_[0] = '\0';
        }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(live.journal.empty());
        if (ImGui::SmallButton(l10n::textLogFolder())) {
            ShellExecuteW(window_, L"open", settings_.logs.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        ImGui::EndDisabled();
        ImGui::EndChild();
    }

    void drawRenown() {
        beginCard("renown", l10n::textCareerRenown());
        const char* modes[]{l10n::textNewCareer(), l10n::textAfterReturningBase()};
        if (ImGui::Combo("##renownMode", &renownMode_, modes, 2)) renownMessage_.clear();
        const bool starting = renownMode_ == 0;
        ImGui::TextWrapped("%s", starting ?
            l10n::textStartingBonusHint() :
            l10n::textPatrolBonusHint());
        if (ImGui::Button(starting ? l10n::textSelectSh3Exe() : l10n::textSelectPatrols0Cfg())) {
            try {
                auto selected = sh3::ui::selectFile(window_, starting ? sh3::ui::FileMode::game : sh3::ui::FileMode::patrol,
                    starting ? renownGame_ : renownPatrol_.empty() ? sh3::ui::configDirectory() / "Careers" :
                                                                    renownPatrol_.parent_path());
                if (!selected.empty()) {
                    if (starting) {
                        renownGame_ = selected.parent_path();
                        WritePrivateProfileStringW(L"Debug", L"GameDirectory", renownGame_.c_str(), settings_.profile.c_str());
                    } else {
                        renownPatrol_ = std::move(selected);
                    }
                    renownMessage_.clear();
                    lastGrant_.reset();
                }
            } catch (const std::exception& error) {
                renownMessage_ = error.what();
            }
        }
        const auto& selected = starting ? renownGame_ : renownPatrol_;
        if (!selected.empty()) ImGui::TextWrapped("%s", utf8(selected.wstring()).c_str());
        std::error_code fileError;
        const bool restoreAvailable = starting && !selected.empty() &&
            std::filesystem::exists(sh3::renown::startingBackup(renownGame_), fileError);
        ImGui::SetNextItemWidth(155.0f * scale_);
        ImGui::InputInt(l10n::textRenownAdd(), &renownAmount_, 0);
        const bool gameOpen = !ids_.empty() || view_.live.pid;
        if (gameOpen) ImGui::TextColored(muted, l10n::textCloseSh3BeforeChangingRenown());
        ImGui::BeginDisabled(selected.empty() || gameOpen || restoreAvailable ||
                             renownAmount_ < 1 || renownAmount_ > sh3::renown::maxAdd);
        const bool grant = ImGui::Button(starting ? l10n::textAddStartingRenown() : l10n::textGrantRenown());
        ImGui::EndDisabled();
        bool restore = false;
        if (restoreAvailable) {
            ImGui::SameLine();
            ImGui::BeginDisabled(gameOpen);
            restore = ImGui::Button(l10n::textRestoreStartingValues());
            ImGui::EndDisabled();
        }
        try {
            if (grant || restore) lastGrant_.reset();
            if (grant && starting) {
                const auto count = sh3::renown::addStarting(renownGame_, renownAmount_);
                renownMessage_ = l10n::textStartingOptionsUpdated() + std::to_string(count) +
                                 l10n::textYouCanNowCreateCareer();
            } else if (grant) {
                lastGrant_ = sh3::renown::addPatrol(renownPatrol_, renownAmount_);
                renownMessage_.clear();
            } else if (restore) {
                sh3::renown::restoreStarting(renownGame_);
                renownMessage_ = l10n::textOriginalStartingValuesRestored();
            }
        } catch (const std::exception& error) {
            renownMessage_ = error.what();
        }
        if (!renownMessage_.empty()) ImGui::TextWrapped("%s", l10n::display(renownMessage_).c_str());
        else if (lastGrant_) ImGui::TextWrapped(l10n::textPatrolBonusSaved(),
            lastGrant_->patrolNumber + 1, lastGrant_->before, lastGrant_->after);
        ImGui::EndChild();
    }

    sh3::PlayerNames playerNames() const {
        return sh3::playerNames(guest_, players_.local(), view_.link.player.get());
    }

    void updateNotice() {
        const auto game = GetForegroundWindow();
        DWORD owner = 0;
        GetWindowThreadProcessId(game, &owner);
        if (closing_ || !owner || owner != view_.live.pid) {
            tabHeld_ = false;
            overlay_.update(nullptr, {});
            return;
        }
        OverlayContent content;
        if (tabHeld_) {
            content.score = true;
            content.caption = l10n::overlayNoReportsYet();
            for (auto& row : content.rows) row.fill(L"—");
        } else if (view_.link.mapStopPending) {
            content.caption = l10n::overlayMapAllPlayersReturning1Label();
        } else if (view_.link.mapReadyToEdit) {
            content.caption = l10n::overlayMap1RepeatActionLabel();
        } else if (view_.link.preview) {
            content.caption = l10n::overlaySelectedScale() + std::to_wstring(view_.link.preview);
        }
        if (career_ && (tabHeld_ || content.caption.empty())) career_->overlay(content, tabHeld_);
        if (content.score) {
            const auto& roster = career_ && !career_->patrolRoster().empty() && content.patrol
                ? career_->patrolRoster() : view_.link.roster;
            if (!content.patrol && roster.size() > 2) {
                content.count = static_cast<int>(roster.size());
                if (!content.orders) content.caption = l10n::overlayPlayersAwaitingResults();
                for (auto& row : content.rows) row.fill(L"—");
            }
            const auto names = playerNames();
            for (int i = 0; i < content.count; ++i) {
                const auto name = static_cast<size_t>(i) < roster.size() && roster[i].profile ?
                    roster[i].profile->name : !i ? names.host : names.guest;
                content.rows[i][0] = std::to_wstring(i+1) + L" · " + wide(name);
            }
            content.rows[content.count][0] = l10n::overlayTotalLabel();
            players_.fillScoreAvatars(content, graphics_, roster);
        }
        overlay_.update(game, std::move(content));
    }

    PanelSettings settings_;
    bool guest_;
    bool paired_;
    std::unique_ptr<Controller> controller_;
    std::optional<sh3::discord::Presence> discord_;
    bool languageSaveFailed_ = false;
    bool discordEnabled_ = true, discordSaveFailed_ = false;
    PanelGraphics graphics_;
    PlayerPanel players_{settings_.profile.parent_path(), guest_};
    GameOverlay overlay_{graphics_};
    sh3::GameInput input_;
    sh3::GameKeys keys_;
    int captureKey_=-1;
    bool keyConflict_=false, keySaveFailed_=false;
    ReturnPanel returns_;
    int mousePercent_ = sh3::MouseSensitivity::normal;
    bool mouseDirty_ = false, mouseSaveFailed_ = false;
    HWND window_ = nullptr;
    bool tabHeld_ = false;
    BOOL animateIcons_ = TRUE;
    ImFont* roomCodeFont_ = nullptr;
    float scale_ = 1;
    UINT width_ = 0, height_ = 0;
    bool platformReady_ = false, renderReady_ = false, minimized_ = false;
    bool closing_ = false, closePosted_ = false, saveFailed_ = false;
    bool hotkeyReady_ = false;
    DWORD autoPid_ = 0;
    std::chrono::steady_clock::time_point retryAttach_{};
    std::chrono::steady_clock::time_point refreshAt_{};
    std::vector<DWORD> ids_;
    std::vector<std::wstring> addresses_;
    std::string joinError_;
    std::filesystem::path renownGame_, renownPatrol_;
    std::string renownMessage_;
    std::optional<sh3::renown::PatrolGrant> lastGrant_;
    int renownMode_ = 0;
    int renownAmount_ = 5000;
    std::array<char, 16> address_{};
    std::array<char, 32> roomCode_{};
    std::array<char, 961> note_{};
    View view_;
    std::optional<CareerPanel> career_;
    bool lastPreparing_ = false;
    std::string lastCareerFrame_;
    std::optional<bool> multiplayerInviteShown_;
};

} // namespace

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {

LRESULT CALLBACK panelProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message==WM_KEYDOWN || message==WM_KILLFOCUS) {
        if (auto* ui=reinterpret_cast<Panel*>(GetWindowLongPtrW(window,GWLP_USERDATA))) {
            if (message==WM_KILLFOCUS) ui->cancelBinding();
            else if (ui->captureBinding(static_cast<UINT>(wParam),lParam)) return 0;
        }
    }
    if (ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam)) return TRUE;
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto panel = reinterpret_cast<Panel*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (panel) {
        switch (message) {
        case WM_GETMINMAXINFO: {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
            const auto dpi = GetDpiForSystem();
            limits->ptMinTrackSize = {MulDiv(640, dpi, 96), MulDiv(410, dpi, 96)};
            return 0;
        }
        case WM_SIZE: panel->resize(wParam, lParam); return 0;
        case WM_TIMER: if (wParam == timerId) panel->update(); return 0;
        case WM_CLOSE: panel->close(); return 0;
        case WM_HOTKEY: if (wParam == toggleHotkey) panel->shortcut(); return 0;
        case gameStepMessage: panel->gameStep(wParam ? 1 : -1, lParam != 0); return 0;
        case gameMapStopMessage: panel->gameMapStop(); return 0;
        case gameScoreMessage: panel->gameScore(wParam != 0); return 0;
        case gameCameraMessage: panel->gameCamera(wParam!=0,static_cast<DWORD>(lParam)); return 0;
        case gameTabMessage: panel->gameTab(wParam != 0); return 0;
        case WM_DESTROY:
            KillTimer(window, timerId);
            UnregisterHotKey(window, toggleHotkey);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool registerWindowClass(HINSTANCE instance, const wchar_t* name, WNDPROC proc) {
    WNDCLASSEXW type{sizeof(WNDCLASSEXW)};
    type.hInstance = instance;
    type.lpfnWndProc = proc;
    type.lpszClassName = name;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    const auto icon = MAKEINTRESOURCEW(IDI_SH3_APP);
    type.hIcon = static_cast<HICON>(LoadImageW(instance, icon, IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
    type.hIconSm = static_cast<HICON>(LoadImageW(instance, icon, IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    return RegisterClassExW(&type) != 0;
}

int runPanel(HINSTANCE instance, int show) {
    if (!registerWindowClass(instance, panelClass, panelProc) ||
        !GameOverlay::registerClass(instance)) {
        throw std::runtime_error(l10n::textNotRegisterPanelWindows());
    }
    Panel panel(readSettings());
    const auto dpi = GetDpiForSystem();
    RECT usable{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &usable, 0);
    const auto height = std::min<LONG>(MulDiv(panel.joining() ? 570 : 820, dpi, 96), usable.bottom - usable.top - 24);
    const auto window = CreateWindowExW(0, panelClass, SH3_TOOLS_TITLE L"  v" SH3_VERSION_WIDE, WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(780, dpi, 96), height, nullptr, nullptr, instance, &panel);
    if (!window) throw std::runtime_error(l10n::textNotOpenPanelWindow());

    try {
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        panel.initialize(window, instance);
        ShowWindow(window, show);
        MSG message{};
        for (;;) {
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) return static_cast<int>(message.wParam);
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (panel.minimized()) {
                WaitMessage();
            } else {
                panel.frame();
                MsgWaitForMultipleObjectsEx(0, nullptr, 16, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            }
        }
    } catch (...) {
        DestroyWindow(window);
        throw;
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int status = 1;
    try {
        status = runPanel(instance, show);
    } catch (const std::exception& error) {
        MessageBoxW(nullptr, wide(l10n::display(error.what())).c_str(), SH3_TOOLS_TITLE, MB_OK | MB_ICONERROR);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return status;
}
