#pragma once

#include "imgui.h"

/* Weapon icons extracted from the game's own UI atlas (see
   weapon_icon_data.inc). The pixel data is embedded, so this costs no files,
   no loader work and no runtime decode: the overlay uploads the textures once
   while bootstrapping its D3D11 device. */

namespace weapon_icon_tex {

void CreateTextures(void *d3d_device);
void DestroyTextures();

/* Exact weapon by display name ("KL-545 Mk1", "MC-10 Mk2", ...). Returns -1
   when the name matches no known weapon. */
int Find(const char *weapon_name);

/* 0 when the texture could not be created, so callers fall back to the vector
   silhouettes. */
ImTextureID Texture(int index);

/* width / height of the source icon. */
float Aspect(int index);

/* Representative icon per weapon family, used when a weapon is recognised by
   shape but not by name. */
enum {
    kRifle = 0,
    kSmg = 5,
    kShotgun = 9,
    kSniper = 11,
    kPistol = 8,
    kLmg = 16
};

} // namespace weapon_icon_tex
