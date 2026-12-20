/* RtcIo probe v2: VERSION, PROBE, 200x MOVE with per-move latency, ring dump. */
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
#define IOCTL_RTCIO_PROBE            RTCIO_IOCTL(0x84E)
#define IOCTL_RTCIO_MOVE             RTCIO_IOCTL(0x84F)
#define IOCTL_RTCIO_STATS            RTCIO_IOCTL(0x851)

#define RTCIO_ABI_VERSION   3u
#define RTCIO_BUILD_ID      4102u
#define RTCIO_MOVE_MAGIC    0x4D565752u
#define RTCIO_MAX_MOVES     64u
#define RTCIO_RING_SIZE     65536u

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

typedef struct {
    ULONG  magic;
    ULONG  abi_version;
    ULONG  build_id;
    ULONG  generation;
    LONG   dx;
    LONG   dy;
    ULONG  flags;
    USHORT buttons;
    USHORT pad0;
    ULONG  seq;
    ULONG  reserved;
} RTCIO_MOVE_IN;

typedef struct {
    ULONG consumed;
    ULONG ntstatus;
    ULONG latency_us;
    ULONG queue_depth;
} RTCIO_MOVE_OUT;

typedef struct {
    ULONG  generation;
    ULONG  abi_version;
    ULONG  build_id;
    USHORT unit_id;
    USHORT device_flags;
    ULONG  refcount;
} RTCIO_PROBE_OUT;

typedef struct {
    ULONG attempts;
    ULONG delivered;
    ULONG dropped;
    ULONG overruns;
    ULONG probe_count;
    ULONG probe_fail;
    ULONG last_status;
    ULONG last_latency_us;
} RTCIO_STATS;
#pragma pack(pop)

static int cmp_entry(const void *a, const void *b) {
    const MC_RING_ENTRY *ea = (const MC_RING_ENTRY *)a;
    const MC_RING_ENTRY *eb = (const MC_RING_ENTRY *)b;
    if (ea->ts_ms < eb->ts_ms) return -1;
    if (ea->ts_ms > eb->ts_ms) return 1;
    return 0;
}

static void print_usage(const char *prog) {
    printf("usage: %s [probe] [move] [inject] [ring]\n"
           "  probe       — PROBE then 200x MOVE (1 ms intervals)\n"
           "  move        — alias for probe\n"
           "  inject      — 3x legacy INJECT_BUFFERED (compat check)\n"
           "  ring        — ring dump (last 60 entries)\n"
           "  (no args)   — VERSION + QUEUE_CAPACITY + ring\n",
           prog);
}

