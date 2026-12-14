/* rr_mem.c - RtcIo (RTCIO build 4089) IOCTL transport and target-module lookup.
 *
 * The signed nvvhci.sys image exposes \Device\RtcIo and the RTCIO_IOCTL set.
 * Every request is a packed 4096-byte RTCIO_CMD exchanged through
 * METHOD_BUFFERED: the operation result lives in cmd->status, not in the IRP
 * status, so each call checks both. Target process reads require the PID to be
 * registered first (REGISTER_PID allowlist) and are limited to the size of
 * RTCIO_CMD.reserved (4040 bytes); larger reads are chunked here.
 *
 * The driver has no write, region-query, remote-alloc, thread-context or
 * process-hide operation. Those entry points remain in rr_mem.h so the rest of
 * the source keeps compiling, but they report failure. rr_write_available()
 * lets callers and the menu mark write-dependent features as unavailable.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <winternl.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "rr_mem.h"

/* ---- RtcIo ABI (mirror of rtcio/rtcio_abi.h, user mode) ------------------ */

#define RTCIO_BUILD_ID      4089u   /* signed nvvhci.sys build we speak to   */
#define RTCIO_CMD_MAX       4096u
#define RTCIO_RESERVED_MAX  (RTCIO_CMD_MAX - 56u)   /* 4040 bytes            */

#define RTCIO_CTL(f) \
    ((ULONG)CTL_CODE(FILE_DEVICE_UNKNOWN, (f), METHOD_BUFFERED, FILE_ANY_ACCESS))
#define IOCTL_RTCIO_READ        RTCIO_CTL(0x841)
#define IOCTL_RTCIO_BASE        RTCIO_CTL(0x842)
#define IOCTL_RTCIO_MODULES     RTCIO_CTL(0x843)
#define IOCTL_RTCIO_REGISTER    RTCIO_CTL(0x844)
#define IOCTL_RTCIO_VERSION     RTCIO_CTL(0x845)
#define IOCTL_RTCIO_INJECT      RTCIO_CTL(0x847)
#define IOCTL_RTCIO_QUEUE_CAP   RTCIO_CTL(0x84A)
#define IOCTL_RTCIO_INJECT_BUF  RTCIO_CTL(0x84B)
#define IOCTL_RTCIO_RESELECT    RTCIO_CTL(0x84D)

#pragma pack(push, 1)
typedef struct {
    ULONG      op;
    ULONG      pid;
    ULONGLONG  src;
    ULONGLONG  dst;
    ULONGLONG  size;
    LONG       status;
    ULONGLONG  base;
    ULONGLONG  image_size;
    ULONG      status2;
    unsigned char reserved[RTCIO_RESERVED_MAX];
} RTCIO_CMD;

typedef struct {
    ULONGLONG base;
    ULONG     size;
    char      name[64];
} RTCIO_MOD_ENTRY;

typedef struct {
    ULONG struct_size;
    ULONG build_id;
    char  text_sha256[65];
} RTCIO_VERSION_INFO;

/* MouClass injection packets. dx/dy are relative counts; the driver copies them
 * into MOUSE_INPUT_DATA.LastX/LastY with MOUSE_MOVE_RELATIVE set. */
typedef struct {
    INT32 dx;
    INT32 dy;
    ULONG reserved;
} RTCIO_MOVE;

typedef struct {
    ULONG       requested_count;
    ULONG       consumed;
    ULONG       free_capacity;
    RTCIO_MOVE  moves[64];
} RTCIO_INJECT;

typedef struct {
    ULONG free_capacity;
    ULONG total_capacity;
} RTCIO_QUEUE_CAPACITY;
#pragma pack(pop)

#define RTCIO_MOD_MAX (int)(RTCIO_RESERVED_MAX / sizeof(RTCIO_MOD_ENTRY))  /* 53 */
#define READ_CHUNK    ((size_t)RTCIO_RESERVED_MAX)                         /* 4040 */

typedef NTSTATUS (WINAPI* fNtCF)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK,
                                 PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
typedef NTSTATUS (WINAPI* fNtDIOC)(HANDLE, HANDLE, PIO_APC_ROUTINE, PVOID, PIO_STATUS_BLOCK,
                                   ULONG, PVOID, ULONG, PVOID, ULONG);
typedef NTSTATUS (WINAPI* fNtQIP)(HANDLE, UINT, PVOID, ULONG, PULONG);

static HANDLE   g_dev    = NULL;
static fNtDIOC  g_pdioc  = NULL;
static uint64_t g_peb    = 0;
static ULONG    g_build  = 0;      /* build reported by GET_VERSION          */
static int      g_build_checked = 0;

/* Region queries and the optional write fallback need a real process handle;
 * both cache it and drop it when the attachment changes. Creation and close are
 * serialised: scanning threads query regions from several threads at once. */
