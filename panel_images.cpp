#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "panel_images.h"
#include "player_profile.h"

#include <commdlg.h>
#include <wincodec.h>
#include <algorithm>
#include <fstream>
#include <stdexcept>

using Microsoft::WRL::ComPtr;

std::string pickAvatar(HWND owner) {
    wchar_t file[32768]{};
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = L"Аватар 50×50 (*.png;*.jpg;*.jpeg;*.bmp)\0*.png;*.jpg;*.jpeg;*.bmp\0";
    dialog.lpstrFile = file;
    dialog.nMaxFile = static_cast<DWORD>(std::size(file));
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetOpenFileNameW(&dialog)) return {};
    return readAvatar(file);
}

std::string readAvatar(const std::filesystem::path& path) {

    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> image;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height))) {
        throw std::runtime_error("Не удалось открыть изображение.");
    }
    if (width != sh3::avatarSize || height != sh3::avatarSize)
        throw std::runtime_error("Выбери изображение размером ровно 50×50 пикселей.");
    std::string pixels(sh3::avatarBytes, '\0');
    if (FAILED(factory->CreateFormatConverter(&image)) ||
        FAILED(image->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                 nullptr, 0, WICBitmapPaletteTypeCustom)) ||
        FAILED(image->CopyPixels(nullptr, width * 4, sh3::avatarBytes, reinterpret_cast<BYTE*>(pixels.data())))) {
        throw std::runtime_error("Ошибка чтения аватара.");
    }
    return pixels;
}

bool PanelImage::upload(const PanelGraphics& graphics, const std::string& rgba, unsigned width, unsigned height) {
    texture_.Reset();
    if (!width || !height || rgba.size() != static_cast<uint64_t>(width) * height * 4) return false;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA content{rgba.data(), width * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    aspect_ = static_cast<float>(width) / height;
    return SUCCEEDED(graphics.device()->CreateTexture2D(&desc, &content, &texture)) &&
           SUCCEEDED(graphics.device()->CreateShaderResourceView(texture.Get(), nullptr, &texture_));
}

bool PanelImage::loadTga(const PanelGraphics& graphics, const std::filesystem::path& file) {
    texture_.Reset();
    std::ifstream input(file, std::ios::binary);
    unsigned char header[18]{};
    if (!input.read(reinterpret_cast<char*>(header), sizeof(header)) || header[1] || header[2] != 2 ||
        (header[16] != 32 && header[16] != 24) || (header[17] & 0xc0)) return false;
    const unsigned w = header[12] + 256u * header[13], h = header[14] + 256u * header[15];
    if (!w || !h || w > 4096 || h > 1024) return false;
    input.seekg(header[0], std::ios::cur);
    const unsigned stride = header[16] / 8;
    std::string rgba(w * h * 4, '\0'), row(w * stride, '\0');
    for (unsigned y = 0; y < h; ++y) {
        if (!input.read(row.data(), row.size())) return false;
        const auto top = header[17] & 0x20 ? y : h - 1 - y;
        for (unsigned x = 0; x < w; ++x) {
            const auto left = header[17] & 0x10 ? w - 1 - x : x;
            auto* p = &rgba[(top * w + left) * 4];
            const auto* src = row.data() + x * stride;
            p[0] = src[2]; p[1] = src[1]; p[2] = src[0];
            p[3] = stride == 4 && (header[17] & 15) ? src[3] : static_cast<char>(255);
        }
    }
    return upload(graphics, rgba, w, h);
}
