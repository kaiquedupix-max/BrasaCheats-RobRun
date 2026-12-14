#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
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
#include "rr_aim.h"
#include "rr_discord_fb.h"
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
static ID3D11ShaderResourceView* g_weapon_preview_texture;
static UINT g_logo_width, g_logo_height;
static UINT g_character_width, g_character_height;
static UINT g_weapon_preview_width, g_weapon_preview_height;
static ImFont* g_esp_preview_fonts[5];
static char g_account_name[128];
static char g_account_plan[64];
static char g_account_avatar_url[512];
static int g_account_days = -1;
static ID3D11ShaderResourceView* g_account_avatar_texture;
static UINT g_account_avatar_width, g_account_avatar_height;
static char g_config_notice[128];
static int g_config_notice_ok;
static int g_menu_initialized;
static HWND g_previous_foreground;

static BR_Config g_br_inst;
static volatile LONG g_br_inited;

static void release_account_avatar(void)
{
    if (g_account_avatar_texture) {
        g_account_avatar_texture->Release();
        g_account_avatar_texture = NULL;
    }
    g_account_avatar_width = g_account_avatar_height = 0;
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
        swprintf_s(path, _countof(path), L"%lsbrasa_user.dat", temp) < 0)
        return;

    FILE* file = _wfopen(path, L"rb");
    if (!file) return;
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

    std::vector<BYTE> avatar_bytes;
    if (download_account_avatar(avatar_bytes))
        create_account_avatar_texture(avatar_bytes);
}

static void load_esp_preview_fonts(ImGuiIO& io)
{
    char executable[MAX_PATH] = {};
    if (!GetModuleFileNameA(NULL, executable, sizeof(executable))) return;
    char* slash = strrchr(executable, '\\');
    if (slash) *(slash + 1) = 0;

    static const char* const file_names[5] = {
        "TTNormsTrlCnd-Medium.otf",
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "C:\\Windows\\Fonts\\arial.ttf",
        "C:\\Windows\\Fonts\\tahoma.ttf",
        "C:\\Windows\\Fonts\\consola.ttf"
    };
    for (int i = 0; i < 5; ++i) {
        char path[MAX_PATH * 2] = {};
        if (i == 0)
            snprintf(path, sizeof(path), "%s%s", executable, file_names[i]);
        else
            snprintf(path, sizeof(path), "%s", file_names[i]);
        const DWORD attributes = GetFileAttributesA(path);
        if (attributes == INVALID_FILE_ATTRIBUTES ||
            (attributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        ImFontConfig font_config = {};
        font_config.Flags |= ImFontFlags_NoLoadError;
        g_esp_preview_fonts[i] =
            io.Fonts->AddFontFromFileTTF(path, 16.0f, &font_config);
    }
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

static int load_resource_texture(UINT resource_id, ID3D11ShaderResourceView** out,
                                 UINT* out_width, UINT* out_height,
                                 int remove_white_background)
{
    if (!g_menu_device || !out || !out_width || !out_height) return 0;
    *out = NULL;
    *out_width = *out_height = 0;
    const HRESULT init_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    const int com_owned = SUCCEEDED(init_hr);
    if (FAILED(init_hr) && init_hr != RPC_E_CHANGED_MODE) return 0;

    HMODULE module = GetModuleHandleW(NULL);
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(resource_id),
                                   MAKEINTRESOURCEW(10));
    HGLOBAL loaded = resource ? LoadResource(module, resource) : NULL;
    const DWORD bytes = resource ? SizeofResource(module, resource) : 0;
    const void* source = loaded ? LockResource(loaded) : NULL;
    if (!source || !bytes) {
        if (com_owned) CoUninitialize();
        return 0;
    }

    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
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
    memcpy(copy, source, bytes);
    GlobalUnlock(memory);

    IStream* stream = NULL;
    IWICImagingFactory* factory = NULL;
    IWICBitmapDecoder* decoder = NULL;
    IWICBitmapFrameDecode* frame = NULL;
    IWICFormatConverter* converter = NULL;
    ID3D11Texture2D* texture = NULL;
    HRESULT hr = CreateStreamOnHGlobal(memory, TRUE, &stream);
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(CLSID_WICImagingFactory, NULL,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr))
        hr = factory->CreateDecoderFromStream(stream, NULL,
            WICDecodeMetadataCacheOnLoad, &decoder);
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
    if (SUCCEEDED(hr)) hr = frame->GetSize(out_width, out_height);
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&converter);
    if (SUCCEEDED(hr))
        hr = converter->Initialize(frame, GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);

    std::vector<BYTE> pixels;
    const uint64_t pixel_count = (uint64_t)*out_width * *out_height;
    if (SUCCEEDED(hr) && *out_width && *out_height &&
        pixel_count <= 16u * 1024u * 1024u) {
        pixels.resize((size_t)pixel_count * 4u);
        hr = converter->CopyPixels(NULL, *out_width * 4u,
            (UINT)pixels.size(), pixels.data());
    } else if (SUCCEEDED(hr)) {
        hr = E_INVALIDARG;
    }
    if (SUCCEEDED(hr) && remove_white_background) {
        for (size_t i = 0; i < pixels.size(); i += 4) {
            const BYTE r = pixels[i], g = pixels[i + 1], b = pixels[i + 2];
            if (r > 230 && g > 230 && b > 230) {
                pixels[i + 3] = 0;
            } else if (r > 200 && g > 200 && b > 200) {
                const BYTE alpha = (BYTE)(((255 - (r + g + b) / 3) * 255) / 55);
                if (alpha < pixels[i + 3]) pixels[i + 3] = alpha;
            }
        }
    }
    if (SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = *out_width;
        desc.Height = *out_height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data = {};
        data.pSysMem = pixels.data();
        data.SysMemPitch = *out_width * 4u;
        hr = g_menu_device->CreateTexture2D(&desc, &data, &texture);
        if (SUCCEEDED(hr))
            hr = g_menu_device->CreateShaderResourceView(texture, NULL, out);
    }

    if (texture) texture->Release();
    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (stream) stream->Release();
    if (com_owned) CoUninitialize();
    if (FAILED(hr)) {
        *out_width = *out_height = 0;
        return 0;
    }
    return 1;
}