static HANDLE   g_query  = NULL;
static uint32_t g_query_pid = 0;
static int      g_query_failed = 0;
/* Address up to which a failed readability probe suppresses further probes. */
static uint64_t g_probe_miss_end = 0;
/* Last negative operation status reported by the driver (NTSTATUS as a long). */
static long     g_last_error = 0;

static INIT_ONCE       g_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_lock;

static BOOL CALLBACK lock_init(PINIT_ONCE once, PVOID param, PVOID* ctx) {
    (void)once; (void)param; (void)ctx;
    InitializeCriticalSection(&g_lock);
    return TRUE;
}
static void lock_acquire(void) {
    InitOnceExecuteOnce(&g_lock_once, lock_init, NULL, NULL);
    EnterCriticalSection(&g_lock);
}
static void lock_release(void) { LeaveCriticalSection(&g_lock); }

/* Small-read status belongs to the calling thread: roster scanning and frame
 * sampling run concurrently and must not overwrite one another's result. */
static __declspec(thread) int g_ok = 0;

/* PID allowlist bookkeeping (see ensure_registered). */
static uint32_t g_registered_pid = 0;
static uint32_t g_reg_refused_pid = 0;

/* MouClass injection path: 0 unprobed, 1 service callback, 2 input queue,
 * -1 parked (re-probed after a 2 s pause). See the injection section. */
static int   g_inject_path = 0;
static DWORD g_inject_service_retry_at = 0;
static int   g_inject_capable = -1; /* -1 unknown, 0 unavailable, 1 queue ready */
static DWORD g_inject_retry_at = 0;
static volatile long g_inject_moves = 0;

uint32_t g_rr_pid = 0;

static volatile long g_calls = 0;
static volatile long g_bytes = 0;

long rr_stat_calls(void) { return g_calls; }
long rr_stat_bytes(void) { return g_bytes; }
void rr_stat_reset(void) { g_calls = 0; g_bytes = 0; }

/* ---- Device ------------------------------------------------------------- */

static void close_process_handles(void) {
    lock_acquire();
    if (g_query && g_query != INVALID_HANDLE_VALUE) CloseHandle(g_query);
    g_query = NULL;
    g_query_pid = 0;
    g_query_failed = 0;
    g_probe_miss_end = 0;
    g_registered_pid = 0;
    g_reg_refused_pid = 0;
    lock_release();
}

static HANDLE nt_open(const wchar_t* path, fNtCF pCF) {
    UNICODE_STRING un;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK ios;
    HANDLE h = NULL;

    un.Buffer = (PWSTR)path;
    un.Length = (USHORT)(wcslen(path) * 2);
    un.MaximumLength = (USHORT)(un.Length + 2);
    InitializeObjectAttributes(&oa, &un, 0, NULL, NULL);
    NTSTATUS st = pCF(&h, GENERIC_READ | GENERIC_WRITE, &oa, &ios, NULL, 0,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, 0, NULL, 0);
    if (st < 0 || !h || h == INVALID_HANDLE_VALUE) return NULL;
    return h;
}

static int open_device(void) {
    if (g_dev == INVALID_HANDLE_VALUE) g_dev = NULL;
    if (g_dev) return 1;

    HMODULE nd = GetModuleHandleW(L"ntdll.dll");
    fNtCF pCF = (fNtCF)GetProcAddress(nd, "NtCreateFile");
    if (!pCF) return 0;

    g_dev = nt_open(L"\\Device\\RtcIo", pCF);
    if (!g_dev) g_dev = nt_open(L"\\??\\RtcIo", pCF);
    if (!g_dev) {
        /* Win32 alias, present while the driver keeps \DosDevices\RtcIo. */
        HANDLE h = CreateFileA("\\\\.\\RtcIo", GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, 0, NULL);
        if (h && h != INVALID_HANDLE_VALUE) g_dev = h;
    }
    return g_dev != NULL;
}

/* One RTCIO_CMD exchange. Returns the operation status: the driver reports
 * most failures inside the packet while the IRP itself completes successfully. */
static long drv_cmd(ULONG code, RTCIO_CMD* cmd) {
    IO_STATUS_BLOCK ios;
    long result;
    if (!g_dev || !g_pdioc) return -1;
    memset(&ios, 0, sizeof(ios));
    NTSTATUS st = g_pdioc(g_dev, NULL, NULL, NULL, &ios, code,
                          cmd, RTCIO_CMD_MAX, cmd, RTCIO_CMD_MAX);
    g_calls++;
    if (st < 0) result = (long)st;
    else if (ios.Status < 0) result = (long)ios.Status;
    else result = (long)cmd->status;
    if (result < 0) g_last_error = result;
    return result;
}

