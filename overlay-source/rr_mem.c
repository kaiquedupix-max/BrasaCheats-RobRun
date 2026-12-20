/* rr_mem.c - NvvHci (RTCIO build 4102) IOCTL transport and target-module lookup.
 *
 * The NvvHci (nvvhci.sys) image exposes \Device\NvvHci and the RTCIO_IOCTL set.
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
#include "rr_aimlog.h"

/* ---- RtcIo ABI (mirror of rtcio/rtcio_abi.h, user mode) ------------------ */

#define RTCIO_BUILD_ID      4102u
#define RTCIO_ABI_VERSION   3u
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
#define IOCTL_RTCIO_PROBE       RTCIO_CTL(0x84E)
#define IOCTL_RTCIO_INVALIDATE  RTCIO_CTL(0x850)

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

typedef struct {
    ULONG generation;
    ULONG abi_version;
    ULONG build_id;
    USHORT unit_id;
    USHORT device_flags;
    ULONG refcount;
} RTCIO_PROBE_OUT;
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
static volatile LONG g_inject_last_status = 0;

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

/* MouClass injection path: 0 unselected, 1 service callback, 2 input queue,
 * -1 parked (transient failures retry after 300 ms, unsupported IOCTLs after
 * 2 s, and NOT_FOUND only while direct-queue recovery is running). */
static volatile LONG g_inject_path = 0;
static volatile LONG g_inject_service_retry_at = 0;
static volatile LONG g_inject_capable = -1; /* -1 unknown, 0 absent, 1 ready */
static volatile LONG g_inject_retry_at = 0;
static volatile LONG g_inject_retry_pause = 0;
/* 1 while INVALIDATE + QUEUE_CAP recovery is queued/running after NOT_FOUND. */
static volatile LONG g_inject_wait_recovery = 0;
static volatile long g_inject_moves = 0;
/* Consecutive STATUS_NOT_FOUND (device lost) across retry cycles; diagnostic
 * only. A confirmed delivery resets it. */
static int   g_not_found_streak = 0;
/* Timestamp of the last physical mouse input (from rr_drv_note_physical_input).
 * sm_note_failure skips the fail-streak penalty within 100 ms of physical input. */
static volatile DWORD g_drv_phys_at = 0;
/* Transport telemetry for the aim log: the last status each path returned and
 * how often the path changed. Without it a client report says "aimbot does not
 * work" and the log cannot say whether the service callback answered
 * STATUS_NOT_FOUND, the ring queue refused, or neither was ever reached. */
static int   g_inject_service_rc = 0;
static int   g_inject_buffered_rc = 0;
static int   g_inject_reselect_rc = 0;
static volatile LONG g_inject_recovery_rc = 0;
static volatile long g_inject_attempts = 0;
static volatile long g_inject_refused      = 0;
static volatile long g_inject_refused_busy = 0; /* NTSTATUS_DEVICE_BUSY specifically */
static unsigned g_inject_switches = 0;

/* ---- Reliability state machine ------------------------------------------- */
/* Named budgets: change here, enforced everywhere. */
#define BACKOFF_BASE_MS  250u   /* initial DEAD backoff; doubles to 8 s max   */
#define QUEUE_WINDOW     8      /* absolute occupancy threshold (not proportional to total_cap) */
#define CARRY_MAX_COUNTS 400    /* per-axis carry cap in counts                */
#define INJECT_MAX_AXIS  127    /* max counts per packet per axis              */
#define SETTLE_FRAMES    2      /* frames to skip measurement after engage     */

/* States: UNPROBED → VERIFIED → DEGRADED → DEAD → REARMING → VERIFIED …
 * NO_DRIVER is a diagnostic dead-end for NTSTATUS_NOT_SUPPORTED (the driver
 * build does not support this inject method); BUILD_MISMATCH is terminal after
 * three consecutive STATUS_REVISION_MISMATCH results. DEAD is not terminal:
 * backoff timer triggers REARMING.
 * While unfocused: fail streak frozen, backoff timer paused (INJ_DEV_STATE.paused).
 * Refocus from any unhealthy state: force REARMING + fresh BACKOFF_BASE_MS. */
typedef enum {
    INJ_UNPROBED  = 0, INJ_VERIFIED = 1, INJ_DEGRADED = 2,
    INJ_DEAD      = 3, INJ_REARMING = 4, INJ_NO_DRIVER = 5,
    INJ_BUILD_MISMATCH = 6
} INJ_SM;
static volatile LONG g_sm_state      = INJ_UNPROBED;
static volatile LONG g_sm_ok_streak   = 0;
static volatile LONG g_sm_fail_streak = 0;
static volatile LONG g_build_mismatch_streak = 0;
static DWORD  g_sm_dead_at     = 0;
static DWORD  g_sm_backoff_ms  = BACKOFF_BASE_MS;
static volatile LONG g_sm_focused = 1;
static char   g_sm_reason[48]  = "unprobed";
/* Timestamp of the last transport failure. Used for fail_streak decay:
 * if >1 s has passed since the previous failure, the streak resets before
 * the new one is counted, so brief bursts from concurrent physical mouse
 * input do not accumulate into DEGRADED/DEAD. */
static DWORD  g_sm_last_fail_ms = 0;

/* Per-device mutable state.  Keeping this in a struct makes it trivial to
 * support multiple devices later and makes ownership explicit. */
typedef struct {
    volatile LONG local_pending; /* occupancy from last BUFFERED response */
    volatile LONG pending_at;    /* GetTickCount of the last occupancy update */
    volatile LONG paused;        /* freeze SM penalties while unfocused      */
} INJ_DEV_STATE;
static INJ_DEV_STATE g_inj_dev;
#define g_inj_pending_at g_inj_dev.pending_at

/* Total ring capacity — read from the driver via IOCTL_RTCIO_QUEUE_CAP in
 * rr_drv_inject_probe().  The driver returns state.MaxEntries - 1, which is
 * the actual usable ring depth (the slot occupied by the write pointer is
 * excluded).  This value is NOT a compile-time constant; it reflects the live
 * MouClass ring.  If g_inj_total_cap were larger than the real ring, occupancy
 * would appear negative and backpressure would never fire — the probe result
 * is authoritative; the initial 64 is a conservative floor so the formula
 * remains correct before the first probe succeeds. */
static ULONG g_inj_total_cap = 64u;  /* safe floor; overwritten by probe */

static volatile long g_inj_coalesced = 0;  /* frames skipped by backpressure */

/* The render thread only touches the bounded latest-wins slot. Synchronous
 * MouClass IOCTLs run on this worker, never on the aim tick. */
#define INJECT_RESULT_CAP 128
typedef struct {
    RR_MOVE move;
    int allow_sendinput_fallback;
    int is_reselect;
    int is_reopen;
    int is_recovery;
    uint64_t sequence;
} INJECT_JOB;

static INIT_ONCE       g_inject_async_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_inject_async_cs;
static INIT_ONCE       g_inject_call_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_inject_call_cs;
static HANDLE          g_inject_async_event;
static HANDLE          g_inject_async_thread;
static int             g_inject_async_stop;
static int             g_inject_async_pending;
static int             g_inject_async_reselect_pending;
static int             g_inject_async_reopen_pending;
static int             g_inject_async_recovery_pending;
static INJECT_JOB      g_inject_async_job;
static INJECT_JOB      g_inject_async_reselect_job;
static INJECT_JOB      g_inject_async_reopen_job;
static INJECT_JOB      g_inject_async_recovery_job;
static uint64_t        g_inject_async_next_sequence;
static uint64_t        g_inject_async_next_completion;
static RR_INJECT_RESULT g_inject_async_results[INJECT_RESULT_CAP];
static volatile LONG   g_inject_async_focused = 1;
static volatile LONG   g_inject_refocus_pending = 0;
static volatile LONG   g_inject_reopen_pending = 0;

