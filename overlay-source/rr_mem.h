/* rr_mem.h - Driver transport and target-memory access for ROB RUN.
 *
 * The client opens \\.\RtcIo (signed nvvhci.sys, RTCIO build 4089) and
 * exchanges METHOD_BUFFERED IOCTLs using the packed 4096-byte RTCIO_CMD.
 * Target reads require the PID to be registered first and are chunked to the
 * driver's 4040-byte reply budget. Modules come from the driver's loader-list
 * walk, with a PEB walk fallback. Windows structure offsets used by that
 * fallback are layout assumptions for the supported x64 build; verify them
 * when changing Windows versions.
 *
 * RTCIO 4089 has no write, region-query, remote-alloc, thread-context or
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
long     rr_drv_last_error(void);/* last negative NTSTATUS from the driver    */

/* Request process hiding (hide != 0) or restoration (hide == 0).
 * RTCIO 4089 does not implement this operation: it always returns 0.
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
 * RTCIO 4089 is read-only, so this reports 0 unless RR_WRITE_FALLBACK is
 * compiled in; write-dependent features are gated on it.
 */
int  rr_write_available(void);
int  rr_write(uint64_t addr, const void* in, size_t n);

/* Relative mouse movement through the driver's MouClass injection path
 * (IOCTL_RTCIO_INJECT, with IOCTL_RTCIO_INJECT_BUFFERED as the fallback when
 * the class service callback is not attached). This is not a memory write and
 * works with the signed image: the moves reach the mouse class driver as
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
int  rr_drv_inject_move(int32_t dx, int32_t dy);   /* 1 = delivered          */
int  rr_drv_inject_probe(void);                    /* 1 = buffered queue available */
int  rr_drv_inject_path(void);                     /* -1 failed, 0 unresolved, 1/2 path */
int  rr_drv_inject_available(void);                /* -1 unknown, 0 queue absent, 1 ready */
/* Make the driver forget its cached MouClass class-device/file pair so the next
 * injection re-resolves them. The driver also does this by itself after 150 ms
 * of an unconsumed write; this is the client-side trigger. 1 = accepted. */
int  rr_drv_reselect(void);
long rr_stat_injected(void);                       /* moves delivered this session  */

/* One memory-region descriptor for a target address. RTCIO 4089 has no region
 * operation: the client uses VirtualQueryEx on the target and falls back to a
 * page-granular readability probe when the handle is refused.
 */
typedef struct RR_REGION {
    uint64_t base, size;
    uint32_t state, protect, type;
} RR_REGION;
int  rr_query_region(uint64_t addr, RR_REGION* out);

/* RTCIO 4089 does not implement remote allocation.
 * Always returns 0 and stores 0 in *out.
 */
int  rr_drv_alloc_remote(uint32_t pid, size_t size, uint32_t protect, uint64_t* out);

/* Read a thread's user-mode context. RTCIO 4089 does not implement this;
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