static int create_rgba_texture(const unsigned char* rgba, UINT width, UINT height,
                               ID3D11ShaderResourceView** out)
{
    if (!g_menu_device || !rgba || !width || !height || !out) return 0;
    *out = NULL;
    ID3D11Texture2D* texture = NULL;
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
    data.pSysMem = rgba;
    data.SysMemPitch = width * 4u;
    HRESULT hr = g_menu_device->CreateTexture2D(&desc, &data, &texture);
    if (SUCCEEDED(hr))
        hr = g_menu_device->CreateShaderResourceView(texture, NULL, out);
    if (texture) texture->Release();
    return SUCCEEDED(hr) && *out != NULL;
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
    load_esp_preview_fonts(io);
    load_account_data();

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 10.0f;
    style.ChildRounding = 8.0f;
    style.FrameRounding = 5.0f;
    style.PopupRounding = 7.0f;
    style.ScrollbarRounding = 5.0f;
    style.GrabRounding = 5.0f;
    style.WindowPadding = ImVec2(13, 11);
    style.FramePadding = ImVec2(8, 5);
    style.ItemSpacing = ImVec2(8, 6);
    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text] = ImVec4(0.94f,0.93f,0.92f,1.00f);
    colors[ImGuiCol_TextDisabled] = ImVec4(0.55f,0.53f,0.54f,1.00f);
    colors[ImGuiCol_WindowBg] = ImVec4(0.055f,0.055f,0.065f,0.99f);
    colors[ImGuiCol_ChildBg] = ImVec4(0.085f,0.085f,0.10f,1.00f);
    colors[ImGuiCol_PopupBg] = ImVec4(0.09f,0.085f,0.095f,1.00f);
    colors[ImGuiCol_Border] = ImVec4(0.78f,0.06f,0.12f,0.92f);
    colors[ImGuiCol_FrameBg] = ImVec4(0.14f,0.14f,0.16f,1.00f);
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.25f,0.10f,0.12f,1.00f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.34f,0.08f,0.12f,1.00f);
    colors[ImGuiCol_CheckMark] = ImVec4(1.00f,0.10f,0.18f,1.00f);
    colors[ImGuiCol_SliderGrab] = ImVec4(0.83f,0.08f,0.15f,1.00f);
    colors[ImGuiCol_SliderGrabActive] = ImVec4(1.00f,0.16f,0.23f,1.00f);
    colors[ImGuiCol_Button] = ImVec4(0.18f,0.17f,0.19f,1.00f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(0.38f,0.07f,0.12f,1.00f);
    colors[ImGuiCol_ButtonActive] = ImVec4(0.65f,0.04f,0.10f,1.00f);
    colors[ImGuiCol_Header] = ImVec4(0.32f,0.06f,0.10f,0.72f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(0.48f,0.07f,0.12f,0.90f);
    colors[ImGuiCol_HeaderActive] = ImVec4(0.68f,0.04f,0.11f,0.95f);
    colors[ImGuiCol_Tab] = ImVec4(0.13f,0.13f,0.15f,1.00f);
    colors[ImGuiCol_TabHovered] = ImVec4(0.43f,0.06f,0.11f,1.00f);
    colors[ImGuiCol_TabSelected] = ImVec4(0.30f,0.055f,0.085f,1.00f);
    colors[ImGuiCol_TabSelectedOverline] = ImVec4(0.95f,0.06f,0.14f,1.00f);
    colors[ImGuiCol_TitleBg] = ImVec4(0.075f,0.075f,0.085f,1.00f);
    colors[ImGuiCol_TitleBgActive] = ImVec4(0.11f,0.085f,0.095f,1.00f);
    colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.075f,0.075f,0.085f,0.85f);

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
    load_resource_texture(IDR_BRASA_LOGO, &g_logo_texture,
                          &g_logo_width, &g_logo_height, 0);
    load_resource_texture(IDR_CHAR_IMAGE, &g_character_texture,
                          &g_character_width, &g_character_height, 1);
    {
        const int icon = rr_weapon_icon_find("KL-545");
        const unsigned char* pixels = NULL;
        int width = 0, height = 0;
        if (rr_weapon_icon_pixels(icon, &pixels, &width, &height) &&
            create_rgba_texture(pixels, (UINT)width, (UINT)height,
                                &g_weapon_preview_texture)) {
            g_weapon_preview_width = (UINT)width;
            g_weapon_preview_height = (UINT)height;
        }
    }
    g_menu_initialized = 1;
    return 1;
}

