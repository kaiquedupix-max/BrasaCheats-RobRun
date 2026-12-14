#pragma once

#include "study2_esp.h"

namespace study2 {

struct RecoilSettings {
    bool enabled;
    bool menu_open;
    bool foreground;
    bool local_ready;
    bool primary_fire_held;
    bool aim_locked;
    float strength_percent;
    float counts_per_degree;
    int yaw_sign;
    int pitch_sign;
};

struct RecoilState {
    int64_t previous_tick_us;
    float previous_yaw;
    float previous_pitch;
    bool previous_valid;
    /* T10: probe phase */
    int probe_shots;         /* rising-edge fire count during probe */
    float probe_max_pitch;   /* max abs pitch delta seen */
    float probe_max_yaw;
    bool probe_done;
    bool probe_motion_found; /* true if camera moved during probe */
    bool fire_prev;          /* previous primary_fire_held for edge detection */
    char probe_log[256];     /* T10: filled when probe completes; overlay logs and clears it */
};

struct RecoilResult {
    int32_t move_x;
    int32_t move_y;
    bool apply;
};

void ResetRecoil(RecoilState &state);
RecoilResult UpdateRecoil(RecoilState &state, Vec3 camera_forward,
    int64_t camera_tick_us, const RecoilSettings &settings,
    bool new_camera_sample);

} // namespace study2
