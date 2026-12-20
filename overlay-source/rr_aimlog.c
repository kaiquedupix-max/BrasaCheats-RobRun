/* rr_aimlog.c - Aim-assist diagnostic log (see rr_aimlog.h for the location).
 *
 * Written for one purpose: when the assist does nothing on someone else's PC,
 * the log has to answer "which link in the chain broke" without the machine
 * being in front of us. The chain is:
 *
 *   game snapshot -> camera valid -> target picked -> correction computed
 *     -> driver accepted the move (service or buffered path) -> view moved
 *
 * so the call sites log the gate, the pick, the delta, the transport path and
 * the camera response. Anything that returns early gets a line too - a log that
 * only records success explains nothing.
 */
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "rr_aimlog.h"

#define AIMLOG_MAX_BYTES (4u * 1024u * 1024u)

static CRITICAL_SECTION g_aim_lock;
static LONG g_aim_lock_state;            /* 0 none, 1 initialising, 2 ready */
static FILE* g_aim_file;
static wchar_t g_aim_path[MAX_PATH];
static char g_aim_path_a[MAX_PATH * 3];
static unsigned long g_aim_bytes;
static unsigned long g_aim_lines;

static int aim_dir(const wchar_t* path) {
    if (CreateDirectoryW(path, NULL)) return 1;
    if (GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    const DWORD attributes = GetFileAttributesW(path);
    return attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static int aim_build_path(wchar_t* path, size_t capacity) {
    wchar_t local[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local,
        (DWORD)_countof(local));
    if (length && length < _countof(local)) {
        wchar_t vendor[MAX_PATH] = {};
        wchar_t game[MAX_PATH] = {};
        if (swprintf_s(vendor, _countof(vendor), L"%ls\\BrasaCheats", local) >= 0 &&
            aim_dir(vendor) &&
            swprintf_s(game, _countof(game), L"%ls\\RobRun", vendor) >= 0 &&
            aim_dir(game) &&
            swprintf_s(path, capacity, L"%ls\\aimbot.log", game) >= 0)
            return 1;
    }
    /* No LocalAppData (stripped service account): fall back to the module
     * directory, which is better than losing the log entirely. */
    DWORD got = GetModuleFileNameW(NULL, path, (DWORD)capacity);
    if (!got || got >= capacity) return 0;
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) return 0;
    *(slash + 1) = 0;
    size_t used = wcslen(path);
    return wcsncpy_s(path + used, capacity - used, L"aimbot.log",
        _TRUNCATE) == 0;
}

static void aim_utf8_path(void) {
    g_aim_path_a[0] = 0;
    if (!g_aim_path[0]) return;
    WideCharToMultiByte(CP_UTF8, 0, g_aim_path, -1, g_aim_path_a,
        (int)sizeof(g_aim_path_a) - 1, NULL, NULL);
    g_aim_path_a[sizeof(g_aim_path_a) - 1] = 0;
}

/* A previous run can be large; keep one generation so a session always starts
 * with the current settings and counters at the top of the file. */
static void aim_rotate(void) {
    wchar_t previous[MAX_PATH] = {};
    wchar_t* dot = wcsrchr(g_aim_path, L'.');
    if (dot && swprintf_s(previous, _countof(previous), L"%.*ls.1%ls",
            (int)(dot - g_aim_path), g_aim_path, dot) >= 0)
        MoveFileExW(g_aim_path, previous, MOVEFILE_REPLACE_EXISTING);
    else
        DeleteFileW(g_aim_path);
}

static void aim_write_header(void) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    /* The compile stamp identifies the exact overlay binary that produced the
     * log; the loader version alone does not, because the overlay is rebuilt
     * independently of the package. */
    fprintf(g_aim_file,
        "===== aimbot.log %04u-%02u-%02u %02u:%02u:%02u "
        "compiled=" __DATE__ " " __TIME__ " pid=%lu =====\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        (unsigned long)GetCurrentProcessId());
    fflush(g_aim_file);
}

static int aim_open_locked(int rotate_if_big) {
    if (!g_aim_path[0] && !aim_build_path(g_aim_path, _countof(g_aim_path)))
        return 0;
    aim_utf8_path();
    if (rotate_if_big) {
        WIN32_FILE_ATTRIBUTE_DATA info;
        if (GetFileAttributesExW(g_aim_path, GetFileExInfoStandard, &info) &&
            info.nFileSizeHigh == 0 && info.nFileSizeLow > AIMLOG_MAX_BYTES)
            aim_rotate();
    }
    g_aim_file = _wfopen(g_aim_path, L"a");
    if (!g_aim_file) return 0;
    g_aim_bytes = 0;
    {
        long position = ftell(g_aim_file);
        if (position > 0) g_aim_bytes = (unsigned long)position;
    }
    if (g_aim_bytes == 0) aim_write_header();
    return 1;
}

static void aim_close_locked(void) {
    if (!g_aim_file) return;
    fclose(g_aim_file);
    g_aim_file = NULL;
}

void aimlog_init(void) {
    if (InterlockedCompareExchange(&g_aim_lock_state, 1, 0) != 0) return;
    InitializeCriticalSection(&g_aim_lock);
    EnterCriticalSection(&g_aim_lock);
    aim_open_locked(1);
    InterlockedExchange(&g_aim_lock_state, 2);
    LeaveCriticalSection(&g_aim_lock);
}

void aimlog_shutdown(void) {
    if (InterlockedCompareExchange(&g_aim_lock_state, 2, 2) != 2) return;
    EnterCriticalSection(&g_aim_lock);
    aim_close_locked();
    LeaveCriticalSection(&g_aim_lock);
}

int aimlog_enabled(void) {
    return InterlockedCompareExchange(&g_aim_lock_state, 2, 2) == 2 && g_aim_file != NULL;
}

const wchar_t* aimlog_path_w(void) { return g_aim_path[0] ? g_aim_path : NULL; }
const char* aimlog_path_a(void) { return g_aim_path_a[0] ? g_aim_path_a : NULL; }

void aimlogf(const char* fmt, ...) {
    SYSTEMTIME st;
    va_list ap;
    if (InterlockedCompareExchange(&g_aim_lock_state, 2, 2) != 2) return;
    EnterCriticalSection(&g_aim_lock);
    if (!g_aim_file) { LeaveCriticalSection(&g_aim_lock); return; }
    GetLocalTime(&st);
    fprintf(g_aim_file, "%02u:%02u:%02u.%03u [overlay-pid=%lu] ",
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
        (unsigned long)GetCurrentProcessId());
    va_start(ap, fmt);
    vfprintf(g_aim_file, fmt, ap);
    va_end(ap);
    fputc('\n', g_aim_file);
    fflush(g_aim_file);
    ++g_aim_lines;
    {
        long position = ftell(g_aim_file);
        if (position > 0) g_aim_bytes = (unsigned long)position;
    }
    if (g_aim_bytes > AIMLOG_MAX_BYTES) {
        /* Never grow without bound: a session left open for a day at 2 lines/s
         * still has to leave a file someone can open. */
        aim_close_locked();
        aim_rotate();
        if (aim_open_locked(0))
            fprintf(g_aim_file, "(log rotated, previous run in aimbot.1.log)\n");
    }
    LeaveCriticalSection(&g_aim_lock);
}