int main(int argc, char **argv) {
    HANDLE h = CreateFileW(L"\\\\.\\NvvHci", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("open failed win32=%lu\n", GetLastError());
        return 1;
    }

    const int want_probe  = argc < 2 || (argc >= 2 &&
        (strcmp(argv[1], "probe") == 0 || strcmp(argv[1], "move") == 0));
    const int want_inject = argc >= 2 && strcmp(argv[1], "inject") == 0;
    const int want_ring   = argc < 2  || (argc >= 2 && strcmp(argv[1], "ring") == 0)
                                       || (argc >= 2 && strcmp(argv[1], "probe") == 0)
                                       || (argc >= 2 && strcmp(argv[1], "move") == 0);

    /* VERSION */
    {
        RTCIO_VERSION_INFO ver = {0};
        DWORD ret = 0;
        if (DeviceIoControl(h, IOCTL_RTCIO_GET_VERSION, &ver, sizeof(ver),
                &ver, sizeof(ver), &ret, NULL))
            printf("version build=%lu sha=%.12s\n", ver.build_id, ver.text_sha256);
        else
            printf("version failed win32=%lu\n", GetLastError());
    }

    /* QUEUE_CAPACITY */
    {
        RTCIO_QUEUE_CAPACITY cap = {0};
        DWORD ret = 0;
        if (DeviceIoControl(h, IOCTL_RTCIO_QUEUE_CAPACITY, &cap, sizeof(cap),
                &cap, sizeof(cap), &ret, NULL))
            printf("queue free=%lu total=%lu\n", cap.free_capacity, cap.total_capacity);
        else
            printf("queue capacity failed win32=%lu\n", GetLastError());
    }

    /* PROBE + 200x MOVE */
    if (want_probe) {
        RTCIO_PROBE_OUT probe = {0};
        probe.abi_version = RTCIO_ABI_VERSION;
        probe.build_id = RTCIO_BUILD_ID;
        DWORD ret = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_RTCIO_PROBE, &probe, sizeof(probe),
            &probe, sizeof(probe), &ret, NULL);
        if (!ok) {
            /* Driver returns STATUS_NOT_FOUND when the ClassService self-test
             * fails (consumed != 1): the MouClass pointer is dead.  Exit
             * non-zero so callers can detect a failed probe in scripts. */
            printf("PROBE failed win32=%lu (self-test dead or driver error)\n",
                   GetLastError());
            CloseHandle(h);
            return 1;
        }
        printf("PROBE gen=%lu abi=%lu build=%lu unit=%u flags=0x%04X refcount=%lu\n",
            probe.generation, probe.abi_version, probe.build_id,
            probe.unit_id, probe.device_flags, probe.refcount);

        printf("MOVE 200x (dx=1, 1 ms interval):\n");
        ULONG total_latency = 0, ok_count = 0, fail_count = 0;
        ULONG gen = probe.generation;

        for (int n = 0; n < 200; n++) {
            RTCIO_MOVE_IN  mi = {0};
            RTCIO_MOVE_OUT mo = {0};
            mi.magic       = RTCIO_MOVE_MAGIC;
            mi.abi_version = RTCIO_ABI_VERSION;
            mi.build_id    = RTCIO_BUILD_ID;
            mi.generation  = gen;
            mi.dx          = 1;
            mi.dy          = 0;
            mi.seq         = (ULONG)n;

            DWORD mret = 0;
            BOOL mok = DeviceIoControl(h, IOCTL_RTCIO_MOVE,
                &mi, sizeof(mi), &mo, sizeof(mo), &mret, NULL);
            const DWORD werr = mok ? 0 : GetLastError();

            printf("  [%03d] ok=%d consumed=%lu ntstatus=0x%08lX "
                   "latency_us=%lu queue_depth=%lu win32=%lu\n",
                n, mok ? 1 : 0, mo.consumed, mo.ntstatus,
                mo.latency_us, mo.queue_depth, werr);

            if (mok && mo.consumed > 0) {
                total_latency += mo.latency_us;
                ok_count++;
            } else {
                fail_count++;
                /* Generation mismatch (STATUS_REVISION_MISMATCH = 0xC0000059):
                 * re-probe to get the new generation token. */
                if (!mok && werr == ERROR_REVISION_MISMATCH) {
                    RTCIO_PROBE_OUT reprobe = {0};
                    reprobe.abi_version = RTCIO_ABI_VERSION;
                    reprobe.build_id = RTCIO_BUILD_ID;
                    DWORD rret = 0;
                    if (DeviceIoControl(h, IOCTL_RTCIO_PROBE, &reprobe,
                            sizeof(reprobe), &reprobe, sizeof(reprobe), &rret, NULL)) {
                        gen = reprobe.generation;
                        printf("  [%03d] re-probed gen=%lu\n", n, gen);
                    }
                }
            }
            Sleep(1);
        }
        printf("MOVE summary: ok=%lu fail=%lu avg_latency_us=%lu\n",
            ok_count, fail_count,
            ok_count ? total_latency / ok_count : 0UL);

        /* STATS */
        {
            RTCIO_STATS st = {0};
            DWORD sret = 0;
            if (DeviceIoControl(h, IOCTL_RTCIO_STATS, &st, sizeof(st),
                    &st, sizeof(st), &sret, NULL))
                printf("stats attempts=%lu delivered=%lu dropped=%lu overruns=%lu "
                       "probe_count=%lu probe_fail=%lu last_status=0x%08lX "
                       "last_latency_us=%lu\n",
                    st.attempts, st.delivered, st.dropped, st.overruns,
                    st.probe_count, st.probe_fail, st.last_status, st.last_latency_us);
            else
                printf("stats failed win32=%lu\n", GetLastError());
        }
    }

    /* Legacy INJECT_BUFFERED */
    if (want_inject) {
        for (int n = 0; n < 3; n++) {
            RTCIO_INJECT inj = {0};
            DWORD ret = 0;
            inj.requested_count = 1;
            inj.moves[0].dx = (n == 0) ? 2 : -2;
            inj.moves[0].dy = 0;
            BOOL ok = DeviceIoControl(h, IOCTL_RTCIO_INJECT_BUFFERED,
                &inj, sizeof(inj), &inj, sizeof(inj), &ret, NULL);
            printf("inject[%d] ok=%d win32=%lu consumed=%lu free=%lu\n",
                n, ok ? 1 : 0, ok ? 0UL : GetLastError(),
                inj.consumed, inj.free_capacity);
            Sleep(40);
        }
    }

    /* Ring dump */
    if (want_ring) {
        const DWORD bufSize = 8 + RTCIO_RING_SIZE;
        UCHAR *buf = (UCHAR *)calloc(1, bufSize);
        DWORD ret = 0;
        if (!buf) { CloseHandle(h); return 2; }
        if (DeviceIoControl(h, IOCTL_RTCIO_RING_DUMP, buf, bufSize,
                buf, bufSize, &ret, NULL)) {
            RTCIO_RING_DUMP *dump = (RTCIO_RING_DUMP *)buf;
            ULONG total = dump->valid_bytes / sizeof(MC_RING_ENTRY);
            MC_RING_ENTRY *entries = (MC_RING_ENTRY *)dump->data;
            printf("ring valid_bytes=%lu entries=%lu\n", dump->valid_bytes, total);
            if (total > 4096) total = 4096;
            qsort(entries, total, sizeof(MC_RING_ENTRY), cmp_entry);
            ULONG start = total > 60 ? total - 60 : 0;
            for (ULONG i = 0; i < total; i++) {
                const MC_RING_ENTRY *e = &entries[i];
                if (e->type == 8) {
                    USHORT offsets[6] = {};
                    ULONG packed[3] = {
                        (ULONG)e->y, e->pad[0], e->pad[1]
                    };
                    ULONG count = (ULONG)e->x;
                    if (count > 6) count = 6;
                    memcpy(offsets, packed, count * sizeof(offsets[0]));
                    printf("scan-reject depth=%ld offsets=", (long)e->status);
                    for (ULONG n = 0; n < count; n++)
                        printf("%s0x%04X", n ? "," : "", offsets[n]);
                    putchar('\n');
                    continue;
                }
                if (e->type == 9) {
                    wchar_t chunk[7] = {};
                    ULONG packed[3] = {
                        (ULONG)e->y, e->pad[0], e->pad[1]
                    };
                    memcpy(chunk, packed, sizeof(packed));
                    printf("scan-name depth=%ld char-offset=%ld chunk=%ls\n",
                        (long)e->status, (long)e->x, chunk);
                    continue;
                }
                if (i < start) continue;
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
