/* Offline tests for the rr_mem.c mouse-injection path state machine.
 * Includes the real rr_mem.c and replaces g_pdioc with a fake IOCTL handler;
 * no device is opened and no input is sent. */
#include <stdio.h>
#include <string.h>

#include "rr_mem.c"

#ifndef STATUS_SUCCESS
#define STATUS_SUCCESS ((NTSTATUS)0x00000000L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif

static int failures;
#define CHECK(cond, msg) do { \
    if (!(cond)) { ++failures; printf("FAIL: %s\n", msg); } \
    else printf("PASS: %s\n", msg); \
} while (0)

static int fake_svc_rc, fake_buf_rc;
static int fake_svc_calls, fake_buf_calls;
static ULONG fake_total_capacity = 99, fake_free_capacity = 99;
static volatile LONG fake_ioctl_thread_id;
static volatile LONG fake_block_ioctl;
static volatile LONG fake_recovery_probe_seen;
static ULONG fake_ioctl_codes[16];
static int fake_ioctl_code_count;
static HANDLE fake_ioctl_entered_event;
static HANDLE fake_ioctl_release_event;

static NTSTATUS fake_inject(RTCIO_INJECT* inj, int rc) {
    inj->consumed = rc > 0 ? (ULONG)rc : 0;
    inj->free_capacity = rc > 0 ? fake_free_capacity : 0u;
    return rc < 0 ? (NTSTATUS)rc : STATUS_SUCCESS;
}

