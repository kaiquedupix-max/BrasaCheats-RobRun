#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <wincodec.h>
#include <objbase.h>
#include <winhttp.h>
#include <d3d11.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <algorithm>
#include <string>
#include <vector>

#include "app_resources.h"
#include "gpu.h"
#include "menu_bridge.h"
#include "menu_imgui.h"
#include "menu_resources.h"
#include "menu_ui.h"
#include "rr_discord_fb.h"
#include "rr_aimlog.h"
#include "rr_aimbot.h"
#include "rr_mem.h"
#include "rr_weapon_icons.h"

#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "winhttp.lib")

static HWND g_menu_hwnd;
static ID3D11Device* g_menu_device;
static ID3D11ShaderResourceView* g_logo_texture;
static ID3D11ShaderResourceView* g_character_texture;
static ID3D11ShaderResourceView* g_character_silhouette_texture;
static ID3D11ShaderResourceView* g_weapon_preview_texture;
static UINT g_logo_width, g_logo_height;
static UINT g_character_width, g_character_height;
static UINT g_character_silhouette_width, g_character_silhouette_height;
static UINT g_weapon_preview_width, g_weapon_preview_height;
static char g_account_name[128];
static char g_account_plan[64];
static char g_account_avatar_url[512];
static int g_account_days = -1;
static ID3D11ShaderResourceView* g_account_avatar_texture;
static UINT g_account_avatar_width, g_account_avatar_height;
static int g_menu_initialized;
static HWND g_previous_foreground;
static BR_MenuContext g_ui_context;
static volatile LONG g_pending_wheel;
static int g_raw_wheel_active;

static BR_Config g_br_inst;
static volatile LONG g_br_inited;

static void release_account_avatar(void)
{
    if (g_account_avatar_texture) {
        g_account_avatar_texture->Release();
        g_account_avatar_texture = NULL;
    }
    g_account_avatar_width = g_account_avatar_height = 0;
    g_ui_context.assets.account_avatar = 0;
    g_ui_context.assets.account_avatar_width = 0;
    g_ui_context.assets.account_avatar_height = 0;
}

