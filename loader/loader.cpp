// Brasa Cheats Ã¢â‚¬â€ RobRun Loader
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

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "winhttp.lib")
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
#define REBOOT_SECS      10

// ---- RtcIo ABI mirror -----------------------------------------------------
// The nvvhci image embedded in resource 110 is the RtcIo build: it exposes
// \\.\RtcIo and the RTCIO_IOCTL set, not the old Kdrv4Mc one. rtcio/rtcio_abi.h
// is kernel-only (#include <ntifs.h>), so the two values the loader needs are
// mirrored here. Keep them in sync with that header.
#define RTCIO_DEVICE_NAME L"\\\\.\\RtcIo"
#define RTCIO_IOCTL(Function) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, (Function), METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_RTCIO_GET_VERSION RTCIO_IOCTL(0x845)
#define IOCTL_RTCIO_UNLOAD     RTCIO_IOCTL(0x84C)
#define RTCIO_BUILD_ID 4087u
#pragma pack(push, 1)
typedef struct _RTCIO_VERSION_INFO {
    ULONG struct_size;
    ULONG build_id;
    CHAR text_sha256[65];
} RTCIO_VERSION_INFO;
#pragma pack(pop)
static_assert(sizeof(RTCIO_VERSION_INFO) == 73, "RtcIo version struct drift");
#define WM_APP_DRIVER_LOG (WM_APP + 0x41)

// Backend Ã¢â‚¬â€ HTTPS via nginx on port 443
#define API_HOST          L"guerrafriarust.com.br"
#define API_PORT          443
#define API_PATH_VALIDATE L"/api/validate"
#define API_PATH_LOGIN    L"/api/login"
#define API_PATH_REGISTER L"/api/register"
#define API_PATH_STATUS   L"/api/loader/status"
#define API_PATH_VERSION  L"/api/version"
#define LOADER_VERSION    "1.0.86"
#define LOADER_VERSION_MARKER "BRASA_LOADER_VERSION=" LOADER_VERSION
static const char kLoaderVersionMarker[] = LOADER_VERSION_MARKER;

static const char *DISCORD_URL = "discord.gg/brasacheats";

