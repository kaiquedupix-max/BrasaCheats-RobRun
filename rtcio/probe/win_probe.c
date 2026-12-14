/* Window/input state probe: dumps every top-level window of a process, the
 * GUI thread state (active/focus/capture) and the system mouse settings.
 * Usage: win_probe.exe <pid>   (run elevated) */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>

static DWORD g_pid = 0;

static void print_window(HWND w, int depth)
{
    wchar_t title[256] = {0};
    wchar_t cls[256] = {0};
    RECT r = {0};
    GetWindowTextW(w, title, 255);
    GetClassNameW(w, cls, 255);
    GetWindowRect(w, &r);
    const LONG_PTR style = GetWindowLongPtrW(w, GWL_STYLE);
    const LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
    printf("%*swindow=0x%p class='%ls' title='%ls' rect=(%ld,%ld,%ld,%ld) "
           "visible=%d style=0x%08llx ex=0x%08llx\n",
        depth * 2, "", (void *)w, cls, title, (long)r.left, (long)r.top,
        (long)r.right, (long)r.bottom, IsWindowVisible(w) ? 1 : 0,
        (unsigned long long)style, (unsigned long long)ex);
}

static BOOL CALLBACK enum_top(HWND w, LPARAM param)
{
    DWORD pid = 0;
    const DWORD tid = GetWindowThreadProcessId(w, &pid);
    if (pid == g_pid) {
        print_window(w, 0);
        printf("    thread=%lu\n", (unsigned long)tid);
    }
    return TRUE;
}

static BOOL CALLBACK enum_thread(HWND w, LPARAM param)
{
    static DWORD seen[64];
    static int seen_count = 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != g_pid) return TRUE;
    GUITHREADINFO info = {0};
    info.cbSize = sizeof(info);
    if (!GetGUIThreadInfo(GetWindowThreadProcessId(w, NULL), &info)) return TRUE;
    const DWORD tid = GetWindowThreadProcessId(w, NULL);
    for (int i = 0; i < seen_count; ++i) if (seen[i] == tid) return TRUE;
    if (seen_count < 64) seen[seen_count++] = tid;
    printf("thread=%lu active=0x%p focus=0x%p capture=0x%p caret=0x%p "
           "flags=0x%08lx\n", (unsigned long)tid, (void *)info.hwndActive,
        (void *)info.hwndFocus, (void *)info.hwndCapture, (void *)info.hwndCaret,
        (unsigned long)info.flags);
    return TRUE;
}

#include <psapi.h>

static void list_modules(DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ,
        FALSE, pid);
    if (!process) {
        printf("OpenProcess failed win32=%lu\n", GetLastError());
        return;
    }
    HMODULE modules[1024];
    DWORD needed = 0;
    if (!EnumProcessModules(process, modules, sizeof(modules), &needed)) {
        printf("EnumProcessModules failed win32=%lu\n", GetLastError());
        CloseHandle(process);
        return;
    }
    const DWORD count = needed / (DWORD)sizeof(HMODULE);
    printf("modules=%lu\n", (unsigned long)count);
    for (DWORD i = 0; i < count; ++i) {
        wchar_t path[MAX_PATH] = {0};
        GetModuleFileNameExW(process, modules[i], path, MAX_PATH - 1);
        printf("  0x%p %ls\n", (void *)modules[i], path);
    }
    CloseHandle(process);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: win_probe.exe <pid>\n");
        return 1;
    }
    g_pid = (DWORD)strtoul(argv[1], NULL, 10);
    list_modules(g_pid);
    printf("foreground=0x%p\n", (void *)GetForegroundWindow());
    EnumWindows(enum_top, 0);
    EnumWindows(enum_thread, 0);

    RECT clip = {0};
    if (GetClipCursor(&clip))
        printf("clip=(%ld,%ld,%ld,%ld)\n", (long)clip.left, (long)clip.top,
            (long)clip.right, (long)clip.bottom);
    POINT p = {0};
    GetCursorPos(&p);
    printf("cursor=(%ld,%ld)\n", (long)p.x, (long)p.y);
    int speed = 0, accel[3] = {0, 0, 0};
    SystemParametersInfoW(SPI_GETMOUSESPEED, 0, &speed, 0);
    SystemParametersInfoW(SPI_GETMOUSE, 0, accel, 0);
    printf("mouse speed=%d accel=%d,%d,%d\n", speed, accel[0], accel[1], accel[2]);
    return 0;
}
