#include "panel_footer.h"
#include "panel_version.h"
#include "ui_text.h"

#include <cmath>

namespace sh3::ui {
namespace {
void drawMark(ImDrawList& draw, ProjectSite site, ImVec2 origin, float size, ImU32 ink, ImU32 cutout) {
    const auto unit = size / 24.f;
    const auto p = [&](float x, float y) {
        return ImVec2{origin.x + x*unit, origin.y + y*unit};
    };
    switch (site) {
    case ProjectSite::discord: {
        const ImVec2 pad[]{
            p(4,4.7f), p(6.6f,3.7f), p(9,3.2f), p(9.8f,4.8f), p(14.2f,4.8f),
            p(15,3.2f), p(17.4f,3.7f), p(20,4.7f), p(22,8.5f), p(23.3f,13),
            p(23.6f,17.4f), p(20.8f,19.5f), p(17.3f,21), p(15.8f,18.6f),
            p(18.9f,17), p(18.1f,16.3f), p(15,17.4f), p(12,17.7f), p(9,17.4f),
            p(5.9f,16.3f), p(5.1f,17), p(8.2f,18.6f), p(6.7f,21), p(3.2f,19.5f),
            p(.4f,17.4f), p(.7f,13), p(2,8.5f)
        };
        draw.AddConcavePolyFilled(pad,IM_ARRAYSIZE(pad),ink);
        for (auto x : {8.f,16.f}) draw.AddEllipseFilled(p(x,12),{2.1f*unit,2.5f*unit},cutout);
        break;
    }
    case ProjectSite::github: {
        draw.AddCircleFilled(p(12,12),11.7f*unit,ink,40);
        const ImVec2 cat[]{
            p(5,5),p(8.7f,6.6f),p(12,6.1f),p(15.3f,6.6f),p(19,5),p(19.2f,7.3f),
            p(18.8f,9),p(19.8f,11),p(19.5f,14),p(18,16.2f),p(14,17.4f),
            p(15,19),p(15,24),p(9,24),p(9,19),p(10,17.4f),p(6,16.2f),
            p(4.5f,14),p(4.2f,11),p(5.2f,9),p(4.8f,7.3f)
        };
        draw.AddConcavePolyFilled(cat,IM_ARRAYSIZE(cat),cutout);
        draw.AddBezierCubic(p(10,20),p(4.4f,21.5f),p(6,17),p(3,17),cutout,1.5f*unit);
        break;
    }
    case ProjectSite::moddb: {
        // A compact DB monogram with a spanner in the D.
        draw.AddRectFilled(p(-2,3),p(26,21),ink,2*unit);
        draw.AddRectFilled(p(.6f,5.6f),p(12,18.4f),cutout,4*unit,ImDrawFlags_RoundCornersRight);
        draw.AddCircleFilled(p(6,10),3.6f*unit,ink,16);
        draw.AddRectFilled(p(4.6f,5.5f),p(7.4f,10.4f),cutout);
        draw.AddRectFilled(p(4.4f,12),p(7.6f,18.5f),ink);
        for (float y : {5.6f,11.3f}) {
            draw.AddRectFilled(p(13.3f,y),p(23.6f,y+7.1f),cutout,3*unit,ImDrawFlags_RoundCornersRight);
            draw.AddRectFilled(p(17,y+2.55f),p(20.3f,y+4.65f),ink,.6f*unit);
        }
        break;
    }
    case ProjectSite::boosty: {
        const ImVec2 bolt[]{
            p(8.5f,.8f),p(13.8f,.8f),p(8.8f,12.6f),p(15.8f,12.6f),p(8.8f,23.3f),
            p(10.1f,16.4f),p(2.1f,16.4f)
        };
        draw.AddConcavePolyFilled(bolt,IM_ARRAYSIZE(bolt),ink);
        const ImVec2 bowl[]{
            p(14.2f,6.4f),p(17.1f,6.4f),p(20.1f,7.7f),p(21.6f,10.5f),
            p(21.5f,14.7f),p(19.7f,18.8f),p(16.2f,21.7f),p(11.5f,23.2f),
            p(15.2f,17.6f),p(17.2f,14.4f),p(17.2f,12),p(15.7f,10.6f),p(12.4f,10.6f)
        };
        draw.AddConcavePolyFilled(bowl,IM_ARRAYSIZE(bowl),ink);
        draw.AddTriangleFilled(p(2.1f,18),p(8.1f,18),p(6.8f,23.2f),ink);
        break;
    }
    }
}
} // namespace

float footerHeight(float scale) { return std::round(44*scale); }

const ProjectLink* drawProjectFooter(float scale) {
    const auto* viewport = ImGui::GetMainViewport();
    const float h = footerHeight(scale);
    const float margin = ImGui::GetStyle().WindowPadding.x;
    const float side = std::round(32*scale);
    const float gap = std::round(6*scale);
    ImGui::SetNextWindowPos({viewport->WorkPos.x,viewport->WorkPos.y + viewport->WorkSize.y - h});
    ImGui::SetNextWindowSize({viewport->WorkSize.x,h});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{margin,0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ImGui::Begin("##projectFooter",nullptr,ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    auto& draw = *ImGui::GetWindowDrawList();
    const auto pos = ImGui::GetWindowPos();
    draw.AddLine(pos,{pos.x+viewport->WorkSize.x,pos.y},ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::SetCursorPosY(std::round((h-ImGui::GetTextLineHeight())*.5f));
    ImGui::TextDisabled("%s  %s",l10n::projectVersion(),SH3_VERSION_TEXT);
    const auto count = static_cast<float>(projectLinks.size());
    float x = viewport->WorkSize.x - margin - count*side - (count-1)*gap;
    const ProjectLink* clicked = nullptr;
    for (const auto& link : projectLinks) {
        ImGui::SetCursorPos({x,std::round((h-side)*.5f)});
        ImGui::PushStyleColor(ImGuiCol_Button,ImVec4{0,0,0,0});
        ImGui::PushID(link.name);
        if (ImGui::Button("##link",{side,side})) clicked = &link;
        ImGui::PopID();
        ImGui::PopStyleColor();
        const bool hover = ImGui::IsItemHovered();
        const bool focus = ImGui::IsItemFocused();
        const bool held = ImGui::IsItemActive();
        const auto back = ImGui::GetColorU32(held ? ImGuiCol_ButtonActive :
            hover ? ImGuiCol_ButtonHovered : ImGuiCol_WindowBg);
        const auto min = ImGui::GetItemRectMin();
        const float size = std::round(20*scale);
        const float offset = std::round((side-size)*.5f);
        drawMark(draw,link.site,{min.x+offset,min.y+offset},size,
                 hover || focus ? link.highlight : ImGui::GetColorU32(ImGuiCol_TextDisabled),back);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::SetClipboardText(link.url);
        if (hover || (focus && ImGui::GetIO().NavVisible)) {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted(link.name);
            ImGui::TextDisabled("%s",link.url);
            ImGui::TextUnformatted(l10n::projectLinkHint());
            ImGui::EndTooltip();
        }
        x += side+gap;
    }
    ImGui::End();
    return clicked;
}
} // namespace sh3::ui
