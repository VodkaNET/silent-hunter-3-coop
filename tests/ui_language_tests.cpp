#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "ui_text.h"
#include "realism.h"
#include "player_profile.h"
#include "panel_tabs.h"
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
    // Press and release both segments of the real header control.
    select(Language::russian);
    ImVec2 origin{};
    for (int i = 0; i < 8; ++i) {
        if (i == 1 || i == 4) io.AddMousePosEvent(origin.x + (i == 1 ? 59.f : 19.f), origin.y + 7);
        if (i == 2 || i == 5) io.AddMouseButtonEvent(0, true);
        if (i == 3 || i == 6) io.AddMouseButtonEvent(0, false);
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("panel");
        origin = ImGui::GetCursorScreenPos();
        const bool changed = drawLanguageSwitch(1);
        require(changed == (i == 3 || i == 6), "Language switch click");
        require(language() == (i >= 3 && i < 6 ? Language::english : Language::russian), "Language switch state");
        ImGui::End();
        ImGui::Render();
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
