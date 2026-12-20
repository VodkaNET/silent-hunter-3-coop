#pragma once

#include "panel_graphics.h"
#include <filesystem>
#include <string>

class PanelImage {
public:
    bool upload(const PanelGraphics& graphics, const std::string& rgba, unsigned width, unsigned height);
    bool loadTga(const PanelGraphics& graphics, const std::filesystem::path& file);
    ImTextureID id() const { return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(texture_.Get())); }
    float aspect() const { return aspect_; }

private:
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture_;
    float aspect_ = 1.f;
};

std::string readAvatar(const std::filesystem::path& path);
std::string pickAvatar(HWND owner);
