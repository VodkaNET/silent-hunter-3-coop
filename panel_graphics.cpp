#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "panel_graphics.h"
#include "panel_assets.h"
#include "imgui_impl_dx11.h"

#include <wincodec.h>
#include <algorithm>
#include <vector>

using Microsoft::WRL::ComPtr;

bool PanelGraphics::initialize(HWND window) {
    DXGI_SWAP_CHAIN_DESC swap{};
    swap.BufferCount = 2;
    swap.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swap.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swap.OutputWindow = window;
    swap.SampleDesc.Count = 1;
    swap.Windowed = TRUE;
    swap.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    for (const auto driver : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, driver, nullptr, 0, nullptr, 0,
                D3D11_SDK_VERSION, &swap, swapChain_.ReleaseAndGetAddressOf(),
                device_.ReleaseAndGetAddressOf(), nullptr, context_.ReleaseAndGetAddressOf()))) {
            ComPtr<IDXGIFactory> factory;
            if (SUCCEEDED(swapChain_->GetParent(IID_PPV_ARGS(&factory)))) {
                factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
            }
            return createRenderTarget();
        }
    }
    return false;
}

bool PanelGraphics::createRenderTarget() {
    ComPtr<ID3D11Texture2D> buffer;
    return SUCCEEDED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&buffer))) &&
           SUCCEEDED(device_->CreateRenderTargetView(buffer.Get(), nullptr, &target_));
}

bool PanelGraphics::resize(UINT width, UINT height) {
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    target_.Reset();
    return SUCCEEDED(swapChain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0)) &&
           createRenderTarget();
}

bool PanelGraphics::render(ImDrawData* data) {
    constexpr float background[]{0.051f, 0.075f, 0.094f, 1};
    context_->OMSetRenderTargets(1, target_.GetAddressOf(), nullptr);
    context_->ClearRenderTargetView(target_.Get(), background);
    ImGui_ImplDX11_RenderDrawData(data);
    return SUCCEEDED(swapChain_->Present(1, 0));
}

bool PanelGraphics::loadLogo() {
    const auto module = GetModuleHandleW(nullptr);
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(IDR_SH3_LOGO), RT_RCDATA);
    if (!resource) return false;
    const auto loaded = LoadResource(module, resource);
    auto* bytes = static_cast<BYTE*>(LockResource(loaded));
    const auto size = SizeofResource(module, resource);
    if (!bytes || !size) return false;

    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> image;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(bytes, size)) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) ||
        FAILED(factory->CreateFormatConverter(&image)) ||
        FAILED(image->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                 nullptr, 0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    UINT width = 0, height = 0;
    if (FAILED(image->GetSize(&width, &height)) || !width || !height || width > 4096 || height > 4096) {
        return false;
    }
    const UINT stride = width * 4;
    std::vector<BYTE> pixels(stride * height);
    if (FAILED(image->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data()))) {
        return false;
    }

    UINT left = width, top = height, right = 0, bottom = 0;
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            if (pixels[y * stride + x * 4 + 3] < 16) continue;
            left = std::min(left, x);
            right = std::max(right, x + 1);
            top = std::min(top, y);
            bottom = std::max(bottom, y + 1);
        }
    }
    if (left >= right || top >= bottom) return false;
    logoStart_ = {static_cast<float>(left) / width, static_cast<float>(top) / height};
    logoEnd_ = {static_cast<float>(right) / width, static_cast<float>(bottom) / height};
    logoAspect_ = static_cast<float>(right - left) / (bottom - top);

    D3D11_TEXTURE2D_DESC texture{};
    texture.Width = width;
    texture.Height = height;
    texture.MipLevels = texture.ArraySize = 1;
    texture.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    texture.SampleDesc.Count = 1;
    texture.Usage = D3D11_USAGE_IMMUTABLE;
    texture.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    const D3D11_SUBRESOURCE_DATA content{pixels.data(), stride, 0};
    ComPtr<ID3D11Texture2D> bitmap;
    return SUCCEEDED(device_->CreateTexture2D(&texture, &content, &bitmap)) &&
           SUCCEEDED(device_->CreateShaderResourceView(bitmap.Get(), nullptr, &logo_));
}

void PanelGraphics::drawLogo(float maxWidth) const {
    if (logo_) {
        ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(logo_.Get())),
                     {maxWidth, maxWidth / logoAspect_}, logoStart_, logoEnd_);
    }
}
