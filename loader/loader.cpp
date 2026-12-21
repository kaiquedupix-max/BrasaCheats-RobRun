// Brasa Cheats ÃƒÆ’Ã†â€™Ãƒâ€šÃ‚Â¢ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â€šÂ¬Ã…Â¡Ãƒâ€šÃ‚Â¬ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â‚¬Å¡Ã‚Â¬Ãƒâ€šÃ‚Â RobRun Loader
// Installs and starts the embedded signed nvvhci service, then embeds the
// Discord-first overlay. No mapper, no pre-installed driver requirement.
// Borderless ImGui window (WS_POPUP), draggable via header area.
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <tlhelp32.h>
#include <winsvc.h>
#include <stdarg.h>
#include <stdlib.h>
#include <wincodec.h>
#include <winhttp.h>
#include <winevt.h>
#include <aclapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wintrust.h>
#include <softpub.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <intrin.h>
#include <shlobj.h>
#include <vector>
#include <string>
#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"
#include "../shared/kdrv_shared.h"
#include "../loadercf/trust.h"
#include "protect.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "wevtapi.lib")
#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "crypt32.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

#define IDR_BRASA_LOGO   101
#define IDR_OVERLAY      104

#define LOADER_W         410
#define LOADER_H         340
#define DRAG_H           58
#define GAME_EXE         L"ROB RUN.exe"
#define DEVICE_NAME      L"\\\\.\\Kdrv4Mc"
#define DRIVER_SERVICE   L"nvvhci"
#define LOAD_TIMEOUT_MS  10000u
// How long the loading screen will hold for a worker that is still inside a
// legitimate wait (service pending, install, recovery) before it gives up.
#define DRIVER_WORK_TIMEOUT_MS 45000u

// ---- NvvHci ABI mirror -----------------------------------------------------
// The nvvhci image embedded in resource 110 is the NvvHci build: it exposes
// \\.\NvvHci and the RTCIO_IOCTL set, not the old Kdrv4Mc one. rtcio/rtcio_abi.h
// is kernel-only (#include <ntifs.h>), so the two values the loader needs are
// mirrored here. Keep them in sync with that header.
#define RTCIO_DEVICE_NAME L"\\\\.\\NvvHci"
// Build 4100 and older exposed the same RTCIO ABI through \\.\RtcIo. The
// current loader only needs this alias to identify and migrate an image that is
// still running from the previous build; new images never create it.
#define RTCIO_LEGACY_DEVICE_NAME L"\\\\.\\RtcIo"
#define RTCIO_IOCTL(Function) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, (Function), METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_RTCIO_GET_VERSION RTCIO_IOCTL(0x845)
#define IOCTL_RTCIO_VERSION IOCTL_RTCIO_GET_VERSION
#define IOCTL_RTCIO_QUEUE_CAP RTCIO_IOCTL(0x84A)
#define RTCIO_BUILD_ID 4103u
#define RTCIO_ABI_VERSION 3u
#pragma pack(push, 1)
typedef struct _RTCIO_VERSION_INFO {
    ULONG struct_size;
    ULONG build_id;
    CHAR text_sha256[65];
} RTCIO_VERSION_INFO;
typedef struct _RTCIO_QUEUE_CAPACITY {
    ULONG free_capacity;
    ULONG total_capacity;
} RTCIO_QUEUE_CAPACITY;
#pragma pack(pop)
static_assert(sizeof(RTCIO_VERSION_INFO) == 73, "NvvHci version struct drift");
static_assert(sizeof(RTCIO_QUEUE_CAPACITY) == 8, "NvvHci queue capacity struct drift");
#define WM_APP_DRIVER_LOG (WM_APP + 0x41)

// Backend ÃƒÆ’Ã†â€™Ãƒâ€šÃ‚Â¢ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â€šÂ¬Ã…Â¡Ãƒâ€šÃ‚Â¬ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â‚¬Å¡Ã‚Â¬Ãƒâ€šÃ‚Â HTTPS via nginx on port 443
#define API_PORT          443
#include "../overlay-source/version.h"
#define LOADER_VERSION    RR_VERSION   /* from version.h — single source of truth */
#define LOADER_VERSION_MARKER "BRASA_LOADER_VERSION=" LOADER_VERSION
static const char kLoaderVersionMarker[] = LOADER_VERSION_MARKER;

// API endpoint strings are kept encrypted in the binary and decrypted on demand
// into a caller-supplied stack buffer, so a `strings` dump of the loader does
// not reveal the host or the endpoints a cracker would try to spoof. Each
// accessor needs a wchar_t buffer >= the literal length (host <= 24, paths <= 20).
static const wchar_t* api_host    (wchar_t* b) { return OBFW(b, L"guerrafriarust.com.br"); }
static const wchar_t* api_login   (wchar_t* b) { return OBFW(b, L"/api/login"); }
static const wchar_t* api_register(wchar_t* b) { return OBFW(b, L"/api/register"); }
static const wchar_t* api_status  (wchar_t* b) { return OBFW(b, L"/api/loader/status"); }
static const wchar_t* api_version (wchar_t* b) { return OBFW(b, L"/api/version"); }
static const wchar_t* api_telemetry(wchar_t* b) { return OBFW(b, L"/api/loader/telemetry"); }
static const char*    discord_url (char* b)    { return OBF (b, "discord.gg/brasacheats"); }

// ---------------------------------------------------------------------------
// State machine
// ---------------------------------------------------------------------------
enum State {
    S_STARTUP_CHECK, // checking server status + version before login
    S_LOGIN,         // username + password login form
    S_REGISTER,      // new account registration form
    S_VALIDATING,    // HTTP POST running in thread
    S_CONNECTED,     // show user info after login, before loading
    S_KEYBIND,       // choose menu hotkey before launching overlay
    S_UPDATING,      // downloading new loader version
    S_LAUNCH_STATUS, // rechecking the current driver build before game startup
    S_INIT,
    S_GAME_RUNNING,
    S_LOAD_DRIVER,
    S_ERROR,
    S_WAIT_GAME,
    S_LAUNCHING,
    S_RUNNING,
    S_POLICY_FIX,    // disabled a blocking Windows CI policy; waiting to reboot
};

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
static HWND                     g_hwnd      = nullptr;
static ID3D11Device            *g_device    = nullptr;
static ID3D11DeviceContext     *g_ctx       = nullptr;
static IDXGISwapChain          *g_swapchain = nullptr;
static ID3D11RenderTargetView  *g_rtv       = nullptr;
static ID3D11ShaderResourceView*g_logo_srv  = nullptr;
static UINT g_logo_w = 0, g_logo_h = 0;
static ID3D11ShaderResourceView*g_avatar_srv = nullptr;
static UINT g_avatar_w = 0, g_avatar_h = 0;

static State    g_state          = S_STARTUP_CHECK;
static uint64_t g_state_enter_ms = 0;

// startup check
static volatile bool g_startup_done      = false;
static bool          g_have_saved_creds  = false;
static char          g_startup_status[32]    = "unavailable";
static char          g_startup_status_msg[256] = {};
static bool          g_windows_version_detected = false;
static bool          g_windows_compatible = false;
static DWORD         g_windows_major = 0;
static DWORD         g_windows_build = 0;
static WORD          g_windows_product_type = 0;
static char          g_windows_compat_label[128] = "Windows incompativel";
static volatile bool g_launch_status_done = false;
static char          g_launch_status[32] = "unavailable";
static char          g_launch_status_msg[256] = {};
// auto-update
static volatile bool g_update_needed  = false;
static char          g_update_version[32]  = {};
static wchar_t       g_update_url_w[2048]  = {};
static volatile bool g_update_done   = false;
static char          g_update_err[256]     = {};
static char          g_update_notice[160]  = {};

static wchar_t g_temp_overlay[MAX_PATH] = {};
static wchar_t g_temp_runtime_dir[MAX_PATH] = {};
static wchar_t g_driver_log_path[MAX_PATH] = {};

// Menu hotkey chosen by the user in S_KEYBIND (default: INSERT).
// Persisted to HKCU\Software\BrasaCheats\MenuKey and passed to the overlay
// as --menu-key=<hex VK> so each client keeps their own binding.
static int g_menu_vk = VK_INSERT;

static const char* menu_vk_name(int vk) {
    switch (vk) {
    case VK_INSERT:  return "Insert";
    case VK_DELETE:  return "Delete";
    case VK_HOME:    return "Home";
    case VK_END:     return "End";
    case VK_PRIOR:   return "PgUp";
    case VK_NEXT:    return "PgDn";
    case VK_F1:      return "F1";
    case VK_F2:      return "F2";
    case VK_F3:      return "F3";
    case VK_F4:      return "F4";
    case VK_F5:      return "F5";
    case VK_F6:      return "F6";
    case VK_F7:      return "F7";
    case VK_F8:      return "F8";
    case VK_F9:      return "F9";
    case VK_F10:     return "F10";
    case VK_F11:     return "F11";
    case VK_F12:     return "F12";
    case VK_NUMPAD0: return "Num0";
    case VK_NUMPAD1: return "Num1";
    case VK_NUMPAD2: return "Num2";
    case VK_NUMPAD3: return "Num3";
    case VK_NUMPAD4: return "Num4";
    case VK_NUMPAD5: return "Num5";
    case VK_NUMPAD6: return "Num6";
    case VK_NUMPAD7: return "Num7";
    case VK_NUMPAD8: return "Num8";
    case VK_NUMPAD9: return "Num9";
    default:
        if (vk >= 'A' && vk <= 'Z') { static char buf[2]; buf[0]=(char)vk; buf[1]=0; return buf; }
        return "?";
    }
}

static void load_menu_key() {
    HKEY hk;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\BrasaCheats", 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        DWORD v = 0, sz = sizeof(v);
        if (RegQueryValueExA(hk, "MenuKey", nullptr, nullptr, (BYTE*)&v, &sz) == ERROR_SUCCESS
            && v > 0 && v < 256)
            g_menu_vk = (int)v;
        RegCloseKey(hk);
    }
}

static void save_menu_key(int vk) {
    HKEY hk;
    DWORD disp = 0;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, "Software\\BrasaCheats", 0, nullptr,
            REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hk, &disp) == ERROR_SUCCESS) {
        DWORD v = (DWORD)vk;
        RegSetValueExA(hk, "MenuKey", 0, REG_DWORD, (BYTE*)&v, sizeof(v));
        RegCloseKey(hk);
    }
}

// driver loading
static bool    g_driver_preloaded       = false;
static bool    g_driver_start_requested = false;
static bool    g_driver_start_blocked = false;
static bool    g_driver_ready = false;
static bool    g_overlay_driver_gate_failed = false;
static bool    g_driver_error_reported = false;
static bool    g_driver_load_failed = false;
static volatile LONG g_driver_start_result = 0;
static HANDLE  g_driver_start_thread = nullptr;
static DWORD   g_driver_service_error   = ERROR_SUCCESS;
static bool    g_driver_reboot_required = false;
static uint64_t g_next_driver_probe_ms  = 0;
static float   g_load_progress     = 0.0f;
static int     g_load_phase = 0;
static std::vector<std::string> g_load_lines;
static KDRV_VERSION_INFO g_last_driver_version = {};
static DWORD   g_last_driver_version_error = 0;
static DWORD   g_last_driver_version_bytes = 0;
static bool    g_last_driver_version_responded = false;
static bool    g_last_driver_device_opened = false;
static bool    g_last_driver_abi_rtcio = false;

// Automatic Code Integrity policy remediation state.
static volatile LONG g_policy_fix_result = 0; // 0 running, 1 fixed/reboot needed, -1 failed
static bool          g_policy_fix_started = false;
static HANDLE        g_policy_fix_thread = nullptr;
static uint64_t      g_policy_fix_done_ms = 0;
static volatile bool g_policy_fix_force_now = false;
static volatile bool g_policy_fix_reboot_issued = false;
static std::vector<std::string> g_policy_fix_lines;
static SRWLOCK       g_policy_fix_lock = SRWLOCK_INIT;

// auth ÃƒÆ’Ã†â€™Ãƒâ€šÃ‚Â¢ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â€šÂ¬Ã…Â¡Ãƒâ€šÃ‚Â¬ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â‚¬Å¡Ã‚Â¬Ãƒâ€šÃ‚Â login form
static char g_login_discord[64] = {};
static char g_login_pass[64]    = {};
// auth ÃƒÆ’Ã†â€™Ãƒâ€šÃ‚Â¢ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â€šÂ¬Ã…Â¡Ãƒâ€šÃ‚Â¬ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â‚¬Å¡Ã‚Â¬Ãƒâ€šÃ‚Â register form
static char g_reg_key[64]       = {};
static char g_reg_pass[64]      = {};
static char g_reg_discord[64]   = {};
// shared auth state
static char g_auth_err[256]    = {};
static bool g_is_registering   = false;

// results from server
static char g_username[128]    = {};
static char g_plan[64]         = {};
static int  g_days             = 0;
static char g_avatar_url[512]  = {};

// validate thread comms (written by thread, read by tick)
static volatile bool g_val_done = false;
static volatile bool g_val_ok   = false;
static char          g_val_err[256] = {};

// error info
static char g_error_title[80]     = {};
static char g_error_code[64]      = {};
static char g_error_desc[256]     = {};
static char g_error_solution[512] = {};

// monitoring
static DWORD   g_game_pid       = 0;
static HANDLE  g_game_handle    = nullptr;
static HANDLE  g_overlay_proc   = nullptr;
static volatile LONG  g_tel_overlay_active = 0;
static volatile DWORD g_tel_overlay_pid = 0;
static DWORD   g_discord_pid    = 0;
static HANDLE  g_discord_handle = nullptr;
static uint64_t g_next_check_ms = 0;

// prerequisites checklist (S_CONNECTED)
struct PrereqResult {
    bool vcrt;
    bool defender;
    bool game_closed;
    uint64_t last_ms;
};
static PrereqResult g_prereq = {};

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static uint64_t now_ms() { return GetTickCount64(); }
template<class T> static void safe_release(T *&p) { if (p) { p->Release(); p = nullptr; } }
static void loader_log_line(const char *fmt, ...);
static const char *loader_state_log_name(State s) {
    switch (s) {
    case S_STARTUP_CHECK: return "startup_check";
    case S_LOGIN:         return "login";
    case S_REGISTER:      return "register";
    case S_VALIDATING:    return "validating";
    case S_CONNECTED:     return "connected";
    case S_KEYBIND:       return "keybind";
    case S_UPDATING:      return "updating";
    case S_LAUNCH_STATUS: return "launch_status";
    case S_INIT:          return "init";
    case S_GAME_RUNNING:  return "game_running";
    case S_LOAD_DRIVER:   return "load_driver";
    case S_ERROR:         return "error";
    case S_WAIT_GAME:     return "wait_game";
    case S_LAUNCHING:     return "launching";
    case S_RUNNING:       return "running";
    case S_POLICY_FIX:    return "policy_fix";
    }
    return "unknown";
}
static void set_state(State s) {
    g_state = s;
    g_state_enter_ms = now_ms();
    loader_log_line("[STATE] -> %s (%d)", loader_state_log_name(s), (int)s);
}

static bool check_windows_compatibility() {
    typedef LONG (WINAPI *RtlGetVersionFn)(OSVERSIONINFOW*);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    RtlGetVersionFn rtl_get_version = ntdll
        ? reinterpret_cast<RtlGetVersionFn>(
            GetProcAddress(ntdll, "RtlGetVersion"))
        : nullptr;
    if (!rtl_get_version) return false;

    OSVERSIONINFOEXW version = {};
    version.dwOSVersionInfoSize = sizeof(version);
    if (rtl_get_version(reinterpret_cast<OSVERSIONINFOW*>(&version)) != 0)
        return false;

    g_windows_version_detected = true;
    g_windows_major = version.dwMajorVersion;
    g_windows_build = version.dwBuildNumber;
    g_windows_product_type = version.wProductType;

    const bool is_client = version.wProductType == VER_NT_WORKSTATION;
    // Only the three supported and validated builds are accepted:
    //   Windows 10 22H2 (19045), Windows 11 22H2 (22621), Windows 11 23H2 (22631).
    // All other client builds are incompatible, including Windows 10 21H2 and
    // older, Windows 11 21H2 (22000), 24H2 (26100), 25H2 (26200), 26H2 (26300)
    // and 26H1 (28000). Keep in sync with BrasaKeys bot.js WINDOWS_COMPAT_TEXT.
    const bool is_supported_windows_10 =
        version.dwMajorVersion == 10 && version.dwBuildNumber == 19045;
    const bool is_supported_windows_11 =
        version.dwMajorVersion == 10 &&
        (version.dwBuildNumber == 22621 || version.dwBuildNumber == 22631);

    g_windows_compatible = is_client &&
        (is_supported_windows_10 || is_supported_windows_11);

    if (g_windows_compatible) {
        const char *family = is_supported_windows_11 ? "Windows 11" : "Windows 10";
        _snprintf_s(g_windows_compat_label, sizeof(g_windows_compat_label),
            _TRUNCATE, "Windows compativel: %s (build %lu)", family,
            (unsigned long)version.dwBuildNumber);
    } else if (g_windows_version_detected) {
        _snprintf_s(g_windows_compat_label, sizeof(g_windows_compat_label),
            _TRUNCATE, "Windows incompativel (build %lu)",
            (unsigned long)version.dwBuildNumber);
    }
    return g_windows_compatible;
}

static void post_driver_log(const char *line) {
    (void)line;
}

static bool parse_version_triplet(const std::string &text, unsigned int parts[3]) {
    size_t pos=0;
    for(int i=0;i<3;i++) {
        if(pos>=text.size()||text[pos]<'0'||text[pos]>'9') return false;
        unsigned int value=0;
        while(pos<text.size()&&text[pos]>='0'&&text[pos]<='9') {
            value=value*10u+(unsigned int)(text[pos]-'0');
            if(value>65535u) return false;
            pos++;
        }
        parts[i]=value;
        if(i<2) {
            if(pos>=text.size()||text[pos]!='.') return false;
            pos++;
        }
    }
    return pos==text.size();
}

static bool version_is_newer(const std::string &candidate, const char *current) {
    unsigned int remote[3]={},local[3]={};
    if(!current||!parse_version_triplet(candidate,remote)||
        !parse_version_triplet(current,local)) return false;
    for(int i=0;i<3;i++) {
        if(remote[i]!=local[i]) return remote[i]>local[i];
    }
    return false;
}

// How long a recorded update attempt blocks a retry. Short enough that a
// broken download does not strand the user, long enough to stop a restart loop.
static const ULONGLONG kUpdateMarkerMaxAgeMs = 5ull * 60ull * 1000ull;

static bool update_attempt_marker_path(wchar_t out[MAX_PATH]) {
    wchar_t temp[MAX_PATH] = {};
    const DWORD length = GetTempPathW(_countof(temp), temp);
    if (!length || length >= _countof(temp)) return false;
    return swprintf_s(out, MAX_PATH, L"%sbrasa_loader_update_attempted.txt",
                      temp) >= 0;
}

static bool read_update_attempt_marker(char out[32]) {
    wchar_t path[MAX_PATH] = {};
    if (!update_attempt_marker_path(path)) return false;

    // The marker only guards against a tight retry loop. If it is older than a
    // few minutes the previous attempt is dead (failed move, crash, reboot) and
    // blocking updates forever would strand the user on a stale loader.
    WIN32_FILE_ATTRIBUTE_DATA attributes = {};
    if (GetFileAttributesExW(path, GetFileExInfoStandard, &attributes)) {
        FILETIME now_file = {};
        GetSystemTimeAsFileTime(&now_file);
        ULARGE_INTEGER now = {};
        now.LowPart = now_file.dwLowDateTime;
        now.HighPart = now_file.dwHighDateTime;
        ULARGE_INTEGER written = {};
        written.LowPart = attributes.ftLastWriteTime.dwLowDateTime;
        written.HighPart = attributes.ftLastWriteTime.dwHighDateTime;
        const ULONGLONG age_ms = now.QuadPart > written.QuadPart
            ? (now.QuadPart - written.QuadPart) / 10000ull : 0ull;
        if (age_ms > kUpdateMarkerMaxAgeMs) {
            DeleteFileW(path);
            return false;
        }
    }

    HANDLE file = CreateFileW(path, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD read = 0;
    const BOOL ok = ReadFile(file, out, 31, &read, nullptr);
    CloseHandle(file);
    if (!ok || !read) return false;
    out[read] = 0;
    while (read && (out[read - 1] == '\r' || out[read - 1] == '\n'))
        out[--read] = 0;
    return read != 0;
}

static bool write_update_attempt_marker(const char *version) {
    if (!version || !version[0] || strlen(version) >= 31) return false;
    wchar_t path[MAX_PATH] = {};
    if (!update_attempt_marker_path(path)) return false;
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const DWORD size = (DWORD)strlen(version);
    const BOOL ok = WriteFile(file, version, size, &written, nullptr);
    const BOOL flushed = ok && written == size && FlushFileBuffers(file);
    CloseHandle(file);
    return flushed != FALSE;
}

static void clear_update_attempt_marker() {
    wchar_t path[MAX_PATH] = {};
    if (update_attempt_marker_path(path)) DeleteFileW(path);
}

static bool extract_resource(int id, const wchar_t *dest) {
    HRSRC rsrc = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    if (!rsrc) return false;
    HGLOBAL h    = LoadResource(nullptr, rsrc);
    if (!h) return false;
    DWORD   sz   = SizeofResource(nullptr, rsrc);
    const void *d = LockResource(h);
    if (!d || !sz) {
        SetLastError(ERROR_RESOURCE_DATA_NOT_FOUND);
        return false;
    }
    HANDLE f = CreateFileW(dest, GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(f, d, sz, &written, nullptr);
    DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(f);
    if (!ok || written != sz) {
        DeleteFileW(dest);
        SetLastError(error == ERROR_SUCCESS ? ERROR_WRITE_FAULT : error);
        return false;
    }
    return true;
}

static bool ensure_directory(const wchar_t *path) {
    if (CreateDirectoryW(path, nullptr)) return true;
    if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
    const DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

static void log_driver_identity(const char *fmt, ...) {
    const DWORD saved_error = GetLastError();
    char line[1024] = {};
    va_list args;
    va_start(args, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, args);
    va_end(args);
    OutputDebugStringA(line);
    OutputDebugStringA("\n");
    if (!g_driver_log_path[0]) {
        SetLastError(saved_error);
        return;
    }
    FILE *file = nullptr;
    if (_wfopen_s(&file, g_driver_log_path, L"ab") != 0 || !file) {
        SetLastError(saved_error);
        return;
    }
    fwrite(line, 1, strlen(line), file);
    fputc('\n', file);
    fclose(file);
    SetLastError(saved_error);
}

// Non-variadic adapter so prot::tick() can log through the driver-identity log.
static void prot_log(const char *s) { log_driver_identity("%s", s); }

// Machine-level install log: %ProgramData%\BrasaCheats\install.log
static wchar_t g_install_log_path[MAX_PATH] = {};

static bool init_install_log(void) {
    if (g_install_log_path[0]) return true;
    wchar_t pd[MAX_PATH] = {};
    wchar_t dir[MAX_PATH] = {};
    if (!ExpandEnvironmentStringsW(L"%ProgramData%\\BrasaCheats", pd, _countof(pd))) return false;
    ensure_directory(pd);
    return swprintf_s(g_install_log_path, _countof(g_install_log_path),
        L"%s\\install.log", pd) >= 0;
}

static void log_install(const char *fmt, ...) {
    const DWORD saved = GetLastError();
    if (!g_install_log_path[0] && !init_install_log()) { SetLastError(saved); return; }
    char line[1024] = {};
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    FILE *f = nullptr;
    if (_wfopen_s(&f, g_install_log_path, L"ab") == 0 && f) {
        fprintf(f, "[%02d:%02d:%02d] %s\n", st.wHour, st.wMinute, st.wSecond, line);
        fclose(f);
    }
    SetLastError(saved);
}

static bool init_driver_identity_log(void) {
    if (g_driver_log_path[0]) return true;
    wchar_t local[MAX_PATH] = {};
    wchar_t directory[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr,
            SHGFP_TYPE_CURRENT, local))) return false;
    if (swprintf_s(directory, _countof(directory), L"%s\\BrasaCheats", local) < 0 ||
        !ensure_directory(directory)) return false;
    return swprintf_s(g_driver_log_path, _countof(g_driver_log_path),
        L"%s\\loader_driver.log", directory) >= 0;
}

// Loader lifecycle log: %LOCALAPPDATA%\BrasaCheats\loader.log. This is the
// loader's own trace (state transitions, login, overlay launch) uploaded to
// the panel as loader_log, separate from the driver identity log.
static wchar_t g_loader_log_path[MAX_PATH] = {};

static bool init_loader_log(void) {
    if (g_loader_log_path[0]) return true;
    wchar_t local[MAX_PATH] = {};
    wchar_t directory[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr,
            SHGFP_TYPE_CURRENT, local))) return false;
    if (swprintf_s(directory, _countof(directory), L"%s\\BrasaCheats", local) < 0 ||
        !ensure_directory(directory)) return false;
    return swprintf_s(g_loader_log_path, _countof(g_loader_log_path),
        L"%s\\loader.log", directory) >= 0;
}

static void loader_log_line(const char *fmt, ...) {
    const DWORD saved = GetLastError();
    char line[1024] = {};
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    OutputDebugStringA(line);
    OutputDebugStringA("\n");
    if (!g_loader_log_path[0] && !init_loader_log()) {
        SetLastError(saved);
        return;
    }
    WIN32_FILE_ATTRIBUTE_DATA info = {};
    if (GetFileAttributesExW(g_loader_log_path, GetFileExInfoStandard, &info) &&
        info.nFileSizeLow > 262144)
        DeleteFileW(g_loader_log_path);
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    FILE *f = nullptr;
    if (_wfopen_s(&f, g_loader_log_path, L"ab") == 0 && f) {
        fprintf(f, "[%02d:%02d:%02d] %s\n", st.wHour, st.wMinute, st.wSecond, line);
        fclose(f);
    }
    SetLastError(saved);
}