LRESULT br_menu_wndproc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (!g_menu_initialized || !br_get()->menu_open) return 0;
    return ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam);
}

static bool checkbox_config(const char* label, int* value)
{
    bool checked = *value != 0;
    if (!ImGui::Checkbox(label, &checked)) return false;
    *value = checked ? 1 : 0;
    return true;
}

static bool slider_meters(const char* label, int* stored, int minimum, int maximum)
{
    int meters = *stored > 0 ? *stored / 100 : 0;
    const char* format = meters == 0 ? "Sem limite" : "%d m";
    if (!ImGui::SliderInt(label, &meters, minimum, maximum, format)) return false;
    *stored = meters * 100;
    return true;
}

static bool color_control(const char* label, BR_Config* config, int slot)
{
    float rgb[3] = {
        config->color[slot].rgb[0] / 255.0f,
        config->color[slot].rgb[1] / 255.0f,
        config->color[slot].rgb[2] / 255.0f
    };
    if (!ImGui::ColorEdit3(label, rgb, ImGuiColorEditFlags_NoInputs)) return false;
    for (int i = 0; i < 3; ++i) {
        const float clamped = rgb[i] < 0.0f ? 0.0f : rgb[i] > 1.0f ? 1.0f : rgb[i];
        config->color[slot].rgb[i] = (unsigned char)(clamped * 255.0f + 0.5f);
    }
    return true;
}

static ImFont* esp_preview_font(const BR_Config* config)
{
    const int index = config->esp_font_family >= 0 &&
        config->esp_font_family < 5 ? config->esp_font_family : 0;
    if (g_esp_preview_fonts[index]) return g_esp_preview_fonts[index];
    return ImGui::GetFont();
}

static ImVec2 esp_preview_text_size(ImFont* font, float px, const char* text)
{
    if (!font) return ImGui::CalcTextSize(text);
    return font->CalcTextSizeA(px, 4096.0f, 0.0f, text);
}

static void draw_header(BR_Config* config)
{
    if (g_logo_texture && g_logo_height) {
        const float h = 45.0f;
        const float w = h * (float)g_logo_width / (float)g_logo_height;
        ImGui::Image((ImTextureID)(intptr_t)g_logo_texture, ImVec2(w, h));
        ImGui::SameLine(0, 12.0f);
    }
    ImGui::BeginGroup();
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f), "BRASA CHEATS");
    ImGui::TextDisabled("ROB RUN  /  EXTERNO");
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 235.0f);
    ImGui::TextColored(ImVec4(0.43f,0.30f,0.30f,1.0f), "ENTRADA RELATIVA");
    ImGui::Separator();
    ImGui::TextDisabled("PERSONAGENS: %d    FPS DO OVERLAY: %d    PID: %d    DISCORD: %s",
        config->telem_targets, config->telem_overlay_fps, config->telem_game_pid,
        rr_discord_fb_connected() ? "CONECTADO" : "AGUARDANDO");
}

