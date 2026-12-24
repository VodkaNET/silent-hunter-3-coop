#pragma once

#include <array>
#include "imgui.h"

namespace sh3::ui {
enum class ProjectSite { discord, github, moddb, boosty };

struct ProjectLink {
    ProjectSite site;
    const char* name;
    const char* url;
    ImU32 highlight;
};

inline constexpr std::array<ProjectLink, 4> projectLinks{{
    {ProjectSite::discord, "Discord", "https://discord.gg/HHJuX22pka", IM_COL32(147,154,255,255)},
    {ProjectSite::github, "GitHub", "https://github.com/VodkaNET/silent-hunter-3-coop", IM_COL32_WHITE},
    {ProjectSite::moddb, "ModDB", "https://www.moddb.com/mods/silent-hunter-3-co-op-tools", IM_COL32(255,103,91,255)},
    {ProjectSite::boosty, "Boosty", "https://boosty.to/vodkanet", IM_COL32(255,130,76,255)}
}};

// Returns a fixed destination only on explicit activation. No network activity while drawing.
float footerHeight(float scale);
const ProjectLink* drawProjectFooter(float scale);
} // namespace sh3::ui