static bool query_driver_version(KDRV_VERSION_INFO *version,
    DWORD *errorOut, DWORD *bytesOut) {
    if (!version) return false;
    g_last_driver_device_opened = false;
    g_last_driver_abi_rtcio = false;
    ZeroMemory(version, sizeof(*version));
    version->struct_size = sizeof(*version);
    if (errorOut) *errorOut = ERROR_SUCCESS;
    if (bytesOut) *bytesOut = 0;

    // Probe order matters: the image embedded in resource 110 is the NvvHci
    // build, so try that ABI first. \\.\RtcIo is the same RTCIO ABI under the
    // pre-4101 device name, kept only so a still-running build 4100 can be
    // identified and migrated to the signed 4103 image. Kdrv4Mc is the last
    // legacy fallback. All three answer with the same 73-byte layout.
    struct Probe { const wchar_t *path; DWORD ioctl; bool rtcio; };
    static const Probe probes[] = {
        { RTCIO_DEVICE_NAME,        IOCTL_RTCIO_VERSION,      true },
        { RTCIO_LEGACY_DEVICE_NAME, IOCTL_RTCIO_VERSION,      true },
        { DEVICE_NAME,              IOCTL_KDRV_GET_VERSION,   false },
    };

    DWORD last_error = ERROR_FILE_NOT_FOUND;
    DWORD last_bytes = 0;
    for (const Probe &probe : probes) {
        HANDLE device = CreateFileW(probe.path, GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (device == INVALID_HANDLE_VALUE) {
            last_error = GetLastError();
            continue;
        }
        g_last_driver_device_opened = true;

        RTCIO_VERSION_INFO raw = {};
        raw.struct_size = sizeof(raw);
        DWORD returned = 0;
        const BOOL ok = DeviceIoControl(device, probe.ioctl,
            &raw, sizeof(raw), &raw, sizeof(raw), &returned, nullptr);
        const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        CloseHandle(device);

        last_error = error;
        last_bytes = returned;
        if (!ok || returned != sizeof(raw) || raw.struct_size != sizeof(raw))
            continue;

        version->struct_size = raw.struct_size;
        version->build_id = raw.build_id;
        static_assert(sizeof(version->text_sha256) == sizeof(raw.text_sha256),
            "version text hash size drift");
        memcpy(version->text_sha256, raw.text_sha256, sizeof(raw.text_sha256));
        version->text_sha256[sizeof(version->text_sha256) - 1] = '\0';
        g_last_driver_abi_rtcio = probe.rtcio;
        if (errorOut) *errorOut = ERROR_SUCCESS;
        if (bytesOut) *bytesOut = returned;
        return true;
    }

    if (bytesOut) *bytesOut = last_bytes;
    if (errorOut) *errorOut = last_error;
    return false;
}

static bool driver_version_matches(void) {
    KDRV_VERSION_INFO version = {};
    DWORD error = ERROR_SUCCESS, returned = 0;
    const bool responded = query_driver_version(&version, &error, &returned);
    g_last_driver_version = version;
    g_last_driver_version_error = error;
    g_last_driver_version_bytes = returned;
    g_last_driver_version_responded = responded;
    if (!responded) {
        log_driver_identity("[DRIVER] GET_VERSION failed expected_build=%u actual_build=unavailable win32=%lu bytes=%lu paths=NvvHci,RtcIo,Kdrv4Mc",
            (unsigned)RTCIO_BUILD_ID, error, returned);
        return false;
    }
    const unsigned expected = g_last_driver_abi_rtcio
        ? (unsigned)RTCIO_BUILD_ID : (unsigned)KDRV_BUILD_ID;
    const bool matches = version.build_id == expected;
    log_driver_identity("[DRIVER] GET_VERSION abi=%s expected_build=%u actual_build=%u text_sha256=%s match=%s",
        g_last_driver_abi_rtcio ? "rtcio" : "kdrv4mc", expected,
        version.build_id, version.text_sha256, matches ? "yes" : "no");
    if (!matches) {
        SetLastError(ERROR_REVISION_MISMATCH);
        return false;
    }
    if (!g_last_driver_abi_rtcio) {
        log_driver_identity("[DRIVER] injection gate rejected legacy Kdrv4Mc ABI");
        SetLastError(ERROR_REVISION_MISMATCH);
        return false;
    }

    HANDLE device = CreateFileW(RTCIO_DEVICE_NAME,
        GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (device == INVALID_HANDLE_VALUE) return false;
    RTCIO_QUEUE_CAPACITY capacity = {};
    returned = 0;
    const BOOL queried = DeviceIoControl(device, IOCTL_RTCIO_QUEUE_CAP,
        nullptr, 0, &capacity, sizeof(capacity), &returned, nullptr);
    const DWORD query_error = queried ? ERROR_SUCCESS : GetLastError();
    CloseHandle(device);
    if (!queried) {
        log_driver_identity("[DRIVER] direct queue check failed win32=%lu",
            query_error);
        SetLastError(query_error);
        return false;
    }
    if (returned != sizeof(capacity) || capacity.total_capacity == 0 ||
        capacity.free_capacity > capacity.total_capacity) {
        log_driver_identity(
            "[DRIVER] direct queue check invalid free=%u total=%u bytes=%lu",
            capacity.free_capacity, capacity.total_capacity, returned);
        SetLastError(ERROR_INVALID_DATA);
        return false;
    }
    log_driver_identity("[DRIVER] direct buffered queue ready free=%u total=%u",
        capacity.free_capacity, capacity.total_capacity);
    return true;
}

// ---------------------------------------------------------------------------
// Driver install + service lifecycle.
// The current source package targets NvvHci build 4103 / ABI 3.
// The version and direct-queue checks validate the running driver, but cannot
// make an unsigned image loadable. This handoff never installs or starts it.
//
// A loaded build mismatch may only be deferred to the canonical ProgramData
// path when its current ImagePath is not System32. System32 migration is an
// in-place operation and requires a verified service stop before file removal.
// ---------------------------------------------------------------------------
enum StopResult { STOP_OK, STOP_FAILED, STOP_NOT_ATTEMPTED };

static DWORD find_process(const wchar_t *name);

// 0 = running, 1 = stopped, 2 = absent, 3 = unknown,
// 4 = stop-pending, 5 = start-pending
static int query_service_state(const wchar_t *name) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return 3;
    SC_HANDLE service = OpenServiceW(scm, name, SERVICE_QUERY_STATUS);
    if (!service) {
        const DWORD error = GetLastError();
        CloseServiceHandle(scm);
        return error == ERROR_SERVICE_DOES_NOT_EXIST ? 2 : 3;
    }
    SERVICE_STATUS status = {};
    const BOOL ok = QueryServiceStatus(service, &status);
    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    if (!ok) return 3;
    if (status.dwCurrentState == SERVICE_RUNNING) return 0;
    if (status.dwCurrentState == SERVICE_STOPPED) return 1;
    if (status.dwCurrentState == SERVICE_STOP_PENDING) return 4;
    if (status.dwCurrentState == SERVICE_START_PENDING) return 5;
    return 3;
}

// Only the expected build may be stopped in place. Older/different images are
// migrated by changing ImagePath and waiting for a reboot.
static StopResult stop_service_once(const wchar_t *name, DWORD *win32_out) {
    if (win32_out) *win32_out = ERROR_SUCCESS;
    if (!g_last_driver_version_responded || !g_last_driver_abi_rtcio ||
        g_last_driver_version.build_id != RTCIO_BUILD_ID) {
        if (win32_out) *win32_out = ERROR_REVISION_MISMATCH;
        return STOP_NOT_ATTEMPTED;
    }

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        if (win32_out) *win32_out = GetLastError();
        return STOP_FAILED;
    }
    SC_HANDLE service = OpenServiceW(scm, name,
        SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!service) {
        if (win32_out) *win32_out = GetLastError();
        CloseServiceHandle(scm);
        return STOP_FAILED;
    }

    SERVICE_STATUS status = {};
    if (!QueryServiceStatus(service, &status)) {
        if (win32_out) *win32_out = GetLastError();
        CloseServiceHandle(service);
        CloseServiceHandle(scm);
        return STOP_FAILED;
    }
    if (status.dwCurrentState == SERVICE_STOPPED) {
        CloseServiceHandle(service);
        CloseServiceHandle(scm);
        return STOP_OK;
    }
    if (status.dwCurrentState == SERVICE_RUNNING) {
        if (!ControlService(service, SERVICE_CONTROL_STOP, &status) &&
            GetLastError() != ERROR_SERVICE_NOT_ACTIVE) {
            if (win32_out) *win32_out = GetLastError();
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            return STOP_FAILED;
        }
    } else if (status.dwCurrentState != SERVICE_STOP_PENDING) {
        if (win32_out) *win32_out = ERROR_SERVICE_CANNOT_ACCEPT_CTRL;
        CloseServiceHandle(service);
        CloseServiceHandle(scm);
        return STOP_FAILED;
    }

    const DWORD deadline = GetTickCount() + 8000;
    do {
        Sleep(100);
        if (!QueryServiceStatus(service, &status)) {
            if (win32_out) *win32_out = GetLastError();
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            return STOP_FAILED;
        }
        if (status.dwCurrentState == SERVICE_STOPPED) {
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            return STOP_OK;
        }
    } while (GetTickCount() < deadline);

    if (win32_out) *win32_out = ERROR_TIMEOUT;
    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    log_driver_identity(
        "[DRIVER] verified build %u did not stop before timeout",
        (unsigned)g_last_driver_version.build_id);
    return STOP_FAILED;
}

static const char *stop_result_name(StopResult result) {
    switch (result) {
    case STOP_OK:     return "ok";
    case STOP_FAILED: return "failed";
    default:          return "not_attempted";
    }
}

static LONG verify_driver_signature(const wchar_t *path) {
    WINTRUST_FILE_INFO file_info = {};
    file_info.cbStruct = sizeof(file_info);
    file_info.pcwszFilePath = path;

    WINTRUST_DATA trust_data = {};
    trust_data.cbStruct = sizeof(trust_data);
    trust_data.dwUIChoice = WTD_UI_NONE;
    trust_data.fdwRevocationChecks = WTD_REVOKE_NONE;
    trust_data.dwUnionChoice = WTD_CHOICE_FILE;
    trust_data.pFile = &file_info;
    trust_data.dwStateAction = WTD_STATEACTION_VERIFY;
    trust_data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;

    GUID policy = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG result = WinVerifyTrust(nullptr, &policy, &trust_data);
    trust_data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &policy, &trust_data);
    return result;
}

static bool query_service_image_path(SC_HANDLE service,
    wchar_t *out, size_t out_count) {
    if (!service || !out || !out_count) return false;
    out[0] = L'\0';
    DWORD needed = 0;
    QueryServiceConfigW(service, nullptr, 0, &needed);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER ||
        needed < sizeof(QUERY_SERVICE_CONFIGW)) {
        return false;
    }
    std::vector<BYTE> storage(needed);
    auto *config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(storage.data());
    if (!QueryServiceConfigW(service, config, needed, &needed) ||
        !config->lpBinaryPathName) {
        return false;
    }
    if (wcscpy_s(out, out_count, config->lpBinaryPathName) != 0) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return false;
    }
    return true;
}

static bool normalize_service_image_path(const wchar_t *raw,
    wchar_t out[MAX_PATH]) {
    if (!raw || !raw[0] || !out) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return false;
    }

    wchar_t path[MAX_PATH] = {};
    const wchar_t *begin = raw;
    size_t length = wcslen(raw);
    if (raw[0] == L'"') {
        const wchar_t *end = wcschr(raw + 1, L'"');
        if (!end || end == raw + 1) {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        begin = raw + 1;
        length = (size_t)(end - begin);
    }
    if (!length || length >= _countof(path)) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return false;
    }
    if (wcsncpy_s(path, _countof(path), begin, length) != 0) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return false;
    }

    const wchar_t nt_prefix[] = L"\\??\\";
    if (_wcsnicmp(path, nt_prefix, _countof(nt_prefix) - 1) == 0)
        memmove(path, path + _countof(nt_prefix) - 1,
            (wcslen(path + _countof(nt_prefix) - 1) + 1) * sizeof(wchar_t));

    const wchar_t system_root_prefix[] = L"\\SystemRoot\\";
    if (_wcsnicmp(path, system_root_prefix,
            _countof(system_root_prefix) - 1) == 0) {
        wchar_t windows_dir[MAX_PATH] = {};
        const UINT windows_len = GetWindowsDirectoryW(
            windows_dir, _countof(windows_dir));
        if (!windows_len || windows_len >= _countof(windows_dir) ||
            swprintf_s(out, MAX_PATH, L"%s\\%s", windows_dir,
                path + _countof(system_root_prefix) - 1) < 0) {
            SetLastError(ERROR_PATH_NOT_FOUND);
            return false;
        }
        return true;
    }

    wchar_t expanded[MAX_PATH] = {};
    const DWORD expanded_len = ExpandEnvironmentStringsW(
        path, expanded, _countof(expanded));
    if (!expanded_len || expanded_len > _countof(expanded)) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return false;
    }
    const DWORD full_len = GetFullPathNameW(
        expanded, MAX_PATH, out, nullptr);
    if (!full_len || full_len >= MAX_PATH) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return false;
    }
    return true;
}

static bool is_system32_nvvhci_path(const wchar_t *raw_path,
    wchar_t normalized[MAX_PATH]) {
    if (!normalize_service_image_path(raw_path, normalized))
        return false;
    wchar_t windows_dir[MAX_PATH] = {};
    wchar_t system32_driver[MAX_PATH] = {};
    const UINT windows_len = GetWindowsDirectoryW(
        windows_dir, _countof(windows_dir));
    if (!windows_len || windows_len >= _countof(windows_dir) ||
        swprintf_s(system32_driver, _countof(system32_driver),
            L"%s\\System32\\drivers\\nvvhci.sys", windows_dir) < 0) {
        return false;
    }
    return _wcsicmp(normalized, system32_driver) == 0;
}

// Replace the on-disk driver atomically, but only with a complete embedded
// payload. A failed write leaves the current driver file untouched.
static bool install_or_update_signed_driver(bool defer_until_reboot = false) {
    post_driver_log("Preparando pacote do driver...");
    init_install_log();

    // Install to %ProgramData%\BrasaCheats\nvvhci.sys (not System32).
    wchar_t brasa_dir[MAX_PATH] = {};
    wchar_t sys_path[MAX_PATH] = {};
    // For deferred updates the running service holds a lock on sys_path, so
    // the new image is staged to sys_path.next instead and the service
    // ImagePath is updated to point there. After reboot the service loads from
    // .next; the following clean-start run consolidates back to sys_path.
    wchar_t sys_path_next[MAX_PATH] = {};
    {
        wchar_t pd[MAX_PATH] = {};
        const DWORD exp = ExpandEnvironmentStringsW(L"%ProgramData%", pd, _countof(pd));
        if (!exp || exp >= _countof(pd) ||
            swprintf_s(brasa_dir, _countof(brasa_dir), L"%s\\BrasaCheats", pd) < 0 ||
            swprintf_s(sys_path, _countof(sys_path),
                L"%s\\nvvhci.sys", brasa_dir) < 0 ||
            swprintf_s(sys_path_next, _countof(sys_path_next),
                L"%s\\nvvhci.sys.next", brasa_dir) < 0) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            log_driver_identity("[DRIVER] cannot construct driver install path");
            return false;
        }
    }
    if (!ensure_directory(brasa_dir)) {
        const DWORD error = GetLastError();
        log_driver_identity("[DRIVER] cannot create ProgramData driver directory win32=%lu",
            error);
        SetLastError(error ? error : ERROR_PATH_NOT_FOUND);
        return false;
    }

    // Idempotency: if the .sys is already here and the service already points to
    // this exact path, there is nothing to do.
    if (!defer_until_reboot &&
        GetFileAttributesW(sys_path) != INVALID_FILE_ATTRIBUTES) {
        SC_HANDLE scm_id = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
        if (scm_id) {
            SC_HANDLE svc_id = OpenServiceW(scm_id, DRIVER_SERVICE, SERVICE_QUERY_CONFIG);
            if (svc_id) {
                BYTE cfg_buf[2048] = {};
                DWORD needed = 0;
                if (QueryServiceConfigW(svc_id, (QUERY_SERVICE_CONFIGW*)cfg_buf,
                        sizeof(cfg_buf), &needed)) {
                    wchar_t img[MAX_PATH] = {};
                    wchar_t normalized_img[MAX_PATH] = {};
                    const wchar_t *raw_img =
                        ((QUERY_SERVICE_CONFIGW*)cfg_buf)->lpBinaryPathName;
                    if (raw_img &&
                        wcscpy_s(img, _countof(img), raw_img) == 0 &&
                        normalize_service_image_path(img, normalized_img) &&
                        _wcsicmp(normalized_img, sys_path) == 0) {
                        log_driver_identity(
                            "[DRIVER] idempotent: nvvhci already at correct path; skipping reinstall");
                        log_install("[install] idempotent: nvvhci already installed at %ls", sys_path);
                        CloseServiceHandle(svc_id);
                        CloseServiceHandle(scm_id);
                        return true;
                    }
                }
                CloseServiceHandle(svc_id);
            }
            CloseServiceHandle(scm_id);
        }
    }

    wchar_t temp_path[MAX_PATH] = {};
    if (swprintf_s(temp_path, _countof(temp_path), L"%s.%lu.%lu.tmp",
            sys_path, (unsigned long)GetCurrentProcessId(),
            (unsigned long)GetTickCount()) < 0) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        log_driver_identity("[DRIVER] cannot construct staging path");
        return false;
    }
    log_install("[install] staging driver to %ls", temp_path);

    HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(110), RT_RCDATA);
    if (!resource) {
        log_driver_identity("[DRIVER] signed driver resource 110 missing win32=%lu",
            GetLastError());
        return false;
    }
    HGLOBAL loaded = LoadResource(nullptr, resource);
    const DWORD size = SizeofResource(nullptr, resource);
    const void *data = loaded ? LockResource(loaded) : nullptr;
    if (!data || !size) {
        SetLastError(ERROR_RESOURCE_DATA_NOT_FOUND);
        log_driver_identity("[DRIVER] signed driver resource 110 is empty");
        return false;
    }

    HANDLE file = CreateFileW(temp_path, GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        log_driver_identity("[DRIVER] cannot stage driver %ls win32=%lu",
            temp_path, GetLastError());
        return false;
    }

    DWORD written = 0;
    BOOL write_ok = WriteFile(file, data, size, &written, nullptr);
    DWORD error = write_ok ? ERROR_SUCCESS : GetLastError();
    if (write_ok && written != size) {
        write_ok = FALSE;
        error = ERROR_WRITE_FAULT;
    }
    if (write_ok && !FlushFileBuffers(file)) {
        write_ok = FALSE;
        error = GetLastError();
    }
    CloseHandle(file);
    if (!write_ok) {
        DeleteFileW(temp_path);
        SetLastError(error);
        log_driver_identity("[DRIVER] staging write failed win32=%lu", error);
        return false;
    }

    {
        post_driver_log("Instalando cadeia de certificados...");
        if (!trust_install()) {
            const DWORD trust_error = GetLastError();
            log_driver_identity("[DRIVER] trust_install failed before driver install win32=%lu",
                trust_error);
            DeleteFileW(temp_path);
            SetLastError(trust_error ? trust_error : ERROR_ACCESS_DENIED);
            return false;
        }
        if (!trust_install_chain_from_image(temp_path)) {
            const DWORD trust_error = GetLastError();
            log_driver_identity("[DRIVER] embedded certificate chain install failed win32=%lu",
                trust_error);
            DeleteFileW(temp_path);
            SetLastError(trust_error ? trust_error : ERROR_INVALID_DATA);
            return false;
        }

        post_driver_log("Verificando driver assinado...");
        char verify_msg[256] = {};
        if (trust_verify(temp_path, verify_msg, sizeof(verify_msg))) {
            log_driver_identity("[DRIVER] trust_verify OK for staged driver");
            log_install("[install] trust_verify OK staged=%ls", temp_path);
        } else {
            log_driver_identity(
                "[DRIVER] trust_verify failed: %s",
                verify_msg[0] ? verify_msg : "unknown");
            log_install("[install] trust_verify FAIL: %s", verify_msg[0] ? verify_msg : "unknown");
            DeleteFileW(temp_path);
            SetLastError(TRUST_E_SUBJECT_NOT_TRUSTED);
            return false;
        }
    }

    post_driver_log("Instalando driver assinado...");
    // For deferred updates the running service holds sys_path; stage to .next.
    const wchar_t *dest_path = defer_until_reboot ? sys_path_next : sys_path;
    if (defer_until_reboot)
        DeleteFileW(sys_path_next); // remove any stale .next from a previous attempt
    if (!MoveFileExW(temp_path, dest_path,
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = GetLastError();
        DeleteFileW(temp_path);
        SetLastError(error);
        log_driver_identity("[DRIVER] atomic driver replacement failed dest=%ls win32=%lu", dest_path, error);
        log_install("[install] MoveFileEx FAIL win32=%lu", error);
        return false;
    }
    log_driver_identity("[DRIVER] installed signed nvvhci.sys (%lu bytes) to %ls", size, dest_path);
    log_install("[install] nvvhci.sys written to %ls (%lu bytes)", dest_path, size);

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) {
        log_driver_identity("[DRIVER] OpenSCManager for install failed win32=%lu", GetLastError());
        return false;
    }
    if (defer_until_reboot) {
        SC_HANDLE service = OpenServiceW(scm, DRIVER_SERVICE,
            SERVICE_CHANGE_CONFIG | SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
        if (!service) {
            const DWORD service_error = GetLastError();
            log_driver_identity(
                "[DRIVER] deferred migration: OpenService failed win32=%lu",
                service_error);
            CloseServiceHandle(scm);
            SetLastError(service_error);
            return false;
        }
        wchar_t old_image_raw[MAX_PATH] = {};
        wchar_t old_image_normalized[MAX_PATH] = {};
        if (!query_service_image_path(
                service, old_image_raw, _countof(old_image_raw))) {
            const DWORD service_error = GetLastError();
            log_driver_identity(
                "[DRIVER] deferred migration: cannot read ImagePath win32=%lu",
                service_error);
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            SetLastError(service_error ? service_error : ERROR_INVALID_DATA);
            return false;
        }
        if (!normalize_service_image_path(old_image_raw, old_image_normalized)) {
            const DWORD service_error = GetLastError();
            log_driver_identity(
                "[DRIVER] deferred migration: unsupported existing ImagePath win32=%lu",
                service_error);
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            SetLastError(service_error ? service_error : ERROR_INVALID_DATA);
            return false;
        }
        SERVICE_STATUS status = {};
        if (!QueryServiceStatus(service, &status) ||
            status.dwCurrentState != SERVICE_RUNNING) {
            DWORD service_error = GetLastError();
            if (!service_error) service_error = ERROR_SERVICE_NOT_ACTIVE;
            log_driver_identity(
                "[DRIVER] deferred migration: expected running service state=%lu win32=%lu",
                status.dwCurrentState, service_error);
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            SetLastError(service_error);
            return false;
        }
        if (is_system32_nvvhci_path(old_image_raw, old_image_normalized)) {
            log_driver_identity(
                "[DRIVER] deferred migration refused for System32 ImagePath; "
                "stop the verified service and migrate in place");
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            SetLastError(ERROR_BUSY);
            return false;
        }
        if (!ChangeServiceConfigW(service, SERVICE_NO_CHANGE, SERVICE_DEMAND_START,
                SERVICE_NO_CHANGE, dest_path, nullptr, nullptr, nullptr,
                nullptr, nullptr, nullptr)) {
            const DWORD service_error = GetLastError();
            log_driver_identity(
                "[DRIVER] deferred migration: ImagePath/Start update failed win32=%lu",
                service_error);
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            SetLastError(service_error);
            return false;
        }
        log_driver_identity(
            "[DRIVER] deferred migration: build %u staged at %ls; ImagePath updated, current image left running",
            (unsigned)RTCIO_BUILD_ID, dest_path);
        log_install(
            "[install] deferred migration: build=%u path=%ls Start=demand; reboot required",
            (unsigned)RTCIO_BUILD_ID, dest_path);
        CloseServiceHandle(service);
        CloseServiceHandle(scm);
        return true;
    }

    // Keep the existing service identity, but only change its ImagePath after
    // the service is stopped. A System32 migration must never replace a file
    // while its image is loaded.
    SC_HANDLE service = OpenServiceW(scm, DRIVER_SERVICE,
        SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG);
    if (service) {
        SERVICE_STATUS status = {};
        if (!QueryServiceStatus(service, &status)) {
            const DWORD service_error = GetLastError();
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            SetLastError(service_error);
            return false;
        }
        if (status.dwCurrentState != SERVICE_STOPPED) {
            log_driver_identity(
                "[DRIVER] migration refused: service must be stopped first state=%lu",
                status.dwCurrentState);
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            SetLastError(ERROR_SERVICE_CANNOT_ACCEPT_CTRL);
            return false;
        }

        wchar_t old_image_raw[MAX_PATH] = {};
        wchar_t old_image_normalized[MAX_PATH] = {};
        if (!query_service_image_path(
                service, old_image_raw, _countof(old_image_raw))) {
            const DWORD service_error = GetLastError();
            log_driver_identity(
                "[DRIVER] migration refused: cannot read existing ImagePath win32=%lu",
                service_error);
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            SetLastError(service_error ? service_error : ERROR_INVALID_DATA);
            return false;
        }
        if (!normalize_service_image_path(old_image_raw, old_image_normalized)) {
            const DWORD service_error = GetLastError();
            log_driver_identity(
                "[DRIVER] migration refused: unsupported existing ImagePath win32=%lu",
                service_error);
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            SetLastError(service_error ? service_error : ERROR_INVALID_DATA);
            return false;
        }
        const bool old_is_system32 = is_system32_nvvhci_path(
            old_image_raw, old_image_normalized);

        if (!ChangeServiceConfigW(service, SERVICE_NO_CHANGE,
                SERVICE_DEMAND_START, SERVICE_NO_CHANGE, sys_path,
                nullptr, nullptr, nullptr, nullptr, nullptr, nullptr)) {
            const DWORD service_error = GetLastError();
            log_driver_identity(
                "[DRIVER] migration aborted: ImagePath update failed win32=%lu",
                service_error);
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            SetLastError(service_error);
            return false;
        }
        log_driver_identity(
            "[DRIVER] migration: ImagePath updated to canonical path=%ls",
            sys_path);

        if (old_is_system32 &&
            _wcsicmp(old_image_normalized, sys_path) != 0) {
            const DWORD attributes = GetFileAttributesW(old_image_normalized);
            const DWORD attributes_error = attributes == INVALID_FILE_ATTRIBUTES
                ? GetLastError() : ERROR_SUCCESS;
            const bool old_file_absent = attributes == INVALID_FILE_ATTRIBUTES &&
                (attributes_error == ERROR_FILE_NOT_FOUND ||
                 attributes_error == ERROR_PATH_NOT_FOUND);
            const bool old_file_removed = old_file_absent ||
                (attributes != INVALID_FILE_ATTRIBUTES &&
                 DeleteFileW(old_image_normalized));
            if (!old_file_removed) {
                const DWORD file_error = attributes == INVALID_FILE_ATTRIBUTES
                    ? attributes_error : GetLastError();
                if (!ChangeServiceConfigW(service, SERVICE_NO_CHANGE,
                        SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, old_image_raw,
                        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr)) {
                    log_driver_identity(
                        "[DRIVER] migration rollback failed after old-file removal error "
                        "path=%ls file_win32=%lu rollback_win32=%lu",
                        old_image_normalized, file_error, GetLastError());
                } else {
                    log_driver_identity(
                        "[DRIVER] migration ImagePath rolled back after old-file removal error");
                }
                log_driver_identity(
                    "[DRIVER] migration: old System32 driver removal failed path=%ls win32=%lu",
                    old_image_normalized, file_error);
                CloseServiceHandle(service);
                CloseServiceHandle(scm);
                SetLastError(file_error ? file_error : ERROR_ACCESS_DENIED);
                return false;
            }
        }
        if (old_is_system32) {
            log_driver_identity(
                "[DRIVER] migration: removed old System32 driver path=%ls",
                old_image_normalized);
            log_install(
                "[install] migration: old System32 driver removed path=%ls",
                old_image_normalized);
        }
        log_install("[install] ImagePath updated to canonical ProgramData path=%ls",
            sys_path);
        CloseServiceHandle(service);
        CloseServiceHandle(scm);
        return true;
    }

    const DWORD open_error = GetLastError();
    if (open_error != ERROR_SERVICE_DOES_NOT_EXIST) {
        log_driver_identity(
            "[DRIVER] OpenService for ImagePath migration failed win32=%lu",
            open_error);
        CloseServiceHandle(scm);
        SetLastError(open_error);
        return false;
    }

    service = CreateServiceW(scm, DRIVER_SERVICE, L"nvvhci",
        SERVICE_ALL_ACCESS, SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START,
        SERVICE_ERROR_NORMAL, sys_path, nullptr, nullptr, nullptr,
        nullptr, nullptr);
    if (!service) {
        const DWORD create_err = GetLastError();
        log_driver_identity("[DRIVER] CreateService failed win32=%lu", create_err);
        log_install("[install] CreateService FAIL win32=%lu path=%ls", create_err, sys_path);
        CloseServiceHandle(scm);
        return false;
    }
    log_driver_identity("[DRIVER] created nvvhci service path=%ls", sys_path);
    log_install("[install] CreateService OK path=%ls", sys_path);
    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return true;
}

// ------------------------------------------------------- stale device alias
// A previous nvvhci unload can leave \DosDevices\NvvHci behind, still pointing
// at the dead \Device\NvvHci. Every later StartService then fails with 183
// (ERROR_ALREADY_EXISTS) until somebody deletes the orphan link by hand.
// ------------------------------------------------- wedged service (STOP_PENDING)
// A legacy driver enters STOP_PENDING the moment Windows begins unloading it,
// and that unload only finishes once every open handle to \\.\NvvHci is closed.
// An overlay that outlived its loader - or a copy killed while another one kept
// running - therefore pins the service in STOP_PENDING, every later StartService
// fails with 1053/1460, and the loader reports a driver that "does not exist"
// (win32=2) because the device object went away with the unload. None of that
// needs a reboot: the orphans are our own payload, and ending them lets the
// pending unload complete.
static void log_service_status_detail(const char *tag) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return;
    SC_HANDLE service = OpenServiceW(scm, DRIVER_SERVICE, SERVICE_QUERY_STATUS);
    if (service) {
        SERVICE_STATUS st = {};
        if (QueryServiceStatus(service, &st))
            log_driver_identity(
                "[DRIVER] %s service=%ls state=%lu win32_exit=%lu specific_exit=%lu "
                "checkpoint=%lu wait_hint=%lu controls=0x%08lX",
                tag, DRIVER_SERVICE, st.dwCurrentState, st.dwWin32ExitCode,
                st.dwServiceSpecificExitCode, st.dwCheckPoint, st.dwWaitHint,
                st.dwControlsAccepted);
        CloseServiceHandle(service);
    }
    CloseServiceHandle(scm);
}

// Only the runtime payloads this loader spawns are ended; nothing else is touched.
static int terminate_orphan_runtime(void) {
    static const wchar_t *const names[] = {
        L"brasamain.exe", L"RobRunPort.exe", L"brasamain64.exe"
    };
    const DWORD self = GetCurrentProcessId();
    int killed = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W e = {}; e.dwSize = sizeof(e);
    if (Process32FirstW(snap, &e)) do {
        if (e.th32ProcessID == self) continue;
        for (size_t i = 0; i < _countof(names); ++i) {
            if (_wcsicmp(e.szExeFile, names[i]) != 0) continue;
            HANDLE proc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE,
                e.th32ProcessID);
            if (!proc) {
                log_driver_identity(
                    "[DRIVER] recovery: orphan %ls pid=%lu cannot be opened win32=%lu",
                    e.szExeFile, e.th32ProcessID, GetLastError());
                break;
            }
            if (TerminateProcess(proc, ERROR_CANCELLED)) {
                WaitForSingleObject(proc, 4000);
                log_driver_identity("[DRIVER] recovery: ended orphan %ls pid=%lu",
                    e.szExeFile, e.th32ProcessID);
                ++killed;
            }
            CloseHandle(proc);
            break;
        }
    } while (Process32NextW(snap, &e));
    CloseHandle(snap);
    return killed;
}

