#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ui_text.h"
#include "player_panel.h"
#include "panel_tabs.h"
#include "game_overlay.h"
#include "imgui_impl_dx11.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {
using sh3::Avatar;
constexpr ImVec4 accent{.42f, .81f, .77f, 1};
constexpr ImVec4 muted{.62f, .71f, .76f, 1};

void drawBadge(ImDrawList& d, Avatar avatar, ImVec2 origin, float size, ImTextureID custom = {}) {
    const float s = size / 50;
    const auto p = [&](float x, float y) { return ImVec2{origin.x + x * s, origin.y + y * s}; };
    const ImU32 white = IM_COL32(241, 247, 241, 255), ink = IM_COL32(17, 33, 40, 255);
    constexpr ImU32 backgrounds[]{
        IM_COL32(31,83,91,255), IM_COL32(42,65,91,255), IM_COL32(113,74,45,255),
        IM_COL32(64,68,93,255), IM_COL32(102,58,50,255), IM_COL32(27,76,108,255), IM_COL32(25,36,39,255)};
    d.AddRectFilled(origin, p(50,50), backgrounds[static_cast<int>(avatar)], 8*s);
    if (avatar == Avatar::custom) {
        if (custom) d.AddImageRounded(custom, origin, p(50,50), {0,0}, {1,1}, IM_COL32_WHITE, 8*s);
        return;
    }
    const auto poly = [&](std::initializer_list<ImVec2> points, ImU32 color) {
        d.AddConcavePolyFilled(points.begin(), static_cast<int>(points.size()), color);
    };
    const auto line = [&](ImVec2 a, ImVec2 b, float weight = 1.5f) { d.AddLine(a, b, white, s*weight); };
    switch (avatar) {
    case Avatar::boat:
        drawPanelTabIcon(d, PanelTabIcon::submarine, p(5,2), 40*s);
        line(p(10,36),p(24,36)); line(p(28,36),p(39,36)); line(p(16,40),p(32,40));
        break;
    case Avatar::captain:
        drawPanelTabIcon(d, PanelTabIcon::captain, p(6,5), 38*s);
        d.AddCircleFilled(p(25,14), 2*s, ink);
        break;
    case Avatar::torpedo:
        drawPanelTabIcon(d, PanelTabIcon::torpedo, p(4,4), 42*s);
        line(p(5,17),p(18,17)); line(p(20,33),p(32,33)); line(p(13,37),p(24,37));
        break;
    case Avatar::wolf:
        poly({p(8,6),p(20,14),p(30,14),p(42,6),p(39,22),p(43,30),p(36,28),
              p(37,34),p(25,45),p(13,34),p(14,28),p(7,30),p(11,22)}, white);
        poly({p(12,12),p(21,19),p(14,20)}, ink);
        poly({p(38,12),p(36,20),p(29,19)}, ink);
        poly({p(13,23),p(22,26),p(21,31),p(19,28)}, ink);
        poly({p(37,23),p(31,28),p(29,31),p(28,26)}, ink);
        poly({p(20,35),p(30,35),p(25,40)}, ink);
        break;
    case Avatar::boar:
        poly({p(5,28),p(11,17),p(8,12),p(18,13),p(23,9),p(22,15),p(30,14),p(35,23),
              p(44,23),p(46,30),p(35,35),p(24,35),p(16,42),p(17,35),p(9,37),p(11,31)}, white);
        poly({p(14,16),p(21,18),p(20,24)}, ink);
        poly({p(23,20),p(31,23),p(27,25)}, ink);
        d.AddCircleFilled(p(41,27), 1.5f*s, ink);
        poly({p(24,30),p(33,31),p(39,28),p(36,34),p(28,35)}, ink);
        poly({p(29,33),p(34,31),p(39,26),p(37,33),p(32,37)}, white);
        break;
    case Avatar::shark:
        poly({p(4,16),p(13,24),p(21,20),p(19,8),p(28,18),p(36,19),p(46,25),
              p(33,26),p(41,29),p(30,32),p(21,41),p(23,31),p(13,28),p(5,34),p(8,25)}, white);
        d.AddCircleFilled(p(36,23),1.4f*s,ink);
        for (int i=0; i<3; ++i) d.AddLine(p(25+i*2.5f,23),p(24+i*2.5f,28),ink,1.3f*s);
        break;
    default: break;
    }
    d.AddRect(origin,p(50,50),IM_COL32(255,255,255,36),8*s);
}