static void draw_esp_tab(BR_Config* config)
{
    const float split = 365.0f;
    ImGui::BeginChild("##EspOptions", ImVec2(split, 0), ImGuiChildFlags_Borders);
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f), "ELEMENTOS NA TELA");
    ImGui::Separator();
    checkbox_config("Ativar ESP", &config->enabled);
    checkbox_config("Caixas", &config->show_box);
    checkbox_config("Esqueleto", &config->show_skeleton);
    checkbox_config("Nomes e etiquetas de função", &config->show_name);
    checkbox_config("Ícone da arma", &config->show_weapon);
    ImGui::SliderInt("Tamanho do ícone da arma",
        &config->esp_weapon_icon_size, 8, 48, "%d px");
    checkbox_config("Distância", &config->show_distance);
    checkbox_config("Colete", &config->show_armor);
    checkbox_config("Marcador de cabeça", &config->show_head);
    checkbox_config("Exibir meu personagem", &config->show_self);
    checkbox_config("Silhueta do personagem", &config->cham_on);
    checkbox_config("Contorno de veículos", &config->vehicle_chams);
    ImGui::Separator();
    ImGui::TextDisabled("FILTROS");
    bool hide_same_clan_esp = config->show_clan == 0;
    if (ImGui::Checkbox("Hide same-clan players from ESP",
        &hide_same_clan_esp))
        config->show_clan = hide_same_clan_esp ? 0 : 1;
    checkbox_config("Hide party members from ESP", &config->esp_ignore_party);
    ImGui::TextDisabled(
        "Party filtering uses verified party membership, independently of clan tags.");
    checkbox_config("Incluir policiais", &config->show_police);
    slider_meters("Alcance máximo", &config->max_distance, 0, 10000);
    slider_meters("Alcance do esqueleto", &config->skel_distance, 0, 10000);
    ImGui::SliderInt("Espessura das linhas", &config->line_w, 1, 4, "%d px");
    ImGui::Separator();
    ImGui::TextDisabled("TIPOGRAFIA E DIMENSÕES");
    static const char* const esp_fonts[] = {
        "TT Norms", "Segoe UI", "Arial", "Tahoma", "Consolas"
    };
    ImGui::Combo("Fonte do ESP", &config->esp_font_family, esp_fonts,
        (int)(sizeof(esp_fonts) / sizeof(esp_fonts[0])));
    ImGui::SliderInt("Escala geral do texto",
        &config->esp_font_scale, 75, 150, "%d%%");
    ImGui::SliderInt("Tamanho dos nomes",
        &config->esp_name_size, 6, 30, "%d px");
    ImGui::SliderInt("Tamanho das etiquetas",
        &config->esp_badge_size, 6, 24, "%d px");
    ImGui::SliderInt("Tamanho dos detalhes",
        &config->esp_info_size, 6, 24, "%d px");
    ImGui::EndChild();

    ImGui::SameLine(0, 12.0f);
    ImGui::BeginChild("##EspPreview", ImVec2(0, 0), ImGuiChildFlags_Borders);
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f), "PRÉVIA DO ESP");
    ImGui::TextDisabled("Amostra atualizada conforme as opções");
    ImGui::Separator();
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const float aspect = g_character_texture && g_character_height
        ? (float)g_character_width / (float)g_character_height : 0.575f;
    const float preview_scale = (float)config->esp_font_scale / 100.0f;
    const float name_px = (float)config->esp_name_size * preview_scale;
    const float badge_px = (float)config->esp_badge_size * preview_scale;
    const float info_px = (float)config->esp_info_size * preview_scale;
    ImFont* preview_font = esp_preview_font(config);
    const float footer_h = (config->show_distance ? info_px + 8.0f : 0.0f) +
        (config->show_weapon && g_weapon_preview_texture
            ? (float)config->esp_weapon_icon_size + 8.0f : 0.0f);
    float image_h = std::max(140.0f,
        std::min(320.0f, available.y - footer_h - 28.0f));
    float image_w = image_h * aspect;
    if (image_w > available.x - 16.0f) {
        image_w = std::max(100.0f, available.x - 16.0f);
        image_h = image_w / aspect;
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 min(origin.x + (available.x - image_w) * 0.5f, origin.y + 6.0f);
    const ImVec2 max(min.x + image_w, min.y + image_h);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (g_character_texture) {
        const bool active = config->enabled != 0;
        draw->AddImage((ImTextureID)(intptr_t)g_character_texture, min, max,
            ImVec2(0, 0), ImVec2(1, 1),
            active ? IM_COL32(255,255,255,240) : IM_COL32(125,125,130,95));
        if (active) {
            const ImU32 accent = IM_COL32(config->color[0].rgb[0],
                config->color[0].rgb[1], config->color[0].rgb[2], 235);
            const ImU32 label = IM_COL32(config->color[6].rgb[0],
                config->color[6].rgb[1], config->color[6].rgb[2], 245);
            const float left = min.x + image_w * 0.19f;
            const float right = min.x + image_w * 0.81f;
            const float top = min.y + image_h * 0.02f;
            const float bottom = min.y + image_h * 0.98f;
            auto point = [&](float x, float y) {
                return ImVec2(min.x + image_w * x, min.y + image_h * y);
            };
            if (config->show_box)
                draw->AddRect(ImVec2(left, top), ImVec2(right, bottom),
                    accent, 0.0f, 0, (float)std::max(1, config->line_w));
            if (config->show_skeleton) {
                static const float segments[][4] = {
                    { .50f,.10f, .50f,.19f }, { .50f,.19f, .50f,.29f },
                    { .50f,.29f, .50f,.40f }, { .50f,.40f, .50f,.51f },
                    { .36f,.22f, .50f,.29f }, { .64f,.22f, .50f,.29f },
                    { .36f,.22f, .29f,.38f }, { .29f,.38f, .25f,.53f },
                    { .64f,.22f, .71f,.38f }, { .71f,.38f, .75f,.53f },
                    { .40f,.52f, .38f,.69f }, { .38f,.69f, .36f,.91f },
                    { .36f,.91f, .31f,.96f }, { .60f,.52f, .61f,.69f },
                    { .61f,.69f, .63f,.91f }, { .63f,.91f, .67f,.96f }
                };
                const float thickness = (float)std::max(1, config->line_w);
                for (const auto& segment : segments)
                    draw->AddLine(point(segment[0], segment[1]),
                        point(segment[2], segment[3]), accent, thickness);
            }
            if (config->show_head)
                draw->AddCircleFilled(point(.50f, .10f),
                    std::max(3.0f, image_h * .012f), accent, 16);
            if (config->show_name) {
                const char* name = "NOME DO JOGADOR";
                const ImVec2 name_size =
                    esp_preview_text_size(preview_font, name_px, name);
                draw->AddText(preview_font, name_px,
                    ImVec2(min.x + (image_w - name_size.x) * .5f,
                        min.y - name_px - 3.0f), label, name);
                const char* role = "POLICIAL";
                const ImVec2 role_size =
                    esp_preview_text_size(preview_font, badge_px, role);
                const ImVec2 badge_min(min.x + (image_w - role_size.x - 14.0f) * .5f, top);
                const ImVec2 badge_max(badge_min.x + role_size.x + 14.0f,
                    top + badge_px + 6.0f);
                draw->AddRectFilled(badge_min, badge_max,
                    IM_COL32(25, 48, 74, 225), badge_px * 0.45f);
                draw->AddRect(badge_min, badge_max,
                    IM_COL32(25, 48, 74, 245), badge_px * 0.45f, 0, 1.0f);
                draw->AddText(preview_font, badge_px,
                    ImVec2(badge_min.x + 7.0f, badge_min.y + 3.0f),
                    IM_COL32(232,242,255,255), role);
            }
            if (config->show_armor) {
                const char* armor_label = "COLETE";
                const ImVec2 armor_size =
                    esp_preview_text_size(preview_font, badge_px, armor_label);
                const ImVec2 badge_min(right + 5.0f, top + 1.0f);
                const ImVec2 badge_max(badge_min.x + armor_size.x + 12.0f,
                    badge_min.y + badge_px + 6.0f);
                const float badge_rounding = badge_px * 0.45f;
                const ImU32 armor_bg = IM_COL32(config->color[9].rgb[0],
                    config->color[9].rgb[1], config->color[9].rgb[2], 225);
                draw->AddRectFilled(badge_min, badge_max,
                    armor_bg, badge_rounding);
                draw->AddRect(badge_min, badge_max,
                    IM_COL32(config->color[9].rgb[0], config->color[9].rgb[1],
                        config->color[9].rgb[2], 245),
                    badge_rounding, 0, 1.0f);
                draw->AddText(preview_font, badge_px,
                    ImVec2(badge_min.x + 6.0f, badge_min.y + 3.0f),
                    IM_COL32(250,248,248,255), armor_label);
            }
            float footer_y = max.y + 4.0f;
            if (config->show_distance) {
                const char* distance = "25 m";
                const ImVec2 size =
                    esp_preview_text_size(preview_font, info_px, distance);
                draw->AddText(preview_font, info_px,
                    ImVec2(min.x + (image_w - size.x) * .5f,
                    footer_y), IM_COL32(config->color[8].rgb[0],
                    config->color[8].rgb[1], config->color[8].rgb[2], 245),
                    distance);
                footer_y += info_px + 6.0f;
            }
            if (config->show_weapon && g_weapon_preview_texture &&
                g_weapon_preview_height) {
                const float icon_h = (float)config->esp_weapon_icon_size;
                float icon_w = icon_h * (float)g_weapon_preview_width /
                    (float)g_weapon_preview_height;
                icon_w = std::min(icon_w, available.x - 20.0f);
                const ImVec2 icon_min(min.x + (image_w - icon_w) * .5f,
                    footer_y);
                draw->AddImage((ImTextureID)(intptr_t)g_weapon_preview_texture,
                    icon_min, ImVec2(icon_min.x + icon_w, icon_min.y + icon_h));
            }
        } else {
            draw->AddText(ImVec2(min.x + 4.0f, min.y + 4.0f),
                IM_COL32(220,220,225,230), "ESP DESATIVADO");
        }
    } else {
        draw->AddText(min, IM_COL32(220,220,220,255), "Imagem indisponível");
    }
    ImGui::Dummy(ImVec2(available.x, image_h + footer_h + 18.0f));
    ImGui::EndChild();
}