static int read_version(void) {
    RTCIO_VERSION_INFO vi;
    IO_STATUS_BLOCK ios;

    memset(&vi, 0, sizeof(vi));
    memset(&ios, 0, sizeof(ios));
    NTSTATUS st = g_pdioc(g_dev, NULL, NULL, NULL, &ios, IOCTL_RTCIO_VERSION,
                          &vi, (ULONG)sizeof(vi), &vi, (ULONG)sizeof(vi));
    g_calls++;
    if (st < 0 || ios.Status < 0 || ios.Information < sizeof(ULONG) * 2) return 0;
    g_build = vi.build_id;
    return g_build != 0;
}

static int register_pid(uint32_t pid) {
    RTCIO_CMD cmd;
    if (!g_dev || !g_pdioc || !pid) return 0;
    memset(&cmd, 0, sizeof(cmd));
    cmd.pid = pid;
    if (drv_cmd(IOCTL_RTCIO_REGISTER, &cmd) < 0) {
        g_reg_refused_pid = pid;
        return 0;
    }
    g_registered_pid = pid;
    g_reg_refused_pid = 0;
    return 1;
}

/* READ is the only operation gated by the driver's PID allowlist, and callers
 * can set the target PID without going through rr_attach(), so registration is
 * also attempted here. A refusal is remembered: the allowlist holds 16 entries
 * per service lifetime and retrying a full list on every read would add one
 * useless IOCTL per chunk. */
static int ensure_registered(uint32_t pid) {
    if (!pid) return 0;
    if (g_registered_pid == pid) return 1;
    if (g_reg_refused_pid == pid) return 0;
    return register_pid(pid);
}

int rr_drv_open(void) {
    if (rr_drv_ready()) return 1;
    if (!open_device()) return 0;
    g_pdioc = (fNtDIOC)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                     "NtDeviceIoControlFile");
    if (!g_pdioc) { rr_drv_close(); return 0; }
    close_process_handles();
    if (!g_build_checked) {
        /* A missing or failing GET_VERSION is not fatal: READ still works on
         * early images. A build mismatch is reported through rr_drv_build(). */
        g_build_checked = read_version();
    }
    if (g_rr_pid) register_pid(g_rr_pid);
    return 1;
}

void rr_drv_close(void) {
    if (g_dev && g_dev != INVALID_HANDLE_VALUE) CloseHandle(g_dev);
    g_dev = NULL;
    g_pdioc = NULL;
    g_peb = 0;
    g_ok = 0;
    g_inject_path = 0;
    g_inject_service_retry_at = 0;
    g_inject_capable = -1;
    close_process_handles();
}

int rr_drv_live(void) { return g_ok; }

int rr_drv_ready(void) { return (g_dev && g_dev != INVALID_HANDLE_VALUE && g_pdioc) ? 1 : 0; }

unsigned rr_drv_build(void) { return (unsigned)g_build; }

/* Last negative status from the driver. 0xC0000022 (ACCESS_DENIED) means the
 * PID is not in the allowlist, which happens once its 16 slots are used up;
 * the driver has no removal call, so restarting the service clears it. */
long rr_drv_last_error(void) { return g_last_error; }

/* ---- Read --------------------------------------------------------------- */

static int read_chunk(uint64_t addr, void* out, size_t n) {
    RTCIO_CMD cmd;
    if (n == 0 || n > READ_CHUNK) return 0;
    if (!ensure_registered(g_rr_pid)) return 0;
    memset(&cmd, 0, sizeof(cmd));
    cmd.pid  = g_rr_pid;
    cmd.src  = addr;
    cmd.size = (ULONGLONG)n;
    if (drv_cmd(IOCTL_RTCIO_READ, &cmd) < 0) return 0;
    memcpy(out, cmd.reserved, n);
    g_bytes += (long)n;
    return 1;
}

/* Read any length by splitting on the driver's 4040-byte reply budget. The
 * whole span must succeed: a partial copy is treated as a failed read so a
 * page can never be mistaken for stale bytes. */
static int read_range(uint64_t addr, void* out, size_t n) {
    uint8_t* p = (uint8_t*)out;
    size_t done = 0;
    while (done < n) {
        size_t want = n - done;
        if (want > READ_CHUNK) want = READ_CHUNK;
        if (!read_chunk(addr + done, p + done, want)) return 0;
        done += want;
    }
    return 1;
}

int rr_read(uint64_t addr, void* out, size_t n) {
    g_ok = 0;
    if (!rr_drv_ready() || !out || n == 0) return 0;
    if (addr == 0 || addr >= 0x7FFFFFFF0000ULL) return 0;
    if (n > 0x1000000u) return 0;   /* keep a single request bounded */
    if (!read_range(addr, out, n)) return 0;
    g_ok = 1;
    return 1;
}

/* ---- Batch -------------------------------------------------------------- */

#define BATCH_MAX        64
#define BATCH_GROUP_MAX  (size_t)0x400000u   /* 4 MiB scratch cap */
#define BATCH_MIN_SCRATCH (size_t)0x40000u

