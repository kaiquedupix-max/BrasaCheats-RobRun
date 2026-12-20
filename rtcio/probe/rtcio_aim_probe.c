/* rtcio_aim_probe: checks whether the game's own Unity InputManager sees the
 * mouse deltas injected through the driver's MouClass path.
 *
 * It reads UnityPlayer.dll's InputManager global (RVA 0x21E63A8), snapshots the
 * fields Unity writes for every relative mouse event (+0x68/+0x6C = last event
 * delta as float bits, +0xDC/+0xE0 = pending accumulators), brings the game
 * window to the foreground, injects a distinctive delta through the driver and
 * snapshots the same fields again.
 *
 * Usage: rtcio_aim_probe.exe <pid>      (run elevated) */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define RTCIO_IOCTL(Function) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, (Function), METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_RTCIO_READ             RTCIO_IOCTL(0x841)
#define IOCTL_RTCIO_MODULES          RTCIO_IOCTL(0x843)
#define IOCTL_RTCIO_REGISTER_PID     RTCIO_IOCTL(0x844)
#define IOCTL_RTCIO_INJECT_BUFFERED  RTCIO_IOCTL(0x84B)
#define IOCTL_RTCIO_INJECT_EX        RTCIO_IOCTL(0x84C)
#define RTCIO_INJECT_FLAG_MOVE       0x0001u
#define RTCIO_CMD_MAX 4096u
#define RTCIO_MAX_MOVES 64u

#pragma pack(push, 1)
typedef struct { ULONGLONG base; ULONG size; CHAR name[64]; } RTCIO_MOD_ENTRY;
typedef struct {
    ULONG op;
    ULONG pid;
    ULONGLONG src;
    ULONGLONG dst;
    ULONGLONG size;
    LONG status;
    ULONGLONG base;
    ULONGLONG image_size;
    ULONG status2;
    UCHAR reserved[RTCIO_CMD_MAX - 56];
} RTCIO_CMD;
typedef struct { INT32 dx; INT32 dy; ULONG reserved; } RTCIO_MOVE;
typedef struct {
    ULONG requested_count;
    ULONG consumed;
    ULONG free_capacity;
    RTCIO_MOVE moves[RTCIO_MAX_MOVES];
} RTCIO_INJECT;
typedef struct {
    ULONG requested_count;
    ULONG consumed;
    ULONG free_capacity;
    ULONG flags;
    ULONG extra;
    RTCIO_MOVE moves[RTCIO_MAX_MOVES];
} RTCIO_INJECT_EX;
#pragma pack(pop)

#define IM_GLOBAL_RVA 0x21E63A8ULL
#define RAWSTATE_GLOBAL_RVA 0x21E63A0ULL
#define SNAP_SIZE 0x200u
#define STATE_SIZE 0x40u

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
    const DWORD fg_thread = GetWindowThreadProcessId(GetForegroundWindow(), NULL);
    const DWORD my_thread = GetCurrentThreadId();
    AttachThreadInput(my_thread, fg_thread, TRUE);
    ShowWindow(window, SW_RESTORE);
    SetForegroundWindow(window);
    SetFocus(window);
    AttachThreadInput(my_thread, fg_thread, FALSE);
}

static int read_mem(HANDLE h, ULONGLONG src, void *out, ULONG size)
{
    RTCIO_CMD cmd;
    ZeroMemory(&cmd, sizeof(cmd));
    cmd.pid = g_target_pid;
    cmd.src = src;
    cmd.size = size;
    DWORD ret = 0;
    if (!DeviceIoControl(h, IOCTL_RTCIO_READ, &cmd, sizeof(cmd),
            &cmd, sizeof(cmd), &ret, NULL)) {
        printf("READ ioctl failed win32=%lu\n", GetLastError());
        return 0;
    }
    if (cmd.status < 0) {
        printf("READ status=0x%08lx\n", (unsigned long)cmd.status);
        return 0;
    }
    memcpy(out, cmd.reserved, size);
    return 1;
}

static void describe_window(HWND window)
{
    DWORD pid = 0;
    const DWORD thread = GetWindowThreadProcessId(window, &pid);
    char cls[64] = {0}, title[64] = {0};
    GetClassNameA(window, cls, sizeof(cls));
    GetWindowTextA(window, title, sizeof(title));
    char path[MAX_PATH] = {0};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process) {
        DWORD size = MAX_PATH;
        QueryFullProcessImageNameA(process, 0, path, &size);
        CloseHandle(process);
    }
    const char *name = strrchr(path, '\\');
    printf("0x%p pid=%lu tid=%lu class=%s title=\"%s\" image=%s", (void *)window,
        (unsigned long)pid, (unsigned long)thread, cls, title,
        name ? name + 1 : path);
}