static void draw_radar_tab(BR_Config* config)
{
    ImGui::BeginChild("##RadarLeft", ImVec2(350, 0), ImGuiChildFlags_Borders);
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f), "RADAR");
    ImGui::Separator();
    checkbox_config("Ativar radar", &config->radar_on);
    ImGui::SliderInt("Alcance", &config->radar_range, 25, 500, "%d m");
    checkbox_config("Mostrar marcadores do mundo", &config->radar_world);
    ImGui::Separator();
    ImGui::TextDisabled("MARCADORES");
    checkbox_config("Itens soltos", &config->show_loot);
    checkbox_config("Pontos de saque", &config->show_loot_nodes);
    checkbox_config("Contêineres", &config->show_containers);
    checkbox_config("Portas", &config->show_doors);
    checkbox_config("Itens derrubados", &config->show_dropped_loot);
    checkbox_config("Saque de veículos", &config->show_vehicle_loot);
    checkbox_config("Veículos", &config->show_vehicle_markers);
    checkbox_config("Ocupantes de veículos", &config->show_vehicle_occupants);
    ImGui::EndChild();

    ImGui::SameLine(0, 12.0f);
    ImGui::BeginChild("##RadarRight", ImVec2(0, 0), ImGuiChildFlags_Borders);
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f), "FILTROS DE SAQUE");
    ImGui::Separator();
    checkbox_config("Sem raridade identificada", &config->loot_tier_none);
    checkbox_config("Comum", &config->loot_tier_common);
    checkbox_config("Incomum", &config->loot_tier_uncommon);
    checkbox_config("Raro", &config->loot_tier_rare);
    checkbox_config("Épico", &config->loot_tier_epic);
    checkbox_config("Lendário", &config->loot_tier_legendary);
    checkbox_config("Exótico", &config->loot_tier_exotic);
    ImGui::Separator();
    checkbox_config("Exibir estado agachado", &config->show_crouch);
    checkbox_config("Exibir vida", &config->show_health);
    ImGui::EndChild();
}

static void aim_picker_position(int joint, float* x, float* y)
{
    static const float positions[RR_AIM_JOINT_COUNT][2] = {
        { .500f,.515f }, { .365f,.225f }, { .500f,.290f },
        { .500f,.190f }, { .500f,.095f }, { .500f,.405f },
        { .290f,.380f }, { .250f,.530f }, { .710f,.380f },
        { .750f,.530f }, { .635f,.225f }, { .405f,.515f },
        { .380f,.690f }, { .360f,.910f }, { .310f,.965f },
        { .595f,.515f }, { .610f,.690f }, { .630f,.910f },
        { .670f,.960f }
    };
    const RR_AIM_JOINT_INFO* info = rr_aim_joint_info(joint);
    *x = info ? info->x : .5f;
    *y = info ? info->y : .5f;
    if (joint >= 0 && joint < RR_AIM_JOINT_COUNT) {
        *x = positions[joint][0];
        *y = positions[joint][1];
    }
}