static __declspec(thread) uint8_t* g_scratch;
static __declspec(thread) size_t   g_scratch_cap;

static uint8_t* scratch_get(size_t need) {
    if (need > BATCH_GROUP_MAX) return NULL;
    if (g_scratch_cap >= need) return g_scratch;
    size_t cap = need < BATCH_MIN_SCRATCH ? BATCH_MIN_SCRATCH : need;
    uint8_t* p = (uint8_t*)realloc(g_scratch, cap);
    if (!p) return NULL;
    g_scratch = p;
    g_scratch_cap = cap;
    return p;
}

/* Contiguous items are merged into one range read, then split back into the
 * caller's destinations. The driver bills one IOCTL per 4040 bytes either way,
 * but merging keeps the request count at the minimum for page runs. */
long g_batch_status = 0, g_batch_info = 0, g_batch_expected = 0;

int rr_read_batch(RR_RD_REQ* items, int n) {
    int ok = 0, i;
    g_batch_status = 0;
    g_batch_info = 0;
    g_batch_expected = 0;

    if (!rr_drv_ready() || !items || n <= 0) return 0;
    if (n > BATCH_MAX) n = BATCH_MAX;

    for (i = 0; i < n; ++i) g_batch_expected += (long)items[i].size;

    i = 0;
    while (i < n) {
        int j = i + 1;
        size_t total = items[i].size;
        uint64_t next = items[i].addr + items[i].size;

        while (j < n) {
            if (items[j].size == 0 || items[j].addr != next) break;
            if (total + items[j].size > BATCH_GROUP_MAX) break;
            total += items[j].size;
            next = items[j].addr + items[j].size;
            ++j;
        }

        if (j - i > 1) {
            uint8_t* buf = scratch_get(total);
            if (buf && read_range(items[i].addr, buf, total)) {
                size_t off = 0;
                for (int k = i; k < j; ++k) {
                    if (items[k].size) memcpy(items[k].dst, buf + off, items[k].size);
                    off += items[k].size;
                    ++ok;
                }
                g_batch_info += (long)total;
                i = j;
                continue;
            }
        }

        if (items[i].size && items[i].dst &&
            rr_read(items[i].addr, items[i].dst, items[i].size)) {
            ++ok;
            g_batch_info += (long)items[i].size;
        }
        ++i;
    }

    g_batch_status = ok > 0 ? 1 : -1;
    return ok > 0 ? ok : -1;
}

/* ---- Write (not offered by RTCIO 4089) ---------------------------------- */

/* The signed image has no write operation. Flip RR_WRITE_FALLBACK to 1 to try
 * OpenProcess + WriteProcessMemory instead; protected targets strip the rights,
 * so it fails closed and the caller keeps its "not applied" path. */
#ifndef RR_WRITE_FALLBACK
#define RR_WRITE_FALLBACK 0
#endif

int rr_write_available(void) { return RR_WRITE_FALLBACK ? 1 : 0; }

#if RR_WRITE_FALLBACK
static HANDLE g_write = NULL;
static uint32_t g_write_pid = 0;

static void close_write_handle(void) {
    lock_acquire();
    if (g_write) { CloseHandle(g_write); g_write = NULL; g_write_pid = 0; }
    lock_release();
}

static HANDLE write_handle(void) {
    HANDLE h;
    lock_acquire();
    if (!(g_write && g_write_pid == g_rr_pid)) {
        if (g_write) { CloseHandle(g_write); g_write = NULL; g_write_pid = 0; }
        h = g_rr_pid ? OpenProcess(PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_VM_READ,
                                   FALSE, g_rr_pid) : NULL;
        if (h) { g_write = h; g_write_pid = g_rr_pid; }
    }
    h = g_write;
    lock_release();
    return h;
}
#endif

int rr_write(uint64_t addr, const void* in, size_t n) {
#if RR_WRITE_FALLBACK
    SIZE_T written = 0;
    HANDLE h;
    if (!addr || !in || n == 0 || n > 0x1000000u) return 0;
    h = write_handle();
    if (!h) return 0;
    if (!WriteProcessMemory(h, (LPVOID)(uintptr_t)addr, in, n, &written)) return 0;
    g_bytes += (long)written;
    return written == n;
#else
    (void)addr; (void)in; (void)n;
    return 0;
#endif
}

int rr_ok(void) { return g_ok; }

/* ---- Mouse injection (MouClass) ----------------------------------------- */

/* The signed image can push relative mouse reports straight into the mouse
 * class driver: MOUSE_INPUT_DATA with MOUSE_MOVE_RELATIVE, last X/Y set to the
 * requested delta and no buttons. Two paths exist:
 *
 *   INJECT        calls the class service callback (MouseClassServiceCallback)
 *                 once per move, synchronously.
 *   INJECT_BUFFERED
 *                 writes the packets into the class driver's own input queue,
 *                 completing any pending read IRP, with a stale-device retry.
 *
 * The service path is tried first; when the driver has no class service
 * attached (mouse stack not enumerated yet) it falls back to the buffered path,
 * and if neither works the path is parked and re-probed every two seconds.
 * Nothing here is a memory write, so this works on the read-only image.
 */
