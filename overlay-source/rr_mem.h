/* rr_mem.h - Driver transport and target-memory access for ROB RUN.
 *
 * The client opens \\.\NvvHci using the RTCIO build-4103 source ABI and
 * exchanges METHOD_BUFFERED IOCTLs using the packed 4096-byte RTCIO_CMD.
 * Target reads require the PID to be registered first and are chunked to the
 * driver's 4040-byte reply budget. Modules come from the driver's loader-list
 * walk, with a PEB walk fallback. Windows structure offsets used by that
 * fallback are layout assumptions for the supported x64 build; verify them
 * when changing Windows versions.
 *
 * RTCIO 4096 has no write, region-query, remote-alloc, thread-context or
 * process-hide operation. Those entry points stay declared so callers keep
 * compiling; they report failure. rr_write_available() is the feature flag the
 * menu uses to mark write-dependent options as unavailable.
 */
#ifndef RR_MEM_H
#define RR_MEM_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Lifecycle. */
int  rr_drv_open(void);          /* 1 = device open and PID registered       */
void rr_drv_close(void);
int  rr_drv_live(void);          /* 1 = a successful read happened           */
int  rr_drv_ready(void);         /* 1 = device open                          */
unsigned rr_drv_build(void);     /* build reported by GET_VERSION, 0 = none  */
unsigned rr_drv_expected_build(void);
long     rr_drv_last_error(void);/* last negative NTSTATUS from the driver    */

/* Request process hiding (hide != 0) or restoration (hide == 0).
 * RTCIO 4096 does not implement this operation: it always returns 0.
 * Callers must treat 0 as "not hidden" and keep their own styling.
 */
int  rr_drv_hide_process(uint32_t pid, int hide);

/* Raw access. Requests larger than 4040 bytes are split internally; the whole
 * span must succeed, a partial copy is reported as a failed read.
 */
int  rr_read (uint64_t addr, void* out, size_t n);

/* Read up to 64 address/size/destination items per call. Contiguous items are
 * merged into one range read and split back into the destinations. Return the
 * successful-item count, zero for an invalid/empty request, or -1 when no item
 * succeeded. Only successful items are copied; callers can retry with rr_read().
 */
typedef struct RR_RD_REQ {
    uint64_t addr;
    uint32_t size;
    void*    dst;
} RR_RD_REQ;
int  rr_read_batch(RR_RD_REQ* items, int n);
extern long g_batch_status, g_batch_info, g_batch_expected;

/* 1 when a write path exists, 0 when the backend is read-only.
 * RTCIO 4096 is read-only, so this reports 0 unless RR_WRITE_FALLBACK is
 * compiled in; write-dependent features are gated on it.
 */
int  rr_write_available(void);
int  rr_write(uint64_t addr, const void* in, size_t n);

/* Relative mouse movement through the driver's direct MouClass queue path
 * (IOCTL_RTCIO_INJECT_BUFFERED). This is not a memory write and
 * works with the matching driver image: the moves reach the mouse class driver as
 * hardware-shaped MOUSE_INPUT_DATA reports, bypassing the user-mode input queue.
 *
 * dx/dy are relative counts in mouse-movement units.
 * Return the number of moves the driver delivered (0 on refusal or when the
 * class stack is unavailable). At most 64 moves per call.
 */
typedef struct RR_MOVE {
    int32_t dx, dy;
} RR_MOVE;
int  rr_drv_inject_moves(RR_MOVE* moves, int count);
int  rr_drv_inject_move(int32_t dx, int32_t dy);   /* 1 only when consumed == 1 */
/* Tick-safe path: queues one logical move for the dedicated injection worker.
 * It never waits for an IOCTL. If an unstarted request is displaced by the
 * latest move, it is returned so the caller can preserve it as carry. */
int  rr_drv_queue_move(int32_t dx, int32_t dy, int allow_sendinput_fallback,
                       RR_MOVE* displaced, uint64_t* sequence);
int  rr_drv_queue_reselect(uint64_t* sequence);
typedef struct RR_INJECT_RESULT {
    uint64_t sequence;          /* request sequence assigned at enqueue      */
    uint64_t completion_id;     /* monotonically increasing completion ID    */
    int32_t  dx, dy;
    int32_t  status;            /* NTSTATUS-style transport result           */
    uint32_t requested_count;
    uint32_t consumed;           /* confirmed driver consumption              */
    int32_t  path;
    uint32_t completed_at_ms;
    uint8_t  fallback_accepted;  /* reserved; MouClass-only path always reports 0 */
    uint8_t  reserved[3];
} RR_INJECT_RESULT;
/* Drain completed worker results without waiting. Cursor starts at zero. */
int  rr_drv_poll_inject_result(uint64_t* completion_cursor,
                               RR_INJECT_RESULT* out);
/* Drain up to capacity completed worker results without waiting. Returns the
 * number written; call again while the return equals capacity. */
int  rr_drv_drain_results(uint64_t* completion_cursor,
                          RR_INJECT_RESULT* out, int capacity);
int  rr_drv_inject_probe(void);                    /* 1 = buffered queue available */
int  rr_drv_inject_path(void);                     /* -1 failed, 0 unresolved, 1/2 path */
int  rr_drv_inject_available(void);                /* -1 unknown, 0 queue absent, 1 ready */
/* Make the driver forget its cached MouClass class-device/file pair so the next
 * injection re-resolves them. The driver also does this by itself after 150 ms
 * of an unconsumed write; this is the client-side trigger. 1 = accepted. */