static ImVec2 aim_picker_point(int joint, const ImVec2& image_min,
                               float image_width, float image_height)
{
    float x, y;
    aim_picker_position(joint, &x, &y);
    return ImVec2(image_min.x + x * image_width,
                  image_min.y + y * image_height);
}

static float aim_picker_hit_radius(int joint, float image_size)
{
    const RR_AIM_JOINT_INFO* info = rr_aim_joint_info(joint);
    float radius = info ? info->hit_radius * image_size * .80f : 16.0f;
    radius = std::max(16.0f, std::min(24.0f, radius));
    if (joint == RR_AIM_JOINT_NECK) radius = std::max(radius, 25.0f);
    return radius;
}

static void draw_aim_mannequin(BR_Config* config)
{
    ImGui::BeginChild("##AimPickerPanel", ImVec2(0, 0),
        ImGuiChildFlags_Borders);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const float selected_width = std::min(150.0f,
        std::max(108.0f, available.x * 0.38f));
    const float image_area = std::max(100.0f,
        available.x - selected_width - 12.0f);
    const float aspect = g_character_texture && g_character_height
        ? (float)g_character_width / (float)g_character_height : 0.575f;
    float image_height = std::max(150.0f,
        std::min(340.0f, available.y));
    float image_width = image_height * aspect;
    if (image_width > image_area - 8.0f) {
        image_width = std::max(80.0f, image_area - 8.0f);
        image_height = image_width / aspect;
    }
    const ImVec2 image_min(origin.x + (image_area - image_width) * .5f,
                           origin.y + 2.0f);
    const ImVec2 image_max(image_min.x + image_width,
                           image_min.y + image_height);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (g_character_texture)
        draw->AddImage((ImTextureID)(intptr_t)g_character_texture,
            image_min, image_max, ImVec2(0, 0), ImVec2(1, 1),
            IM_COL32(255, 255, 255, 240));

    ImGui::SetCursorScreenPos(image_min);
    ImGui::InvisibleButton("##AimHitboxPicker",
        ImVec2(image_width, image_height));
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    int hovered_joint = -1;
    float closest_ratio = 1.0f;
    if (hovered) {
        for (int joint = 0; joint < RR_AIM_JOINT_COUNT; ++joint) {
            const ImVec2 point = aim_picker_point(joint, image_min,
                image_width, image_height);
            const float dx = mouse.x - point.x;
            const float dy = mouse.y - point.y;
            const float radius = aim_picker_hit_radius(joint,
                std::min(image_width, image_height));
            const float ratio = sqrtf(dx * dx + dy * dy) / radius;
            if (ratio < closest_ratio) {
                closest_ratio = ratio;
                hovered_joint = joint;
            }
        }
    }
    if (hovered && ImGui::IsItemClicked(ImGuiMouseButton_Left) &&
        hovered_joint >= 0)
        config->aa_hitboxes = (int)((uint32_t)config->aa_hitboxes ^
            (1u << hovered_joint));

    draw->PushClipRect(image_min, image_max, true);
    for (int joint = 0; joint < RR_AIM_JOINT_COUNT; ++joint) {
        const RR_AIM_JOINT_INFO* info = rr_aim_joint_info(joint);
        if (!info) continue;
        const ImVec2 point = aim_picker_point(joint, image_min,
            image_width, image_height);
        const bool selected =
            ((uint32_t)config->aa_hitboxes & (1u << joint)) != 0;
        const bool is_hovered = hovered_joint == joint;
        if (info->parent >= 0) {
            const ImVec2 start = aim_picker_point(info->parent, image_min,
                image_width, image_height);
            draw->AddLine(start, point,
                selected ? IM_COL32(255,45,65,180) :
                           IM_COL32(175,175,185,100),
                selected ? 8.0f : 2.0f);
        }
        const float radius = std::max(5.0f,
            aim_picker_hit_radius(joint,
                std::min(image_width, image_height)) * .38f);
        const ImU32 outline = is_hovered ? IM_COL32(255,225,225,255) :
            selected ? IM_COL32(255,65,80,255) : IM_COL32(235,65,80,205);
        if (selected)
            draw->AddCircleFilled(point, radius,
                IM_COL32(255,45,65,185), 16);
        else
            draw->AddCircleFilled(point, 3.0f,
                IM_COL32(255,65,80,215), 12);
        draw->AddCircle(point, radius, outline, 16,
            is_hovered || selected ? 2.0f : 1.3f);
    }
    draw->PopClipRect();

    const float side_x = origin.x + image_area + 12.0f;
    ImGui::SetCursorScreenPos(ImVec2(side_x, origin.y));
    ImGui::BeginChild("##SelectedHitboxes",
        ImVec2(selected_width, available.y), ImGuiChildFlags_None,
        ImGuiWindowFlags_NoBackground);
    for (int joint = 0; joint < RR_AIM_JOINT_COUNT; ++joint) {
        if (!((uint32_t)config->aa_hitboxes & (1u << joint))) continue;
        const RR_AIM_JOINT_INFO* info = rr_aim_joint_info(joint);
        if (!info || !info->name) continue;
        ImGui::PushStyleColor(ImGuiCol_Text,
            ImVec4(1.0f, 0.28f, 0.34f, 1.0f));
        ImGui::TextUnformatted(info->name);
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::EndChild();
}

static void update_menu_mouse_input(void)
{
    if (!g_menu_initialized || !br_get()->menu_open || !g_menu_hwnd) return;
    POINT cursor = {};
    if (!GetCursorPos(&cursor) || !ScreenToClient(g_menu_hwnd, &cursor)) return;
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent((float)cursor.x, (float)cursor.y);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left,
        (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
    io.AddMouseButtonEvent(ImGuiMouseButton_Right,
        (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
}

static void draw_aim_tab(BR_Config* config)
{
    static const char* const key_names[] = {
        "Botão esquerdo", "Botão direito", "Botão do meio",
        "Mouse 4", "Mouse 5", "Shift", "Ctrl", "Alt"
    };
    static const int key_values[] = {
        VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1,
        VK_XBUTTON2, VK_SHIFT, VK_CONTROL, VK_MENU
    };
    int selected_key = 7;
    for (int i = 0; i < (int)(sizeof(key_values) / sizeof(key_values[0])); ++i)
        if (config->aa_key == key_values[i]) selected_key = i;

    if (ImGui::BeginTable("##AimTwoColumnLayout", 2,
        ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp,
        ImVec2(0, 0))) {
        ImGui::TableSetupColumn("##AimControls",
            ImGuiTableColumnFlags_WidthFixed, 350.0f);
        ImGui::TableSetupColumn("##AimJointPicker",
            ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextColumn();
        ImGui::BeginChild("##AimControlsScroll", ImVec2(0, 0),
            ImGuiChildFlags_None, ImGuiWindowFlags_AlwaysVerticalScrollbar);

        ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),
            "ASSISTÊNCIA DE MIRA");
        ImGui::Separator();
        checkbox_config("Ativar assistência", &config->aa_on);
        ImGui::TextDisabled("Segure a tecla escolhida; Insert abre ou fecha o menu.");
        checkbox_config("Exibir círculo do FOV", &config->aa_show_fov);
        ImGui::SliderInt("Raio do FOV", &config->aa_fov_px, 30, 600, "%d px");
        if (ImGui::Combo("Bind de ativação", &selected_key, key_names,
            (int)(sizeof(key_names) / sizeof(key_names[0]))))
            config->aa_key = key_values[selected_key];
        ImGui::SliderInt("Suavização", &config->aa_smooth, 0, 10);
        ImGui::SliderInt("Calibração de entrada", &config->aa_aim_cal, 10, 2000);
        slider_meters("Distância máxima", &config->aa_dist, 0, 1000);
        ImGui::Separator();
        checkbox_config("Ignorar derrubados", &config->aa_ignore_knocked);
        checkbox_config("Ignorar cidadãos", &config->aa_ignore_civilian);
        bool ignore_same_clan_aim = config->aa_target_clan == 0;
        if (ImGui::Checkbox("Ignore same-clan players in aim assist",
            &ignore_same_clan_aim))
            config->aa_target_clan = ignore_same_clan_aim ? 0 : 1;
        ImGui::TextDisabled(
            "This filter matches clan tags.");
        checkbox_config("Ignore party members in aim assist",
            &config->aa_ignore_party);
        ImGui::TextDisabled(
            "Party filtering uses verified party membership.");
        bool ignore_police = config->aa_target_police == 0;
        if (ImGui::Checkbox("Ignorar policiais", &ignore_police))
            config->aa_target_police = ignore_police ? 0 : 1;
        checkbox_config("Visible check (linha de visão)", &config->aa_los_on);
        checkbox_config("Priorizar alvo mais próximo", &config->aa_closest_first);
        ImGui::EndChild();

        ImGui::TableNextColumn();
        draw_aim_mannequin(config);
        ImGui::EndTable();
    }
}

static void draw_colors_tab(BR_Config* config)
{
    static const char* const names[BR_COLOR_COUNT] = {
        "Principal", "Criminoso", "Aliado", "Policial", "Neutro",
        "Eliminado", "Nome e vida", "Arma", "Distância", "Colete",
        "Veículo", "Saque comum", "Saque raro", "Saque épico", "FOV"
    };
    ImGui::BeginChild("##ColorLeft", ImVec2(390, 0), ImGuiChildFlags_Borders);
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f), "CORES DO ESP");
    ImGui::Separator();
    for (int i = 0; i < 8; ++i) {
        ImGui::PushID(i);
        color_control(names[i], config, i);
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::SameLine(0, 12.0f);
    ImGui::BeginChild("##ColorRight", ImVec2(0, 0), ImGuiChildFlags_Borders);
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f), "CORES ADICIONAIS");
    ImGui::Separator();
    for (int i = 8; i < BR_COLOR_COUNT; ++i) {
        ImGui::PushID(i);
        color_control(names[i], config, i);
        ImGui::PopID();
    }
    ImGui::EndChild();
}

