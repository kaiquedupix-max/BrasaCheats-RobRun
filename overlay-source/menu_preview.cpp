#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <float.h>
#include <d3d11.h>
#include <dxgi.h>
#include <objbase.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <algorithm>

#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"

#include "app_resources.h"
#include "menu_bridge.h"
#include "menu_resources.h"
#include "menu_ui.h"
#include "rr_aimbot.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

// --- Preview-only hitbox map, matching rr_aimbot.c -------------------------
static const RR_AIMBOT_JOINT_UI g_preview_joints[RR_AIMBOT_JOINT_COUNT] = {
    { .5000f, .5150f, .105f, "Quadris" },
    { .3650f, .2250f, .100f, "Ombro esquerdo" },
    { .5000f, .2900f, .105f, "Peito" },
    { .5000f, .1900f, .055f, "Pescoço" },
    { .5000f, .0950f, .090f, "Cabeça" },
    { .5000f, .4050f, .090f, "Coluna" },
    { .2900f, .3800f, .095f, "Cotovelo esquerdo" },
    { .2500f, .5300f, .105f, "Mão esquerda" },
    { .7100f, .3800f, .095f, "Cotovelo direito" },
    { .7500f, .5300f, .105f, "Mão direita" },
    { .6350f, .2250f, .100f, "Ombro direito" },
    { .4050f, .5150f, .100f, "Quadril esquerdo" },
    { .3800f, .6900f, .095f, "Joelho esquerdo" },
    { .3600f, .9100f, .085f, "Tornozelo esquerdo" },
    { .3100f, .9650f, .105f, "Pé esquerdo" },
    { .5950f, .5150f, .100f, "Quadril direito" },
    { .6100f, .6900f, .095f, "Joelho direito" },
    { .6300f, .9100f, .085f, "Tornozelo direito" },
    { .6700f, .9600f, .105f, "Pé direito" }
};

extern "C" const RR_AIMBOT_JOINT_UI* rr_aimbot_joint_ui(int joint) {
    if (joint < 0 || joint >= RR_AIMBOT_JOINT_COUNT) return NULL;
    return &g_preview_joints[joint];
}

extern "C" uint32_t rr_aimbot_region_mask(int region) {
    switch (region) {
        case 0: return 1u << 4;  // head
        case 1: return 1u << 3;  // neck
        case 2: return (1u << 2) | (1u << 5);  // chest + spine
        case 3: return 1u << 0;  // hips
        default: return 1u << 4;
    }
}

// --- Preview-only weapon icon table, matching rr_weapon_icons.cpp ----------
struct WeaponIconImage {
    const char* match;
    const unsigned char* rgba;
    int width;
    int height;
};
static constexpr int kWeaponIconTexCount = 17;
#include "weapon_icon_data.inc"

static constexpr float kUiScale = 1.5f;
static constexpr int kLogicalWidth = 640;
static constexpr int kLogicalHeight = 410;
static constexpr int kPhysicalWidth = (int)(kLogicalWidth * kUiScale);
static constexpr int kPhysicalHeight = (int)(kLogicalHeight * kUiScale);

static HWND g_hwnd;
static ID3D11Device* g_device;
static ID3D11DeviceContext* g_context_d3d;
static IDXGISwapChain* g_swap;
static ID3D11RenderTargetView* g_rtv;
static ID3D11ShaderResourceView* g_logo_srv;
static ID3D11ShaderResourceView* g_char_srv;
static ID3D11ShaderResourceView* g_silhouette_srv;
static ID3D11ShaderResourceView* g_weapon_srv;
static ID3D11ShaderResourceView* g_avatar_srv;
static BR_Config g_config;
static BR_Config g_saved_config;
static bool g_has_saved;
static BR_MenuContext g_menu_context;

static int preview_config_save(void) {
    g_saved_config = g_config;
    g_has_saved = true;
    return 1;
}

static int preview_config_load(void) {
    if (!g_has_saved) return 0;
    g_config = g_saved_config;
    return 1;
}

static void preview_refresh_account(void) {
    br_ui_set_account("Larpbase", "Premium", 23);
}

static void preview_open_logs(void) {
    // The preview has no overlay log; keep the button harmless.
}

static const char* preview_driver_state(void) {
    return "READY";
}

static unsigned preview_driver_build(void) {
    return 4096;
}

static unsigned preview_driver_expected_build(void) {
    return 4096;
}