int  rr_drv_reselect(void);
void rr_drv_reset_inject_path(void); /* force path=0 and clear retry timer */
long rr_stat_injected(void);                       /* moves delivered this session  */
/* Transport snapshot for the aim log: last status per path, attempt and
 * delivery counters, and how often the transport switched paths. */
typedef struct RR_INJECT_STAT {
    int  path;            /* rr_drv_inject_path()                    */
    int  capable;         /* rr_drv_inject_available(): -1/0/1       */
    int  service_rc;      /* last service-callback result            */
    int  buffered_rc;     /* last ring-queue result                  */
    int  reselect_rc;     /* last RESELECT result                    */
    long attempts;        /* inject calls made                       */
    long delivered;       /* moves the driver accepted               */
    long refused;         /* calls that delivered nothing            */
    long refused_busy;    /* subset of refused: NTSTATUS_DEVICE_BUSY */
    unsigned switches;    /* transport path changes                  */
    /* Reliability state machine fields (added for DEAD/REARMING support) */
    int  inj_state;       /* 0=unprobed 1=verified 2=degraded 3=dead 4=rearming */
    int  fail_streak;     /* consecutive focused failures            */
    int  backoff_ms;      /* current re-arm backoff in ms            */
    long coalesced;       /* frames skipped due to backpressure      */
} RR_INJECT_STAT;
void rr_drv_inject_stat(RR_INJECT_STAT* out);

/* Reliability state name: "UNPROBED" / "VERIFIED" / "DEGRADED" / "DEAD" / "REARMING" */
const char* rr_drv_inject_state_name(void);

/* Inform the transport whether the game window is focused.
 * Unfocused: failure counters are frozen; DEAD backoff keeps running (re-arm is not blocked).
 * Focused: normal penalty counting resumes. */
void rr_drv_set_inject_focused(int focused);
/* Request a worker-side device reopen to reconnect to MouClass. Resets the
 * state machine to UNPROBED and clears the NOT_FOUND counter. */
void rr_drv_reopen(void);
/* Called from WM_INPUT when physical mouse motion is detected.
 * Tells the transport that an IOCTL error in the next 100 ms is likely a
 * transient collision with the physical device, not a driver health event. */
void rr_drv_note_physical_input(void);

/* One memory-region descriptor for a target address. RTCIO 4096 has no region
 * operation: the client uses VirtualQueryEx on the target and falls back to a
 * page-granular readability probe when the handle is refused.
 */
typedef struct RR_REGION {
    uint64_t base, size;
    uint32_t state, protect, type;
} RR_REGION;
int  rr_query_region(uint64_t addr, RR_REGION* out);

/* RTCIO 4096 does not implement remote allocation.
 * Always returns 0 and stores 0 in *out.
 */
int  rr_drv_alloc_remote(uint32_t pid, size_t size, uint32_t protect, uint64_t* out);

/* Read a thread's user-mode context. RTCIO 4096 does not implement this;
 * rr_drv_get_context() returns -1 and zeroes *out.
 */
typedef struct RR_THREAD_CTX {
    uint64_t rip, rsp, rbp, rflags;
    uint32_t tid, ok;
} RR_THREAD_CTX;
long rr_drv_get_context(uint32_t thread_id, RR_THREAD_CTX* out);

/* Small-read helpers return zero on failure. Check rr_ok() to distinguish
 * a failed read from a successfully read zero.
 */
uint64_t rr_u64(uint64_t addr);
uint32_t rr_u32(uint64_t addr);
int32_t  rr_i32(uint64_t addr);
float    rr_f32(uint64_t addr);
int      rr_ok(void);            /* 1 = the last small read succeeded        */

/* Target process. */
extern uint32_t g_rr_pid;
int      rr_attach(const char* exe_name);   /* 0 = not running              */
/* Return 1 if the PID appears in the process snapshot, 0 if absent, or
 * -1 if enumeration fails. A failed snapshot is not evidence of absence.
 */
int      rr_process_visible(uint32_t pid);
uint64_t rr_image_base(void);               /* IOCTL_RTCIO_BASE             */
uint64_t rr_peb(void);                      /* Cached target PEB address. */

/* Module lookup. The driver's loader-list walk answers first; the PEB walk is
 * the fallback. name is case-insensitive, e.g. "GameAssembly.dll". On success
 * *base is the loaded base and *size the SizeOfImage. */
int rr_module(const char* name, uint64_t* base, uint32_t* size);

/* Enumerates the target's loaded modules (driver list, PEB fallback). names is
 * a flat buffer of max entries x 64 bytes. Returns the number written. Used by
 * --probe to show that module enumeration is alive even when no IL2CPP module
 * is present in the target. */
int rr_modules(char* names, uint64_t* bases, uint32_t* sizes, int max);

/* Pattern scan over a module image. */
/* Pattern mask: x matches a fixed byte and ? matches any byte. Return
 * the number of hits, up to max_hits, and fill hits[] with absolute addresses.
 */
int rr_scan(uint64_t start, uint64_t size, const uint8_t* pat, const char* mask,
            uint64_t* hits, int max_hits);

/* Diagnostics. */
long rr_stat_calls(void);        /* IOCTLs since the last reset              */
long rr_stat_bytes(void);
void rr_stat_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* RR_MEM_H */