// Returns true when the service is no longer pending, whatever it settled on.
static bool recover_pending_service(int pending_state) {
    log_service_status_detail("pending");
    const int killed = terminate_orphan_runtime();
    log_driver_identity("[DRIVER] recovery: orphan cleanup ended=%d starting_pending=%d",
        killed, pending_state == 5 ? 1 : 0);

    const DWORD began = GetTickCount();
    do {
        if (query_service_state(DRIVER_SERVICE) != 4) break;
        Sleep(100);
    } while (GetTickCount() - began < 8000);
    int state = query_service_state(DRIVER_SERVICE);
    log_service_status_detail("after orphan cleanup");
    log_driver_identity("[DRIVER] recovery: state after cleanup=%d", state);

    if (state == 4) {
        // Never issue SERVICE_CONTROL_STOP: signed build 4090 bugchecks 0xE1
        // in nt!IopLoadUnloadDriver when its unload runs. A STOP_PENDING state
        // left by an older image is cleared by Windows on the next reboot.
        log_driver_identity(
            "[DRIVER] recovery: stop-pending service left untouched; reboot required to clear state");
    }
    return state != 4 && state != 5;
}

static void clear_stale_device_symlink(void) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return;

    typedef LONG (NTAPI *PFN_NtOpenSymbolicLinkObject)(PHANDLE, ACCESS_MASK, PVOID);
    typedef LONG (NTAPI *PFN_NtMakeTemporaryObject)(HANDLE);
    typedef LONG (NTAPI *PFN_NtClose)(HANDLE);
    const auto pOpen = (PFN_NtOpenSymbolicLinkObject)
        GetProcAddress(ntdll, "NtOpenSymbolicLinkObject");
    const auto pTemp = (PFN_NtMakeTemporaryObject)
        GetProcAddress(ntdll, "NtMakeTemporaryObject");
    const auto pClose = (PFN_NtClose)GetProcAddress(ntdll, "NtClose");
    if (!pOpen || !pTemp || !pClose) return;

    struct LinkName { USHORT Length; USHORT MaximumLength; PWSTR Buffer; };
    struct LinkAttributes {
        ULONG Length; HANDLE RootDirectory; LinkName *ObjectName;
        ULONG Attributes; PVOID SecurityDescriptor; PVOID SecurityQoS;
    };

    /* Remove both the retired and current alias so a stale symlink left by an
     * older image cannot make the next StartService fail with error 183. */
    const wchar_t *aliases[] = { L"\\DosDevices\\RtcIo", L"\\DosDevices\\NvvHci" };
    for (size_t i = 0; i < _countof(aliases); ++i) {
        wchar_t name[64] = {};
        wcsncpy_s(name, _countof(name), aliases[i], _TRUNCATE);
        LinkName link_name = {};
        link_name.Length = (USHORT)(wcslen(name) * sizeof(wchar_t));
        link_name.MaximumLength = (USHORT)(link_name.Length + sizeof(wchar_t));
        link_name.Buffer = name;

        LinkAttributes attributes = {};
        attributes.Length = sizeof(attributes);
        attributes.ObjectName = &link_name;
        attributes.Attributes = 0x40; // OBJ_CASE_INSENSITIVE

        HANDLE link = nullptr;
        const LONG open_status = pOpen(&link, 0x00010000u /* DELETE */, &attributes);
        if (open_status != 0) continue; // absent or already cleaned: nothing to do

        const LONG delete_status = pTemp(link);
        pClose(link);
        log_driver_identity(
            "[DRIVER] stale %ls alias removed status=0x%08lX",
            aliases[i], (unsigned long)delete_status);
    }
}

// Start the already-installed, already-signed service without writing anything.
// Safe while the game is open: it only loads the image that is on disk. This is
// the recovery path for a stopped service (reboot, previous unload), which used
// to leave an overlay launched after the game entirely blind.
static bool start_installed_driver_only(void) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        log_driver_identity("[DRIVER] start-only: OpenSCManager failed win32=%lu",
            GetLastError());
        return false;
    }
    SC_HANDLE service = OpenServiceW(scm, DRIVER_SERVICE,
        SERVICE_START | SERVICE_QUERY_STATUS);
    if (!service) {
        log_driver_identity(
            "[DRIVER] start-only: service=%ls unavailable win32=%lu",
            DRIVER_SERVICE, GetLastError());
        CloseServiceHandle(scm);
        return false;
    }
    SERVICE_STATUS status = {};
    QueryServiceStatus(service, &status);
    if (status.dwCurrentState != SERVICE_RUNNING) {
        post_driver_log("Iniciando servico do driver instalado...");
        clear_stale_device_symlink();
        if (!StartServiceW(service, 0, nullptr)) {
            DWORD error = GetLastError();
            if (error == ERROR_ALREADY_EXISTS) {
                Sleep(200);
                clear_stale_device_symlink();
                if (StartServiceW(service, 0, nullptr)) error = 0;
                else error = GetLastError();
            }
            if (error == ERROR_DRIVER_FAILED_PRIOR_UNLOAD) {
                log_driver_identity(
                    "[DRIVER] start-only: previous driver image still resident win32=%lu; waiting for unload",
                    error);
                const DWORD deadline = GetTickCount() + 5000;
                do {
                    Sleep(500);
                    clear_stale_device_symlink();
                    if (StartServiceW(service, 0, nullptr)) { error = 0; break; }
                    error = GetLastError();
                    log_driver_identity("[DRIVER] start-only: StartService retry win32=%lu", error);
                } while (error == ERROR_DRIVER_FAILED_PRIOR_UNLOAD &&
                         GetTickCount() < deadline);
            }
            if (error && error != ERROR_SERVICE_ALREADY_RUNNING) {
                if (error == ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION) {
                    log_driver_identity(
                        "[DRIVER] start-only: Windows application-control policy blocked %ls (win32=%lu)",
                        DRIVER_SERVICE, error);
                }
                log_driver_identity(
                    "[DRIVER] start-only: StartService=%ls failed win32=%lu",
                    DRIVER_SERVICE, error);
                CloseServiceHandle(service);
                CloseServiceHandle(scm);
                SetLastError(error);
                return false;
            }
        }
        for (int _wi = 0; _wi < 20; _wi++) {
            Sleep(500);
            if (!QueryServiceStatus(service, &status)) break;
            if (status.dwCurrentState == SERVICE_RUNNING) break;
        }
    }
    const bool running = status.dwCurrentState == SERVICE_RUNNING;
    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    if (!running) {
        log_driver_identity(
            "[DRIVER] start-only: service=%ls did not reach RUNNING state=%lu",
            DRIVER_SERVICE, status.dwCurrentState);
        SetLastError(ERROR_SERVICE_NOT_ACTIVE);
        return false;
    }
    const bool match = driver_version_matches();
    log_driver_identity(
        "[DRIVER] start-only: service=%ls running device_match=%s",
        DRIVER_SERVICE, match ? "yes" : "no");
    if (!match && g_last_driver_version_responded &&
        g_last_driver_abi_rtcio &&
        g_last_driver_version.build_id != RTCIO_BUILD_ID) {
        if (install_or_update_signed_driver(true)) {
            g_driver_reboot_required = true;
            post_driver_log("Driver 4103 staged; reboot required before it can load.");
            log_driver_identity(
                "[DRIVER] start-only: old build %u left running; build %u configured for next boot",
                (unsigned)g_last_driver_version.build_id,
                (unsigned)RTCIO_BUILD_ID);
            SetLastError(ERROR_SUCCESS_REBOOT_REQUIRED);
            return false;
        }
    }
    if (!match) SetLastError(ERROR_REVISION_MISMATCH);
    return match;
}

// Install (or repair) the signed nvvhci driver and start its service. Query the
// running image's VERSION first: mismatched builds are only deferred when safe,
// while only the expected build may be stopped for an in-place swap.
// Unknown active providers are refused; no image is replaced while the game runs.
static bool start_signed_driver(void) {
    g_driver_reboot_required = false;
    post_driver_log("Verificando cadeia de certificados...");
    if (!trust_install()) {
        const DWORD error = GetLastError();
        log_driver_identity("[DRIVER] trust_install failed win32=%lu", error);
        SetLastError(error ? error : ERROR_ACCESS_DENIED);
        return false;
    }

    int service_state = query_service_state(DRIVER_SERVICE);
    if (find_process(GAME_EXE)) {
        if (service_state == 1) {
            post_driver_log("Jogo ja esta aberto; iniciando apenas o driver instalado...");
            if (start_installed_driver_only()) return true;
            if (g_driver_reboot_required) {
                SetLastError(ERROR_SUCCESS_REBOOT_REQUIRED);
                return false;
            }
            log_driver_identity(
                "[DRIVER] start-only path failed win32=%lu with %ls running",
                GetLastError(), GAME_EXE);
        }
        log_driver_identity(
            "[DRIVER] refusing driver work: %ls is already running", GAME_EXE);
        SetLastError(ERROR_BUSY);
        return false;
    }

    if (service_state == 4 || service_state == 5) {
        log_driver_identity(
            "[DRIVER] waiting for nvvhci service transition state=%d",
            service_state);
        const DWORD pending_started = GetTickCount();
        do {
            Sleep(100);
            service_state = query_service_state(DRIVER_SERVICE);
        } while ((service_state == 4 || service_state == 5) &&
                 GetTickCount() - pending_started < 15000);
        if (service_state == 4 || service_state == 5) {
            log_driver_identity(
                "[DRIVER] nvvhci service remained pending state=%d",
                service_state);
            if (recover_pending_service(service_state)) {
                service_state = query_service_state(DRIVER_SERVICE);
                log_driver_identity(
                    "[DRIVER] recovery settled nvvhci state=%d; continuing",
                    service_state);
            }
        }
        if (service_state == 4 || service_state == 5) {
            log_driver_identity(
                "[DRIVER] nvvhci is wedged in state=%d; a reboot is required",
                service_state);
            SetLastError(ERROR_SERVICE_REQUEST_TIMEOUT);
            return false;
        }
    }

    if (service_state == 0) {
        KDRV_VERSION_INFO activeVersion = {};
        DWORD versionError = ERROR_SUCCESS, versionBytes = 0;
        const bool versionResponded = query_driver_version(
            &activeVersion, &versionError, &versionBytes);
        g_last_driver_version = activeVersion;
        g_last_driver_version_error = versionError;
        g_last_driver_version_bytes = versionBytes;
        g_last_driver_version_responded = versionResponded;
        if (!versionResponded || !g_last_driver_abi_rtcio) {
            log_driver_identity(
                "[DRIVER] migration refused: running service did not answer NvvHci VERSION win32=%lu bytes=%lu",
                versionError, versionBytes);
            SetLastError(versionResponded ? ERROR_REVISION_MISMATCH :
                (versionError ? versionError : ERROR_SERVICE_NOT_ACTIVE));
            return false;
        }
        log_driver_identity(
            "[DRIVER] migration VERSION query: loaded_build=%u expected_build=%u",
            (unsigned)activeVersion.build_id, (unsigned)RTCIO_BUILD_ID);
        if (activeVersion.build_id != RTCIO_BUILD_ID) {
            if (!install_or_update_signed_driver(true)) {
                const DWORD error = GetLastError();
                log_driver_identity(
                    "[DRIVER] reboot migration staging failed win32=%lu", error);
                SetLastError(error);
                return false;
            }
            g_driver_reboot_required = true;
            post_driver_log("Driver 4103 staged; reboot required before it can load.");
            log_driver_identity(
                "[DRIVER] old build %u left running; build %u configured for next boot",
                (unsigned)activeVersion.build_id, (unsigned)RTCIO_BUILD_ID);
            SetLastError(ERROR_SUCCESS_REBOOT_REQUIRED);
            return false;
        }

        DWORD stop_error = ERROR_SUCCESS;
        const StopResult stopped = stop_service_once(DRIVER_SERVICE, &stop_error);
        if (stopped != STOP_OK) {
            log_driver_identity(
                "[DRIVER] verified build %u could not be stopped in place result=%s win32=%lu",
                (unsigned)activeVersion.build_id, stop_result_name(stopped),
                stop_error);
            SetLastError(stop_error ? stop_error : ERROR_SERVICE_REQUEST_TIMEOUT);
            return false;
        }
        service_state = query_service_state(DRIVER_SERVICE);
        if (service_state != 1) {
            log_driver_identity(
                "[DRIVER] verified build stop did not settle to STOPPED state=%d",
                service_state);
            SetLastError(ERROR_SERVICE_REQUEST_TIMEOUT);
            return false;
        }
    } else if (service_state == 3) {
        log_driver_identity(
            "[DRIVER] refusing replacement with unverified service state=%d",
            service_state);
        SetLastError(ERROR_ACCESS_DENIED);
        return false;
    }

    if (!install_or_update_signed_driver()) {
        const DWORD error = GetLastError();
        log_driver_identity("[DRIVER] signed payload install/update failed win32=%lu",
            error);
        SetLastError(error);
        return false;
    }

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        const DWORD error = GetLastError();
        log_driver_identity("[DRIVER] signed path: OpenSCManager failed win32=%lu",
            error);
        SetLastError(error);
        return false;
    }
    SC_HANDLE service = OpenServiceW(scm, DRIVER_SERVICE,
        SERVICE_START | SERVICE_QUERY_STATUS);
    if (!service) {
        const DWORD error = GetLastError();
        log_driver_identity("[DRIVER] signed path: service=%ls unavailable win32=%lu",
            DRIVER_SERVICE, error);
        CloseServiceHandle(scm);
        SetLastError(error);
        return false;
    }

    SERVICE_STATUS status = {};
    QueryServiceStatus(service, &status);
    const DWORD initial_state = status.dwCurrentState;
    if (initial_state != SERVICE_RUNNING) {
        if (find_process(GAME_EXE)) {
            log_driver_identity(
                "[DRIVER] refusing service start: %ls appeared before StartService",
                GAME_EXE);
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            SetLastError(ERROR_BUSY);
            return false;
        }
        post_driver_log("Iniciando servico do driver...");
        clear_stale_device_symlink();
        if (!StartServiceW(service, 0, nullptr)) {
            DWORD start_error = GetLastError();
            if (start_error == ERROR_ALREADY_EXISTS) {
                /* Stale \DosDevices\NvvHci symlink ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â‚¬Å¡Ã‚Â¬ÃƒÂ¢Ã¢â€šÂ¬Ã‚Â driver handles it now,
                   but older builds may still leave one.  Retry once. */
                Sleep(200);
                clear_stale_device_symlink();
                if (!StartServiceW(service, 0, nullptr))
                    start_error = GetLastError();
                else
                    start_error = 0;
            }
            if (start_error == ERROR_DRIVER_FAILED_PRIOR_UNLOAD) {
                /* A prior image is still resident. Retry only this transient
                 * unload condition; policy blocks such as 4551 are terminal. */
                log_driver_identity(
                    "[DRIVER] signed path: previous driver image still resident win32=%lu; waiting for unload",
                    start_error);
                const DWORD unload_deadline = GetTickCount() + 5000;
                do {
                    Sleep(500);
                    clear_stale_device_symlink();
                    if (StartServiceW(service, 0, nullptr)) { start_error = 0; break; }
                    start_error = GetLastError();
                    log_driver_identity(
                        "[DRIVER] signed path: StartService retry win32=%lu",
                        start_error);
                } while (start_error == ERROR_DRIVER_FAILED_PRIOR_UNLOAD &&
                         GetTickCount() < unload_deadline);
            }
            if (start_error != 0 && start_error != ERROR_SERVICE_ALREADY_RUNNING) {
                if (start_error == ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION) {
                    log_driver_identity(
                        "[DRIVER] Windows application-control policy blocked %ls (win32=%lu)",
                        DRIVER_SERVICE, start_error);
                }
                log_driver_identity(
                    "[DRIVER] signed path: StartService=%ls failed win32=%lu",
                    DRIVER_SERVICE, start_error);
                CloseServiceHandle(service);
                CloseServiceHandle(scm);
                SetLastError(start_error);
                return false;
            }
        }
        for (int _wi = 0; _wi < 20; _wi++) {
            Sleep(500);
            if (!QueryServiceStatus(service, &status)) break;
            if (status.dwCurrentState == SERVICE_RUNNING) break;
        }
    }
    const bool service_running = status.dwCurrentState == SERVICE_RUNNING;
    CloseServiceHandle(service);
    CloseServiceHandle(scm);

    if (!service_running) {
        log_driver_identity(
            "[DRIVER] signed path: service=%ls did not reach RUNNING state=%lu",
            DRIVER_SERVICE, status.dwCurrentState);
        SetLastError(ERROR_SERVICE_NOT_ACTIVE);
        return false;
    }
    bool match = driver_version_matches();
    DWORD verify_error = match ? ERROR_SUCCESS : GetLastError();
    log_driver_identity(
        "[DRIVER] signed path: service=%ls initial=%lu final=running device_match=%s build=%u",
        DRIVER_SERVICE, (unsigned long)initial_state, match ? "yes" : "no",
        (unsigned)g_last_driver_version.build_id);

    if (!match && verify_error == ERROR_REVISION_MISMATCH &&
        g_last_driver_version_responded && g_last_driver_abi_rtcio &&
        g_last_driver_version.build_id != RTCIO_BUILD_ID) {
        log_driver_identity(
            "[DRIVER] loaded build %u differs from expected %u; switching ImagePath without stopping",
            (unsigned)g_last_driver_version.build_id, (unsigned)RTCIO_BUILD_ID);
        if (install_or_update_signed_driver(true)) {
            g_driver_reboot_required = true;
            post_driver_log("Driver 4103 staged; reboot required before it can load.");
            SetLastError(ERROR_SUCCESS_REBOOT_REQUIRED);
            return false;
        }
        verify_error = GetLastError();
    }
    if (!match)
        SetLastError(verify_error ? verify_error : ERROR_SERVICE_NOT_ACTIVE);
    log_install("[install] start_signed_driver result=%s build=%u win32=%lu",
        match ? "OK" : "FAIL",
        (unsigned)g_last_driver_version.build_id,
        match ? 0UL : (unsigned long)(verify_error ? verify_error : GetLastError()));
    return match;
}

static DWORD find_process(const wchar_t *name);

static bool process_is_elevated(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;

    HANDLE token = nullptr;
    const BOOL opened = OpenProcessToken(process, TOKEN_QUERY, &token);
    CloseHandle(process);
    if (!opened) return false;

    TOKEN_ELEVATION elevation = {};
    DWORD returned = 0;
    const BOOL queried = GetTokenInformation(token, TokenElevation,
        &elevation, sizeof(elevation), &returned);
    CloseHandle(token);
    return queried && elevation.TokenIsElevated != 0;
}

static bool is_discord_executable(const wchar_t *name) {
    return _wcsicmp(name, L"Discord.exe") == 0 ||
        _wcsicmp(name, L"DiscordPTB.exe") == 0 ||
        _wcsicmp(name, L"DiscordCanary.exe") == 0;
}

static bool find_elevated_discord(DWORD *selected_pid, bool *any_running) {
    if (selected_pid) *selected_pid = 0;
    if (any_running) *any_running = false;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;

    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    DWORD first_pid = 0;
    DWORD elevated_pid = 0;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (!is_discord_executable(entry.szExeFile)) continue;
            if (any_running) *any_running = true;
            if (!first_pid) first_pid = entry.th32ProcessID;
            if (process_is_elevated(entry.th32ProcessID) &&
                (!elevated_pid || entry.th32ProcessID < elevated_pid))
                elevated_pid = entry.th32ProcessID;
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);

    if (selected_pid) *selected_pid = elevated_pid ? elevated_pid : first_pid;
    return elevated_pid != 0;
}

static bool request_signed_driver_start(DWORD *error_out) {
    if (error_out) *error_out = ERROR_SUCCESS;
    if (find_process(GAME_EXE)) {
        if (error_out) *error_out = ERROR_BUSY;
        return false;
    }
    const bool ok = start_signed_driver();
    if (error_out) *error_out = ok ? ERROR_SUCCESS : GetLastError();
    return ok;
}

static DWORD WINAPI driver_start_worker(LPVOID) {
    trust_set_stage_logger(post_driver_log);
    post_driver_log("Inicializando componentes do driver...");

    DWORD error = ERROR_SUCCESS;
    const bool ok = request_signed_driver_start(&error);
    if (!ok && error == ERROR_SUCCESS) error = GetLastError();

    g_driver_service_error = error;
    InterlockedExchange(&g_driver_start_result, ok ? 1 : -1);
    post_driver_log(ok ? "Servico do driver iniciado com sucesso"
                       : "O driver relatou um erro ao iniciar");
    trust_set_stage_logger(nullptr);
    return 0;
}

static bool prepare_runtime_payloads() {
    wchar_t temp[MAX_PATH] = {};
    const DWORD temp_len = GetTempPathW(_countof(temp), temp);
    if (!temp_len || temp_len >= _countof(temp)) {
        SetLastError(ERROR_PATH_NOT_FOUND);
        return false;
    }

    // GetTempFileName supplies a unique per-run path. Replace the empty file
    // with a directory so all embedded payloads stay outside the install folder.
    wchar_t unique_dir[MAX_PATH] = {};
    if (!GetTempFileNameW(temp, L"BCS", 0, unique_dir)) return false;
    if (!DeleteFileW(unique_dir) || !CreateDirectoryW(unique_dir, nullptr))
        return false;
    if (wcscpy_s(g_temp_runtime_dir, _countof(g_temp_runtime_dir), unique_dir) != 0) {
        RemoveDirectoryW(unique_dir);
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return false;
    }

    wchar_t recon_dir[MAX_PATH] = {};
    wchar_t stage_dir[MAX_PATH] = {};
    if (swprintf_s(recon_dir, _countof(recon_dir), L"%s\\recon", g_temp_runtime_dir) < 0 ||
        swprintf_s(stage_dir, _countof(stage_dir), L"%s\\recon\\stage21", g_temp_runtime_dir) < 0 ||
        swprintf_s(g_temp_overlay, _countof(g_temp_overlay),
                   L"%s\\brasamain.exe", stage_dir) < 0) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return false;
    }
    if (!ensure_directory(recon_dir) || !ensure_directory(stage_dir)) return false;

    if (!extract_resource(IDR_OVERLAY, g_temp_overlay))
        return false;
    return true;
}

static void cleanup_overlay_logs_in(const wchar_t *directory) {
    static const wchar_t *const names[] = {
        L"hotkeys.log", L"status.log", L"discord-overlay.log",
        L"weapon-diagnostic.log", L"recoil-input.log", L"crash.log",
        L"rig-name-mismatches.log", L"rig-mapping-missing.log"
    };
    if (!directory || !directory[0]) return;
    for (const wchar_t *name : names) {
        wchar_t path[MAX_PATH] = {};
        if (swprintf_s(path, _countof(path), L"%s\\%s",
                directory, name) >= 0)
            DeleteFileW(path);
    }
}

static void cleanup_temp_payloads(bool keep_overlay_runtime) {
    if (keep_overlay_runtime || !g_temp_runtime_dir[0]) return;

    if (g_temp_overlay[0]) DeleteFileW(g_temp_overlay);
    wchar_t recon_dir[MAX_PATH] = {};
    wchar_t stage_dir[MAX_PATH] = {};
    wchar_t log_path[MAX_PATH] = {};
    wchar_t reader_log_path[MAX_PATH] = {};
    if (swprintf_s(recon_dir, _countof(recon_dir), L"%s\\recon", g_temp_runtime_dir) >= 0 &&
        swprintf_s(stage_dir, _countof(stage_dir), L"%s\\recon\\stage21", g_temp_runtime_dir) >= 0 &&
        swprintf_s(log_path, _countof(log_path), L"%s\\recon\\stage21\\overlay.log", g_temp_runtime_dir) >= 0) {
        cleanup_overlay_logs_in(stage_dir);
        cleanup_overlay_logs_in(g_temp_runtime_dir);
        DeleteFileW(log_path);
        if (swprintf_s(reader_log_path, _countof(reader_log_path),
                L"%s\\recon\\live_verified_reader.log",
                g_temp_runtime_dir) >= 0)
            DeleteFileW(reader_log_path);
        /* Keep CoreRR.cfg out of TEMP: it now lives in LocalAppData. */
        RemoveDirectoryW(stage_dir);
        RemoveDirectoryW(recon_dir);
    }
    RemoveDirectoryW(g_temp_runtime_dir);
}

static void cleanup_loader_logs() {
    if (g_driver_log_path[0]) DeleteFileW(g_driver_log_path);
    wchar_t local[MAX_PATH] = {};
    wchar_t path[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr,
            SHGFP_TYPE_CURRENT, local))) {
        if (swprintf_s(path, _countof(path),
                L"%s\\BrasaCheats\\RobRunOverlay.log", local) >= 0)
            DeleteFileW(path);
        if (swprintf_s(path, _countof(path),
                L"%s\\BrasaCheats\\loadercf_trust.log", local) >= 0)
            DeleteFileW(path);
    }
    DeleteFileW(L"recon\\stage21\\overlay.log");
    DeleteFileW(L"recon\\live_verified_reader.log");
}

static DWORD find_process(const wchar_t *name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W e{}; e.dwSize = sizeof(e);
    DWORD pid = 0;
    if (Process32FirstW(snap, &e)) do {
        if (_wcsicmp(e.szExeFile, name) == 0) { pid = e.th32ProcessID; break; }
    } while (Process32NextW(snap, &e));
    CloseHandle(snap);
    return pid;
}

static void refresh_prereqs() {
    PrereqResult p = {};
    // Visual C++ 2015-2022 x64 runtime
    { HMODULE h = LoadLibraryW(L"vcruntime140.dll"); p.vcrt = h != nullptr; if (h) FreeLibrary(h); }
    // Windows Defender real-time protection disabled (or not installed)
    { DWORD v=0,cb=sizeof(v);
      LSTATUS st = RegGetValueW(HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows Defender\\Real-Time Protection",
        L"DisableRealtimeMonitoring",RRF_RT_REG_DWORD,nullptr,&v,&cb);
      p.defender = (st == ERROR_SUCCESS && v == 1) ||
                   (st == ERROR_FILE_NOT_FOUND) ||
                   (st == ERROR_PATH_NOT_FOUND); }
    // Game not running
    p.game_closed = find_process(GAME_EXE) == 0;
    p.last_ms = GetTickCount64();
    g_prereq = p;
}

