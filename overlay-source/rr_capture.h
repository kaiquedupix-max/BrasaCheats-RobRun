#ifndef RR_CAPTURE_H
#define RR_CAPTURE_H
#include <windows.h>
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

/* EAC's 12/18/2026 audit explicitly flags top-level windows that request
 * WDA_EXCLUDEFROMCAPTURE (SetWindowDisplayAffinity 0x11) as hidden overlays.
 * The overlay must never call SetWindowDisplayAffinity at all, so streamer
 * mode is kept as a UI setting but has no capture-exclusion side effect. */
typedef struct RR_CaptureState {
    int requested;
    int status; /* always 0: no display affinity is requested */
    DWORD attempted;
} RR_CaptureState;

static int rr_capture_update(HWND window, int enabled, RR_CaptureState* state) {
    (void)window;
    (void)enabled;
    if (state) {
        state->requested = 0;
        state->status = 0;
        state->attempted = GetTickCount();
    }
    return 0;
}
#endif
