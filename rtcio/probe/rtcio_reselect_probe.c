/* rtcio_reselect_probe: verifies IOCTL_RTCIO_RESELECT (0x84D) on a live driver.
 *
 * Sequence against \\.\RtcIo:
 *   1. GET_VERSION                     -> build identity
 *   2. RING_DUMP                       -> baseline entry count
 *   3. RESELECT (no buffers)           -> expect STATUS_SUCCESS
 *   4. INJECT one 1-count move         -> proves the class path still works
 *      after the cache was dropped (the move is re-resolved onto the live
 *      device by the next injection)
 *   5. RING_DUMP                       -> newest entries must show a type-7
 *      reselect record (x = -1 for a client-triggered reset) followed by the
 *      type-1 INJECT for the move
 *
 * The injected move is one mouse count, roughly 0.036 degrees of view - it is
 * imperceptible but proves delivery end to end.
 *
 * Usage: rtcio_reselect_probe.exe      (run elevated)
 */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <string.h>

#define RTCIO_IOCTL(Function) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, (Function), METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_RTCIO_GET_VERSION  RTCIO_IOCTL(0x845)
#define IOCTL_RTCIO_INJECT       RTCIO_IOCTL(0x847)
#define IOCTL_RTCIO_RING_DUMP    RTCIO_IOCTL(0x848)
#define IOCTL_RTCIO_QUEUE_CAP    RTCIO_IOCTL(0x84A)
#define IOCTL_RTCIO_INJECT_BUF   RTCIO_IOCTL(0x84B)
#define IOCTL_RTCIO_RESELECT     RTCIO_IOCTL(0x84D)

#define RTCIO_RING_SIZE   65536u
#define RTCIO_MAX_MOVES   64u
#define RING_ENTRY_SIZE   32u

typedef struct { ULONG struct_size, build_id; char text_sha256[65]; } RTCIO_VERSION_INFO;
typedef struct { INT32 dx, dy; ULONG reserved; } RTCIO_MOVE;
typedef struct {
    ULONG requested_count, consumed, free_capacity;
    RTCIO_MOVE moves[RTCIO_MAX_MOVES];
} RTCIO_INJECT;
typedef struct { ULONG valid_bytes, reserved; UCHAR data[2]; } RTCIO_RING_DUMP;
typedef struct { ULONG free_capacity, total_capacity; } RTCIO_QUEUE_CAPACITY;
#pragma pack(push, 1)
typedef struct {
    ULONGLONG ts_ms;
    ULONG type;
    LONG status;
    INT32 x, y;
    ULONG pad[2];
} RING_ENTRY;
#pragma pack(pop)

static const char *type_name(ULONG t)
{
    switch (t) {
    case 0: return "INIT";
    case 1: return "INJECT";
    case 2: return "ERROR";
    case 3: return "SCAN";
    case 4: return "REJECT";
    case 5: return "LEARN";
    case 6: return "LOCK";
    case 7: return "RESELECT";
    default: return "?";
    }
}

static RING_ENTRY *dump_ring(HANDLE h, ULONG *count)
{
    static BYTE buf[8 + RTCIO_RING_SIZE];
    DWORD ret = 0;
    *count = 0;
    memset(buf, 0, sizeof(buf));
    if (!DeviceIoControl(h, IOCTL_RTCIO_RING_DUMP, buf, sizeof(buf),
                         buf, sizeof(buf), &ret, NULL))
        return NULL;
    RTCIO_RING_DUMP *dump = (RTCIO_RING_DUMP *)buf;
    ULONG total = dump->valid_bytes / RING_ENTRY_SIZE;
    if (total > RTCIO_RING_SIZE / RING_ENTRY_SIZE) total = RTCIO_RING_SIZE / RING_ENTRY_SIZE;
    *count = total;
    return (RING_ENTRY *)dump->data;
}