static BOOL CALLBACK inject_async_init(PINIT_ONCE once, PVOID param, PVOID* ctx)
{
    (void)once; (void)param; (void)ctx;
    InitializeCriticalSection(&g_inject_async_cs);
    return TRUE;
}

static void inject_async_lock(void)
{
    InitOnceExecuteOnce(&g_inject_async_once, inject_async_init, NULL, NULL);
    EnterCriticalSection(&g_inject_async_cs);
}

static void inject_async_unlock(void)
{
    LeaveCriticalSection(&g_inject_async_cs);
}

static BOOL CALLBACK inject_call_init(PINIT_ONCE once, PVOID param, PVOID* ctx)
{
    (void)once; (void)param; (void)ctx;
    InitializeCriticalSection(&g_inject_call_cs);
    return TRUE;
}

static void inject_call_lock(void)
{
    InitOnceExecuteOnce(&g_inject_call_once, inject_call_init, NULL, NULL);
    EnterCriticalSection(&g_inject_call_cs);
}

static void inject_call_unlock(void)
{
    LeaveCriticalSection(&g_inject_call_cs);
}

static int inject_worker_start(void);
static void inject_worker_stop(void);
static int inject_queue_reopen(void);
static int inject_queue_recovery(void);
static int inject_queue_not_found_recovery(void);
static int rr_drv_reselect_impl(void);
static int rr_drv_invalidate_queue_impl(void);
static void inject_recovery_complete(int success);
static int inject_query_queue_capacity(ULONG* free_cap, ULONG* total_cap);
static int rr_drv_inject_probe_impl(void);

/* Queue occupancy is a snapshot from the last driver response. If the ring
 * stays marked busy, a periodic QUEUE_CAP refresh must clear the gate once
 * the driver has drained it; otherwise a single full-ring response would
 * refuse every future packet forever. */
#define QUEUE_REFRESH_MS 120u

static void sm_note_pending(LONG occupancy) {
    if (occupancy < 0) occupancy = 0;
    InterlockedExchange(&g_inj_dev.local_pending, occupancy);
    InterlockedExchange(&g_inj_pending_at, (LONG)GetTickCount());
}

static void sm_reset(void) {
    if (g_sm_state == INJ_BUILD_MISMATCH)
        return;
    g_sm_state        = INJ_UNPROBED;
    g_sm_ok_streak    = 0;
    g_sm_fail_streak  = 0;
    InterlockedExchange(&g_build_mismatch_streak, 0);
    g_sm_last_fail_ms = 0;
    g_sm_dead_at      = 0;
    g_sm_backoff_ms   = BACKOFF_BASE_MS;
    sm_note_pending(0);
    InterlockedExchange(&g_inj_dev.paused, 0);
    strcpy_s(g_sm_reason, sizeof(g_sm_reason), "reset");
}

static void sm_apply_refocus_request(void)
{
    if (!InterlockedExchange(&g_inject_refocus_pending, 0))
        return;
    if (g_sm_state == INJ_BUILD_MISMATCH)
        return;
    if (!InterlockedCompareExchange(&g_inject_async_focused, 0, 0))
        return;

    if (g_sm_state == INJ_DEAD || g_sm_state == INJ_REARMING ||
        g_sm_state == INJ_DEGRADED || g_sm_state == INJ_NO_DRIVER) {
        g_sm_state = INJ_REARMING;
        g_sm_backoff_ms = BACKOFF_BASE_MS;
        g_sm_dead_at = 0;
        g_sm_fail_streak = 0;
        g_sm_ok_streak = 0;
        strcpy_s(g_sm_reason, sizeof(g_sm_reason), "refocus-rearm");
    } else {
        g_sm_fail_streak = 0;
    }
}

/* Update queue occupancy from the free_capacity value the driver returns.
 * Item 1: occupancy = total_cap - free_cap (actual ring depth, not write count). */
static void sm_note_success_buffered(ULONG free_cap) {
    if (g_sm_state == INJ_BUILD_MISMATCH)
        return;
    ULONG total = g_inj_total_cap;
    if (free_cap > total) {
        /* The cached ring depth is stale (probe has not run yet). Refresh it
         * once so occupancy uses the live ring size instead of a guess. */
        ULONG live_free = 0, live_total = 0;
        if (inject_query_queue_capacity(&live_free, &live_total)) {
            g_inj_total_cap = total = live_total;
            free_cap = live_free;
        } else {
            total = free_cap;
        }
    }
    ULONG occ = (free_cap < total) ? (total - free_cap) : 0u;
    sm_note_pending((LONG)occ);
    InterlockedExchange(&g_build_mismatch_streak, 0);
    InterlockedExchange(&g_sm_fail_streak, 0);
    g_not_found_streak = 0;
    g_sm_ok_streak++;
    if (g_sm_state != INJ_VERIFIED) {
        if (g_sm_ok_streak >= 3 || g_sm_state == INJ_REARMING) {
            g_sm_state      = INJ_VERIFIED;
            g_sm_backoff_ms = BACKOFF_BASE_MS;
            strcpy_s(g_sm_reason, sizeof(g_sm_reason), "consecutive-ok");
        }
    }
}

/* SERVICE path: synchronous, never queues, so occupancy stays unchanged. */
static void sm_note_success_service(void) {
    if (g_sm_state == INJ_BUILD_MISMATCH)
        return;
    sm_note_pending(0);  /* SERVICE bypasses ring */
    InterlockedExchange(&g_build_mismatch_streak, 0);
    InterlockedExchange(&g_sm_fail_streak, 0);
    g_not_found_streak = 0;
    g_sm_ok_streak++;
    if (g_sm_state != INJ_VERIFIED) {
        if (g_sm_ok_streak >= 3 || g_sm_state == INJ_REARMING) {
            g_sm_state      = INJ_VERIFIED;
            g_sm_backoff_ms = BACKOFF_BASE_MS;
            strcpy_s(g_sm_reason, sizeof(g_sm_reason), "consecutive-ok");
        }
    }
}

/* sm_note_failure: only called for transport failures, never for NO_DRIVER.
 * Respects the per-device pause flag so an idle unfocused game does not
 * accumulate a fail streak and trip DEAD.
 * Fail-streak decay: if the previous failure was >1 s ago, reset the streak
 * before counting this one.  Physical mouse input concurrent with driver
 * injection causes transient IOCTL errors that resolve within milliseconds;
 * without decay these brief bursts accumulate and trip DEGRADED/DEAD even
 * though the driver is healthy between bursts. */
static const char* sm_state_name(int s) {
    switch (s) {
    case INJ_UNPROBED:  return "UNPROBED";
    case INJ_VERIFIED:  return "VERIFIED";
    case INJ_DEGRADED:  return "DEGRADED";
    case INJ_REARMING:  return "REARMING";
    case INJ_DEAD:      return "DEAD";
    case INJ_NO_DRIVER: return "NO_DRIVER";
    case INJ_BUILD_MISMATCH: return "BUILD_MISMATCH";
    default:            return "?";
    }
}

