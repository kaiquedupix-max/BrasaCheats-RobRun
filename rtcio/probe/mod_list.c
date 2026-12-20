/* Module list probe: asks the driver for the PEB module list of a process.
 * Usage: mod_list.exe <pid> [filter]   (run elevated) */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <string.h>

#define RTCIO_IOCTL(Function) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, (Function), METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_RTCIO_MODULES RTCIO_IOCTL(0x843)
#define RTCIO_CMD_MAX 4096u

#pragma pack(push, 1)
typedef struct {
    ULONGLONG base;
    ULONG size;
    CHAR name[64];
} RTCIO_MOD_ENTRY;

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

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: mod_list.exe <pid> [filter]\n");
        return 1;
    }
    const char *filter = argc > 2 ? argv[2] : NULL;
    HANDLE h = CreateFileW(L"\\\\.\\NvvHci", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("open failed win32=%lu\n", GetLastError());
        return 1;
    }
    RTCIO_CMD cmd;
    const ULONG page = (ULONG)(sizeof(cmd.reserved) / sizeof(RTCIO_MOD_ENTRY));
    ULONG printed = 0;
    for (ULONG start = 0, guard = 0; guard < 64; ++guard) {
        ZeroMemory(&cmd, sizeof(cmd));
        cmd.pid = (ULONG)strtoul(argv[1], NULL, 10);
        cmd.base = start;
        DWORD ret = 0;
        const BOOL ok = DeviceIoControl(h, IOCTL_RTCIO_MODULES, &cmd, sizeof(cmd),
            &cmd, sizeof(cmd), &ret, NULL);
        if (!ok || cmd.status < 0) {
            printf("page start=%lu failed ok=%d win32=%lu status=0x%08lx\n",
                start, ok ? 1 : 0, ok ? 0UL : GetLastError(),
                (unsigned long)cmd.status);
            return 1;
        }
        const RTCIO_MOD_ENTRY *entries = (const RTCIO_MOD_ENTRY *)cmd.reserved;
        const ULONG count = (ULONG)cmd.status2 < page ? (ULONG)cmd.status2 : page;
        for (ULONG i = 0; i < count; ++i) {
            if (filter && !strstr(entries[i].name, filter)) continue;
            printf("[%3lu] 0x%016llx size=0x%08lx %s\n", start + i,
                entries[i].base, entries[i].size, entries[i].name);
            ++printed;
        }
        if (count < page || (ULONG)cmd.dst <= start) break;
        start = (ULONG)cmd.dst;
    }
    printf("entries=%lu\n", printed);
    CloseHandle(h);
    return 0;
}
