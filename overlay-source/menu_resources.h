#ifndef RR_MENU_RESOURCES_H
#define RR_MENU_RESOURCES_H

#include <windows.h>
#include <d3d11.h>

/* Loads an embedded RCDATA image through WIC and uploads it as an RGBA
 * shader resource view. The optional white-key pass is used by the character
 * preview image. Returns nullptr on failure. */
ID3D11ShaderResourceView* br_menu_load_resource_texture(
    ID3D11Device* device, UINT resource_id, int remove_white_background,
    UINT* out_width, UINT* out_height);

/* Loads an embedded RCDATA image as a solid white silhouette whose alpha
 * follows the source artwork (after the optional white-key pass). Tint it
 * through ImDrawList::AddImage to reproduce the ESP cham highlight. */
ID3D11ShaderResourceView* br_menu_load_resource_silhouette(
    ID3D11Device* device, UINT resource_id, int remove_white_background,
    UINT* out_width, UINT* out_height);

/* Uploads caller-owned straight-alpha RGBA pixels (used for weapon icons). */
ID3D11ShaderResourceView* br_menu_create_rgba_texture(
    ID3D11Device* device, const unsigned char* rgba, UINT width, UINT height);

#endif
