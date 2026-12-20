#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <objbase.h>
#include <stdint.h>
#include <algorithm>
#include <vector>

#include "menu_resources.h"

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

/* Box-filters one mip level in premultiplied-alpha space so transparent
 * edges do not pick up dark or white fringes when downscaled. */
static std::vector<BYTE> downsample_mip(const std::vector<BYTE>& src,
                                        UINT sw, UINT sh,
                                        UINT& dw, UINT& dh)
{
    dw = sw > 1 ? sw / 2 : 1;
    dh = sh > 1 ? sh / 2 : 1;
    std::vector<BYTE> dst((size_t)dw * dh * 4u, 0);
    for (UINT y = 0; y < dh; ++y) {
        const UINT y0 = (UINT)((uint64_t)y * sh / dh);
        UINT y1 = (UINT)((uint64_t)(y + 1) * sh / dh);
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > sh) y1 = sh;
        for (UINT x = 0; x < dw; ++x) {
            const UINT x0 = (UINT)((uint64_t)x * sw / dw);
            UINT x1 = (UINT)((uint64_t)(x + 1) * sw / dw);
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > sw) x1 = sw;
            double r = 0.0, g = 0.0, b = 0.0, a = 0.0;
            unsigned int count = 0;
            for (UINT sy = y0; sy < y1; ++sy) {
                const BYTE* row = &src[((size_t)sy * sw + x0) * 4u];
                for (UINT sx = x0; sx < x1; ++sx, row += 4) {
                    const double alpha = (double)row[3] / 255.0;
                    r += (double)row[0] * alpha;
                    g += (double)row[1] * alpha;
                    b += (double)row[2] * alpha;
                    a += alpha;
                    ++count;
                }
            }
            BYTE* out = &dst[((size_t)y * dw + x) * 4u];
            if (a > 0.000001 && count > 0) {
                const double inv = 1.0 / a;
                const double avg_alpha = a / (double)count;
                out[0] = (BYTE)std::min(255.0, std::max(0.0, r * inv + 0.5));
                out[1] = (BYTE)std::min(255.0, std::max(0.0, g * inv + 0.5));
                out[2] = (BYTE)std::min(255.0, std::max(0.0, b * inv + 0.5));
                out[3] = (BYTE)std::min(255.0, std::max(0.0, avg_alpha * 255.0 + 0.5));
            }
        }
    }
    return dst;
}

/* Uploads a straight-alpha RGBA image with a complete box-filtered mip chain.
 * ImGui's default sampler is MIN_MAG_MIP_LINEAR, so the mip levels keep
 * downscaled artwork (logo, character, avatar) crisp instead of aliased. */
static ID3D11ShaderResourceView* upload_rgba(
    ID3D11Device* device, const std::vector<BYTE>& pixels,
    UINT width, UINT height)
{
    if (!device || width == 0 || height == 0 ||
        pixels.size() < (size_t)width * (size_t)height * 4u)
        return nullptr;

    std::vector<std::vector<BYTE>> levels;
    std::vector<UINT> widths;
    std::vector<UINT> heights;
    levels.push_back(pixels);
    widths.push_back(width);
    heights.push_back(height);
    while (widths.back() > 1 || heights.back() > 1) {
        UINT next_w = 0, next_h = 0;
        levels.push_back(downsample_mip(levels.back(), widths.back(),
                                        heights.back(), next_w, next_h));
        widths.push_back(next_w);
        heights.push_back(next_h);
    }

    std::vector<D3D11_SUBRESOURCE_DATA> data(levels.size());
    for (size_t i = 0; i < levels.size(); ++i) {
        data[i].pSysMem = levels[i].data();
        data[i].SysMemPitch = widths[i] * 4u;
        data[i].SysMemSlicePitch = 0;
    }

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = (UINT)levels.size();
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    HRESULT hr = device->CreateTexture2D(&desc, data.data(), &texture);
    if (SUCCEEDED(hr))
        hr = device->CreateShaderResourceView(texture, nullptr, &view);
    if (texture) texture->Release();
    if (FAILED(hr)) {
        if (view) view->Release();
        return nullptr;
    }
    return view;
}

ID3D11ShaderResourceView* br_menu_create_rgba_texture(
    ID3D11Device* device, const unsigned char* rgba, UINT width, UINT height)
{
    if (!device || !rgba || width == 0 || height == 0)
        return nullptr;
    const uint64_t count = (uint64_t)width * (uint64_t)height;
    if (count > 16u * 1024u * 1024u)
        return nullptr;
    std::vector<BYTE> pixels(rgba, rgba + count * 4u);
    return upload_rgba(device, pixels, width, height);
}

/* Decodes an embedded RCDATA image to straight-alpha RGBA pixels through WIC.
 * The caller owns the COM apartment for the lifetime of the call. */
