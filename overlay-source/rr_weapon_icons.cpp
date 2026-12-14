#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ctype.h>
#include <string.h>

#include "gpu.h"
#include "rr_weapon_icons.h"

struct WeaponIconImage {
    const char* match;
    const unsigned char* rgba;
    int width;
    int height;
};

static constexpr int kWeaponIconTexCount = 17;
#include "weapon_icon_data.inc"

static int g_icons_ready;

static void normalize_name(const char* input, char* output, size_t capacity)
{
    size_t used = 0;
    if (!output || capacity == 0) return;
    for (const unsigned char* p = (const unsigned char*)input;
         p && *p && used + 1 < capacity; ++p) {
        if (isalnum(*p)) output[used++] = (char)tolower(*p);
    }
    output[used] = '\0';
}

int rr_weapon_icons_init(void)
{
    if (g_icons_ready) return 1;
    int count = 0;
    for (int i = 0; i < kWeaponIconTexCount; ++i) {
        const WeaponIconImage& image = kWeaponIconImages[i];
        if (image.rgba && image.width > 0 && image.height > 0 &&
            gpu_bitmap_upload(i, image.rgba, image.width, image.height))
            ++count;
    }
    g_icons_ready = count > 0;
    return g_icons_ready;
}

void rr_weapon_icons_shutdown(void)
{
    gpu_bitmap_release_all();
    g_icons_ready = 0;
}

int rr_weapon_icon_find(const char* weapon_name)
{
    if (!weapon_name || !weapon_name[0]) return -1;
    char normalized[160];
    normalize_name(weapon_name, normalized, sizeof(normalized));
    if (!normalized[0]) return -1;
    for (int i = 0; i < kWeaponIconTexCount; ++i) {
        if (kWeaponIconImages[i].match &&
            strstr(normalized, kWeaponIconImages[i].match))
            return i;
    }
    return -1;
}

float rr_weapon_icon_aspect(int index)
{
    if (index < 0 || index >= kWeaponIconTexCount ||
        kWeaponIconImages[index].height <= 0)
        return 0.0f;
    return (float)kWeaponIconImages[index].width /
        (float)kWeaponIconImages[index].height;
}

int rr_weapon_icon_pixels(int index, const unsigned char** rgba,
                          int* width, int* height)
{
    if (rgba) *rgba = nullptr;
    if (width) *width = 0;
    if (height) *height = 0;
    if (index < 0 || index >= kWeaponIconTexCount ||
        !rgba || !width || !height)
        return 0;
    const WeaponIconImage& image = kWeaponIconImages[index];
    if (!image.rgba || image.width <= 0 || image.height <= 0)
        return 0;
    *rgba = image.rgba;
    *width = image.width;
    *height = image.height;
    return 1;
}