static float f32(const UCHAR *p, ULONG off)
{
    float v = 0.0f;
    memcpy(&v, p + off, 4);
    return v;
}

static void dump(const char *tag, const UCHAR *snap, const UCHAR *prev)
{
    printf("--- %s tick=%llu\n", tag, (unsigned long long)GetTickCount64());
    printf("    +0x68 last_x=%.3f last_y=%.3f  +0xDC pend_x=%.3f pend_y=%.3f\n",
        f32(snap, 0x68), f32(snap, 0x6C), f32(snap, 0xDC), f32(snap, 0xE0));
    if (!prev) return;
    for (ULONG off = 0; off < SNAP_SIZE; off += 4) {
        if (memcmp(snap + off, prev + off, 4) == 0) continue;
        printf("    changed +0x%03lx: 0x%08lx -> 0x%08lx (f %.3f -> %.3f)\n",
            (unsigned long)off, *(const ULONG *)(prev + off),
            *(const ULONG *)(snap + off), f32(prev, off), f32(snap, off));
    }
}

static ULONG event_count(const UCHAR *snap)
{
    return *(const ULONG *)(snap + 0x58);
}

/* Control phase: no injection at all. A frame counter would rise by roughly
   120 over two seconds; a per-input-event counter stays flat while nobody
   touches the mouse. */
static void phase_idle(HANDLE h, ULONGLONG im)
{
    UCHAR snap[SNAP_SIZE];
    if (!read_mem(h, im, snap, SNAP_SIZE)) return;
    ULONG last = event_count(snap), total = 0;
    int bumps = 0;
    const ULONGLONG t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 2000) {
        Sleep(10);
        if (!read_mem(h, im, snap, SNAP_SIZE)) return;
        const ULONG c = event_count(snap);
        if (c != last) {
            total += c - last;
            ++bumps;
            last = c;
        }
    }
    printf("idle 2s: events +%lu in %d bumps\n", total, bumps);
}

static int inject_one(HANDLE h, INT32 dx, INT32 dy, int use_sendinput)
{
    if (use_sendinput) {
        INPUT in;
        ZeroMemory(&in, sizeof(in));
        in.type = INPUT_MOUSE;
        in.mi.dx = dx;
        in.mi.dy = dy;
        in.mi.dwFlags = MOUSEEVENTF_MOVE;
        return SendInput(1, &in, sizeof(in)) == 1;
    }
    RTCIO_INJECT inj = {0};
    DWORD ret = 0;
    inj.requested_count = 1;
    inj.moves[0].dx = dx;
    inj.moves[0].dy = dy;
    const BOOL ok = DeviceIoControl(h, IOCTL_RTCIO_INJECT_BUFFERED,
        &inj, sizeof(inj), &inj, sizeof(inj), &ret, NULL);
    return ok && inj.consumed >= 1;
}

static void phase_inject(HANDLE h, ULONGLONG im, int use_sendinput)
{
    UCHAR snap[SNAP_SIZE];
    if (!read_mem(h, im, snap, SNAP_SIZE)) return;
    ULONG last = event_count(snap), total = 0;
    int accepted = 0;
    printf("--- %s phase\n", use_sendinput ? "sendinput" : "driver");
    for (int i = 0; i < 20; ++i) {
        accepted += inject_one(h, 123, -77, use_sendinput);
        Sleep(30);
        if (!read_mem(h, im, snap, SNAP_SIZE)) return;
        const ULONG c = event_count(snap);
        const ULONG delta = c - last;
        total += delta;
        last = c;
        double stamp = 0.0;
        memcpy(&stamp, snap + 0x50, sizeof(double));
        printf("  round %2d events +%lu stamp %.3f pos %.0f,%.0f\n", i, delta,
            stamp, f32(snap, 0x60), f32(snap, 0x64));
    }
    printf("%s: injected 20 accepted %d game events +%lu foreground=",
        use_sendinput ? "sendinput" : "driver", accepted, total);
    describe_window(GetForegroundWindow());
    printf("\n");
}

/* Experiment phase: same burst through INJECT_EX with explicit packet fields.
   Reports the game event counter and the real system cursor movement. */