#define RTCIO_INJECT_MOVES 64
#define INJECT_SERVICE     1
#define INJECT_BUFFERED    2
#define NTSTATUS_NOT_FOUND      ((int)0xC0000225L) /* STATUS_NOT_FOUND */
#define NTSTATUS_INVALID_REQ    ((int)0xC0000010L)

long rr_stat_injected(void) { return g_inject_moves; }

/* Returns consumed count, 0 when accepted but nothing delivered, or a negative
 * NTSTATUS. */
static int inject_call(int path, RTCIO_INJECT* inj) {
    IO_STATUS_BLOCK ios;
    ULONG code = path == INJECT_SERVICE ? IOCTL_RTCIO_INJECT : IOCTL_RTCIO_INJECT_BUF;
    NTSTATUS st;

    if (!g_dev || !g_pdioc) return -1;
    inj->consumed = 0;
    inj->free_capacity = 0;
    memset(&ios, 0, sizeof(ios));
    st = g_pdioc(g_dev, NULL, NULL, NULL, &ios, code,
                 inj, (ULONG)sizeof(*inj), inj, (ULONG)sizeof(*inj));
    g_calls++;
    if (st < 0) { g_last_error = (long)st; return (int)st; }
    if (ios.Status < 0) { g_last_error = (long)ios.Status; return (int)ios.Status; }
    return (int)inj->consumed;
}

int rr_drv_inject_moves(RR_MOVE* moves, int count) {
    RTCIO_INJECT inj;
    int i, rc;

    if (!moves || count <= 0 || !rr_drv_ready()) return 0;
    if (count > RTCIO_INJECT_MOVES) count = RTCIO_INJECT_MOVES;

    if (g_inject_path < 0) {
        if ((DWORD)(GetTickCount() - g_inject_retry_at) < 2000u) return 0;
        g_inject_path = 0;
    }
    if (g_inject_path == 0) g_inject_path = INJECT_SERVICE;

    memset(&inj, 0, sizeof(inj));
    inj.requested_count = (ULONG)count;
    for (i = 0; i < count; ++i) {
        inj.moves[i].dx = moves[i].dx;
        inj.moves[i].dy = moves[i].dy;
    }

    if (g_inject_path == INJECT_SERVICE) {
        rc = inject_call(INJECT_SERVICE, &inj);
        if (rc > 0) { g_inject_moves += rc; g_inject_capable = 1; return rc; }
        if (rc == 0) return 0;              /* queue momentarily full */
        /* Only a missing class service means the path itself is wrong. A full
         * queue or a busy spinlock is transient and must not switch paths. */
        if (rc != NTSTATUS_NOT_FOUND && rc != NTSTATUS_INVALID_REQ) return 0;
        g_inject_path = INJECT_BUFFERED;
    } else if ((DWORD)(GetTickCount() - g_inject_service_retry_at) >= 2000u) {
        /* The callback/class-device pair is re-created with the mouse stack, so
         * the ring path must not be a one-way trip: probe the service callback
         * again every two seconds and move back once it answers. */
        g_inject_service_retry_at = GetTickCount();
        rc = inject_call(INJECT_SERVICE, &inj);
        if (rc > 0) {
            g_inject_path = INJECT_SERVICE;
            g_inject_moves += rc;
            g_inject_capable = 1;
            return rc;
        }
    }

    rc = inject_call(INJECT_BUFFERED, &inj);
    if (rc > 0) { g_inject_moves += rc; g_inject_capable = 1; return rc; }
    if (rc != 0) {
        g_inject_path = -1;
        g_inject_capable = 0;
        g_inject_retry_at = GetTickCount();
        return 0;
    }
    return 0;
}

int rr_drv_inject_move(int32_t dx, int32_t dy) {
    RR_MOVE m;
    m.dx = dx;
    m.dy = dy;
    return rr_drv_inject_moves(&m, 1) > 0;
}

int rr_drv_inject_probe(void) {
    RTCIO_QUEUE_CAPACITY capacity;
    IO_STATUS_BLOCK ios;
    NTSTATUS st;
    if (!rr_drv_ready()) { g_inject_capable = 0; return 0; }
    memset(&capacity, 0, sizeof(capacity));
    memset(&ios, 0, sizeof(ios));
    st = g_pdioc(g_dev, NULL, NULL, NULL, &ios, IOCTL_RTCIO_QUEUE_CAP,
                 NULL, 0, &capacity, (ULONG)sizeof(capacity));
    g_calls++;
    if (st < 0) g_last_error = (long)st;
    else if (ios.Status < 0) g_last_error = (long)ios.Status;
    else {
        g_inject_capable = capacity.total_capacity > 0;
        return g_inject_capable;
    }
    g_inject_capable = 0;
    return 0;
}