void badge(Avatar avatar, ImVec2 origin, float size, ImTextureID custom = {}) {
    drawBadge(*ImGui::GetWindowDrawList(), avatar, origin, size, custom);
}

// Render the same rounded badge as the room to a small, independent GDI-compatible image.
// No window or back buffer is sampled. Only changed avatars require a GPU readback.
std::shared_ptr<const OverlayAvatar> renderAvatar(const PanelGraphics& graphics, const sh3::PlayerProfile& player) {
    using Microsoft::WRL::ComPtr;
    constexpr int side = OverlayAvatar::side;
    PanelImage custom;
    if (player.avatar == Avatar::custom &&
        !custom.upload(graphics, player.rgba, sh3::avatarSize, sh3::avatarSize)) return {};

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = side;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target, staging;
    ComPtr<ID3D11RenderTargetView> view;
    auto* device = graphics.device();
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &target)) ||
        FAILED(device->CreateRenderTargetView(target.Get(), nullptr, &view))) return {};
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return {};

    ImDrawList list(ImGui::GetDrawListSharedData());
    list._ResetForNewFrame();
    list.PushTextureID(ImGui::GetIO().Fonts->TexID);
    list.PushClipRect({0,0}, {side,side});
    drawBadge(list, player.avatar, {0,0}, side, custom.id());
    list.PopClipRect();
    list.PopTextureID();
    ImDrawData data;
    data.DisplaySize = {side,side};
    data.FramebufferScale = {1,1};
    data.AddDrawList(&list);
    data.Valid = true;

    auto* context = graphics.context();
    ComPtr<ID3D11RenderTargetView> previous;
    context->OMGetRenderTargets(1, &previous, nullptr);
    context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
    constexpr float black[4]{};
    context->ClearRenderTargetView(view.Get(), black);
    ImGui_ImplDX11_RenderDrawData(&data);
    context->OMSetRenderTargets(1, previous.GetAddressOf(), nullptr);
    context->CopyResource(staging.Get(), target.Get());
    auto image = std::make_shared<OverlayAvatar>();
    D3D11_MAPPED_SUBRESOURCE pixels{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &pixels))) return {};
    for (int y = 0; y < side; ++y)
        std::memcpy(image->bgra.data() + y*side, static_cast<const BYTE*>(pixels.pData) + y*pixels.RowPitch, side*4);
    context->Unmap(staging.Get(), 0);
    return image;
}

int limitName(ImGuiInputTextCallbackData* edit) {
    int length = 0;
    for (int i = 0; i < edit->BufTextLen; ++i) {
        if ((edit->Buf[i] & 0xc0) != 0x80 && ++length > static_cast<int>(sh3::nicknameLimit)) {
            edit->DeleteChars(i, edit->BufTextLen - i);
            break;
        }
    }
    return 0;
}
} // namespace

PlayerPanel::PlayerPanel(const std::filesystem::path& directory, bool guest)
    : guest_(guest), path_(directory / (guest ? "guest.profile" : "host.profile")),
      local_(sh3::loadPlayer(path_, guest)) {}

void PlayerPanel::fillScoreAvatars(OverlayContent& content, const PanelGraphics& graphics,
                                   const sh3::Roster& roster) {
    if (!ImGui::GetIO().Fonts->TexID) return;
    for (size_t i = 0; i < scoreAvatars_.size(); ++i) {
        const auto* player = i < roster.size() ? roster[i].profile.get() :
            (roster.empty() && i == (guest_ ? 1u : 0u) ? &local_ : nullptr);
        auto& cached = scoreAvatars_[i];
        if (!player) {
            cached = {};
            continue;
        }
        if (!cached.image || cached.kind != player->avatar || cached.rgba != player->rgba) {
            cached = {player->avatar, player->rgba, renderAvatar(graphics, *player)};
        }
        content.avatars[i] = cached.image;
    }
}