static int download_account_avatar(std::vector<BYTE>& bytes)
{
    bytes.clear();
    if (!g_account_avatar_url[0]) return 0;

    wchar_t url[1024] = {};
    const int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        g_account_avatar_url, -1, url, (int)_countof(url));
    if (!chars || chars >= (int)_countof(url)) return 0;

    wchar_t host[256] = {};
    wchar_t path[1024] = {};
    wchar_t extra[512] = {};
    URL_COMPONENTS parts = {};
    parts.dwStructSize = sizeof(parts);
    parts.lpszHostName = host;
    parts.dwHostNameLength = (DWORD)_countof(host);
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = (DWORD)_countof(path);
    parts.lpszExtraInfo = extra;
    parts.dwExtraInfoLength = (DWORD)_countof(extra);
    if (!WinHttpCrackUrl(url, 0, 0, &parts) ||
        parts.nScheme != INTERNET_SCHEME_HTTPS ||
        !parts.dwHostNameLength ||
        parts.dwHostNameLength >= _countof(host))
        return 0;

    std::wstring request_path;
    if (parts.dwUrlPathLength)
        request_path.assign(path, parts.dwUrlPathLength);
    else
        request_path = L"/";
    if (parts.dwExtraInfoLength)
        request_path.append(extra, parts.dwExtraInfoLength);

    HINTERNET session = WinHttpOpen(L"BrasaOverlay/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return 0;
    WinHttpSetTimeouts(session, 3000, 3000, 3000, 3000);

    HINTERNET connection = WinHttpConnect(session, host, parts.nPort, 0);
    HINTERNET request = connection
        ? WinHttpOpenRequest(connection, L"GET", request_path.c_str(), NULL,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
            WINHTTP_FLAG_SECURE)
        : NULL;
    int ok = 0;
    if (request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS,
            0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, NULL)) {
        DWORD status = 0;
        DWORD status_size = sizeof(status);
        if (WinHttpQueryHeaders(request,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                WINHTTP_NO_HEADER_INDEX) && status == 200) {
            ok = 1;
            for (;;) {
                DWORD available = 0;
                if (!WinHttpQueryDataAvailable(request, &available)) {
                    ok = 0;
                    break;
                }
                if (!available) break;
                if (bytes.size() + available > 4u * 1024u * 1024u) {
                    ok = 0;
                    break;
                }
                const size_t offset = bytes.size();
                bytes.resize(offset + available);
                DWORD received = 0;
                if (!WinHttpReadData(request, bytes.data() + offset,
                        available, &received)) {
                    bytes.resize(offset);
                    ok = 0;
                    break;
                }
                bytes.resize(offset + received);
                if (!received) break;
            }
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    if (!ok || bytes.empty()) {
        bytes.clear();
        return 0;
    }
    return 1;
}

static int create_account_avatar_texture(const std::vector<BYTE>& bytes)
{
    if (!g_menu_device || bytes.empty()) return 0;
    const HRESULT init_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    const int com_owned = SUCCEEDED(init_hr);
    if (FAILED(init_hr) && init_hr != RPC_E_CHANGED_MODE) return 0;

    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!memory) {
        if (com_owned) CoUninitialize();
        return 0;
    }
    void* copy = GlobalLock(memory);
    if (!copy) {
        GlobalFree(memory);
        if (com_owned) CoUninitialize();
        return 0;
    }
    memcpy(copy, bytes.data(), bytes.size());
    GlobalUnlock(memory);

    IStream* stream = NULL;
    IWICImagingFactory* factory = NULL;
    IWICBitmapDecoder* decoder = NULL;
    IWICBitmapFrameDecode* frame = NULL;
    IWICFormatConverter* converter = NULL;
    ID3D11Texture2D* texture = NULL;
    ID3D11ShaderResourceView* view = NULL;
    UINT width = 0, height = 0;
    HRESULT hr = CreateStreamOnHGlobal(memory, TRUE, &stream);
    if (FAILED(hr)) {
        GlobalFree(memory);
        memory = NULL;
    }
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(CLSID_WICImagingFactory, NULL,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr))
        hr = factory->CreateDecoderFromStream(stream, NULL,
            WICDecodeMetadataCacheOnLoad, &decoder);
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
    if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&converter);
    if (SUCCEEDED(hr))
        hr = converter->Initialize(frame, GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);

    std::vector<BYTE> pixels;
    const uint64_t pixel_count = (uint64_t)width * height;
    if (SUCCEEDED(hr) && width && height &&
        pixel_count <= 16u * 1024u * 1024u) {
        pixels.resize((size_t)pixel_count * 4u);
        hr = converter->CopyPixels(NULL, width * 4u,
            (UINT)pixels.size(), pixels.data());
    } else if (SUCCEEDED(hr)) {
        hr = E_INVALIDARG;
    }
    if (SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data = {};
        data.pSysMem = pixels.data();
        data.SysMemPitch = width * 4u;
        hr = g_menu_device->CreateTexture2D(&desc, &data, &texture);
        if (SUCCEEDED(hr))
            hr = g_menu_device->CreateShaderResourceView(texture, NULL, &view);
    }

    if (texture) texture->Release();
    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (stream) stream->Release();
    if (com_owned) CoUninitialize();
    if (FAILED(hr) || !view) {
        if (view) view->Release();
        return 0;
    }
    release_account_avatar();
    g_account_avatar_texture = view;
    g_account_avatar_width = width;
    g_account_avatar_height = height;
    g_ui_context.assets.account_avatar = (ImTextureID)(intptr_t)view;
    g_ui_context.assets.account_avatar_width = width;
    g_ui_context.assets.account_avatar_height = height;
    return 1;
}

static char* next_account_line(char** cursor)
{
    if (!cursor || !*cursor) return NULL;
    char* line = *cursor;
    char* next = strchr(line, '\n');
    if (next) {
        *next = 0;
        *cursor = next + 1;
    } else {
        *cursor = NULL;
    }
    size_t length = strlen(line);
    while (length && (line[length - 1] == '\r' ||
           line[length - 1] == ' ' || line[length - 1] == '\t'))
        line[--length] = 0;
    while (*line == ' ' || *line == '\t') ++line;
    return line;
}