static void preview_driver_rearm(void) {
}

static bool preview_discord_connected(void) {
    return true;
}

static void init_default_config(void) {
    ZeroMemory(&g_config, sizeof(g_config));
    g_config.magic = BR_MAGIC;
    g_config.version = BR_VERSION;
#define BR_DEFAULT(field, initial, minimum, maximum) g_config.field = initial;
    BR_SETTINGS(BR_DEFAULT)
#undef BR_DEFAULT
    static const unsigned char palette[BR_COLOR_COUNT][3] = {
        {86,168,255}, {255,86,86}, {120,255,140}, {86,255,246},
        {158,158,158}, {255,255,255}, {255,255,255}, {255,255,255},
        {255,255,255}, {27,91,151}, {255,190,92}, {120,255,140},
        {255,176,66}, {139,92,246}, {220,220,220},
    };
    for (int i = 0; i < BR_COLOR_COUNT; ++i)
        memcpy(g_config.color[i].rgb, palette[i], 3);

    // A few non-default demo values so every page has something to show.
    g_config.radar_range = 150;
    g_config.radar_world = 1;
    g_config.show_loot = 1;
    g_config.show_loot_nodes = 1;
    g_config.show_containers = 1;
    g_config.show_vehicle_markers = 1;
    g_config.show_vehicle_occupants = 1;
    g_config.aa_lead = 1;
    g_config.aa_lead_ms = 55;
    g_config.aa_joints = (1 << 0) | (1 << 2) | (1 << 4) | (1 << 5);
    g_config.telem_targets = 7;
    g_config.telem_overlay_fps = 144;
    g_config.telem_game_pid = 12844;
}

static bool create_device(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC desc = {};
    desc.BufferCount = 2;
    desc.BufferDesc.Width = kPhysicalWidth;
    desc.BufferDesc.Height = kPhysicalHeight;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = hwnd;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL,
        0, NULL, 0, D3D11_SDK_VERSION, &desc, &g_swap, &g_device, &level,
        &g_context_d3d);
    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_WARP, NULL,
            0, NULL, 0, D3D11_SDK_VERSION, &desc, &g_swap, &g_device, &level,
            &g_context_d3d);
    }
    if (FAILED(hr) || !g_swap || !g_device) return false;

    ID3D11Texture2D* back = NULL;
    if (FAILED(g_swap->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return false;
    hr = g_device->CreateRenderTargetView(back, NULL, &g_rtv);
    back->Release();
    return SUCCEEDED(hr) && g_rtv != NULL;
}

static void release_render_target(void) {
    if (g_rtv) { g_rtv->Release(); g_rtv = NULL; }
}

static bool create_render_target(void) {
    ID3D11Texture2D* back = NULL;
    if (FAILED(g_swap->GetBuffer(0, IID_PPV_ARGS(&back))) || !back) return false;
    const HRESULT hr = g_device->CreateRenderTargetView(back, NULL, &g_rtv);
    back->Release();
    return SUCCEEDED(hr) && g_rtv != NULL;
}

static void create_preview_avatar(void) {
    constexpr int size = 96;
    unsigned char pixels[size * size * 4] = {};
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const float u = (float)x / (float)(size - 1);
            const float v = (float)y / (float)(size - 1);
            const float mix = u * 0.55f + v * 0.45f;
            float r = 196.0f - mix * 150.0f;
            float g = 34.0f - mix * 24.0f;
            float b = 42.0f - mix * 30.0f;
            const float dx = u - 0.5f, dy = v - 0.5f;
            const float vig = 1.0f - (dx * dx + dy * dy) * 0.9f;
            r *= vig; g *= vig; b *= vig;
            const float hx = u - 0.5f, hy = v - 0.36f;
            const float sx = u - 0.5f, sy = v - 0.98f;
            const bool head = (hx * hx + hy * hy) < 0.028f;
            const bool body = (sx * sx / 0.17f + sy * sy / 0.26f) < 1.0f;
            if (head || body) { r = 238.0f; g = 232.0f; b = 234.0f; }
            const int i = (y * size + x) * 4;
            pixels[i + 0] = (unsigned char)std::max(0.0f, std::min(255.0f, r));
            pixels[i + 1] = (unsigned char)std::max(0.0f, std::min(255.0f, g));
            pixels[i + 2] = (unsigned char)std::max(0.0f, std::min(255.0f, b));
            pixels[i + 3] = 255;
        }
    }
    g_avatar_srv = br_menu_create_rgba_texture(g_device, pixels, size, size);
    g_menu_context.assets.account_avatar = (ImTextureID)(intptr_t)g_avatar_srv;
    g_menu_context.assets.account_avatar_width = g_avatar_srv ? size : 0;
    g_menu_context.assets.account_avatar_height = g_avatar_srv ? size : 0;
}