static void sm_note_failure(void) {
    if (g_sm_state == INJ_BUILD_MISMATCH)
        return;
    if (InterlockedCompareExchange(&g_inj_dev.paused, 0, 0))
        return;  /* frozen while unfocused */
    /* Physical mouse input causes transient IOCTL errors that resolve within
     * milliseconds.  Skip the fail-streak penalty; inject_park was already
     * called by the caller, so retries are still rate-limited. */
    if ((DWORD)(GetTickCount() - g_drv_phys_at) < 100u) return;
    DWORD now_ms = GetTickCount();
    LONG fail_streak =
        InterlockedCompareExchange(&g_sm_fail_streak, 0, 0);
    if (fail_streak > 0 && (now_ms - g_sm_last_fail_ms) > 1000u) {
        aimlogf("sm-decay streak-was=%u ms-since-last=%u state=%s",
                (unsigned)fail_streak,
                (unsigned)(now_ms - g_sm_last_fail_ms),
                sm_state_name(g_sm_state));
        InterlockedExchange(&g_sm_fail_streak, 0);
    }
    g_sm_last_fail_ms = now_ms;
    g_sm_ok_streak = 0;
    fail_streak = InterlockedIncrement(&g_sm_fail_streak);
    if (g_sm_state == INJ_UNPROBED || g_sm_state == INJ_VERIFIED) {
        if (fail_streak >= 3) {
            g_sm_state = INJ_DEGRADED;
            strcpy_s(g_sm_reason, sizeof(g_sm_reason), "fail-streak-3");
            aimlogf("sm-transition VERIFIED->DEGRADED streak=%u",
                    (unsigned)fail_streak);
        }
    } else if (g_sm_state == INJ_DEGRADED || g_sm_state == INJ_REARMING) {
        if (fail_streak >= 5) {
            g_sm_state      = INJ_DEAD;
            g_sm_dead_at    = GetTickCount();
            if (g_sm_backoff_ms < 8000) g_sm_backoff_ms *= 2;
            InterlockedExchange(&g_sm_fail_streak, 0);
            strcpy_s(g_sm_reason, sizeof(g_sm_reason), "fail-streak-5");
            aimlogf("sm-transition %s->DEAD backoff=%ums", sm_state_name(INJ_DEGRADED), g_sm_backoff_ms);
        }
    }
}

/* sm_note_no_driver: unsupported injection IOCTL is a terminal transport
 * capability result until focus rearm/reopen; it does not accrue failures. */
static void sm_note_no_driver(void) {
    if (g_sm_state == INJ_BUILD_MISMATCH)
        return;
    if (g_sm_state != INJ_NO_DRIVER) {
        g_sm_state = INJ_NO_DRIVER;
        strcpy_s(g_sm_reason, sizeof(g_sm_reason), "not-supported");
    }
}

static void sm_clear_build_mismatch_streak(void)
{
    if (g_sm_state != INJ_BUILD_MISMATCH)
        InterlockedExchange(&g_build_mismatch_streak, 0);
}

static int sm_note_build_mismatch(void)
{
    if (g_sm_state == INJ_BUILD_MISMATCH)
        return 1;

    LONG streak = InterlockedIncrement(&g_build_mismatch_streak);
    InterlockedExchange(&g_sm_fail_streak, 0);
    g_sm_ok_streak = 0;
    if (streak < 3)
        return 0;

    InterlockedExchange(&g_sm_state, INJ_BUILD_MISMATCH);
    InterlockedExchange(&g_inject_path, -1);
    InterlockedExchange(&g_inject_capable, 0);
    InterlockedExchange(&g_inject_wait_recovery, 0);
    strcpy_s(g_sm_reason, sizeof(g_sm_reason), "revision-mismatch-3");
    aimlogf("sm-transition -> BUILD_MISMATCH after %ld consecutive "
            "STATUS_REVISION_MISMATCH results", streak);
    return 1;
}

void rr_drv_note_physical_input(void) {
    g_drv_phys_at = GetTickCount();
}

/* Manually close and reopen the device handle to let the driver reconnect
 * to MouClass.  Called from the UI "Rearmar driver" button. */
