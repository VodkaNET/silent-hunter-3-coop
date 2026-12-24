#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "ui_text.h"
#include "realism.h"
#include "player_profile.h"
#include "panel_tabs.h"
#include "panel_footer.h"
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string_view>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class C>
std::string markers(const C* text) {
    std::string result;
    for (; *text; ++text) {
        if (*text != '%') continue;
        result += '%';
        while (*++text && std::string_view("0123456789.+-l").find(static_cast<char>(*text)) != std::string_view::npos)
            result += static_cast<char>(*text);
        require(*text != 0, "Invalid format");
        result += static_cast<char>(*text);
    }
    return result;
}

template<class C>
void check(l10n::Translation<C> item, const char* name) {
    require(item.ru[0] && item.en[0] && markers(item.ru) == markers(item.en), name);
    l10n::select(l10n::Language::english);
    require(item() == item.en, name);
    l10n::select(l10n::Language::russian);
    require(item() == item.ru, name);
}

void run(const std::filesystem::path& ini) {
    using namespace l10n;
#define UI_LABEL(id, ru, en) check(l10n::id, #id);
#define UI_WLABEL UI_LABEL
#define UI_STATUS UI_LABEL
#define UI_WSTATUS UI_LABEL
#include "ui_strings.inc"
#undef UI_LABEL
#undef UI_WLABEL
#undef UI_STATUS
#undef UI_WSTATUS

    require(WritePrivateProfileStringW(L"Host", L"MouseSensitivity", L"82", ini.c_str()), "Write fixture");
    load(ini.c_str());
    require(language() == Language::russian, "Default language");
    const std::wstring waiting = overlayStartSh3OpenMission();
    const std::string join = textEnterHostIpv4Address12Character();
    select(Language::english);
    require(save(ini.c_str()), "Save language");
    select(Language::russian);
    load(ini.c_str());
    require(language() == Language::english, "Restore language");
    require(GetPrivateProfileIntW(L"Host", L"MouseSensitivity", 0, ini.c_str()) == 82, "Preserve settings");
    require(display(waiting) == L"Start SH3 and open a mission." && display(join) == textEnterHostIpv4Address12Character(), "Cached labels");
    require(display(L"SH3 применила ×32. Запись продолжается.") == L"SH3 applied ×32. Logging continues.", "Dynamic speed");
    require(display("Копия создана. В SH3 выберите COOP_42 и запись «До похода».") ==
        "Copy created. In SH3, select COOP_42 and the Before mission save.", "Career result");
    require(std::string_view(sh3::realism::options[0].label()) == "Limited batteries", "Realism label");
    const sh3::PlayerProfile host{"Волк"}, guest{"Shark"};
    require(sh3::playerNames(false, host, &guest).host == "Волк" &&
        sh3::playerNames(false, host, nullptr).guest == "Guest", "Names and fallbacks");
    require(std::wstring_view(overlayCareerSaveFilter() + wcslen(overlayCareerSaveFilter()) + 1) == L"*.psc", "File filters");
    select(Language::russian);
    require(save(ini.c_str()), "Save Russian");
    select(Language::english);
    load(ini.c_str());
    require(language() == Language::russian && display(join) == join, "Restore Russian");
    require(display(L"Waiting for LAN guest…") == L"Ожидание гостя по LAN…", "Reverse translation");

    // Exercise the ImGui tabs without a window or an SH3 process.
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {820, 650};
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    for (int i = 0; i < 9; ++i) {
        select(i >= 4 && i < 7 ? Language::english : Language::russian);
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("panel");
        if (ImGui::BeginTabBar("tabs")) {
            if (beginPanelTab(textRoom(), PanelTabIcon::hydrophone)) ImGui::EndTabItem();
            const bool active = beginPanelTab(textOptions(), PanelTabIcon::gear, false,
                i == 1 ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None);
            if (active) ImGui::EndTabItem();
            if (i >= 3) require(active, "Changing language lost the selected tab");
            ImGui::EndTabBar();
        }
        ImGui::End();
        ImGui::Render();
    }
    // Open the header combo and choose each language, including reselecting the active one.
    select(Language::russian);
    ImVec2 origin{};
    const auto languageFrame = [&](float scale) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("panel");
        ImGui::SetCursorPos({180,60});
        origin = ImGui::GetCursorScreenPos();
        const bool changed = drawLanguageSwitch(scale);
        ImGui::End();
        ImGui::Render();
        return changed;
    };
    for (float scale : {1.f,1.5f}) {
        for (auto target : {Language::english,Language::english,Language::russian}) {
            const bool change = language() != target;
            require(!languageFrame(scale), "Changed language without interaction");
            io.AddMousePosEvent(origin.x + 34*scale, origin.y + 8*scale);
            languageFrame(scale);
            io.AddMouseButtonEvent(0,true);
            require(!languageFrame(scale), "Changed language on press");
            io.AddMouseButtonEvent(0,false);
            require(!languageFrame(scale), "Changed language on open");
            languageFrame(scale);
            // The popup is right aligned and the two rows are 28 logical pixels apart.
            io.AddMousePosEvent(origin.x + 20*scale,origin.y + 13 + (target == Language::english ? 52 : 24)*scale);
            languageFrame(scale);
            io.AddMouseButtonEvent(0,true);
            require(!languageFrame(scale), "Changed language before release");
            io.AddMouseButtonEvent(0,false);
            require(languageFrame(scale) == change && language() == target, "Language combo selection");
        }
    }
    // Send mouse events to the actual footer without opening browsers or changing the OS clipboard.
    using namespace sh3::ui;
    const char* expected[]{
        "https://discord.gg/HHJuX22pka",
        "https://github.com/VodkaNET/silent-hunter-3-coop",
        "https://www.moddb.com/mods/silent-hunter-3-co-op-tools",
        "https://boosty.to/vodkanet"
    };
    static_assert(IM_ARRAYSIZE(expected) == projectLinks.size());
    std::string copied;
    auto& platform = ImGui::GetPlatformIO();
    platform.Platform_ClipboardUserData = &copied;
    platform.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* value) {
        *static_cast<std::string*>(ImGui::GetPlatformIO().Platform_ClipboardUserData) = value;
    };
    const auto frame = [](float scale) {
        ImGui::NewFrame();
        const auto* clicked = drawProjectFooter(scale);
        ImGui::Render();
        return clicked;
    };
    for (float scale : {1.f,1.5f}) {
        select(scale==1.f ? Language::russian : Language::english);
        io.DisplaySize = {620*scale,380*scale};
        ImGui::GetStyle().WindowPadding = {22*scale,19*scale};
        require(!frame(scale), "Automatic activation on resize");
        for (size_t i=0; i<projectLinks.size(); ++i) {
            const float x = io.DisplaySize.x - scale*(38+38*static_cast<float>(projectLinks.size()-1-i));
            io.AddMousePosEvent(x,io.DisplaySize.y-footerHeight(scale)*.5f);
            require(!frame(scale), "Hover opened a project page");
            io.AddMouseButtonEvent(0,true);
            require(!frame(scale), "Premature link activation");
            io.AddMouseButtonEvent(0,false);
            const auto* clicked = frame(scale);
            require(clicked && std::string_view(clicked->url)==expected[i],"Incorrect project link");
            copied.clear();
            io.AddMouseButtonEvent(1,true);
            require(!frame(scale) && copied==expected[i],"Right click did not copy the destination");
            io.AddMouseButtonEvent(1,false);
            require(!frame(scale),"Copy opened an external page");
        }
    }
    ImGui::DestroyContext();
}
} // namespace

int main() {
    const auto ini = std::filesystem::temp_directory_path() /
        (L"sh3-language-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".ini");
    int result = 0;
    try { run(ini); }
    catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); result = 1; }
    std::error_code ec;
    std::filesystem::remove(ini, ec);
    return result;
}