static void phase_ex(HANDLE h, ULONGLONG im, ULONG flags, ULONG extra)
{
    UCHAR snap[SNAP_SIZE];
    if (!read_mem(h, im, snap, SNAP_SIZE)) return;
    ULONG last = event_count(snap), total = 0;
    int accepted = 0;
    POINT p0 = {0}, p1 = {0};
    GetCursorPos(&p0);
    printf("--- ex phase flags=0x%lx extra=0x%08lx cursor0=%ld,%ld\n",
        (unsigned long)flags, (unsigned long)extra, (long)p0.x, (long)p0.y);
    for (int i = 0; i < 20; ++i) {
        RTCIO_INJECT_EX inj = {0};
        DWORD ret = 0;
        inj.requested_count = 1;
        inj.flags = flags;
        inj.extra = extra;
        inj.moves[0].dx = 123;
        inj.moves[0].dy = -77;
        const BOOL ok = DeviceIoControl(h, IOCTL_RTCIO_INJECT_EX,
            &inj, sizeof(inj), &inj, sizeof(inj), &ret, NULL);
        accepted += (ok && inj.consumed >= 1);
        Sleep(30);
        if (!read_mem(h, im, snap, SNAP_SIZE)) return;
        const ULONG c = event_count(snap);
        const ULONG delta = c - last;
        total += delta;
        last = c;
        GetCursorPos(&p1);
        printf("  round %2d ok=%d consumed=%lu free=%lu events +%lu cursor=%ld,%ld\n",
            i, ok ? 1 : 0, inj.consumed, inj.free_capacity, delta,
            (long)p1.x, (long)p1.y);
    }
    printf("ex flags=0x%lx extra=0x%08lx: injected 20 accepted %d game events +%lu\n",
        (unsigned long)flags, (unsigned long)extra, accepted, total);
}

/* Sustained injection through the default path: the aimbot's real workload.
   A per-IRP reference leak in the class driver would surface here as the
   game counter stopping to rise after a few hundred moves. */
static void phase_stress(HANDLE h, ULONGLONG im, int rounds, int delay_ms)
{
    UCHAR snap[SNAP_SIZE];
    if (!read_mem(h, im, snap, SNAP_SIZE)) return;
    ULONG last = event_count(snap), total = 0, block = 0;
    int accepted = 0, failed = 0;
    const ULONGLONG t0 = GetTickCount64();
    for (int i = 0; i < rounds; ++i) {
        RTCIO_INJECT inj = {0};
        DWORD ret = 0;
        inj.requested_count = 1;
        inj.moves[0].dx = (i & 1) ? -40 : 40;
        inj.moves[0].dy = 0;
        const BOOL ok = DeviceIoControl(h, IOCTL_RTCIO_INJECT_BUFFERED,
            &inj, sizeof(inj), &inj, sizeof(inj), &ret, NULL);
        if (ok && inj.consumed >= 1) accepted++; else failed++;
        Sleep(delay_ms);
        if ((i + 1) % 100 == 0) {
            if (!read_mem(h, im, snap, SNAP_SIZE)) return;
            const ULONG c = event_count(snap);
            block = c - last;
            total += block;
            last = c;
            printf("  %4d accepted=%d failed=%d events +%lu free=%lu\n",
                i + 1, accepted, failed, block, inj.free_capacity);
        }
    }
    printf("stress: rounds=%d accepted=%d failed=%d game events +%lu "
           "elapsed=%llums\n", rounds, accepted, failed, total,
           (unsigned long long)(GetTickCount64() - t0));
}

static int send_move(HANDLE h, INT32 dx, INT32 dy)
{
    RTCIO_INJECT inj = {0};
    DWORD ret = 0;
    inj.requested_count = 1;
    inj.moves[0].dx = dx;
    inj.moves[0].dy = dy;
    const BOOL ok = DeviceIoControl(h, IOCTL_RTCIO_INJECT_BUFFERED,
        &inj, sizeof(inj), &inj, sizeof(inj), &ret, NULL);
    printf("inject dx=%ld dy=%ld ok=%d win32=%lu consumed=%lu free=%lu\n",
        (long)dx, (long)dy, ok ? 1 : 0, ok ? 0UL : GetLastError(),
        inj.consumed, inj.free_capacity);
    return ok && inj.consumed >= 1;
}

