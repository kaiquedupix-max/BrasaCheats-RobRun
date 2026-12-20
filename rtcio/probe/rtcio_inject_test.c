/* RtcIo injection test: sends a small relative nudge through the driver's
 * direct MouClass path and reports the cursor position around each step.
 * Usage: rtcio_inject_test.exe [pid]
 *   pid  optional: process whose window is brought to the foreground for the
 *        duration of the nudge, then the previous foreground window is restored.
 * Run elevated. Output goes to stdout. */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>

#define RTCIO_IOCTL(Function) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, (Function), METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_RTCIO_INJECT_BUFFERED RTCIO_IOCTL(0x84B)
#define RTCIO_MAX_MOVES 64u

#pragma pack(push, 1)
typedef struct { INT32 dx; INT32 dy; ULONG reserved; } RTCIO_MOVE;
typedef struct {
    ULONG requested_count;
    ULONG consumed;
    ULONG free_capacity;
    RTCIO_MOVE moves[RTCIO_MAX_MOVES];
} RTCIO_INJECT;
#pragma pack(pop)

static DWORD g_target_pid = 0;
static HWND g_target_window = NULL;

static BOOL CALLBACK enum_window(HWND window, LPARAM param)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != g_target_pid || !IsWindowVisible(window)) return TRUE;
    RECT r = {0};
    if (!GetWindowRect(window, &r) || r.right - r.left < 200 ||
        r.bottom - r.top < 200) return TRUE;
    g_target_window = window;
    return FALSE;
}

static void force_foreground(HWND window)
{
    const DWORD fg_thread = GetWindowThreadProcessId(
        GetForegroundWindow(), NULL);
    const DWORD my_thread = GetCurrentThreadId();
    AttachThreadInput(my_thread, fg_thread, TRUE);
    ShowWindow(window, SW_RESTORE);
    SetForegroundWindow(window);
    SetFocus(window);
    AttachThreadInput(my_thread, fg_thread, FALSE);
}

static void print_cursor(const char *tag)
{
    POINT p = {0};
    GetCursorPos(&p);
    printf("%-8s tick=%llu cursor=(%ld,%ld)\n", tag,
        (unsigned long long)GetTickCount64(), (long)p.x, (long)p.y);
}

static int send_move(HANDLE h, INT32 dx, INT32 dy, int round)
{
    RTCIO_INJECT inj = {0};
    DWORD ret = 0;
    inj.requested_count = 1;
    inj.moves[0].dx = dx;
    inj.moves[0].dy = dy;
    const BOOL ok = DeviceIoControl(h, IOCTL_RTCIO_INJECT_BUFFERED,
        &inj, sizeof(inj), &inj, sizeof(inj), &ret, NULL);
    printf("round %2d dx=%ld dy=%ld ok=%d win32=%lu consumed=%lu free=%lu ret=%lu\n",
        round, (long)dx, (long)dy, ok ? 1 : 0, ok ? 0UL : GetLastError(),
        inj.consumed, inj.free_capacity, ret);
    return ok && inj.consumed >= 1;
}

int main(int argc, char **argv)
{
    if (argc > 1) g_target_pid = (DWORD)strtoul(argv[1], NULL, 10);

    HANDLE h = CreateFileW(L"\\\\.\\NvvHci", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("open failed win32=%lu\n", GetLastError());
        return 1;
    }

    HWND previous = GetForegroundWindow();
    if (g_target_pid) {
        EnumWindows(enum_window, 0);
        printf("target pid=%lu window=0x%p previous=0x%p\n",
            (unsigned long)g_target_pid, (void *)g_target_window,
            (void *)previous);
        if (g_target_window) {
            force_foreground(g_target_window);
            Sleep(600);
            printf("foreground now=0x%p\n", (void *)GetForegroundWindow());
        }
    }

    print_cursor("before");
    for (int round = 0; round < 8; ++round) {
        send_move(h, 15, 0, round);
        Sleep(16);
        print_cursor("right");
    }
    for (int round = 0; round < 8; ++round) {
        send_move(h, -15, 0, round);
        Sleep(16);
        print_cursor("left");
    }
    print_cursor("after");

    if (g_target_window) {
        Sleep(400);
        force_foreground(previous);
        printf("foreground restored=0x%p\n", (void *)GetForegroundWindow());
    }
    CloseHandle(h);
    return 0;
}
