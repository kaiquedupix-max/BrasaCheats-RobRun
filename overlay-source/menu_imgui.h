#ifndef RR_MENU_IMGUI_H
#define RR_MENU_IMGUI_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

int br_menu_initialize(HWND hwnd, void* d3d_device, void* d3d_context);
void br_menu_render(void);
void br_menu_shutdown(void);
LRESULT br_menu_wndproc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
/* Feeds a mouse wheel delta (in WHEEL_DELTA units) from raw input. The overlay
 * window is not foreground while the game is focused, so WM_MOUSEWHEEL never
 * reaches it; RIDEV_INPUTSINK still delivers wheel motion through WM_INPUT. */
void br_menu_wheel_input(int wheel_delta);
void br_menu_set_raw_wheel(int active);

#ifdef __cplusplus
}
#endif

#endif