static bool launch_overlay() {
    g_overlay_driver_gate_failed = false;
    // Second, independent tamper gate. Patching the login state machine alone
    // must not be enough to reach the payload: re-run the sweep and refuse here
    // too if the health token is degraded. Fails like an ordinary launch error.
    prot::tick(prot_log);
    if (!prot::health_ok()) {
        loader_log_line("[OVERLAY] launch blocked: tamper health check failed");
        return false;
    }

    /* Final device/build/self-test gate before the child overlay can open
     * \\.\NvvHci for movement IOCTLs. */
    if (!g_driver_ready || !driver_version_matches()) {
        g_overlay_driver_gate_failed = true;
        if (GetLastError() == ERROR_SUCCESS)
            SetLastError(ERROR_REVISION_MISMATCH);
        log_driver_identity("[DRIVER] refusing overlay launch: injection gate failed win32=%lu",
            GetLastError());
        loader_log_line("[OVERLAY] launch blocked: driver injection gate failed win32=%lu",
            GetLastError());
        return false;
    }

    // write user data to a temp file so overlay can read it
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    wchar_t udat[MAX_PATH]; swprintf_s(udat, L"%sbrasa_user.dat", tmp);
    char buf[1024];
    snprintf(buf, sizeof(buf), "%s\n%s\n%d\n%s\n",
             g_username, g_plan, g_days, g_avatar_url);
    HANDLE f = CreateFileW(udat, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD wr = 0; WriteFile(f, buf, (DWORD)strlen(buf), &wr, nullptr);
        CloseHandle(f);
    }

    STARTUPINFOW si{}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    // Pass the chosen menu key so the overlay uses it instead of hardcoded INSERT.
    // lpCommandLine's first token becomes argv[0] for the runtime; WinMain's lpCmdLine
    // receives everything after it, so the overlay sees "--menu-key=XX".
    wchar_t cmdline[64];
    swprintf_s(cmdline, L"rr --hk=%02X", (unsigned)g_menu_vk);
    if (!CreateProcessW(g_temp_overlay, cmdline, nullptr, nullptr, FALSE,
                        0, nullptr, g_temp_runtime_dir, &si, &pi)) {
        loader_log_line("[OVERLAY] CreateProcess failed win32=%lu", GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    g_overlay_proc = pi.hProcess;
    g_tel_overlay_pid = pi.dwProcessId;
    InterlockedExchange(&g_tel_overlay_active, 1);
    loader_log_line("[OVERLAY] started pid=%lu hotkey=0x%02X",
        (unsigned long)pi.dwProcessId, (unsigned)g_menu_vk);
    return true;
}

static void set_error(const char *title, const char *code,
                      const char *desc, const char *solution) {
    strcpy_s(g_error_title,    title);
    strcpy_s(g_error_code,     code);
    strcpy_s(g_error_desc,     desc);
    strcpy_s(g_error_solution, solution);
}

static void set_maintenance_error(const char *status, const char *message) {
    (void)status;
    set_error("Em manutencao", "MANUTENCAO",
        (message && message[0]) ? message :
            "Estamos realizando uma manutencao no servidor. O loader sera liberado assim que tudo estiver pronto.",
        "Fique atento ao nosso Discord para saber quando o servico voltar.");
}

static void set_driver_identity_error(DWORD serviceError) {
    g_driver_load_failed = true;
    char code[48] = {};
    char desc[256] = {};
    char solution[512] = {};
    const unsigned expected_build = !g_last_driver_version_responded
        ? (unsigned)RTCIO_BUILD_ID
        : (g_last_driver_abi_rtcio
            ? (unsigned)RTCIO_BUILD_ID : (unsigned)KDRV_BUILD_ID);
    const char *title = "Driver nao instalado";
    if (g_driver_reboot_required ||
        serviceError == ERROR_SUCCESS_REBOOT_REQUIRED) {
        strcpy_s(code, "DRIVER_REBOOT_REQUIRED");
        strcpy_s(desc,
            "O driver do Brasa Cheats foi atualizado, mas so funciona depois de reiniciar o computador.");
        strcpy_s(solution,
            "Feche o loader, reinicie o computador e abra o loader novamente.");
        log_driver_identity(
            "[DRIVER] reboot required: staged build=%u loaded build=%u",
            (unsigned)RTCIO_BUILD_ID, (unsigned)g_last_driver_version.build_id);
        set_error("Reinicie o computador", code, desc, solution);
        return;
    } else if (serviceError == ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION) {
        strcpy_s(code, "DRIVER_BLOCKED_BY_POLICY");
        strcpy_s(desc,
            "Uma politica de seguranca do Windows (WDAC/Device Guard) impediu o driver do Brasa Cheats de carregar.");
        strcpy_s(solution,
            "Feche o loader, reinicie o computador e abra o loader novamente. Se o erro continuar, abra um ticket no Discord e envie os logs para receber orientacao.");
        log_driver_identity(
            "[DRIVER] application-control policy blocked nvvhci.sys service_error=%lu",
            serviceError);
        title = "Driver bloqueado pelo Windows";
    } else if (g_last_driver_version_responded) {
        sprintf_s(code, "BUILD_ID_%08X", g_last_driver_version.build_id);
        sprintf_s(desc,
            "O driver instalado nao e compativel com esta versao do loader (esperado build %u, encontrado build %u).",
            expected_build, g_last_driver_version.build_id);
        strcpy_s(solution,
            "Reinicie o computador e abra o loader novamente. Se o erro continuar, envie os logs no ticket do Discord.");
        log_driver_identity("[DRIVER] identity mismatch expected_build=%u actual_build=%u text_sha256=%s service_error=%lu",
            expected_build, g_last_driver_version.build_id,
            g_last_driver_version.text_sha256, serviceError);
        title = "Driver incompativel";
    } else if (serviceError == ERROR_SERVICE_REQUEST_TIMEOUT ||
               serviceError == ERROR_TIMEOUT ||
               serviceError == ERROR_SERVICE_CANNOT_ACCEPT_CTRL) {
        strcpy_s(code, "DRIVER_STOP_PENDING");
        strcpy_s(desc,
            "O driver do Brasa Cheats ainda esta terminando uma operacao. Aguarde alguns segundos e tente novamente.");
        strcpy_s(solution,
            "Feche o jogo e outros loaders, aguarde 10 segundos e abra o loader novamente. Se continuar, reinicie o computador.");
        log_driver_identity(
            "[DRIVER] driver transition timed out service_error=%lu",
            serviceError);
        title = "Driver ainda finalizando";
    } else if (serviceError == ERROR_ACCESS_DENIED) {
        strcpy_s(code, "DRIVER_IMAGE_LOCKED");
        strcpy_s(desc,
            "O driver do Brasa Cheats esta em uso por outro programa e nao pode ser atualizado agora.");
        strcpy_s(solution,
            "Feche o jogo e qualquer loader aberto e tente novamente. Se continuar, reinicie o computador.");
        log_driver_identity(
            "[DRIVER] driver image replacement denied service_error=%lu",
            serviceError);
        title = "Driver em uso";
    } else {
        sprintf_s(code, "GET_VERSION_%08lX", g_last_driver_version_error);
        strcpy_s(desc,
            "Nao foi possivel instalar ou iniciar o driver do Brasa Cheats neste computador.");
        strcpy_s(solution,
            "Feche o jogo e outros loaders, abra o loader como Administrador e tente novamente. Se continuar, reinicie o computador e envie os logs no ticket do Discord.");
        log_driver_identity("[DRIVER] unavailable expected_build=%u actual_build=unavailable get_version_win32=%lu bytes=%lu service_error=%lu",
            expected_build, g_last_driver_version_error,
            g_last_driver_version_bytes, serviceError);
        title = "Driver nao instalado";
    }
    set_error(title, code, desc, solution);
}


// ---------------------------------------------------------------------------
// HWID
// ---------------------------------------------------------------------------
static void compute_hwid(char *out, int len) {
    wchar_t comp[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD sz = MAX_COMPUTERNAME_LENGTH + 1;
    GetComputerNameW(comp, &sz);
    DWORD vol = 0;
    GetVolumeInformationW(L"C:\\", nullptr, 0, &vol, nullptr, nullptr, nullptr, 0);
    int cpu[4] = {};
    __cpuid(cpu, 1);
    uint64_t h = 0x1337BABE4206969ULL;
    for (auto *p = comp; *p; ++p) h = h * 31ULL + (unsigned short)*p;
    h = h * 1000003ULL + vol;
    h = h * 999983ULL + (unsigned)cpu[0];
    snprintf(out, len, "%016llX", (unsigned long long)h);
}

// ---------------------------------------------------------------------------
// Credential storage (%APPDATA%\BrasaCheats\creds.bin  format: "user\npass")
// ---------------------------------------------------------------------------
static void get_creds_path(wchar_t *out, int len) {
    wchar_t appdata[MAX_PATH] = {};
    SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata);
    wchar_t dir[MAX_PATH];
    swprintf_s(dir, L"%s\\BrasaCheats", appdata);
    CreateDirectoryW(dir, nullptr);
    swprintf_s(out, len, L"%s\\creds.bin", dir);
}

static bool load_saved_creds(char *user, int ulen, char *pass, int plen) {
    wchar_t path[MAX_PATH]; get_creds_path(path, MAX_PATH);
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[256] = {}; DWORD rd = 0;
    ReadFile(f, buf, sizeof(buf)-1, &rd, nullptr);
    CloseHandle(f); buf[rd] = 0;
    char *nl = strchr(buf, '\n');
    if (!nl) return false;
    *nl = 0;
    strncpy_s(user, ulen, buf, _TRUNCATE);
    strncpy_s(pass, plen, nl+1, _TRUNCATE);
    // strip trailing whitespace from pass
    for (int i = (int)strlen(pass)-1; i >= 0 && (pass[i]=='\r'||pass[i]=='\n'); --i) pass[i]=0;
    return user[0] && pass[0];
}

static void save_creds(const char *user, const char *pass) {
    wchar_t path[MAX_PATH]; get_creds_path(path, MAX_PATH);
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    char buf[256]; int n = snprintf(buf, sizeof(buf), "%s\n%s", user, pass);
    DWORD wr = 0; WriteFile(f, buf, (DWORD)n, &wr, nullptr);
    CloseHandle(f);
}

// ---------------------------------------------------------------------------
// JSON helpers (no external lib)
// ---------------------------------------------------------------------------
static std::string jstr(const std::string &j, const char *k) {
    if (!k) return {};
    const std::string key = std::string("\"") + k + "\"";
    size_t p = j.find(key);
    if (p == std::string::npos) return {};
    p += key.size();
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t' ||
        j[p] == '\r' || j[p] == '\n')) ++p;
    if (p >= j.size() || j[p++] != ':') return {};
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t' ||
        j[p] == '\r' || j[p] == '\n')) ++p;
    if (p >= j.size() || j[p++] != '"') return {};

    std::string out;
    while (p < j.size()) {
        const unsigned char c = (unsigned char)j[p++];
        if (c == '"') return out;
        if (c != '\\') {
            out.push_back((char)c);
            continue;
        }
        if (p >= j.size()) return {};
        const char escape = j[p++];
        switch (escape) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
            if (p + 4 > j.size()) return {};
            unsigned int codepoint = 0;
            for (int i = 0; i < 4; ++i) {
                const char h = j[p++];
                codepoint <<= 4;
                if (h >= '0' && h <= '9') codepoint |= (unsigned)(h - '0');
                else if (h >= 'a' && h <= 'f') codepoint |= (unsigned)(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') codepoint |= (unsigned)(h - 'A' + 10);
                else return {};
            }
            if (codepoint >= 0xD800 && codepoint <= 0xDBFF &&
                p + 6 <= j.size() && j[p] == '\\' && j[p + 1] == 'u') {
                p += 2;
                unsigned int low = 0;
                for (int i = 0; i < 4; ++i) {
                    const char h = j[p++];
                    low <<= 4;
                    if (h >= '0' && h <= '9') low |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') low |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') low |= (unsigned)(h - 'A' + 10);
                    else return {};
                }
                if (low < 0xDC00 || low > 0xDFFF) return {};
                codepoint = 0x10000 + ((codepoint - 0xD800) << 10) +
                    (low - 0xDC00);
            }
            if (codepoint <= 0x7F) out.push_back((char)codepoint);
            else if (codepoint <= 0x7FF) {
                out.push_back((char)(0xC0 | (codepoint >> 6)));
                out.push_back((char)(0x80 | (codepoint & 0x3F)));
            } else if (codepoint <= 0xFFFF) {
                out.push_back((char)(0xE0 | (codepoint >> 12)));
                out.push_back((char)(0x80 | ((codepoint >> 6) & 0x3F)));
                out.push_back((char)(0x80 | (codepoint & 0x3F)));
            } else {
                out.push_back((char)(0xF0 | (codepoint >> 18)));
                out.push_back((char)(0x80 | ((codepoint >> 12) & 0x3F)));
                out.push_back((char)(0x80 | ((codepoint >> 6) & 0x3F)));
                out.push_back((char)(0x80 | (codepoint & 0x3F)));
            }
            break;
        }
        default: return {};
        }
    }
    return {};
}
static int jint(const std::string &j, const char *k) {
    if (!k) return 0;
    const std::string key = std::string("\"") + k + "\"";
    size_t p = j.find(key);
    if (p == std::string::npos) return 0;
    p += key.size();
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t' ||
        j[p] == '\r' || j[p] == '\n')) ++p;
    if (p >= j.size() || j[p++] != ':') return 0;
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t' ||
        j[p] == '\r' || j[p] == '\n')) ++p;
    return p < j.size() ? atoi(j.c_str() + p) : 0;
}
static bool jbool(const std::string &j, const char *k) {
    if (!k) return false;
    const std::string key = std::string("\"") + k + "\"";
    size_t p = j.find(key);
    if (p == std::string::npos) return false;
    p += key.size();
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t' ||
        j[p] == '\r' || j[p] == '\n')) ++p;
    if (p >= j.size() || j[p++] != ':') return false;
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t' ||
        j[p] == '\r' || j[p] == '\n')) ++p;
    return j.compare(p, 4, "true") == 0;
}

// ---------------------------------------------------------------------------
// Automatic Windows Code Integrity policy remediation
// ---------------------------------------------------------------------------
// When Windows refuses to start nvvhci.sys with
// ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION (4551), the blocker depends on the
// machine: the Microsoft Vulnerable Driver Blocklist policy (d2bda982) via
// VulnerableDriverBlocklistEnable / HVCI / Smart App Control, the 2026 Windows
// Driver Policy (8f9cb695 / 784c4414), or an organization WDAC policy. The
// loader disables whatever is active, warns that a reboot is required, and
// restarts Windows automatically.
static const char *kPolicyBlocklistGuid = "d2bda982-ccf6-4344-ac5b-0b44427b6816";
static const char *kPolicyWindowsDriverEnforceGuid = "8f9cb695-5d48-48d6-a329-7202b44607e3";
static const char *kPolicyWindowsDriverAuditGuid = "784c4414-79f4-4c32-a6a5-f0fb42a51d0d";
static const char *kPolicyVbsAntiRollbackGuid = "a072029f-588b-4b5e-b7f9-05aad67df687";
static const wchar_t *kPolicyFixRegKey = L"Software\\BrasaCheats";
static const wchar_t *kPolicyFixMarkerValue = L"PolicyFixLastAttempt";
static const ULONGLONG kPolicyFixGuardFileTime = 30ull * 60ull * 10000000ull;

static std::string lower_ascii(std::string s) {
    for (size_t i = 0; i < s.size(); ++i)
        if (s[i] >= 'A' && s[i] <= 'Z') s[i] = (char)(s[i] - 'A' + 'a');
    return s;
}

static bool normalize_guid(const std::string &raw, std::string &out) {
    std::string s;
    for (size_t i = 0; i < raw.size(); ++i) {
        const unsigned char c = (unsigned char)raw[i];
        if (c == '{' || c == '}' || c == ' ' || c == '\t' || c == '\r' || c == '\n')
            continue;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') ||
            (c >= 'a' && c <= 'f') || c == '-')
            s.push_back((char)tolower(c));
        else
            return false;
    }
    if (s.size() != 36) return false;
    for (int i = 0; i < 36; ++i) {
        const char c = s[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    out = s;
    return true;
}

static std::string guid_upper_braced(const std::string &norm) {
    std::string s;
    s.reserve(38);
    s.push_back('{');
    for (size_t i = 0; i < norm.size(); ++i) {
        const char c = norm[i];
        s.push_back((c >= 'a' && c <= 'f') ? (char)(c - 'a' + 'A') : c);
    }
    s.push_back('}');
    return s;
}

static std::wstring widen_ascii(const std::string &s) {
    std::wstring w;
    w.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i)
        w.push_back((wchar_t)(unsigned char)s[i]);
    return w;
}

static void policy_fix_add_line(const char *fmt, ...) {
    char buf[512] = {};
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    AcquireSRWLockExclusive(&g_policy_fix_lock);
    if (g_policy_fix_lines.size() >= 40) g_policy_fix_lines.erase(g_policy_fix_lines.begin());
    g_policy_fix_lines.emplace_back(buf);
    ReleaseSRWLockExclusive(&g_policy_fix_lock);
    log_driver_identity("[POLICY] %s", buf);
    loader_log_line("[POLICY] %s", buf);
}

static bool enable_privilege(const wchar_t *name) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
        return false;
    bool ok = false;
    LUID luid = {};
    if (LookupPrivilegeValueW(nullptr, name, &luid)) {
        TOKEN_PRIVILEGES tp = {};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        SetLastError(ERROR_SUCCESS);
        ok = AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr) &&
             GetLastError() == ERROR_SUCCESS;
    }
    CloseHandle(token);
    return ok;
}

static bool read_reg_dword(HKEY hive, const wchar_t *subkey, const wchar_t *name, DWORD *value) {
    DWORD v = 0, type = 0, size = sizeof(v);
    if (RegGetValueW(hive, subkey, name, RRF_RT_REG_DWORD, &type, &v, &size) != ERROR_SUCCESS)
        return false;
    if (value) *value = v;
    return true;
}

static LSTATUS write_reg_dword(HKEY hive, const wchar_t *subkey, const wchar_t *name, DWORD value) {
    HKEY key = nullptr;
    LSTATUS st = RegCreateKeyExW(hive, subkey, 0, nullptr, 0,
        KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key, nullptr);
    if (st != ERROR_SUCCESS) return st;
    st = RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
    RegCloseKey(key);
    return st;
}

static bool policy_fix_attempted_recently() {
    ULONGLONG last = 0;
    DWORD type = 0, size = sizeof(last);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kPolicyFixRegKey, kPolicyFixMarkerValue,
            RRF_RT_REG_QWORD, &type, &last, &size) != ERROR_SUCCESS || !last)
        return false;
    FILETIME ft = {};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER now = {};
    now.LowPart = ft.dwLowDateTime;
    now.HighPart = ft.dwHighDateTime;
    const ULONGLONG diff = now.QuadPart >= last ? now.QuadPart - last : 0;
    return diff < kPolicyFixGuardFileTime;
}

static void write_policy_fix_marker() {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kPolicyFixRegKey, 0, nullptr, 0,
            KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    FILETIME ft = {};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER now = {};
    now.LowPart = ft.dwLowDateTime;
    now.HighPart = ft.dwHighDateTime;
    RegSetValueExW(key, kPolicyFixMarkerValue, 0, REG_QWORD,
        (const BYTE *)&now, sizeof(now));
    RegCloseKey(key);
}

static void clear_policy_fix_marker() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kPolicyFixRegKey, 0,
            KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, kPolicyFixMarkerValue);
        RegCloseKey(key);
    }
}

static bool run_process_capture(const std::wstring &command, std::string &output,
                                DWORD timeout_ms, DWORD *exit_code_out) {
    output.clear();
    if (exit_code_out) *exit_code_out = (DWORD)-1;
    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE read_pipe = nullptr, write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) return false;
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul != INVALID_HANDLE_VALUE ? nul : nullptr;
    si.hStdOutput = write_pipe;
    si.hStdError = nul != INVALID_HANDLE_VALUE ? nul : write_pipe;
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> cmd(command.begin(), command.end());
    cmd.push_back(L'\0');
    const BOOL created = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(write_pipe);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!created) {
        CloseHandle(read_pipe);
        return false;
    }
    CloseHandle(pi.hThread);
    const ULONGLONG deadline = GetTickCount64() + timeout_ms;
    bool exited = false;
    DWORD exit_code = (DWORD)-1;
    char buf[1024];
    for (;;) {
        for (;;) {
            DWORD avail = 0;
            if (!PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &avail, nullptr) || !avail) break;
            const DWORD want = avail > sizeof(buf) ? (DWORD)sizeof(buf) : avail;
            DWORD got = 0;
            if (!ReadFile(read_pipe, buf, want, &got, nullptr) || !got) break;
            if (output.size() < 64 * 1024) output.append(buf, got);
        }
        if (WaitForSingleObject(pi.hProcess, 30) == WAIT_OBJECT_0) {
            exited = true;
            GetExitCodeProcess(pi.hProcess, &exit_code);
            break;
        }
        if (GetTickCount64() >= deadline) break;
    }
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &avail, nullptr) || !avail) break;
        const DWORD want = avail > sizeof(buf) ? (DWORD)sizeof(buf) : avail;
        DWORD got = 0;
        if (!ReadFile(read_pipe, buf, want, &got, nullptr) || !got) break;
        if (output.size() < 64 * 1024) output.append(buf, got);
    }
    if (!exited) {
        TerminateProcess(pi.hProcess, ERROR_TIMEOUT);
        WaitForSingleObject(pi.hProcess, 1000);
    }
    CloseHandle(pi.hProcess);
    CloseHandle(read_pipe);
    if (exit_code_out) *exit_code_out = exit_code;
    return exited;
}

struct PolicyEntry {
    std::string guid;
    std::string base_guid;
    std::string name;
    bool enforced = false;
    bool authorized = false;
    bool on_disk = false;
    bool system = false;
};

static std::vector<PolicyEntry> parse_citool_policies(const std::string &json, bool *ok) {
    std::vector<PolicyEntry> list;
    if (ok) *ok = false;
    size_t pos = json.find("\"Policies\"");
    if (pos == std::string::npos) return list;
    pos = json.find('[', pos);
    if (pos == std::string::npos) return list;
    ++pos;
    const size_t len = json.size();
    for (;;) {
        while (pos < len && (json[pos] == ' ' || json[pos] == '\t' ||
            json[pos] == '\r' || json[pos] == '\n' || json[pos] == ',')) ++pos;
        if (pos >= len) break;
        if (json[pos] == ']') {
            ++pos;
            if (ok) *ok = true;
            break;
        }
        if (json[pos] != '{') {
            ++pos;
            continue;
        }
        const size_t start = pos;
        int depth = 0;
        bool in_str = false, esc = false;
        size_t end = std::string::npos;
        for (; pos < len; ++pos) {
            const char c = json[pos];
            if (in_str) {
                if (esc) esc = false;
                else if (c == '\\') esc = true;
                else if (c == '"') in_str = false;
                continue;
            }
            if (c == '"') { in_str = true; continue; }
            if (c == '{') ++depth;
            else if (c == '}') {
                if (--depth == 0) { end = pos; ++pos; break; }
            }
        }
        if (end == std::string::npos) break;
        const std::string obj = json.substr(start, end - start + 1);
        PolicyEntry e;
        if (!normalize_guid(jstr(obj, "PolicyID"), e.guid)) continue;
        if (!normalize_guid(jstr(obj, "BasePolicyID"), e.base_guid)) e.base_guid = e.guid;
        e.name = jstr(obj, "FriendlyName");
        e.enforced = jbool(obj, "IsEnforced");
        e.authorized = jbool(obj, "IsAuthorized");
        e.on_disk = jbool(obj, "IsOnDisk");
        e.system = jbool(obj, "IsSystemPolicy");
        list.push_back(e);
    }
    return list;
}

static void collect_block_event_policy_guids(std::vector<std::string> &out) {
    EVT_HANDLE query = EvtQuery(nullptr, L"Microsoft-Windows-CodeIntegrity/Operational",
        L"*[System[EventID=3077]]", EvtQueryChannelPath | EvtQueryReverseDirection);
    if (!query) return;
    EVT_HANDLE events[8] = {};
    for (int page = 0; page < 3 && out.size() < 12; ++page) {
        DWORD returned = 0;
        if (!EvtNext(query, 8, events, 500, 0, &returned)) break;
        for (DWORD i = 0; i < returned && out.size() < 12; ++i) {
            DWORD used = 0, props = 0;
            EvtRender(nullptr, events[i], EvtRenderEventXml, 0, nullptr, &used, &props);
            if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && used > 0) {
                std::vector<wchar_t> xml(used / sizeof(wchar_t) + 2, L'\0');
                if (EvtRender(nullptr, events[i], EvtRenderEventXml, used,
                        xml.data(), &used, &props)) {
                    const int bytes = WideCharToMultiByte(CP_UTF8, 0, xml.data(), -1,
                        nullptr, 0, nullptr, nullptr);
                    if (bytes > 1) {
                        std::string utf8((size_t)bytes, '\0');
                        WideCharToMultiByte(CP_UTF8, 0, xml.data(), -1, &utf8[0],
                            bytes, nullptr, nullptr);
                        utf8.resize((size_t)bytes - 1);
                        const std::string lower = lower_ascii(utf8);
                        size_t p = 0;
                        while ((p = lower.find("policyguid", p)) != std::string::npos) {
                            const size_t limit = p + 200 < utf8.size() ? p + 200 : utf8.size();
                            for (size_t q = p + 10; q < limit; ++q) {
                                const unsigned char c = (unsigned char)utf8[q];
                                if (!(c == '{' || (c >= '0' && c <= '9') ||
                                      (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
                                    continue;
                                size_t endq = q;
                                while (endq < limit) {
                                    const unsigned char d = (unsigned char)utf8[endq];
                                    if (d == '{' || d == '}' || d == '-' ||
                                        (d >= '0' && d <= '9') ||
                                        (d >= 'a' && d <= 'f') ||
                                        (d >= 'A' && d <= 'F')) {
                                        ++endq;
                                    } else {
                                        break;
                                    }
                                }
                                std::string g;
                                if (normalize_guid(utf8.substr(q, endq - q), g)) {
                                    bool seen = false;
                                    for (size_t k = 0; k < out.size(); ++k)
                                        if (out[k] == g) seen = true;
                                    if (!seen) out.push_back(g);
                                    break;
                                }
                                q = endq;
                            }
                            p += 10;
                        }
                    }
                }
            }
            EvtClose(events[i]);
            events[i] = nullptr;
        }
    }
    EvtClose(query);
}

static bool force_delete_file(const wchar_t *path, bool *existed) {
    if (existed) *existed = false;
    const DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY))
        return false;
    if (existed) *existed = true;
    SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
    if (DeleteFileW(path)) return true;
    const DWORD first_error = GetLastError();

    enable_privilege(SE_TAKE_OWNERSHIP_NAME);
    enable_privilege(SE_RESTORE_NAME);
    enable_privilege(SE_BACKUP_NAME);
    PSID admins = nullptr;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID,
            DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins)) {
        SetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION, admins, nullptr, nullptr, nullptr);
        EXPLICIT_ACCESS_W ea = {};
        ea.grfAccessPermissions = GENERIC_ALL;
        ea.grfAccessMode = SET_ACCESS;
        ea.grfInheritance = NO_INHERITANCE;
        ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea.Trustee.TrusteeType = TRUSTEE_IS_ALIAS;
        ea.Trustee.ptstrName = (LPWSTR)admins;
        PACL new_dacl = nullptr;
        if (SetEntriesInAclW(1, &ea, nullptr, &new_dacl) == ERROR_SUCCESS && new_dacl) {
            SetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT,
                DACL_SECURITY_INFORMATION, nullptr, nullptr, new_dacl, nullptr);
            LocalFree(new_dacl);
        }
        FreeSid(admins);
    }
    if (DeleteFileW(path)) return true;

    // If Windows still protects the file, rename it out of the CiPolicies
    // directory so the boot loader cannot pick it up, then schedule removal.
    wchar_t moved[MAX_PATH * 2 + 32] = {};
    if (swprintf_s(moved, L"%s.disabled", path) > 0 &&
        MoveFileExW(path, moved, MOVEFILE_REPLACE_EXISTING)) {
        MoveFileExW(moved, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        return true;
    }
    SetLastError(first_error);
    return false;
}

static void find_esp_volumes(std::vector<std::wstring> &roots) {
    wchar_t vol[MAX_PATH + 8] = {};
    HANDLE find = FindFirstVolumeW(vol, _countof(vol));
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring root(vol);
        if (root.size() >= 4) {
            const std::wstring boot = root + L"EFI\\Microsoft\\Boot";
            const DWORD attrs = GetFileAttributesW(boot.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY))
                roots.push_back(root);
        }
    } while (FindNextVolumeW(find, vol, _countof(vol)));
    FindVolumeClose(find);
}

static bool reboot_for_policy_fix() {
    enable_privilege(SE_SHUTDOWN_NAME);
    SetLastError(ERROR_SUCCESS);
    if (ExitWindowsEx(EWX_REBOOT | EWX_FORCE,
            SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_MINOR_MAINTENANCE |
            SHTDN_REASON_FLAG_PLANNED))
        return true;
    DWORD err = GetLastError();
    log_driver_identity("[POLICY] ExitWindowsEx failed win32=%lu; trying InitiateSystemShutdownExW", err);
    if (InitiateSystemShutdownExW(nullptr,
            L"O Brasa Cheats precisa reiniciar o computador para aplicar as alteracoes.",
            0, TRUE, TRUE,
            SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_MINOR_MAINTENANCE |
            SHTDN_REASON_FLAG_PLANNED))
        return true;
    err = GetLastError();
    log_driver_identity("[POLICY] InitiateSystemShutdownExW failed win32=%lu; trying shutdown.exe", err);
    wchar_t cmd[] = L"shutdown.exe /r /t 2 /f";
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
    SetLastError(err);
    return false;
}

static void set_policy_fix_failed_error() {
    set_error("Politica do Windows nao desativada", "POLICY_FIX_FAILED",
        "O driver do Brasa Cheats continua bloqueado pela politica de seguranca do Windows e nenhuma alteracao automatica pode ser aplicada.",
        "Reinicie o computador e tente novamente. Se o erro continuar, abra um ticket no Discord e envie os logs loader.log e loader_driver.log. Em alguns casos e preciso desativar manualmente a Integridade de memoria e o Bloqueio de drivers vulneraveis no Seguranca do Windows.");
}

