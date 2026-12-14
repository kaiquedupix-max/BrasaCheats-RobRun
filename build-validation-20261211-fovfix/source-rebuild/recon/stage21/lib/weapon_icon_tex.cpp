#include <windows.h>
#include <d3d11.h>

#include <cctype>
#include <cstdint>
#include <cstring>

#include "weapon_icon_tex.h"

struct WeaponIconImage {
    const char *match;
    const unsigned char *rgba;
    int width;
    int height;
};

static constexpr int kWeaponIconTexCount = 17;

#include "weapon_icon_data.inc"

namespace weapon_icon_tex {

namespace {

ID3D11ShaderResourceView *g_views[kWeaponIconTexCount];
bool g_created = false;
bool g_failed = false;

/* Names arrive as "KL-545 Mk1", "rc 5.56", or internal ids such as
   "weapon-mc10", so the comparison drops everything that is not a letter or
   digit and lowercases the rest. */
void normalize_name(const char *in, char *out, size_t capacity)
{
    size_t n = 0;
    if (!out || capacity == 0) return;
    for (const char *p = in; p && *p && n + 1 < capacity; ++p) {
        const unsigned char c = (unsigned char)*p;
        if (std::isalnum(c)) out[n++] = (char)std::tolower(c);
    }
    out[n] = '\0';
}

} // namespace

void CreateTextures(void *d3d_device)
{
    if (g_created || g_failed) return;
    ID3D11Device *device = reinterpret_cast<ID3D11Device *>(d3d_device);
    if (!device) return;

    int created = 0;
    for (int i = 0; i < kWeaponIconTexCount; ++i) {
        const WeaponIconImage &image = kWeaponIconImages[i];
        if (!image.rgba || image.width <= 0 || image.height <= 0) continue;

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = (UINT)image.width;
        desc.Height = (UINT)image.height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = 0;

        D3D11_SUBRESOURCE_DATA init{};
        init.pSysMem = image.rgba;
        init.SysMemPitch = (UINT)(image.width * 4);
        init.SysMemSlicePitch = 0;

        ID3D11Texture2D *texture = nullptr;
        if (FAILED(device->CreateTexture2D(&desc, &init, &texture)) || !texture)
            continue;

        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = desc.Format;
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;

        ID3D11ShaderResourceView *srv = nullptr;
        if (SUCCEEDED(device->CreateShaderResourceView(texture, &view, &srv)) && srv) {
            g_views[i] = srv;
            ++created;
        }
        texture->Release();
    }

    g_created = true;
    /* Nothing usable: stop retrying on every frame and let the vector
       silhouettes carry the ESP. */
    if (!created) g_failed = true;
}

void DestroyTextures()
{
    for (int i = 0; i < kWeaponIconTexCount; ++i) {
        if (g_views[i]) {
            g_views[i]->Release();
            g_views[i] = nullptr;
        }
    }
    g_created = false;
    g_failed = false;
}

int Find(const char *weapon_name)
{
    if (!weapon_name || !weapon_name[0]) return -1;
    char normalized[160];
    normalize_name(weapon_name, normalized, sizeof(normalized));
    if (!normalized[0]) return -1;
    for (int i = 0; i < kWeaponIconTexCount; ++i) {
        const char *match = kWeaponIconImages[i].match;
        if (match && match[0] && strstr(normalized, match))
            return i;
    }
    return -1;
}

ImTextureID Texture(int index)
{
    if (index < 0 || index >= kWeaponIconTexCount) return (ImTextureID)0;
    return (ImTextureID)(intptr_t)g_views[index];
}

float Aspect(int index)
{
    if (index < 0 || index >= kWeaponIconTexCount) return 0.0f;
    const WeaponIconImage &image = kWeaponIconImages[index];
    if (image.width <= 0 || image.height <= 0) return 0.0f;
    return (float)image.width / (float)image.height;
}

} // namespace weapon_icon_tex
