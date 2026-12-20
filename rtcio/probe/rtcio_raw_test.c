/* RtcIo raw-input probe: listens for WM_INPUT mouse events (RIDEV_INPUTSINK)
 * while the driver injects a sustained relative burst through the direct
 * MouClass path. It answers one question: does the raw input thread publish
 * raw mouse input for driver-injected movement, and with which device handle.
 * Usage: rtcio_raw_test.exe [pid]
 *   pid  optional: process whose window is brought to the foreground for the
 *        duration of the burst, then the previous foreground window is restored.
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
static HWND g_listener = NULL;
static volatile LONG g_stop = 0;
static volatile LONG g_phase = 0; /* 0 idle, 1 burst */
static LONG g_events_total = 0;
static LONG g_events_burst = 0;
static LONG g_dx_burst = 0;
static LONG g_dy_burst = 0;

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

static void print_device_name(HANDLE device)
{
    wchar_t name[512] = {0};
    UINT size = (UINT)(sizeof(name) / sizeof(name[0]));
    if (GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, name, &size) == (UINT)-1) {
        printf("name=<err %lu>", GetLastError());
        return;
    }
    printf("name=%ls", name);
}

static void list_devices(void)
{
    UINT count = 0;
    if (GetRawInputDeviceList(NULL, &count, sizeof(RAWINPUTDEVICELIST)) != 0) {
        printf("GetRawInputDeviceList count failed win32=%lu\n", GetLastError());
        return;
    }
    RAWINPUTDEVICELIST *list = (RAWINPUTDEVICELIST *)calloc(count + 8,
        sizeof(RAWINPUTDEVICELIST));
    if (!list) return;
    UINT got = GetRawInputDeviceList(list, &count, sizeof(RAWINPUTDEVICELIST));
    printf("raw input devices=%u\n", got);
    for (UINT i = 0; i < got; ++i) {
        printf("  [%u] handle=0x%p type=%lu ", i, list[i].hDevice,
            (unsigned long)list[i].dwType);
        print_device_name(list[i].hDevice);
        printf("\n");
    }
    free(list);
}