static void draw_settings_tab(BR_Config* config)
{
    ImGui::BeginChild("##SettingsAccount", ImVec2(350, 0),
        ImGuiChildFlags_Borders);
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f), "MINHA CONTA");
    ImGui::Separator();

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 avatar = ImGui::GetCursorScreenPos();
    if (g_account_avatar_texture) {
        ImGui::Image((ImTextureID)(intptr_t)g_account_avatar_texture,
            ImVec2(52.0f, 52.0f));
        draw->AddRect(avatar, ImVec2(avatar.x + 52.0f, avatar.y + 52.0f),
            IM_COL32(190,55,72,255), 6.0f, 0, 1.5f);
    } else {
        char initial[2] = {
            g_account_name[0] >= 'a' && g_account_name[0] <= 'z'
                ? (char)(g_account_name[0] - ('a' - 'A'))
                : (g_account_name[0] ? g_account_name[0] : 'B'),
            0
        };
        draw->AddCircleFilled(ImVec2(avatar.x + 25.0f, avatar.y + 27.0f),
            24.0f, IM_COL32(89,24,38,255), 32);
        draw->AddCircle(ImVec2(avatar.x + 25.0f, avatar.y + 27.0f),
            24.0f, IM_COL32(190,55,72,255), 32, 1.5f);
        draw->AddText(ImVec2(avatar.x + 18.0f, avatar.y + 17.0f),
            IM_COL32(255,238,240,255), initial);
        ImGui::Dummy(ImVec2(54.0f, 58.0f));
    }
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::BeginGroup();
    if (g_account_name[0]) ImGui::TextUnformatted(g_account_name);
    else ImGui::TextDisabled("Desconhecido");
    ImGui::TextDisabled("Plano: %s",
        g_account_plan[0] ? g_account_plan : "Não informado");
    if (g_account_days >= 0) {
        ImGui::TextColored(ImVec4(0.30f,0.95f,0.45f,1.0f),
            "%d dia%s restante%s", g_account_days,
            g_account_days == 1 ? "" : "s",
            g_account_days == 1 ? "" : "s");
    } else {
        ImGui::TextDisabled("Prazo não informado");
    }
    ImGui::EndGroup();
    ImGui::Spacing();
    ImGui::TextDisabled("Conta vinculada ao Discord.");
    if (ImGui::Button("Atualizar conta"))
        load_account_data();
    ImGui::TextWrapped("Os dados são lidos de brasa_user.dat na pasta TEMP.");
    ImGui::EndChild();

    ImGui::SameLine(0, 12.0f);
    ImGui::BeginChild("##SettingsAppearance", ImVec2(0, 0),
        ImGuiChildFlags_Borders);
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f), "APARÊNCIA");
    ImGui::Separator();
    ImGui::SliderInt("Escala da fonte do menu",
        &config->menu_font_scale, 75, 150, "%d%%");
    ImGui::TextWrapped("A fonte, os tamanhos do ESP e o ícone da arma são ajustáveis na aba Visual.");
    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),
        "CONFIGURAÇÃO");
    ImGui::Spacing();
    if (ImGui::Button("Salvar configuração", ImVec2(-1.0f, 0.0f))) {
        g_config_notice_ok = br_config_save();
        strcpy_s(g_config_notice, sizeof(g_config_notice),
            g_config_notice_ok ? "Configuração salva." :
                "Não foi possível salvar a configuração.");
    }
    if (ImGui::Button("Carregar configuração", ImVec2(-1.0f, 0.0f))) {
        g_config_notice_ok = br_config_load();
        strcpy_s(g_config_notice, sizeof(g_config_notice),
            g_config_notice_ok ? "Configuração carregada." :
                "Nenhuma configuração salva foi encontrada.");
    }
    if (g_config_notice[0]) {
        ImGui::TextColored(g_config_notice_ok
                ? ImVec4(0.30f,0.95f,0.45f,1.0f)
                : ImVec4(1.0f,0.35f,0.35f,1.0f),
            "%s", g_config_notice);
    }
    ImGui::TextDisabled("As alterações também são salvas automaticamente.");
    ImGui::TextWrapped("Arquivo: %%LOCALAPPDATA%%\\BrasaCheats\\RobRun\\CoreRR.cfg");
    ImGui::EndChild();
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
    update_menu_mouse_input();
    int menu_scale = config->menu_font_scale;
    if (menu_scale < 75) menu_scale = 75;
    if (menu_scale > 150) menu_scale = 150;
    ImGui::GetStyle().FontScaleMain = (float)menu_scale / 100.0f;
    ImGui::NewFrame();
    ImGui::SetNextWindowBgAlpha(0.99f);
    ImGui::SetNextWindowPos(ImVec2(24, 24), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(820, 500), ImGuiCond_Always);
    ImGui::Begin("Brasa Cheats | Rob Run##BrasaMenuV2", NULL,
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize);
    draw_header(config);
    if (ImGui::BeginTabBar("##BrasaTabs")) {
        if (ImGui::BeginTabItem("Mira")) {
            draw_aim_tab(config);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Visual")) {
            draw_esp_tab(config);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Mundo")) {
            draw_radar_tab(config);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Cores")) {
            draw_colors_tab(config);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Configurações")) {
            draw_settings_tab(config);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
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
    memset(g_esp_preview_fonts, 0, sizeof(g_esp_preview_fonts));
    g_menu_hwnd = NULL;
    g_menu_device = NULL;
    g_menu_initialized = 0;
}