static void load_preview_assets(void) {
    UINT w = 0, h = 0;
    g_logo_srv = br_menu_load_resource_texture(g_device, IDR_BRASA_LOGO, 0, &w, &h);
    g_menu_context.assets.logo = (ImTextureID)(intptr_t)g_logo_srv;
    g_menu_context.assets.logo_width = w;
    g_menu_context.assets.logo_height = h;

    g_char_srv = br_menu_load_resource_texture(g_device, IDR_CHAR_IMAGE, 1, &w, &h);
    g_menu_context.assets.character = (ImTextureID)(intptr_t)g_char_srv;
    g_menu_context.assets.character_width = w;
    g_menu_context.assets.character_height = h;

    g_silhouette_srv = br_menu_load_resource_silhouette(g_device, IDR_CHAR_IMAGE, 1, &w, &h);
    g_menu_context.assets.character_silhouette = (ImTextureID)(intptr_t)g_silhouette_srv;
    g_menu_context.assets.character_silhouette_width = w;
    g_menu_context.assets.character_silhouette_height = h;

    for (int i = 0; i < kWeaponIconTexCount; ++i) {
        if (kWeaponIconImages[i].match &&
            strstr(kWeaponIconImages[i].match, "kl545")) {
            g_weapon_srv = br_menu_create_rgba_texture(g_device,
                kWeaponIconImages[i].rgba, (UINT)kWeaponIconImages[i].width,
                (UINT)kWeaponIconImages[i].height);
            g_menu_context.assets.weapon_preview = (ImTextureID)(intptr_t)g_weapon_srv;
            g_menu_context.assets.weapon_preview_width = (unsigned)kWeaponIconImages[i].width;
            g_menu_context.assets.weapon_preview_height = (unsigned)kWeaponIconImages[i].height;
            break;
        }
    }
    create_preview_avatar();
}