static DWORD WINAPI policy_fix_worker(LPVOID) {
    bool changed = false;
    bool blocklist_policy_seen = false;
    bool ci_list_ok = false;
    bool event_policy_found = false;
    bool citool_present = false;
    std::vector<PolicyEntry> policies;

    policy_fix_add_line("Analisando as politicas de seguranca do Windows...");

    wchar_t system_dir[MAX_PATH] = {};
    wchar_t citool_path[MAX_PATH * 2] = {};
    if (GetSystemDirectoryW(system_dir, _countof(system_dir)))
        swprintf_s(citool_path, L"%s\\CiTool.exe", system_dir);
    citool_present = citool_path[0] &&
        GetFileAttributesW(citool_path) != INVALID_FILE_ATTRIBUTES;

    if (citool_present) {
        const std::wstring cmd = L"\"" + std::wstring(citool_path) +
            L"\" --list-policies -json";
        std::string out;
        DWORD ec = (DWORD)-1;
        if (run_process_capture(cmd, out, 8000, &ec)) {
            policies = parse_citool_policies(out, &ci_list_ok);
            if (ci_list_ok) {
                policy_fix_add_line("CiTool: %u politica(s) encontrada(s).",
                    (unsigned)policies.size());
                for (size_t i = 0; i < policies.size(); ++i) {
                    const PolicyEntry &p = policies[i];
                    log_driver_identity(
                        "[POLICY] CiTool policy id=%s base=%s enforced=%d authorized=%d on_disk=%d system=%d name=%s",
                        p.guid.c_str(), p.base_guid.c_str(), p.enforced ? 1 : 0,
                        p.authorized ? 1 : 0, p.on_disk ? 1 : 0, p.system ? 1 : 0,
                        p.name.c_str());
                }
            } else {
                policy_fix_add_line("CiTool nao retornou a lista de politicas (codigo 0x%08lX).",
                    (unsigned long)ec);
            }
        } else {
            policy_fix_add_line("Nao foi possivel consultar o CiTool.");
        }
    } else {
        policy_fix_add_line("CiTool nao encontrado neste Windows; usando verificacao alternativa.");
    }

    struct PolicyTarget {
        std::string guid;
        std::string name;
    };
    std::vector<PolicyTarget> targets;
    auto add_target = [&](const std::string &guid, const std::string &name) {
        for (size_t i = 0; i < targets.size(); ++i)
            if (targets[i].guid == guid) return;
        PolicyTarget t;
        t.guid = guid;
        t.name = name;
        targets.push_back(t);
    };

    if (ci_list_ok) {
        for (size_t i = 0; i < policies.size(); ++i) {
            const PolicyEntry &p = policies[i];
            if (!p.enforced) continue;
            if (p.guid == kPolicyBlocklistGuid) {
                blocklist_policy_seen = true;
                continue;
            }
            if (p.guid == kPolicyVbsAntiRollbackGuid) continue;
            add_target(p.guid, p.name);
        }
    }

    std::vector<std::string> event_guids;
    collect_block_event_policy_guids(event_guids);
    for (size_t i = 0; i < event_guids.size(); ++i) {
        const std::string &g = event_guids[i];
        log_driver_identity("[POLICY] Event 3077 policy GUID %s", guid_upper_braced(g).c_str());
        if (g == kPolicyBlocklistGuid) {
            blocklist_policy_seen = true;
            continue;
        }
        event_policy_found = true;
        add_target(g, "Politica detectada no log do Windows");
    }

    // Always cover the known Windows Driver Policy 2026 GUIDs as well, even
    // when CiTool is unavailable or the policy is hidden from the event log.
    add_target(kPolicyWindowsDriverEnforceGuid, "Windows Driver Policy (WHQL)");
    add_target(kPolicyWindowsDriverAuditGuid, "Windows Driver Policy (auditoria)");

    log_driver_identity("[POLICY] targets=%u ci_list_ok=%d blocklist_seen=%d",
        (unsigned)targets.size(), ci_list_ok ? 1 : 0, blocklist_policy_seen ? 1 : 0);

    // Microsoft Vulnerable Driver Blocklist policy (d2bda982...).
    const wchar_t *ci_config = L"SYSTEM\\CurrentControlSet\\Control\\CI\\Config";
    DWORD blocklist_value = 0;
    const bool have_blocklist = read_reg_dword(HKEY_LOCAL_MACHINE, ci_config,
        L"VulnerableDriverBlocklistEnable", &blocklist_value);
    if (have_blocklist && blocklist_value == 0) {
        policy_fix_add_line("Bloqueio de drivers vulneraveis ja estava desativado.");
    } else {
        const LSTATUS st = write_reg_dword(HKEY_LOCAL_MACHINE, ci_config,
            L"VulnerableDriverBlocklistEnable", 0);
        if (st == ERROR_SUCCESS) {
            changed = true;
            policy_fix_add_line("Politica de bloqueio de drivers vulneraveis (Microsoft Vulnerable Driver Blocklist) desativada.");
        } else {
            policy_fix_add_line("Falha ao desativar o bloqueio de drivers vulneraveis (erro %ld).", (long)st);
        }
    }

    // Memory integrity (HVCI) also enforces the blocklist.
    const wchar_t *hvci_key = L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity";
    DWORD hvci = 0;
    if (read_reg_dword(HKEY_LOCAL_MACHINE, hvci_key, L"Enabled", &hvci) && hvci != 0) {
        const LSTATUS st = write_reg_dword(HKEY_LOCAL_MACHINE, hvci_key, L"Enabled", 0);
        if (st == ERROR_SUCCESS) {
            changed = true;
            policy_fix_add_line("Integridade de memoria (HVCI) desativada.");
        } else {
            policy_fix_add_line("Falha ao desativar a Integridade de memoria (erro %ld).", (long)st);
        }
    }

    // Smart App Control also locks the vulnerable-driver blocklist on.
    const wchar_t *ci_policy_key = L"SYSTEM\\CurrentControlSet\\Control\\CI\\Policy";
    DWORD sac_state = 0;
    if (read_reg_dword(HKEY_LOCAL_MACHINE, ci_policy_key,
            L"VerifiedAndReputablePolicyState", &sac_state) && sac_state != 0) {
        const LSTATUS st = write_reg_dword(HKEY_LOCAL_MACHINE, ci_policy_key,
            L"VerifiedAndReputablePolicyState", 0);
        if (st == ERROR_SUCCESS) {
            changed = true;
            policy_fix_add_line("Smart App Control desativado (pode exigir reinicio).");
        } else {
            policy_fix_add_line("Falha ao desativar o Smart App Control (erro %ld).", (long)st);
        }
    }

    // Windows Driver Policy evaluation timestamp (2026 update): restart the
    // evaluation clock so enforcement does not return immediately.
    {
        HKEY key = nullptr;
        const wchar_t *whql_key = L"SYSTEM\\CurrentControlSet\\Control\\CI\\WhqlOnlyEvaluation";
        const LSTATUS open = RegCreateKeyExW(HKEY_LOCAL_MACHINE, whql_key, 0, nullptr, 0,
            KEY_SET_VALUE, nullptr, &key, nullptr);
        if (open == ERROR_SUCCESS) {
            FILETIME ft = {};
            GetSystemTimeAsFileTime(&ft);
            ULARGE_INTEGER now = {};
            now.LowPart = ft.dwLowDateTime;
            now.HighPart = ft.dwHighDateTime;
            const LSTATUS st = RegSetValueExW(key, L"CalendarTimestamp", 0, REG_QWORD,
                (const BYTE *)&now, sizeof(now));
            RegCloseKey(key);
            if (st == ERROR_SUCCESS) {
                changed = true;
                policy_fix_add_line("Avaliacao da Politica de Driver do Windows (WHQL) reiniciada.");
            } else {
                policy_fix_add_line("Falha ao ajustar a avaliacao da Politica de Driver do Windows (erro %ld).", (long)st);
            }
        } else {
            policy_fix_add_line("Falha ao criar a chave de avaliacao da Politica de Driver do Windows (erro %ld).", (long)open);
        }
    }

    // Remove every enforced/blocking Code Integrity policy found.
    std::vector<std::wstring> esp_roots;
    if (!targets.empty()) find_esp_volumes(esp_roots);
    wchar_t win_dir[MAX_PATH] = {};
    GetWindowsDirectoryW(win_dir, _countof(win_dir));
    static const wchar_t *const policy_subdirs[] = {L"Active", L"Reserved", L"Staged"};

    for (size_t i = 0; i < targets.size(); ++i) {
        const std::string braced_ascii = guid_upper_braced(targets[i].guid);
        const std::wstring braced_w = widen_ascii(braced_ascii);
        bool removed_any = false;

        if (citool_present) {
            const std::wstring cmd = L"\"" + std::wstring(citool_path) +
                L"\" --remove-policy \"" + braced_w + L"\"";
            std::string out;
            DWORD ec = (DWORD)-1;
            const bool exited = run_process_capture(cmd, out, 12000, &ec);
            if (exited && ec == 0) {
                changed = true;
                removed_any = true;
                policy_fix_add_line("Politica %s removida pelo CiTool. Reinicio necessario para aplicar.",
                    braced_ascii.c_str());
            } else if (exited && (ec == 0x80070002u || ec == 2u)) {
                // Policy is not present on this machine.
            } else if (exited && ec == 0x80070005u) {
                policy_fix_add_line("CiTool negou acesso ao remover %s (0x80070005); tentando os arquivos da politica...",
                    braced_ascii.c_str());
            } else if (exited) {
                policy_fix_add_line("CiTool retornou 0x%08lX ao remover %s.",
                    (unsigned long)ec, braced_ascii.c_str());
            } else {
                policy_fix_add_line("Tempo esgotado ao remover %s pelo CiTool.", braced_ascii.c_str());
            }
        }

        bool file_removed = false;
        for (size_t j = 0; j < _countof(policy_subdirs); ++j) {
            const std::wstring path = std::wstring(win_dir) +
                L"\\System32\\CodeIntegrity\\CiPolicies\\" + policy_subdirs[j] +
                L"\\" + braced_w + L".cip";
            bool existed = false;
            if (force_delete_file(path.c_str(), &existed)) {
                file_removed = true;
                changed = true;
                policy_fix_add_line("Arquivo de politica removido do Windows: %s", braced_ascii.c_str());
                log_driver_identity("[POLICY] deleted Windows policy file %ls", path.c_str());
            } else if (existed) {
                policy_fix_add_line("Nao foi possivel remover o arquivo de politica do Windows (erro %lu).",
                    (unsigned long)GetLastError());
                log_driver_identity("[POLICY] failed to delete Windows policy file %ls win32=%lu",
                    path.c_str(), (unsigned long)GetLastError());
            }
        }
        for (size_t r = 0; r < esp_roots.size(); ++r) {
            for (size_t j = 0; j < _countof(policy_subdirs); ++j) {
                const std::wstring path = esp_roots[r] + L"EFI\\Microsoft\\Boot\\CiPolicies\\" +
                    policy_subdirs[j] + L"\\" + braced_w + L".cip";
                bool existed = false;
                if (force_delete_file(path.c_str(), &existed)) {
                    file_removed = true;
                    changed = true;
                    policy_fix_add_line("Politica removida da particao EFI: %s", braced_ascii.c_str());
                    log_driver_identity("[POLICY] deleted EFI policy file %ls", path.c_str());
                } else if (existed) {
                    policy_fix_add_line("Nao foi possivel remover politica da particao EFI (erro %lu).",
                        (unsigned long)GetLastError());
                    log_driver_identity("[POLICY] failed to delete EFI policy file %ls win32=%lu",
                        path.c_str(), (unsigned long)GetLastError());
                }
            }
        }
        if (!removed_any && !file_removed) {
            log_driver_identity("[POLICY] no change for policy %s (%s)",
                braced_ascii.c_str(), targets[i].name.c_str());
        }
    }

    // Windows 10 / legacy WDAC fallback: SiPolicy.p7b is not in CiTool output.
    if (!ci_list_ok && !event_policy_found) {
        bool removed = false;
        std::wstring win_si = std::wstring(win_dir) + L"\\System32\\CodeIntegrity\\SiPolicy.p7b";
        bool existed = false;
        if (force_delete_file(win_si.c_str(), &existed)) {
            removed = true;
            changed = true;
            policy_fix_add_line("Politica legada SiPolicy.p7b removida do Windows.");
        } else if (existed) {
            policy_fix_add_line("Nao foi possivel remover a politica legada SiPolicy.p7b (erro %lu).",
                (unsigned long)GetLastError());
        }
        for (size_t r = 0; r < esp_roots.size(); ++r) {
            const std::wstring esp_si = esp_roots[r] + L"EFI\\Microsoft\\Boot\\SiPolicy.p7b";
            bool e2 = false;
            if (force_delete_file(esp_si.c_str(), &e2)) {
                removed = true;
                changed = true;
                policy_fix_add_line("Politica legada SiPolicy.p7b removida da particao EFI.");
            } else if (e2) {
                policy_fix_add_line("Nao foi possivel remover a politica legada SiPolicy.p7b da particao EFI (erro %lu).",
                    (unsigned long)GetLastError());
            }
        }
        (void)removed;
    }

    if (changed) {
        write_policy_fix_marker();
        policy_fix_add_line("Politica do Windows desativada. O computador precisa reiniciar para o driver funcionar.");
    } else {
        policy_fix_add_line("Nao foi possivel desativar automaticamente a politica do Windows.");
    }
    InterlockedExchange(&g_policy_fix_result, changed ? 1 : -1);
    return 0;
}

static void begin_policy_remediation() {
    if (g_policy_fix_started) return;
    g_policy_fix_started = true;
    g_driver_load_failed = true;
    InterlockedExchange(&g_policy_fix_result, 0);
    g_policy_fix_done_ms = 0;
    g_policy_fix_force_now = false;
    g_policy_fix_reboot_issued = false;
    AcquireSRWLockExclusive(&g_policy_fix_lock);
    g_policy_fix_lines.clear();
    ReleaseSRWLockExclusive(&g_policy_fix_lock);
    strcpy_s(g_error_title, "Driver bloqueado pelo Windows");
    strcpy_s(g_error_code, "DRIVER_BLOCKED_BY_POLICY");
    log_driver_identity("[POLICY] blocked driver detected; starting automatic policy remediation");

    if (policy_fix_attempted_recently()) {
        log_driver_identity("[POLICY] automatic remediation skipped: recent attempt marker present");
        set_error("Politica do Windows ainda ativa", "POLICY_FIX_RETRY_LATER",
            "O driver do Brasa Cheats continua bloqueado por uma politica de seguranca do Windows mesmo apos a tentativa automatica.",
            "Aguarde alguns minutos e tente novamente. Se o erro persistir, abra um ticket no Discord e envie os logs loader.log e loader_driver.log.");
        set_state(S_ERROR);
        return;
    }

    if (g_policy_fix_thread) {
        CloseHandle(g_policy_fix_thread);
        g_policy_fix_thread = nullptr;
    }
    g_policy_fix_thread = CreateThread(nullptr, 0, policy_fix_worker, nullptr, 0, nullptr);
    if (!g_policy_fix_thread) {
        const DWORD err = GetLastError();
        log_driver_identity("[POLICY] failed to create remediation worker win32=%lu", err);
        set_error("Driver bloqueado pelo Windows", "DRIVER_BLOCKED_BY_POLICY",
            "Uma politica de seguranca do Windows impediu o driver do Brasa Cheats de carregar.",
            "Feche o loader, reinicie o computador e abra o loader novamente. Se continuar, abra um ticket no Discord e envie os logs.");
        set_state(S_ERROR);
        return;
    }
    set_state(S_POLICY_FIX);
}

// ---------------------------------------------------------------------------
// WinHTTP helpers
// ---------------------------------------------------------------------------
static std::string http_post_body(const wchar_t *host, INTERNET_PORT port,
                                  const wchar_t *path, const std::string &body) {
    HINTERNET s = WinHttpOpen(L"BrasaLoader/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, 0, 0, 0);
    if (!s) return {};
    HINTERNET c = WinHttpConnect(s, host, port, 0);
    std::string result;
    if (c) {
        HINTERNET q = WinHttpOpenRequest(c, L"POST", path, nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (q) {
            WinHttpAddRequestHeaders(q, L"Content-Type: application/json\r\n",
                                     (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);
            if (WinHttpSendRequest(q, 0, 0, (LPVOID)body.c_str(),
                                   (DWORD)body.size(), (DWORD)body.size(), 0) &&
                WinHttpReceiveResponse(q, nullptr)) {
                DWORD av = 0;
                while (WinHttpQueryDataAvailable(q, &av) && av > 0) {
                    std::string chunk(av, 0); DWORD rd = 0;
                    WinHttpReadData(q, (LPVOID)chunk.data(), av, &rd);
                    result.append(chunk.data(), rd);
                }
            }
            WinHttpCloseHandle(q);
        }
        WinHttpCloseHandle(c);
    }
    WinHttpCloseHandle(s);
    return result;
}

static std::vector<BYTE> http_get_bytes(const std::wstring &url) {
    std::vector<BYTE> data;
    HINTERNET s = WinHttpOpen(L"BrasaLoader/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, 0, 0, 0);
    if (!s) return data;
    WinHttpSetTimeouts(s, 5000, 5000, 15000, 30000);

    URL_COMPONENTS uc{}; uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {}, path[1024] = {}, extra[2048] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = _countof(host);
    uc.lpszUrlPath  = path; uc.dwUrlPathLength  = _countof(path);
    uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = _countof(extra);
    if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &uc)) {
        WinHttpCloseHandle(s);
        return data;
    }

    // Updates are executable payloads: require HTTPS and honor CDN/custom ports.
    const bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    if (!secure || !host[0]) {
        WinHttpCloseHandle(s);
        return data;
    }
    const INTERNET_PORT port = uc.nPort
        ? uc.nPort
        : INTERNET_DEFAULT_HTTPS_PORT;

    wchar_t request_path[3072] = {};
    size_t path_len = wcslen(path);
    size_t extra_len = wcslen(extra);
    for (size_t i = 0; i < extra_len; ++i) {
        if (extra[i] == L'#') { extra_len = i; break; }
    }
    if (path_len + extra_len >= _countof(request_path)) {
        WinHttpCloseHandle(s);
        return data;
    }
    memcpy(request_path, path, path_len * sizeof(wchar_t));
    memcpy(request_path + path_len, extra, extra_len * sizeof(wchar_t));
    request_path[path_len + extra_len] = L'\0';

    HINTERNET c = WinHttpConnect(s, host, port, 0);
    if (c) {
        HINTERNET q = WinHttpOpenRequest(c, L"GET", request_path, nullptr, 0,
            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (q) {
            // Download links almost always redirect to object storage.
            DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            WinHttpSetOption(q, WINHTTP_OPTION_REDIRECT_POLICY, &redirect,
                sizeof(redirect));
            if (WinHttpSendRequest(q, 0, 0, nullptr, 0, 0, 0) &&
                WinHttpReceiveResponse(q, nullptr)) {
                DWORD status = 0, status_len = sizeof(status);
                const bool have_status = WinHttpQueryHeaders(q,
                    WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_len,
                    WINHTTP_NO_HEADER_INDEX) != FALSE;
                if (have_status && status == HTTP_STATUS_OK) {
                    constexpr size_t kMaxUpdateBytes = 256u * 1024u * 1024u;
                    bool read_ok = true;
                    DWORD av = 0;
                    while (WinHttpQueryDataAvailable(q, &av) && av > 0) {
                        const size_t off = data.size();
                        if (off > kMaxUpdateBytes || av > kMaxUpdateBytes - off) {
                            read_ok = false;
                            break;
                        }
                        data.resize(off + av);
                        DWORD rd = 0;
                        if (!WinHttpReadData(q, data.data() + off, av, &rd)) {
                            read_ok = false;
                            break;
                        }
                        data.resize(off + rd);
                    }
                    if (!read_ok) data.clear();
                }
            }
            WinHttpCloseHandle(q);
        }
        WinHttpCloseHandle(c);
    }
    WinHttpCloseHandle(s);
    return data;
}

// Simple HTTPS GET to the API host.
static std::string http_get_api(const wchar_t *path) {
    HINTERNET s = WinHttpOpen(L"BrasaLoader/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, 0, 0, 0);
    if (!s) return {};
    WinHttpSetTimeouts(s, 3000, 3000, 5000, 5000);
    wchar_t hostb[32];
    HINTERNET c = WinHttpConnect(s, api_host(hostb), API_PORT, 0);
    std::string result;
    if (c) {
        HINTERNET q = WinHttpOpenRequest(c, L"GET", path, nullptr, 0,
            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (q && WinHttpSendRequest(q,0,0,nullptr,0,0,0) && WinHttpReceiveResponse(q,nullptr)) {
            DWORD av = 0;
            while (WinHttpQueryDataAvailable(q, &av) && av > 0) {
                std::string chunk(av, 0); DWORD rd = 0;
                WinHttpReadData(q, (LPVOID)chunk.data(), av, &rd);
                result.append(chunk.data(), rd);
            }
        }
        if (q) WinHttpCloseHandle(q);
        WinHttpCloseHandle(c);
    }
    WinHttpCloseHandle(s);
    return result;
}

// ---------------------------------------------------------------------------
// Loader telemetry: session heartbeat, driver logs and live aimbot log tail
// ---------------------------------------------------------------------------
static CRITICAL_SECTION g_tel_cs;
static bool             g_tel_cs_ready = false;
static char             g_tel_token[96] = {};
static std::vector<std::string> g_tel_events;
static HANDLE           g_tel_wake = nullptr;
static HANDLE           g_tel_thread = nullptr;
static volatile LONG    g_tel_stop = 0;
static wchar_t          g_tel_aimbot_path[MAX_PATH] = {};
static unsigned long long g_tel_aimbot_offset = 0;
static std::string      g_tel_aimbot_partial;
static std::vector<std::string> g_tel_aimbot_lines;

static void json_escape_into(std::string &out, const char *data, size_t len) {
    static const char hex[] = "0123456789abcdef";
    out.reserve(out.size() + len + 16);
    for (size_t i = 0; i < len; ++i) {
        const unsigned char c = (unsigned char)data[i];
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20 || c >= 0x7F) {
                out += "\\u00";
                out.push_back(hex[(c >> 4) & 0x0F]);
                out.push_back(hex[c & 0x0F]);
            } else {
                out.push_back((char)c);
            }
            break;
        }
    }
}

static void json_add_str(std::string &out, const char *key, const std::string &value, bool &first) {
    if (!first) out.push_back(',');
    first = false;
    out.push_back('"');
    out += key;
    out += "\":\"";
    json_escape_into(out, value.data(), value.size());
    out.push_back('"');
}

static void json_add_cstr(std::string &out, const char *key, const char *value, bool &first) {
    json_add_str(out, key, std::string(value ? value : ""), first);
}

static void json_add_int(std::string &out, const char *key, long long value, bool &first) {
    if (!first) out.push_back(',');
    first = false;
    out.push_back('"');
    out += key;
    out += "\":";
    char buf[32];
    snprintf(buf, sizeof(buf), "%lld", value);
    out += buf;
}

static void json_add_bool(std::string &out, const char *key, int value, bool &first) {
    if (!first) out.push_back(',');
    first = false;
    out.push_back('"');
    out += key;
    out += "\":";
    out += value ? "true" : "false";
}

static const char *tel_state_name(State s) {
    switch (s) {
    case S_STARTUP_CHECK: return "startup_check";
    case S_LOGIN:         return "login";
    case S_REGISTER:      return "register";
    case S_VALIDATING:    return "validating";
    case S_CONNECTED:     return "connected";
    case S_KEYBIND:       return "keybind";
    case S_UPDATING:      return "updating";
    case S_LAUNCH_STATUS: return "launch_status";
    case S_INIT:          return "init";
    case S_GAME_RUNNING:  return "game_running";
    case S_LOAD_DRIVER:   return "load_driver";
    case S_ERROR:         return "error";
    case S_WAIT_GAME:     return "wait_game";
    case S_LAUNCHING:     return "launching";
    case S_RUNNING:       return "running";
    case S_POLICY_FIX:    return "policy_fix";
    }
    return "unknown";
}

static std::string tel_read_tail(const wchar_t *path, size_t maxBytes) {
    std::string out;
    if (!path || !path[0]) return out;
    HANDLE f = CreateFileW(path, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return out;
    LARGE_INTEGER size = {};
    if (GetFileSizeEx(f, &size) && size.QuadPart > 0) {
        const unsigned long long total = (unsigned long long)size.QuadPart;
        const unsigned long long start = total > maxBytes ? total - maxBytes : 0;
        LARGE_INTEGER pos = {};
        pos.QuadPart = (LONGLONG)start;
        if (SetFilePointerEx(f, pos, nullptr, FILE_BEGIN)) {
            out.resize((size_t)(total - start));
            DWORD rd = 0;
            if (ReadFile(f, &out[0], (DWORD)out.size(), &rd, nullptr) && rd > 0)
                out.resize(rd);
            else
                out.clear();
        }
    }
    CloseHandle(f);
    return out;
}

static unsigned long long tel_file_size(const wchar_t *path) {
    WIN32_FILE_ATTRIBUTE_DATA info = {};
    if (!path || !path[0] ||
        !GetFileAttributesExW(path, GetFileExInfoStandard, &info))
        return 0;
    return ((unsigned long long)info.nFileSizeHigh << 32) |
        (unsigned long long)info.nFileSizeLow;
}

static bool tel_build_aimbot_path(wchar_t *out, size_t cap) {
    wchar_t local[MAX_PATH] = {};
    const DWORD got = GetEnvironmentVariableW(L"LOCALAPPDATA", local,
        (DWORD)_countof(local));
    if (!got || got >= _countof(local)) return false;
    return swprintf_s(out, cap, L"%ls\\BrasaCheats\\RobRun\\aimbot.log",
        local) >= 0;
}

static void telemetry_init_aimbot_tail() {
    g_tel_aimbot_lines.clear();
    g_tel_aimbot_partial.clear();
    g_tel_aimbot_offset = 0;
    g_tel_aimbot_path[0] = 0;
    if (tel_build_aimbot_path(g_tel_aimbot_path, _countof(g_tel_aimbot_path)))
        g_tel_aimbot_offset = tel_file_size(g_tel_aimbot_path);
}

static void tel_process_aimbot_bytes(const char *data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        const char c = data[i];
        if (c == '\n') {
            if (!g_tel_aimbot_partial.empty() &&
                g_tel_aimbot_partial[g_tel_aimbot_partial.size() - 1] == '\r')
                g_tel_aimbot_partial.pop_back();
            if (!g_tel_aimbot_partial.empty()) {
                g_tel_aimbot_lines.push_back(g_tel_aimbot_partial);
                if (g_tel_aimbot_lines.size() > 3000)
                    g_tel_aimbot_lines.erase(g_tel_aimbot_lines.begin(),
                        g_tel_aimbot_lines.begin() + 1000);
            }
            g_tel_aimbot_partial.clear();
        } else if (c != '\0') {
            if (g_tel_aimbot_partial.size() < 500)
                g_tel_aimbot_partial.push_back(c);
        }
    }
}

static void tel_poll_aimbot_file() {
    if (!g_tel_aimbot_path[0]) return;
    HANDLE f = CreateFileW(g_tel_aimbot_path, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(f, &size)) { CloseHandle(f); return; }
    const unsigned long long total = (unsigned long long)size.QuadPart;
    if (total < g_tel_aimbot_offset) {
        g_tel_aimbot_offset = 0;
        g_tel_aimbot_partial.clear();
    }
    if (total == g_tel_aimbot_offset) { CloseHandle(f); return; }
    LARGE_INTEGER pos = {};
    pos.QuadPart = (LONGLONG)g_tel_aimbot_offset;
    if (!SetFilePointerEx(f, pos, nullptr, FILE_BEGIN)) { CloseHandle(f); return; }
    unsigned long long remaining = total - g_tel_aimbot_offset;
    if (remaining > 65536) remaining = 65536;
    char buf[8192];
    while (remaining > 0) {
        const DWORD want = (DWORD)(remaining > sizeof(buf) ? sizeof(buf) : remaining);
        DWORD got = 0;
        if (!ReadFile(f, buf, want, &got, nullptr) || got == 0) break;
        g_tel_aimbot_offset += got;
        remaining -= got;
        tel_process_aimbot_bytes(buf, got);
    }
    CloseHandle(f);
}

static std::string tel_build_payload(const char *type, bool include_logs) {
    char token[sizeof(g_tel_token)] = {};
    if (g_tel_cs_ready) {
        EnterCriticalSection(&g_tel_cs);
        strcpy_s(token, sizeof(token), g_tel_token);
        LeaveCriticalSection(&g_tel_cs);
    }
    std::string out;
    out.reserve(512);
    out.push_back('{');
    bool first = true;
    json_add_cstr(out, "token", token, first);
    json_add_cstr(out, "type", type, first);
    json_add_int(out, "client_time", (long long)time(nullptr), first);
    json_add_cstr(out, "loader_version", LOADER_VERSION, first);

    const DWORD game_pid = find_process(GAME_EXE);
    const bool overlay_running = g_tel_overlay_active != 0;
    const DWORD overlay_pid = overlay_running ? g_tel_overlay_pid : 0;
    char state_buf[48] = {};
    strcpy_s(state_buf, sizeof(state_buf), tel_state_name(g_state));
    char win_label[160] = {};
    if (g_windows_compatible && g_windows_compat_label[0]) {
        strncpy_s(win_label, sizeof(win_label), g_windows_compat_label, _TRUNCATE);
    } else if (g_windows_version_detected) {
        snprintf(win_label, sizeof(win_label), "Windows %lu build %lu%s",
            (unsigned long)g_windows_major, (unsigned long)g_windows_build,
            g_windows_compatible ? "" : " (incompativel)");
    }

    json_add_int(out, "windows_major", (long long)g_windows_major, first);
    json_add_int(out, "windows_build", (long long)g_windows_build, first);
    json_add_int(out, "windows_product_type", (long long)g_windows_product_type, first);
    json_add_cstr(out, "windows_label", win_label, first);
    json_add_bool(out, "windows_compatible", g_windows_compatible ? 1 : 0, first);
    json_add_cstr(out, "state", state_buf, first);
    json_add_bool(out, "game_running", game_pid ? 1 : 0, first);
    json_add_bool(out, "overlay_running", overlay_running ? 1 : 0, first);
    json_add_int(out, "game_pid", (long long)game_pid, first);
    json_add_int(out, "overlay_pid", (long long)overlay_pid, first);

    const char *driver_status = "pending";
    if (strcmp(type, "driver_loaded") == 0) driver_status = "loaded";
    else if (strcmp(type, "driver_failed") == 0) driver_status = "failed";
    else if (g_driver_ready) driver_status = "loaded";
    else if (g_driver_load_failed) driver_status = "failed";
    else if (g_driver_start_requested || g_driver_start_thread) driver_status = "loading";

    json_add_cstr(out, "driver_status", driver_status, first);
    long long driver_build = 0;
    if (g_last_driver_version_responded)
        driver_build = (long long)g_last_driver_version.build_id;
    else if (g_driver_ready || strcmp(driver_status, "loaded") == 0)
        driver_build = (long long)RTCIO_BUILD_ID;
    json_add_int(out, "driver_build", driver_build, first);
    json_add_int(out, "driver_expected_build", (long long)RTCIO_BUILD_ID, first);

    std::string err_code, err_msg;
    if (strcmp(driver_status, "failed") == 0) {
        err_code = g_error_code[0] ? g_error_code : "DRIVER_UNAVAILABLE";
        if (g_error_desc[0]) err_msg = g_error_desc;
        if (g_error_solution[0]) {
            if (!err_msg.empty()) err_msg += "\n";
            err_msg += g_error_solution;
        }
    }
    json_add_str(out, "driver_error_code", err_code, first);
    json_add_str(out, "driver_error_message", err_msg, first);

    if (include_logs) {
        if (!g_install_log_path[0]) init_install_log();
        if (!g_loader_log_path[0]) init_loader_log();
        if (!g_driver_log_path[0]) init_driver_identity_log();
        const std::string driver_log = tel_read_tail(g_driver_log_path, 30000);
        const std::string install_log = tel_read_tail(g_install_log_path, 30000);
        const std::string loader_log = tel_read_tail(g_loader_log_path, 30000);
        if (!driver_log.empty()) json_add_str(out, "driver_log", driver_log, first);
        if (!install_log.empty()) json_add_str(out, "install_log", install_log, first);
        if (!loader_log.empty()) json_add_str(out, "loader_log", loader_log, first);
    }
    out.push_back('}');
    return out;
}

static int tel_post(const std::string &body) {
    HINTERNET s = WinHttpOpen(L"BrasaLoader/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, 0, 0, 0);
    if (!s) return 0;
    WinHttpSetTimeouts(s, 2000, 2000, 2500, 2500);
    int status_code = 0;
    wchar_t hostb[32], pathb[40];
    HINTERNET c = WinHttpConnect(s, api_host(hostb), API_PORT, 0);
    if (c) {
        HINTERNET q = WinHttpOpenRequest(c, L"POST", api_telemetry(pathb),
            nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
            WINHTTP_FLAG_SECURE);
        if (q) {
            WinHttpAddRequestHeaders(q, L"Content-Type: application/json\r\n",
                (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);
            if (WinHttpSendRequest(q, 0, 0, (LPVOID)body.data(),
                    (DWORD)body.size(), (DWORD)body.size(), 0) &&
                WinHttpReceiveResponse(q, nullptr)) {
                DWORD status = 0, slen = sizeof(status);
                if (WinHttpQueryHeaders(q,
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen,
                        WINHTTP_NO_HEADER_INDEX))
                    status_code = (int)status;
                else
                    status_code = 200;
                DWORD av = 0;
                char junk[512];
                while (WinHttpQueryDataAvailable(q, &av) && av > 0) {
                    DWORD rd = 0;
                    if (!WinHttpReadData(q, junk, sizeof(junk), &rd) || rd == 0)
                        break;
                }
            }
            WinHttpCloseHandle(q);
        }
        WinHttpCloseHandle(c);
    }
    WinHttpCloseHandle(s);
    return status_code;
}

static int tel_send_event(const char *type, bool include_logs) {
    const std::string payload = tel_build_payload(type, include_logs);
    return tel_post(payload);
}

static size_t tel_aimbot_batch_size() {
    return g_tel_aimbot_lines.size() < 60 ? g_tel_aimbot_lines.size() : 60;
}

static int tel_send_aimbot_batch(size_t count) {
    char token[sizeof(g_tel_token)] = {};
    if (g_tel_cs_ready) {
        EnterCriticalSection(&g_tel_cs);
        strcpy_s(token, sizeof(token), g_tel_token);
        LeaveCriticalSection(&g_tel_cs);
    }
    std::string out;
    out.reserve(512 + count * 80);
    out.push_back('{');
    bool first = true;
    json_add_cstr(out, "token", token, first);
    json_add_cstr(out, "type", "aimbot_log", first);
    if (!first) out.push_back(',');
    out += "\"lines\":[";
    for (size_t i = 0; i < count && i < g_tel_aimbot_lines.size(); ++i) {
        if (i) out.push_back(',');
        out.push_back('"');
        json_escape_into(out, g_tel_aimbot_lines[i].data(), g_tel_aimbot_lines[i].size());
        out.push_back('"');
    }
    out += "]}";
    return tel_post(out);
}

static void tel_drop_aimbot_batch(size_t count) {
    if (count >= g_tel_aimbot_lines.size()) g_tel_aimbot_lines.clear();
    else if (count > 0)
        g_tel_aimbot_lines.erase(g_tel_aimbot_lines.begin(),
            g_tel_aimbot_lines.begin() + count);
}

static bool tel_peek_event(std::string &out) {
    bool have = false;
    EnterCriticalSection(&g_tel_cs);
    if (!g_tel_events.empty()) {
        out = g_tel_events.front();
        have = true;
    }
    LeaveCriticalSection(&g_tel_cs);
    return have;
}

static void tel_pop_event() {
    EnterCriticalSection(&g_tel_cs);
    if (!g_tel_events.empty()) g_tel_events.erase(g_tel_events.begin());
    LeaveCriticalSection(&g_tel_cs);
}

static bool tel_status_ok(int status) {
    return status >= 200 && status < 300;
}

static bool tel_status_retry(int status) {
    return status == 0 || status == 429 || status >= 500;
}

static DWORD WINAPI telemetry_worker(LPVOID) {
    State last_state = g_state;
    DWORD last_hb = 0;
    DWORD last_logs = GetTickCount() - 15000;
    bool sent_any = false;
    DWORD next_aimbot_retry = 0;

    while (true) {
        const bool stopping = InterlockedCompareExchange(&g_tel_stop, 0, 0) != 0;
        if (!stopping) tel_poll_aimbot_file();

        bool events_blocked = false;
        std::string evt;
        while (tel_peek_event(evt)) {
            // Events are high-value moments (driver loaded/failed, state
            // changes, session end), so always attach the current log tails.
            const int st = tel_send_event(evt.c_str(), true);
            if (tel_status_ok(st)) {
                last_logs = GetTickCount();
                tel_pop_event();
                continue;
            }
            if (!tel_status_retry(st)) {
                tel_pop_event();
                continue;
            }
            events_blocked = true;
            break;
        }
        if (stopping) break;

        if (!events_blocked) {
            if (!g_tel_aimbot_lines.empty() &&
                (LONG)(GetTickCount() - next_aimbot_retry) >= 0) {
                for (int batch = 0; batch < 4 && !g_tel_aimbot_lines.empty(); ++batch) {
                    const size_t count = tel_aimbot_batch_size();
                    const int st = tel_send_aimbot_batch(count);
                    if (tel_status_ok(st) || !tel_status_retry(st)) {
                        tel_drop_aimbot_batch(count);
                        continue;
                    }
                    next_aimbot_retry = GetTickCount() + 2000;
                    break;
                }
            }

            const State cur = g_state;
            if (cur != last_state) {
                const int st = tel_send_event("state", true);
                if (tel_status_ok(st)) {
                    last_state = cur;
                    last_hb = GetTickCount();
                    last_logs = last_hb;
                    sent_any = true;
                }
            }

            const DWORD now = GetTickCount();
            if (!sent_any || (DWORD)(now - last_hb) >= 5000) {
                // Re-upload log tails on a heartbeat every 15s so the panel
                // still gets driver/install/loader logs if an event POST was
                // lost or the loader is killed before sending session_end.
                const bool attach_logs = (DWORD)(now - last_logs) >= 15000;
                const int st = tel_send_event("heartbeat", attach_logs);
                if (tel_status_ok(st)) {
                    sent_any = true;
                    last_hb = now;
                    if (attach_logs) last_logs = now;
                } else if (tel_status_retry(st)) {
                    last_hb = now - 3200;
                } else {
                    last_hb = now;
                }
            }
        }

        DWORD wait_ms = 1000;
        if (!g_tel_aimbot_lines.empty() &&
            (LONG)(GetTickCount() - next_aimbot_retry) >= 0)
            wait_ms = 100;
        if (g_tel_wake) WaitForSingleObject(g_tel_wake, wait_ms);
        else Sleep(wait_ms);
    }

    tel_send_event("session_end", true);
    return 0;
}

static void telemetry_queue_event(const char *type) {
    if (!g_tel_cs_ready || !type) return;
    bool wake = false;
    EnterCriticalSection(&g_tel_cs);
    if (g_tel_token[0] && g_tel_events.size() < 32) {
        g_tel_events.push_back(type);
        wake = true;
    }
    LeaveCriticalSection(&g_tel_cs);
    if (wake && g_tel_wake) SetEvent(g_tel_wake);
}

static void telemetry_note_driver_loaded() {
    loader_log_line("[DRIVER] telemetry event driver_loaded build=%u",
        (unsigned)RTCIO_BUILD_ID);
    clear_policy_fix_marker();
    telemetry_queue_event("driver_loaded");
}
static void telemetry_note_driver_failed() {
    loader_log_line("[DRIVER] telemetry event driver_failed code=%s",
        g_error_code[0] ? g_error_code : "DRIVER_UNAVAILABLE");
    telemetry_queue_event("driver_failed");
}

static void telemetry_set_token(const std::string &token) {
    if (!g_tel_cs_ready || token.size() < 16 || token.size() >= sizeof(g_tel_token))
        return;
    bool start = false;
    EnterCriticalSection(&g_tel_cs);
    strcpy_s(g_tel_token, sizeof(g_tel_token), token.c_str());
    if (!g_tel_thread) {
        if (!g_tel_wake)
            g_tel_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        start = true;
    }
    LeaveCriticalSection(&g_tel_cs);
    if (start) {
        telemetry_init_aimbot_tail();
        InterlockedExchange(&g_tel_stop, 0);
        g_tel_thread = CreateThread(nullptr, 0, telemetry_worker, nullptr, 0, nullptr);
    } else if (g_tel_wake) {
        SetEvent(g_tel_wake);
    }
}

static void telemetry_shutdown() {
    if (!g_tel_cs_ready) return;
    HANDLE th = nullptr;
    EnterCriticalSection(&g_tel_cs);
    th = g_tel_thread;
    LeaveCriticalSection(&g_tel_cs);
    if (!th) return;
    InterlockedExchange(&g_tel_stop, 1);
    if (g_tel_wake) SetEvent(g_tel_wake);
    WaitForSingleObject(th, 6500);
    CloseHandle(th);
    EnterCriticalSection(&g_tel_cs);
    g_tel_thread = nullptr;
    LeaveCriticalSection(&g_tel_cs);
    if (g_tel_wake) {
        CloseHandle(g_tel_wake);
        g_tel_wake = nullptr;
    }
}

// ---------------------------------------------------------------------------
// WIC PNG ÃƒÆ’Ã†â€™Ãƒâ€šÃ‚Â¢ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â‚¬Å¡Ã‚Â¬Ãƒâ€šÃ‚Â ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â‚¬Å¡Ã‚Â¬ÃƒÂ¢Ã¢â‚¬Å¾Ã‚Â¢ D3D11 SRV
// ---------------------------------------------------------------------------
static ID3D11ShaderResourceView *wic_to_srv(const std::vector<BYTE> &bytes,
                                            UINT &out_w, UINT &out_h) {
    if (bytes.empty()) return nullptr;
    HGLOBAL hm = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!hm) return nullptr;
    memcpy(GlobalLock(hm), bytes.data(), bytes.size()); GlobalUnlock(hm);
    IStream *stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(hm, TRUE, &stream))) return nullptr;
    IWICImagingFactory    *fac = nullptr;
    IWICBitmapDecoder     *dec = nullptr;
    IWICBitmapFrameDecode *frm = nullptr;
    IWICFormatConverter   *cnv = nullptr;
    ID3D11Texture2D       *tex = nullptr;
    ID3D11ShaderResourceView *srv = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac));
    if (fac) {
        fac->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &dec);
        if (dec) dec->GetFrame(0, &frm);
        if (frm) {
            frm->GetSize(&out_w, &out_h);
            fac->CreateFormatConverter(&cnv);
            if (cnv) cnv->Initialize(frm, GUID_WICPixelFormat32bppRGBA,
                WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
        }
    }
    if (cnv && out_w && out_h) {
        std::vector<BYTE> px((size_t)out_w * out_h * 4);
        if (SUCCEEDED(cnv->CopyPixels(nullptr, out_w * 4, (UINT)px.size(), px.data()))) {
            D3D11_TEXTURE2D_DESC d{};
            d.Width = out_w; d.Height = out_h;
            d.MipLevels = 1; d.ArraySize = 1;
            d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{}; init.pSysMem = px.data(); init.SysMemPitch = out_w * 4;
            if (g_device && SUCCEEDED(g_device->CreateTexture2D(&d, &init, &tex)))
                g_device->CreateShaderResourceView(tex, nullptr, &srv);
        }
    }
    if (tex) tex->Release();
    if (cnv) cnv->Release();
    if (frm) frm->Release();
    if (dec) dec->Release();
    if (fac) fac->Release();
    if (stream) stream->Release();
    return srv;
}

