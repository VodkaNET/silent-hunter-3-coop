#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include "imgui.h"

class PanelGraphics {
public:
    bool initialize(HWND window);
    bool resize(UINT width, UINT height);
    bool render(ImDrawData* data);
    bool loadLogo();
    void drawLogo(float maxWidth) const;
    ID3D11Device* device() const { return device_.Get(); }
    ID3D11DeviceContext* context() const { return context_.Get(); }

private:
    bool createRenderTarget();

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGISwapChain> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> logo_;
    ImVec2 logoStart_{}, logoEnd_{};
    float logoAspect_ = 1.0f;
};
