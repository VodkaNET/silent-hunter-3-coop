#pragma once

#include "imgui.h"

enum class PanelTabIcon { hydrophone, submarine, multiplayer, captain, bug, torpedo, gear, pencil };

// Returns true when the user selects another language.
bool drawLanguageSwitch(float scale);
void drawPanelTabIcon(ImDrawList& draw, PanelTabIcon icon, ImVec2 origin, float size, bool animate = false);

// Uses the regular ImGui tab for selection, keyboard navigation and focus.
bool beginPanelTab(const char* label, PanelTabIcon icon, bool animate = false,
                   ImGuiTabItemFlags flags = ImGuiTabItemFlags_None);
