#include "panel_tabs.h"
#include "ui_text.h"
#include <cmath>
#include <string>

namespace {
void drawLanguage(ImVec2 pos, float height, float scale, l10n::Language language, bool compact) {
    auto& draw = *ImGui::GetWindowDrawList();
    const float x = std::round(pos.x + 7*scale);
    const float y = std::round(pos.y + (height - 12*scale)*.5f);
    const auto at = [&](float dx, float dy) {
        return ImVec2{std::round(x + dx*scale), std::round(y + dy*scale)};
    };
    const bool russian = language == l10n::Language::russian;
    if (russian) {
        draw.AddRectFilled(at(0,0), at(20,4), IM_COL32_WHITE);
        draw.AddRectFilled(at(0,4), at(20,8), IM_COL32(13,77,182,255));
        draw.AddRectFilled(at(0,8), at(20,12), IM_COL32(223,43,50,255));
    } else {
        constexpr auto red = IM_COL32(211,18,55,255);
        draw.PushClipRect(at(0,0),at(20,12),true);
        draw.AddRectFilled(at(0,0),at(20,12),IM_COL32(4,38,110,255));
        for (auto color : {IM_COL32_WHITE, red}) {
            const float width = (color == red ? 1.f : 3.f)*scale;
            draw.AddLine(at(0,0),at(20,12),color,width);
            draw.AddLine(at(0,12),at(20,0),color,width);
        }
        draw.AddRectFilled(at(8,0),at(12,12),IM_COL32_WHITE);
        draw.AddRectFilled(at(0,4),at(20,8),IM_COL32_WHITE);
        draw.AddRectFilled(at(9,0),at(11,12),red);
        draw.AddRectFilled(at(0,5),at(20,7),red);
        draw.PopClipRect();
    }
    const char* text = compact ? (russian ? "RU" : "EN") : (russian ? "Русский" : "English");
    draw.AddText({x + 26*scale, std::round(pos.y + (height-ImGui::GetTextLineHeight())*.5f)},
                 ImGui::GetColorU32(ImGuiCol_Text), text);
}
} // namespace

bool drawLanguageSwitch(float scale) {
    const auto previous = l10n::language();
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {7*scale, 3*scale});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {7*scale, 5*scale});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 2*scale});
    ImGui::SetNextItemWidth(80*scale);
    ImGui::SetNextWindowSizeConstraints({118*scale,0},{FLT_MAX,FLT_MAX});
    if (ImGui::BeginCombo("##language", "", ImGuiComboFlags_PopupAlignLeft)) {
        const float rowHeight = 26*scale;
        for (const auto lang : {l10n::Language::russian, l10n::Language::english}) {
            const auto row = ImGui::GetCursorScreenPos();
            const auto id = lang == l10n::Language::russian ? "##ru" : "##en";
            if (ImGui::Selectable(id, previous == lang, 0, {0,rowHeight}))
                l10n::select(lang);
            if (previous == lang) ImGui::SetItemDefaultFocus();
            drawLanguage({row.x - 3*scale,row.y}, rowHeight, scale, lang, false);
        }
        ImGui::EndCombo();
    }
    drawLanguage(pos, ImGui::GetFrameHeight(), scale, l10n::language(), true);
    ImGui::PopStyleVar(3);
    return previous != l10n::language();
}