void rr_drv_reopen(void) {
    if (g_sm_state == INJ_BUILD_MISMATCH) {
        aimlogf("manual-reopen refused: BUILD_MISMATCH requires driver reinstall");
        return;
    }
    if (inject_queue_reopen()) {
        aimlogf("manual-reopen: queued on injection worker");
        return;
    }
    aimlogf("manual-reopen: closing and reopening NvvHci device synchronously");
    rr_drv_close();
    g_not_found_streak = 0;
    if (rr_drv_open()) {
        aimlogf("manual-reopen: ok, state reset to UNPROBED");
    } else {
        aimlogf("manual-reopen: open failed");
    }
}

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

    g_dev = nt_open(L"\\Device\\NvvHci", pCF);
    if (!g_dev) g_dev = nt_open(L"\\??\\NvvHci", pCF);
    if (!g_dev) {
        /* Win32 alias, present while the driver keeps \DosDevices\NvvHci. */
        HANDLE h = CreateFileA("\\\\.\\NvvHci", GENERIC_READ | GENERIC_WRITE,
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
    if (rr_drv_ready()) {
        if (!inject_worker_start())
            aimlogf("inject-worker start failed; synchronous diagnostics remain available");
        return 1;
    }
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
    /* Learn the live ring depth before the first packet so backpressure
     * occupancy math uses the real MouClass queue size. */
    inject_call_lock();
    (void)rr_drv_inject_probe_impl();
    inject_call_unlock();
    if (!inject_worker_start())
        aimlogf("inject-worker start failed; synchronous diagnostics remain available");
    return 1;
}

void rr_drv_close(void) {
    inject_worker_stop();
    inject_call_lock();
    if (g_dev && g_dev != INVALID_HANDLE_VALUE) CloseHandle(g_dev);
    g_dev = NULL;
    g_pdioc = NULL;
    g_peb = 0;
    g_ok = 0;
    InterlockedExchange(&g_inject_path, 0);
    InterlockedExchange(&g_inject_service_retry_at, 0);
    InterlockedExchange(&g_inject_capable, -1);
    InterlockedExchange(&g_inject_retry_at, 0);
    InterlockedExchange(&g_inject_retry_pause, 0);
    InterlockedExchange(&g_inject_wait_recovery, 0);
    sm_reset();  /* disarm backoff, flush per-device state */
    inject_call_unlock();
    close_process_handles();
}

int rr_drv_live(void) { return g_ok; }

int rr_drv_ready(void) { return (g_dev && g_dev != INVALID_HANDLE_VALUE && g_pdioc) ? 1 : 0; }

unsigned rr_drv_build(void) { return (unsigned)g_build; }
unsigned rr_drv_expected_build(void) { return RTCIO_BUILD_ID; }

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

/* The driver can push relative mouse reports straight into the mouse
 * class driver: MOUSE_INPUT_DATA with MOUSE_MOVE_RELATIVE, last X/Y set to the
 * requested delta and no buttons. Two paths exist:
 *
 *   INJECT        calls the class service callback (MouseClassServiceCallback)
 *                 once per move, synchronously.
 *   INJECT_BUFFERED
 *                 writes the packets into the class driver's own input queue,
 *                 completing any pending read IRP, with a stale-device retry.
 *
 * The service path is tried first. A generic SERVICE failure may fall through
 * to BUFFERED in the same attempt; STATUS_NOT_FOUND skips that second blocking
 * IOCTL and queues worker-side INVALIDATE + direct queue validation.
 * Movement resumes immediately after successful recovery; failed recovery uses
 * the 300 ms transient retry. Unsupported IOCTLs park for 2 s.
 */
#define RTCIO_INJECT_MOVES 64
#define INJECT_SERVICE     1
#define INJECT_BUFFERED    2
#define INJECT_RETRY_TRANSIENT_MS   300u
#define INJECT_RETRY_UNSUPPORTED_MS 2000u
#define NTSTATUS_NOT_FOUND      ((int)0xC0000225L) /* STATUS_NOT_FOUND        */
#define NTSTATUS_INVALID_REQ    ((int)0xC0000010L)
#define NTSTATUS_INVALID_PARAMETER ((int)0xC000000DL)
#define NTSTATUS_NOT_SUPPORTED  ((int)0xC00000BBL)
#define NTSTATUS_DATA_ERROR     ((int)0xC000003EL)
#define NTSTATUS_REVISION_MISMATCH ((int)0xC0000059L)
#define NTSTATUS_CANCELLED     ((int)0xC0000120L)
/* STATUS_DEVICE_BUSY (0x80000011): spinlock contended in inject path (item 1).
 * Warning-class NTSTATUS — still < 0 as signed int32, so inject_call returns it.
 * Treat as a temporary refuse: carry accumulates, SM unchanged. */
#define NTSTATUS_DEVICE_BUSY    ((int)0x80000011L)

long rr_stat_injected(void) { return g_inject_moves; }

static void inject_note_path(int path) {
    if (InterlockedCompareExchange(&g_inject_path, 0, 0) != path) {
        ++g_inject_switches;
        InterlockedExchange(&g_inject_path, path);
    }
}

/* Returns consumed count, 0 when accepted but nothing delivered, or a negative
 * NTSTATUS. */
static int inject_call(int path, RTCIO_INJECT* inj) {
    IO_STATUS_BLOCK ios;
    ULONG code = path == INJECT_SERVICE ? IOCTL_RTCIO_INJECT : IOCTL_RTCIO_INJECT_BUF;
    NTSTATUS st;
    int rc;

    if (!g_dev || !g_pdioc) return -1;
    inj->consumed = 0;
    inj->free_capacity = 0;
    memset(&ios, 0, sizeof(ios));
    st = g_pdioc(g_dev, NULL, NULL, NULL, &ios, code,
                 inj, (ULONG)sizeof(*inj), inj, (ULONG)sizeof(*inj));
    g_calls++;
    if (st < 0) {
        g_last_error = (long)st;
        InterlockedExchange(&g_inject_last_status, (LONG)st);
        rc = (int)st;
    } else if (ios.Status < 0) {
        g_last_error = (long)ios.Status;
        InterlockedExchange(&g_inject_last_status, (LONG)ios.Status);
        rc = (int)ios.Status;
    } else if (inj->consumed > inj->requested_count) {
        g_last_error = NTSTATUS_INVALID_PARAMETER;
        InterlockedExchange(&g_inject_last_status, NTSTATUS_INVALID_PARAMETER);
        rc = NTSTATUS_INVALID_PARAMETER;
    } else {
        InterlockedExchange(&g_inject_last_status, 0);
        rc = (int)inj->consumed;
    }
    if (rc == NTSTATUS_REVISION_MISMATCH)
        sm_note_build_mismatch();
    else
        sm_clear_build_mismatch_streak();
    if (path == INJECT_SERVICE) g_inject_service_rc = rc;
    else g_inject_buffered_rc = rc;
    return rc;
}

static void inject_park(DWORD now, DWORD pause_ms) {
    inject_note_path(-1);
    InterlockedExchange(&g_inject_capable, 0);
    InterlockedExchange(&g_inject_retry_at, (LONG)now);
    InterlockedExchange(&g_inject_retry_pause, (LONG)pause_ms);
    InterlockedExchange(&g_inject_wait_recovery, 0);
}

static int rr_drv_inject_moves_impl(RR_MOVE* moves, int count) {
    RTCIO_INJECT inj;
    int i, rc;
    DWORD now;

    InterlockedExchange(&g_inject_last_status, 0);
    sm_apply_refocus_request();
    if (!moves || count <= 0) return 0;
    if (!rr_drv_ready()) {
        InterlockedExchange(&g_inject_last_status, -1);
        return 0;
    }
    if (count > RTCIO_INJECT_MOVES) count = RTCIO_INJECT_MOVES;
    ++g_inject_attempts;
    now = GetTickCount();

    /* NO_DRIVER is a diagnostic state: inject method permanently unsupported.
     * Don't attempt and don't accumulate failures — just refuse quietly. */
    if (g_sm_state == INJ_NO_DRIVER) {
        InterlockedExchange(&g_inject_last_status, NTSTATUS_NOT_SUPPORTED);
        ++g_inject_refused;
        return 0;
    }
    if (g_sm_state == INJ_BUILD_MISMATCH) {
        InterlockedExchange(&g_inject_last_status, NTSTATUS_REVISION_MISMATCH);
        ++g_inject_refused;
        return 0;
    }

    /* Reliability state machine: skip while DEAD and backoff active.
     * Timer is paused while unfocused (g_inj_dev.paused); refocus resets
     * to REARMING from any unhealthy state (see rr_drv_set_inject_focused). */
    if (g_sm_state == INJ_DEAD) {
        if (InterlockedCompareExchange(&g_inj_dev.paused, 0, 0) ||
            (DWORD)(now - g_sm_dead_at) < g_sm_backoff_ms) {
            /* Intentional refusal: CANCELLED keeps the worker result out of
             * the transport-failure logs and calibration validity window. */
            InterlockedExchange(&g_inject_last_status, NTSTATUS_CANCELLED);
            ++g_inject_refused;
            return 0;
        }
        g_sm_state = INJ_REARMING;
        g_sm_fail_streak = 0;
        /* Clear inject park so the first tick in REARMING actually tries the
         * driver instead of waiting 300ms more after the backoff already ran. */
        InterlockedExchange(&g_inject_retry_at, 0);
        InterlockedExchange(&g_inject_retry_pause, 0);
        strcpy_s(g_sm_reason, sizeof(g_sm_reason), "backoff-elapsed");
    }

    /* Backpressure: ring occupancy from the last INJECT_BUFFERED response.
     * local_pending = total_cap - free_cap (actual queue depth, item 1).
     * Caller accumulates the skipped delta as carry (never dropped, item 5).
     * Occupancy is only a snapshot: refresh it through QUEUE_CAP once it is
     * stale so a transient full-ring response cannot deadlock the gate. */
    if (InterlockedCompareExchange(&g_inj_dev.local_pending, 0, 0) >=
        QUEUE_WINDOW) {
        const DWORD pending_at = (DWORD)InterlockedCompareExchange(
            &g_inj_pending_at, 0, 0);
        int still_full = 1;
        if ((DWORD)(now - pending_at) >= QUEUE_REFRESH_MS) {
            ULONG free_cap = 0, total_cap = 0;
            if (inject_query_queue_capacity(&free_cap, &total_cap)) {
                g_inj_total_cap = total_cap;
                const LONG occ = (LONG)(total_cap - free_cap);
                sm_note_pending(occ);
                still_full = occ >= QUEUE_WINDOW;
            } else {
                /* The capacity query failed: the cached occupancy is stale.
                 * Clear it so a recovered ring is not locked out; the attempt
                 * below either delivers or reports fresh backpressure. */
                sm_note_pending(0);
                still_full = 0;
            }
        }
        if (still_full) {
            InterlockedExchange(&g_inject_last_status, NTSTATUS_CANCELLED);
            ++g_inject_refused;
            ++g_inj_coalesced;
            return 0;
        }
    }

    if (g_inject_path < 0) {
        if (InterlockedCompareExchange(&g_inject_wait_recovery, 0, 0)) {
            InterlockedExchange(&g_inject_last_status, NTSTATUS_CANCELLED);
            ++g_inject_refused;
            return 0;
        }
        const DWORD retry_pause = (DWORD)InterlockedCompareExchange(
            &g_inject_retry_pause, 0, 0);
        const DWORD retry_at = (DWORD)InterlockedCompareExchange(
            &g_inject_retry_at, 0, 0);
        const DWORD pause = retry_pause ? retry_pause : 2000u;
        if ((DWORD)(now - retry_at) < pause) {
            InterlockedExchange(&g_inject_last_status, NTSTATUS_CANCELLED);
            ++g_inject_refused;
            return 0;
        }
        inject_note_path(0);
    }
    /* The callback cache is the failing route on this driver/runtime. Start
     * with the validated direct MouClass queue path; SERVICE remains an
     * optional diagnostic fallback after BUFFERED has been healthy. */
    if (g_inject_path == 0) inject_note_path(INJECT_BUFFERED);

    memset(&inj, 0, sizeof(inj));
    inj.requested_count = (ULONG)count;
    for (i = 0; i < count; ++i) {
        inj.moves[i].dx = moves[i].dx;
        inj.moves[i].dy = moves[i].dy;
    }

    if (g_inject_path == INJECT_SERVICE) {
        rc = inject_call(INJECT_SERVICE, &inj);
        if (rc > 0) {
            g_inject_moves += rc;
            InterlockedExchange(&g_inject_capable, 1);
            sm_note_success_service();
            return rc;
        }
        if (rc == NTSTATUS_REVISION_MISMATCH) {
            inject_park(now, INJECT_RETRY_TRANSIENT_MS);
            ++g_inject_refused;
            return 0;
        }
        if (rc == NTSTATUS_NOT_SUPPORTED) {
            /* Driver build does not support SERVICE path.
             * Go to NO_DRIVER (diagnostic), not DEGRADED. */
            inject_park(now, INJECT_RETRY_UNSUPPORTED_MS);
            ++g_inject_refused;
            sm_note_no_driver();
            return 0;
        }
        if (rc == NTSTATUS_NOT_FOUND) {
            /* Device is gone — BUFFERED will also block and fail (same NTSTATUS).
             * Skip it to halve freeze time; handle as NOT_FOUND below. */
            inject_note_path(INJECT_BUFFERED);
            goto handle_not_found;
        }
        /* SERVICE unavailable — fall through to BUFFERED immediately. */
        inject_note_path(INJECT_BUFFERED);
        InterlockedExchange(&g_inject_service_retry_at, (LONG)now);
    } else {
        inject_note_path(INJECT_BUFFERED);
    }

    rc = inject_call(INJECT_BUFFERED, &inj);
    if (rc == NTSTATUS_REVISION_MISMATCH) {
        inject_park(now, INJECT_RETRY_TRANSIENT_MS);
        ++g_inject_refused;
        return 0;
    }
    if (rc > 0) {
        g_inject_moves += rc;
        InterlockedExchange(&g_inject_capable, 1);
        /* Item 1: set occupancy from actual free_capacity (not write count). */
        sm_note_success_buffered(inj.free_capacity);
        return rc;
    }
    if (rc == 0) {
        /* Driver consumed 0 moves (ring full or momentarily refused). This is
         * NOT a transport failure — the driver responded normally. Treat as
         * backpressure only; do not penalise the state machine. Previously
         * calling sm_note_failure() here caused false DEGRADED/DEAD transitions
         * whenever the MouClass ring was at capacity, masking real driver health. */
        ++g_inject_refused;
        ++g_inj_coalesced;
        return 0;
    }
    if (rc == NTSTATUS_DEVICE_BUSY) {
        /* Spinlock contended — returns immediately, zero user-mode retry.
         * Carry accumulates in the caller for the next frame. */
        ++g_inject_refused;
        ++g_inject_refused_busy;
        return 0;
    }
    if (rc == NTSTATUS_NOT_SUPPORTED) {
        aimlogf("inject-fail ntstatus=0x%08X(NOT_SUPPORTED) path=%d state=%s -> NO_DRIVER",
                (unsigned)rc, g_inject_path, sm_state_name(g_sm_state));
        inject_park(now, INJECT_RETRY_UNSUPPORTED_MS);
        sm_note_no_driver();
    } else if (rc == NTSTATUS_NOT_FOUND) {
handle_not_found:
        /* Driver lost its MouClass pointer (STATUS_NOT_FOUND 0xC0000225).
         * Stop movement IOCTLs only while worker-side direct recovery is in
         * flight; successful recovery clears this state immediately. Keep the
         * normal DEAD→REARMING cycle and do NOT enter permanent NO_DRIVER. */
        g_not_found_streak++;
        aimlogf("inject-fail ntstatus=0xC0000225(NOT_FOUND) path=%d streak=%d state=%s",
                g_inject_path, g_not_found_streak, sm_state_name(g_sm_state));
        inject_park(now, 0);
        InterlockedExchange(&g_inject_wait_recovery, 1);
        sm_note_failure();
    } else {
        aimlogf("inject-fail ntstatus=0x%08X path=%d streak=%u state=%s",
                (unsigned)rc, g_inject_path,
                g_sm_fail_streak + 1,
                sm_state_name(g_sm_state));
        inject_park(now, INJECT_RETRY_TRANSIENT_MS);
        sm_note_failure();
    }
    ++g_inject_refused;
    return 0;
}

int rr_drv_inject_moves(RR_MOVE* moves, int count) {
    int consumed;
    LONG status;
    inject_call_lock();
    consumed = rr_drv_inject_moves_impl(moves, count);
    status = InterlockedCompareExchange(&g_inject_last_status, 0, 0);
    inject_call_unlock();
    if (moves && count > 0) {
        aimlogf("inject %s dx=%+4d dy=%+4d requested=%d consumed=%d "
                "status=0x%08X path=%d state=%s",
                consumed > 0 ? "ok" : "fail", moves[0].dx, moves[0].dy,
                count, consumed, (unsigned)status, rr_drv_inject_path(),
                sm_state_name(g_sm_state));
    }
    if (status == NTSTATUS_NOT_FOUND &&
        !inject_queue_not_found_recovery()) {
        aimlogf("inject recovery queue failed after synchronous STATUS_NOT_FOUND");
        inject_park(GetTickCount(), INJECT_RETRY_TRANSIENT_MS);
    }
    return consumed;
}

int rr_drv_inject_move(int32_t dx, int32_t dy) {
    RR_MOVE m;
    m.dx = dx;
    m.dy = dy;
    return rr_drv_inject_moves(&m, 1) == 1;
}

static void inject_publish_result(const INJECT_JOB* job, int consumed,
    LONG status, int fallback_accepted)
{
    RR_INJECT_RESULT result;
    uint64_t completion_id;
    memset(&result, 0, sizeof(result));
    result.sequence = job->sequence;
    result.dx = job->move.dx;
    result.dy = job->move.dy;
    result.status = status;
    result.requested_count =
        (job->is_reselect || job->is_reopen || job->is_recovery) ? 0u : 1u;
    result.consumed =
        !job->is_reselect && !job->is_reopen && !job->is_recovery &&
        consumed == 1 ? 1u : 0u;
    result.path = rr_drv_inject_path();
    result.completed_at_ms = GetTickCount();
    result.fallback_accepted = fallback_accepted ? 1u : 0u;

    if (result.requested_count &&
        result.status != NTSTATUS_CANCELLED) {
        if (result.consumed || result.fallback_accepted) {
            aimlogf("inject ok dx=%+4d dy=%+4d path=%d status=0x%08X "
                    "consumed=%u fallback=%u sequence=%llu",
                    result.dx, result.dy, result.path, (unsigned)result.status,
                    result.consumed, result.fallback_accepted,
                    (unsigned long long)result.sequence);
        } else {
            aimlogf("inject-fail dx=%+4d dy=%+4d path=%d status=0x%08X "
                    "consumed=%u sequence=%llu state=%s",
                    result.dx, result.dy, result.path, (unsigned)result.status,
                    result.consumed, (unsigned long long)result.sequence,
                    sm_state_name(g_sm_state));
        }
    }

    inject_async_lock();
    completion_id = ++g_inject_async_next_completion;
    if (!completion_id)
        completion_id = ++g_inject_async_next_completion;
    result.completion_id = completion_id;
    g_inject_async_results[(completion_id - 1) % INJECT_RESULT_CAP] = result;
    inject_async_unlock();
}

static int inject_reopen_device_worker(int force)
{
    if (!force &&
        !InterlockedCompareExchange(&g_inject_async_focused, 0, 0))
        return 1;
    if (!InterlockedExchange(&g_inject_reopen_pending, 0))
        return 1;

    if (g_dev && g_dev != INVALID_HANDLE_VALUE)
        CloseHandle(g_dev);
    g_dev = NULL;
    g_pdioc = NULL;
    g_peb = 0;
    g_build = 0;
    g_build_checked = 0;
    if (!open_device())
        return 0;

    g_pdioc = (fNtDIOC)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                      "NtDeviceIoControlFile");
    if (!g_pdioc) {
        CloseHandle(g_dev);
        g_dev = NULL;
        return 0;
    }
    close_process_handles();
    g_build_checked = read_version();
    if (g_rr_pid)
        register_pid(g_rr_pid);
    return 1;
}