static void load_account_data(void)
{
    g_account_name[0] = 0;
    g_account_plan[0] = 0;
    g_account_avatar_url[0] = 0;
    g_account_days = -1;
    release_account_avatar();

    wchar_t temp[MAX_PATH] = {};
    wchar_t path[MAX_PATH] = {};
    const DWORD temp_length = GetTempPathW(_countof(temp), temp);
    if (!temp_length || temp_length >= _countof(temp) ||
        swprintf_s(path, _countof(path), L"%lsbrasa_user.dat", temp) < 0) {
        br_ui_set_account("", "", -1);
        return;
    }

    FILE* file = _wfopen(path, L"rb");
    if (!file) {
        br_ui_set_account("", "", -1);
        return;
    }
    char contents[1024] = {};
    const size_t bytes = fread(contents, 1, sizeof(contents) - 1, file);
    fclose(file);
    contents[bytes] = 0;

    char* cursor = contents;
    char* line = next_account_line(&cursor);
    if (line) strncpy_s(g_account_name, sizeof(g_account_name), line, _TRUNCATE);
    line = next_account_line(&cursor);
    if (line) strncpy_s(g_account_plan, sizeof(g_account_plan), line, _TRUNCATE);
    line = next_account_line(&cursor);
    if (line) {
        char* end = NULL;
        const long days = strtol(line, &end, 10);
        if (end != line && (*end == 0 || *end == '\r') &&
            days >= 0 && days <= 1000000)
            g_account_days = (int)days;
    }
    line = next_account_line(&cursor);
    if (line)
        strncpy_s(g_account_avatar_url, sizeof(g_account_avatar_url),
            line, _TRUNCATE);

    br_ui_set_account(g_account_name, g_account_plan, g_account_days);

    std::vector<BYTE> avatar_bytes;
    if (download_account_avatar(avatar_bytes))
        create_account_avatar_texture(avatar_bytes);
}

typedef struct MENU_GAME_SEARCH {
    DWORD pid;
    HWND window;
    long area;
} MENU_GAME_SEARCH;

static BOOL CALLBACK find_game_window_for_focus(HWND window, LPARAM param)
{
    MENU_GAME_SEARCH* search = reinterpret_cast<MENU_GAME_SEARCH*>(param);
    DWORD pid = 0;
    RECT rect;
    GetWindowThreadProcessId(window, &pid);
    if (pid != search->pid || !IsWindowVisible(window) || IsIconic(window) ||
        GetWindow(window, GW_OWNER) || !GetClientRect(window, &rect))
        return TRUE;
    const long width = rect.right - rect.left;
    const long height = rect.bottom - rect.top;
    if (width > 100 && height > 100 && width * height > search->area) {
        search->area = width * height;
        search->window = window;
    }
    return TRUE;
}

BR_Config* br_get(void)
{
    if (InterlockedCompareExchange(&g_br_inited, 1, 0) == 0) {
        ZeroMemory(&g_br_inst, sizeof(g_br_inst));
        g_br_inst.magic = BR_MAGIC;
        g_br_inst.version = BR_VERSION;
#define BR_DEFAULT(field, initial, minimum, maximum) g_br_inst.field = initial;
        BR_SETTINGS(BR_DEFAULT)
#undef BR_DEFAULT
        g_br_inst.menu_open = 0;
        static const unsigned char palette[BR_COLOR_COUNT][3] = {
            {86,168,255}, {255,86,86}, {120,255,140}, {86,255,246},
            {158,158,158}, {255,255,255}, {255,255,255}, {255,255,255},
            {255,255,255}, {27,91,151}, {255,190,92}, {120,255,140},
            {255,176,66}, {139,92,246}, {220,220,220},
        };
        for (int i = 0; i < BR_COLOR_COUNT; ++i)
            memcpy(g_br_inst.color[i].rgb, palette[i], 3);
    }
    return &g_br_inst;
}

int br_start_menu(void)
{
    return 0;
}

void br_stop_menu(void)
{
    br_menu_shutdown();
}

void br_set_menu_visible(int visible)
{
    BR_Config* config = br_get();
    const int opening = visible != 0;
    const int was_open = config->menu_open;
    if (opening && !was_open) {
        HWND foreground = GetForegroundWindow();
        if (foreground && foreground != g_menu_hwnd)
            g_previous_foreground = foreground;
    }
    config->menu_open = opening;
    if (!opening) InterlockedExchange(&g_pending_wheel, 0);
    gpu_set_menu_interactive(config->menu_open);
    if (g_menu_hwnd) InvalidateRect(g_menu_hwnd, NULL, FALSE);
    if (!opening && was_open) {
        HWND restore = g_previous_foreground;
        DWORD restore_pid = 0;
        if (restore && IsWindow(restore))
            GetWindowThreadProcessId(restore, &restore_pid);
        if ((!restore || !IsWindow(restore) ||
             (g_rr_pid && restore_pid != g_rr_pid)) && g_rr_pid) {
            MENU_GAME_SEARCH search = { g_rr_pid, NULL, 0 };
            EnumWindows(find_game_window_for_focus, (LPARAM)&search);
            if (search.window) restore = search.window;
        }
        if (restore && IsWindow(restore) && restore != g_menu_hwnd)
            SetForegroundWindow(restore);
        g_previous_foreground = NULL;
    }
}

void br_request_toggle(void)
{
    br_set_menu_visible(!br_get()->menu_open);
}

static int ui_config_save(void)
{
    return br_config_save();
}