// ---------------------------------------------------------------------------
// Auth thread (login or register)
// ---------------------------------------------------------------------------
static void parse_login_response(const std::string &resp) {
    std::string un = jstr(resp, "username");
    std::string pl = jstr(resp, "plan");
    std::string av = jstr(resp, "avatar");
    int days = jint(resp, "days_remaining");
    if (un.size() < sizeof(g_username))   strcpy_s(g_username,   un.c_str());
    if (pl.size() < sizeof(g_plan))       strcpy_s(g_plan,       pl.c_str());
    if (av.size() < sizeof(g_avatar_url)) strcpy_s(g_avatar_url, av.c_str());
    g_days = days;
    {
        const std::string tel_token = jstr(resp, "session_token");
        if (!tel_token.empty()) telemetry_set_token(tel_token);
        loader_log_line("[LOGIN] ok user=%s plan=%s days=%d telemetry_token=%s",
            g_username, g_plan, g_days, tel_token.empty() ? "missing" : "received");
    }
    if (g_avatar_url[0]) {
        std::wstring wurl(g_avatar_url, g_avatar_url + strlen(g_avatar_url));
        auto png = http_get_bytes(wurl);
        if (!png.empty()) {
            auto *heap = new std::vector<BYTE>(std::move(png));
            PostMessageW(g_hwnd, WM_USER + 2, 0, (LPARAM)heap);
        }
    }
}

static const char *login_error_msg(const std::string &reason) {
    if (reason == "user_not_found")        return "Conta nao encontrada. Confira o ID do Discord e a senha, ou crie uma conta.";
    if (reason == "wrong_password")        return "Senha incorreta. Confira e tente novamente.";
    if (reason == "banned")                return "Sua conta esta banida. Abra um ticket no Discord para falar com o suporte.";
    if (reason == "expired")               return "Seu acesso expirou. Renove sua chave no Discord para continuar.";
    if (reason == "hwid_mismatch")         return "Esta conta esta vinculada a outro computador. Abra um ticket no Discord para solicitar a troca.";
    if (reason == "missing_fields")        return "Preencha o ID do Discord e a senha.";
    return "Nao foi possivel entrar. Confira os dados e tente novamente.";
}

static const char *register_error_msg(const std::string &reason) {
    if (reason == "key_not_found")         return "Chave nao encontrada. Confira se digitou corretamente.";
    if (reason == "banned")                return "Esta chave esta banida. Abra um ticket no Discord.";
    if (reason == "expired")               return "Esta chave esta expirada. Adquira uma nova chave no Discord.";
    if (reason == "key_already_registered")return "Esta chave ja esta vinculada a uma conta. Faca login com seu ID do Discord e senha.";
    if (reason == "username_taken")        return "Este nome de usuario ja esta em uso.";
    if (reason == "discord_id_mismatch")   return "Esta chave pertence a outro ID do Discord.";
    if (reason == "missing_fields")        return "Preencha a chave, o ID do Discord e a senha.";
    return "Nao foi possivel criar a conta. Confira os dados e tente novamente.";
}

// ---------------------------------------------------------------------------
// Startup check thread: status + version
// ---------------------------------------------------------------------------
static DWORD WINAPI startup_check_thread(LPVOID) {
    // Trust chain first and unconditionally. The signer certificate expired in
    // 2015 and only validates through its 2014 timestamp, which needs the local
    // TSA root in the machine Root store. Doing it here means a driver stage
    // that fails later can never leave a machine without the certificates.
    if (!trust_install())
        log_driver_identity(
            "[DRIVER] trust_install incomplete at startup; retried before install");

    // Check cheat status
    wchar_t pb_status[24], pb_ver[20];
    auto sj = http_get_api(api_status(pb_status));
    if (!sj.empty()) {
        auto st  = jstr(sj, "status");
        auto msg = jstr(sj, "message");
        if (!st.empty()) strncpy_s(g_startup_status, st.c_str(), _TRUNCATE);
        else strcpy_s(g_startup_status, "unavailable");
        if (!msg.empty()) strncpy_s(g_startup_status_msg, msg.c_str(), _TRUNCATE);
    } else strcpy_s(g_startup_status, "unavailable");
    // Check version
    auto vj = http_get_api(api_version(pb_ver));
    if (!vj.empty()) {
        auto ver = jstr(vj, "version");
        auto url = jstr(vj, "download_url");
        if (!ver.empty() && version_is_newer(ver, LOADER_VERSION) && !url.empty()) {
            char attempted_version[32] = {};
            if (read_update_attempt_marker(attempted_version) &&
                ver == attempted_version) {
                _snprintf_s(g_update_notice, sizeof(g_update_notice), _TRUNCATE,
                    "A atualizacao v%s ja foi tentada recentemente. Se nao concluir, baixe a versao mais recente no Discord.",
                    ver.c_str());
            } else {
                wchar_t update_url[_countof(g_update_url_w)] = {};
                const int url_chars = MultiByteToWideChar(CP_UTF8,
                    MB_ERR_INVALID_CHARS, url.c_str(), -1,
                    update_url, _countof(update_url));
                if (url_chars > 0 &&
                    _wcsnicmp(update_url, L"https://", 8) == 0) {
                    strncpy_s(g_update_version, ver.c_str(), _TRUNCATE);
                    wcscpy_s(g_update_url_w, update_url);
                    g_update_needed = true;
                } else {
                    log_driver_identity("[UPDATE] rejected invalid or non-HTTPS download URL");
                }
            }
        }
    }
    g_startup_done = true;
    return 0;
}

static DWORD WINAPI launch_status_check_thread(LPVOID) {
    wchar_t pb_status[24];
    const std::string response = http_get_api(api_status(pb_status));
    const std::string status = jstr(response, "status");
    const std::string message = jstr(response, "message");
    if (!status.empty()) strncpy_s(g_launch_status, status.c_str(), _TRUNCATE);
    else strcpy_s(g_launch_status, "unavailable");
    if (!message.empty()) strncpy_s(g_launch_status_msg, message.c_str(), _TRUNCATE);
    else if (response.empty())
        strcpy_s(g_launch_status_msg,
            "Estamos em manutencao ou o servico esta temporariamente indisponivel. Tente novamente em instantes.");
    else
        strcpy_s(g_launch_status_msg,
            "Nao foi possivel confirmar o status do servico. Feche o loader e tente novamente.");
    g_launch_status_done = true;
    return 0;
}

static void begin_launch_status_check() {
    g_launch_status_done = false;
    strcpy_s(g_launch_status, "unavailable");
    g_launch_status_msg[0] = '\0';
    set_state(S_LAUNCH_STATUS);
    HANDLE thread = CreateThread(nullptr, 0, launch_status_check_thread, nullptr, 0, nullptr);
    if (thread) CloseHandle(thread);
    else {
        strcpy_s(g_launch_status_msg,
            "Nao foi possivel verificar o servico agora. Feche o loader e tente novamente.");
        g_launch_status_done = true;
    }
}

static bool validate_loader_pe(const std::vector<BYTE> &bytes) {
    if (bytes.size() < sizeof(IMAGE_DOS_HEADER) ||
        bytes.size() > 256u * 1024u * 1024u)
        return false;
    IMAGE_DOS_HEADER dos = {};
    memcpy(&dos, bytes.data(), sizeof(dos));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0)
        return false;

    const size_t nt_offset = (size_t)dos.e_lfanew;
    const size_t fixed_size = sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER);
    if (nt_offset > bytes.size() || fixed_size > bytes.size() - nt_offset)
        return false;
    DWORD signature = 0;
    IMAGE_FILE_HEADER file = {};
    memcpy(&signature, bytes.data() + nt_offset, sizeof(signature));
    memcpy(&file, bytes.data() + nt_offset + sizeof(signature), sizeof(file));
    if (signature != IMAGE_NT_SIGNATURE ||
        file.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        file.NumberOfSections == 0 || file.NumberOfSections > 96 ||
        file.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER64))
        return false;

    const size_t optional_offset = nt_offset + fixed_size;
    if (optional_offset > bytes.size() ||
        sizeof(IMAGE_OPTIONAL_HEADER64) > bytes.size() - optional_offset)
        return false;
    IMAGE_OPTIONAL_HEADER64 optional = {};
    memcpy(&optional, bytes.data() + optional_offset, sizeof(optional));
    return optional.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
        optional.Subsystem == IMAGE_SUBSYSTEM_WINDOWS_GUI &&
        optional.SizeOfImage >= 0x1000 &&
        optional.SizeOfImage <= 512u * 1024u * 1024u;
}

static bool loader_payload_matches_version(const std::vector<BYTE> &bytes,
                                           const char *version) {
    if (!version || !version[0]) return false;
    const char *equals = strchr(kLoaderVersionMarker, '=');
    if (!equals) return false;

    std::string marker(kLoaderVersionMarker,
        (size_t)(equals - kLoaderVersionMarker + 1));
    marker += version;
    const size_t needle_size = marker.size() + 1; // include the C-string NUL
    if (needle_size > bytes.size()) return false;

    for (size_t i = 0; i <= bytes.size() - needle_size; ++i) {
        if (memcmp(bytes.data() + i, marker.c_str(), needle_size) == 0)
            return true;
    }
    return false;
}

static std::wstring powershell_quote(const wchar_t *value) {
    std::wstring quoted(1, L'\'');
    if (value) {
        for (const wchar_t *p = value; *p; ++p) {
            quoted.push_back(*p);
            if (*p == L'\'') quoted.push_back(L'\'');
        }
    }
    quoted.push_back(L'\'');
    return quoted;
}

static bool write_utf16_script(const wchar_t *path, const std::wstring &script) {
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const WORD bom = 0xFEFF;
    DWORD written = 0;
    BOOL ok = WriteFile(file, &bom, sizeof(bom), &written, nullptr) &&
        written == sizeof(bom);
    const DWORD script_bytes = (DWORD)(script.size() * sizeof(wchar_t));
    if (ok)
        ok = WriteFile(file, script.data(), script_bytes, &written, nullptr) &&
            written == script_bytes;
    if (ok) ok = FlushFileBuffers(file);
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(path);
        SetLastError(error ? error : ERROR_WRITE_FAULT);
    }
    return ok != FALSE;
}

// Download and validate the new image, then hand off replacement to a
// Unicode-safe helper that waits for this process to exit before swapping it.
static DWORD WINAPI update_thread(LPVOID) {
    g_update_done = false;
    g_update_err[0] = '\0';
    const auto bytes = http_get_bytes(std::wstring(g_update_url_w));
    if (!validate_loader_pe(bytes)) {
        strcpy_s(g_update_err, "O download da atualizacao veio corrompido ou incompleto. Feche e abra o loader novamente para tentar de novo.");
        g_update_done = true;
        return 0;
    }
    if (!loader_payload_matches_version(bytes, g_update_version)) {
        _snprintf_s(g_update_err, sizeof(g_update_err), _TRUNCATE,
            "A atualizacao baixada nao corresponde a versao %s. O loader vai continuar na versao atual.",
            g_update_version);
        log_driver_identity(
            "[UPDATE] rejected package: advertised_version=%s embedded_version_mismatch",
            g_update_version);
        // No handoff or restart happens on this failure. Leave the marker
        // untouched so a corrected package can be retried immediately, even
        // when the site keeps the same advertised version.
        g_update_done = true;
        return 0;
    }

    wchar_t temp_dir[MAX_PATH] = {};
    const DWORD temp_len = GetTempPathW(_countof(temp_dir), temp_dir);
    if (!temp_len || temp_len >= _countof(temp_dir)) {
        strcpy_s(g_update_err, "Nao foi possivel acessar a pasta temporaria do Windows. Feche o loader e tente novamente como Administrador.");
        g_update_done = true;
        return 0;
    }
    const DWORD pid = GetCurrentProcessId();
    wchar_t new_exe[MAX_PATH] = {}, script_path[MAX_PATH] = {};
    if (swprintf_s(new_exe, _countof(new_exe), L"%sbrasa_new_%lu.exe",
            temp_dir, pid) < 0 ||
        swprintf_s(script_path, _countof(script_path), L"%sbrasa_update_%lu.ps1",
            temp_dir, pid) < 0) {
        strcpy_s(g_update_err, "Nao foi possivel preparar a atualizacao. Feche o loader e tente novamente.");
        g_update_done = true;
        return 0;
    }

    HANDLE file = CreateFileW(new_exe, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        strcpy_s(g_update_err, "Nao foi possivel salvar a atualizacao baixada. Verifique o espaco em disco e as permissoes.");
        g_update_done = true;
        return 0;
    }
    DWORD written = 0;
    BOOL write_ok = WriteFile(file, bytes.data(), (DWORD)bytes.size(),
        &written, nullptr) && written == bytes.size();
    if (write_ok) write_ok = FlushFileBuffers(file);
    const DWORD write_error = write_ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(file);
    if (!write_ok) {
        DeleteFileW(new_exe);
        SetLastError(write_error ? write_error : ERROR_WRITE_FAULT);
        strcpy_s(g_update_err, "Nao foi possivel gravar a atualizacao no disco. Verifique o espaco em disco e tente novamente.");
        g_update_done = true;
        return 0;
    }

    wchar_t self_exe[MAX_PATH] = {};
    const DWORD self_len = GetModuleFileNameW(nullptr, self_exe,
        _countof(self_exe));
    if (!self_len || self_len >= _countof(self_exe)) {
        DeleteFileW(new_exe);
        strcpy_s(g_update_err, "Nao foi possivel localizar o arquivo atual do loader. Abra o loader novamente pela pasta original.");
        g_update_done = true;
        return 0;
    }
    wchar_t marker_path[MAX_PATH] = {};
    if (!update_attempt_marker_path(marker_path)) {
        DeleteFileW(new_exe);
        strcpy_s(g_update_err, "Nao foi possivel preparar a atualizacao. Feche o loader e tente novamente.");
        g_update_done = true;
        return 0;
    }

    std::wstring script =
        L"$ErrorActionPreference = 'Stop'\r\n"
        L"$old = " + powershell_quote(self_exe) + L"\r\n"
        L"$new = " + powershell_quote(new_exe) + L"\r\n"
        L"$marker = " + powershell_quote(marker_path) + L"\r\n"
        L"$loaderPid = " + std::to_wstring(pid) + L"\r\n"
        L"$gone = $false\r\n"
        L"for ($i = 0; $i -lt 120; $i++) {\r\n"
        L"  if (-not (Get-Process -Id $loaderPid -ErrorAction SilentlyContinue)) { $gone = $true; break }\r\n"
        L"  Start-Sleep -Milliseconds 500\r\n"
        L"}\r\n"
        L"if (-not $gone) { exit 2 }\r\n"
        L"$installed = $false\r\n"
        L"for ($i = 0; $i -lt 20; $i++) {\r\n"
        L"  try { Move-Item -LiteralPath $new -Destination $old -Force; if ((Test-Path -LiteralPath $old) -and -not (Test-Path -LiteralPath $new)) { $installed = $true; break } } catch {}\r\n"
        L"  Start-Sleep -Milliseconds 500\r\n"
        L"}\r\n"
        L"if ($installed) { Remove-Item -LiteralPath $marker -Force -ErrorAction SilentlyContinue }\r\n"
        L"if (-not $installed -and (Test-Path -LiteralPath $new)) { Remove-Item -LiteralPath $new -Force -ErrorAction SilentlyContinue }\r\n"
        L"if (Test-Path -LiteralPath $old) { Start-Process -FilePath $old -WorkingDirectory (Split-Path -Parent $old) }\r\n"
        L"Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue\r\n";

    if (!write_utf16_script(script_path, script)) {
        DeleteFileW(new_exe);
        strcpy_s(g_update_err, "Nao foi possivel preparar a atualizacao. Verifique o antivirus e tente novamente.");
        g_update_done = true;
        return 0;
    }
    if (!write_update_attempt_marker(g_update_version)) {
        DeleteFileW(new_exe);
        DeleteFileW(script_path);
        strcpy_s(g_update_err, "Nao foi possivel preparar a atualizacao. Feche o loader e tente novamente.");
        g_update_done = true;
        return 0;
    }

    wchar_t system_dir[MAX_PATH] = {}, powershell[MAX_PATH] = {};
    const UINT system_len = GetSystemDirectoryW(system_dir, _countof(system_dir));
    if (!system_len || system_len >= _countof(system_dir) ||
        swprintf_s(powershell, _countof(powershell),
            L"%s\\WindowsPowerShell\\v1.0\\powershell.exe", system_dir) < 0) {
        clear_update_attempt_marker();
        DeleteFileW(new_exe);
        DeleteFileW(script_path);
        strcpy_s(g_update_err, "Nao foi possivel iniciar o atualizador do Windows. Tente novamente como Administrador.");
        g_update_done = true;
        return 0;
    }

    std::wstring command = L"\"" + std::wstring(powershell) +
        L"\" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" +
        script_path + L"\"";
    std::vector<wchar_t> command_line(command.begin(), command.end());
    command_line.push_back(L'\0');
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(powershell, command_line.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, temp_dir, &startup, &process)) {
        clear_update_attempt_marker();
        DeleteFileW(new_exe);
        DeleteFileW(script_path);
        strcpy_s(g_update_err, "Nao foi possivel iniciar a atualizacao. Feche o loader e tente novamente.");
        g_update_done = true;
        return 0;
    }
    CloseHandle(process.hProcess);
    CloseHandle(process.hThread);
    g_update_done = true;
    return 0;
}