static DWORD WINAPI inject_worker_main(LPVOID parameter)
{
    (void)parameter;
    for (;;) {
        DWORD wait_rc = WaitForSingleObject(g_inject_async_event, INFINITE);
        if (wait_rc != WAIT_OBJECT_0)
            return 0;

        for (;;) {
            INJECT_JOB job;
            int have_job = 0;
            inject_async_lock();
            if (g_inject_async_stop) {
                inject_async_unlock();
                return 0;
            }
            if (g_inject_async_reopen_pending) {
                job = g_inject_async_reopen_job;
                g_inject_async_reopen_pending = 0;
                have_job = 1;
            } else if (g_inject_async_recovery_pending) {
                job = g_inject_async_recovery_job;
                g_inject_async_recovery_pending = 0;
                have_job = 1;
            } else if (g_inject_async_reselect_pending) {
                job = g_inject_async_reselect_job;
                g_inject_async_reselect_pending = 0;
                have_job = 1;
            } else if (g_inject_async_pending) {
                job = g_inject_async_job;
                g_inject_async_pending = 0;
                have_job = 1;
            }
            inject_async_unlock();
            if (!have_job)
                break;

            sm_apply_refocus_request();
            int consumed = 0;
            int fallback_accepted = 0;
            LONG status = 0;
            if (g_sm_state == INJ_BUILD_MISMATCH) {
                status = NTSTATUS_REVISION_MISMATCH;
            } else if (job.is_reopen) {
                inject_call_lock();
                const int reopened = inject_reopen_device_worker(1);
                sm_reset();
                InterlockedExchange(&g_inject_path, 0);
                InterlockedExchange(&g_inject_capable, -1);
                InterlockedExchange(&g_inject_service_retry_at, 0);
                InterlockedExchange(&g_inject_retry_at, 0);
                InterlockedExchange(&g_inject_retry_pause, 0);
                InterlockedExchange(&g_inject_wait_recovery, 0);
                InterlockedExchange(&g_inj_dev.paused,
                    InterlockedCompareExchange(&g_inject_async_focused, 0, 0)
                        ? 0 : 1);
                g_not_found_streak = 0;
                status = reopened ? 0 : -1;
                inject_call_unlock();
            } else {
                inject_call_lock();
                inject_reopen_device_worker(0);
                if (job.is_reselect) {
                    if (!InterlockedCompareExchange(
                            &g_inject_async_focused, 0, 0)) {
                        status = NTSTATUS_CANCELLED;
                    } else {
                        status = rr_drv_reselect_impl()
                            ? 0 : (LONG)g_inject_reselect_rc;
                        if (status != 0)
                            aimlogf("reselect-fail ntstatus=0x%08X",
                                    (unsigned)status);
                    }
                } else if (job.is_recovery) {
                    const int recovered = rr_drv_invalidate_queue_impl();
                    status = recovered ? 0 : InterlockedCompareExchange(
                        &g_inject_recovery_rc, 0, 0);
                    inject_recovery_complete(recovered);
                } else if (!InterlockedCompareExchange(
                               &g_inject_async_focused, 0, 0)) {
                    status = NTSTATUS_CANCELLED;
                } else {
                    consumed = rr_drv_inject_moves_impl(&job.move, 1);
                    status = InterlockedCompareExchange(
                        &g_inject_last_status, 0, 0);
                }
                inject_call_unlock();
                if (!job.is_reselect && !job.is_recovery &&
                    status == NTSTATUS_NOT_FOUND &&
                    !inject_queue_recovery()) {
                    aimlogf("inject recovery queue failed after STATUS_NOT_FOUND");
                    inject_park(GetTickCount(), INJECT_RETRY_TRANSIENT_MS);
                }
            }
            inject_publish_result(&job, consumed, status,
                                  fallback_accepted);
        }
    }
}

