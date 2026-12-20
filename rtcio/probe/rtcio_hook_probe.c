/* rtcio_hook_probe: checks whether the raw-input path inside the game process
 * is patched (inline detour in user32/win32u), whether UnityPlayer's IAT slots
 * are redirected, and whether the game window is subclassed.
 *
 * System DLLs are ASLR-randomized per process, so the comparison is done by
 * RVA: the probe resolves each function in its own copy of the module, then
 * reads the same RVA from the game's copy of that module through the driver
 * and compares the first bytes.
 *
 * Usage: rtcio_hook_probe.exe <pid>      (run elevated) */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define RTCIO_IOCTL(Function) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, (Function), METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_RTCIO_READ             RTCIO_IOCTL(0x841)
#define IOCTL_RTCIO_MODULES          RTCIO_IOCTL(0x843)
#define IOCTL_RTCIO_REGISTER_PID     RTCIO_IOCTL(0x844)
#define RTCIO_CMD_MAX 4096u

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
#pragma pack(pop)

#define PROBE_BYTES 32u

static const struct { const char *module; const char *func; } g_targets[] = {
    { "user32.dll", "GetRawInputData" },
    { "user32.dll", "GetRawInputBuffer" },
    { "user32.dll", "PeekMessageW" },
    { "user32.dll", "GetMessageW" },
    { "user32.dll", "DispatchMessageW" },
    { "user32.dll", "TranslateMessage" },
    { "user32.dll", "CallWindowProcW" },
    { "user32.dll", "DefWindowProcW" },
    { "user32.dll", "GetCursorPos" },
    { "user32.dll", "SetCursorPos" },
    { "user32.dll", "ClipCursor" },
    { "user32.dll", "GetAsyncKeyState" },
    { "user32.dll", "GetKeyState" },
    { "user32.dll", "RegisterRawInputDevices" },
    { "user32.dll", "GetRawInputDeviceList" },
    { "user32.dll", "GetRawInputDeviceInfoW" },
    { "win32u.dll", "NtUserGetRawInputData" },
    { "win32u.dll", "NtUserGetRawInputBuffer" },
    { "win32u.dll", "NtUserGetMessage" },
    { "win32u.dll", "NtUserPeekMessage" },
    { "win32u.dll", "NtUserTranslateMessage" },
    { "win32u.dll", "NtUserDispatchMessage" },
    { "win32u.dll", "NtUserCallWindowProc" },
    { "win32u.dll", "NtUserGetAsyncKeyState" },
    { "win32u.dll", "NtUserGetKeyState" },
    { "win32u.dll", "NtUserSendInput" },
    { "win32u.dll", "NtUserSetCursorPos" },
    { "win32u.dll", "NtUserGetCursorPos" },
    { "win32u.dll", "NtUserClipCursor" },
    { "win32u.dll", "NtUserRegisterRawInputDevices" },
    { "win32u.dll", "NtUserGetRawInputDeviceList" },
    { "win32u.dll", "NtUserGetRawInputDeviceInfo" },
};

/* UnityPlayer.dll IAT slots that matter for raw input. */
static const struct { const char *name; DWORD rva; } g_slots[] = {
    { "GetRawInputBuffer",       0x01c7db60 },
    { "GetRawInputData",         0x01c7db68 },
    { "PeekMessageW",            0x01c7dd10 },
    { "GetMessageW",             0x01c7dd18 },
    { "RegisterRawInputDevices", 0x01c7dc28 },
};

static DWORD g_pid;
static HWND g_window;

static int read_mem(HANDLE h, ULONGLONG src, void *out, ULONG size)
{
    RTCIO_CMD cmd;
    ZeroMemory(&cmd, sizeof(cmd));
    cmd.pid = g_pid;
    cmd.src = src;
    cmd.size = size;
    DWORD ret = 0;
    if (!DeviceIoControl(h, IOCTL_RTCIO_READ, &cmd, sizeof(cmd),
            &cmd, sizeof(cmd), &ret, NULL) || cmd.status < 0)
        return 0;
    memcpy(out, cmd.reserved, size);
    return 1;
}

static BOOL CALLBACK enum_window(HWND window, LPARAM param)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != g_pid || !IsWindowVisible(window)) return TRUE;
    RECT r = {0};
    if (!GetWindowRect(window, &r) || r.right - r.left < 200 ||
        r.bottom - r.top < 200) return TRUE;
    g_window = window;
    return FALSE;
}

static void hex(const UCHAR *p)
{
    for (ULONG i = 0; i < PROBE_BYTES; ++i) printf(" %02x", p[i]);
}