void drawPanelTabIcon(ImDrawList& draw, PanelTabIcon icon, ImVec2 origin, float size, bool animate) {
    constexpr ImU32 white = IM_COL32_WHITE;
    const float unit = size / 20.0f;
    const float stroke = 1.4f * unit;
    const auto at = [&](float x, float y) {
        return ImVec2{origin.x + x * unit, origin.y + y * unit};
    };

    switch (icon) {
    case PanelTabIcon::hydrophone: {
        constexpr float turn = 6.2831853f;
        const float angle = animate ? static_cast<float>(std::fmod(ImGui::GetTime(), 3.6) / 3.6) * turn : -0.75f;
        const auto polar = [&](float radius, float direction) {
            return at(10 + radius * std::cos(direction), 10 + radius * std::sin(direction));
        };
        draw.AddCircle(at(10, 10), 8 * unit, IM_COL32(255, 255, 255, 150), 24, stroke);
        draw.AddCircle(at(10, 10), 4.7f * unit, IM_COL32(255, 255, 255, 78), 16, unit);
        draw.PathArcTo(at(10, 10), 8 * unit, angle - 0.6f, angle + 0.13f, 8);
        draw.PathStroke(white, ImDrawFlags_None, 2 * unit);
        draw.AddLine(at(10, 10), polar(7.5f, angle), white, stroke);
        draw.AddCircleFilled(at(10, 10), 1.35f * unit, white, 8);
        break;
    }
    case PanelTabIcon::submarine: {
        // Type VII side profile with a raked bow, gun and a raised conning tower.
        const ImVec2 hull[]{at(0.6f, 11.6f), at(3.0f, 11), at(15.7f, 11), at(19.6f, 9.7f),
                            at(18.5f, 13.6f), at(15.7f, 15.0f), at(5, 15), at(2.5f, 14)};
        draw.AddConvexPolyFilled(hull, IM_ARRAYSIZE(hull), white);
        const ImVec2 tower[]{at(7.2f, 11.5f), at(7.9f, 7.7f), at(11.1f, 7.7f), at(12.1f, 11.5f)};
        draw.AddConvexPolyFilled(tower, IM_ARRAYSIZE(tower), white);
        draw.AddLine(at(9.4f, 8.0f), at(9.4f, 4.7f), white, stroke);
        draw.AddLine(at(9.4f, 4.7f), at(11.1f, 4.7f), white, stroke);
        draw.AddLine(at(13.5f, 11.1f), at(13.5f, 9.4f), white, stroke);
        draw.AddLine(at(13.5f, 9.4f), at(16.0f, 8.8f), white, stroke);
        break;
    }
    case PanelTabIcon::multiplayer: {
        const auto top = at(10, 4.5f);
        const auto left = at(4.5f, 15.0f);
        const auto right = at(15.5f, 15.0f);
        draw.AddLine(top, left, white, stroke);
        draw.AddLine(top, right, white, stroke);
        draw.AddCircleFilled(top, 2.6f * unit, white, 12);
        draw.AddCircleFilled(left, 2.6f * unit, white, 12);
        draw.AddCircleFilled(right, 2.6f * unit, white, 12);
        break;
    }
    case PanelTabIcon::captain: {
        const ImVec2 cap[]{at(3.8f, 5.2f), at(6.7f, 2.8f), at(10, 2.0f), at(13.3f, 2.8f),
                           at(16.2f, 5.2f), at(14.2f, 6.9f), at(5.8f, 6.9f)};
        draw.AddConvexPolyFilled(cap, IM_ARRAYSIZE(cap), white);
        draw.AddLine(at(5.5f, 8.1f), at(14.5f, 8.1f), white, stroke);
        const ImVec2 head[]{at(6.7f, 9.4f), at(13.3f, 9.4f), at(12.7f, 11.7f),
                            at(10.9f, 13.1f), at(9.1f, 13.1f), at(7.3f, 11.7f)};
        draw.AddConvexPolyFilled(head, IM_ARRAYSIZE(head), white);
        const ImVec2 shoulders[]{at(2.5f, 18.5f), at(3.4f, 15.9f), at(7.7f, 14.2f), at(10, 16.3f),
                                 at(12.3f, 14.2f), at(16.6f, 15.9f), at(17.5f, 18.5f)};
        draw.AddConcavePolyFilled(shoulders, IM_ARRAYSIZE(shoulders), white);
        break;
    }
    case PanelTabIcon::torpedo: {
        const ImVec2 tube[]{at(1, 8), at(4, 9), at(7, 7.6f), at(16, 7.6f), at(18.5f, 9), at(19, 10),
                            at(18.5f, 11), at(16, 12.4f), at(7, 12.4f), at(4, 11), at(1, 12)};
        draw.AddConcavePolyFilled(tube, IM_ARRAYSIZE(tube), white);
        draw.AddTriangleFilled(at(3, 10), at(3, 5), at(7, 10), white);
        draw.AddTriangleFilled(at(3, 10), at(3, 15), at(7, 10), white);
        draw.AddLine(at(14, 7.5f), at(14, 12.5f), IM_COL32(23, 45, 50, 255), unit);
        break;
    }
    case PanelTabIcon::gear: {
        constexpr float turn = 6.2831853f;
        for (int i = 0; i < 8; ++i) {
            const float dx = std::cos(i * turn / 8), dy = std::sin(i * turn / 8);
            draw.AddLine(at(10 + dx*5, 10 + dy*5), at(10 + dx*9, 10 + dy*9), white, 3*unit);
        }
        draw.AddCircle(at(10,10), 5*unit, white, 24, 4*unit);
        break;
    }
    case PanelTabIcon::pencil: {
        draw.AddQuadFilled(at(3,13), at(12,4), at(16,8), at(7,17), white);
        draw.AddQuadFilled(at(13,3), at(15,1), at(19,5), at(17,7), white);
        draw.AddTriangleFilled(at(2.8f,14.2f), at(5.8f,17.2f), at(2,18), white);
        break;
    }
    case PanelTabIcon::bug: {
        const auto center = at(10, 11);
        const auto legs = [&](float side) {
            const float edge = 10 + side * 4;
            draw.AddLine(at(edge, 8.3f), at(10 + side * 7.3f, 6), white, stroke);
            draw.AddLine(at(edge, 10.9f), at(10 + side * 8.0f, 10.9f), white, stroke);
            draw.AddLine(at(edge, 13.7f), at(10 + side * 7.3f, 16.3f), white, stroke);
            draw.AddLine(at(10 + side * 1.6f, 5.0f), at(10 + side * 3.2f, 2.8f), white, stroke);
        };
        legs(-1);
        legs(1);
        draw.AddCircleFilled(at(10, 5.8f), 2.3f * unit, white, 12);
        draw.AddEllipse(center, {4.2f * unit, 5.8f * unit}, white, 0.0f, 20, stroke);
        draw.AddLine(at(10, 8.3f), at(10, 16.5f), white, stroke);
        break;
    }
    }
}