bool PlayerPanel::drawProfile(HWND window, const PanelGraphics& graphics, float scale) {
    if (local_.avatar == Avatar::custom && !localImage_.id())
        localImage_.upload(graphics, local_.rgba, sh3::avatarSize, sh3::avatarSize);
    const auto pos = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const auto icon = ImVec2{pos.x + (width-50*scale)*.5f, pos.y};
    const bool edit = ImGui::InvisibleButton("##edit-profile", {width, 56*scale + ImGui::GetTextLineHeight()},
                                             ImGuiButtonFlags_EnableNav);
    badge(local_.avatar, icon, 50*scale, localImage_.id());
    auto& draw = *ImGui::GetWindowDrawList();
    const auto color = ImGui::IsItemActive() ? ImGuiCol_ButtonActive :
                       ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button;
    const ImVec2 pen{icon.x+40*scale,icon.y+40*scale};
    draw.AddCircleFilled(pen, 10*scale, ImGui::GetColorU32(ImGuiCol_WindowBg), 20);
    draw.AddCircleFilled(pen, 9*scale, ImGui::GetColorU32(color), 20);
    drawPanelTabIcon(draw, PanelTabIcon::pencil, {pen.x-6*scale,pen.y-6*scale}, 12*scale);
    const auto name = local_.name.c_str();
    const float label = ImGui::CalcTextSize(name).x;
    const float ratio = label > width ? width / label : 1.f;
    draw.AddText(ImGui::GetFont(), ImGui::GetFontSize()*ratio,
                 {pos.x+(width-label*ratio)*.5f, pos.y+56*scale}, ImGui::GetColorU32(ImGuiCol_Text), name);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(l10n::textEditProfile(), name);
    if (edit) {
        draft_ = local_;
        draftImage_ = localImage_;
        std::snprintf(name_.data(), name_.size(), "%s", local_.name.c_str());
        error_.clear();
        ImGui::OpenPopup(l10n::textPlayerProfile());
    }
    return editor(window, graphics, scale);
}

void PlayerPanel::drawRoster(const PanelGraphics& graphics, float scale, bool connected,
                             const sh3::Roster& roster) {
    ImGui::BeginChild("players", {0,0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    const auto count = connected ? roster.size() : size_t{1};
    ImGui::TextColored(accent, l10n::textPlayers8(), static_cast<unsigned>(count));
    for (size_t i = 0; i < count; ++i) {
        const bool self = !connected || roster[i].self;
        const bool guest = connected ? i != 0 : guest_;
        const auto* player = self ? &local_ : roster[i].profile.get();
        if (!self && peers_[i] != roster[i].profile) {
            peers_[i] = roster[i].profile;
            remoteImages_[i] = {};
            if (player && player->avatar == Avatar::custom)
                remoteImages_[i].upload(graphics, player->rgba, sh3::avatarSize, sh3::avatarSize);
        }
        const auto pos = ImGui::GetCursorScreenPos();
        const float side = (count > 5 ? 40.f : 50.f)*scale;
        if (player) badge(player->avatar, pos, side, self ? localImage_.id() : remoteImages_[i].id());
        else ImGui::GetWindowDrawList()->AddRectFilled(pos, {pos.x+side,pos.y+side}, IM_COL32(38,53,58,255), 8*scale);
        ImGui::Dummy({side,side});
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY()+4*scale);
        const auto* name = player ? player->name.c_str() : l10n::textReceivingProfile();
        const float space = ImGui::GetContentRegionAvail().x;
        const float width = ImGui::CalcTextSize(name).x;
        if (width > space && space > 0) {
            ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize()*space/width,
                ImGui::GetCursorScreenPos(), ImGui::GetColorU32(ImGuiCol_Text), name);
            ImGui::Dummy({space, ImGui::GetTextLineHeight()});
        } else ImGui::TextUnformatted(name);
        ImGui::TextColored(self ? muted : accent, "%u · %s%s", static_cast<unsigned>(i + 1), guest ? l10n::textGuest() : l10n::textHost(), self ? l10n::textSelfSuffix() : l10n::textOnlineSuffix());
        ImGui::EndGroup();
    }
    if (!connected) ImGui::TextDisabled("%s", guest_ ? l10n::textWaitingHost() : l10n::textWaitingGuest());
    ImGui::EndChild();
}