static int ui_config_load(void)
{
    return br_config_load();
}

static void ui_refresh_account(void)
{
    load_account_data();
}

static void ui_open_logs(void)
{
    const wchar_t* log_path = aimlog_path_w();
    if (!log_path) return;
    wchar_t dir[MAX_PATH];
    wcscpy_s(dir, MAX_PATH, log_path);
    wchar_t* last_sep = wcsrchr(dir, L'\\');
    if (last_sep) *last_sep = L'\0';
    ShellExecuteW(NULL, L"open", dir, NULL, NULL, SW_SHOWNORMAL);
}

static const char* ui_driver_state(void)
{
    return rr_drv_inject_state_name();
}

static unsigned ui_driver_build(void)
{
    return rr_drv_build();
}

static unsigned ui_driver_expected_build(void)
{
    return rr_drv_expected_build();
}

static void ui_driver_rearm(void)
{
    rr_drv_reopen();
}

static bool ui_discord_connected(void)
{
    return rr_discord_fb_connected() != 0;
}

int br_menu_initialize(HWND hwnd, void* d3d_device, void* d3d_context)
{
    if (g_menu_initialized) return 1;
    g_menu_hwnd = hwnd;
    g_menu_device = static_cast<ID3D11Device*>(d3d_device);
    ID3D11DeviceContext* context =
        static_cast<ID3D11DeviceContext*>(d3d_context);
    if (!g_menu_hwnd || !g_menu_device || !context) return 0;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.LogFilename = NULL;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    br_ui_load_fonts(io, g_ui_context.assets);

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

    load_account_data();

    if (!ImGui_ImplWin32_Init(g_menu_hwnd)) {
        ImGui::DestroyContext();
        g_menu_hwnd = NULL;
        g_menu_device = NULL;
        return 0;
    }
    if (!ImGui_ImplDX11_Init(g_menu_device, context)) {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g_menu_hwnd = NULL;
        g_menu_device = NULL;
        return 0;
    }

    g_logo_texture = br_menu_load_resource_texture(g_menu_device, IDR_BRASA_LOGO, 0,
        &g_logo_width, &g_logo_height);
    g_ui_context.assets.logo = (ImTextureID)(intptr_t)g_logo_texture;
    g_ui_context.assets.logo_width = g_logo_width;
    g_ui_context.assets.logo_height = g_logo_height;

    g_character_texture = br_menu_load_resource_texture(g_menu_device, IDR_CHAR_IMAGE, 1,
        &g_character_width, &g_character_height);
    g_ui_context.assets.character = (ImTextureID)(intptr_t)g_character_texture;
    g_ui_context.assets.character_width = g_character_width;
    g_ui_context.assets.character_height = g_character_height;

    g_character_silhouette_texture = br_menu_load_resource_silhouette(
        g_menu_device, IDR_CHAR_IMAGE, 1,
        &g_character_silhouette_width, &g_character_silhouette_height);
    g_ui_context.assets.character_silhouette =
        (ImTextureID)(intptr_t)g_character_silhouette_texture;
    g_ui_context.assets.character_silhouette_width = g_character_silhouette_width;
    g_ui_context.assets.character_silhouette_height = g_character_silhouette_height;

    {
        const int icon = rr_weapon_icon_find("KL-545");
        const unsigned char* pixels = NULL;
        int width = 0, height = 0;
        if (rr_weapon_icon_pixels(icon, &pixels, &width, &height) &&
            width > 0 && height > 0) {
            g_weapon_preview_texture = br_menu_create_rgba_texture(g_menu_device,
                pixels, (UINT)width, (UINT)height);
            if (g_weapon_preview_texture) {
                g_weapon_preview_width = (UINT)width;
                g_weapon_preview_height = (UINT)height;
            }
        }
        g_ui_context.assets.weapon_preview =
            (ImTextureID)(intptr_t)g_weapon_preview_texture;
        g_ui_context.assets.weapon_preview_width = g_weapon_preview_width;
        g_ui_context.assets.weapon_preview_height = g_weapon_preview_height;
    }

    g_ui_context.config_save = ui_config_save;
    g_ui_context.config_load = ui_config_load;
    g_ui_context.refresh_account = ui_refresh_account;
    g_ui_context.open_logs = ui_open_logs;
    g_ui_context.driver_state = ui_driver_state;
    g_ui_context.driver_build = ui_driver_build;
    g_ui_context.driver_expected_build = ui_driver_expected_build;
    g_ui_context.driver_rearm = ui_driver_rearm;
    g_ui_context.discord_connected = ui_discord_connected;
    g_ui_context.origin_x = 24.0f;
    g_ui_context.origin_y = 24.0f;
    br_ui_reset_state();
    g_menu_initialized = 1;
    return 1;
}