bool beginPanelTab(const char* label, PanelTabIcon icon, bool animate, ImGuiTabItemFlags flags) {
    const auto padding = ImGui::GetStyle().FramePadding;
    const float iconSize = ImGui::GetFontSize() * 1.15f;
    const float gap = ImGui::GetFontSize() * 0.45f;
    const auto textColor = ImGui::GetColorU32(ImGuiCol_Text);
    const auto textSize = ImGui::CalcTextSize(label);
    ImGui::SetNextItemWidth(padding.x * 2 + iconSize + gap + textSize.x);
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0, 0, 0, 0));
    // Keep selection when the visible label changes language.
    const std::string tab = std::string(label) + "###panel-" + std::to_string(static_cast<int>(icon));
    const bool selected = ImGui::BeginTabItem(tab.c_str(), nullptr, flags);
    ImGui::PopStyleColor();
    if (ImGui::IsItemVisible()) {
        const auto start = ImGui::GetItemRectMin();
        const auto end = ImGui::GetItemRectMax();
        const auto middle = (start.y + end.y) * 0.5f;
        auto& draw = *ImGui::GetWindowDrawList();
        draw.PushClipRect(start, end, true);
        drawPanelTabIcon(draw, icon, {start.x + padding.x, middle - iconSize * 0.5f}, iconSize, animate);
        draw.AddText({start.x + padding.x + iconSize + gap, middle - textSize.y * 0.5f}, textColor, label);
        draw.PopClipRect();
    }
    return selected;
}