static int inject_worker_start(void)
{
    HANDLE event_handle;
    HANDLE thread_handle;
    inject_async_lock();
    if (g_inject_async_thread) {
        inject_async_unlock();
        return 1;
    }
    event_handle = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!event_handle) {
        inject_async_unlock();
        return 0;
    }
    g_inject_async_event = event_handle;
    g_inject_async_stop = 0;
    g_inject_async_pending = 0;
    g_inject_async_reselect_pending = 0;
    g_inject_async_reopen_pending = 0;
    g_inject_async_recovery_pending = 0;
    thread_handle = CreateThread(NULL, 0, inject_worker_main, NULL, 0, NULL);
    if (!thread_handle) {
        CloseHandle(g_inject_async_event);
        g_inject_async_event = NULL;
        inject_async_unlock();
        return 0;
    }
    g_inject_async_thread = thread_handle;
    inject_async_unlock();
    return 1;
}

static void inject_worker_stop(void)
{
    HANDLE thread_handle;
    HANDLE event_handle;
    inject_async_lock();
    thread_handle = g_inject_async_thread;
    event_handle = g_inject_async_event;
    if (!thread_handle) {
        inject_async_unlock();
        return;
    }
    g_inject_async_stop = 1;
    g_inject_async_pending = 0;
    g_inject_async_reselect_pending = 0;
    g_inject_async_reopen_pending = 0;
    g_inject_async_recovery_pending = 0;
    InterlockedExchange(&g_inject_reopen_pending, 0);
    InterlockedExchange(&g_inject_refocus_pending, 0);
    SetEvent(event_handle);
    inject_async_unlock();

    /* Shutdown may wait for an in-flight IOCTL; the render tick never does.
     * Keeping the device open until the worker exits avoids a stale
     * handle use while the synchronous driver call completes. */
    WaitForSingleObject(thread_handle, INFINITE);

    inject_async_lock();
    if (g_inject_async_thread == thread_handle) {
        CloseHandle(g_inject_async_thread);
        g_inject_async_thread = NULL;
    }
    if (g_inject_async_event == event_handle) {
        CloseHandle(g_inject_async_event);
        g_inject_async_event = NULL;
    }
    g_inject_async_stop = 0;
    inject_async_unlock();
}

int rr_drv_queue_move(int32_t dx, int32_t dy, int allow_sendinput_fallback,
                      RR_MOVE* displaced, uint64_t* sequence)
{
    INJECT_JOB old_job;
    int had_old = 0;
    uint64_t new_sequence;
    if (displaced) {
        displaced->dx = 0;
        displaced->dy = 0;
    }
    if (sequence) *sequence = 0;
    if (g_sm_state == INJ_BUILD_MISMATCH)
        return 0;
    if (!rr_drv_ready())
        return 0;

    inject_async_lock();
    if (g_inject_async_stop || !g_inject_async_thread ||
        !g_inject_async_event) {
        inject_async_unlock();
        return 0;
    }
    if (g_inject_async_pending) {
        old_job = g_inject_async_job;
        had_old = 1;
    }
    new_sequence = ++g_inject_async_next_sequence;
    if (!new_sequence)
        new_sequence = ++g_inject_async_next_sequence;
    g_inject_async_job.move.dx = dx;
    g_inject_async_job.move.dy = dy;
    g_inject_async_job.allow_sendinput_fallback =
        allow_sendinput_fallback ? 1 : 0;
    g_inject_async_job.is_reselect = 0;
    g_inject_async_job.is_reopen = 0;
    g_inject_async_job.is_recovery = 0;
    g_inject_async_job.sequence = new_sequence;
    g_inject_async_pending = 1;
    if (!SetEvent(g_inject_async_event)) {
        if (had_old) {
            g_inject_async_job = old_job;
            g_inject_async_pending = 1;
        } else {
            g_inject_async_pending = 0;
        }
        inject_async_unlock();
        return 0;
    }
    inject_async_unlock();

    if (had_old && displaced) {
        displaced->dx = old_job.move.dx;
        displaced->dy = old_job.move.dy;
    }
    if (had_old)
        InterlockedIncrement(&g_inj_coalesced);
    if (sequence) *sequence = new_sequence;
    return 1;
}