// ---------------------------------------------------------------------------
// State machine
// ---------------------------------------------------------------------------
enum State {
    S_STARTUP_CHECK, // checking server status + version before login
    S_LOGIN,         // username + password login form
    S_REGISTER,      // new account registration form
    S_VALIDATING,    // HTTP POST running in thread
    S_CONNECTED,     // show user info after login, before loading
    S_UPDATING,      // downloading new loader version
    S_LAUNCH_STATUS, // rechecking the current driver build before game startup
    S_INIT,
    S_GAME_RUNNING,
    S_LOAD_DRIVER,
    S_ERROR,
    S_WAIT_GAME,
    S_LAUNCHING,
    S_RUNNING,
    S_ASK_REBOOT,
    S_BAN_WARN,
    S_REBOOT_WARN,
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

// driver loading
static bool    g_driver_preloaded       = false;
static bool    g_driver_start_requested = false;
static bool    g_driver_start_blocked = false;
static bool    g_driver_ready = false;
static bool    g_driver_error_reported = false;
static bool    g_driver_load_failed = false;
static volatile LONG g_driver_start_result = 0;
static HANDLE  g_driver_start_thread = nullptr;
static DWORD   g_driver_service_error   = ERROR_SUCCESS;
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

// auth Ã¢â‚¬â€ login form
static char g_login_discord[64] = {};
static char g_login_pass[64]    = {};
// auth Ã¢â‚¬â€ register form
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
static DWORD   g_discord_pid    = 0;
static HANDLE  g_discord_handle = nullptr;
static uint64_t g_next_check_ms = 0;

// reboot
static uint64_t g_reboot_start_ms = 0;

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
static void set_state(State s) { g_state = s; g_state_enter_ms = now_ms(); }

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

static bool query_driver_version(KDRV_VERSION_INFO *version,
    DWORD *errorOut, DWORD *bytesOut) {
    if (!version) return false;
    g_last_driver_device_opened = false;
    g_last_driver_abi_rtcio = false;
    ZeroMemory(version, sizeof(*version));
    version->struct_size = sizeof(*version);
    if (errorOut) *errorOut = ERROR_SUCCESS;
    if (bytesOut) *bytesOut = 0;

    // Probe order matters: the image embedded in resource 110 is the RtcIo
    // build, so try that ABI first and only fall back to the legacy Kdrv4Mc
    // one. Both drivers answer with the same 73-byte version layout.
    struct Probe { const wchar_t *path; DWORD ioctl; bool rtcio; };
    static const Probe probes[] = {
        { RTCIO_DEVICE_NAME, IOCTL_RTCIO_GET_VERSION, true },
        { DEVICE_NAME,       IOCTL_KDRV_GET_VERSION,  false },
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
        log_driver_identity("[DRIVER] GET_VERSION failed expected_build=%u actual_build=unavailable win32=%lu bytes=%lu paths=RtcIo,Kdrv4Mc",
            (unsigned)KDRV_BUILD_ID, error, returned);
        return false;
    }
    const unsigned expected = g_last_driver_abi_rtcio
        ? (unsigned)RTCIO_BUILD_ID : (unsigned)KDRV_BUILD_ID;
    const bool matches = version.build_id == expected;
    log_driver_identity("[DRIVER] GET_VERSION abi=%s expected_build=%u actual_build=%u text_sha256=%s match=%s",
        g_last_driver_abi_rtcio ? "rtcio" : "kdrv4mc", expected,
        version.build_id, version.text_sha256, matches ? "yes" : "no");
    return matches;
}

// ---------------------------------------------------------------------------
// Signed driver install + service lifecycle.
// The signed RtcIo build-4087 nvvhci.sys is embedded (resource 110) and
// installed as the demand-start nvvhci service.
// The loader no longer depends on a driver somebody else already installed.
// ---------------------------------------------------------------------------
enum StopResult { STOP_OK, STOP_FAILED, STOP_NOT_ATTEMPTED };

static DWORD find_process(const wchar_t *name);

static bool send_driver_unload_ioctl(void) {
    HANDLE device = CreateFileW(RTCIO_DEVICE_NAME,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (device == INVALID_HANDLE_VALUE) return false;
    DWORD returned = 0;
    const BOOL ok = DeviceIoControl(device, IOCTL_RTCIO_UNLOAD,
        nullptr, 0, nullptr, 0, &returned, nullptr);
    CloseHandle(device);
    if (!ok) return false;
    for (int i = 0; i < 50; ++i) {
        Sleep(100);
        HANDLE probe = CreateFileW(RTCIO_DEVICE_NAME,
            GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (probe == INVALID_HANDLE_VALUE) return true;
        CloseHandle(probe);
    }
    return true;
}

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

static StopResult stop_service_once(const wchar_t *name, DWORD *win32_out) {
    if (win32_out) *win32_out = ERROR_SUCCESS;

    send_driver_unload_ioctl();

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr,
        SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (!scm) {
        if (win32_out) *win32_out = GetLastError();
        return STOP_NOT_ATTEMPTED;
    }
    SC_HANDLE service = OpenServiceW(scm, name,
        SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (!service) {
        DWORD open_err = GetLastError();
        if (open_err == ERROR_SERVICE_DOES_NOT_EXIST) {
            CloseServiceHandle(scm);
            return STOP_OK;
        }
        if (win32_out) *win32_out = open_err;
        CloseServiceHandle(scm);
        return STOP_NOT_ATTEMPTED;
    }

    SERVICE_STATUS status = {};
    QueryServiceStatus(service, &status);

    if (status.dwCurrentState == SERVICE_STOPPED) {
        CloseServiceHandle(service);
        CloseServiceHandle(scm);
        return STOP_OK;
    }

    if (status.dwCurrentState == SERVICE_STOP_PENDING) {
        const DWORD started = GetTickCount();
        do {
            Sleep(100);
            if (!QueryServiceStatus(service, &status)) {
                if (win32_out) *win32_out = GetLastError();
                CloseServiceHandle(service);
                CloseServiceHandle(scm);
                return STOP_FAILED;
            }
            if (status.dwCurrentState == SERVICE_STOPPED) break;
        } while (GetTickCount() - started < 15000);
        if (status.dwCurrentState != SERVICE_STOPPED) {
            if (win32_out) *win32_out = ERROR_SERVICE_REQUEST_TIMEOUT;
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            return STOP_FAILED;
        }
        CloseServiceHandle(service);
        CloseServiceHandle(scm);
        return STOP_OK;
    }

    BOOL ok = ControlService(service, SERVICE_CONTROL_STOP, &status);
    DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    if (ok || error == ERROR_SERVICE_NOT_ACTIVE) {
        ok = TRUE;
        error = ERROR_SUCCESS;
        const DWORD started = GetTickCount();
        do {
            if (!QueryServiceStatus(service, &status)) {
                error = GetLastError();
                ok = FALSE;
                break;
            }
            if (status.dwCurrentState == SERVICE_STOPPED) break;
            Sleep(100);
        } while (GetTickCount() - started < 5000);
        if (ok && status.dwCurrentState != SERVICE_STOPPED) {
            /* Never delete a service that is still running. A driver marked for
             * deletion stays stuck in stop-pending and cannot be recreated until
             * the machine reboots, which would remove the cheat for good. Leave
             * it registered and let the caller report the failed stop. */
            error = ERROR_SERVICE_REQUEST_TIMEOUT;
            ok = FALSE;
        }
    }
    if (win32_out) *win32_out = error;
    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return (error == ERROR_SUCCESS) ? STOP_OK : STOP_FAILED;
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

// Replace the on-disk driver atomically, but only with a complete embedded
// payload. A failed write leaves the current driver file untouched.
static bool install_or_update_signed_driver(void) {
    post_driver_log("Preparing driver package...");
    wchar_t sys_path[MAX_PATH] = {};
    const UINT sys_len = GetSystemDirectoryW(sys_path, _countof(sys_path));
    if (!sys_len || sys_len >= _countof(sys_path) ||
        wcscat_s(sys_path, L"\\drivers\\nvvhci.sys") != 0) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        log_driver_identity("[DRIVER] cannot construct system driver path");
        return false;
    }

    wchar_t temp_path[MAX_PATH] = {};
    if (swprintf_s(temp_path, _countof(temp_path), L"%s.%lu.%lu.tmp",
            sys_path, (unsigned long)GetCurrentProcessId(),
            (unsigned long)GetTickCount()) < 0) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        log_driver_identity("[DRIVER] cannot construct staging path");
        return false;
    }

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
        post_driver_log("Installing certificate chain...");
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

        post_driver_log("Verifying signed driver...");
        char verify_msg[256] = {};
        if (trust_verify(temp_path, verify_msg, sizeof(verify_msg))) {
            log_driver_identity("[DRIVER] trust_verify OK for staged driver");
        } else {
            log_driver_identity(
                "[DRIVER] trust_verify failed: %s",
                verify_msg[0] ? verify_msg : "unknown");
            DeleteFileW(temp_path);
            SetLastError(TRUST_E_SUBJECT_NOT_TRUSTED);
            return false;
        }
    }

    post_driver_log("Installing signed driver...");
    if (!MoveFileExW(temp_path, sys_path,
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = GetLastError();
        DeleteFileW(temp_path);
        SetLastError(error);
        log_driver_identity("[DRIVER] atomic driver replacement failed win32=%lu",
            error);
        return false;
    }
    log_driver_identity("[DRIVER] installed signed nvvhci.sys (%lu bytes)", size);

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) {
        log_driver_identity("[DRIVER] OpenSCManager for install failed win32=%lu",
            GetLastError());
        return false;
    }
    SC_HANDLE service = OpenServiceW(scm, DRIVER_SERVICE, SERVICE_QUERY_STATUS);
    if (!service) {
        const DWORD open_error = GetLastError();
        if (open_error != ERROR_SERVICE_DOES_NOT_EXIST) {
            log_driver_identity("[DRIVER] OpenService failed win32=%lu",
                open_error);
            CloseServiceHandle(scm);
            return false;
        }
        service = CreateServiceW(scm, DRIVER_SERVICE, L"nvvhci",
            SERVICE_ALL_ACCESS, SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START,
            SERVICE_ERROR_NORMAL, sys_path, nullptr, nullptr, nullptr,
            nullptr, nullptr);
        if (!service) {
            log_driver_identity("[DRIVER] CreateService failed win32=%lu",
                GetLastError());
            CloseServiceHandle(scm);
            return false;
        }
        log_driver_identity("[DRIVER] created nvvhci service (demand-start)");
    }
    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return true;
}

// ------------------------------------------------------- stale device alias
// Stopping nvvhci leaves \DosDevices\RtcIo behind, still pointing at the dead
// \Device\RtcIo. Every later StartService then fails with 183
// (ERROR_ALREADY_EXISTS) until somebody deletes the orphan link by hand.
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

    wchar_t name[] = L"\\DosDevices\\RtcIo";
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
    if (open_status != 0) return; // absent or already cleaned: nothing to do

    const LONG delete_status = pTemp(link);
    pClose(link);
    log_driver_identity(
        "[DRIVER] stale \\DosDevices\\RtcIo alias removed status=0x%08lX",
        (unsigned long)delete_status);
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
        post_driver_log("Starting installed driver service...");
        clear_stale_device_symlink();
        if (!StartServiceW(service, 0, nullptr)) {
            DWORD error = GetLastError();
            if (error == ERROR_ALREADY_EXISTS) {
                Sleep(200);
                clear_stale_device_symlink();
                if (StartServiceW(service, 0, nullptr)) error = 0;
                else error = GetLastError();
            }
            if (error && error != ERROR_SERVICE_ALREADY_RUNNING) {
                log_driver_identity(
                    "[DRIVER] start-only: StartService=%ls failed win32=%lu",
                    DRIVER_SERVICE, error);
                CloseServiceHandle(service);
                CloseServiceHandle(scm);
                SetLastError(error);
                return false;
            }
        }
        const DWORD started = GetTickCount();
        do {
            if (!QueryServiceStatus(service, &status)) break;
            if (status.dwCurrentState == SERVICE_RUNNING) break;
            Sleep(100);
        } while (GetTickCount() - started < 10000);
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
    if (!match) SetLastError(ERROR_REVISION_MISMATCH);
    return match;
}

// Install (or repair) the signed nvvhci driver and start its service. A
// responding stale build is stopped before the signed replacement is written;
// unknown active providers are refused. Never replaces the image while the
// game is running; starting the installed one is allowed.
static bool start_signed_driver(void) {
    post_driver_log("Checking certificate chain...");
    if (!trust_install()) {
        const DWORD error = GetLastError();
        log_driver_identity("[DRIVER] trust_install failed win32=%lu", error);
        SetLastError(error ? error : ERROR_ACCESS_DENIED);
        return false;
    }

    int service_state = query_service_state(DRIVER_SERVICE);
    if (find_process(GAME_EXE)) {
        if (service_state == 1) {
            post_driver_log("Game already running; starting the installed driver only...");
            if (start_installed_driver_only()) return true;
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
            SetLastError(ERROR_SERVICE_REQUEST_TIMEOUT);
            return false;
        }
    }

    if (g_last_driver_version_responded) {
        if (service_state != 0) {
            log_driver_identity(
                "[DRIVER] refusing stale-build repair: responding device without running nvvhci service state=%d",
                service_state);
            SetLastError(ERROR_SERVICE_NOT_ACTIVE);
            return false;
        }
        DWORD stop_error = ERROR_SUCCESS;
        const StopResult stopped = stop_service_once(DRIVER_SERVICE, &stop_error);
        if (stopped != STOP_OK) {
            log_driver_identity(
                "[DRIVER] stale nvvhci stop failed result=%s win32=%lu",
                stop_result_name(stopped), stop_error);
            SetLastError(stop_error ? stop_error : ERROR_SERVICE_REQUEST_TIMEOUT);
            return false;
        }
        driver_version_matches();
        if (g_last_driver_device_opened) {
            log_driver_identity(
                "[DRIVER] stale driver still answers after service stop; refusing replacement");
            SetLastError(ERROR_BUSY);
            return false;
        }
    } else if (service_state == 0 || service_state == 3) {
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
        post_driver_log("Starting driver service...");
        clear_stale_device_symlink();
        if (!StartServiceW(service, 0, nullptr)) {
            DWORD start_error = GetLastError();
            if (start_error == ERROR_ALREADY_EXISTS) {
                /* Stale \DosDevices\RtcIo symlink â€” driver handles it now,
                   but older builds may still leave one.  Retry once. */
                Sleep(200);
                clear_stale_device_symlink();
                if (!StartServiceW(service, 0, nullptr))
                    start_error = GetLastError();
                else
                    start_error = 0;
            }
            if (start_error != 0 && start_error != ERROR_SERVICE_ALREADY_RUNNING) {
                log_driver_identity(
                    "[DRIVER] signed path: StartService=%ls failed win32=%lu",
                    DRIVER_SERVICE, start_error);
                CloseServiceHandle(service);
                CloseServiceHandle(scm);
                SetLastError(start_error);
                return false;
            }
        }
        const DWORD started = GetTickCount();
        do {
            if (!QueryServiceStatus(service, &status)) break;
            if (status.dwCurrentState == SERVICE_RUNNING) break;
            Sleep(100);
        } while (GetTickCount() - started < 10000);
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
    const bool match = driver_version_matches();
    log_driver_identity(
        "[DRIVER] signed path: service=%ls initial=%lu final=running device_match=%s",
        DRIVER_SERVICE, (unsigned long)initial_state, match ? "yes" : "no");
    if (!match) SetLastError(ERROR_REVISION_MISMATCH);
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
    post_driver_log("Initializing driver components...");

    DWORD error = ERROR_SUCCESS;
    const bool ok = request_signed_driver_start(&error);
    if (!ok && error == ERROR_SUCCESS) error = GetLastError();

    g_driver_service_error = error;
    InterlockedExchange(&g_driver_start_result, ok ? 1 : -1);
    post_driver_log(ok ? "Driver service started successfully"
                       : "Driver startup reported an error");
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
    // Windows Defender real-time protection disabled
    { DWORD v=0,cb=sizeof(v);
      p.defender = RegGetValueW(HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows Defender\\Real-Time Protection",
        L"DisableRealtimeMonitoring",RRF_RT_REG_DWORD,nullptr,&v,&cb)==ERROR_SUCCESS && v==1; }
    // Game not running
    p.game_closed = find_process(GAME_EXE) == 0;
    p.last_ms = GetTickCount64();
    g_prereq = p;
}

static bool launch_overlay() {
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
    if (!CreateProcessW(g_temp_overlay, nullptr, nullptr, nullptr, FALSE,
                        0, nullptr, g_temp_runtime_dir, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    g_overlay_proc = pi.hProcess;
    return true;
}

static void set_error(const char *title, const char *code,
                      const char *desc, const char *solution) {
    strcpy_s(g_error_title,    title);
    strcpy_s(g_error_code,     code);
    strcpy_s(g_error_desc,     desc);
    strcpy_s(g_error_solution, solution);
}

static void set_driver_identity_error(DWORD serviceError) {
    g_driver_load_failed = true;
    char code[48] = {};
    char desc[256] = {};
    char solution[512] = {};
    const unsigned expected_build = g_last_driver_abi_rtcio
        ? (unsigned)RTCIO_BUILD_ID : (unsigned)KDRV_BUILD_ID;
    const char *device_name = g_last_driver_abi_rtcio ? "RtcIo" : "Kdrv4Mc";
    if (g_last_driver_version_responded) {
        sprintf_s(code, "BUILD_ID_%08X", g_last_driver_version.build_id);
        sprintf_s(desc,
            "Signed driver identity mismatch: expected build %u, actual build %u; loaded .text SHA-256=%s; service error=%lu.",
            expected_build, g_last_driver_version.build_id,
            g_last_driver_version.text_sha256, serviceError);
        sprintf_s(solution,
            "Registration is blocked. Inspect %ls and confirm the nvvhci service exposes the expected %s build.",
            g_driver_log_path, device_name);
        log_driver_identity("[DRIVER] identity mismatch expected_build=%u actual_build=%u text_sha256=%s service_error=%lu",
            expected_build, g_last_driver_version.build_id,
            g_last_driver_version.text_sha256, serviceError);
    } else if (serviceError == ERROR_SERVICE_REQUEST_TIMEOUT) {
        strcpy_s(code, "DRIVER_STOP_PENDING");
        strcpy_s(desc,
            "Windows reports the nvvhci driver is still starting or stopping; its image cannot be safely replaced yet.");
        strcpy_s(solution,
            "Close any standalone overlay or previous loader session and retry after nvvhci reaches STOPPED. If it remains pending, restart Windows before trying again.");
        log_driver_identity(
            "[DRIVER] driver transition timed out service_error=%lu",
            serviceError);
    } else if (serviceError == ERROR_ACCESS_DENIED) {
        strcpy_s(code, "DRIVER_IMAGE_LOCKED");
        strcpy_s(desc,
            "Windows denied replacing nvvhci.sys; the driver image may still be loaded or locked.");
        strcpy_s(solution,
            "Close any standalone overlay or previous loader session. Do not delete the driver manually; if the service remains pending, restart Windows before retrying.");
        log_driver_identity(
            "[DRIVER] driver image replacement denied service_error=%lu",
            serviceError);
    } else {
        sprintf_s(code, "GET_VERSION_%08lX", g_last_driver_version_error);
        sprintf_s(desc,
            "Signed driver unavailable: neither RtcIo nor Kdrv4Mc answered GET_VERSION; expected build %u; Win32=%lu bytes=%lu; service error=%lu.",
            expected_build, g_last_driver_version_error,
            g_last_driver_version_bytes, serviceError);
        sprintf_s(solution,
            "The loader could not install or start its embedded signed nvvhci driver. Inspect %ls; no unsigned driver is mapped.",
            g_driver_log_path);
        log_driver_identity("[DRIVER] unavailable expected_build=%u actual_build=unavailable get_version_win32=%lu bytes=%lu service_error=%lu",
            expected_build, g_last_driver_version_error,
            g_last_driver_version_bytes, serviceError);
    }
    set_error(g_last_driver_version_responded ? "Driver identity mismatch" :
        "Driver unavailable", code, desc, solution);
}

static void enable_shutdown_privilege() {
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(),
            TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return;
    TOKEN_PRIVILEGES tp{}; tp.PrivilegeCount = 1;
    LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege",
                          &tp.Privileges[0].Luid);
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
    CloseHandle(token);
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

// Simple HTTPS GET to API_HOST
static std::string http_get_api(const wchar_t *path) {
    HINTERNET s = WinHttpOpen(L"BrasaLoader/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, 0, 0, 0);
    if (!s) return {};
    WinHttpSetTimeouts(s, 3000, 3000, 5000, 5000);
    HINTERNET c = WinHttpConnect(s, API_HOST, API_PORT, 0);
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
// WIC PNG Ã¢â€ â€™ D3D11 SRV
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
    if (reason == "user_not_found")        return "Usuario nao encontrado.";
    if (reason == "wrong_password")        return "Senha incorreta.";
    if (reason == "banned")                return "Conta banida. Contate o suporte.";
    if (reason == "expired")               return "Acesso expirado. Renove no Discord.";
    if (reason == "hwid_mismatch")         return "Maquina diferente. Contate o suporte.";
    if (reason == "missing_fields")        return "Preencha todos os campos.";
    return "Erro de autenticacao.";
}

static const char *register_error_msg(const std::string &reason) {
    if (reason == "key_not_found")         return "Chave nao encontrada.";
    if (reason == "banned")                return "Esta chave foi banida.";
    if (reason == "expired")               return "Chave expirada.";
    if (reason == "key_already_registered")return "Chave ja possui uma conta.";
    if (reason == "username_taken")        return "Nome de usuario ja em uso.";
    if (reason == "missing_fields")        return "Preencha todos os campos.";
    return "Erro no cadastro.";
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
    auto sj = http_get_api(API_PATH_STATUS);
    if (!sj.empty()) {
        auto st  = jstr(sj, "status");
        auto msg = jstr(sj, "message");
        if (!st.empty()) strncpy_s(g_startup_status, st.c_str(), _TRUNCATE);
        else strcpy_s(g_startup_status, "unavailable");
        if (!msg.empty()) strncpy_s(g_startup_status_msg, msg.c_str(), _TRUNCATE);
    } else strcpy_s(g_startup_status, "unavailable");
    // Check version
    auto vj = http_get_api(API_PATH_VERSION);
    if (!vj.empty()) {
        auto ver = jstr(vj, "version");
        auto url = jstr(vj, "download_url");
        if (!ver.empty() && version_is_newer(ver, LOADER_VERSION) && !url.empty()) {
            char attempted_version[32] = {};
            if (read_update_attempt_marker(attempted_version) &&
                ver == attempted_version) {
                _snprintf_s(g_update_notice, sizeof(g_update_notice), _TRUNCATE,
                    "Atualizacao v%s ja tentada; reinicio repetido bloqueado.",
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
    const std::string response = http_get_api(API_PATH_STATUS);
    const std::string status = jstr(response, "status");
    const std::string message = jstr(response, "message");
    if (!status.empty()) strncpy_s(g_launch_status, status.c_str(), _TRUNCATE);
    else strcpy_s(g_launch_status, "unavailable");
    if (!message.empty()) strncpy_s(g_launch_status_msg, message.c_str(), _TRUNCATE);
    else if (response.empty())
        strcpy_s(g_launch_status_msg, "Nao foi possivel consultar o status do servico.");
    else
        strcpy_s(g_launch_status_msg, "A API de status retornou uma resposta invalida.");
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
        strcpy_s(g_launch_status_msg, "Nao foi possivel iniciar a verificacao de status.");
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
        strcpy_s(g_update_err, "The update download was invalid or incomplete.");
        g_update_done = true;
        return 0;
    }
    if (!loader_payload_matches_version(bytes, g_update_version)) {
        _snprintf_s(g_update_err, sizeof(g_update_err), _TRUNCATE,
            "The server's update package does not identify itself as v%s.",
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
        strcpy_s(g_update_err, "The temporary folder is unavailable.");
        g_update_done = true;
        return 0;
    }
    const DWORD pid = GetCurrentProcessId();
    wchar_t new_exe[MAX_PATH] = {}, script_path[MAX_PATH] = {};
    if (swprintf_s(new_exe, _countof(new_exe), L"%sbrasa_new_%lu.exe",
            temp_dir, pid) < 0 ||
        swprintf_s(script_path, _countof(script_path), L"%sbrasa_update_%lu.ps1",
            temp_dir, pid) < 0) {
        strcpy_s(g_update_err, "Could not prepare the update paths.");
        g_update_done = true;
        return 0;
    }

    HANDLE file = CreateFileW(new_exe, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        strcpy_s(g_update_err, "Could not stage the downloaded update.");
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
        strcpy_s(g_update_err, "Could not write the staged update.");
        g_update_done = true;
        return 0;
    }

    wchar_t self_exe[MAX_PATH] = {};
    const DWORD self_len = GetModuleFileNameW(nullptr, self_exe,
        _countof(self_exe));
    if (!self_len || self_len >= _countof(self_exe)) {
        DeleteFileW(new_exe);
        strcpy_s(g_update_err, "Could not locate the current loader.");
        g_update_done = true;
        return 0;
    }
    wchar_t marker_path[MAX_PATH] = {};
    if (!update_attempt_marker_path(marker_path)) {
        DeleteFileW(new_exe);
        strcpy_s(g_update_err, "Could not prepare update retry protection.");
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
        strcpy_s(g_update_err, "Could not write the update helper.");
        g_update_done = true;
        return 0;
    }
    if (!write_update_attempt_marker(g_update_version)) {
        DeleteFileW(new_exe);
        DeleteFileW(script_path);
        strcpy_s(g_update_err, "Could not protect against an update restart loop.");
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
        strcpy_s(g_update_err, "Could not locate PowerShell for the update handoff.");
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
        strcpy_s(g_update_err, "Could not start the update handoff.");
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
        std::string resp = http_post_body(API_HOST, API_PORT, API_PATH_REGISTER, body);
        if (resp.empty()) {
            strcpy_s(g_val_err, "Sem conexao com o servidor.");
            g_val_ok = false; g_val_done = true; return 0;
        }
        if (!jbool(resp, "success")) {
            std::string reason = jstr(resp, "reason");
            strcpy_s(g_val_err, register_error_msg(reason));
            g_val_ok = false; g_val_done = true; return 0;
        }
        // registration succeeded Ã¢â‚¬â€ now auto-login
        strcpy_s(g_login_discord, g_reg_discord);
        strcpy_s(g_login_pass, g_reg_pass);
        g_is_registering = false;
    }

    // --- login ---
    char body[256];
    snprintf(body, sizeof(body),
        "{\"discord_id\":\"%s\",\"password\":\"%s\",\"hwid\":\"%s\"}",
        g_login_discord, g_login_pass, hwid);
    std::string resp = http_post_body(API_HOST, API_PORT, API_PATH_LOGIN, body);
    if (resp.empty()) {
        strcpy_s(g_val_err, "Sem conexao com o servidor. Verifique sua internet.");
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

// Draw avatar + username + days when logged in (shown in states after validation)
static void render_user_banner() {
    if (!g_username[0]) return;
    ImGui::Spacing();
    float avail = ImGui::GetContentRegionAvail().x;
    float avatar_sz = 44.0f;
    // avatar on left
    ImGui::BeginGroup();
    if (g_avatar_srv && g_avatar_w && g_avatar_h) {
        // circular clip via invisible button overlay trick Ã¢â‚¬â€ just show square for now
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
        ImGui::TextDisabled("%s", g_plan);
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

    if (g_state != S_LOAD_DRIVER && g_state != S_LAUNCHING  &&
        g_state != S_RUNNING     && g_state != S_ASK_REBOOT) {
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
        ImGui::Text("Verificando servidor%s", animated_dots());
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
        bool all_ok = p.vcrt && p.defender && p.game_closed;

        // helper: one checklist row
        auto chk_row = [](const char *label, bool ok) {
            ImGui::PushStyleColor(ImGuiCol_Text,
                ok ? ImVec4(0.30f,0.95f,0.45f,1.0f) : ImVec4(0.95f,0.25f,0.25f,1.0f));
            ImGui::Text("%s  %s", ok ? "[OK]" : "[!!]", label);
            ImGui::PopStyleColor();
        };

        chk_row("Visual C++ instalado",         p.vcrt);
        chk_row("Windows Defender desativado",   p.defender);

        chk_row("Jogo fechado",                  p.game_closed);

        ImGui::Spacing();
        if (all_ok) {
            ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.68f,0.06f,0.12f,1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f,0.09f,0.16f,1.0f));
            if (ImGui::Button("INICIAR", ImVec2(-1, 36))) begin_launch_status_check();
            ImGui::PopStyleColor(2);
        } else {
            ImGui::BeginDisabled(true);
            ImGui::Button("INICIAR", ImVec2(-1, 36));
            ImGui::EndDisabled();
        }
        break;
    }

    case S_LAUNCH_STATUS:
        render_user_banner();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.70f, 0.72f, 1.0f));
        ImGui::Text("Verificando disponibilidade%s", animated_dots());
        ImGui::PopStyleColor();
        if (g_launch_status_done && strcmp(g_launch_status, "online") != 0) {
            ImGui::Spacing();
            ImGui::TextWrapped("O servico esta offline ou indisponivel. O loader foi bloqueado.");
            if (g_launch_status_msg[0]) ImGui::TextWrapped("%s", g_launch_status_msg);
        }
        break;

    // ---- updating --------------------------------------------------------
    case S_UPDATING:
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.1f, 1.0f));
        ImGui::Text("Atualizando para v%s%s", g_update_version, animated_dots());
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
        ImGui::Text("DISCORD ID");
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
        ImGui::Text("Nao tem conta?");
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
        ImGui::Text("DISCORD ID");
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
        ImGui::TextWrapped("ROB RUN ja esta aberto.");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::TextWrapped("Feche o jogo e execute o loader novamente.");
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        if (ImGui::Button("Fechar", ImVec2(-1, 0))) PostQuitMessage(0);
        break;

    // ---- loading driver --------------------------------------------------
    case S_LOAD_DRIVER:
        render_user_banner();
        if (g_driver_load_failed) {
            ImGui::PushStyleColor(ImGuiCol_Text,
                ImVec4(1.0f, 0.30f, 0.30f, 1.0f));
            ImGui::TextWrapped("Falha ao iniciar o driver.");
            ImGui::PopStyleColor();
            ImGui::Spacing();
            ImGui::Text("Win32 error: %lu", g_driver_service_error);
            ImGui::TextWrapped(
                "Consulte loader_driver.log para ver a etapa que falhou.");
            ImGui::Spacing();
            ImGui::TextWrapped(
                "Abra um ticket no Discord e envie os arquivos de log.");
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.4f, 0.7f, 1.0f, 1.0f), "%s",
                DISCORD_URL);
            break;
        }
        ImGui::Text("Carregando driver%s", animated_dots());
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

    // ---- error -----------------------------------------------------------
    case S_ERROR:
        ImGui::PushStyleColor(ImGuiCol_Text,
            ImVec4(1.0f, 0.30f, 0.30f, 1.0f));
        ImGui::TextWrapped("%s",
            g_error_title[0] ? g_error_title : "Erro ao iniciar");
        ImGui::PopStyleColor();
        if (g_error_code[0]) {
            ImGui::Spacing();
            ImGui::Text("Codigo: %s", g_error_code);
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
                "Solucao:");
            ImGui::Spacing();
            ImGui::TextWrapped("%s", g_error_solution);
        }
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text,
            ImVec4(0.55f, 0.53f, 0.54f, 1.0f));
        ImGui::TextWrapped("Nao conseguiu? Abra um ticket em:");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.4f, 0.7f, 1.0f, 1.0f), "%s",
            DISCORD_URL);
        ImGui::Spacing();
        if (ImGui::Button("Fechar", ImVec2(-1, 0))) PostQuitMessage(0);
        break;