bool PlayerPanel::editor(HWND window, const PanelGraphics& graphics, float scale) {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {.5f,.5f});
    ImGui::SetNextWindowSize({478*scale,0});
    if (!ImGui::BeginPopupModal(l10n::textPlayerProfile(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return false;
    bool saved = false;
    ImGui::TextColored(accent, l10n::textNickname());
    ImGui::SameLine();
    ImGui::TextDisabled(l10n::textUp14Characters());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##name", name_.data(), name_.size(), ImGuiInputTextFlags_CallbackEdit, limitName))
        error_.clear();
    ImGui::Spacing();
    ImGui::TextColored(accent, l10n::textAvatar());
    const char* labels[]{l10n::textBoatLabel(), l10n::textCaptain(), l10n::textTorpedo(), l10n::textWolf(), l10n::textBoar(), l10n::textShark()};
    for (int i = 0; i < IM_ARRAYSIZE(labels); ++i) {
        if (i) ImGui::SameLine(0, 9*scale);
        ImGui::PushID(i);
        ImGui::BeginGroup();
        auto pos = ImGui::GetCursorScreenPos();
        const auto avatar = static_cast<Avatar>(i);
        if (ImGui::InvisibleButton("pick", {64*scale, 62*scale})) {
            draft_.avatar = avatar;
            error_.clear();
        }
        const bool selected = draft_.avatar == avatar;
        if (selected || ImGui::IsItemHovered())
            ImGui::GetWindowDrawList()->AddRect(pos, {pos.x+64*scale,pos.y+62*scale},
                ImGui::GetColorU32(selected ? accent : muted), 9*scale, 0, 2*scale);
        badge(avatar, {pos.x+7*scale,pos.y+6*scale}, 50*scale);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (64*scale-ImGui::CalcTextSize(labels[i]).x)/2);
        ImGui::TextColored(selected ? accent : muted, "%s", labels[i]);
        ImGui::EndGroup();
        ImGui::PopID();
    }
    ImGui::Spacing();
    try {
        if (ImGui::Button(l10n::textChooseFile())) {
            auto pixels = pickAvatar(window);
            if (!pixels.empty()) {
                PanelImage image;
                if (!image.upload(graphics, pixels, sh3::avatarSize, sh3::avatarSize))
                    throw std::runtime_error(l10n::textNotCreateAvatar());
                draftImage_ = std::move(image);
                draft_.rgba = std::move(pixels);
                draft_.avatar = Avatar::custom;
                error_.clear();
            }
        }
        ImGui::SameLine();
        ImGui::TextDisabled("50×50  ·  PNG, JPG, BMP");
        if (draftImage_.id()) {
            ImGui::SameLine();
            const auto pos = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("custom", {50*scale, 50*scale})) draft_.avatar = Avatar::custom;
            badge(Avatar::custom, pos, 50*scale, draftImage_.id());
            if (draft_.avatar == Avatar::custom)
                ImGui::GetWindowDrawList()->AddRect(pos, ImGui::GetItemRectMax(), ImGui::GetColorU32(accent), 8*scale,0,2*scale);
        }
    } catch (const std::exception& e) { error_ = e.what(); }

    ImGui::Separator();
    const bool valid = sh3::validNickname(name_.data());
    if (!error_.empty()) ImGui::TextWrapped("%s", l10n::display(error_).c_str());
    else if (!valid) ImGui::TextWrapped(l10n::textUseCyrillicOrLatinLettersWith());
    else ImGui::TextDisabled(l10n::textNameAvatarAreVisibleEveryoneRoom());
    ImGui::BeginDisabled(!valid);
    const bool apply = ImGui::Button(l10n::textSave(), {146*scale,0});
    ImGui::EndDisabled();
    if (apply) {
        try {
            auto value = draft_;
            value.name = name_.data();
            if (value.avatar != Avatar::custom) value.rgba.clear();
            sh3::savePlayer(path_, value);
            local_ = std::move(value);
            // The current frame can still reference the old texture.
            previousImage_ = localImage_;
            localImage_ = local_.avatar == Avatar::custom ? draftImage_ : PanelImage{};
            saved = true;
            ImGui::CloseCurrentPopup();
        } catch (const std::exception& e) { error_ = e.what(); }
    }
    ImGui::SameLine();
    if (ImGui::Button(l10n::textCancelEdit())) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return saved;
}
