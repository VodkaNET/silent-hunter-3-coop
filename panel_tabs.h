#pragma once

#include "imgui.h"

enum class PanelTabIcon { hydrophone, submarine, multiplayer, captain, bug };

// Uses the regular ImGui tab for selection, keyboard navigation and focus.
bool beginPanelTab(const char* label, PanelTabIcon icon, bool animate = false,
                   ImGuiTabItemFlags flags = ImGuiTabItemFlags_None);