int rr_drv_queue_reselect(uint64_t* sequence)
{
    uint64_t new_sequence;
    if (sequence) *sequence = 0;
    if (g_sm_state == INJ_BUILD_MISMATCH)
        return 0;
    if (!rr_drv_ready())
        return 0;

    inject_async_lock();
    if (g_inject_async_stop || !g_inject_async_thread ||
        !g_inject_async_event) {
        inject_async_unlock();
        return 0;
    }
    new_sequence = ++g_inject_async_next_sequence;
    if (!new_sequence)
        new_sequence = ++g_inject_async_next_sequence;
    g_inject_async_reselect_job.move.dx = 0;
    g_inject_async_reselect_job.move.dy = 0;
    g_inject_async_reselect_job.allow_sendinput_fallback = 0;
    g_inject_async_reselect_job.is_reselect = 1;
    g_inject_async_reselect_job.is_reopen = 0;
    g_inject_async_reselect_job.is_recovery = 0;
    g_inject_async_reselect_job.sequence = new_sequence;
    g_inject_async_reselect_pending = 1;
    if (!SetEvent(g_inject_async_event)) {
        g_inject_async_reselect_pending = 0;
        inject_async_unlock();
        return 0;
    }
    inject_async_unlock();
    if (sequence) *sequence = new_sequence;
    return 1;
}

/* Recovery is serialized on the injection worker. It deliberately bypasses
 * the render thread and performs INVALIDATE followed by identity-checked
 * PROBE after a transport STATUS_NOT_FOUND. */
static int inject_queue_recovery(void)
{
    uint64_t new_sequence;
    if (g_sm_state == INJ_BUILD_MISMATCH)
        return 0;
    inject_async_lock();
    if (g_inject_async_stop || !g_inject_async_thread ||
        !g_inject_async_event) {
        inject_async_unlock();
        return 0;
    }
    if (g_inject_async_recovery_pending) {
        inject_async_unlock();
        return 1;
    }
    new_sequence = ++g_inject_async_next_sequence;
    if (!new_sequence)
        new_sequence = ++g_inject_async_next_sequence;
    g_inject_async_recovery_job.move.dx = 0;
    g_inject_async_recovery_job.move.dy = 0;
    g_inject_async_recovery_job.allow_sendinput_fallback = 0;
    g_inject_async_recovery_job.is_reselect = 0;
    g_inject_async_recovery_job.is_reopen = 0;
    g_inject_async_recovery_job.is_recovery = 1;
    g_inject_async_recovery_job.sequence = new_sequence;
    g_inject_async_recovery_pending = 1;
    if (!SetEvent(g_inject_async_event)) {
        g_inject_async_recovery_pending = 0;
        inject_async_unlock();
        return 0;
    }
    inject_async_unlock();
    return 1;
}

static int inject_queue_not_found_recovery(void)
{
    return inject_worker_start() && inject_queue_recovery();
}

static void inject_recovery_complete(int success)
{
    InterlockedExchange(&g_inject_wait_recovery, 0);
    if (g_sm_state == INJ_BUILD_MISMATCH)
        return;
    if (success) {
        InterlockedExchange(&g_build_mismatch_streak, 0);
        inject_note_path(0);
        InterlockedExchange(&g_inject_capable, -1);
        InterlockedExchange(&g_inject_service_retry_at, 0);
        InterlockedExchange(&g_inject_retry_at, 0);
        InterlockedExchange(&g_inject_retry_pause, 0);
        g_sm_state = INJ_REARMING;
        g_sm_ok_streak = 0;
        g_sm_fail_streak = 0;
        g_sm_backoff_ms = BACKOFF_BASE_MS;
        g_sm_dead_at = 0;
        strcpy_s(g_sm_reason, sizeof(g_sm_reason), "not-found-recovered");
    } else {
        inject_park(GetTickCount(), INJECT_RETRY_TRANSIENT_MS);
    }
}

static int inject_queue_reopen(void)
{
    uint64_t new_sequence;
    if (!inject_worker_start())
        return 0;

    inject_async_lock();
    if (g_inject_async_stop || !g_inject_async_thread ||
        !g_inject_async_event) {
        inject_async_unlock();
        return 0;
    }
    if (g_inject_async_reopen_pending) {
        inject_async_unlock();
        return 1;
    }
    new_sequence = ++g_inject_async_next_sequence;
    if (!new_sequence)
        new_sequence = ++g_inject_async_next_sequence;
    g_inject_async_reopen_job.move.dx = 0;
    g_inject_async_reopen_job.move.dy = 0;
    g_inject_async_reopen_job.allow_sendinput_fallback = 0;
    g_inject_async_reopen_job.is_reselect = 0;
    g_inject_async_reopen_job.is_reopen = 1;
    g_inject_async_reopen_job.is_recovery = 0;
    g_inject_async_reopen_job.sequence = new_sequence;
    InterlockedExchange(&g_inject_reopen_pending, 1);
    g_inject_async_reopen_pending = 1;
    if (!SetEvent(g_inject_async_event)) {
        g_inject_async_reopen_pending = 0;
        InterlockedExchange(&g_inject_reopen_pending, 0);
        inject_async_unlock();
        return 0;
    }
    inject_async_unlock();
    return 1;
}

int rr_drv_poll_inject_result(uint64_t* completion_cursor,
                              RR_INJECT_RESULT* out)
{
    uint64_t latest, oldest, wanted;
    int found = 0;
    if (!completion_cursor || !out)
        return 0;
    inject_async_lock();
    latest = g_inject_async_next_completion;
    if (latest <= *completion_cursor) {
        inject_async_unlock();
        return 0;
    }
    oldest = latest > INJECT_RESULT_CAP
        ? latest - INJECT_RESULT_CAP + 1 : 1;
    wanted = *completion_cursor + 1;
    if (wanted < oldest)
        wanted = oldest;
    for (; wanted <= latest; ++wanted) {
        RR_INJECT_RESULT* slot =
            &g_inject_async_results[(wanted - 1) % INJECT_RESULT_CAP];
        if (slot->completion_id == wanted) {
            *out = *slot;
            *completion_cursor = wanted;
            found = 1;
            break;
        }
    }
    inject_async_unlock();
    return found;
}

int rr_drv_drain_results(uint64_t* completion_cursor,
                         RR_INJECT_RESULT* out, int capacity)
{
    int count = 0;
    if (!completion_cursor || !out || capacity <= 0)
        return 0;
    while (count < capacity &&
           rr_drv_poll_inject_result(completion_cursor, &out[count]))
        ++count;
    return count;
}

/* Read the live ring capacity. Caller must hold inject_call_lock. */
static int inject_query_queue_capacity(ULONG* free_cap, ULONG* total_cap) {
    RTCIO_QUEUE_CAPACITY capacity;
    IO_STATUS_BLOCK ios;
    NTSTATUS st;
    if (!rr_drv_ready()) return 0;
    memset(&capacity, 0, sizeof(capacity));
    memset(&ios, 0, sizeof(ios));
    st = g_pdioc(g_dev, NULL, NULL, NULL, &ios, IOCTL_RTCIO_QUEUE_CAP,
                 NULL, 0, &capacity, (ULONG)sizeof(capacity));
    g_calls++;
    if (st < 0) { g_last_error = (long)st; return 0; }
    if (ios.Status < 0) { g_last_error = (long)ios.Status; return 0; }
    if (capacity.total_capacity == 0 ||
        capacity.free_capacity > capacity.total_capacity) {
        g_last_error = NTSTATUS_DATA_ERROR;
        return 0;
    }
    if (free_cap) *free_cap = capacity.free_capacity;
    if (total_cap) *total_cap = capacity.total_capacity;
    return 1;
}