static void send_move_quiet(HANDLE h, INT32 dx, INT32 dy)
{
    RTCIO_INJECT inj = {0};
    DWORD ret = 0;
    inj.requested_count = 1;
    inj.moves[0].dx = dx;
    inj.moves[0].dy = dy;
    DeviceIoControl(h, IOCTL_RTCIO_INJECT_BUFFERED, &inj, sizeof(inj),
        &inj, sizeof(inj), &ret, NULL);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: rtcio_aim_probe.exe <pid>\n");
        return 1;
    }
    g_target_pid = (DWORD)strtoul(argv[1], NULL, 10);

    HANDLE h = CreateFileW(L"\\\\.\\NvvHci", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("open failed win32=%lu\n", GetLastError());
        return 1;
    }

    RTCIO_CMD cmd;
    ZeroMemory(&cmd, sizeof(cmd));
    cmd.pid = g_target_pid;
    DWORD ret = 0;
    DeviceIoControl(h, IOCTL_RTCIO_REGISTER_PID, &cmd, sizeof(cmd),
        &cmd, sizeof(cmd), &ret, NULL);
    printf("register status=0x%08lx\n", (unsigned long)cmd.status);

    ZeroMemory(&cmd, sizeof(cmd));
    cmd.pid = g_target_pid;
    if (!DeviceIoControl(h, IOCTL_RTCIO_MODULES, &cmd, sizeof(cmd),
            &cmd, sizeof(cmd), &ret, NULL) || cmd.status < 0) {
        printf("modules failed win32=%lu status=0x%08lx\n", GetLastError(),
            (unsigned long)cmd.status);
        return 1;
    }
    const RTCIO_MOD_ENTRY *entries = (const RTCIO_MOD_ENTRY *)cmd.reserved;
    const ULONG count = (ULONG)(sizeof(cmd.reserved) / sizeof(RTCIO_MOD_ENTRY));
    ULONGLONG unity_base = 0;
    for (ULONG i = 0; i < count; ++i) {
        if (!entries[i].base) continue;
        if (_stricmp(entries[i].name, "UnityPlayer.dll") == 0)
            unity_base = entries[i].base;
    }
    printf("modules returned=%lu unity_base=0x%llx\n", cmd.status2, unity_base);
    if (!unity_base) {
        printf("UnityPlayer.dll not in the first %lu modules\n", count);
        return 1;
    }

    ULONGLONG im = 0;
    if (!read_mem(h, unity_base + IM_GLOBAL_RVA, &im, sizeof(im)) || !im) {
        printf("InputManager global unreadable or null (0x%llx)\n", im);
        return 1;
    }
    printf("InputManager=0x%llx\n", im);

    UCHAR snap[SNAP_SIZE], prev[SNAP_SIZE];
    if (!read_mem(h, im, snap, SNAP_SIZE)) return 1;
    dump("baseline", snap, NULL);

    HWND previous = GetForegroundWindow();
    EnumWindows(enum_window, 0);
    printf("game window=0x%p previous=", (void *)g_target_window);
    describe_window(previous);
    printf("\n");
    if (!g_target_window) {
        printf("no game window found\n");
        return 1;
    }
    force_foreground(g_target_window);
    Sleep(800);
    printf("foreground now=");
    describe_window(GetForegroundWindow());
    printf("\n");

    if (!read_mem(h, im, snap, SNAP_SIZE)) return 1;
    dump("foreground", snap, NULL);

    /* Event counter (+0x58) and timestamp (+0x50, double) are the only fields
       that survive a relative mouse event: the delta fields are zeroed again
       inside the same call that posts the event. One injected move must raise
       the counter by exactly one when the game receives it. The idle phase
       proves the counter is not a frame counter; the SendInput phase proves
       the counter reacts to input that is known to reach the game. */
    if (argc >= 3 && _stricmp(argv[2], "stress") == 0) {
        const int rounds = argc >= 4 ? atoi(argv[3]) : 3000;
        const int delay = argc >= 5 ? atoi(argv[4]) : 5;
        phase_idle(h, im);
        phase_stress(h, im, rounds, delay);
    } else if (argc >= 3 && _stricmp(argv[2], "ex") == 0) {
        /* One phase per ExtraInformation value given on the command line. */
        phase_idle(h, im);
        for (int a = 3; a < argc; ++a)
            phase_ex(h, im, 0, (ULONG)strtoul(argv[a], NULL, 0));
        phase_inject(h, im, 0);
    } else {
        phase_idle(h, im);
        phase_inject(h, im, 0);
        phase_inject(h, im, 1);
    }

    if (previous && previous != g_target_window) {
        force_foreground(previous);
        printf("foreground restored=0x%p\n", (void *)GetForegroundWindow());
    }
    CloseHandle(h);
    return 0;
}
