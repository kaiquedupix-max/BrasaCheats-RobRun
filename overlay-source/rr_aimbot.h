/* rr_aimbot.h - Target-region selection and bounded mouse steering.
 *
 * The aimbot runs on the render thread against published snapshots. Its only
 * actuator is the driver MouClass queue (rr_drv_queue_move); it never writes
 * target memory and never synthesises OS pointer events.
 */
#ifndef RR_AIMBOT_H
#define RR_AIMBOT_H

#include <windows.h>
#include "rr_game.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*RR_AIM_HKLOG)(const char* fmt, ...);

/* Called once per rendered snapshot. hklog may be NULL. */
void rr_aimbot_tick(unsigned snapshot_seq, DWORD snapshot_at,
                    const RR_PLAYER* players, int count,
                    const RR_CAMERA* camera,
                    int fallback_w, int fallback_h, HWND hwnd,
                    int focused, RR_AIM_HKLOG hklog);

/* Called from WM_INPUT when physical relative mouse motion is observed. */
void rr_aimbot_note_physical_input(void);

/* Body-map data for the hitbox picker in the menu (0..1, y grows downward).
 * The order matches the joint bitmask stored in BR_Config.aa_joints. */
#define RR_AIMBOT_JOINT_COUNT 19
#define RR_AIMBOT_JOINT_ALL_MASK ((1u << RR_AIMBOT_JOINT_COUNT) - 1u)
typedef struct RR_AIMBOT_JOINT_UI {
    float x, y, hit_radius;
    const char* name;
} RR_AIMBOT_JOINT_UI;

const RR_AIMBOT_JOINT_UI* rr_aimbot_joint_ui(int joint);
/* Region preset (0 head, 1 neck, 2 chest, 3 pelvis) as a joint bitmask. */
uint32_t rr_aimbot_region_mask(int region);

/* Servo state used by rr_aimbot_step. */
typedef struct RR_AIM_STEER {
    float carry_x, carry_y;
    float fov_samples[4];
    float fov_sum;
    unsigned fov_next, fov_count;
    /* Previous frame error for the damping term. have_prev is cleared on
     * every lock switch, release, pause or stale-time reset so a new
     * acquisition never inherits the old target's velocity. */
    float prev_dx, prev_dy;
    int have_prev;
} RR_AIM_STEER;

typedef struct RR_AIM_PICK {
    const RR_PLAYER* player;
    RR_V3 point;
    float dx, dy;
} RR_AIM_PICK;

/* Pure helpers exposed for unit tests. */
void rr_aimbot_step(RR_AIM_STEER* state, float dx, float dy, float fov,
                    int width, int height, int smooth, int cal,
                    unsigned elapsed_ms, int firing, int* mx, int* my);
int  rr_aimbot_motion_point(RR_V3 point, RR_V3 position, RR_V3 previous,
                            unsigned sample_ms, unsigned age_ms, int smooth,
                            float dist_m, unsigned lead_ms, RR_V3* out);
RR_AIM_PICK rr_aimbot_pick(const RR_PLAYER* players, int count,
                           const RR_CAMERA* camera, int width, int height,
                           const struct BR_Config* config,
                           uint64_t locked_addr, int32_t locked_id,
                           int (*clear)(RR_V3, RR_V3));

#ifdef __cplusplus
}
#endif
#endif /* RR_AIMBOT_H */