static int rr_drv_inject_probe_impl(void) {
    ULONG free_cap = 0, total_cap = 0;
    if (!rr_drv_ready()) {
        InterlockedExchange(&g_inject_capable, 0);
        return 0;
    }
    if (inject_query_queue_capacity(&free_cap, &total_cap)) {
        InterlockedExchange(&g_inject_capable, 1);
        g_inj_total_cap = total_cap;
        sm_note_pending((LONG)(total_cap - free_cap));
        return 1;
    }
    InterlockedExchange(&g_inject_capable, 0);
    return 0;
}

int rr_drv_inject_probe(void) {
    int available;
    inject_call_lock();
    available = rr_drv_inject_probe_impl();
    inject_call_unlock();
    return available;
}

static int rr_drv_invalidate_queue_impl(void)
{
    RTCIO_QUEUE_CAPACITY capacity;
    IO_STATUS_BLOCK ios;
    NTSTATUS st;
    LONG status;

    if (!rr_drv_ready()) {
        InterlockedExchange(&g_inject_recovery_rc, -1);
        return 0;
    }

    memset(&ios, 0, sizeof(ios));
    st = g_pdioc(g_dev, NULL, NULL, NULL, &ios, IOCTL_RTCIO_INVALIDATE,
                 NULL, 0, NULL, 0);
    ++g_calls;
    status = st < 0 ? (LONG)st : (LONG)ios.Status;
    if (status < 0) {
        g_last_error = status;
        InterlockedExchange(&g_inject_recovery_rc, status);
        aimlogf("inject-recovery INVALIDATE failed ntstatus=0x%08X",
                (unsigned)status);
        return 0;
    }

    /* INVALIDATE only clears the queue state; it does not refresh the cached
     * MouClass device references. STATUS_NOT_FOUND means those references may
     * be stale, so force the driver's full probe/reselect before validating
     * queue capacity. */
    if (!rr_drv_reselect_impl()) {
        status = (LONG)g_inject_reselect_rc;
        g_last_error = status;
        InterlockedExchange(&g_inject_recovery_rc, status);
        aimlogf("inject-recovery RESELECT failed ntstatus=0x%08X",
                (unsigned)status);
        return 0;
    }

    /* Validate the direct queue used by this overlay after device references
     * have been re-resolved. */
    memset(&capacity, 0, sizeof(capacity));
    memset(&ios, 0, sizeof(ios));
    st = g_pdioc(g_dev, NULL, NULL, NULL, &ios, IOCTL_RTCIO_QUEUE_CAP,
                 NULL, 0, &capacity, (ULONG)sizeof(capacity));
    ++g_calls;
    status = st < 0 ? (LONG)st : (LONG)ios.Status;
    if (status >= 0 &&
        (ios.Information < sizeof(capacity) ||
         capacity.total_capacity == 0 ||
         capacity.free_capacity > capacity.total_capacity))
        status = NTSTATUS_DATA_ERROR;

    if (status < 0) {
        g_last_error = status;
        InterlockedExchange(&g_inject_recovery_rc, status);
        aimlogf("inject-recovery QUEUE_CAP failed ntstatus=0x%08X bytes=%llu "
                "free=%u total=%u",
                (unsigned)status, (unsigned long long)ios.Information,
                capacity.free_capacity, capacity.total_capacity);
        return 0;
    }

    g_inj_total_cap = capacity.total_capacity;
    sm_note_pending((LONG)(capacity.total_capacity - capacity.free_capacity));
    sm_clear_build_mismatch_streak();
    InterlockedExchange(&g_inject_recovery_rc, 0);
    aimlogf("inject-recovery INVALIDATE+QUEUE_CAP ok free=%u total=%u",
            capacity.free_capacity, capacity.total_capacity);
    return 1;
}

int rr_drv_inject_path(void) {
    return g_inject_path;
}

int rr_drv_inject_available(void) {
    return g_inject_capable;
}

static int rr_drv_reselect_impl(void) {
    IO_STATUS_BLOCK ios;
    NTSTATUS st;
    if (g_sm_state == INJ_BUILD_MISMATCH) {
        g_inject_reselect_rc = NTSTATUS_REVISION_MISMATCH;
        return 0;
    }
    if (!rr_drv_ready()) { g_inject_reselect_rc = -1; return 0; }
    memset(&ios, 0, sizeof(ios));
    st = g_pdioc(g_dev, NULL, NULL, NULL, &ios, IOCTL_RTCIO_RESELECT,
                 NULL, 0, NULL, 0);
    g_calls++;
    if (st < 0) { g_last_error = (long)st; g_inject_reselect_rc = (int)st; return 0; }
    if (ios.Status < 0) { g_last_error = (long)ios.Status; g_inject_reselect_rc = (int)ios.Status; return 0; }
    g_inject_reselect_rc = 0;
    return 1;
}

int rr_drv_reselect(void) {
    int selected;
    inject_call_lock();
    selected = rr_drv_reselect_impl();
    inject_call_unlock();
    return selected;
}

void rr_drv_reset_inject_path(void) {
    inject_call_lock();
    InterlockedExchange(&g_inject_path, 0);
    InterlockedExchange(&g_inject_retry_at, 0);
    InterlockedExchange(&g_inject_retry_pause, 0);
    InterlockedExchange(&g_inject_wait_recovery, 0);
    InterlockedExchange(&g_inject_service_retry_at, 0);
    inject_call_unlock();
}

void rr_drv_inject_stat(RR_INJECT_STAT* out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->path        = g_inject_path;
    out->capable     = g_inject_capable;
    out->service_rc  = g_inject_service_rc;
    out->buffered_rc = g_inject_buffered_rc;
    out->reselect_rc = g_inject_reselect_rc;
    out->attempts    = g_inject_attempts;
    out->delivered   = g_inject_moves;
    out->refused      = g_inject_refused;
    out->refused_busy = g_inject_refused_busy;
    out->switches     = g_inject_switches;
    out->inj_state   = (int)g_sm_state;
    out->fail_streak = g_sm_fail_streak;
    out->backoff_ms  = (int)g_sm_backoff_ms;
    out->coalesced   = g_inj_coalesced;
}

const char* rr_drv_inject_state_name(void) {
    switch (g_sm_state) {
        case INJ_VERIFIED:  return "VERIFIED";
        case INJ_DEGRADED:  return "DEGRADED";
        case INJ_DEAD:      return "DEAD";
        case INJ_REARMING:  return "REARMING";
        case INJ_NO_DRIVER: return "NO_DRIVER";
        case INJ_BUILD_MISMATCH: return "BUILD_MISMATCH";
        default:            return "UNPROBED";
    }
}

/* On unfocus: freeze fail streak and pause the state machine. Refocus requests
 * rearming atomically; the worker performs any required device reopen/reselect
 * so this call never waits behind a synchronous IOCTL. */
void rr_drv_set_inject_focused(int focused) {
    const LONG value = focused ? 1 : 0;
    const LONG was_focused = InterlockedExchange(&g_sm_focused, value);
    InterlockedExchange(&g_inject_async_focused, value);
    if (!value && was_focused) {
        InterlockedExchange(&g_inj_dev.paused, 1);
        InterlockedExchange(&g_sm_fail_streak, 0);
        InterlockedExchange(&g_inject_refocus_pending, 0);
        InterlockedExchange(&g_inject_reopen_pending, 0);
    } else if (value && !was_focused) {
        InterlockedExchange(&g_inj_dev.paused, 0);
        sm_note_pending(0);
        if (g_sm_state == INJ_BUILD_MISMATCH)
            return;
        if (g_sm_state == INJ_NO_DRIVER) {
            InterlockedExchange(&g_inject_reopen_pending, 1);
            InterlockedExchange(&g_inject_path, 0);
            InterlockedExchange(&g_inject_retry_at, 0);
            InterlockedExchange(&g_inject_retry_pause, 0);
            InterlockedExchange(&g_inject_wait_recovery, 0);
        }
        InterlockedExchange(&g_inject_refocus_pending, 1);
    }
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
