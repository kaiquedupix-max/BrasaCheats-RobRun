/* Tiny RtcIo probe: queue capacity, buffered inject, ring dump. */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RTCIO_IOCTL(Function) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, (Function), METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_RTCIO_GET_VERSION      RTCIO_IOCTL(0x845)
#define IOCTL_RTCIO_RING_DUMP        RTCIO_IOCTL(0x848)
#define IOCTL_RTCIO_QUEUE_CAPACITY   RTCIO_IOCTL(0x84A)
#define IOCTL_RTCIO_INJECT_BUFFERED  RTCIO_IOCTL(0x84B)
#define RTCIO_MAX_MOVES 64u
#define RTCIO_RING_SIZE 65536u

#pragma pack(push, 1)
typedef struct { INT32 dx, dy; ULONG reserved; } RTCIO_MOVE;
typedef struct {
    ULONG requested_count, consumed, free_capacity;
    RTCIO_MOVE moves[RTCIO_MAX_MOVES];
} RTCIO_INJECT;
typedef struct { ULONG free_capacity, total_capacity; } RTCIO_QUEUE_CAPACITY;
typedef struct { ULONG valid_bytes, reserved; UCHAR data[2]; } RTCIO_RING_DUMP;
typedef struct {
    ULONG struct_size, build_id;
    CHAR text_sha256[65];
} RTCIO_VERSION_INFO;
typedef struct {
    ULONGLONG ts_ms;
    ULONG type;
    LONG status;
    INT32 x, y;
    ULONG pad[2];
} MC_RING_ENTRY;
#pragma pack(pop)

static int cmp_entry(const void *a, const void *b) {
    const MC_RING_ENTRY *ea = (const MC_RING_ENTRY *)a;
    const MC_RING_ENTRY *eb = (const MC_RING_ENTRY *)b;
    if (ea->ts_ms < eb->ts_ms) return -1;
    if (ea->ts_ms > eb->ts_ms) return 1;
    return 0;
}

int main(int argc, char **argv) {
    HANDLE h = CreateFileW(L"\\\\.\\RtcIo", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("open failed win32=%lu\n", GetLastError());
        return 1;
    }

    {
        RTCIO_VERSION_INFO ver = {0};
        DWORD ret = 0;
        if (DeviceIoControl(h, IOCTL_RTCIO_GET_VERSION, &ver, sizeof(ver),
                &ver, sizeof(ver), &ret, NULL))
            printf("version build=%lu size=%lu sha=%.12s bytes=%lu\n",
                ver.build_id, ver.struct_size, ver.text_sha256, ret);
        else
            printf("version failed win32=%lu\n", GetLastError());
    }

    {
        RTCIO_QUEUE_CAPACITY cap = {0};
        DWORD ret = 0;
        if (DeviceIoControl(h, IOCTL_RTCIO_QUEUE_CAPACITY, &cap, sizeof(cap),
                &cap, sizeof(cap), &ret, NULL))
            printf("queue free=%lu total=%lu\n", cap.free_capacity,
                cap.total_capacity);
        else
            printf("queue capacity failed win32=%lu\n", GetLastError());
    }

    if (argc > 1 && strcmp(argv[1], "inject") == 0) {
        for (int n = 0; n < 3; n++) {
            RTCIO_INJECT inj = {0};
            DWORD ret = 0;
            inj.requested_count = 1;
            inj.moves[0].dx = (n == 0) ? 2 : -2;
            inj.moves[0].dy = 0;
            BOOL ok = DeviceIoControl(h, IOCTL_RTCIO_INJECT_BUFFERED,
                &inj, sizeof(inj), &inj, sizeof(inj), &ret, NULL);
            printf("inject[%d] ok=%d win32=%lu consumed=%lu free=%lu ret=%lu\n",
                n, ok ? 1 : 0, ok ? 0UL : GetLastError(), inj.consumed,
                inj.free_capacity, ret);
            Sleep(40);
        }
    }

    {
        const DWORD bufSize = 8 + RTCIO_RING_SIZE;
        UCHAR *buf = (UCHAR *)calloc(1, bufSize);
        DWORD ret = 0;
        if (!buf) return 2;
        if (DeviceIoControl(h, IOCTL_RTCIO_RING_DUMP, buf, bufSize,
                buf, bufSize, &ret, NULL)) {
            RTCIO_RING_DUMP *dump = (RTCIO_RING_DUMP *)buf;
            ULONG total = dump->valid_bytes / sizeof(MC_RING_ENTRY);
            MC_RING_ENTRY *entries = (MC_RING_ENTRY *)dump->data;
            printf("ring valid_bytes=%lu entries=%lu ret=%lu\n",
                dump->valid_bytes, total, ret);
            if (total > 4096) total = 4096;
            qsort(entries, total, sizeof(MC_RING_ENTRY), cmp_entry);
            ULONG start = total > 60 ? total - 60 : 0;
            for (ULONG i = start; i < total; i++) {
                const MC_RING_ENTRY *e = &entries[i];
                printf("ring ts=%llu type=%lu status=0x%08lX x=%ld y=%ld\n",
                    (unsigned long long)e->ts_ms, e->type,
                    (unsigned long)e->status, (long)e->x, (long)e->y);
            }
        } else {
            printf("ring dump failed win32=%lu\n", GetLastError());
        }
        free(buf);
    }

    CloseHandle(h);
    return 0;
}
