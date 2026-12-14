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

#ifdef __cplusplus
}
#endif

#endif