int rr_drv_inject_path(void) {
    return g_inject_path;
}

int rr_drv_inject_available(void) {
    return g_inject_capable;
}

int rr_drv_reselect(void) {
    IO_STATUS_BLOCK ios;
    NTSTATUS st;
    if (!rr_drv_ready()) return 0;
    memset(&ios, 0, sizeof(ios));
    st = g_pdioc(g_dev, NULL, NULL, NULL, &ios, IOCTL_RTCIO_RESELECT,
                 NULL, 0, NULL, 0);
    g_calls++;
    if (st < 0) { g_last_error = (long)st; return 0; }
    if (ios.Status < 0) { g_last_error = (long)ios.Status; return 0; }
    return 1;
}

uint64_t rr_u64(uint64_t a) { uint64_t v = 0; g_ok = 0; rr_read(a, &v, 8); return v; }
uint32_t rr_u32(uint64_t a) { uint32_t v = 0; g_ok = 0; rr_read(a, &v, 4); return v; }
int32_t  rr_i32(uint64_t a) { int32_t  v = 0; g_ok = 0; rr_read(a, &v, 4); return v; }
float    rr_f32(uint64_t a) { float    v = 0; g_ok = 0; rr_read(a, &v, 4); return v; }

/* ---- Region ------------------------------------------------------------- */

static int open_query_handle(void) {
    if (g_query && g_query_pid == g_rr_pid) return 1;
    if (g_query) { CloseHandle(g_query); g_query = NULL; g_query_pid = 0; }
    if (!g_rr_pid || g_query_failed) return 0;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, g_rr_pid);
    if (!h) h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, g_rr_pid);
    if (!h) { g_query_failed = 1; return 0; }
    g_query = h;
    g_query_pid = g_rr_pid;
    return 1;
}

/* The driver has no region operation. VirtualQueryEx on the target describes
 * the same mapping and is exact; when the handle is refused (a protected
 * target strips it) a page-granular readability probe keeps scans alive. */
int rr_query_region(uint64_t addr, RR_REGION* out) {
    int handled = 0;

    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!addr) return 0;

    lock_acquire();
    if (open_query_handle()) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQueryEx(g_query, (LPCVOID)(uintptr_t)addr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
            out->base    = (uint64_t)(uintptr_t)mbi.BaseAddress;
            out->size    = (uint64_t)mbi.RegionSize;
            out->state   = mbi.State;
            out->protect = mbi.Protect;
            out->type    = mbi.Type;
            g_probe_miss_end = 0;
            handled = out->size != 0;
        }
    }
    lock_release();
    if (handled) return 1;

    if (!rr_drv_ready()) return 0;
    {
        uint64_t page = addr & ~0xFFFULL;
        uint8_t probe[4];
        lock_acquire();
        if (g_probe_miss_end > page) { lock_release(); return 0; }
        lock_release();
        if (!rr_read(page, probe, (size_t)sizeof(probe))) {
            /* Free address space is contiguous and large; skip ahead instead
             * of paying one IOCTL per 64 KiB step. */
            lock_acquire();
            g_probe_miss_end = page + 0x100000ULL;
            lock_release();
            return 0;
        }
        lock_acquire();
        g_probe_miss_end = 0;
        lock_release();
        out->base    = page;
        out->size    = 0x1000;
        out->state   = 0x1000;    /* MEM_COMMIT  */
        out->protect = 0x04;      /* PAGE_READWRITE */
        out->type    = 0x20000;   /* MEM_PRIVATE */
        return 1;
    }
}

/* ---- Process ------------------------------------------------------------ */

typedef struct _RR_PE32 { DWORD dwSize, cntUsage, th32ProcessID; ULONG_PTR th32DefaultHeapID;
    DWORD th32ModuleID, cntThreads, th32ParentProcessID; LONG pcPriClassBase; DWORD dwFlags;
    CHAR szExeFile[MAX_PATH]; } RR_PE32;

int rr_process_visible(uint32_t pid) {
    if (!pid) return 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return -1;
    RR_PE32 e;
    e.dwSize = sizeof(e);
    typedef BOOL (WINAPI* F)(HANDLE, RR_PE32*);
    F first = (F)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Process32First");
    F next  = (F)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Process32Next");
    int found = 0;
    if (first && first(snap, &e)) {
        do {
            if (e.th32ProcessID == pid) { found = 1; break; }
        } while (next && next(snap, &e));
    }
    CloseHandle(snap);
    return found;
}

