/* RtcIo diagnostics: version, queue capacity, full driver ring analysis.
 * Read-only (no injection). Run elevated. Output goes to stdout. */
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
#define RTCIO_RING_SIZE 65536u
#define RING_ENTRY_SIZE 32u

#pragma pack(push, 1)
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

static const char *type_name(ULONG type)
{
    switch (type) {
    case 0: return "INIT";
    case 1: return "INJECT";
    case 2: return "ERROR";
    case 3: return "SCAN";
    case 4: return "REJECT";
    case 5: return "LEARN";
    case 6: return "LOCK";
    default: return "?";
    }
}

static int cmp_entry(const void *a, const void *b)
{
    const MC_RING_ENTRY *ea = (const MC_RING_ENTRY *)a;
    const MC_RING_ENTRY *eb = (const MC_RING_ENTRY *)b;
    if (ea->ts_ms < eb->ts_ms) return -1;
    if (ea->ts_ms > eb->ts_ms) return 1;
    return 0;
}

int main(void)
{
    HANDLE h = CreateFileW(L"\\\\.\\NvvHci", GENERIC_READ | GENERIC_WRITE,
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
            printf("version build=%lu sha=%.16s bytes=%lu\n",
                ver.build_id, ver.text_sha256, ret);
        else
            printf("version failed win32=%lu\n", GetLastError());
    }

    for (int attempt = 0; attempt < 3; ++attempt) {
        RTCIO_QUEUE_CAPACITY cap = {0};
        DWORD ret = 0;
        if (DeviceIoControl(h, IOCTL_RTCIO_QUEUE_CAPACITY, &cap, sizeof(cap),
                &cap, sizeof(cap), &ret, NULL)) {
            printf("queue[%d] free=%lu total=%lu\n", attempt,
                cap.free_capacity, cap.total_capacity);
        } else {
            printf("queue[%d] failed win32=%lu\n", attempt, GetLastError());
        }
        Sleep(50);
    }

    {
        const DWORD bufSize = 8 + RTCIO_RING_SIZE;
        UCHAR *buf = (UCHAR *)calloc(1, bufSize);
        DWORD ret = 0;
        if (!buf) return 2;
        if (!DeviceIoControl(h, IOCTL_RTCIO_RING_DUMP, buf, bufSize,
                buf, bufSize, &ret, NULL)) {
            printf("ring dump failed win32=%lu\n", GetLastError());
            free(buf);
            CloseHandle(h);
            return 3;
        }
        RTCIO_RING_DUMP *dump = (RTCIO_RING_DUMP *)buf;
        ULONG total = dump->valid_bytes / sizeof(MC_RING_ENTRY);
        MC_RING_ENTRY *entries = (MC_RING_ENTRY *)dump->data;
        if (total > RTCIO_RING_SIZE / RING_ENTRY_SIZE)
            total = RTCIO_RING_SIZE / RING_ENTRY_SIZE;
        qsort(entries, total, sizeof(MC_RING_ENTRY), cmp_entry);
        printf("ring valid_bytes=%lu entries=%lu ret=%lu\n",
            dump->valid_bytes, total, ret);
        if (total == 0) { free(buf); CloseHandle(h); return 0; }

        const ULONGLONG t0 = entries[0].ts_ms;
        const ULONGLONG t1 = entries[total - 1].ts_ms;
        printf("ring span_ms=%llu first_ts=%llu last_ts=%llu\n",
            (unsigned long long)(t1 - t0),
            (unsigned long long)t0, (unsigned long long)t1);

        ULONG by_type[8] = {0};
        ULONG inject_ok = 0, inject_other = 0;
        for (ULONG i = 0; i < total; ++i) {
            const MC_RING_ENTRY *e = &entries[i];
            if (e->type < 8) by_type[e->type]++;
            if (e->type == 1) {
                if (e->status == 0) inject_ok++; else inject_other++;
            }
        }
        printf("counts INIT=%lu INJECT=%lu ERROR=%lu SCAN=%lu REJECT=%lu "
               "inject_ok=%lu inject_other=%lu\n",
            by_type[0], by_type[1], by_type[2], by_type[3], by_type[4],
            inject_ok, inject_other);

        printf("---- non-inject entries ----\n");
        ULONG shown = 0;
        for (ULONG i = 0; i < total; ++i) {
            const MC_RING_ENTRY *e = &entries[i];
            if (e->type == 1) continue;
            if (shown++ >= 400) { printf("... truncated\n"); break; }
            printf("+%7llums %-6s status=0x%08lX x=%ld y=%ld pad=%08lx,%08lx\n",
                (unsigned long long)(e->ts_ms - t0), type_name(e->type),
                (unsigned long)e->status, (long)e->x, (long)e->y,
                (unsigned long)e->pad[0], (unsigned long)e->pad[1]);
        }

        /* The stamp of an injected entry is logged in pad[0]. */
        ULONG stamp_zero = 0, stamp_real = 0, stamp_other = 0;
        for (ULONG i = 0; i < total; ++i) {
            const MC_RING_ENTRY *e = &entries[i];
            if (e->type != 1) continue;
            if (e->pad[0] == 0) stamp_zero++;
            else if (e->pad[0] == 0xeac60904UL) stamp_real++;
            else stamp_other++;
        }
        printf("inject stamps: zero=%lu real=%lu other=%lu\n",
            stamp_zero, stamp_real, stamp_other);

        printf("---- gaps > 400 ms ----\n");
        for (ULONG i = 1; i < total; ++i) {
            const ULONGLONG gap = entries[i].ts_ms - entries[i - 1].ts_ms;
            if (gap > 400) {
                printf("gap %llums at +%llums (before %s status=0x%08lX)\n",
                    (unsigned long long)gap,
                    (unsigned long long)(entries[i - 1].ts_ms - t0),
                    type_name(entries[i].type),
                    (unsigned long)entries[i].status);
            }
        }

        printf("---- first 12 and last 12 entries ----\n");
        for (ULONG i = 0; i < total && i < 12; ++i) {
            const MC_RING_ENTRY *e = &entries[i];
            printf("+%7llums %-6s status=0x%08lX x=%ld y=%ld\n",
                (unsigned long long)(e->ts_ms - t0), type_name(e->type),
                (unsigned long)e->status, (long)e->x, (long)e->y);
        }
        for (ULONG i = (total > 12 ? total - 12 : 0); i < total; ++i) {
            const MC_RING_ENTRY *e = &entries[i];
            printf("+%7llums %-6s status=0x%08lX x=%ld y=%ld\n",
                (unsigned long long)(e->ts_ms - t0), type_name(e->type),
                (unsigned long)e->status, (long)e->x, (long)e->y);
        }
        free(buf);
    }

    CloseHandle(h);
    return 0;
}