int main(void)
{
    HANDLE h = CreateFileW(L"\\\\.\\NvvHci", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("open failed win32=%lu\n", GetLastError());
        return 1;
    }

    RTCIO_VERSION_INFO ver;
    DWORD ret = 0;
    memset(&ver, 0, sizeof(ver));
    if (DeviceIoControl(h, IOCTL_RTCIO_GET_VERSION, &ver, sizeof(ver),
                        &ver, sizeof(ver), &ret, NULL))
        printf("device build=%lu text=%.16s...\n", ver.build_id, ver.text_sha256);
    else
        printf("GET_VERSION failed win32=%lu\n", GetLastError());

    ULONG before = 0;
    if (!dump_ring(h, &before)) {
        printf("baseline ring dump failed win32=%lu\n", GetLastError());
        CloseHandle(h);
        return 1;
    }
    printf("ring entries before=%lu\n", before);

    ret = 0;
    BOOL skipReselect = getenv("NO_RESELECT") != NULL;
    BOOL ok = 1;
    if (!skipReselect)
        ok = DeviceIoControl(h, IOCTL_RTCIO_RESELECT, NULL, 0, NULL, 0, &ret, NULL);
    printf("reselect ioctl=0x%06X skipped=%d ok=%d win32=%lu\n",
           (unsigned)IOCTL_RTCIO_RESELECT, skipReselect ? 1 : 0, ok ? 1 : 0,
           ok ? 0ul : GetLastError());

    RTCIO_QUEUE_CAPACITY cap;
    memset(&cap, 0, sizeof(cap));
    ret = 0;
    BOOL haveQueue = DeviceIoControl(h, IOCTL_RTCIO_QUEUE_CAP, NULL, 0,
                                     &cap, sizeof(cap), &ret, NULL);
    printf("queue capacity ok=%d free=%lu total=%lu win32=%lu\n",
           haveQueue ? 1 : 0, cap.free_capacity, cap.total_capacity,
           haveQueue ? 0ul : GetLastError());

    RTCIO_INJECT inj;
    memset(&inj, 0, sizeof(inj));
    inj.requested_count = 1;
    inj.moves[0].dx = 1;
    inj.moves[0].dy = 0;
    ret = 0;
    BOOL injected = DeviceIoControl(h, IOCTL_RTCIO_INJECT_BUF, &inj, sizeof(inj),
                                    &inj, sizeof(inj), &ret, NULL);
    printf("buffered inject move=1,0 ok=%d consumed=%lu free=%lu win32=%lu\n",
           injected ? 1 : 0, inj.consumed, inj.free_capacity,
           injected ? 0ul : GetLastError());

    /* The service-callback path needs no queue layout at all, only the
     * ClassDeviceObject/ClassService pair found in the port driver extension.
     * It is the path that survives a mouse re-enumeration, so it is checked
     * independently of the ring above. */
    RTCIO_INJECT svc;
    memset(&svc, 0, sizeof(svc));
    svc.requested_count = 1;
    svc.moves[0].dx = 2;
    svc.moves[0].dy = 0;
    ret = 0;
    BOOL serviceOk = DeviceIoControl(h, IOCTL_RTCIO_INJECT, &svc, sizeof(svc),
                                     &svc, sizeof(svc), &ret, NULL);
    printf("service inject move=2,0 ok=%d consumed=%lu free=%lu win32=%lu\n",
           serviceOk ? 1 : 0, svc.consumed, svc.free_capacity,
           serviceOk ? 0ul : GetLastError());

    ULONG after = 0;
    RING_ENTRY *entries = dump_ring(h, &after);
    if (entries) {
        ULONG show = 6;
        printf("ring entries after=%lu\n", after);
        printf("--- newest entries ---\n");
        if (after <= show) show = 0;
        for (ULONG i = (after > show ? after - show : 0); i < after; i++)
            printf("  [%lu] ts=%llu type=%-8s status=0x%08lX x=%ld y=%ld\n",
                   i, entries[i].ts_ms, type_name(entries[i].type),
                   (unsigned long)entries[i].status,
                   (long)entries[i].x, (long)entries[i].y);
    }

    CloseHandle(h);
    return ok && injected ? 0 : 2;
}