int rr_attach(const char* exe_name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    RR_PE32 e;
    e.dwSize = sizeof(e);
    typedef BOOL (WINAPI* F)(HANDLE, RR_PE32*);
    F first = (F)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Process32First");
    F next  = (F)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Process32Next");
    int found = 0;
    if (first && first(snap, &e)) {
        do {
            if (!_stricmp(e.szExeFile, exe_name)) {
                if (g_rr_pid != e.th32ProcessID) {
                    g_peb = 0;
                    close_process_handles();
#if RR_WRITE_FALLBACK
                    close_write_handle();
#endif
                }
                g_rr_pid = e.th32ProcessID;
                found = 1;
                break;
            }
        } while (next && next(snap, &e));
    }
    CloseHandle(snap);
    /* READ is gated by the driver's PID allowlist; registering here keeps a
     * fresh attach usable whether the device was opened before or after. */
    if (found && rr_drv_ready()) register_pid(g_rr_pid);
    return found;
}

static int ioctl_ptr(ULONG code, uint64_t* out) {
    RTCIO_CMD cmd;
    if (!g_dev || !g_pdioc) return 0;
    *out = 0;
    memset(&cmd, 0, sizeof(cmd));
    cmd.pid = g_rr_pid;
    if (drv_cmd(code, &cmd) < 0) return 0;
    if (code == IOCTL_RTCIO_BASE) {
        *out = (uint64_t)cmd.base;
        return *out != 0;
    }
    return 0;
}

uint64_t rr_image_base(void) {
    uint64_t b = 0;
    return ioctl_ptr(IOCTL_RTCIO_BASE, &b) ? b : 0;
}

/* PEB address from the kernel's ProcessBasicInformation record. The RTCIO
 * build has no PEB operation; this is only used by the loader-list fallback. */
uint64_t rr_peb(void) {
    fNtQIP qip;
    PROCESS_BASIC_INFORMATION pbi;
    ULONG len = 0;
    HANDLE h;

    if (g_peb) return g_peb;
    if (!g_rr_pid) return 0;
    qip = (fNtQIP)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    if (!qip) return 0;
    h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, g_rr_pid);
    if (!h) h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, g_rr_pid);
    if (!h) return 0;
    memset(&pbi, 0, sizeof(pbi));
    NTSTATUS st = qip(h, 0 /*ProcessBasicInformation*/, &pbi, sizeof(pbi), &len);
    CloseHandle(h);
    if (st >= 0 && pbi.PebBaseAddress)
        g_peb = (uint64_t)(uintptr_t)pbi.PebBaseAddress;
    return g_peb;
}

/* ---- Modules ------------------------------------------------------------ */

static int driver_modules(RTCIO_MOD_ENTRY* out, int max) {
    RTCIO_CMD cmd;
    int n;

    if (!g_rr_pid || !out || max <= 0) return 0;
    memset(&cmd, 0, sizeof(cmd));
    cmd.pid = g_rr_pid;
    if (drv_cmd(IOCTL_RTCIO_MODULES, &cmd) < 0) return 0;

    n = (int)cmd.status2;
    if (n > RTCIO_MOD_MAX) n = RTCIO_MOD_MAX;
    if (n > max) n = max;
    if (n > 0) memcpy(out, cmd.reserved, (size_t)n * sizeof(*out));
    return n;
}

/* Windows x64 PEB/LDR offsets used by the fallback walker. Verify on other
 * builds:
 *   PEB +0x10: ImageBaseAddress; +0x18: Ldr
 *   LDR +0x10: InLoadOrderModuleList head
 *   Entry +0x00: Flink; +0x30: DllBase; +0x40: SizeOfImage
 *   Entry +0x58: BaseDllName (counted UNICODE_STRING).
 */
#define PL(v) ((v) >= 0x10000ULL && (v) < 0x00007FFFFFFFFFFFULL)

static int peb_module(const char* name, uint64_t* base, uint32_t* size) {
    uint64_t peb = rr_peb();
    uint64_t ldr, head, cur;
    wchar_t want[64];
    size_t want_len;

    if (!peb) return 0;
    ldr = rr_u64(peb + 0x18);
    if (!PL(ldr)) return 0;
    head = ldr + 0x10;
    cur  = rr_u64(head);
    if (!PL(cur)) return 0;

    MultiByteToWideChar(CP_ACP, 0, name, -1, want, 64);
    want_len = wcslen(want);

    for (int i = 0; i < 512; i++) {
        if (cur == head || !PL(cur)) break;
        USHORT blen = (USHORT)rr_u32(cur + 0x58);
        uint64_t bbuf = rr_u64(cur + 0x60);
        if (blen > 0 && blen < 512 && PL(bbuf)) {
            wchar_t got[256];
            size_t chars = blen / 2;
            if (chars > 255) chars = 255;
            if (rr_read(bbuf, got, chars * 2)) {
                got[chars] = 0;
                if (_wcsicmp(got, want) == 0) {
                    *base = rr_u64(cur + 0x30);
                    if (size) *size = rr_u32(cur + 0x40);
                    return PL(*base) ? 1 : 0;
                }
            }
        }
        cur = rr_u64(cur);
    }
    return 0;
}