static LRESULT CALLBACK preview_wndproc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (ImGui::GetCurrentContext()) {
        if (ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam))
            return TRUE;
    }
    switch (message) {
        case WM_NCHITTEST: {
            const LRESULT result = DefWindowProcW(hwnd, message, wparam, lparam);
            if (result != HTCLIENT) return result;
            POINT point = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            ScreenToClient(hwnd, &point);
            if (point.y >= 0 && point.y < (int)(14.0f * kUiScale)) return HTCAPTION;
            return HTCLIENT;
        }
        case WM_SIZE:
            if (g_swap && wparam != SIZE_MINIMIZED) {
                release_render_target();
                g_swap->ResizeBuffers(0, LOWORD(lparam), HIWORD(lparam),
                                      DXGI_FORMAT_UNKNOWN, 0);
                create_render_target();
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static void render_frame(void) {
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    // Draw the 760x470 logical UI into the 1.5x physical backbuffer. ImGui
    // rasterizes fonts at physical density (size * FramebufferScale), which
    // keeps text crisp instead of tiny and mushy.
    io.DisplaySize = ImVec2((float)kLogicalWidth, (float)kLogicalHeight);
    io.DisplayFramebufferScale = ImVec2(kUiScale, kUiScale);
    POINT cursor = {};
    if (GetForegroundWindow() == g_hwnd && GetCursorPos(&cursor) &&
        ScreenToClient(g_hwnd, &cursor)) {
        io.AddMousePosEvent((float)cursor.x / kUiScale, (float)cursor.y / kUiScale);
    } else {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }
    ImGui::NewFrame();
    g_menu_context.origin_x = 0.0f;
    g_menu_context.origin_y = 0.0f;
    br_ui_render(&g_config, g_menu_context);
    const bool escape_pressed = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    const bool escape_consumed = br_ui_escape_consumed();
    ImGui::Render();

    const float clear[4] = { 0.02f, 0.022f, 0.03f, 1.0f };
    g_context_d3d->OMSetRenderTargets(1, &g_rtv, NULL);
    g_context_d3d->ClearRenderTargetView(g_rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_swap->Present(1, 0);

    if (escape_pressed && !escape_consumed) PostQuitMessage(0);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDPIAware();
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    init_default_config();

    WNDCLASSEXW window_class = {};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = preview_wndproc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(NULL, IDC_ARROW);
    window_class.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    window_class.hIconSm = LoadIconW(NULL, IDI_APPLICATION);
    window_class.lpszClassName = L"BrasaMenuPreviewWindow";
    if (!RegisterClassExW(&window_class)) return 1;

    const int x = (GetSystemMetrics(SM_CXSCREEN) - kPhysicalWidth) / 2;
    const int y = (GetSystemMetrics(SM_CYSCREEN) - kPhysicalHeight) / 2;
    g_hwnd = CreateWindowExW(WS_EX_APPWINDOW, window_class.lpszClassName,
        L"Brasa Cheats - Prévia do Menu", WS_POPUP, x, y,
        kPhysicalWidth, kPhysicalHeight, NULL, NULL, instance, NULL);
    if (!g_hwnd) return 1;

    HRGN region = CreateRoundRectRgn(0, 0, kPhysicalWidth + 1, kPhysicalHeight + 1, 18, 18);
    SetWindowRgn(g_hwnd, region, TRUE);

    if (!create_device(g_hwnd)) {
        MessageBoxW(g_hwnd, L"Não foi possível inicializar o Direct3D 11.", L"Brasa Cheats",
                    MB_OK | MB_ICONERROR);
        return 1;
    }

    ShowWindow(g_hwnd, SW_SHOWNORMAL);
    UpdateWindow(g_hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.LogFilename = NULL;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    br_ui_load_fonts(io, g_menu_context.assets);

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2(0.0f, 0.0f);
    style.FramePadding = ImVec2(0.0f, 0.0f);
    style.ItemSpacing = ImVec2(0.0f, 0.0f);
    style.ScrollbarSize = 4.0f;
    style.ScrollbarRounding = 2.0f;
    style.WindowRounding = 10.0f;
    style.PopupRounding = 6.0f;
    style.Colors[ImGuiCol_Text] = ImVec4(0.83f, 0.84f, 0.86f, 1.0f);
    style.Colors[ImGuiCol_PopupBg] = ImVec4(0.043f, 0.047f, 0.059f, 1.0f);
    style.Colors[ImGuiCol_Border] = ImVec4(0.09f, 0.10f, 0.125f, 1.0f);

    if (!ImGui_ImplWin32_Init(g_hwnd) || !ImGui_ImplDX11_Init(g_device, g_context_d3d)) {
        MessageBoxW(g_hwnd, L"Não foi possível inicializar o ImGui.", L"Brasa Cheats",
                    MB_OK | MB_ICONERROR);
        return 1;
    }

    load_preview_assets();
    br_ui_set_account("Larpbase", "Premium", 23);
    int start_page = 0;
    if (const wchar_t* cmdline = GetCommandLineW()) {
        const wchar_t* arg = wcsstr(cmdline, L"--page=");
        if (arg) start_page = _wtoi(arg + 7);
    }
    g_menu_context.config_save = preview_config_save;
    g_menu_context.config_load = preview_config_load;
    g_menu_context.refresh_account = preview_refresh_account;
    g_menu_context.open_logs = preview_open_logs;
    g_menu_context.driver_state = preview_driver_state;
    g_menu_context.driver_build = preview_driver_build;
    g_menu_context.driver_expected_build = preview_driver_expected_build;
    g_menu_context.driver_rearm = preview_driver_rearm;
    g_menu_context.discord_connected = preview_discord_connected;
    br_ui_reset_state();
    br_ui_set_page(start_page);

    bool running = true;
    while (running) {
        MSG message = {};
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                running = false;
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (!running) break;
        render_frame();
    }

    if (g_logo_srv) g_logo_srv->Release();
    if (g_char_srv) g_char_srv->Release();
    if (g_silhouette_srv) g_silhouette_srv->Release();
    if (g_weapon_srv) g_weapon_srv->Release();
    if (g_avatar_srv) g_avatar_srv->Release();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    release_render_target();
    if (g_swap) g_swap->Release();
    if (g_context_d3d) g_context_d3d->Release();
    if (g_device) g_device->Release();
    CoUninitialize();
    return 0;
}