static NTSTATUS WINAPI fake_ioctl(HANDLE dev, HANDLE ev, PIO_APC_ROUTINE apc,
    PVOID ctx, PIO_STATUS_BLOCK ios, ULONG code, PVOID in, ULONG in_len,
    PVOID out, ULONG out_len) {
    (void)dev; (void)ev; (void)apc; (void)ctx;
    (void)out;
    InterlockedExchange(&fake_ioctl_thread_id, (LONG)GetCurrentThreadId());
    if (fake_ioctl_code_count < (int)(sizeof(fake_ioctl_codes) /
                                      sizeof(fake_ioctl_codes[0])))
        fake_ioctl_codes[fake_ioctl_code_count++] = code;
    if (InterlockedCompareExchange(&fake_block_ioctl, 0, 0)) {
        SetEvent(fake_ioctl_entered_event);
        WaitForSingleObject(fake_ioctl_release_event, INFINITE);
    }
    if (ios) ios->Status = STATUS_SUCCESS;
    if (code == IOCTL_RTCIO_INJECT) {
        ++fake_svc_calls;
        return fake_inject((RTCIO_INJECT*)in, fake_svc_rc);
    }
    if (code == IOCTL_RTCIO_INJECT_BUF) {
        ++fake_buf_calls;
        return fake_inject((RTCIO_INJECT*)in, fake_buf_rc);
    }
    if (code == IOCTL_RTCIO_INVALIDATE)
        return STATUS_SUCCESS;
    if (code == IOCTL_RTCIO_RESELECT)
        return STATUS_SUCCESS;
    if (code == IOCTL_RTCIO_QUEUE_CAP) {
        RTCIO_QUEUE_CAPACITY* capacity = (RTCIO_QUEUE_CAPACITY*)out;
        if (!capacity || out_len < sizeof(*capacity))
            return STATUS_NOT_SUPPORTED;
        capacity->free_capacity = fake_free_capacity;
        capacity->total_capacity = fake_total_capacity;
        if (ios) ios->Information = sizeof(*capacity);
        InterlockedExchange(&fake_recovery_probe_seen, 1);
        return STATUS_SUCCESS;
    }
    if (code == IOCTL_RTCIO_PROBE) {
        RTCIO_PROBE_OUT* probe = (RTCIO_PROBE_OUT*)in;
        if (!probe || in_len < sizeof(*probe) || out_len < sizeof(*probe))
            return STATUS_NOT_SUPPORTED;
        if (probe->abi_version != RTCIO_ABI_VERSION ||
            probe->build_id != RTCIO_BUILD_ID)
            return (NTSTATUS)NTSTATUS_REVISION_MISMATCH;
        probe->generation = 7;
        probe->abi_version = RTCIO_ABI_VERSION;
        probe->build_id = RTCIO_BUILD_ID;
        if (ios) ios->Information = sizeof(*probe);
        InterlockedExchange(&fake_recovery_probe_seen, 1);
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}

static void reset_state(int svc_rc, int buf_rc) {
    inject_worker_stop();
    g_dev = (HANDLE)(uintptr_t)1;
    g_pdioc = fake_ioctl;
    g_inject_path = 0;
    g_inject_service_retry_at = 0;
    g_inject_capable = -1;
    g_inject_retry_at = 0;
    g_inject_retry_pause = 0;
    g_inject_wait_recovery = 0;
    g_inject_moves = 0;
    g_inject_attempts = 0;
    g_inject_refused = 0;
    g_inject_switches = 0;
    g_inject_refused_busy = 0;
    g_inj_coalesced = 0;
    g_not_found_streak = 0;
    g_inject_service_rc = 0;
    g_inject_buffered_rc = 0;
    InterlockedExchange(&g_inject_recovery_rc, 0);
    g_sm_state = INJ_UNPROBED;
    g_sm_ok_streak = 0;
    g_sm_fail_streak = 0;
    InterlockedExchange(&g_build_mismatch_streak, 0);
    g_sm_backoff_ms = BACKOFF_BASE_MS;
    g_sm_dead_at = 0;
    g_sm_focused = 1;
    g_inj_dev.local_pending = 0;
    g_inj_dev.pending_at = 0;
    g_inj_dev.paused = 0;
    g_inj_total_cap = 64;
    fake_total_capacity = 99;
    fake_free_capacity = 99;
    InterlockedExchange(&g_inject_async_focused, 1);
    InterlockedExchange(&g_inject_refocus_pending, 0);
    InterlockedExchange(&g_inject_reopen_pending, 0);
    fake_svc_rc = svc_rc;
    fake_buf_rc = buf_rc;
    fake_svc_calls = 0;
    fake_buf_calls = 0;
    fake_ioctl_code_count = 0;
    InterlockedExchange(&fake_recovery_probe_seen, 0);
    InterlockedExchange(&fake_ioctl_thread_id, 0);
    InterlockedExchange(&fake_block_ioctl, 0);
}

static int wait_for_recovery_complete(void) {
    for (int wait = 0; wait < 1000; ++wait) {
        if (!InterlockedCompareExchange(&g_inject_wait_recovery, 0, 0) &&
            g_inject_path == 0)
            return 1;
        Sleep(1);
    }
    return 0;
}

int main(void) {
    /* 1. NOT_FOUND blocks retries only while direct-queue recovery is pending. */
    reset_state((int)0xC0000225L, 1);
    {
        RR_MOVE move = {3, 4};
        g_inject_path = INJECT_SERVICE;
        inject_call_lock();
        int first = rr_drv_inject_moves_impl(&move, 1);
        int waiting = g_inject_path == -1 && g_inject_wait_recovery &&
                      g_inject_retry_pause == 0;
        int immediate = rr_drv_inject_moves_impl(&move, 1);
        int calls = fake_svc_calls == 1 && fake_buf_calls == 0;
        inject_call_unlock();
        CHECK(first == 0 && waiting,
              "NOT_FOUND waits for ordered recovery without a timed backoff");
        CHECK(immediate == 0 && calls,
              "moves are refused during recovery without another IOCTL");
    }
    CHECK(g_inject_service_rc == (int)0xC0000225L && g_inject_moves == 0,
          "NOT_FOUND status is recorded without claiming delivery");

    /* 2. Worker recovery clears the park; the next move needs no 2 s wait. */
    reset_state((int)0xC0000225L, 1);
    g_inject_path = INJECT_SERVICE;
    CHECK(rr_drv_inject_move(1, 1) == 0,
          "SERVICE NOT_FOUND is reported as undelivered");
    CHECK(wait_for_recovery_complete() && !g_inject_retry_pause,
          "successful INVALIDATE + QUEUE_CAP clears the NOT_FOUND park");
    fake_buf_rc = 1;
    CHECK(rr_drv_inject_move(2, 2) == 1 &&
          g_inject_path == INJECT_BUFFERED,
          "movement retries immediately after recovery, without 2 s backoff");
    CHECK(fake_svc_calls == 1 && fake_buf_calls == 1 && g_inject_moves == 1,
          "post-recovery attempt resumes directly on BUFFERED");

    /* 3. STATUS_NOT_SUPPORTED parks for the long retry interval. */
    reset_state((int)0xC00000BBL, (int)0xC00000BBL);
    g_inject_path = INJECT_SERVICE;
    CHECK(rr_drv_inject_move(1, 1) == 0 && g_inject_path == -1,
          "SERVICE NOT_SUPPORTED parks the transport");
    CHECK(fake_svc_calls == 1 && fake_buf_calls == 0,
          "unsupported service does not issue a doomed BUFFERED call");
    Sleep(150);
    CHECK(rr_drv_inject_move(1, 1) == 0 && fake_svc_calls == 1,
          "unsupported transport stays parked during short retry window");

    /* 4. Mid-session BUFFERED NOT_FOUND also recovers without timed parking. */
    reset_state(NTSTATUS_DEVICE_BUSY, 1);
    g_inject_path = INJECT_SERVICE;
    CHECK(rr_drv_inject_move(4, 0) == 1 && g_inject_path == INJECT_BUFFERED,
          "initial BUFFERED delivery succeeds");
    fake_buf_rc = (int)0xC0000225L;
    {
        int mid_result = rr_drv_inject_move(4, 0);
        CHECK(mid_result == 0 && g_inject_path == -1,
          "mid-session BUFFERED NOT_FOUND queues recovery");
    }
    CHECK(fake_svc_calls == 1 && fake_buf_calls == 2,
          "mid-session BUFFERED failure does not invoke SERVICE callback");
    CHECK(wait_for_recovery_complete() && !g_inject_retry_pause,
          "buffered NOT_FOUND recovery clears the timed park");
    fake_buf_rc = 1;
    CHECK(rr_drv_inject_move(4, 0) == 1 && g_inject_path == INJECT_BUFFERED,
          "mid-session transport resumes immediately after QUEUE_CAP");
    CHECK(fake_svc_calls == 1 && fake_buf_calls == 3 && g_inject_moves == 2,
          "recovery resumes on BUFFERED without the SERVICE callback");

    /* 5. Default movement uses BUFFERED directly, independent of SERVICE. */
    reset_state(1, 1);
    CHECK(rr_drv_inject_move(5, 5) == 1 && g_inject_path == INJECT_BUFFERED,
          "BUFFERED is selected as the default movement path");
    CHECK(fake_svc_calls == 0 && fake_buf_calls == 1,
          "default movement does not depend on the failing SERVICE callback");

    /* 6. A momentarily full BUFFERED queue (rc 0) is not treated as outage. */
    reset_state(NTSTATUS_DEVICE_BUSY, 0);
    g_inject_path = INJECT_SERVICE;
    CHECK(rr_drv_inject_move(1, 0) == 0 && g_inject_path == INJECT_BUFFERED,
          "buffered zero-consumed keeps the BUFFERED path selected");
    CHECK(fake_svc_calls == 1 && fake_buf_calls == 1,
          "SERVICE transient failure falls through to a zero-consumed BUFFERED response");
    CHECK(rr_drv_inject_move(1, 0) == 0 &&
          fake_svc_calls == 1 && fake_buf_calls == 2,
          "zero-consumed retries BUFFERED without parking or re-probing");

    /* 7. Client reset clears the parked retry timer. */
    reset_state((int)0xC0000225L, (int)0xC0000225L);
    g_inject_path = INJECT_SERVICE;
    CHECK(rr_drv_inject_move(1, 0) == 0 && g_inject_path == -1,
          "failing transport is parked before reset");
    fake_buf_rc = 1;
    fake_svc_rc = NTSTATUS_DEVICE_BUSY;
    rr_drv_reset_inject_path();
    CHECK(g_inject_path == 0 && g_inject_retry_pause == 0,
          "reset clears path and retry pause");
    CHECK(rr_drv_inject_move(1, 0) == 1 && g_inject_path == INJECT_BUFFERED,
          "reset retries immediately and delivers via BUFFERED");

    /* 8. The synchronous one-move API requires exactly one consumed packet. */
    reset_state(2, 2);
    CHECK(rr_drv_inject_move(1, 0) == 0 && g_inject_moves == 0,
          "consumed count greater than requested is not reported as delivery");

    /* 9. Tick-safe queue executes on the worker and publishes confirmed output. */
    reset_state(1, 1);
    {
        RR_MOVE displaced = {0, 0};
        RR_INJECT_RESULT results[4];
        uint64_t sequence = 0;
        uint64_t cursor = g_inject_async_next_completion;
        DWORD main_thread_id = GetCurrentThreadId();
        int worker_started = inject_worker_start();
        int queued = worker_started &&
            rr_drv_queue_move(6, -2, 0, &displaced, &sequence);
        CHECK(worker_started, "dedicated transport worker starts");
        CHECK(queued && sequence != 0,
              "worker queue accepts a move without a synchronous IOCTL");
        int completed = 0;
        for (int wait = 0; wait < 1000 && !completed; ++wait) {
            completed = rr_drv_drain_results(&cursor, results, 4);
            if (!completed) Sleep(1);
        }
        CHECK(completed == 1 && results[0].sequence == sequence &&
              results[0].dx == 6 && results[0].dy == -2 &&
              results[0].consumed == 1,
              "worker completion reports the exact consumed move");
        DWORD ioctl_thread_id = (DWORD)InterlockedCompareExchange(
            &fake_ioctl_thread_id, 0, 0);
        CHECK(ioctl_thread_id != 0 && ioctl_thread_id != main_thread_id,
              "injection IOCTL runs off the caller thread");
        CHECK(displaced.dx == 0 && displaced.dy == 0,
              "empty latest-wins slot has no displaced request");
        inject_worker_stop();
    }

    /* 10. A queued-but-unstarted move is displaced, returned, and never lost. */
    reset_state(1, 1);
    {
        RR_MOVE displaced = {0, 0};
        RR_INJECT_RESULT result;
        uint64_t seq1 = 0, seq2 = 0, seq3 = 0;
        uint64_t cursor = g_inject_async_next_completion;
        fake_ioctl_entered_event = CreateEventW(NULL, TRUE, FALSE, NULL);
        fake_ioctl_release_event = CreateEventW(NULL, TRUE, FALSE, NULL);
        int worker_started = inject_worker_start();
        InterlockedExchange(&fake_block_ioctl, 1);
        int first_queued = worker_started &&
            rr_drv_queue_move(1, 0, 0, NULL, &seq1);
        int first_started = first_queued &&
            WaitForSingleObject(fake_ioctl_entered_event, 1000) == WAIT_OBJECT_0;
        int second_queued = first_started &&
            rr_drv_queue_move(2, 0, 0, NULL, &seq2);
        int third_queued = second_queued &&
            rr_drv_queue_move(3, 0, 0, &displaced, &seq3);
        CHECK(first_started && second_queued && third_queued,
              "worker can accept a new move while an earlier IOCTL is blocked");
        CHECK(displaced.dx == 2 && displaced.dy == 0 && seq3 > seq2,
              "latest-wins returns the displaced pending delta for carry");

        InterlockedExchange(&fake_block_ioctl, 0);
        SetEvent(fake_ioctl_release_event);
        int saw_first = 0, saw_third = 0, saw_second = 0;
        for (int wait = 0; wait < 1000 && !saw_third; ++wait) {
            while (rr_drv_poll_inject_result(&cursor, &result)) {
                if (result.sequence == seq1) saw_first = 1;
                if (result.sequence == seq2) saw_second = 1;
                if (result.sequence == seq3) saw_third = 1;
            }
            if (!saw_third) Sleep(1);
        }
        CHECK(saw_first && saw_third && !saw_second,
              "only the in-flight move and latest pending move complete");
        inject_worker_stop();
        CloseHandle(fake_ioctl_entered_event);
        CloseHandle(fake_ioctl_release_event);
        fake_ioctl_entered_event = NULL;
        fake_ioctl_release_event = NULL;
    }

    /* 11. STATUS_NOT_FOUND queues INVALIDATE, RESELECT, then queue validation. */
    reset_state((int)0xC0000225L, 1);
    g_inject_path = INJECT_SERVICE;
    {
        uint64_t sequence = 0;
        int worker_started = inject_worker_start();
        int queued = worker_started &&
            rr_drv_queue_move(9, 0, 0, NULL, &sequence);
        int recovery_seen = 0;
        for (int wait = 0; wait < 1000 && !recovery_seen; ++wait) {
            recovery_seen = InterlockedCompareExchange(
                &fake_recovery_probe_seen, 0, 0) != 0;
            if (!recovery_seen) Sleep(1);
        }
        inject_worker_stop();
        CHECK(worker_started && queued && sequence != 0,
              "NOT_FOUND recovery starts from a queued worker move");
        CHECK(recovery_seen && fake_ioctl_code_count == 4 &&
              fake_ioctl_codes[0] == IOCTL_RTCIO_INJECT &&
              fake_ioctl_codes[1] == IOCTL_RTCIO_INVALIDATE &&
              fake_ioctl_codes[2] == IOCTL_RTCIO_RESELECT &&
              fake_ioctl_codes[3] == IOCTL_RTCIO_QUEUE_CAP,
              "STATUS_NOT_FOUND queues INVALIDATE, RESELECT, then queue validation");
        CHECK(fake_buf_calls == 0 && g_inject_recovery_rc == 0,
              "recovery skips movement and records a valid direct queue");
    }

    /* 12. Explicit synchronous callers request the same off-thread recovery. */
    reset_state((int)0xC0000225L, 1);
    g_inject_path = INJECT_SERVICE;
    {
        DWORD caller_thread_id = GetCurrentThreadId();
        int sent = rr_drv_inject_move(7, 1);
        int recovery_seen = 0;
        for (int wait = 0; wait < 1000 && !recovery_seen; ++wait) {
            recovery_seen = InterlockedCompareExchange(
                &fake_recovery_probe_seen, 0, 0) != 0;
            if (!recovery_seen) Sleep(1);
        }
        inject_worker_stop();
        CHECK(!sent && recovery_seen && fake_ioctl_code_count == 4 &&
              fake_ioctl_codes[0] == IOCTL_RTCIO_INJECT &&
              fake_ioctl_codes[1] == IOCTL_RTCIO_INVALIDATE &&
              fake_ioctl_codes[2] == IOCTL_RTCIO_RESELECT &&
              fake_ioctl_codes[3] == IOCTL_RTCIO_QUEUE_CAP &&
              (DWORD)InterlockedCompareExchange(
                  &fake_ioctl_thread_id, 0, 0) != caller_thread_id,
              "synchronous NOT_FOUND queues direct recovery off the caller thread");
    }

    /* 13. A successful result breaks the consecutive mismatch streak. */
    reset_state(NTSTATUS_REVISION_MISMATCH, 1);
    {
        RR_MOVE move = {1, 0};
        for (int i = 0; i < 2; ++i) {
            g_inject_path = INJECT_SERVICE;
            inject_call_lock();
            (void)rr_drv_inject_moves_impl(&move, 1);
            inject_call_unlock();
        }
        fake_svc_rc = 1;
        g_inject_path = INJECT_SERVICE;
        inject_call_lock();
        (void)rr_drv_inject_moves_impl(&move, 1);
        inject_call_unlock();
        fake_svc_rc = NTSTATUS_REVISION_MISMATCH;
        for (int i = 0; i < 2; ++i) {
            g_inject_path = INJECT_SERVICE;
            inject_call_lock();
            (void)rr_drv_inject_moves_impl(&move, 1);
            inject_call_unlock();
        }
        CHECK(g_sm_state != INJ_BUILD_MISMATCH &&
              g_build_mismatch_streak == 2,
              "a non-mismatch result clears the consecutive mismatch streak");
    }

    /* 14. Three consecutive revision mismatches are terminal. */
    reset_state(NTSTATUS_REVISION_MISMATCH, 1);
    {
        RR_MOVE move = {1, 0};
        for (int i = 0; i < 3; ++i) {
            g_inject_path = INJECT_SERVICE;
            inject_call_lock();
            (void)rr_drv_inject_moves_impl(&move, 1);
            inject_call_unlock();
        }
        const int mismatch_is_terminal =
            g_sm_state == INJ_BUILD_MISMATCH &&
            g_build_mismatch_streak == 3 &&
            fake_svc_calls == 3 && fake_buf_calls == 0;
        sm_reset();
        rr_drv_set_inject_focused(0);
        rr_drv_set_inject_focused(1);
        g_inject_path = INJECT_SERVICE;
        inject_call_lock();
        (void)rr_drv_inject_moves_impl(&move, 1);
        inject_call_unlock();
        CHECK(mismatch_is_terminal && g_sm_state == INJ_BUILD_MISMATCH,
              "three consecutive STATUS_REVISION_MISMATCH results are terminal");
        CHECK(fake_svc_calls == 3 && fake_buf_calls == 0 &&
              g_inject_path == INJECT_SERVICE,
              "terminal mismatch suppresses retries and survives reset/refocus");
        CHECK(!rr_drv_queue_move(1, 0, 1, NULL, NULL),
              "terminal mismatch refuses queued moves before legacy fallback");
    }

    /* 15. Stale backpressure occupancy cannot permanently deadlock injection. */
    reset_state(NTSTATUS_DEVICE_BUSY, 1);
    {
        fake_total_capacity = 64;
        fake_free_capacity = 0; /* success reports a full ring: occ = 64 */
        g_inject_path = INJECT_SERVICE;
        CHECK(rr_drv_inject_move(1, 0) == 1,
              "first BUFFERED success reports a full ring");
        CHECK(g_inj_dev.local_pending >= QUEUE_WINDOW,
              "full ring occupancy is recorded from free_capacity");
        fake_free_capacity = 64; /* ring drained by now */
        fake_buf_calls = 0;
        CHECK(rr_drv_inject_move(1, 0) == 0 && fake_buf_calls == 0,
              "fresh backpressure coalesces without an IOCTL");
        Sleep(QUEUE_REFRESH_MS + 30);
        CHECK(rr_drv_inject_move(2, 0) == 1 && fake_buf_calls == 1,
              "stale backpressure refreshes capacity and resumes delivery");
        CHECK(g_inj_dev.local_pending == 0,
              "capacity refresh clears the recorded occupancy");
    }

    printf("\n%s (%d failure%s)\n", failures ? "INJECT STATE FAILED" : "INJECT STATE OK",
           failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