/* The driver walks the loader list under KeStackAttachProcess and returns up to
 * 53 entries; the PEB walker covers images past that truncation. */
int rr_module(const char* name, uint64_t* base, uint32_t* size) {
    RTCIO_MOD_ENTRY mods[RTCIO_MOD_MAX];
    int n;

    *base = 0;
    if (size) *size = 0;
    if (!name) return 0;

    n = driver_modules(mods, RTCIO_MOD_MAX);
    for (int i = 0; i < n; ++i) {
        if (_stricmp(mods[i].name, name) == 0 && PL(mods[i].base)) {
            *base = (uint64_t)mods[i].base;
            if (size) *size = mods[i].size;
            return 1;
        }
    }
    return peb_module(name, base, size);
}

int rr_modules(char* names, uint64_t* bases, uint32_t* sizes, int max) {
    RTCIO_MOD_ENTRY mods[RTCIO_MOD_MAX];
    int n, i;

    if (!names || !bases || max <= 0) return 0;
    n = driver_modules(mods, RTCIO_MOD_MAX);
    for (i = 0; i < n && i < max; ++i) {
        char* slot = names + (size_t)i * 64;
        strncpy_s(slot, 64, mods[i].name, _TRUNCATE);
        bases[i] = (uint64_t)mods[i].base;
        if (sizes) sizes[i] = mods[i].size;
    }
    if (n > 0) return n < max ? n : max;

    /* Fallback: same loader walk as peb_module, one entry at a time. */
    {
        uint64_t peb = rr_peb(), ldr, head, cur;
        if (!peb) return 0;
        ldr = rr_u64(peb + 0x18);
        if (!PL(ldr)) return 0;
        head = ldr + 0x10;
        cur = rr_u64(head);
        if (!PL(cur)) return 0;
        n = 0;
        for (i = 0; i < 512 && n < max; i++) {
            if (cur == head || !PL(cur)) break;
            USHORT blen = (USHORT)rr_u32(cur + 0x58);
            uint64_t bbuf = rr_u64(cur + 0x60);
            char* slot = names + (size_t)n * 64;
            slot[0] = 0;
            if (blen > 0 && blen < 512 && PL(bbuf)) {
                wchar_t got[256];
                size_t chars = blen / 2;
                if (chars > 255) chars = 255;
                if (rr_read(bbuf, got, chars * 2)) {
                    got[chars] = 0;
                    WideCharToMultiByte(CP_ACP, 0, got, -1, slot, 64, NULL, NULL);
                }
            }
            bases[n] = rr_u64(cur + 0x30);
            if (sizes) sizes[n] = rr_u32(cur + 0x40);
            if (slot[0]) n++;
            cur = rr_u64(cur);
        }
        return n;
    }
}

/* ---- Scan --------------------------------------------------------------- */

int rr_scan(uint64_t start, uint64_t size, const uint8_t* pat, const char* mask,
            uint64_t* hits, int max_hits) {
    if (!size || !pat || !mask) return 0;
    size_t plen = strlen(mask);
    if (!plen || plen > 128 || size < plen) return 0;

    enum { CHUNK = 0x10000 };
    static uint8_t buf[CHUNK + 128];
    int found = 0;

    for (uint64_t off = 0; off + plen <= size; off += CHUNK) {
        size_t want = (size_t)((size - off) < CHUNK ? (size - off) : CHUNK);
        size_t read_n = want + plen - 1;
        if (read_n > sizeof(buf)) read_n = sizeof(buf);
        if (!rr_read(start + off, buf, read_n)) continue;

        for (size_t i = 0; i + plen <= read_n; i++) {
            size_t k = 0;
            for (; k < plen; k++) {
                if (mask[k] == 'x' && buf[i + k] != pat[k]) break;
            }
            if (k == plen) {
                if (found < max_hits) hits[found] = start + off + i;
                found++;
                if (found >= max_hits) return found;
            }
        }
    }
    return found;
}

/* ---- Operations the signed image does not implement --------------------- */

/* No process-hide operation in RTCIO 4089. */
int rr_drv_hide_process(uint32_t pid, int hide) {
    (void)pid; (void)hide;
    return 0;
}

/* No remote allocation operation in RTCIO 4089. */
int rr_drv_alloc_remote(uint32_t pid, size_t size, uint32_t protect, uint64_t* out) {
    (void)pid; (void)size; (void)protect;
    if (out) *out = 0;
    return 0;
}

/* No thread-context operation in RTCIO 4089. */
long rr_drv_get_context(uint32_t thread_id, RR_THREAD_CTX* out) {
    (void)thread_id;
    if (out) memset(out, 0, sizeof(*out));
    return -1;
}