static const char *detour_kind(const UCHAR *p)
{
    if (p[0] == 0xE9) return "jmp rel32";
    if (p[0] == 0xFF && p[1] == 0x25) return "jmp [rip]";
    if (p[0] == 0xCC) return "int3";
    if (p[0] == 0x48 && p[1] == 0xB8) return "mov rax, imm64";
    if (p[0] == 0xEB) return "jmp rel8";
    if (p[0] == 0xC3) return "ret";
    return "other";
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: rtcio_hook_probe.exe <pid>\n");
        return 1;
    }
    g_pid = (DWORD)strtoul(argv[1], NULL, 10);

    HANDLE h = CreateFileW(L"\\\\.\\NvvHci", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("open failed win32=%lu\n", GetLastError());
        return 1;
    }

    RTCIO_CMD cmd;
    ZeroMemory(&cmd, sizeof(cmd));
    cmd.pid = g_pid;
    DWORD ret = 0;
    DeviceIoControl(h, IOCTL_RTCIO_REGISTER_PID, &cmd, sizeof(cmd),
        &cmd, sizeof(cmd), &ret, NULL);

    ZeroMemory(&cmd, sizeof(cmd));
    cmd.pid = g_pid;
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
    if (!unity_base) {
        printf("UnityPlayer.dll not in the first %lu modules\n", count);
        return 1;
    }

    printf("=== function bytes, game vs probe (by RVA) ===\n");
    ULONG modified = 0, compared = 0;
    for (size_t t = 0; t < sizeof(g_targets) / sizeof(g_targets[0]); ++t) {
        wchar_t wide[64] = {0};
        MultiByteToWideChar(CP_ACP, 0, g_targets[t].module, -1, wide, 64);
        HMODULE local = GetModuleHandleW(wide);
        if (!local) local = LoadLibraryW(wide);
        if (!local) {
            printf("%-14s %-32s local module missing\n", g_targets[t].module,
                g_targets[t].func);
            continue;
        }
        const UCHAR *local_fn = (const UCHAR *)(ULONG_PTR)GetProcAddress(local,
            g_targets[t].func);
        if (!local_fn) {
            printf("%-14s %-32s no such export\n", g_targets[t].module,
                g_targets[t].func);
            continue;
        }
        const ULONGLONG rva = (ULONGLONG)(local_fn - (const UCHAR *)local);
        ULONGLONG game_base = 0;
        for (ULONG i = 0; i < count; ++i) {
            if (entries[i].base && _stricmp(entries[i].name,
                    g_targets[t].module) == 0)
                game_base = entries[i].base;
        }
        if (!game_base) {
            printf("%-14s %-32s not in the game module list\n",
                g_targets[t].module, g_targets[t].func);
            continue;
        }
        UCHAR game_bytes[PROBE_BYTES];
        if (!read_mem(h, game_base + rva, game_bytes, PROBE_BYTES)) {
            printf("%-14s %-32s game bytes unreadable\n", g_targets[t].module,
                g_targets[t].func);
            continue;
        }
        ++compared;
        if (memcmp(game_bytes, local_fn, PROBE_BYTES) == 0) {
            printf("%-14s %-32s clean  (rva 0x%llx)\n", g_targets[t].module,
                g_targets[t].func, rva);
            continue;
        }
        ++modified;
        printf("%-14s %-32s MODIFIED (%s) rva 0x%llx game_addr 0x%llx\n",
            g_targets[t].module, g_targets[t].func, detour_kind(game_bytes), rva,
            game_base + rva);
        printf("    game:");
        hex(game_bytes);
        printf("\n    self:");
        hex(local_fn);
        printf("\n");
    }
    printf("compared=%lu modified=%lu\n", compared, modified);

    printf("=== UnityPlayer.dll IAT slots ===\n");
    for (size_t s = 0; s < sizeof(g_slots) / sizeof(g_slots[0]); ++s) {
        ULONGLONG target = 0;
        if (!read_mem(h, unity_base + g_slots[s].rva, &target, sizeof(target))) {
            printf("%-24s IAT unreadable\n", g_slots[s].name);
            continue;
        }
        const char *owner = "outside every listed module";
        ULONGLONG owner_base = 0;
        for (ULONG i = 0; i < count; ++i) {
            if (!entries[i].base) continue;
            if (target >= entries[i].base &&
                target < entries[i].base + entries[i].size) {
                owner = entries[i].name;
                owner_base = entries[i].base;
                break;
            }
        }
        printf("%-24s -> 0x%llx  %s+0x%llx\n", g_slots[s].name, target, owner,
            owner_base ? target - owner_base : 0ULL);
    }

    printf("=== game window ===\n");
    EnumWindows(enum_window, 0);
    if (!g_window) {
        printf("no game window\n");
    } else {
        char cls[64] = {0}, title[64] = {0};
        GetClassNameA(g_window, cls, sizeof(cls));
        GetWindowTextA(g_window, title, sizeof(title));
        DWORD pid = 0;
        const DWORD thread = GetWindowThreadProcessId(g_window, &pid);
        const LONG_PTR wndproc = GetWindowLongPtrW(g_window, GWLP_WNDPROC);
        const LONG_PTR classproc = GetClassLongPtrW(g_window, GCLP_WNDPROC);
        const LONG_PTR userdata = GetWindowLongPtrW(g_window, GWLP_USERDATA);
        printf("window=0x%p tid=%lu class=%s title=\"%s\"\n", (void *)g_window,
            (unsigned long)thread, cls, title);
        printf("wndproc=0x%llx classproc=0x%llx userdata=0x%llx %s\n",
            (unsigned long long)wndproc, (unsigned long long)classproc,
            (unsigned long long)userdata,
            wndproc == classproc ? "not subclassed" : "SUBCLASSED");
        GUITHREADINFO gui;
        ZeroMemory(&gui, sizeof(gui));
        gui.cbSize = sizeof(gui);
        if (GetGUIThreadInfo(thread, &gui)) {
            printf("gui thread: active=0x%p focus=0x%p capture=0x%p "
                   "caret=0x%p menuOwner=0x%p flags=0x%lx\n",
                (void *)gui.hwndActive, (void *)gui.hwndFocus,
                (void *)gui.hwndCapture, (void *)gui.hwndCaret,
                (void *)gui.hwndMenuOwner, (unsigned long)gui.flags);
        } else {
            printf("GetGUIThreadInfo failed win32=%lu\n", GetLastError());
        }
        RECT clip = {0};
        if (GetClipCursor(&clip)) {
            printf("clip cursor=(%ld,%ld)-(%ld,%ld) screen=(%ld,%ld)\n",
                clip.left, clip.top, clip.right, clip.bottom,
                GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
        }
        POINT cursor = {0};
        GetCursorPos(&cursor);
        printf("cursor=(%ld,%ld) foreground=0x%p\n", cursor.x, cursor.y,
            (void *)GetForegroundWindow());
    }

    /* Optional: dump a range of the game's memory. Usage:
       rtcio_hook_probe.exe <pid> <address> [bytes] */
    if (argc >= 3) {
        const ULONGLONG address = strtoull(argv[2], NULL, 0);
        ULONG bytes = argc >= 4 ? (ULONG)strtoul(argv[3], NULL, 0) : 0x100;
        if (bytes > 0x1000) bytes = 0x1000;

        HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, g_pid);
        MEMORY_BASIC_INFORMATION mbi;
        ZeroMemory(&mbi, sizeof(mbi));
        if (process && VirtualQueryEx(process, (LPCVOID)(ULONG_PTR)address, &mbi,
                sizeof(mbi)) == sizeof(mbi)) {
            char path[MAX_PATH] = {0};
            const char *name = "";
            if (mbi.Type == MEM_IMAGE && mbi.AllocationBase) {
                GetModuleFileNameExA(process, (HMODULE)mbi.AllocationBase, path,
                    MAX_PATH);
                const char *base = strrchr(path, '\\');
                name = base ? base + 1 : path;
            }
            printf("=== region for 0x%llx ===\n", address);
            printf("base=0x%p alloc_base=0x%p size=0x%llx type=0x%lx "
                   "state=0x%lx protect=0x%lx image=%s\n", mbi.BaseAddress,
                mbi.AllocationBase, (unsigned long long)mbi.RegionSize,
                (unsigned long)mbi.Type, (unsigned long)mbi.State,
                (unsigned long)mbi.Protect, name);
        }
        if (process) CloseHandle(process);

        UCHAR *buffer = (UCHAR *)malloc(bytes);
        if (buffer && read_mem(h, address, buffer, bytes)) {
            for (ULONG off = 0; off < bytes; off += 16) {
                printf("%016llx ", address + off);
                for (ULONG i = 0; i < 16 && off + i < bytes; ++i)
                    printf(" %02x", buffer[off + i]);
                printf("\n");
            }
        }
        free(buffer);
    }

    CloseHandle(h);
    return 0;
}