    // ---- waiting for game ------------------------------------------------
    case S_WAIT_GAME:
        render_user_banner();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.70f, 0.72f, 1.0f));
        ImGui::Text("Aguardando ROB RUN iniciar%s", animated_dots());
        ImGui::PopStyleColor();
        break;

    // ---- launching -------------------------------------------------------
    case S_LAUNCHING:
        render_user_banner();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.70f, 0.72f, 1.0f));
        ImGui::Text("Iniciando Brasa Cheats%s", animated_dots());
        ImGui::PopStyleColor();
        break;

    // ---- ask reboot ------------------------------------------------------
    case S_ASK_REBOOT:
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.1f, 1.0f));
        ImGui::TextWrapped("ROB RUN foi encerrado.");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::TextWrapped("Deseja limpar o driver de kernel e reiniciar o PC?");
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.70f, 0.72f, 1.0f));
        ImGui::TextWrapped(
            "Recomendado: manter o driver carregado pode causar ban "
            "em outros jogos com anti-cheat.");
        ImGui::PopStyleColor();
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        {
            float btn_w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            if (ImGui::Button("Aceitar (reiniciar)", ImVec2(btn_w, 0))) {
                g_reboot_start_ms = now_ms();
                set_state(S_REBOOT_WARN);
            }
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.22f,0.10f,0.10f,1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.40f,0.08f,0.08f,1.0f));
            if (ImGui::Button("Rejeitar", ImVec2(btn_w, 0))) set_state(S_BAN_WARN);
            ImGui::PopStyleColor(2);
        }
        break;

    // ---- ban warning -----------------------------------------------------
    case S_BAN_WARN:
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.30f, 0.30f, 1.0f));
        ImGui::TextWrapped("ATENCAO: Risco de ban!");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::TextWrapped(
            "O driver de kernel continua carregado. Se voce abrir outros "
            "jogos com anti-cheat ativo (EAC, BattlEye, Vanguard, etc.) "
            "voce pode ser banido permanentemente.");
        ImGui::Spacing();
        ImGui::TextWrapped("Para remover o driver com seguranca, reinicie o PC.");
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        if (ImGui::Button("Entendido, fechar", ImVec2(-1, 0))) PostQuitMessage(0);
        break;

    // ---- reboot warning (countdown) --------------------------------------
    case S_REBOOT_WARN: {
        uint64_t elapsed   = (now_ms() - g_reboot_start_ms) / 1000;
        int      remaining = REBOOT_SECS - (int)elapsed;
        if (remaining < 0) remaining = 0;
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.30f, 0.30f, 1.0f));
        ImGui::TextWrapped("Limpando kernel%s", animated_dots());
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::TextWrapped("O computador sera reiniciado para remover o driver com seguranca.");
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.0f, 0.60f, 0.10f, 1.0f),
            "Reiniciando em %d segundo%s...", remaining, remaining == 1 ? "" : "s");
        ImGui::Spacing();
        if (ImGui::Button("Reiniciar agora", ImVec2(-1, 0))) {
            enable_shutdown_privilege();
            ExitWindowsEx(EWX_REBOOT | EWX_FORCE,
                SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
        }
        break;
    }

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
        PostQuitMessage(0);
        return;
    }

    switch (g_state) {

    case S_STARTUP_CHECK:
        if (!g_startup_done) break;
        // only proceed when admin panel explicitly reports "online"
        if (strcmp(g_startup_status, "online") != 0) {
            const char *title =
                strcmp(g_startup_status, "maintenance") == 0 ? "Em Manutencao" :
                strcmp(g_startup_status, "offline")     == 0 ? "Cheat Offline"  :
                g_startup_status[0]                          ? "Servico Indisponivel" :
                                                               "Sem Conexao";
            set_error(title, g_startup_status[0] ? g_startup_status : "offline",
                g_startup_status_msg[0] ? g_startup_status_msg
                    : "O painel de administracao nao esta online.",
                "Fique atento ao nosso Discord para atualizacoes.");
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
            const char *title =
                strcmp(g_launch_status, "maintenance") == 0 ? "Em Manutencao" :
                strcmp(g_launch_status, "offline") == 0 ? "Cheat Offline" :
                "Servico Indisponivel";
            set_error(title,
                g_launch_status[0] ? g_launch_status : "unavailable",
                g_launch_status_msg[0] ? g_launch_status_msg :
                    "O painel nao confirmou que o servico esta online.",
                "Tente novamente quando o status estiver online.");
            set_state(S_ERROR);
            break;
        }
        set_state(S_INIT);
        break;

    case S_UPDATING:
        if (!g_update_done) break;
        if (!g_update_err[0]) {
            // batch launched Ã¢â‚¬â€ quit so we get replaced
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
        if (!g_val_ok) {
            strcpy_s(g_auth_err, g_val_err);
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
            g_load_lines.push_back("Preparing startup...");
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
            "Checking startup requirements...",
            "Preparing system components...",
            "Verifying initialization...",
            "Finishing startup..."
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
            g_load_lines.push_back("Waiting for a safe startup...");
            log_driver_identity("[DRIVER] start blocked because %ls is already running; bar continues",
                GAME_EXE);
        }

        if (!g_driver_start_requested && !g_driver_start_blocked &&
            elapsed >= 500) {
            g_driver_start_requested = true;
            g_load_lines.push_back("Initializing required components...");
            g_driver_start_thread = CreateThread(nullptr, 0,
                driver_start_worker, nullptr, 0, nullptr);
            if (!g_driver_start_thread) {
                g_driver_service_error = GetLastError();
                InterlockedExchange(&g_driver_start_result, -1);
                g_load_lines.push_back("Initialization could not be started.");
                log_driver_identity("[DRIVER] start worker creation failed win32=%lu",
                    g_driver_service_error);
            }
            g_next_driver_probe_ms = ms;
        }

        const LONG start_result = InterlockedCompareExchange(
            &g_driver_start_result, 0, 0);
        if (start_result == 1 && !g_driver_ready &&
            ms >= g_next_driver_probe_ms) {
            g_next_driver_probe_ms = ms + 500;
            if (driver_version_matches()) {
                g_driver_ready = true;
                g_driver_preloaded = true;
                g_load_lines.push_back("Driver communication verified.");
                log_driver_identity("[DRIVER] signed service build=%u active",
                    (unsigned)g_last_driver_version.build_id);
            }
        }
        if (start_result == -1 && !g_driver_error_reported) {
            g_driver_error_reported = true;
            g_driver_load_failed = true;
            g_load_lines.clear();
            log_driver_identity("[DRIVER] install/start worker failed win32=%lu; loading bar continues",
                g_driver_service_error);
        }

        if (g_driver_start_thread &&
            WaitForSingleObject(g_driver_start_thread, 0) == WAIT_OBJECT_0) {
            CloseHandle(g_driver_start_thread);
            g_driver_start_thread = nullptr;
        }

        if (elapsed >= LOAD_TIMEOUT_MS) {
            if (g_driver_ready) {
                g_load_progress = 1.0f;
                g_load_lines.push_back("Startup complete.");
                set_state(S_WAIT_GAME);
            } else {
                g_load_progress = 1.0f;
                set_driver_identity_error(g_driver_service_error == ERROR_SUCCESS
                    ? ERROR_TIMEOUT : g_driver_service_error);
                set_state(S_ERROR);
            }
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
            char code[32]; sprintf_s(code, "0x%08lX", GetLastError());
            set_error("Erro ao iniciar overlay", code,
                "Nao foi possivel iniciar brasamain.exe.",
                "Driver carregado mas overlay nao encontrado.");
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
                if (g_game_handle)  { CloseHandle(g_game_handle);  g_game_handle  = nullptr; }
                if (g_overlay_proc) { CloseHandle(g_overlay_proc); g_overlay_proc = nullptr; }
                SetWindowLongW(g_hwnd, GWL_EXSTYLE,
                    (GetWindowLongW(g_hwnd, GWL_EXSTYLE) & ~WS_EX_TOOLWINDOW) | WS_EX_APPWINDOW);
                ShowWindow(g_hwnd, SW_SHOW);
                SetForegroundWindow(g_hwnd);
#if defined(BRASA_DIAGNOSTIC_LOADER)
                PostQuitMessage(0);
#else
                set_state(S_ASK_REBOOT);
#endif
            }
        }
        break;

    case S_REBOOT_WARN:
#if defined(BRASA_DIAGNOSTIC_LOADER)
        PostQuitMessage(0);
#else
        if ((now_ms() - g_reboot_start_ms) / 1000 >= (uint64_t)REBOOT_SECS) {
            enable_shutdown_privilege();
            ExitWindowsEx(EWX_REBOOT | EWX_FORCE,
                SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
        }
#endif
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
    if (!process_is_elevated(GetCurrentProcessId())) {
        MessageBoxW(nullptr, L"Run this loader as Administrator.",
            L"Brasa Cheats | RobRun", MB_OK | MB_ICONERROR);
        return 1;
    }

    bool discord_running = false;
    if (!find_elevated_discord(&g_discord_pid, &discord_running)) {
        MessageBoxW(nullptr,
            discord_running
                ? L"Discord is open, but not as Administrator.\n"
                  L"Close it, reopen it as Administrator, and try again."
                : L"Discord must be running as Administrator.\n"
                  L"Start Discord as Administrator and try again.",
            L"Brasa Cheats | RobRun", MB_OK | MB_ICONWARNING);
        return 1;
    }
    g_discord_handle = OpenProcess(SYNCHRONIZE, FALSE, g_discord_pid);
    if (!g_discord_handle) {
        MessageBoxW(nullptr,
            L"Could not monitor the elevated Discord process.\n"
            L"Reopen Discord as Administrator and try again.",
            L"Brasa Cheats | RobRun", MB_OK | MB_ICONWARNING);
        return 1;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    if (!prepare_runtime_payloads()) {
        const DWORD code = GetLastError();
        wchar_t message[256] = {};
        swprintf_s(message, _countof(message),
                   L"Nao foi possivel preparar os arquivos em %%TEMP%%. Codigo: 0x%08lX",
                   code);
        cleanup_temp_payloads(false);
        MessageBoxW(nullptr, message, L"Brasa Cheats | RobRun", MB_OK | MB_ICONERROR);
        CloseHandle(g_discord_handle);
        g_discord_handle = nullptr;
        CoUninitialize();
        return 1;
    }

    init_driver_identity_log();
    log_driver_identity("[STARTUP] elevated Discord pid=%lu; expected RtcIo driver build=%u",
        (unsigned long)g_discord_pid, (unsigned)RTCIO_BUILD_ID);
    g_driver_preloaded = driver_version_matches();

    // try to load saved credentials (don't start login yet Ã¢â‚¬â€ wait for startup check)
    g_have_saved_creds = load_saved_creds(g_login_discord, sizeof(g_login_discord),
                                          g_login_pass, sizeof(g_login_pass));

    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC; wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"BrasaCheatsLoader";
    RegisterClassExW(&wc);

    const int cx = (GetSystemMetrics(SM_CXSCREEN) - LOADER_W) / 2;
    const int cy = (GetSystemMetrics(SM_CYSCREEN) - LOADER_H) / 2;
#if defined(BRASA_DIAGNOSTIC_LOADER)
    const wchar_t *window_title = L"Brasa Cheats - Reader Diagnostic";
#else
    const wchar_t *window_title = L"Brasa Cheats";
#endif
    g_hwnd = CreateWindowExW(WS_EX_APPWINDOW, L"BrasaCheatsLoader", window_title,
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

    static const float CLEAR[4] = { 0.055f, 0.055f, 0.065f, 1.0f };
    MSG msg{};
    while (true) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto cleanup;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        state_tick();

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

        // The overlay is a child runtime of this loader. Close its device
        // handle before stopping the kernel service.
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

        const int driver_state = query_service_state(DRIVER_SERVICE);
        if (driver_state == 0) {
            log_driver_identity("[DRIVER] loader closing; stopping service=%ls",
                DRIVER_SERVICE);
            DWORD stop_error = ERROR_SUCCESS;
            const StopResult stopped = stop_service_once(DRIVER_SERVICE, &stop_error);
            log_driver_identity("[DRIVER] loader-exit stop result=%s win32=%lu",
                stop_result_name(stopped), stop_error);
            if (stopped == STOP_OK)
                clear_stale_device_symlink();
        } else {
            log_driver_identity("[DRIVER] loader closing; service not running state=%d",
                driver_state);
        }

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