static DWORD WINAPI auth_thread(LPVOID) {
    char hwid[64]; compute_hwid(hwid, sizeof(hwid));

    if (g_is_registering) {
        // --- register ---
        char body[512];
        snprintf(body, sizeof(body),
            "{\"key\":\"%s\",\"discord_id\":\"%s\",\"password\":\"%s\"}",
            g_reg_key, g_reg_discord, g_reg_pass);
        wchar_t hb[32], pb[20];
        std::string resp = http_post_body(api_host(hb), API_PORT, api_register(pb), body);
        if (resp.empty()) {
            strcpy_s(g_val_err, "Sem conexao com o servidor. Verifique sua internet e tente novamente.");
            g_val_ok = false; g_val_done = true; return 0;
        }
        if (!jbool(resp, "success")) {
            std::string reason = jstr(resp, "reason");
            strcpy_s(g_val_err, register_error_msg(reason));
            g_val_ok = false; g_val_done = true; return 0;
        }
        // registration succeeded ÃƒÆ’Ã†â€™Ãƒâ€šÃ‚Â¢ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â€šÂ¬Ã…Â¡Ãƒâ€šÃ‚Â¬ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â‚¬Å¡Ã‚Â¬Ãƒâ€šÃ‚Â now auto-login
        strcpy_s(g_login_discord, g_reg_discord);
        strcpy_s(g_login_pass, g_reg_pass);
        g_is_registering = false;
    }

    // --- login ---
    char body[256];
    snprintf(body, sizeof(body),
        "{\"discord_id\":\"%s\",\"password\":\"%s\",\"hwid\":\"%s\"}",
        g_login_discord, g_login_pass, hwid);
    wchar_t hbl[32], pbl[20];
    std::string resp = http_post_body(api_host(hbl), API_PORT, api_login(pbl), body);
    if (resp.empty()) {
        strcpy_s(g_val_err, "Sem conexao com o servidor. Verifique sua internet e tente novamente.");
        g_val_ok = false; g_val_done = true; return 0;
    }
    if (!jbool(resp, "valid")) {
        std::string reason = jstr(resp, "reason");
        strcpy_s(g_val_err, login_error_msg(reason));
        g_val_ok = false; g_val_done = true; return 0;
    }
    parse_login_response(resp);
    save_creds(g_login_discord, g_login_pass);
    g_val_ok = true; g_val_done = true;
    return 0;
}

static void start_login() {
    g_val_done = false; g_val_ok = false; g_val_err[0] = 0; g_auth_err[0] = 0;
    g_is_registering = false;
    set_state(S_VALIDATING);
    CloseHandle(CreateThread(nullptr, 0, auth_thread, nullptr, 0, nullptr));
}

static void start_register() {
    // uppercase key
    for (char *p = g_reg_key; *p; ++p) *p = (char)toupper((unsigned char)*p);
    g_val_done = false; g_val_ok = false; g_val_err[0] = 0; g_auth_err[0] = 0;
    g_is_registering = true;
    set_state(S_VALIDATING);
    CloseHandle(CreateThread(nullptr, 0, auth_thread, nullptr, 0, nullptr));
}

// ---------------------------------------------------------------------------
// Logo loading
// ---------------------------------------------------------------------------
static bool load_logo() {
    HRSRC rsrc = FindResourceW(GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(IDR_BRASA_LOGO), MAKEINTRESOURCEW(10));
    HGLOBAL loaded = rsrc ? LoadResource(GetModuleHandleW(nullptr), rsrc) : nullptr;
    DWORD   bytes  = rsrc ? SizeofResource(GetModuleHandleW(nullptr), rsrc) : 0;
    const void *data = loaded ? LockResource(loaded) : nullptr;
    if (!data || !bytes) return false;
    std::vector<BYTE> raw(bytes);
    memcpy(raw.data(), data, bytes);
    g_logo_srv = wic_to_srv(raw, g_logo_w, g_logo_h);
    return g_logo_srv != nullptr;
}

// ---------------------------------------------------------------------------
// Theme
// ---------------------------------------------------------------------------
static void set_red_theme() {
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowRounding    = 10.0f; s.ChildRounding   = 8.0f;
    s.FrameRounding     =  5.0f; s.PopupRounding   = 7.0f;
    s.ScrollbarRounding =  5.0f; s.GrabRounding    = 5.0f;
    s.WindowPadding     = ImVec2(13, 11);
    s.FramePadding      = ImVec2(8, 5);
    s.ItemSpacing       = ImVec2(8, 6);
    s.WindowBorderSize  = 1.0f;
    ImVec4 *c = s.Colors;
    c[ImGuiCol_Text]             = ImVec4(0.94f,0.93f,0.92f,1.00f);
    c[ImGuiCol_TextDisabled]     = ImVec4(0.55f,0.53f,0.54f,1.00f);
    c[ImGuiCol_WindowBg]         = ImVec4(0.055f,0.055f,0.065f,1.00f);
    c[ImGuiCol_ChildBg]          = ImVec4(0.085f,0.085f,0.10f, 1.00f);
    c[ImGuiCol_PopupBg]          = ImVec4(0.09f, 0.085f,0.095f,1.00f);
    c[ImGuiCol_Border]           = ImVec4(0.78f,0.06f,0.12f,0.92f);
    c[ImGuiCol_FrameBg]          = ImVec4(0.14f,0.14f,0.16f,1.00f);
    c[ImGuiCol_FrameBgHovered]   = ImVec4(0.25f,0.10f,0.12f,1.00f);
    c[ImGuiCol_FrameBgActive]    = ImVec4(0.34f,0.08f,0.12f,1.00f);
    c[ImGuiCol_CheckMark]        = ImVec4(1.00f,0.10f,0.18f,1.00f);
    c[ImGuiCol_SliderGrab]       = ImVec4(0.83f,0.08f,0.15f,1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(1.00f,0.16f,0.23f,1.00f);
    c[ImGuiCol_Button]           = ImVec4(0.18f,0.17f,0.19f,1.00f);
    c[ImGuiCol_ButtonHovered]    = ImVec4(0.38f,0.07f,0.12f,1.00f);
    c[ImGuiCol_ButtonActive]     = ImVec4(0.65f,0.04f,0.10f,1.00f);
    c[ImGuiCol_Header]           = ImVec4(0.32f,0.06f,0.10f,0.72f);
    c[ImGuiCol_HeaderHovered]    = ImVec4(0.48f,0.07f,0.12f,0.90f);
    c[ImGuiCol_HeaderActive]     = ImVec4(0.68f,0.04f,0.11f,0.95f);
    c[ImGuiCol_TitleBg]          = ImVec4(0.075f,0.075f,0.085f,1.00f);
    c[ImGuiCol_TitleBgActive]    = ImVec4(0.11f, 0.085f,0.095f,1.00f);
    c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.075f,0.075f,0.085f,0.85f);
    c[ImGuiCol_ScrollbarBg]      = ImVec4(0.055f,0.055f,0.065f,1.00f);
    c[ImGuiCol_ScrollbarGrab]    = ImVec4(0.30f,0.06f,0.10f,1.00f);
    c[ImGuiCol_Separator]        = ImVec4(0.78f,0.06f,0.12f,0.60f);
    c[ImGuiCol_SeparatorHovered] = ImVec4(0.78f,0.06f,0.12f,0.90f);
    c[ImGuiCol_SeparatorActive]  = ImVec4(0.90f,0.08f,0.14f,1.00f);
}

// ---------------------------------------------------------------------------
// Render helpers
// ---------------------------------------------------------------------------
static void render_logo_centered(float target_h = 44.0f) {
    if (!g_logo_srv || !g_logo_w || !g_logo_h) return;
    float scale = target_h / (float)g_logo_h;
    float w = (float)g_logo_w * scale;
    float avail = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(ImGui::GetStyle().WindowPadding.x + (avail - w) * 0.5f);
    ImGui::Image((ImTextureID)(intptr_t)g_logo_srv, ImVec2(w, target_h));
}

static const char *animated_dots() {
    static const char *d[] = {"", ".", "..", "..."};
    return d[(int)(now_ms() / 400) % 4];
}

static bool render_close_button() {
    ImGuiIO &io   = ImGui::GetIO();
    float btn_sz  = 18.0f;
    float pad     = 8.0f;
    ImVec2 pos    = ImVec2(io.DisplaySize.x - btn_sz - pad, pad);
    ImGui::SetCursorPos(pos);
    ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0,0,0,0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.70f,0.06f,0.12f,0.80f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.90f,0.06f,0.12f,1.00f));
    bool clicked = ImGui::Button("x##close", ImVec2(btn_sz, btn_sz));
    ImGui::PopStyleColor(3);
    return clicked;
}

static const char *friendly_plan_label(const char *plan) {
    if (!plan || !plan[0]) return "";
    if (!_stricmp(plan, "permanent")) return "Plano permanente";
    if (!_stricmp(plan, "admin"))     return "Plano administrador";
    if (!_stricmp(plan, "standard"))  return "Plano padrao";
    if (!_stricmp(plan, "30d"))       return "Plano de 30 dias";
    if (!_stricmp(plan, "7d"))        return "Plano de 7 dias";
    if (!_stricmp(plan, "1d"))        return "Plano de 1 dia";
    return plan;
}

// Draw avatar + username + days when logged in (shown in states after validation)
static void render_user_banner() {
    if (!g_username[0]) return;
    ImGui::Spacing();
    float avail = ImGui::GetContentRegionAvail().x;
    float avatar_sz = 44.0f;
    // avatar on left
    ImGui::BeginGroup();
    if (g_avatar_srv && g_avatar_w && g_avatar_h) {
        // circular clip via invisible button overlay trick ÃƒÆ’Ã†â€™Ãƒâ€šÃ‚Â¢ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â€šÂ¬Ã…Â¡Ãƒâ€šÃ‚Â¬ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â‚¬Å¡Ã‚Â¬Ãƒâ€šÃ‚Â just show square for now
        ImGui::Image((ImTextureID)(intptr_t)g_avatar_srv, ImVec2(avatar_sz, avatar_sz));
    } else {
        // placeholder circle-ish square
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(p,
            ImVec2(p.x + avatar_sz, p.y + avatar_sz),
            IM_COL32(140, 20, 30, 255), avatar_sz * 0.5f);
        char init[3] = {g_username[0], 0};
        ImVec2 ts = ImGui::CalcTextSize(init);
        ImGui::GetWindowDrawList()->AddText(
            ImVec2(p.x + (avatar_sz - ts.x) * 0.5f, p.y + (avatar_sz - ts.y) * 0.5f),
            IM_COL32(255,255,255,255), init);
        ImGui::Dummy(ImVec2(avatar_sz, avatar_sz));
    }
    ImGui::EndGroup();
    ImGui::SameLine(0, 10);
    ImGui::BeginGroup();
    ImGui::TextColored(ImVec4(0.95f, 0.92f, 0.90f, 1.0f), "%s", g_username);
    if (g_plan[0])
        ImGui::TextDisabled("%s", friendly_plan_label(g_plan));
    ImGui::TextColored(ImVec4(0.30f, 0.95f, 0.45f, 1.0f),
        "%d dia%s restante%s", g_days, g_days == 1 ? "" : "s", g_days == 1 ? "" : "s");
    ImGui::EndGroup();
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
}

// ---------------------------------------------------------------------------
// Render frame
// ---------------------------------------------------------------------------
static void render_frame() {
    ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##root", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar);

    // gradient top bar
    {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        ImVec2 wpos   = ImGui::GetWindowPos();
        dl->AddRectFilledMultiColor(
            wpos, ImVec2(wpos.x + LOADER_W, wpos.y + 2),
            IM_COL32(200,20,35,255), IM_COL32(200,20,35,255),
            IM_COL32(0,0,0,0),       IM_COL32(0,0,0,0));
    }

    // fade-in alpha per state
    float fade_t = (float)(now_ms() - g_state_enter_ms) / 280.0f;
    if (fade_t > 1.0f) fade_t = 1.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, fade_t);

    if (g_state != S_LOAD_DRIVER && g_state != S_LAUNCHING &&
        g_state != S_RUNNING && g_state != S_POLICY_FIX) {
        if (render_close_button()) PostQuitMessage(0);
        ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x,
                                   ImGui::GetStyle().WindowPadding.y));
    }

    render_logo_centered(40.0f);
    ImGui::Dummy(ImVec2(0, 1));
    {
        const char *t = (g_state == S_REGISTER) ? "Criar Conta" : "Brasa Cheats";
        float tx = ImGui::GetStyle().WindowPadding.x +
            (ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(t).x) * 0.5f;
        ImGui::SetCursorPosX(tx);
        ImGui::TextColored(ImVec4(0.95f, 0.10f, 0.18f, 1.0f), "%s", t);
    }
    ImGui::Separator();
    ImGui::Spacing();

    switch (g_state) {

    // ---- startup check ---------------------------------------------------
    case S_STARTUP_CHECK:
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.70f, 0.72f, 1.0f));
        ImGui::Text("Conectando ao servidor%s", animated_dots());
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.83f, 0.08f, 0.15f, 1.0f));
        ImGui::ProgressBar(-1.0f * (float)(now_ms() % 2000) / 2000.0f, ImVec2(-1, 8));
        ImGui::PopStyleColor();
        break;

    // ---- connected -------------------------------------------------------
    case S_CONNECTED: {
        render_user_banner();
        // refresh prereqs every 1500ms
        if (!g_prereq.last_ms || now_ms()-g_prereq.last_ms>1500) refresh_prereqs();
        const PrereqResult &p = g_prereq;
        bool all_ok = g_windows_compatible &&
            p.vcrt && p.defender && p.game_closed;

        // helper: one checklist row
        auto chk_row = [](const char *label, bool ok) {
            ImGui::PushStyleColor(ImGuiCol_Text,
                ok ? ImVec4(0.30f,0.95f,0.45f,1.0f) : ImVec4(0.95f,0.25f,0.25f,1.0f));
            ImGui::Text("%s  %s", ok ? "[OK]" : "[!!]", label);
            ImGui::PopStyleColor();
        };

        chk_row(g_windows_compat_label, g_windows_compatible);
        chk_row("Visual C++ (runtime) instalado",        p.vcrt);
        chk_row("Protecao do Windows Defender desativada", p.defender);
        chk_row("ROB RUN fechado",                       p.game_closed);

        if (!all_ok) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.70f, 0.72f, 1.0f));
            ImGui::TextWrapped("Corrija os itens com [!!] para liberar o botao INICIAR.");
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();
        if (all_ok) {
            ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.68f,0.06f,0.12f,1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f,0.09f,0.16f,1.0f));
            if (ImGui::Button("INICIAR", ImVec2(-1, 36))) set_state(S_KEYBIND);
            ImGui::PopStyleColor(2);
        } else {
            ImGui::BeginDisabled(true);
            ImGui::Button("INICIAR", ImVec2(-1, 36));
            ImGui::EndDisabled();
        }
        break;
    }

    case S_KEYBIND: {
        // Keys the user may pick. Excludes modifiers, Escape, Enter, etc.
        static const struct { int vk; } kPickable[] = {
            {VK_INSERT},{VK_DELETE},{VK_HOME},{VK_END},{VK_PRIOR},{VK_NEXT},
            {VK_F1},{VK_F2},{VK_F3},{VK_F4},{VK_F5},{VK_F6},
            {VK_F7},{VK_F8},{VK_F9},{VK_F10},{VK_F11},{VK_F12},
            {'A'},{'B'},{'C'},{'D'},{'E'},{'F'},{'G'},{'H'},{'I'},{'J'},{'K'},
            {'L'},{'M'},{'N'},{'O'},{'P'},{'Q'},{'R'},{'S'},{'T'},{'U'},{'V'},
            {'W'},{'X'},{'Y'},{'Z'},
            {VK_NUMPAD0},{VK_NUMPAD1},{VK_NUMPAD2},{VK_NUMPAD3},{VK_NUMPAD4},
            {VK_NUMPAD5},{VK_NUMPAD6},{VK_NUMPAD7},{VK_NUMPAD8},{VK_NUMPAD9},
        };
        // Poll for a fresh keydown (ignore keys already held when the screen appeared)
        static bool prev_down[sizeof(kPickable)/sizeof(kPickable[0])] = {};
        for (int i = 0; i < (int)(sizeof(kPickable)/sizeof(kPickable[0])); ++i) {
            bool down = (GetAsyncKeyState(kPickable[i].vk) & 0x8000) != 0;
            if (down && !prev_down[i]) g_menu_vk = kPickable[i].vk; // new press
            prev_down[i] = down;
        }

        render_user_banner();
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.70f, 0.72f, 1.0f));
        ImGui::TextWrapped("Escolha a tecla que vai abrir e fechar o menu do Brasa Cheats dentro do jogo.");
        ImGui::Spacing();
        ImGui::PopStyleColor();

        // Big key display
        char label[32];
        snprintf(label, sizeof(label), "  [ %s ]  ", menu_vk_name(g_menu_vk));
        ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.14f,0.14f,0.18f,1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.14f,0.14f,0.18f,1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.14f,0.14f,0.18f,1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text,          ImVec4(1.0f,  0.85f, 0.1f, 1.0f));
        ImGui::Button(label, ImVec2(-1, 44));
        ImGui::PopStyleColor(4);

        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.68f,0.06f,0.12f,1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f,0.09f,0.16f,1.0f));
        if (ImGui::Button("CONFIRMAR", ImVec2(-1, 36))) {
            save_menu_key(g_menu_vk);
            begin_launch_status_check();
        }
        ImGui::PopStyleColor(2);
        break;
    }

    case S_LAUNCH_STATUS:
        render_user_banner();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.70f, 0.72f, 1.0f));
        ImGui::Text("Verificando se o servico esta disponivel%s", animated_dots());
        ImGui::PopStyleColor();
        if (g_launch_status_done && strcmp(g_launch_status, "online") != 0) {
            ImGui::Spacing();
            ImGui::TextWrapped("Estamos em manutencao. O loader sera liberado assim que o servico voltar.");
            if (g_launch_status_msg[0]) ImGui::TextWrapped("%s", g_launch_status_msg);
        }
        break;

    // ---- updating --------------------------------------------------------
    case S_UPDATING:
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.1f, 1.0f));
        ImGui::Text("Baixando e instalando a atualizacao v%s%s", g_update_version, animated_dots());
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.83f, 0.08f, 0.15f, 1.0f));
        ImGui::ProgressBar(-1.0f * (float)(now_ms() % 2000) / 2000.0f, ImVec2(-1, 18));
        ImGui::PopStyleColor();
        if (g_update_err[0]) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.30f, 0.30f, 1.0f), "%s", g_update_err);
        }
        break;

    // ---- login -----------------------------------------------------------
    case S_LOGIN: {
        // pulsing red button color
        float pulse = 0.5f + 0.5f * sinf((float)now_ms() * 0.0025f);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.60f, 0.60f, 0.62f, 1.0f));
        ImGui::Text("ID DO DISCORD");
        ImGui::PopStyleColor();
        ImGui::SetNextItemWidth(-1);
        bool eu = ImGui::InputText("##lu", g_login_discord, sizeof(g_login_discord),
            ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.60f, 0.60f, 0.62f, 1.0f));
        ImGui::Text("SENHA");
        ImGui::PopStyleColor();
        ImGui::SetNextItemWidth(-1);
        bool ep = ImGui::InputText("##lp", g_login_pass, sizeof(g_login_pass),
            ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::Spacing();
        // main ENTRAR button with pulse glow
        float r = 0.72f + pulse * 0.12f;
        ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(r, 0.06f, 0.12f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.92f, 0.09f, 0.16f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(1.0f,  0.04f, 0.10f, 1.0f));
        bool login_ok = ImGui::Button("ENTRAR", ImVec2(-1, 36));
        ImGui::PopStyleColor(3);
        if ((login_ok || eu || ep) && g_login_discord[0] && g_login_pass[0]) start_login();
        if (g_auth_err[0]) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.30f, 0.30f, 1.0f), "%s", g_auth_err);
        }
        if (g_update_notice[0]) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.20f, 1.0f), "%s",
                g_update_notice);
        }
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.48f, 0.48f, 0.50f, 1.0f));
        ImGui::Text("Ainda nao tem conta?");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_Text,          ImVec4(0.4f, 0.7f, 1.0f, 1.0f));
        if (ImGui::SmallButton("Criar conta")) {
            g_auth_err[0] = 0;
            set_state(S_REGISTER);
        }
        ImGui::PopStyleColor(3);
        break;
    }

    // ---- register --------------------------------------------------------
    case S_REGISTER: {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.60f, 0.60f, 0.62f, 1.0f));
        ImGui::Text("CHAVE DE ACESSO");
        ImGui::PopStyleColor();
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##rk", g_reg_key, sizeof(g_reg_key));
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.60f, 0.60f, 0.62f, 1.0f));
        ImGui::Text("ID DO DISCORD");
        ImGui::PopStyleColor();
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##rd", g_reg_discord, sizeof(g_reg_discord));
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.60f, 0.60f, 0.62f, 1.0f));
        ImGui::Text("SENHA");
        ImGui::PopStyleColor();
        ImGui::SetNextItemWidth(-1);
        bool ep2 = ImGui::InputText("##rp", g_reg_pass, sizeof(g_reg_pass),
            ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.68f, 0.06f, 0.12f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.09f, 0.16f, 1.0f));
        bool reg_ok = ImGui::Button("CADASTRAR", ImVec2(-1, 34));
        ImGui::PopStyleColor(2);
        if ((reg_ok || ep2) && g_reg_key[0] && g_reg_discord[0] && g_reg_pass[0])
            start_register();
        if (g_auth_err[0]) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.30f, 0.30f, 1.0f), "%s", g_auth_err);
        }
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_Text,          ImVec4(0.48f, 0.48f, 0.50f, 1.0f));
        if (ImGui::SmallButton("< Voltar")) {
            g_auth_err[0] = 0;
            set_state(S_LOGIN);
        }
        ImGui::PopStyleColor(3);
        break;
    }

    // ---- validating ------------------------------------------------------
    case S_VALIDATING: {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.70f, 0.72f, 1.0f));
        const char *vtxt = g_is_registering ? "Criando conta" : "Autenticando";
        ImGui::Text("%s%s", vtxt, animated_dots());
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.83f, 0.08f, 0.15f, 1.0f));
        ImGui::ProgressBar(-1.0f * (float)(now_ms() % 2000) / 2000.0f, ImVec2(-1, 8));
        ImGui::PopStyleColor();
        break;
    }

    // ---- game already open -----------------------------------------------
    case S_GAME_RUNNING:
        render_user_banner();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.1f, 1.0f));
        ImGui::TextWrapped("O ROB RUN ja esta aberto.");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::TextWrapped("Feche o jogo e abra o loader novamente para continuar.");
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        if (ImGui::Button("Fechar", ImVec2(-1, 0))) PostQuitMessage(0);
        break;

    // ---- loading driver --------------------------------------------------
    case S_LOAD_DRIVER:
        render_user_banner();
        if (g_driver_load_failed) {
            if (g_driver_reboot_required ||
                g_driver_service_error == ERROR_SUCCESS_REBOOT_REQUIRED) {
                ImGui::PushStyleColor(ImGuiCol_Text,
                    ImVec4(1.0f, 0.75f, 0.20f, 1.0f));
                ImGui::TextWrapped(
                    "O driver do Brasa Cheats foi atualizado, mas so funciona depois de reiniciar o computador.");
                ImGui::PopStyleColor();
                ImGui::Spacing();
                ImGui::TextWrapped(
                    "Feche o loader, reinicie o computador e abra o loader novamente.");
            } else {
                ImGui::PushStyleColor(ImGuiCol_Text,
                    ImVec4(1.0f, 0.30f, 0.30f, 1.0f));
                ImGui::TextWrapped("Nao foi possivel iniciar o driver do Brasa Cheats.");
                ImGui::PopStyleColor();
                ImGui::Spacing();
                ImGui::TextWrapped(
                    "Detalhes tecnicos foram salvos no arquivo loader_driver.log.");
            }
            ImGui::Spacing();
            ImGui::Text("Codigo do erro: %lu", g_driver_service_error);
            ImGui::Spacing();
            ImGui::TextWrapped(
                "Abra um ticket no Discord e envie os arquivos de log para receber ajuda.");
            ImGui::Spacing();
            { char db[28]; ImGui::TextColored(ImVec4(0.4f, 0.7f, 1.0f, 1.0f), "%s",
                discord_url(db)); }
            break;
        }
        ImGui::Text("Carregando o driver do Brasa Cheats%s", animated_dots());
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.83f, 0.08f, 0.15f, 1.0f));
        ImGui::ProgressBar(g_load_progress, ImVec2(-1, 18));
        ImGui::PopStyleColor();
        ImGui::Spacing();
        {
            float list_h = ImGui::GetContentRegionAvail().y - ImGui::GetStyle().WindowPadding.y;
            if (list_h < 60.0f) list_h = 60.0f;
            ImGui::BeginChild("##loadlist", ImVec2(-1, list_h), false,
                ImGuiWindowFlags_NoScrollbar);
            for (auto &ln : g_load_lines) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.60f, 0.70f, 0.62f, 1.0f));
                ImGui::Text("> %s", ln.c_str());
                ImGui::PopStyleColor();
            }
            ImGui::SetScrollHereY(1.0f);
            ImGui::EndChild();
        }
        break;

    // ---- automatic Windows policy remediation -----------------------------
    case S_POLICY_FIX: {
        render_user_banner();
        const LONG result = InterlockedCompareExchange(&g_policy_fix_result, 0, 0);
        if (result == 0) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.20f, 1.0f));
            ImGui::TextWrapped("Uma politica de seguranca do Windows bloqueou o driver do Brasa Cheats.");
            ImGui::PopStyleColor();
            ImGui::Spacing();
            ImGui::Text("Desativando a politica automaticamente%s", animated_dots());
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.83f, 0.08f, 0.15f, 1.0f));
            ImGui::ProgressBar(-1.0f * (float)(now_ms() % 2000) / 2000.0f, ImVec2(-1, 14));
            ImGui::PopStyleColor();
        } else if (result > 0) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.30f, 0.95f, 0.45f, 1.0f));
            ImGui::TextWrapped("Politica de seguranca desativada com sucesso!");
            ImGui::PopStyleColor();
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.10f, 1.0f));
            ImGui::TextWrapped("E necessario reiniciar o computador para o driver do Brasa Cheats funcionar.");
            ImGui::PopStyleColor();
            ImGui::Spacing();
            const uint64_t done = g_policy_fix_done_ms;
            const uint64_t now = now_ms();
            int remaining = 0;
            if (done && now < done + 10000ull)
                remaining = (int)(((done + 10000ull) - now + 999ull) / 1000ull);
            ImGui::TextWrapped(
                "O computador sera reiniciado automaticamente em %d segundo%s.",
                remaining, remaining == 1 ? "" : "s");
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.06f, 0.12f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.09f, 0.16f, 1.0f));
            if (ImGui::Button("Reiniciar agora", ImVec2(-1, 36)))
                g_policy_fix_force_now = true;
            ImGui::PopStyleColor(2);
        }
        ImGui::Spacing();
        {
            float list_h = ImGui::GetContentRegionAvail().y - ImGui::GetStyle().WindowPadding.y;
            if (list_h < 60.0f) list_h = 60.0f;
            ImGui::BeginChild("##policyfixlist", ImVec2(-1, list_h), false,
                ImGuiWindowFlags_NoScrollbar);
            AcquireSRWLockShared(&g_policy_fix_lock);
            for (auto &ln : g_policy_fix_lines) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.60f, 0.70f, 0.62f, 1.0f));
                ImGui::TextWrapped("> %s", ln.c_str());
                ImGui::PopStyleColor();
            }
            ReleaseSRWLockShared(&g_policy_fix_lock);
            ImGui::SetScrollHereY(1.0f);
            ImGui::EndChild();
        }
        break;
    }

    // ---- error -----------------------------------------------------------
    case S_ERROR:
        ImGui::PushStyleColor(ImGuiCol_Text,
            ImVec4(1.0f, 0.30f, 0.30f, 1.0f));
        ImGui::TextWrapped("%s",
            g_error_title[0] ? g_error_title : "Nao foi possivel continuar");
        ImGui::PopStyleColor();
        if (g_error_code[0]) {
            ImGui::Spacing();
            ImGui::Text("Codigo do erro: %s", g_error_code);
        }
        if (g_error_desc[0]) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text,
                ImVec4(0.85f, 0.75f, 0.75f, 1.0f));
            ImGui::TextWrapped("%s", g_error_desc);
            ImGui::PopStyleColor();
        }
        if (g_error_solution[0]) {
            ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.90f, 0.85f, 0.40f, 1.0f),
                "Como resolver:");
            ImGui::Spacing();
            ImGui::TextWrapped("%s", g_error_solution);
        }
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text,
            ImVec4(0.55f, 0.53f, 0.54f, 1.0f));
        ImGui::TextWrapped("Ainda com problemas? Abra um ticket no Discord:");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        { char db[28]; ImGui::TextColored(ImVec4(0.4f, 0.7f, 1.0f, 1.0f), "%s",
            discord_url(db)); }
        ImGui::Spacing();
        if (ImGui::Button("Fechar", ImVec2(-1, 0))) PostQuitMessage(0);
        break;

    // ---- waiting for game ------------------------------------------------
    case S_WAIT_GAME:
        render_user_banner();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.70f, 0.72f, 1.0f));
        ImGui::Text("Agora abra o ROB RUN para continuar%s", animated_dots());
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::TextWrapped("O Brasa Cheats vai abrir automaticamente dentro do jogo.");
        break;

    // ---- launching -------------------------------------------------------
    case S_LAUNCHING:
        render_user_banner();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.70f, 0.72f, 1.0f));
        ImGui::Text("Abrindo o Brasa Cheats dentro do jogo%s", animated_dots());
        ImGui::PopStyleColor();
        break;

    default: break;
    }

    // Keep driver build details off the generic driver-failure screen.
    if (!g_driver_load_failed) {
        char ver[48];
        snprintf(ver, sizeof(ver), "v" LOADER_VERSION "  drv-%u", RTCIO_BUILD_ID);
        ImVec2 ts = ImGui::CalcTextSize(ver);
        ImGui::SetCursorPos(ImVec2(
            ImGui::GetWindowWidth()  - ts.x - ImGui::GetStyle().WindowPadding.x,
            ImGui::GetWindowHeight() - ts.y - ImGui::GetStyle().WindowPadding.y));
        ImGui::TextDisabled("%s", ver);
    }

    ImGui::PopStyleVar(); // fade alpha
    ImGui::End();
}