static LRESULT CALLBACK listener_proc(HWND window, UINT message,
    WPARAM wparam, LPARAM lparam)
{
    if (message == WM_INPUT) {
        BYTE buffer[256] = {0};
        UINT size = sizeof(buffer);
        if (GetRawInputData((HANDLE)lparam, RID_INPUT, buffer, &size,
                sizeof(RAWINPUTHEADER)) != (UINT)-1) {
            const RAWINPUT *raw = (const RAWINPUT *)buffer;
            if (raw->header.dwType == RIM_TYPEMOUSE) {
                const RAWMOUSE *mouse = &raw->data.mouse;
                const LONG burst = g_phase == 1;
                InterlockedIncrement(&g_events_total);
                if (burst) {
                    InterlockedIncrement(&g_events_burst);
                    InterlockedExchangeAdd(&g_dx_burst, mouse->lLastX);
                    InterlockedExchangeAdd(&g_dy_burst, mouse->lLastY);
                }
                printf("tick=%llu phase=%ld fg=%d wParam=0x%p size=%lu hDevice=0x%p "
                       "flags=0x%04x buttons=0x%04x rawbuttons=0x%08lx extra=0x%08lx "
                       "dx=%ld dy=%ld ",
                    (unsigned long long)GetTickCount64(), (long)g_phase,
                    GetForegroundWindow() == window ? 1 : 0,
                    (void *)wparam, (unsigned long)raw->header.dwSize,
                    raw->header.hDevice, mouse->usFlags, mouse->usButtonFlags,
                    (unsigned long)mouse->ulRawButtons,
                    (unsigned long)mouse->ulExtraInformation,
                    (long)mouse->lLastX, (long)mouse->lLastY);
                print_device_name(raw->header.hDevice);
                printf("\n");
            }
        }
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static int g_use_sendinput = 0;
static int g_nonsink = 0;

static DWORD WINAPI injector_thread(LPVOID param)
{
    HANDLE h = (HANDLE)param;
    RTCIO_INJECT inj = {0};
    DWORD ret = 0;
    Sleep(1500);
    printf("--- burst start tick=%llu foreground=0x%p mode=%s ---\n",
        (unsigned long long)GetTickCount64(), (void *)GetForegroundWindow(),
        g_use_sendinput ? "sendinput" : "driver");
    InterlockedExchange(&g_phase, 1);
    for (int round = 0; round < 40; ++round) {
        /* A non-sink client only gets raw input while its window owns the
           foreground, and the game reclaims the foreground on its own. Log
           every reclaim so each burst line can be read against it. */
        if (g_nonsink && GetForegroundWindow() != g_listener) {
            printf("round %2d foreground was 0x%p, retaking\n", round,
                (void *)GetForegroundWindow());
            force_foreground(g_listener);
            Sleep(50);
            printf("round %2d foreground now 0x%p\n", round,
                (void *)GetForegroundWindow());
        }
        if (g_use_sendinput) {
            INPUT input = {0};
            input.type = INPUT_MOUSE;
            input.mi.dx = 8;
            input.mi.dy = 0;
            input.mi.dwFlags = MOUSEEVENTF_MOVE;
            const UINT sent = SendInput(1, &input, sizeof(input));
            printf("burst %2d sent=%u win32=%lu\n", round, sent,
                sent == 1 ? 0UL : GetLastError());
        } else {
            ZeroMemory(&inj, sizeof(inj));
            inj.requested_count = 1;
            inj.moves[0].dx = 8;
            inj.moves[0].dy = 0;
            const BOOL ok = DeviceIoControl(h, IOCTL_RTCIO_INJECT_BUFFERED,
                &inj, sizeof(inj), &inj, sizeof(inj), &ret, NULL);
            printf("burst %2d ok=%d win32=%lu consumed=%lu free=%lu ret=%lu\n",
                round, ok ? 1 : 0, ok ? 0UL : GetLastError(),
                inj.consumed, inj.free_capacity, ret);
        }
        Sleep(20);
    }
    InterlockedExchange(&g_phase, 2);
    printf("--- burst end tick=%llu ---\n",
        (unsigned long long)GetTickCount64());
    Sleep(1500);
    InterlockedExchange(&g_stop, 1);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1) g_target_pid = (DWORD)strtoul(argv[1], NULL, 10);
    if (argc > 2 && _stricmp(argv[2], "sendinput") == 0) g_use_sendinput = 1;
    /* "listen <seconds>": no injection at all, just log every real packet. */
    const int listen = argc > 2 && _stricmp(argv[2], "listen") == 0;
    const DWORD listen_ms = listen && argc > 3
        ? (DWORD)strtoul(argv[3], NULL, 10) * 1000u : 0;

    HANDLE h = CreateFileW(L"\\\\.\\NvvHci", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("open failed win32=%lu\n", GetLastError());
        return 1;
    }

    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = listener_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"NvvHciRawProbe";
    RegisterClassExW(&wc);
    g_listener = CreateWindowExW(0, wc.lpszClassName, L"NvvHci raw probe",
        WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, NULL, NULL, wc.hInstance, NULL);
    if (!g_listener) {
        printf("CreateWindow failed win32=%lu\n", GetLastError());
        return 1;
    }

    const int nonsink = argc > 3 && _stricmp(argv[3], "nonsink") == 0;
    g_nonsink = nonsink;
    RAWINPUTDEVICE rid = {0};
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x02;
    rid.dwFlags = nonsink ? 0 : RIDEV_INPUTSINK;
    rid.hwndTarget = g_listener;
    if (!RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
        printf("RegisterRawInputDevices failed win32=%lu\n", GetLastError());
        return 1;
    }
    printf("registration=%s hwndTarget=0x%p\n", nonsink ? "nonsink" : "sink",
        (void *)g_listener);

    list_devices();

    HWND previous = GetForegroundWindow();
    if (nonsink) {
        /* A non-sink client only receives raw input while its target window
           is in the foreground, so the probe window takes the foreground. */
        g_target_pid = 0;
        ShowWindow(g_listener, SW_SHOW);
        force_foreground(g_listener);
        Sleep(600);
        printf("foreground now=0x%p (listener=0x%p)\n",
            (void *)GetForegroundWindow(), (void *)g_listener);
    } else if (g_target_pid) {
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

    HANDLE thread = listen ? NULL
        : CreateThread(NULL, 0, injector_thread, h, 0, NULL);
    const ULONGLONG listen_end = GetTickCount64() + listen_ms;
    MSG msg;
    while (!g_stop && (!listen || GetTickCount64() < listen_end)) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(5);
    }
    if (thread) {
        WaitForSingleObject(thread, 2000);
        CloseHandle(thread);
    }

    printf("events_total=%ld events_burst=%ld dx_burst=%ld dy_burst=%ld\n",
        (long)g_events_total, (long)g_events_burst,
        (long)g_dx_burst, (long)g_dy_burst);

    if (g_target_window && previous) {
        force_foreground(previous);
        printf("foreground restored=0x%p\n", (void *)GetForegroundWindow());
    }
    CloseHandle(h);
    return 0;
}