static bool decode_resource_rgba(UINT resource_id, std::vector<BYTE>& pixels,
                                 UINT& width, UINT& height)
{
    width = 0;
    height = 0;
    pixels.clear();

    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(resource_id),
                                   MAKEINTRESOURCEW(10));
    HGLOBAL loaded = resource ? LoadResource(module, resource) : nullptr;
    const DWORD bytes = resource ? SizeofResource(module, resource) : 0;
    const void* source = loaded ? LockResource(loaded) : nullptr;
    if (!source || bytes == 0)
        return false;

    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory)
        return false;
    void* copy = GlobalLock(memory);
    if (!copy) {
        GlobalFree(memory);
        return false;
    }
    memcpy(copy, source, bytes);
    GlobalUnlock(memory);

    IStream* stream = nullptr;
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;

    HRESULT hr = CreateStreamOnHGlobal(memory, TRUE, &stream);
    if (FAILED(hr)) {
        GlobalFree(memory);
        memory = nullptr;
    }
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr))
        hr = factory->CreateDecoderFromStream(stream, nullptr,
            WICDecodeMetadataCacheOnLoad, &decoder);
    if (SUCCEEDED(hr))
        hr = decoder->GetFrame(0, &frame);

    UINT w = 0, h = 0;
    if (SUCCEEDED(hr))
        hr = frame->GetSize(&w, &h);
    if (SUCCEEDED(hr))
        hr = factory->CreateFormatConverter(&converter);
    if (SUCCEEDED(hr))
        hr = converter->Initialize(frame, GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);

    std::vector<BYTE> decoded;
    const uint64_t pixel_count = (uint64_t)w * (uint64_t)h;
    if (SUCCEEDED(hr) && w && h && pixel_count <= 16u * 1024u * 1024u) {
        decoded.resize((size_t)pixel_count * 4u);
        hr = converter->CopyPixels(nullptr, w * 4u,
            (UINT)decoded.size(), decoded.data());
    } else if (SUCCEEDED(hr)) {
        hr = E_INVALIDARG;
    }

    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (stream) stream->Release();

    if (FAILED(hr) || decoded.empty())
        return false;

    pixels.swap(decoded);
    width = w;
    height = h;
    return true;
}

static void key_out_white_background(std::vector<BYTE>& pixels)
{
    for (size_t i = 0; i < pixels.size(); i += 4) {
        const BYTE r = pixels[i], g = pixels[i + 1], b = pixels[i + 2];
        if (r > 230 && g > 230 && b > 230) {
            pixels[i + 3] = 0;
        } else if (r > 200 && g > 200 && b > 200) {
            const BYTE alpha =
                (BYTE)(((255 - (r + g + b) / 3) * 255) / 55);
            if (alpha < pixels[i + 3]) pixels[i + 3] = alpha;
        }
    }
}

ID3D11ShaderResourceView* br_menu_load_resource_texture(
    ID3D11Device* device, UINT resource_id, int remove_white_background,
    UINT* out_width, UINT* out_height)
{
    if (!device || !out_width || !out_height)
        return nullptr;
    *out_width = 0;
    *out_height = 0;

    const HRESULT init_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool com_owned = SUCCEEDED(init_hr);
    if (FAILED(init_hr) && init_hr != RPC_E_CHANGED_MODE)
        return nullptr;

    std::vector<BYTE> pixels;
    UINT width = 0, height = 0;
    bool ok = decode_resource_rgba(resource_id, pixels, width, height);
    if (ok && remove_white_background)
        key_out_white_background(pixels);

    ID3D11ShaderResourceView* view = nullptr;
    if (ok)
        view = upload_rgba(device, pixels, width, height);

    if (com_owned) CoUninitialize();

    if (!view) {
        *out_width = 0;
        *out_height = 0;
        return nullptr;
    }
    *out_width = width;
    *out_height = height;
    return view;
}

ID3D11ShaderResourceView* br_menu_load_resource_silhouette(
    ID3D11Device* device, UINT resource_id, int remove_white_background,
    UINT* out_width, UINT* out_height)
{
    if (!device || !out_width || !out_height)
        return nullptr;
    *out_width = 0;
    *out_height = 0;

    const HRESULT init_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool com_owned = SUCCEEDED(init_hr);
    if (FAILED(init_hr) && init_hr != RPC_E_CHANGED_MODE)
        return nullptr;

    std::vector<BYTE> pixels;
    UINT width = 0, height = 0;
    bool ok = decode_resource_rgba(resource_id, pixels, width, height);
    if (ok && remove_white_background)
        key_out_white_background(pixels);
    if (ok) {
        for (size_t i = 0; i < pixels.size(); i += 4) {
            const BYTE alpha = pixels[i + 3];
            pixels[i + 0] = 255;
            pixels[i + 1] = 255;
            pixels[i + 2] = 255;
            pixels[i + 3] = alpha < 16 ? 0 : alpha;
        }
    }

    ID3D11ShaderResourceView* view = nullptr;
    if (ok)
        view = upload_rgba(device, pixels, width, height);

    if (com_owned) CoUninitialize();

    if (!view) {
        *out_width = 0;
        *out_height = 0;
        return nullptr;
    }
    *out_width = width;
    *out_height = height;
    return view;
}
