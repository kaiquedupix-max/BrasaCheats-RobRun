#ifndef RR_MENU_UI_H
#define RR_MENU_UI_H

#include "imgui.h"
#include "menu_bridge.h"

/* Shared UI asset bundle. The overlay and the standalone preview both fill
 * this once during startup, then pass it to br_ui_render() every frame. */
struct BR_MenuAssets {
    ImFont* ui = nullptr;
    ImFont* ui_bold = nullptr;
    ImFont* title = nullptr;
    ImFont* small_font = nullptr;
    ImFont* tiny_font = nullptr;
    ImFont* icons = nullptr;
    ImFont* icons_small = nullptr;

    ImTextureID logo = 0;
    unsigned int logo_width = 0;
    unsigned int logo_height = 0;

    ImTextureID character = 0;
    unsigned int character_width = 0;
    unsigned int character_height = 0;

    ImTextureID character_silhouette = 0;
    unsigned int character_silhouette_width = 0;
    unsigned int character_silhouette_height = 0;

    ImTextureID weapon_preview = 0;
    unsigned int weapon_preview_width = 0;
    unsigned int weapon_preview_height = 0;

    ImTextureID account_avatar = 0;
    unsigned int account_avatar_width = 0;
    unsigned int account_avatar_height = 0;

    ImFont* esp_preview_fonts[5] = {};
};

/* Host hooks that differ between the overlay and the preview. */
struct BR_MenuContext {
    BR_MenuAssets assets;
    int (*config_save)(void) = nullptr;
    int (*config_load)(void) = nullptr;
    void (*refresh_account)(void) = nullptr;
    void (*open_logs)(void) = nullptr;
    const char* (*driver_state)(void) = nullptr;
    unsigned (*driver_build)(void) = nullptr;
    unsigned (*driver_expected_build)(void) = nullptr;
    void (*driver_rearm)(void) = nullptr;
    bool (*discord_connected)(void) = nullptr;
    float origin_x = 0.0f;
    float origin_y = 0.0f;
};

/* Loads the Segoe UI UI fonts, the Segoe MDL2 icon font and the five ESP
 * preview fonts into the current ImGui context. The UI font is added first so
 * it becomes the context default. */
void br_ui_load_fonts(ImGuiIO& io, BR_MenuAssets& assets);

/* Account data shown on the Configuracoes page. */
void br_ui_set_account(const char* name, const char* plan, int days_remaining);

/* Selects one of the five pages (0 Aimbot, 1 Visual, 2 Mundo, 3 Cores,
 * 4 Configuracoes). Used by the standalone preview host. */
void br_ui_set_page(int page);

/* Draws the complete 640x410 menu into the current ImGui frame. */
void br_ui_render(BR_Config* config, const BR_MenuContext& context);

/* Clears transient UI state (selected page, picker, notices, popups). */
void br_ui_reset_state();

/* True while the colour picker or the aimbot warning overlay is open. */
bool br_ui_is_modal_active();

/* True when the last br_ui_render() consumed Escape to close a modal or combo. */
bool br_ui_escape_consumed();

#endif