void br_menu_set_raw_wheel(int active)
{
    g_raw_wheel_active = active != 0;
}

void br_menu_wheel_input(int wheel_delta)
{
    /* Called from the window thread (WM_INPUT). The render thread drains this
     * accumulator in update_menu_mouse_input for the next ImGui frame, so the
     * ImGui input queue is only ever touched by its rendering thread. */
    if (!g_menu_initialized || !br_get()->menu_open || wheel_delta == 0) {
        InterlockedExchange(&g_pending_wheel, 0);
        return;
    }
    InterlockedExchangeAdd(&g_pending_wheel, (LONG)wheel_delta);
}

LRESULT br_menu_wndproc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (!g_menu_initialized || !br_get()->menu_open) return 0;
    // Raw input is the single wheel source while active so a focused window
    // cannot deliver the same notch twice (WM_MOUSEWHEEL + WM_INPUT).
    if (g_raw_wheel_active &&
        (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL))
        return 1;
    return ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam);
}

static void update_menu_mouse_input(float ui_scale)
{
    if (!g_menu_initialized || !br_get()->menu_open || !g_menu_hwnd) return;
    if (ui_scale <= 0.0f) ui_scale = 1.0f;
    ImGuiIO& io = ImGui::GetIO();
    const LONG wheel = InterlockedExchange(&g_pending_wheel, 0);
    if (wheel)
        io.AddMouseWheelEvent(0.0f, (float)wheel / (float)WHEEL_DELTA);
    POINT cursor = {};
    if (!GetCursorPos(&cursor) || !ScreenToClient(g_menu_hwnd, &cursor)) return;
    io.AddMousePosEvent((float)cursor.x / ui_scale, (float)cursor.y / ui_scale);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left,
        (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
    io.AddMouseButtonEvent(ImGuiMouseButton_Right,
        (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
}

static int menu_settings_changed(const BR_Config* before,
                                 const BR_Config* after)
{
#define BR_CHANGED(field, initial, minimum, maximum) \
    if (before->field != after->field) return 1;
    BR_SETTINGS(BR_CHANGED)
#undef BR_CHANGED
    return memcmp(before->color, after->color, sizeof(before->color)) != 0;
}

void br_menu_render(void)
{
    if (!g_menu_initialized || !br_get()->menu_open) return;
    BR_Config* config = br_get();
    BR_Config before = *config;
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    // Render the 760x470 logical UI at a higher physical density so fonts are
    // rasterized crisp and the panel stays readable on 1080p+ displays.
    const float physical_w = io.DisplaySize.x;
    const float physical_h = io.DisplaySize.y;
    float ui_scale = 1.0f;
    if (physical_h >= 1800.0f) ui_scale = 2.0f;
    else if (physical_h >= 1000.0f) ui_scale = 1.5f;
    const float logical_w = physical_w / ui_scale;
    const float logical_h = physical_h / ui_scale;
    io.DisplaySize = ImVec2(logical_w, logical_h);
    io.DisplayFramebufferScale = ImVec2(ui_scale, ui_scale);
    update_menu_mouse_input(ui_scale);
    float origin_x = 24.0f;
    float origin_y = 24.0f;
    if (logical_w > 760.0f + 48.0f && logical_h > 470.0f + 48.0f) {
        origin_x = floorf((logical_w - 760.0f) * 0.5f);
        origin_y = floorf((logical_h - 470.0f) * 0.5f);
    }
    g_ui_context.origin_x = origin_x;
    g_ui_context.origin_y = origin_y;
    ImGui::NewFrame();
    br_ui_render(config, g_ui_context);
    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    if (menu_settings_changed(&before, config)) br_config_save();
}

void br_menu_shutdown(void)
{
    if (!g_menu_initialized) return;
    release_account_avatar();
    if (g_weapon_preview_texture) {
        g_weapon_preview_texture->Release();
        g_weapon_preview_texture = NULL;
    }
    if (g_character_silhouette_texture) {
        g_character_silhouette_texture->Release();
        g_character_silhouette_texture = NULL;
    }
    if (g_character_texture) {
        g_character_texture->Release();
        g_character_texture = NULL;
    }
    if (g_logo_texture) {
        g_logo_texture->Release();
        g_logo_texture = NULL;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    g_ui_context.assets = BR_MenuAssets{};
    br_ui_reset_state();
    g_menu_hwnd = NULL;
    g_menu_device = NULL;
    g_menu_initialized = 0;
}