// ---------------------------------------------------------------------------
// State machine tick
// ---------------------------------------------------------------------------
static void state_tick() {
    const uint64_t ms      = now_ms();
    const uint64_t elapsed = ms - g_state_enter_ms;

    if (g_discord_handle &&
        WaitForSingleObject(g_discord_handle, 0) == WAIT_OBJECT_0) {
        log_driver_identity("[LIFECYCLE] elevated Discord process exited");
        if (g_overlay_proc &&
            WaitForSingleObject(g_overlay_proc, 0) == WAIT_TIMEOUT)
            TerminateProcess(g_overlay_proc, ERROR_PROCESS_ABORTED);
        InterlockedExchange(&g_tel_overlay_active, 0);
        g_tel_overlay_pid = 0;
        PostQuitMessage(0);
        return;
    }

    switch (g_state) {

    case S_STARTUP_CHECK:
        if (!g_startup_done) break;
        // only proceed when admin panel explicitly reports "online"
        if (strcmp(g_startup_status, "online") != 0) {
            set_maintenance_error(g_startup_status, g_startup_status_msg);
            set_state(S_ERROR);
            break;
        }
        // update available?
        if (g_update_needed && g_update_url_w[0]) {
            set_state(S_UPDATING);
            CloseHandle(CreateThread(nullptr, 0, update_thread, nullptr, 0, nullptr));
            break;
        }
        // proceed to login
        if (g_have_saved_creds) start_login();
        else                    set_state(S_LOGIN);
        break;

    case S_CONNECTED:
        break; // user must press INICIAR to transition to S_INIT

    case S_LAUNCH_STATUS:
        if (!g_launch_status_done) break;
        if (strcmp(g_launch_status, "online") != 0) {
            set_maintenance_error(g_launch_status, g_launch_status_msg);
            set_state(S_ERROR);
            break;
        }
        set_state(S_INIT);
        break;

    case S_UPDATING:
        if (!g_update_done) break;
        if (!g_update_err[0]) {
            // batch launched ÃƒÆ’Ã†â€™Ãƒâ€šÃ‚Â¢ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â€šÂ¬Ã…Â¡Ãƒâ€šÃ‚Â¬ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â‚¬Å¡Ã‚Â¬Ãƒâ€šÃ‚Â quit so we get replaced
            PostQuitMessage(0);
            break;
        }
        // on error: fall through to login after a moment
        if (elapsed > 3000) {
            if (g_have_saved_creds) start_login();
            else                    set_state(S_LOGIN);
        }
        break;

    case S_LOGIN:
    case S_REGISTER:
        break;

    case S_VALIDATING:
        if (!g_val_done) break;
        // Fold the tamper health token into the decision. If a debugger or a
        // code patch tripped it, the login fails here with a generic message -
        // deliberately indistinguishable from a normal server rejection.
        if (!g_val_ok || !prot::health_ok()) {
            strcpy_s(g_auth_err, g_val_ok ? "Nao foi possivel autenticar. Tente novamente." : g_val_err);
            // go back to whichever form was active before
            set_state(g_is_registering ? S_REGISTER : S_LOGIN);
        } else {
            set_state(S_CONNECTED);
        }
        break;

    case S_INIT: {
        g_driver_load_failed = false;
        DWORD pid = find_process(GAME_EXE);
        g_driver_preloaded = driver_version_matches();
        if (g_driver_preloaded) {
            g_driver_ready = true;
            telemetry_note_driver_loaded();
            if (pid) {
                g_game_pid    = pid;
                g_game_handle = OpenProcess(SYNCHRONIZE, FALSE, pid);
                set_state(S_LAUNCHING);
            } else {
                log_driver_identity("[DRIVER] matching driver already active; reusing it");
                set_state(S_WAIT_GAME);
            }
        } else if (pid) {
            log_driver_identity("[DRIVER] refused service start: %ls is already running",
                GAME_EXE);
            set_state(S_GAME_RUNNING);
        } else {
            g_load_lines.clear();
            g_load_lines.push_back("Preparando o Brasa Cheats...");
            g_driver_start_requested = false;
            g_driver_start_blocked = false;
            g_driver_ready = false;
            g_driver_error_reported = false;
            InterlockedExchange(&g_driver_start_result, 0);
            if (g_driver_start_thread) {
                CloseHandle(g_driver_start_thread);
                g_driver_start_thread = nullptr;
            }
            g_driver_service_error = ERROR_SUCCESS;
            g_next_driver_probe_ms = ms;
            g_load_progress = 0.0f;
            g_load_phase = 0;
            set_state(S_LOAD_DRIVER);
        }
        break;
    }

    case S_GAME_RUNNING:
        break;

    case S_LOAD_DRIVER: {
        // The loading bar always takes the full ten seconds. Installation and
        // readiness happen asynchronously; they never accelerate the animation.
        g_load_progress = (float)elapsed / (float)LOAD_TIMEOUT_MS;
        if (g_load_progress > 1.0f) g_load_progress = 1.0f;
        static const char *const generic_phases[] = {
            "Verificando se o computador atende aos requisitos...",
            "Preparando os arquivos do Brasa Cheats...",
            "Iniciando o driver do Brasa Cheats...",
            "Finalizando os ajustes..."
        };
        while (g_load_phase < (int)_countof(generic_phases) &&
            elapsed >= (uint64_t)(g_load_phase + 1) * 2000ull) {
            g_load_lines.push_back(generic_phases[g_load_phase++]);
        }

        if (find_process(GAME_EXE) && !g_driver_start_requested &&
            !g_driver_start_blocked) {
            // Keep the progress animation at ten seconds, but do not perform
            // driver work while the game is already open.
            g_driver_start_blocked = true;
            g_driver_service_error = ERROR_BUSY;
            InterlockedExchange(&g_driver_start_result, -1);
            g_load_lines.push_back("Aguarde: o jogo precisa estar fechado para continuar.");
            log_driver_identity("[DRIVER] start blocked because %ls is already running; bar continues",
                GAME_EXE);
        }

        if (!g_driver_start_requested && !g_driver_start_blocked &&
            elapsed >= 500) {
            g_driver_start_requested = true;
            g_load_lines.push_back("Carregando o driver do Brasa Cheats...");
            g_driver_start_thread = CreateThread(nullptr, 0,
                driver_start_worker, nullptr, 0, nullptr);
            if (!g_driver_start_thread) {
                g_driver_service_error = GetLastError();
                InterlockedExchange(&g_driver_start_result, -1);
                g_load_lines.push_back("Nao foi possivel iniciar o driver do Brasa Cheats.");
                log_driver_identity("[DRIVER] start worker creation failed win32=%lu",
                    g_driver_service_error);
            }
            g_next_driver_probe_ms = ms;
        }

        const LONG start_result = InterlockedCompareExchange(
            &g_driver_start_result, 0, 0);
        // The service can fail to start while the device still answers: a
        // STOP_PENDING registration whose driver was never unloaded keeps
        // \\.\NvvHci live, and the device is all the overlay needs. Probe it on
        // either outcome instead of trusting the SCM alone.
        if (start_result != 0 && !g_driver_ready &&
            ms >= g_next_driver_probe_ms) {
            g_next_driver_probe_ms = ms + 500;
            if (driver_version_matches()) {
                g_driver_ready = true;
                g_driver_preloaded = true;
                g_driver_service_error = ERROR_SUCCESS;
                g_load_lines.push_back("Driver do Brasa Cheats conectado.");
                log_driver_identity("[DRIVER] signed service build=%u active",
                    (unsigned)g_last_driver_version.build_id);
                telemetry_note_driver_loaded();
            }
        }
        if (start_result == -1 && !g_driver_error_reported) {
            g_driver_error_reported = true;
            g_driver_load_failed = true;
            g_load_lines.clear();
            log_driver_identity("[DRIVER] install/start worker failed win32=%lu; loading bar continues",
                g_driver_service_error);
            if (!g_driver_ready &&
                g_driver_service_error == ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION) {
                begin_policy_remediation();
                telemetry_note_driver_failed();
            }
        }

        if (g_driver_start_thread &&
            WaitForSingleObject(g_driver_start_thread, 0) == WAIT_OBJECT_0) {
            CloseHandle(g_driver_start_thread);
            g_driver_start_thread = nullptr;
        }

        if (g_state != S_LOAD_DRIVER) break;

        if (elapsed >= LOAD_TIMEOUT_MS) {
            // The bar takes ten seconds by design, but the worker may still be
            // inside a legitimate wait - the service pending loop alone allows
            // fifteen, and recovery adds more. Do not turn a slow start into a
            // "driver unavailable" screen while the worker is still working;
            // report only once it has finished or the hard budget is spent.
            const bool worker_alive = g_driver_start_thread &&
                WaitForSingleObject(g_driver_start_thread, 0) == WAIT_TIMEOUT;
            static DWORD last_wait_note;
            const DWORD now_ms = GetTickCount();
            if (worker_alive && elapsed < DRIVER_WORK_TIMEOUT_MS) {
                if (!last_wait_note || now_ms - last_wait_note >= 6000) {
                    last_wait_note = now_ms;
                    g_load_lines.push_back(
                        "Aguarde: o driver do Brasa Cheats ainda esta finalizando...");
                    log_driver_identity(
                        "[DRIVER] worker still running at %llus elapsed; holding the loading screen",
                        (unsigned long long)(elapsed / 1000));
                }
                break;
            }
            last_wait_note = 0;
            if (g_driver_ready) {
                g_load_progress = 1.0f;
                g_load_lines.push_back("Tudo pronto! Abra o ROB RUN para continuar.");
                set_state(S_WAIT_GAME);
            } else {
                g_load_progress = 1.0f;
                const DWORD failure_error = g_driver_service_error == ERROR_SUCCESS
                    ? ERROR_SERVICE_REQUEST_TIMEOUT : g_driver_service_error;
                if (failure_error == ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION) {
                    begin_policy_remediation();
                } else {
                    set_driver_identity_error(failure_error);
                    set_state(S_ERROR);
                }
                telemetry_note_driver_failed();
            }
        }
        break;
    }

    case S_POLICY_FIX: {
        const LONG result = InterlockedCompareExchange(&g_policy_fix_result, 0, 0);
        if (result == 0) break;
        if (result > 0) {
            if (g_policy_fix_done_ms == 0) {
                g_policy_fix_done_ms = ms;
                log_driver_identity(
                    "[POLICY] remediation complete; reboot required, auto restart in 10s");
            }
            if ((g_policy_fix_force_now ||
                 ms - g_policy_fix_done_ms >= 10000ull) &&
                !g_policy_fix_reboot_issued) {
                g_policy_fix_reboot_issued = true;
                log_driver_identity("[POLICY] requesting Windows restart now");
                loader_log_line("[POLICY] requesting Windows restart now");
                if (!reboot_for_policy_fix()) {
                    const DWORD err = GetLastError();
                    log_driver_identity("[POLICY] restart request failed win32=%lu", err);
                    char code[48] = {};
                    sprintf_s(code, "REBOOT_FAILED_%lu", (unsigned long)err);
                    set_error("Reinicie o computador", code,
                        "A politica de seguranca do Windows foi desativada, mas o loader nao conseguiu reiniciar o computador automaticamente.",
                        "Reinicie o computador manualmente agora para o driver do Brasa Cheats funcionar.");
                    set_state(S_ERROR);
                }
            }
        } else {
            set_policy_fix_failed_error();
            set_state(S_ERROR);
        }
        break;
    }

    case S_ERROR:
        break;

    case S_WAIT_GAME:
        if (ms < g_next_check_ms) break;
        g_next_check_ms = ms + 1000;
        {
            DWORD pid = find_process(GAME_EXE);
            if (pid) {
                g_game_pid    = pid;
                g_game_handle = OpenProcess(SYNCHRONIZE, FALSE, pid);
                set_state(S_LAUNCHING);
            }
        }
        break;

    case S_LAUNCHING:
        if (elapsed < 3000) break;
        if (!launch_overlay()) {
            const DWORD error = GetLastError();
            char code[32]; sprintf_s(code, "0x%08lX", error);
            if (g_overlay_driver_gate_failed) {
                set_error("Falha ao verificar o driver", code,
                    "O driver foi encontrado, mas a entrada do mouse nao esta acessivel.",
                    "Reinicie o computador e abra o loader novamente. Se continuar, envie os logs no Discord.");
            } else {
                set_error("Falha ao abrir o overlay", code,
                    "Nao foi possivel iniciar o overlay do Brasa Cheats.",
                    "Feche o jogo e abra o loader novamente. Se continuar, envie os logs no Discord.");
            }
            set_state(S_ERROR); break;
        }
        SetWindowLongW(g_hwnd, GWL_EXSTYLE,
            (GetWindowLongW(g_hwnd, GWL_EXSTYLE) & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW);
        ShowWindow(g_hwnd, SW_HIDE);
        set_state(S_RUNNING);
        break;

    case S_RUNNING:
        if (ms < g_next_check_ms) break;
        g_next_check_ms = ms + 500;
        {
            bool game_dead    = g_game_handle  &&
                WaitForSingleObject(g_game_handle,  0) == WAIT_OBJECT_0;
            bool overlay_dead = g_overlay_proc &&
                WaitForSingleObject(g_overlay_proc, 0) == WAIT_OBJECT_0;
            if (game_dead || overlay_dead) {
                // Finalize only the overlay. Give it a short grace period to
                // notice the game exit and close its own device handle, then
                // force it only if it is still alive. Do NOT stop/unload the
                // kernel service: signed build 4090's unload path bugchecks
                // 0xE1, and the demand-start service can simply be reused.
                if (g_overlay_proc &&
                    WaitForSingleObject(g_overlay_proc, 0) == WAIT_TIMEOUT) {
                    WaitForSingleObject(g_overlay_proc, 1500);
                    if (WaitForSingleObject(g_overlay_proc, 0) == WAIT_TIMEOUT) {
                        TerminateProcess(g_overlay_proc, ERROR_PROCESS_ABORTED);
                        WaitForSingleObject(g_overlay_proc, 5000);
                    }
                }
                if (g_game_handle)  { CloseHandle(g_game_handle);  g_game_handle  = nullptr; }
                if (g_overlay_proc) { CloseHandle(g_overlay_proc); g_overlay_proc = nullptr; }
                InterlockedExchange(&g_tel_overlay_active, 0);
                g_tel_overlay_pid = 0;
                const int service_state = query_service_state(DRIVER_SERVICE);
                log_driver_identity(
                    "[DRIVER] runtime ended game_dead=%d overlay_dead=%d overlay_closed=1 service=%ls state=%d left loaded (not stopped)",
                    game_dead ? 1 : 0, overlay_dead ? 1 : 0, DRIVER_SERVICE,
                    service_state);
                g_prereq.last_ms = 0;
                SetWindowLongW(g_hwnd, GWL_EXSTYLE,
                    (GetWindowLongW(g_hwnd, GWL_EXSTYLE) & ~WS_EX_TOOLWINDOW) | WS_EX_APPWINDOW);
                ShowWindow(g_hwnd, SW_SHOW);
                SetForegroundWindow(g_hwnd);
#if defined(BRASA_DIAGNOSTIC_LOADER)
                PostQuitMessage(0);
#else
                set_state(S_CONNECTED);
#endif
            }
        }
        break;

    }
}

// ---------------------------------------------------------------------------
// D3D11
// ---------------------------------------------------------------------------
static bool init_d3d() {
    DXGI_SWAP_CHAIN_DESC scd{};
    scd.BufferDesc.Width  = LOADER_W;
    scd.BufferDesc.Height = LOADER_H;
    scd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.SampleDesc.Count  = 1;
    scd.BufferUsage       = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount       = 2;
    scd.OutputWindow      = g_hwnd;
    scd.Windowed          = TRUE;
    scd.SwapEffect        = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0 };
    D3D_FEATURE_LEVEL fl;
    return SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE,
        nullptr, 0, levels, 1, D3D11_SDK_VERSION, &scd,
        &g_swapchain, &g_device, &fl, &g_ctx));
}

static bool init_rtv() {
    ID3D11Texture2D *back = nullptr;
    if (FAILED(g_swapchain->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
    bool ok = SUCCEEDED(g_device->CreateRenderTargetView(back, nullptr, &g_rtv));
    back->Release();
    return ok;
}

static LRESULT CALLBACK wnd_proc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_APP_DRIVER_LOG) {
        char *line = (char *)lp;
        if (line) {
            if (g_load_lines.size() >= 40)
                g_load_lines.erase(g_load_lines.begin());
            g_load_lines.emplace_back(line);
            free(line);
        }
        return 0;
    }
    if (ImGui_ImplWin32_WndProcHandler(hw, msg, wp, lp)) return 1;
    switch (msg) {
    case WM_DESTROY:
        PostQuitMessage(0); return 0;
    case WM_SIZE:
        if (g_swapchain && wp != SIZE_MINIMIZED) {
            safe_release(g_rtv);
            g_swapchain->ResizeBuffers(0, LOWORD(lp), HIWORD(lp),
                DXGI_FORMAT_UNKNOWN, 0);
            init_rtv();
        }
        return 0;
    case WM_NCHITTEST: {
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        ScreenToClient(hw, &pt);
        // exclude close button area (top-right 36px) from drag zone
        if (pt.y >= 0 && pt.y < DRAG_H && pt.x < LOADER_W - 36) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO *m = (MINMAXINFO*)lp;
        m->ptMinTrackSize = { LOADER_W, LOADER_H };
        m->ptMaxTrackSize = { LOADER_W, LOADER_H };
        return 0;
    }
    case WM_USER + 2: {
        // avatar PNG bytes from validate thread
        auto *heap = reinterpret_cast<std::vector<BYTE>*>(lp);
        if (heap) {
            safe_release(g_avatar_srv);
            g_avatar_srv = wic_to_srv(*heap, g_avatar_w, g_avatar_h);
            delete heap;
        }
        return 0;
    }
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    InitializeCriticalSection(&g_tel_cs);
    g_tel_cs_ready = true;
    if (!check_windows_compatibility()) {
        if (!g_windows_version_detected) {
            MessageBoxW(nullptr,
                L"Nao foi possivel verificar a versao do Windows.\n"
                L"O loader foi bloqueado por seguranca. Atualize o Windows e tente novamente.",
                L"Windows incompativel | Brasa Cheats",
                MB_OK | MB_ICONERROR);
        } else {
            const wchar_t *family =
                g_windows_major == 10 && g_windows_build >= 22000
                    ? L"Windows 11"
                    : g_windows_major == 10 &&
                      g_windows_product_type == VER_NT_WORKSTATION
                        ? L"Windows 10"
                        : g_windows_product_type == VER_NT_WORKSTATION
                            ? L"Windows"
                            : L"Windows Server";
            wchar_t message[1024] = {};
            swprintf_s(message, _countof(message),
                L"Seu Windows nao e compativel com o Brasa Cheats.\n\n"
                L"Windows detectado: %ls (build %lu)\n\n"
                L"Builds compativeis:\n"
                L"Windows 10 22H2 (19045)\n"
                L"Windows 11 22H2 (22621)\n"
                L"Windows 11 23H2 (22631)\n\n"
                L"Builds incompativeis:\n"
                L"Windows 10: 1507 (10240), 1511 (10586), 1607 (14393), 1703 (15063), "
                L"1709 (16299), 1803 (17134), 1809 (17763), 1903 (18362), 1909 (18363), "
                L"2004 (19041), 20H2 (19042), 21H1 (19043), 21H2 (19044), inclui LTSC/LTSB\n"
                L"Windows 11: 21H2 (22000), 24H2 (26100), 25H2 (26200), 26H2 (26300), "
                L"26H1 (28000)\n"
                L"Windows 7, 8, 8.1, Server e ARM64\n\n"
                L"Atualize o Windows para uma build compativel e abra o loader novamente.",
                family, (unsigned long)g_windows_build);
            MessageBoxW(nullptr, message,
                L"Windows incompativel | Brasa Cheats",
                MB_OK | MB_ICONERROR);
        }
        return ERROR_OLD_WIN_VERSION;
    }

    prot::health_init();
    prot::tick(nullptr);   // early sweep before anything sensitive runs
    load_menu_key();        // restore previously chosen menu hotkey (or keep default INSERT)
    if (!process_is_elevated(GetCurrentProcessId())) {
        MessageBoxW(nullptr,
            L"O Brasa Cheats precisa ser executado como Administrador.\n\n"
            L"Clique com o botao direito no loader e escolha \"Executar como administrador\".",
            L"Brasa Cheats | RobRun", MB_OK | MB_ICONERROR);
        return 1;
    }

    bool discord_running = false;
    if (!find_elevated_discord(&g_discord_pid, &discord_running)) {
        MessageBoxW(nullptr,
            discord_running
                ? L"O Discord esta aberto, mas sem permissao de Administrador.\n\n"
                  L"Feche o Discord, abra-o como Administrador e abra o loader novamente."
                : L"O Brasa Cheats precisa do Discord aberto como Administrador.\n\n"
                  L"Abra o Discord como Administrador e depois abra o loader novamente.",
            L"Brasa Cheats | RobRun", MB_OK | MB_ICONWARNING);
        return 1;
    }
    g_discord_handle = OpenProcess(SYNCHRONIZE, FALSE, g_discord_pid);
    if (!g_discord_handle) {
        MessageBoxW(nullptr,
            L"Nao foi possivel acompanhar o Discord aberto como Administrador.\n\n"
            L"Feche o Discord, abra-o como Administrador e tente novamente.",
            L"Brasa Cheats | RobRun", MB_OK | MB_ICONWARNING);
        return 1;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    if (!prepare_runtime_payloads()) {
        const DWORD code = GetLastError();
        wchar_t message[256] = {};
        swprintf_s(message, _countof(message),
                   L"Nao foi possivel preparar os arquivos temporarios do loader.\n"
                   L"Feche outros programas, verifique o antivirus e tente novamente.\n"
                   L"Codigo do erro: 0x%08lX",
                   code);
        cleanup_temp_payloads(false);
        MessageBoxW(nullptr, message, L"Brasa Cheats | RobRun", MB_OK | MB_ICONERROR);
        CloseHandle(g_discord_handle);
        g_discord_handle = nullptr;
        CoUninitialize();
        return 1;
    }

    init_driver_identity_log();
    init_loader_log();
    loader_log_line("[STARTUP] BrasaCheats loader v%s build=%u elevated Discord pid=%lu",
        LOADER_VERSION, (unsigned)RTCIO_BUILD_ID, (unsigned long)g_discord_pid);
    log_driver_identity("[STARTUP] elevated Discord pid=%lu; expected NvvHci driver build=%u",
        (unsigned long)g_discord_pid, (unsigned)RTCIO_BUILD_ID);
    g_driver_preloaded = driver_version_matches();

    // try to load saved credentials (don't start login yet ÃƒÆ’Ã†â€™Ãƒâ€šÃ‚Â¢ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â€šÂ¬Ã…Â¡Ãƒâ€šÃ‚Â¬ÃƒÆ’Ã‚Â¢ÃƒÂ¢Ã¢â‚¬Å¡Ã‚Â¬Ãƒâ€šÃ‚Â wait for startup check)
    g_have_saved_creds = load_saved_creds(g_login_discord, sizeof(g_login_discord),
                                          g_login_pass, sizeof(g_login_pass));

    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC; wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"NvvHciLoader";
    RegisterClassExW(&wc);

    const int cx = (GetSystemMetrics(SM_CXSCREEN) - LOADER_W) / 2;
    const int cy = (GetSystemMetrics(SM_CYSCREEN) - LOADER_H) / 2;
#if defined(BRASA_DIAGNOSTIC_LOADER)
    const wchar_t *window_title = L"NvvHci - Diagnostico de Leitura";
#else
    const wchar_t *window_title = L"Brasa Cheats";
#endif
    g_hwnd = CreateWindowExW(WS_EX_APPWINDOW, L"NvvHciLoader", window_title,
        WS_POPUP, cx, cy, LOADER_W, LOADER_H,
        nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) {
        cleanup_temp_payloads(false);
        CloseHandle(g_discord_handle);
        g_discord_handle = nullptr;
        CoUninitialize();
        return 1;
    }

    if (!init_d3d() || !init_rtv()) {
        DestroyWindow(g_hwnd);
        g_hwnd = nullptr;
        cleanup_temp_payloads(false);
        CloseHandle(g_discord_handle);
        g_discord_handle = nullptr;
        CoUninitialize();
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO(); io.IniFilename = nullptr;
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_device, g_ctx);
    set_red_theme();
    load_logo();

    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    // launch startup check thread (checks server status + version before login)
    CloseHandle(CreateThread(nullptr, 0, startup_check_thread, nullptr, 0, nullptr));

    // Anti-dump: break the in-memory PE header's import tables now that the
    // image is fully initialised, so a memory dump cannot be rebuilt.
    prot::antidump();

    static const float CLEAR[4] = { 0.055f, 0.055f, 0.065f, 1.0f };
    MSG msg{};
    while (true) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto cleanup;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        state_tick();

        // Tamper sweep, throttled to ~once a second. A trip quietly degrades
        // the health token; the auth gate turns that into a generic failure
        // far from here, so a cracker cannot correlate cause and effect.
        {
            static DWORD last_prot_ms = 0;
            static uint32_t launch_sum0 = 0;
            static bool sum_init = false;
            // Baseline the launch routine's bytes once, from the clean startup
            // state, so any later byte change (breakpoint or patch) is caught
            // without false-positiving on the compiler's 0xCC padding.
            if (!sum_init) {
                launch_sum0 = prot::region_sum((void*)&launch_overlay, 160);
                sum_init = true;
            }
            DWORD nowp = GetTickCount();
            if (nowp - last_prot_ms > 1000) {
                last_prot_ms = nowp;
                prot::tick(prot_log);
                if (prot::region_sum((void*)&launch_overlay, 160) != launch_sum0)
                    prot::health_trip(0xB7);
            }
        }

        if (!IsIconic(g_hwnd) && IsWindowVisible(g_hwnd)) {
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            render_frame();
            ImGui::Render();
            g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
            g_ctx->ClearRenderTargetView(g_rtv, CLEAR);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            g_swapchain->Present(1, 0);
        } else {
            Sleep(50);
        }
    }

cleanup:
    {
        // Do not let an in-flight installer start the service after cleanup.
        if (g_driver_start_thread) {
            WaitForSingleObject(g_driver_start_thread, INFINITE);
            CloseHandle(g_driver_start_thread);
            g_driver_start_thread = nullptr;
        }

        // The overlay is a child runtime of this loader. Terminate it if it is
        // still alive so Windows releases its client device handle; the kernel
        // service itself is deliberately left loaded.
        if (g_overlay_proc &&
            WaitForSingleObject(g_overlay_proc, 0) == WAIT_TIMEOUT) {
            TerminateProcess(g_overlay_proc, ERROR_CANCELLED);
            WaitForSingleObject(g_overlay_proc, 5000);
        }
        const bool overlay_still_running = g_overlay_proc &&
            WaitForSingleObject(g_overlay_proc, 0) == WAIT_TIMEOUT;
        if (g_overlay_proc) {
            CloseHandle(g_overlay_proc);
            g_overlay_proc = nullptr;
        }

        // The overlay has been terminated (or already exited) and its device
        // handle is closed above. Leave the demand-start service loaded and
        // never request SERVICE_CONTROL_STOP: signed build 4090 unloads at
        // APC_LEVEL and bugchecks 0xE1 inside nt!IopLoadUnloadDriver. The OS
        // unloads it on reboot and the next loader run reuses the running image.
        const int driver_state_after = query_service_state(DRIVER_SERVICE);
        log_driver_identity(
            "[DRIVER] loader closing overlay_stopped=%d service=%ls state=%d left loaded (not stopped)",
            overlay_still_running ? 0 : 1, DRIVER_SERVICE, driver_state_after);
        InterlockedExchange(&g_tel_overlay_active, 0);
        g_tel_overlay_pid = 0;
        telemetry_shutdown();

        if (g_game_handle)   CloseHandle(g_game_handle);
        if (g_discord_handle) CloseHandle(g_discord_handle);
        cleanup_temp_payloads(overlay_still_running);
        if (!g_driver_load_failed)
            cleanup_loader_logs();
    }
    safe_release(g_avatar_srv);
    safe_release(g_logo_srv);
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    safe_release(g_rtv);
    safe_release(g_swapchain);
    safe_release(g_ctx);
    safe_release(g_device);
    CoUninitialize();
    return 0;
}

















































