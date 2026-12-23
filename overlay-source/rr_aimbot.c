/* rr_aimbot.c - Target-region selection, bounded mouse steering and
 * driver-queued MouClass actuation for ROB RUN.
 *
 * The aimbot is driven from the render thread against published snapshots. It
 * never writes target memory and its only output is the driver's buffered
 * mouse queue (rr_drv_queue_move, with the fallback flag always zero).
 */
#include <windows.h>
#include <mmsystem.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#include "rr_aimbot.h"
#include "menu_bridge.h"
#include "rr_mem.h"
#include "rr_aimlog.h"
#include "protect_ovl.h"
#include "rr_cham_anchors.h"
#include "rr_body_joints.h"
#include "rr_los.h"

#pragma comment(lib, "winmm.lib")

#ifndef INJECT_MAX_AXIS
#define INJECT_MAX_AXIS 127
#endif

static RR_AIM_HKLOG g_aim_hklog;
#define AIM_HKLOG(...) do { if (g_aim_hklog) g_aim_hklog(__VA_ARGS__); } while (0)

/* Shared line-of-sight predicate: only a proven CLEAR ray is visible. Stale
 * or missing captures return UNKNOWN and therefore fail closed. */
static int aim_clear_path(RR_V3 start, RR_V3 end) {
    return rr_los_check(start, end) == RR_LOS_CLEAR;
}

/* Set from WM_INPUT when physical relative mouse motion is observed. */
static volatile LONG g_aa_phys_pending = 0;
void rr_aimbot_note_physical_input(void) {
    InterlockedExchange(&g_aa_phys_pending, 1);
}

/* --- Joint / rig helpers (ported from the archived aim module) ----------- */

enum {
    RR_AIM_JOINT_HIPS,
    RR_AIM_JOINT_LEFT_SHOULDER,
    RR_AIM_JOINT_CHEST,
    RR_AIM_JOINT_NECK,
    RR_AIM_JOINT_HEAD,
    RR_AIM_JOINT_SPINE,
    RR_AIM_JOINT_LEFT_ELBOW,
    RR_AIM_JOINT_LEFT_HAND,
    RR_AIM_JOINT_RIGHT_ELBOW,
    RR_AIM_JOINT_RIGHT_HAND,
    RR_AIM_JOINT_RIGHT_SHOULDER,
    RR_AIM_JOINT_LEFT_HIP,
    RR_AIM_JOINT_LEFT_KNEE,
    RR_AIM_JOINT_LEFT_ANKLE,
    RR_AIM_JOINT_LEFT_FOOT,
    RR_AIM_JOINT_RIGHT_HIP,
    RR_AIM_JOINT_RIGHT_KNEE,
    RR_AIM_JOINT_RIGHT_ANKLE,
    RR_AIM_JOINT_RIGHT_FOOT,
    RR_AIM_JOINT_COUNT
};
#define RR_AIM_JOINT_ALL_MASK ((1u << RR_AIM_JOINT_COUNT) - 1u)

enum {
    RR_AIM_HEAD, RR_AIM_NECK, RR_AIM_CHEST, RR_AIM_PELVIS,
    RR_AIM_CLOSEST, RR_AIM_ARMS, RR_AIM_LEGS, RR_AIM_FACE,
    RR_AIM_HANDS, RR_AIM_FEET, RR_AIM_GROUP_COUNT
};

typedef struct {
    int rig_bone;
    int fallback_group;
} AIM_JOINT_INFO;

static const AIM_JOINT_INFO g_aim_joint_info[RR_AIM_JOINT_COUNT] = {
    { RR_RIG_M_SPINE_1_JNT, RR_AIM_PELVIS },
    { RR_RIG_L_ARM_0_JNT,   -1 },
    { RR_RIG_M_SPINE_3_JNT, RR_AIM_CHEST },
    { RR_RIG_M_NECK_JNT,    RR_AIM_NECK },
    { RR_RIG_M_HEAD_1_JNT,  RR_AIM_HEAD },
    { RR_RIG_M_SPINE_2_JNT, RR_AIM_CHEST },
    { RR_RIG_L_ARM_1_JNT,   -1 },
    { RR_RIG_L_ARM_3_JNT,   -1 },
    { RR_RIG_R_ARM_1_JNT,   -1 },
    { RR_RIG_R_ARM_3_JNT,   -1 },
    { RR_RIG_R_ARM_0_JNT,   -1 },
    { RR_RIG_L_LEG_1_JNT,   -1 },
    { RR_RIG_L_LEG_2_JNT,   -1 },
    { RR_RIG_L_LEG_3_JNT,   -1 },
    { RR_RIG_L_FOOT_1_JNT,  -1 },
    { RR_RIG_R_LEG_1_JNT,   -1 },
    { RR_RIG_R_LEG_2_JNT,   -1 },
    { RR_RIG_R_LEG_3_JNT,   -1 },
    { RR_RIG_R_FOOT_1_JNT,  -1 }
};

/* Picker layout and labels, same body map the archived menu used. */
static const RR_AIMBOT_JOINT_UI g_aim_joint_ui[RR_AIMBOT_JOINT_COUNT] = {
    { .5000f, .5150f, .105f, "Quadris" },
    { .3650f, .2250f, .100f, "Ombro esquerdo" },
    { .5000f, .2900f, .105f, "Peito" },
    { .5000f, .1900f, .055f, "Pescoço" },
    { .5000f, .0950f, .090f, "Cabeça" },
    { .5000f, .4050f, .090f, "Coluna" },
    { .2900f, .3800f, .095f, "Cotovelo esquerdo" },
    { .2500f, .5300f, .105f, "Mão esquerda" },
    { .7100f, .3800f, .095f, "Cotovelo direito" },
    { .7500f, .5300f, .105f, "Mão direita" },
    { .6350f, .2250f, .100f, "Ombro direito" },
    { .4050f, .5150f, .100f, "Quadril esquerdo" },
    { .3800f, .6900f, .095f, "Joelho esquerdo" },
    { .3600f, .9100f, .085f, "Tornozelo esquerdo" },
    { .3100f, .9650f, .105f, "Pé esquerdo" },
    { .5950f, .5150f, .100f, "Quadril direito" },
    { .6100f, .6900f, .095f, "Joelho direito" },
    { .6300f, .9100f, .085f, "Tornozelo direito" },
    { .6700f, .9600f, .105f, "Pé direito" }
};

typedef char rr_aimbot_joint_count_check[
    (RR_AIM_JOINT_COUNT == RR_AIMBOT_JOINT_COUNT) ? 1 : -1];

const RR_AIMBOT_JOINT_UI* rr_aimbot_joint_ui(int joint) {
    if (joint < 0 || joint >= RR_AIMBOT_JOINT_COUNT) return NULL;
    return &g_aim_joint_ui[joint];
}

uint32_t rr_aimbot_region_mask(int region) {
    switch (region) {
    case 0: return 1u << RR_AIM_JOINT_HEAD;
    case 1: return 1u << RR_AIM_JOINT_NECK;
    case 2:
        return (1u << RR_AIM_JOINT_CHEST) | (1u << RR_AIM_JOINT_SPINE);
    case 3: return 1u << RR_AIM_JOINT_HIPS;
    default: return 1u << RR_AIM_JOINT_HEAD;
    }
}

static int aim_bone_in_group(int group, int bone) {
    if (bone < 0 || bone >= RR_CHAM_BONES) return 0;
    switch (group) {
    case RR_AIM_HEAD: return bone >= RR_RIG_M_HEAD_1_JNT && bone <= RR_RIG_M_TONGUE_3_JNT;
    case RR_AIM_NECK:
        return bone == RR_RIG_M_NECK_JNT || bone == RR_RIG_L_ARM_0_JNT ||
               bone == RR_RIG_R_ARM_0_JNT;
    case RR_AIM_CHEST:
        return bone == RR_RIG_M_SPINE_2_JNT || bone == RR_RIG_M_SPINE_3_JNT;
    case RR_AIM_PELVIS:
        return bone == RR_RIG_M_SPINE_1_JNT || bone == RR_RIG_L_LEG_1_JNT ||
               bone == RR_RIG_R_LEG_1_JNT;
    case RR_AIM_ARMS:
        return (bone >= RR_RIG_L_ARM_0_JNT && bone <= RR_RIG_L_ARM_3_JNT) ||
               (bone >= RR_RIG_R_ARM_0_JNT && bone <= RR_RIG_R_ARM_3_JNT) ||
               bone == RR_RIG_L_ARMTWIST_JNT || bone == RR_RIG_R_ARMTWIST_JNT;
    case RR_AIM_LEGS:
        return (bone >= RR_RIG_L_LEG_1_JNT && bone <= RR_RIG_L_LEG_3_JNT) ||
               (bone >= RR_RIG_R_LEG_1_JNT && bone <= RR_RIG_R_LEG_3_JNT);
    case RR_AIM_FACE:
        return bone >= RR_RIG_L_EYELIDUP_JNT && bone <= RR_RIG_M_TONGUE_3_JNT;
    case RR_AIM_HANDS:
        return (bone >= RR_RIG_L_ARM_3_JNT && bone <= RR_RIG_L_THUMB_3_JNT) ||
               (bone >= RR_RIG_R_ARM_3_JNT && bone <= RR_RIG_R_THUMB_3_JNT);
    case RR_AIM_FEET:
        return (bone >= RR_RIG_L_LEG_3_JNT && bone <= RR_RIG_L_FOOT_2_JNT) ||
               (bone >= RR_RIG_R_LEG_3_JNT && bone <= RR_RIG_R_FOOT_2_JNT);
    case RR_AIM_CLOSEST: return rr_rig_is_body_joint(bone);
    default: return 0;
    }
}

static int aim_full_rig_point(const RR_PLAYER* p, int group, const RR_CAMERA* cam,
                              int width, int height, RR_V3* out,
                              int (*clear)(RR_V3, RR_V3)) {
    if (!cam || !cam->valid || width < 1 || height < 1 ||
        p->nbones != RR_CHAM_BONES)
        return 0;
    int found = 0;
    float best = 1e30f;
    for (int bone = 0; bone < RR_CHAM_BONES; ++bone) {
        if (!aim_bone_in_group(group, bone)) continue;
        RR_V3 point = { p->bone[bone][0], p->bone[bone][1], p->bone[bone][2] };
        float dx = point.x - p->pos.x;
        float dy = point.y - p->pos.y;
        float dz = point.z - p->pos.z;
        float x, y;
        if (!isfinite(dx) || !isfinite(dy) || !isfinite(dz) ||
            dx * dx + dy * dy + dz * dz > 36.0f ||
            !game_w2s(cam, &point, width, height, &x, &y) ||
            !isfinite(x) || !isfinite(y))
            continue;
        float sx = x - width * 0.5f, sy = y - height * 0.5f;
        float score = sx * sx + sy * sy;
        if (score >= best || !isfinite(score) ||
            (clear && !clear(cam->pos, point)))
            continue;
        *out = point;
        best = score;
        found = 1;
    }
    return found;
}

static int aim_mesh_anchor(const RR_PLAYER* p, int index, RR_V3* out) {
    if (!p->cham_valid || index < 0 || index >= 12) return 0;
    const RR_CHAM_ANCHOR* a = &rr_cham_anchors[index];
    const float* m = p->cham_skin[a->bone];
    out->x = m[0] * a->p[0] + m[1] * a->p[1] + m[2] * a->p[2] + m[3];
    out->y = m[4] * a->p[0] + m[5] * a->p[1] + m[6] * a->p[2] + m[7];
    out->z = m[8] * a->p[0] + m[9] * a->p[1] + m[10] * a->p[2] + m[11];
    float dx = out->x - p->pos.x;
    float dy = out->y - p->pos.y;
    float dz = out->z - p->pos.z;
    return isfinite(dx) && isfinite(dy) && isfinite(dz) &&
           dx * dx + dy * dy + dz * dz < 36.0f;
}

static RR_V3 aim_group_point(const RR_PLAYER* p, int group) {
    RR_V3 joint;
    if (aim_mesh_anchor(p, group, &joint)) return joint;
    int idx = p->bone_group[group];
    if (p->nbones > 0 && p->nbones <= RR_MAX_BONES &&
        idx >= 0 && idx < p->nbones) {
        RR_V3 v = { p->bone[idx][0], p->bone[idx][1], p->bone[idx][2] };
        return v;
    }
    static const float standing[4] = { 1.65f, 1.48f, 1.20f, 0.88f };
    static const float crouched[4] = { 1.00f, 0.90f, 0.72f, 0.48f };
    RR_V3 v = p->pos;
    v.y += p->crouch == 1 ? crouched[group] : standing[group];
    return v;
}

static int aim_limb_point(const RR_PLAYER* p, int group, const RR_CAMERA* cam,
                          int width, int height, RR_V3* out,
                          int (*clear)(RR_V3, RR_V3)) {
    int start = group == 5 ? 4 : 8, found = 0;
    float best = 0;
    for (int side = 0; side < 2; ++side) {
        RR_V3 a, b;
        float x, y;
        if (!aim_mesh_anchor(p, start + side * 2, &a) ||
            !aim_mesh_anchor(p, start + side * 2 + 1, &b))
            continue;
        RR_V3 mid = { (a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f,
                      (a.z + b.z) * 0.5f };
        if (!game_w2s(cam, &mid, width, height, &x, &y)) continue;
        float dx = x - width * 0.5f, dy = y - height * 0.5f;
        float dist = dx * dx + dy * dy;
        if ((!found || dist < best) && (!clear || clear(cam->pos, mid))) {
            *out = mid;
            best = dist;
            found = 1;
        }
    }
    return found;
}

static int aim_visible_point(const RR_PLAYER* p, int group, const RR_CAMERA* cam,
                             int width, int height, RR_V3* out,
                             int (*clear)(RR_V3, RR_V3)) {
    if (!p || !out || (clear && !cam)) return 0;
    /* Replicated standing-height estimates are wrong for vehicle occupants.
     * A cached world-space pose can also trail the moving car. */
    if (p->inveh && (!p->mesh_bones || p->pose_reused)) return 0;
    if (group < 0 || group >= RR_AIM_GROUP_COUNT) group = RR_AIM_HEAD;
    if (p->full_rig)
        return aim_full_rig_point(p, group, cam, width, height, out, clear);
    if (group >= RR_AIM_FACE) return 0;
    if (group >= 5)
        return aim_limb_point(p, group, cam, width, height, out, clear);
    if (group != 4) {
        if (p->inveh && !p->cham_valid &&
            (p->bone_group[group] < 0 || p->bone_group[group] >= p->nbones))
            return 0;
        *out = aim_group_point(p, group);
        return !clear || clear(cam->pos, *out);
    }
    int found = 0;
    float best = 0;
    for (int i = 0; i < 6; ++i) {
        RR_V3 point;
        float x, y;
        if (i < 4) {
            if (p->inveh && !p->cham_valid &&
                (p->bone_group[i] < 0 || p->bone_group[i] >= p->nbones))
                continue;
            point = aim_group_point(p, i);
        } else if (!aim_limb_point(p, i + 1, cam, width, height, &point, clear)) {
            continue;
        }
        if (!game_w2s(cam, &point, width, height, &x, &y)) continue;
        float dx = x - width * 0.5f, dy = y - height * 0.5f;
        float d = dx * dx + dy * dy;
        if ((!found || d < best) &&
            (i >= 4 || !clear || clear(cam->pos, point))) {
            *out = point;
            best = d;
            found = 1;
        }
    }
    return found;
}

/* Mesh-anchor approximation of a rig joint for poses without the full palette
 * (e.g. a reused cham pose where cham_valid is set but full_rig is not).
 * Anchors cover head, neck, spine, shoulders, elbows, hips and knees; hands,
 * ankles and feet are extrapolated along the limb direction. */
static RR_V3 aim_midpoint(RR_V3 a, RR_V3 b) {
    return (RR_V3){ (a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f,
                    (a.z + b.z) * 0.5f };
}

static RR_V3 aim_extend(RR_V3 a, RR_V3 b, float t) {
    return (RR_V3){ b.x + (b.x - a.x) * t, b.y + (b.y - a.y) * t,
                    b.z + (b.z - a.z) * t };
}

static int aim_anchor_joint_point(const RR_PLAYER* p, int joint, RR_V3* out) {
    RR_V3 a, b, c;
    int ok = 0;
    switch (joint) {
    case RR_AIM_JOINT_HIPS:
        ok = aim_mesh_anchor(p, 3, &c); break;
    case RR_AIM_JOINT_LEFT_SHOULDER:
        ok = aim_mesh_anchor(p, 2, &a) && aim_mesh_anchor(p, 4, &b);
        c = aim_midpoint(a, b); break;
    case RR_AIM_JOINT_CHEST:
        ok = aim_mesh_anchor(p, 2, &c); break;
    case RR_AIM_JOINT_NECK:
        ok = aim_mesh_anchor(p, 1, &c); break;
    case RR_AIM_JOINT_HEAD:
        ok = aim_mesh_anchor(p, 0, &c); break;
    case RR_AIM_JOINT_SPINE:
        ok = aim_mesh_anchor(p, 2, &a) && aim_mesh_anchor(p, 3, &b);
        c = aim_midpoint(a, b); break;
    case RR_AIM_JOINT_LEFT_ELBOW:
        ok = aim_mesh_anchor(p, 4, &c); break;
    case RR_AIM_JOINT_LEFT_HAND:
        ok = aim_mesh_anchor(p, 4, &a) && aim_mesh_anchor(p, 5, &b);
        c = aim_extend(a, b, 0.55f); break;
    case RR_AIM_JOINT_RIGHT_ELBOW:
        ok = aim_mesh_anchor(p, 6, &c); break;
    case RR_AIM_JOINT_RIGHT_HAND:
        ok = aim_mesh_anchor(p, 6, &a) && aim_mesh_anchor(p, 7, &b);
        c = aim_extend(a, b, 0.55f); break;
    case RR_AIM_JOINT_RIGHT_SHOULDER:
        ok = aim_mesh_anchor(p, 2, &a) && aim_mesh_anchor(p, 6, &b);
        c = aim_midpoint(a, b); break;
    case RR_AIM_JOINT_LEFT_HIP:
        ok = aim_mesh_anchor(p, 8, &c); break;
    case RR_AIM_JOINT_LEFT_KNEE:
        ok = aim_mesh_anchor(p, 9, &c); break;
    case RR_AIM_JOINT_LEFT_ANKLE:
        ok = aim_mesh_anchor(p, 8, &a) && aim_mesh_anchor(p, 9, &b);
        c = aim_extend(a, b, 1.0f); break;
    case RR_AIM_JOINT_LEFT_FOOT:
        ok = aim_mesh_anchor(p, 8, &a) && aim_mesh_anchor(p, 9, &b);
        c = aim_extend(a, b, 1.15f); break;
    case RR_AIM_JOINT_RIGHT_HIP:
        ok = aim_mesh_anchor(p, 10, &c); break;
    case RR_AIM_JOINT_RIGHT_KNEE:
        ok = aim_mesh_anchor(p, 11, &c); break;
    case RR_AIM_JOINT_RIGHT_ANKLE:
        ok = aim_mesh_anchor(p, 10, &a) && aim_mesh_anchor(p, 11, &b);
        c = aim_extend(a, b, 1.0f); break;
    case RR_AIM_JOINT_RIGHT_FOOT:
        ok = aim_mesh_anchor(p, 10, &a) && aim_mesh_anchor(p, 11, &b);
        c = aim_extend(a, b, 1.15f); break;
    default:
        return 0;
    }
    if (!ok) return 0;
    const float dx = c.x - p->pos.x, dy = c.y - p->pos.y, dz = c.z - p->pos.z;
    if (!isfinite(c.x) || !isfinite(c.y) || !isfinite(c.z) ||
        !isfinite(dx) || !isfinite(dy) || !isfinite(dz) ||
        dx * dx + dy * dy + dz * dz > 36.0f)
        return 0;
    *out = c;
    return 1;
}

/* Nearest measured body region for a limb joint when neither the palette
 * joint nor the mesh anchors exist (partial rig with only head/neck/chest/
 * pelvis). Keeps limb-only hitbox selections usable instead of dropping every
 * partial-rig target. */
static int aim_joint_region_fallback(int joint) {
    switch (joint) {
    case RR_AIM_JOINT_LEFT_SHOULDER:
    case RR_AIM_JOINT_LEFT_ELBOW:
    case RR_AIM_JOINT_LEFT_HAND:
    case RR_AIM_JOINT_RIGHT_SHOULDER:
    case RR_AIM_JOINT_RIGHT_ELBOW:
    case RR_AIM_JOINT_RIGHT_HAND:
        return RR_AIM_CHEST;
    default:
        return RR_AIM_PELVIS;
    }
}

static int aim_joint_point(const RR_PLAYER* p, int joint, const RR_CAMERA* cam,
                           int width, int height, RR_V3* out) {
    if (joint < 0 || joint >= RR_AIM_JOINT_COUNT || !p || !out ||
        !cam || !cam->valid || width < 1 || height < 1 ||
        (p->inveh && p->pose_reused))
        return 0;
    const AIM_JOINT_INFO* info = &g_aim_joint_info[joint];
    if (p->full_rig && p->nbones == RR_CHAM_BONES) {
        const int bone = info->rig_bone;
        const RR_V3 point = {
            p->bone[bone][0], p->bone[bone][1], p->bone[bone][2]
        };
        const float dx = point.x - p->pos.x;
        const float dy = point.y - p->pos.y;
        const float dz = point.z - p->pos.z;
        if (isfinite(point.x) && isfinite(point.y) && isfinite(point.z) &&
            isfinite(dx) && isfinite(dy) && isfinite(dz) &&
            dx * dx + dy * dy + dz * dz <= 36.0f) {
            *out = point;
            return 1;
        }
        /* A missing palette joint must not erase the selected hitbox; fall
         * through to the region/anchor approximation below. */
    }
    if (info->fallback_group >= 0 &&
        aim_visible_point(p, info->fallback_group, cam, width, height,
                          out, NULL))
        return 1;
    if (aim_anchor_joint_point(p, joint, out))
        return 1;
    const int region = info->fallback_group >= 0
        ? info->fallback_group : aim_joint_region_fallback(joint);
    if (aim_visible_point(p, region, cam, width, height, out, NULL))
        return 1;
    if (region != RR_AIM_CHEST)
        return aim_visible_point(p, RR_AIM_CHEST, cam, width, height, out, NULL);
    return 0;
}

/* --- Target selection ---------------------------------------------------- */

static struct {
    int players, lock_skip, invalid_skip, dead_skip, party_skip, knocked_skip;
    int civilian_skip, friend_skip, relation_skip, range_skip, candidates;
    int joints, no_projection, outside_fov, blocked_los;
} g_aim_stats;

/* Compute angular distance in degrees from the camera forward vector to a
 * world point. Returns 180 when camera forward is degenerate (< 0.1 mag). */
static float aim_angle_from_fwd(const RR_CAMERA* cam, RR_V3 world_pt) {
    float fx = cam->fwd.x, fy = cam->fwd.y, fz = cam->fwd.z;
    float fl = sqrtf(fx * fx + fy * fy + fz * fz);
    if (fl < 0.1f) return 180.0f;
    float wx = world_pt.x - cam->pos.x;
    float wy = world_pt.y - cam->pos.y;
    float wz = world_pt.z - cam->pos.z;
    float wl = sqrtf(wx * wx + wy * wy + wz * wz);
    if (wl < 1e-6f) return 0.0f;
    float dot = (wx * fx + wy * fy + wz * fz) / (wl * fl);
    if (dot > 1.0f) dot = 1.0f;
    if (dot < -1.0f) dot = -1.0f;
    return acosf(dot) * (180.0f / 3.14159265f);
}

/* Remembered point per target. It stays fixed while the bind is held (same
 * locked target) and is re-rolled on a new acquisition or after release. */
static uint64_t g_pick_rand_addr;
static int g_pick_rand_joint = -1;

static uint32_t aim_region_mask(const BR_Config* config) {
    /* The mannequin selection is authoritative. Never substitute a region
     * preset if the mask is empty or corrupt. */
    uint32_t mask = (uint32_t)config->aa_joints & RR_AIM_JOINT_ALL_MASK;
    return mask;
}

static int aim_pick_point_for_player(const RR_PLAYER* p, uint32_t mask,
                                     const RR_CAMERA* camera, int width, int height,
                                     float cx, float cy, float limit,
                                     int can_angle, float ang_limit, int locked,
                                     const BR_Config* config, int prefer_joint,
                                     int (*clear)(RR_V3, RR_V3),
                                     int* out_joint, RR_V3* out_point,
                                     float* out_sx, float* out_sy) {
    RR_V3 points[RR_AIM_JOINT_COUNT];
    float pxs[RR_AIM_JOINT_COUNT], pys[RR_AIM_JOINT_COUNT];
    int joints[RR_AIM_JOINT_COUNT];
    int n = 0;
    for (int joint = 0; joint < RR_AIM_JOINT_COUNT; ++joint) {
        if (!(mask & (1u << joint))) continue;
        RR_V3 gp;
        float gx, gy;
        if (!aim_joint_point(p, joint, camera, width, height, &gp) ||
            !game_w2s(camera, &gp, width, height, &gx, &gy) ||
            !isfinite(gx) || !isfinite(gy)) {
            ++g_aim_stats.no_projection;
            continue;
        }
        float gdx = gx - cx, gdy = gy - cy, gd2 = gdx * gdx + gdy * gdy;
        if (!isfinite(gd2)) continue;

        /* Acquisition is limited to the visible pixel circle. An existing
         * lock gets a bounded leash so normal drift at the circle edge does
         * not freeze tracking; it still drops out-of-cone targets instead of
         * dragging the crosshair across the screen. */
        int pixel_ok = (gd2 <= limit);
        if (locked && !pixel_ok) pixel_ok = (gd2 <= limit * 4.0f);
        (void)can_angle;
        (void)ang_limit;
        if (!pixel_ok) { ++g_aim_stats.outside_fov; continue; }
        if (clear && !clear(camera->pos, gp)) {
            ++g_aim_stats.blocked_los;
            continue;
        }

        points[n] = gp;
        pxs[n] = gx;
        pys[n] = gy;
        joints[n] = joint;
        ++n;
    }
    if (!n) return 0;
    int pick = -1;
    if (prefer_joint >= 0) {
        for (int k = 0; k < n; ++k) {
            if (joints[k] == prefer_joint) { pick = k; break; }
        }
    }
    if (pick < 0 && config->aa_bone_random && n > 1)
        pick = rand() % n;
    if (pick < 0 && (config->aa_closest_bone || n > 1)) {
        float best_d2 = 1e30f;
        for (int k = 0; k < n; ++k) {
            float dx = pxs[k] - cx, dy = pys[k] - cy;
            float d2 = dx * dx + dy * dy;
            if (d2 < best_d2) { best_d2 = d2; pick = k; }
        }
    }
    if (pick < 0) pick = 0;
    *out_joint = joints[pick];
    *out_point = points[pick];
    *out_sx = pxs[pick];
    *out_sy = pys[pick];
    return 1;
}

RR_AIM_PICK rr_aimbot_pick(const RR_PLAYER* players, int count,
                           const RR_CAMERA* camera, int width, int height,
                           const struct BR_Config* config,
                           uint64_t locked_addr, int32_t locked_id,
                           int (*clear)(RR_V3, RR_V3)) {
    RR_AIM_PICK best = {0};
    memset(&g_aim_stats, 0, sizeof(g_aim_stats));
    if (!players || count <= 0 || !camera || !config || width < 1 || height < 1)
        return best;
    const uint32_t mask = aim_region_mask(config);
    if (!mask) return best;
    for (int joint = 0; joint < RR_AIM_JOINT_COUNT; ++joint)
        if (mask & (1u << joint)) ++g_aim_stats.joints;

    float best_priority = 1e30f, best_d2 = 1e30f;
    float cx = width * 0.5f, cy = height * 0.5f;
    if (locked_addr == 0) {
        g_pick_rand_addr = 0;
        g_pick_rand_joint = -1;
    }
    uint64_t best_rand_addr = 0;
    int best_rand_joint = -1;

    /* Pixel-radius limit for new-target acquisition. */
    float radius = (float)(config->aa_fov_px > 0 ? config->aa_fov_px : 80);
    float limit = radius * radius;

    float fl = sqrtf(camera->fwd.x * camera->fwd.x +
                     camera->fwd.y * camera->fwd.y +
                     camera->fwd.z * camera->fwd.z);
    int can_angle = (fl > 0.1f);
    const float cone_deg = 32.0f;

    for (int i = 0; i < count; ++i) {
        const RR_PLAYER* p = &players[i];
        ++g_aim_stats.players;
        if (locked_addr && (p->addr != locked_addr || p->id != locked_id)) {
            ++g_aim_stats.lock_skip;
            continue;
        }
        if (!p->addr || !p->valid || p->is_vehicle || p->is_loot ||
            p->local || p->hidden_in_object) {
            ++g_aim_stats.invalid_skip;
            continue;
        }
        if (p->dead || p->health == 0) {
            ++g_aim_stats.dead_skip;
            continue;
        }
        if (config->aa_ignore_party && p->same_party) {
            ++g_aim_stats.party_skip;
            continue;
        }
        if (config->aa_ignore_knocked && p->down) {
            ++g_aim_stats.knocked_skip;
            continue;
        }
        if (config->aa_ignore_civilian &&
            (!strcmp(p->role, "hubber") || !strcmp(p->role, "civilian") ||
             !strcmp(p->role, "citizen"))) {
            ++g_aim_stats.civilian_skip;
            continue;
        }
        if (!config->aa_target_police && !strcmp(p->role, "cop")) {
            ++g_aim_stats.civilian_skip;
            continue;
        }
        if (br_friend_excluded(config, p->id, p->addr)) {
            ++g_aim_stats.friend_skip;
            continue;
        }
        if (!rr_relationship_allowed(p->relationships, config->aa_target_clan,
                                     config->aa_target_police)) {
            ++g_aim_stats.relation_skip;
            continue;
        }
        if (!isfinite(p->dist) ||
            (config->aa_dist > 0 && p->dist > (float)config->aa_dist / 100.0f)) {
            ++g_aim_stats.range_skip;
            continue;
        }
        ++g_aim_stats.candidates;

        RR_V3 point = {0};
        float sx = cx, sy = cy;
        int chosen_joint = -1;
        int prefer_joint = (p->addr == g_pick_rand_addr && g_pick_rand_joint >= 0)
            ? g_pick_rand_joint : -1;
        int found_pt = aim_pick_point_for_player(
            p, mask, camera, width, height, cx, cy, limit,
            can_angle, cone_deg, locked_addr != 0, config,
            prefer_joint, clear, &chosen_joint, &point, &sx, &sy);
        if (!found_pt) continue;

        float dx = sx - cx, dy = sy - cy, d2 = dx * dx + dy * dy;
        if (!isfinite(d2)) continue;
        float priority = config->aa_closest_first ? p->dist : d2;
        if (priority < best_priority ||
            (priority == best_priority && d2 < best_d2)) {
            best.player = p;
            best.point = point;
            best.dx = dx;
            best.dy = dy;
            best_priority = priority;
            best_d2 = d2;
            best_rand_addr = p->addr;
            best_rand_joint = chosen_joint;
        }
        if (locked_addr) break;
    }
    if (best.player) {
        g_pick_rand_addr = best_rand_addr;
        g_pick_rand_joint = best_rand_joint;
    }
    return best;
}

/* --- Servo --------------------------------------------------------------- */

static float aim_response_ms(int smooth) {
    /* Zero is direct correction; positive values span 4..44 ms. */
    if (smooth <= 0) return 0.0f;
    return 4.0f + 0.4f * fminf(100.0f, (float)smooth);
}

int rr_aimbot_motion_point(RR_V3 point, RR_V3 position, RR_V3 previous,
                           unsigned sample_ms, unsigned age_ms, int smooth,
                           float dist_m, unsigned lead_ms, RR_V3* out) {
    (void)dist_m;
    if (!out || sample_ms < 4u || sample_ms > 80u || age_ms > 50u) return 0;
    float vx = (position.x - previous.x) * 1000.0f / (float)sample_ms;
    float vz = (position.z - previous.z) * 1000.0f / (float)sample_ms;
    float speed = hypotf(vx, vz);
    if (!(speed >= 0.35f && speed <= 12.0f)) return 0;

    /* Lead through the smoothing delay and snapshot age, capped so a change
     * of direction cannot fling the correction away from the target. */
    const unsigned configured_ms = lead_ms > 200u ? 200u : lead_ms;
    float seconds = fminf((float)configured_ms * 0.001f,
                          (aim_response_ms(smooth) + (float)age_ms) * 0.001f);
    seconds = fminf(seconds, 0.55f / speed);
    out->x = point.x + vx * seconds;
    out->y = point.y;
    out->z = point.z + vz * seconds;
    return 1;
}

static int aim_axis(float error, float gain, float limit, float* carry) {
    const int min_counts = 1;
    if (error * *carry < 0.0f) *carry = 0.0f;
    if (fabsf(error) < 0.75f) {
        /* Accumulate sub-count work instead of forcing a pixel-sized hop. */
        *carry += error * gain;
        if (fabsf(*carry) >= (float)min_counts) {
            int counts = (int)*carry;
            if (abs(counts) < min_counts)
                counts = *carry > 0.0f ? min_counts : -min_counts;
            *carry -= (float)counts;
            return counts;
        }
        return 0;
    }
    float step = fmaxf(-limit, fminf(limit, error * gain + *carry));
    if (fabsf(step) < (float)min_counts) {
        *carry = step;
        return 0;
    }
    int counts = (int)step;
    if (abs(counts) < min_counts)
        counts = error > 0.0f ? min_counts : -min_counts;
    *carry = step - (float)counts;
    return counts;
}

#define PIXEL_ASPECT 1.0f

/* Loop-shaping constants. A queued packet reaches the camera two to three
 * snapshots later, so a pure proportional controller with gain near 1.0 rings
 * around the target: v1.0.209 telemetry showed a -136 px error answered with
 * -158 counts overshooting to +65..+89 px and ringing for ~200 ms. Three
 * protections keep the loop damped without sacrificing convergence:
 *   1. per-tick gain never exceeds 0.60, even in direct (smooth=0) mode;
 *   2. a bounded derivative term trims the command while the error is already
 *      shrinking and pushes a little harder while it grows;
 *   3. after a sign reversal of a large error, the reverse impulse is halved
 *      for one tick.
 * The previous tree also boosted vertical gain by 1.25x while LMB was held
 * (response * 0.8); telemetry showed 5.1% firing-frame Y flips vs 1.1%
 * outside firing with no verified recoil model, so both axes now share the
 * same gain and `firing` no longer changes servo dynamics. */
#define AIM_SERVO_MAX_GAIN 0.60f
#define AIM_SERVO_DAMPING 0.50f
#define AIM_SERVO_DERIV_FRAC 0.60f
#define AIM_SERVO_SIGNFLIP_GAIN 0.50f
#define AIM_SERVO_STEP_FRAC 0.70f

static float aim_fov_average(RR_AIM_STEER* state, float fov) {
    const unsigned window = (unsigned)(sizeof(state->fov_samples) /
                                       sizeof(state->fov_samples[0]));
    if (state->fov_count < window) {
        state->fov_samples[state->fov_next] = fov;
        state->fov_sum += fov;
        ++state->fov_count;
    } else {
        state->fov_sum -= state->fov_samples[state->fov_next];
        state->fov_samples[state->fov_next] = fov;
        state->fov_sum += fov;
    }
    state->fov_next = (state->fov_next + 1u) % window;
    return state->fov_count > 0
        ? state->fov_sum / (float)state->fov_count
        : fov;
}

void rr_aimbot_step(RR_AIM_STEER* state, float dx, float dy, float fov,
                    int width, int height, int smooth, int cal,
                    unsigned elapsed_ms, int firing, int* mx, int* my) {
    (void)firing;
    *mx = *my = 0;
    if (!state) return;
    if (!isfinite(dx) || !isfinite(dy)) {
        *state = (RR_AIM_STEER){0};
        return;
    }
    if (width <= 0) width = 1440;
    if (!(fov > 10.0f && fov < 170.0f) || height < 16 || width <= 0) {
        *state = (RR_AIM_STEER){0};
        return;
    }
    if (elapsed_ms == 0) return;
    if (cal < 1 || cal > 3000) return;

    const float filtered_fov = aim_fov_average(state, fov);
    const float scale_y = (1080.0f / (float)height) *
        (tanf(filtered_fov * 3.14159265f / 360.0f) / 0.57735027f);
    const float scale_x = scale_y * PIXEL_ASPECT;
    float calib = (float)cal / 500.0f;
    const float raw_calibrated_x = scale_x * calib;
    const float raw_calibrated_y = scale_y * calib;
    const float calibrated_x =
        isfinite(raw_calibrated_x) && raw_calibrated_x > 0.0f
            ? raw_calibrated_x : 0.0f;
    const float calibrated_y =
        isfinite(raw_calibrated_y) && raw_calibrated_y > 0.0f
            ? raw_calibrated_y : 0.0f;

    float limit_cap = fmaxf(8.0f, (smooth <= 0 ? 512.0f : 128.0f) * calib);
    if (limit_cap > 900.0f) limit_cap = 900.0f;

    float dt = (float)(elapsed_ms > 24 ? 24 : elapsed_ms);
    float response = aim_response_ms(smooth);
    float gain = response == 0.0f ? 1.0f : 1.0f - expf(-dt / response);
    if (gain > AIM_SERVO_MAX_GAIN) gain = AIM_SERVO_MAX_GAIN;

    float ux = dx, uy = dy;
    if (state->have_prev) {
        /* Derivative shaping in pixel space, clamped so a target jump cannot
         * turn the damping term into a giant step. */
        float ddx = dx - state->prev_dx;
        float ddy = dy - state->prev_dy;
        const float lim_x = fabsf(dx) * AIM_SERVO_DERIV_FRAC;
        const float lim_y = fabsf(dy) * AIM_SERVO_DERIV_FRAC;
        if (ddx > lim_x) ddx = lim_x;
        if (ddx < -lim_x) ddx = -lim_x;
        if (ddy > lim_y) ddy = lim_y;
        if (ddy < -lim_y) ddy = -lim_y;
        ux = dx + AIM_SERVO_DAMPING * ddx;
        uy = dy + AIM_SERVO_DAMPING * ddy;
        /* Sign-flip hysteresis: do not slam the other way on the tick after
         * an overshoot; let the damped term settle first. */
        if (dx * state->prev_dx < 0.0f && fabsf(state->prev_dx) > 6.0f)
            gain *= AIM_SERVO_SIGNFLIP_GAIN;
        if (dy * state->prev_dy < 0.0f && fabsf(state->prev_dy) > 6.0f)
            gain *= AIM_SERVO_SIGNFLIP_GAIN;
    }

    /* Output cap derived from remaining calibrated error: never command more
     * than 70% of the distance to the target in one snapshot. This bounds the
     * first correction and close-range saturation without limiting normal
     * tracking. */
    const float err_counts_x = fabsf(dx * calibrated_x);
    const float err_counts_y = fabsf(dy * calibrated_y);
    const float limit_x =
        fminf(limit_cap, fmaxf(8.0f, err_counts_x * AIM_SERVO_STEP_FRAC));
    const float limit_y =
        fminf(limit_cap, fmaxf(8.0f, err_counts_y * AIM_SERVO_STEP_FRAC));

    *mx = aim_axis(ux * calibrated_x, gain, limit_x, &state->carry_x);
    *my = aim_axis(uy * calibrated_y, gain, limit_y, &state->carry_y);

    state->prev_dx = dx;
    state->prev_dy = dy;
    state->have_prev = 1;
}

/* --- Transport ----------------------------------------------------------- */

/* Last measured cpr (counts/degree) from adapt-cal. */
static float g_aa_cpr = 0.0f;
static DWORD g_aa_last_cal_write_ms;
static inline int carry_max(void) {
    int m = g_aa_cpr > 10.0f ? (int)(g_aa_cpr * 2.0f + 0.5f) : 0;
    return m > (INJECT_MAX_AXIS * 2) ? m : (INJECT_MAX_AXIS * 2);
}

static void carry_add(int32_t* cx, int32_t* cy, int rx, int ry) {
    int cap = carry_max();
    int32_t nx = *cx + rx, ny = *cy + ry;
    if (nx > cap) { aimlogf("carry-trunc x %d->%d", nx, cap); nx = cap; }
    if (nx < -cap) { aimlogf("carry-trunc x %d->%d", nx, -cap); nx = -cap; }
    if (ny > cap) { aimlogf("carry-trunc y %d->%d", ny, cap); ny = cap; }
    if (ny < -cap) { aimlogf("carry-trunc y %d->%d", ny, -cap); ny = -cap; }
    *cx = nx;
    *cy = ny;
}

typedef struct {
    unsigned attempted;
    unsigned consumed;
    int path;
} AIM_MOVE_COUNTS;

/* The aim tick only queues work. The worker completion is the only source of
 * confirmed driver-consumption telemetry; the synchronous IOCTL never runs
 * here. */
static int aimbot_move_mouse(int dx, int dy, AIM_MOVE_COUNTS* counts) {
    static long total_consumed, total_failed;
    static DWORD last_fail_log;
    static int32_t carry_dx = 0, carry_dy = 0;
    static int carry_age = 0;
    static uint64_t completion_cursor = 0;
    unsigned completed_attempts = 0, completed_consumed = 0;
    int consumed_x = 0;
    int consumed_path = 0;
    RR_INJECT_RESULT completions[32];
    int completion_count;

    if (counts) *counts = (AIM_MOVE_COUNTS){0};

    do {
        completion_count = rr_drv_drain_results(
            &completion_cursor, completions, (int)_countof(completions));
        for (int i = 0; i < completion_count; ++i) {
            const RR_INJECT_RESULT* completion = &completions[i];
            if (completion->requested_count == 0) /* asynchronous control job */
                continue;
            if (completion->status == (int32_t)(uint32_t)0xC0000120u) /* STATUS_CANCELLED */
                continue;

            /* A completion drained more than one frame late is stale for
             * steering and for the 3-frame calibration window. Counting it as
             * attempted-but-not-consumed falsely resets calibration after a
             * brief LOS stall or focus change, so stale results are dropped
             * from both sides of the window. */
            const int fresh =
                (DWORD)(GetTickCount() - completion->completed_at_ms) <= 50u;
            if (completion->requested_count == 1 && completion->consumed == 1) {
                ++total_consumed;
                if (fresh) {
                    completed_attempts += completion->requested_count;
                    ++completed_consumed;
                    consumed_x += completion->dx;
                    consumed_path = completion->path;
                }
            } else {
                ++total_failed;
                /* A failed asynchronous move is stale by the time its result
                 * arrives. Drop it instead of replaying old steering after a
                 * close-range target shift or transport recovery. */
                carry_dx = 0;
                carry_dy = 0;
                carry_age = 3;
                if (fresh)
                    completed_attempts += completion->requested_count;
            }
        }
    } while (completion_count == (int)_countof(completions));
    if (counts) {
        counts->attempted = completed_attempts;
        counts->consumed = completed_consumed;
        counts->path = consumed_path;
    }

    /* Apply carry from the previous frame (capped at 3 frames). */
    if (carry_age < 3) { dx += carry_dx; dy += carry_dy; }
    carry_dx = 0;
    carry_dy = 0;
    carry_age = 0;

    if (!dx && !dy) return consumed_x;

    /* Proportional packet: uniform scale preserves the diagonal ratio. One
     * packet is submitted per tick; residual counts remain in carry. */
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    int maxd = adx > ady ? adx : ady;
    int p1x, p1y, r1x, r1y;
    if (maxd <= INJECT_MAX_AXIS) {
        p1x = dx; p1y = dy; r1x = 0; r1y = 0;
    } else {
        float s = (float)INJECT_MAX_AXIS / (float)maxd;
        p1x = (int)(dx * s);
        p1y = (int)(dy * s);
        r1x = dx - p1x;
        r1y = dy - p1y;
    }

    RR_MOVE displaced = {0, 0};
    uint64_t sequence = 0;
    if (rr_drv_queue_move(p1x, p1y, 0, &displaced, &sequence)) {
        if (r1x || r1y) {
            carry_add(&carry_dx, &carry_dy, r1x, r1y);
            carry_age = 0;
        }
        if (displaced.dx || displaced.dy) {
            carry_add(&carry_dx, &carry_dy, displaced.dx, displaced.dy);
            ++carry_age;
            aimlogf("inject latest-wins displaced dx=%+4d dy=%+4d queued=%llu",
                    displaced.dx, displaced.dy,
                    (unsigned long long)sequence);
        }
        return consumed_x;
    }

    ++total_failed;
    /* Queue rejection means the current target correction will be recomputed
     * next frame. Do not accumulate/replay rejected movement. */
    carry_dx = 0;
    carry_dy = 0;
    carry_age = 3;
    if (strcmp(rr_drv_inject_state_name(), "BUILD_MISMATCH") == 0) {
        aimlogf("inject-fail dx=%+4d dy=%+4d path=%d status=0xC0000059 "
                "consumed=0 fallback=0 state=BUILD_MISMATCH",
                dx, dy, rr_drv_inject_path());
    } else {
        aimlogf("inject-fail dx=%+4d dy=%+4d path=%d status=queue-rejected "
                "consumed=0 fallback=0 state=%s",
                dx, dy, rr_drv_inject_path(), rr_drv_inject_state_name());
    }
    DWORD now = GetTickCount();
    if ((DWORD)(now - last_fail_log) >= 500u) {
        last_fail_log = now;
        RR_INJECT_STAT ist;
        rr_drv_inject_stat(&ist);
        AIM_HKLOG("aim: inject-queue-fail dx=%d dy=%d path=%d state=%s "
                  "total_fail=%ld coalesced=%ld",
                  dx, dy, ist.path, rr_drv_inject_state_name(),
                  total_failed, ist.coalesced);
        aimlogf("inject-queue-fail dx=%+4d dy=%+4d path=%d total_fail=%ld",
                dx, dy, ist.path, total_failed);
    }
    return consumed_x;
}

/* --- Adaptive calibration ------------------------------------------------ */

/* A single queued packet's camera rotation shows up in the camera snapshot
 * several ticks later (queue -> driver -> game frame -> overlay snapshot).
 * The fixed pipeline lag is only an estimate: while the servo is still
 * converging or the target is accelerating, counts decay or grow across the
 * window, so a one-tick lag misalignment multiplies the ratio by e^(dt/tau)
 * -- with the default smoothing time constant (~17 ms) and an 8 ms tick that
 * is ~1.6x per tick, which is why prod logs showed repeated 2-4x cpr reseeds
 * and aa_aim_cal swinging between 330 and 900 in a single session.
 *
 * The lag cancels out completely during steady tracking, where both counts
 * per tick and camera yaw rate are constant. So only steady windows are
 * accepted: a long (24-tick) window, unidirectional counts with no sign
 * flips, first- and second-half count totals within 30%, no per-tick count
 * spike above 1.6x the mean, and a minimum total rotation. Transients are
 * skipped instead of corrupting the estimate. */
#define CAL_WIN_FRAMES  24
#define CAL_PIPE_LAG    2
#define CAL_RING_SLOTS  32
/* Hold off after LMB release and after a lock change/drop so a window never
 * straddles recoil/aim-session boundaries or two different targets. */
#define CAL_COOLDOWN_MS 180u
/* The target's distance must stay within 25% across the window: a target
 * closing from 43 m to 12 m (session 147) or strafing through 2-6 m is not a
 * steady open-loop sensitivity measurement. */
#define CAL_DIST_SPREAD 0.25f
#define CAL_RING_AT(idx) \
    ring[(((idx) % CAL_RING_SLOTS) + CAL_RING_SLOTS) % CAL_RING_SLOTS]

typedef struct {
    float yaw;
    float fov;
    float dist;
    int mx;
    int path;
    unsigned attempted;
    unsigned consumed;
    DWORD at;
    int firing;
    int32_t target_id;
    uint64_t target_addr;
} AIM_CAL_FRAME;

typedef struct {
    AIM_CAL_FRAME ring[CAL_RING_SLOTS];
    int head;
    int count;
    float cpr;
    int logged_enter;
    int logged_invalid_window;
    float cpr_reject_buf[7];
    int cpr_reject_count;
    DWORD cpr_reseed_at;
    DWORD last_log_ms;
    DWORD last_fire_ms;
    DWORD last_lock_change_ms;
    int32_t target_id;
    uint64_t target_addr;
    /* Rejection counters for the periodic adapt-cal-reject summary. */
    unsigned rej_dt, rej_fire, rej_target, rej_counts, rej_yaw;
    unsigned rej_steady, rej_sample, rej_dist, rej_partial;
    DWORD last_reject_log_ms;
} AIM_CAL_STATE;

static AIM_CAL_STATE g_cal;

static void aimcal_clear_window(void) {
    g_cal.head = -1;
    g_cal.count = 0;
    g_cal.cpr_reject_count = 0;
}

/* Called on release, lock drop and target switch. Clears the sample ring and
 * both the out-of-band reseed cluster and starts the post-lock cooldown. */
static void aimcal_note_lock_change(void) {
    aimcal_clear_window();
    DWORD now = timeGetTime();
    g_cal.last_lock_change_ms = now ? now : 1u;
    g_cal.target_id = 0;
    g_cal.target_addr = 0;
}

static void aimcal_maybe_log_rejects(DWORD now) {
    AIM_CAL_STATE* c = &g_cal;
    const unsigned total = c->rej_dt + c->rej_fire + c->rej_target +
        c->rej_counts + c->rej_yaw + c->rej_steady + c->rej_sample +
        c->rej_dist + c->rej_partial;
    if (!total) return;
    if (c->last_reject_log_ms &&
        (DWORD)(now - c->last_reject_log_ms) < 1000u)
        return;
    c->last_reject_log_ms = now;
    aimlogf("adapt-cal-reject dt=%u firing=%u target=%u counts=%u yaw=%u "
            "steady=%u sample=%u dist=%u partial=%u",
            c->rej_dt, c->rej_fire, c->rej_target, c->rej_counts, c->rej_yaw,
            c->rej_steady, c->rej_sample, c->rej_dist, c->rej_partial);
    c->rej_dt = c->rej_fire = c->rej_target = c->rej_counts = 0;
    c->rej_yaw = c->rej_steady = c->rej_sample = c->rej_dist = 0;
    c->rej_partial = 0;
}

/* The counts drained over ticks [head-LAG-WIN+1 .. head-LAG] correspond,
 * under yaw[t] - yaw[t-1] = sensitivity * counts[t-LAG], to the camera
 * rotation between snapshots head-WIN and head. Both sides therefore cover
 * the same 24-tick span; changing CAL_PIPE_LAG alone never unbalances them. */
static void aimbot_adapt_cal(int consumed_mx, int consumed_path,
                             const RR_CAMERA* camera,
                             int vw, int vh, float fov_deg,
                             unsigned frame_attempted, unsigned frame_consumed,
                             int firing, float target_dist,
                             int32_t target_id, uint64_t target_addr) {
    AIM_CAL_STATE* c = &g_cal;
    AIM_CAL_FRAME* ring = c->ring;

    if (!c->logged_enter) {
        c->logged_enter = 1;
        aimlogf("adapt-cal-enter");
    }

    float fwd_len = camera
        ? sqrtf(camera->fwd.x * camera->fwd.x + camera->fwd.z * camera->fwd.z)
        : 0.0f;
    if (vw < 16 || vh < 16 || !(fov_deg > 10.0f && fov_deg < 170.0f) ||
        !camera || !(fwd_len > 0.05f)) {
        aimcal_clear_window();
        InterlockedExchange(&g_aa_phys_pending, 0);
        return;
    }

    DWORD now = timeGetTime();
    aimcal_maybe_log_rejects(now);

    /* Firing/recoil contaminates the yaw response: no steady window may
     * contain a firing frame, and the ring restarts only after a short
     * post-firing cooldown. This closes the poisoning seen in v1.0.209 where
     * 4 of 6 seeds and 6 of 7 reseeds were taken while LMB was down. */
    if (firing) {
        ++c->rej_fire;
        c->last_fire_ms = now ? now : 1u;
        aimcal_clear_window();
        return;
    }
    if (c->last_fire_ms &&
        (DWORD)(now - c->last_fire_ms) < CAL_COOLDOWN_MS) {
        aimcal_clear_window();
        return;
    }
    if (c->last_lock_change_ms &&
        (DWORD)(now - c->last_lock_change_ms) < CAL_COOLDOWN_MS) {
        aimcal_clear_window();
        return;
    }
    if (target_addr != c->target_addr || target_id != c->target_id) {
        /* First frame of a new lock: restart the ring and cooldown. A window
         * can no longer span two different targets. */
        c->target_addr = target_addr;
        c->target_id = target_id;
        c->last_lock_change_ms = now ? now : 1u;
        aimcal_clear_window();
        return;
    }

    /* A calibration window is valid only when every completed request in the
     * window was confirmed consumed by the driver. */
    if (frame_consumed < frame_attempted || frame_attempted > 1) {
        ++c->rej_partial;
        if (!c->logged_invalid_window) {
            aimlogf("adapt-cal-window-reset attempted=%u consumed=%u "
                    "reason=partial-or-ambiguous-consumption",
                    frame_attempted, frame_consumed);
            c->logged_invalid_window = 1;
        }
        aimcal_clear_window();
        return;
    }
    c->logged_invalid_window = 0;

    /* Physical input since last frame? Flush and restart. */
    if (InterlockedCompareExchange(&g_aa_phys_pending, 0, 1)) {
        aimcal_clear_window();
        return;
    }

    c->head = (c->head + 1) % CAL_RING_SLOTS;
    AIM_CAL_FRAME* f = &c->ring[c->head];
    f->yaw = atan2f(camera->fwd.x, camera->fwd.z);
    f->fov = fov_deg;
    f->dist = target_dist;
    f->mx = consumed_mx;
    f->path = consumed_path;
    f->attempted = frame_attempted;
    f->consumed = frame_consumed;
    f->at = now;
    f->firing = 0; /* firing frames are flushed above and never recorded */
    f->target_id = target_id;
    f->target_addr = target_addr;
    if (c->count < CAL_RING_SLOTS) ++c->count;
    if (c->count < CAL_WIN_FRAMES + CAL_PIPE_LAG) return;
    const int head = c->head;

    /* Reject windows that contain a frame-time outlier (hitch or pause). */
    for (int k = 1; k <= CAL_WIN_FRAMES + CAL_PIPE_LAG; ++k) {
        const AIM_CAL_FRAME* older = &CAL_RING_AT(head - k);
        const AIM_CAL_FRAME* newer = &CAL_RING_AT(head - k + 1);
        DWORD dt = newer->at - older->at;
        if (dt < 4u || dt > 40u) {
            ++c->rej_dt;
            return;
        }
    }

    /* Every recorded frame in the analysis span must belong to this firing
     * session and this target, and the distance must stay steady. */
    {
        float dmin = 1e30f, dmax = 0.0f;
        for (int k = 0; k < CAL_WIN_FRAMES + CAL_PIPE_LAG; ++k) {
            const AIM_CAL_FRAME* fr = &CAL_RING_AT(head - k);
            if (fr->firing || fr->target_addr != target_addr ||
                fr->target_id != target_id) {
                ++c->rej_target;
                return;
            }
            if (fr->dist > 0.0f && isfinite(fr->dist)) {
                if (fr->dist < dmin) dmin = fr->dist;
                if (fr->dist > dmax) dmax = fr->dist;
            }
        }
        if (dmax > 0.0f && dmin < 1e29f &&
            (dmax - dmin) > dmax * CAL_DIST_SPREAD) {
            ++c->rej_dist;
            return;
        }
    }

    /* Camera yaw rotation across the window, unwrapped step by step. A
     * reversal or per-tick spike in the camera rotation while counts keep one
     * sign means external camera motion (recoil, vehicle, cutscene) or a
     * transient: skip the window. */
    float d_yaw = 0.0f;
    float yaw_steps[CAL_WIN_FRAMES];
    const AIM_CAL_FRAME* prev = &CAL_RING_AT(head - CAL_WIN_FRAMES);
    for (int k = CAL_WIN_FRAMES - 1, idx = 0; k >= 0; --k, ++idx) {
        const AIM_CAL_FRAME* cur = &CAL_RING_AT(head - k);
        float d = cur->yaw - prev->yaw;
        if (d > 3.14159265f) d -= 6.28318530f;
        if (d < -3.14159265f) d += 6.28318530f;
        yaw_steps[idx] = d;
        d_yaw += d;
        prev = cur;
    }
    if (fabsf(d_yaw) < 0.05f) {
        ++c->rej_yaw;
        return;
    }
    {
        const float mean_step = fabsf(d_yaw) / (float)CAL_WIN_FRAMES;
        for (int i = 0; i < CAL_WIN_FRAMES; ++i) {
            const float ad = fabsf(yaw_steps[i]);
            if (ad > 0.002f && yaw_steps[i] * d_yaw < 0.0f) {
                ++c->rej_yaw;
                return;
            }
            if (ad > 0.002f && ad > mean_step * 1.8f + 0.002f) {
                ++c->rej_yaw;
                return;
            }
        }
    }

    /* Counts drained over the same window, shifted by the pipeline lag. */
    int sum_mx = 0, abs_mx = 0, counts_ok = 1;
    int max_abs_mx = 0;
    int older_half = 0, newer_half = 0;
    const AIM_CAL_FRAME* fov_old =
        &CAL_RING_AT(head - (CAL_PIPE_LAG + CAL_WIN_FRAMES - 1));
    for (int k = CAL_PIPE_LAG; k < CAL_PIPE_LAG + CAL_WIN_FRAMES; ++k) {
        const AIM_CAL_FRAME* cfr = &CAL_RING_AT(head - k);
        const int amx = cfr->mx < 0 ? -cfr->mx : cfr->mx;
        sum_mx += cfr->mx;
        abs_mx += amx;
        if (amx > max_abs_mx) max_abs_mx = amx;
        if (k >= CAL_PIPE_LAG + CAL_WIN_FRAMES / 2)
            older_half += amx;
        else
            newer_half += amx;
        if (cfr->mx != 0 && cfr->path != 2 /* INJECT_BUFFERED */)
            counts_ok = 0;
    }
    if (!counts_ok) {
        ++c->rej_counts;
        return;
    }
    if (fabsf(fov_deg - fov_old->fov) > 2.0f) {
        ++c->rej_target;
        return;
    }
    if (abs_mx < 160 || (sum_mx < 0 ? -sum_mx : sum_mx) < 160) {
        ++c->rej_counts;
        return;
    }

    /* Unidirectional counts only: any cancellation would amplify noise. */
    if ((sum_mx < 0 ? -sum_mx : sum_mx) != abs_mx) {
        ++c->rej_counts;
        return;
    }
    if ((sum_mx > 0) != (d_yaw > 0.0f)) {
        ++c->rej_yaw;
        return;
    }

    /* Steady tracking only: counts must be consistent between the older and
     * newer halves of the window and have no spike much larger than the
     * window mean. Transients (initial convergence, target switch, lock
     * loss, acceleration) fail these gates and are silently counted. */
    if (older_half <= 0 || newer_half <= 0) {
        ++c->rej_steady;
        return;
    }
    if (older_half * 100 < newer_half * 70 ||
        newer_half * 100 < older_half * 70) {
        ++c->rej_steady;
        return;
    }
    {
        const float mean_abs = (float)abs_mx / (float)CAL_WIN_FRAMES;
        if ((float)max_abs_mx > mean_abs * 1.6f + 4.0f) {
            ++c->rej_steady;
            return;
        }
    }

    const float sample = (float)(sum_mx < 0 ? -sum_mx : sum_mx) /
                         fabsf(d_yaw);
    if (!(sample > 50.0f && sample < 500000.0f)) {
        ++c->rej_sample;
        return;
    }

    int reseeded = 0;
    if (c->cpr <= 0.0f) {
        c->cpr = sample;
        reseeded = 1;
    } else if (sample >= c->cpr * 0.75f && sample <= c->cpr * 1.33f) {
        c->cpr = c->cpr * 0.85f + sample * 0.15f;
        c->cpr_reject_count = 0;
    } else {
        /* A sensitivity change can put cpr far out of band. Require seven
         * tightly clustered out-of-band samples before reseeding instead of
         * chasing a single noisy window. Never reseed during firing: those
         * frames were already flushed above. */
        if (c->cpr_reseed_at && (DWORD)(now - c->cpr_reseed_at) < 2000u) {
            ++c->rej_sample;
            return;
        }
        c->cpr_reject_buf[c->cpr_reject_count++] = sample;
        if (c->cpr_reject_count < 7) {
            ++c->rej_sample;
            return;
        }
        float sorted[7];
        memcpy(sorted, c->cpr_reject_buf, sizeof(sorted));
        for (int i = 1; i < 7; ++i) {
            float key = sorted[i];
            int j = i - 1;
            while (j >= 0 && sorted[j] > key) {
                sorted[j + 1] = sorted[j];
                --j;
            }
            sorted[j + 1] = key;
        }
        c->cpr_reject_count = 0;
        const float median = sorted[3];
        if (sorted[1] < median * 0.80f || sorted[5] > median * 1.25f) {
            ++c->rej_sample;
            return;
        }
        c->cpr = median;
        c->cpr_reseed_at = now;
        reseeded = 1;
        aimlogf("adapt-cal-reseed sample=%.0f id=%d dist=%.1f d_yaw=%.4f",
                median, target_id, target_dist, d_yaw);
    }
    g_aa_cpr = c->cpr;

    float fov_rad = fov_deg * 3.14159265f / 180.0f;
    float hfov_rad = 2.0f * atanf(tanf(fov_rad * 0.5f) *
                                  (float)vw / (float)vh);
    float base_scale = (1080.0f / (float)vh) *
                       (tanf(fov_rad * 0.5f) / 0.57735027f);
    float cal_f = 500.0f * c->cpr * tanf(hfov_rad * 0.5f) * 2.0f /
                  ((float)vw * base_scale);
    int new_cal = (int)(cal_f + 0.5f);
    if (new_cal < 10) new_cal = 10;
    if (new_cal > 3000) new_cal = 3000;

    /* Converge in bounded 12.5% steps at most four times per second so a
     * wrong initial DPI baseline is corrected in a few seconds without a
     * visible sensitivity jump. */
    if (!g_aa_last_cal_write_ms ||
        (DWORD)(now - g_aa_last_cal_write_ms) >= 250u) {
        BR_Config* b = br_get();
        int cur = b->aa_aim_cal > 0 ? b->aa_aim_cal : 500;
        int max_change = cur / 8;
        if (max_change < 4) max_change = 4;
        int delta = new_cal - cur;
        if (delta > max_change) delta = max_change;
        if (delta < -max_change) delta = -max_change;
        int blended = cur + delta;
        if (blended < 10) blended = 10;
        if (blended > 3000) blended = 3000;
        if (blended != cur) {
            b->aa_aim_cal = blended;
            g_aa_last_cal_write_ms = now;
            /* Reseeds bypass the 500 ms throttle: losing the calibration line
             * for a reseed hid three of them in the v1.0.209 logs. */
            if (reseeded || !c->last_log_ms ||
                (DWORD)(now - c->last_log_ms) >= 500u) {
                c->last_log_ms = now;
                aimlogf("adapt-cal cpr=%.0f meas=%d cal=%d d_yaw=%.4f "
                        "lag=%d win=%d id=%d dist=%.1f%s",
                        c->cpr, new_cal, blended, d_yaw,
                        CAL_PIPE_LAG, CAL_WIN_FRAMES,
                        target_id, target_dist,
                        reseeded ? " reseed=1" : "");
            }
        }
    }
}

/* --- Per-snapshot aim tick ----------------------------------------------- */

/* Config fingerprint for the aim-config log. aa_aim_cal is deliberately left
 * out: adaptive calibration rewrites it at most 4x/s and adapt-cal lines
 * already carry the value. */
static unsigned aim_config_sig(const BR_Config* b) {
    unsigned h = 2166136261u;
#define AIMSIG(v) do { h ^= (unsigned)(v); h *= 16777619u; } while (0)
    AIMSIG(b->aa_fov_px);
    AIMSIG(b->aa_smooth);
    AIMSIG(b->aa_key);
    AIMSIG(b->aa_bone);
    AIMSIG(b->aa_joints);
    AIMSIG(b->aa_dist);
    AIMSIG(b->aa_lead);
    AIMSIG(b->aa_lead_ms);
    AIMSIG(b->aa_auto_calibrate);
    AIMSIG(b->aa_hit_chance);
    AIMSIG(b->aa_closest_bone);
    AIMSIG(b->aa_bone_random);
    AIMSIG(b->aa_ignore_party);
    AIMSIG(b->aa_ignore_knocked);
    AIMSIG(b->aa_ignore_civilian);
    AIMSIG(b->aa_target_police);
    AIMSIG(b->aa_target_clan);
    AIMSIG(b->aa_closest_first);
    AIMSIG(b->aa_los_on);
    AIMSIG(b->aa_dpi);
#undef AIMSIG
    return h;
}

static void aim_log_config(const BR_Config* b) {
    if (!b) return;
    aimlogf("aim-config fov_px=%d smooth=%d cal=%d auto_cal=%d key=0x%02X "
            "bone=%d joints=0x%X dist=%d lead=%d lead_ms=%d hit=%d "
            "closest_first=%d closest_bone=%d bone_random=%d los=%d "
            "party=%d knocked=%d civ=%d police=%d clan=%d dpi=%d",
            b->aa_fov_px, b->aa_smooth, b->aa_aim_cal, b->aa_auto_calibrate,
            b->aa_key, b->aa_bone, (unsigned)b->aa_joints, b->aa_dist,
            b->aa_lead, b->aa_lead_ms, b->aa_hit_chance,
            b->aa_closest_first, b->aa_closest_bone, b->aa_bone_random,
            b->aa_los_on, b->aa_ignore_party, b->aa_ignore_knocked,
            b->aa_ignore_civilian, b->aa_target_police, b->aa_target_clan,
            b->aa_dpi);
}

void rr_aimbot_tick(unsigned snapshot_seq, DWORD snapshot_at,
                    const RR_PLAYER* players, int count,
                    const RR_CAMERA* camera,
                    int fallback_w, int fallback_h, HWND hwnd,
                    int focused, RR_AIM_HKLOG hklog) {
    static unsigned last_snapshot;
    static DWORD last_update;
    static uint64_t locked_addr;
    static int32_t locked_id;
    static int last_group;
    static uint64_t hitroll_target;
    static int hitroll_pass = 1;
    static int lock_miss_frames;
    static RR_V3 last_position;
    static DWORD last_position_at;
    static RR_AIM_STEER steer;
    static DWORD last_diag;
    static int was_focused;
    static int prev_held;
    static DWORD locked_seen_at;
    static DWORD lock_started_at;
    static uint64_t logged_target;
    static int runaway_frames;
    static unsigned last_cfg_sig;
    static int have_cfg_sig;
    static unsigned last_gate_sig;
    static int have_gate_sig;
    static char last_gate_state[24];

    g_aim_hklog = hklog;

    BR_Config* b = br_get();
    DWORD now = timeGetTime();
    if (b) {
        const unsigned cfg = aim_config_sig(b);
        if (!have_cfg_sig || cfg != last_cfg_sig) {
            have_cfg_sig = 1;
            last_cfg_sig = cfg;
            aim_log_config(b);
        }
    }
    int held = b && b->aa_on && (GetAsyncKeyState(b->aa_key) & 0x8000);
    int held_rising = held && !prev_held;
    prev_held = held;
    if (!held) {
        locked_addr = 0;
        locked_id = 0;
        locked_seen_at = 0;
        lock_started_at = 0;
        runaway_frames = 0;
        lock_miss_frames = 0;
        aimcal_note_lock_change();
        /* The hit roll is per aim session: releasing the button lets the next
         * press roll again instead of staying silently suppressed forever. */
        hitroll_target = 0;
        hitroll_pass = 1;
    }

    /* Track focus transitions: on focus gain, reselect and resume failure
     * counting; on focus loss, freeze the fail streak so an idle game does not
     * trip DEAD. */
    {
        if (focused && !was_focused) {
            rr_drv_set_inject_focused(1);
            int path = rr_drv_inject_path();
            uint64_t reselect_sequence = 0;
            int queued = rr_drv_queue_reselect(&reselect_sequence);
            rr_drv_reset_inject_path();
            last_snapshot = 0;
            aimlogf("reselect path=%d queued=%d sequence=%llu reason=focus-gain",
                    path, queued, (unsigned long long)reselect_sequence);
            AIM_HKLOG("aim: reselect path=%d queued=%d reason=focus-gain",
                      path, queued);
        } else if (!focused && was_focused) {
            rr_drv_set_inject_focused(0);
            /* A pause is not a mid-aim hitch: start the next session fresh
             * without logging a stale elapsed time. */
            last_update = 0;
            aimcal_note_lock_change();
            aimlogf("inject-suspend reason=focus-loss state=%s",
                    rr_drv_inject_state_name());
        }
        was_focused = focused;
    }

    /* Button re-press while driver SM is unhealthy: force REARMING so the
     * first inject of the new aim session is not silently refused by the
     * DEAD backoff timer. UNPROBED has no failed state to recover: toggling
     * focus there is a no-op and can cancel the first in-flight probe. */
    if (held_rising && focused) {
        const char* st = rr_drv_inject_state_name();
        const int rearmable =
            strcmp(st, "DEAD") == 0 || strcmp(st, "REARMING") == 0 ||
            strcmp(st, "DEGRADED") == 0 || strcmp(st, "NO_DRIVER") == 0;
        if (rearmable) {
            rr_drv_set_inject_focused(0);
            rr_drv_set_inject_focused(1);
            aimlogf("force-rearm reason=button-press state-was=%s", st);
            AIM_HKLOG("aim: force-rearm reason=button-press state-was=%s", st);
        }
    }

    /* Recovery guard: while the aim key is held and the SM is unhealthy,
     * re-arm through the focus toggle every ~400 ms so a transient resolver
     * outage recovers without releasing the button. Only states that the
     * refocus handler actually re-arms are eligible: VERIFIED has nothing to
     * recover, UNPROBED is the normal pre-first-inject gate and must not be
     * disturbed, and BUILD_MISMATCH/NO_DRIVER are terminal. */
    {
        static DWORD last_auto_rearm;
        static DWORD last_auto_rearm_log;
        const char* st = rr_drv_inject_state_name();
        const int rearmable =
            strcmp(st, "DEAD") == 0 || strcmp(st, "REARMING") == 0 ||
            strcmp(st, "DEGRADED") == 0 || strcmp(st, "NO_DRIVER") == 0;
        if (held && focused && b && !b->menu_open && rearmable &&
            (DWORD)(now - last_auto_rearm) >= 400u) {
            last_auto_rearm = now;
            rr_drv_set_inject_focused(0);
            rr_drv_set_inject_focused(1);
            if ((DWORD)(now - last_auto_rearm_log) >= 2000u) {
                last_auto_rearm_log = now;
                aimlogf("auto-rearm reason=aim-held state-was=%s", st);
                AIM_HKLOG("aim: auto-rearm reason=aim-held state-was=%s", st);
            }
        }
    }

    /* Gate diagnostic: log state transitions immediately (so short idle/pause
     * transitions between the old 500 ms samples are visible) and keep a
     * ~500 ms heartbeat while the state is unchanged. */
    {
        const int cam_ok = camera && camera->valid;
        const char* st = rr_drv_inject_state_name();
        const unsigned gate_sig =
            (unsigned)(held ? 1 : 0) |
            (unsigned)(b && b->menu_open ? 2 : 0) |
            (unsigned)(focused ? 4 : 0) |
            (unsigned)(cam_ok ? 8 : 0) |
            ((unsigned)(rr_drv_inject_path() & 7) << 4) |
            (unsigned)(count > 0 ? 64 : 0);
        const int state_changed = !have_gate_sig ||
            gate_sig != last_gate_sig ||
            strncmp(last_gate_state, st, sizeof(last_gate_state) - 1) != 0;
        if (b && b->aa_on &&
            (state_changed || (DWORD)(now - last_diag) > 500)) {
            last_diag = now;
            last_gate_sig = gate_sig;
            have_gate_sig = 1;
            strncpy_s(last_gate_state, sizeof(last_gate_state), st, _TRUNCATE);
            AIM_HKLOG("aim: held=%d key=0x%02X menu=%d focused=%d cam=%d n=%d age=%lu "
                      "path=%d state=%s",
                      held, b->aa_key, b->menu_open, focused,
                      cam_ok, count, (unsigned long)(now - snapshot_at),
                      rr_drv_inject_path(), st);
            aimlogf("gate held=%d key=0x%02X menu=%d focused=%d cam=%d n=%d "
                    "age=%lu path=%d state=%s locked=%llu fov_px=%d cal=%d smooth=%d%s",
                    held, b->aa_key, b->menu_open, focused,
                    cam_ok, count, (unsigned long)(now - snapshot_at),
                    rr_drv_inject_path(), st,
                    (unsigned long long)locked_addr,
                    b->aa_fov_px, b->aa_aim_cal, b->aa_smooth,
                    state_changed ? " change=1" : "");
        }
    }

    if (!held || !b || b->menu_open || !focused || !camera || !camera->valid ||
        !players || count <= 0 || (DWORD)(now - snapshot_at) > 50u) {
        steer = (RR_AIM_STEER){0};
        last_position_at = 0;
        last_update = 0;
        return;
    }

    /* Tamper gate, throttled to ~once a second. If a debugger or a code patch
     * degraded the health token, the aimbot silently stops injecting. */
    {
        static DWORD last_prot_ms = 0;
        if (now - last_prot_ms > 1000) {
            last_prot_ms = now;
            prot_ovl_tick();
        }
        if (!prot_ovl_ok()) {
            steer = (RR_AIM_STEER){0};
            last_update = 0;
            return;
        }
    }

    /* One correction per new snapshot; elapsed measures actual frame time for
     * rr_aimbot_step smoothing. */
    DWORD elapsed = now - last_update;
    if (snapshot_seq == last_snapshot || elapsed < 8u) return;
    /* A focus/background pause is not a giant servo timestep. Start the
     * reacquired aim session with one normal-sized step, not a stale delta.
     * Pauses (key release, menu, focus loss) reset last_update to 0 so they
     * restart silently; only a real mid-aim hitch is logged. */
    if (elapsed > 80u) {
        if (last_update != 0)
            aimlogf("aim-time-reset stale_elapsed=%lu use=8ms id=%d held=%d "
                    "locked=%llu age=%lu",
                    (unsigned long)elapsed, locked_id, held,
                    (unsigned long long)locked_addr,
                    (unsigned long)(now - snapshot_at));
        elapsed = 8u;
        steer.carry_x = steer.carry_y = 0.0f;
        steer.have_prev = 0;
    }
    last_snapshot = snapshot_seq;
    last_update = now;

    int group = b->aa_bone;
    int vw = fallback_w, vh = fallback_h;
    RECT rc;
    if (hwnd && GetClientRect(hwnd, &rc)) {
        vw = rc.right - rc.left;
        vh = rc.bottom - rc.top;
    }
    float cx = vw * 0.5f, cy = vh * 0.5f;

    RR_AIM_PICK pick = rr_aimbot_pick(players, count, camera, vw, vh, b,
                                      locked_addr, locked_id,
                                      b->aa_los_on ? aim_clear_path : NULL);
    if (!pick.player && locked_addr) {
        /* The locked target produced no usable aim point this snapshot: it may
         * have been filtered out, died, left range/FOV, lost its pose or
         * disappeared from the roster. The reason is reported as the specific
         * first cause instead of a lumped "filtered" label, and the skip
         * counts of that snapshot are logged with the stall/drop. */
        const char* reason = "missing";
        if (g_aim_stats.dead_skip > 0) reason = "dead";
        else if (g_aim_stats.knocked_skip > 0) reason = "knocked";
        else if (g_aim_stats.party_skip > 0) reason = "party";
        else if (g_aim_stats.civilian_skip > 0) reason = "civilian";
        else if (g_aim_stats.friend_skip > 0) reason = "friend";
        else if (g_aim_stats.relation_skip > 0) reason = "relation";
        else if (g_aim_stats.invalid_skip > 0) reason = "invalid";
        else if (g_aim_stats.range_skip > 0) reason = "range";
        else if (g_aim_stats.outside_fov > 0) reason = "fov";
        else if (g_aim_stats.blocked_los > 0) reason = "los";
        else if (g_aim_stats.no_projection > 0) reason = "projection";
#define AIM_SKIP_COUNTS \
        "skips(dead=%d,knocked=%d,party=%d,civ=%d,friend=%d,rel=%d,inv=%d," \
        "range=%d,fovskip=%d,los=%d,proj=%d)", \
        g_aim_stats.dead_skip, g_aim_stats.knocked_skip, \
        g_aim_stats.party_skip, g_aim_stats.civilian_skip, \
        g_aim_stats.friend_skip, g_aim_stats.relation_skip, \
        g_aim_stats.invalid_skip, g_aim_stats.range_skip, \
        g_aim_stats.outside_fov, g_aim_stats.blocked_los, \
        g_aim_stats.no_projection

        /* Preserve the locked target's remembered joint unless the probe
         * actually selects a replacement. */
        const uint64_t saved_rand_addr = g_pick_rand_addr;
        const int saved_rand_joint = g_pick_rand_joint;
        RR_AIM_PICK alt = rr_aimbot_pick(players, count, camera, vw, vh, b,
                                         0, 0,
                                         b->aa_los_on ? aim_clear_path : NULL);
        ++lock_miss_frames;
        /* Switch hysteresis: a single missed snapshot with an alternate nearby
         * is a stall, not a reason to ping-pong between two close targets.
         * Release the lock and switch only when the old target is missing on
         * two consecutive snapshots. */
        const int switch_ready = alt.player && lock_miss_frames >= 2;
        if (!switch_ready) {
            g_pick_rand_addr = saved_rand_addr;
            g_pick_rand_joint = saved_rand_joint;
        }
        if (!switch_ready) {
            steer = (RR_AIM_STEER){0};
            if (lock_miss_frames == 1 || (lock_miss_frames % 10) == 0) {
                DWORD gap = locked_seen_at ? (DWORD)(now - locked_seen_at) : 0u;
                aimlogf("aim-lock-stall id=%d reason=%s frames=%d gap=%lums "
                        AIM_SKIP_COUNTS,
                        locked_id, reason, lock_miss_frames,
                        (unsigned long)gap);
            }
            /* Never hold an unusable lock indefinitely: after ~20 snapshots
             * drop it so the next snapshot starts clean and can re-acquire. */
            if (lock_miss_frames >= 20) {
                aimlogf("aim-lock-drop id=%d reason=stall-%s frames=%d "
                        AIM_SKIP_COUNTS,
                        locked_id, reason, lock_miss_frames);
                locked_addr = 0;
                locked_id = 0;
                locked_seen_at = 0;
                lock_started_at = 0;
                lock_miss_frames = 0;
                hitroll_target = 0;
                hitroll_pass = 1;
                aimcal_note_lock_change();
            }
            return;
        }
        DWORD gap = locked_seen_at ? (DWORD)(now - locked_seen_at) : 0u;
        aimlogf("aim-lock-drop id=%d reason=%s gap=%lums frames=%d "
                AIM_SKIP_COUNTS,
                locked_id, reason, (unsigned long)gap, lock_miss_frames);
#undef AIM_SKIP_COUNTS
        locked_addr = 0;
        locked_id = 0;
        locked_seen_at = 0;
        lock_started_at = 0;
        last_position_at = 0;
        steer = (RR_AIM_STEER){0};
        lock_miss_frames = 0;
        hitroll_target = 0;
        hitroll_pass = 1;
        aimcal_note_lock_change();
        pick = alt;
    }
    if (!pick.player) {
        static DWORD last_none_log;
        if ((DWORD)(now - last_none_log) >= 500u) {
            last_none_log = now;
            AIM_HKLOG("aim: no-target n=%d fov_px=%d group=%d locked=%llu",
                      count, b->aa_fov_px, group,
                      (unsigned long long)locked_addr);
            aimlogf("pick=none n=%d fov_px=%d group=%d dist_max=%d "
                    "clan=%d police=%d locked=%llu cand=%d inv=%d dead=%d "
                    "party=%d knocked=%d civ=%d friend=%d rel=%d range=%d "
                    "proj=%d fov=%d los=%d",
                    count, b->aa_fov_px, group, b->aa_dist,
                    b->aa_target_clan, b->aa_target_police,
                    (unsigned long long)locked_addr,
                    g_aim_stats.candidates, g_aim_stats.invalid_skip,
                    g_aim_stats.dead_skip, g_aim_stats.party_skip,
                    g_aim_stats.knocked_skip, g_aim_stats.civilian_skip,
                    g_aim_stats.friend_skip, g_aim_stats.relation_skip,
                    g_aim_stats.range_skip, g_aim_stats.no_projection,
                    g_aim_stats.outside_fov, g_aim_stats.blocked_los);
        }
        steer = (RR_AIM_STEER){0};
        last_position_at = 0;
        lock_miss_frames = 0;
        hitroll_target = 0;
        hitroll_pass = 1;
        return;
    }

    const RR_PLAYER* p = pick.player;
    if (!locked_addr || locked_addr != p->addr || locked_id != p->id) {
        if (locked_addr) {
            aimlogf("aim-lock-switch from=%d to=%d dist=%.1f",
                    locked_id, p->id, p->dist);
            aimcal_note_lock_change();
        }
        lock_started_at = now ? now : 1u;
        steer = (RR_AIM_STEER){0};
    }
    if (hitroll_target != p->addr) {
        int chance = b->aa_hit_chance;
        if (chance < 0) chance = 0;
        if (chance > 100) chance = 100;
        hitroll_target = p->addr;
        hitroll_pass = chance >= 100 || (chance > 0 && rand() % 100 < chance);
        if (!hitroll_pass) {
            aimlogf("hitroll-miss id=%d chance=%d suppressed-until-release", p->id,
                    chance);
        }
    }
    const float raw_dx = pick.dx, raw_dy = pick.dy;
    int lead_applied = 0;
    if (last_group != group) {
        steer = (RR_AIM_STEER){0};
    } else if (locked_addr) {
        /* Motion prediction: lead the target by the smoothing lag + snapshot
         * age. */
        RR_V3 predicted;
        float sx, sy;
        unsigned sample_ms = last_position_at
            ? (unsigned)(snapshot_at - last_position_at) : 0;
        unsigned age_ms = (unsigned)(now - snapshot_at);
        if (last_position_at && p->addr == locked_addr && !p->inveh &&
            b->aa_lead &&
            rr_aimbot_motion_point(pick.point, p->pos, last_position,
                                   sample_ms, age_ms, b->aa_smooth, p->dist,
                                   (unsigned)(b->aa_lead_ms < 0 ? 0 : b->aa_lead_ms),
                                   &predicted) &&
            game_w2s(camera, &predicted, vw, vh, &sx, &sy)) {
            float pdx = sx - cx, pdy = sy - cy;
            if (isfinite(pdx) && isfinite(pdy) &&
                (!b->aa_los_on || aim_clear_path(camera->pos, predicted)) &&
                pdx * pdx + pdy * pdy <=
                    (float)b->aa_fov_px * (float)b->aa_fov_px) {
                pick.dx = pdx;
                pick.dy = pdy;
                lead_applied = 1;
            }
        }
    }
    locked_addr = p->addr;
    locked_id = p->id;
    locked_seen_at = now;
    lock_miss_frames = 0;
    last_group = group;
    last_position = p->pos;
    last_position_at = snapshot_at;

    /* Keep the selected target/point stable for the hold; a failed hit roll
     * suppresses steering until a different target is acquired. */
    if (!hitroll_pass) {
        steer = (RR_AIM_STEER){0};
        return;
    }

    if (logged_target != p->addr) {
        logged_target = p->addr;
        AIM_HKLOG("aim: target-new id=%d name=%.20s dist=%.1f "
                  "err=(%.1f,%.1f) full_rig=%d",
                  p->id, p->name, p->dist, pick.dx, pick.dy, p->full_rig);
        aimlogf("target-new id=%d name=%.20s dist=%.1f "
                "err=(%.1f,%.1f) group=%d full_rig=%d bone=%d "
                "dead=%d hidden=%d rel=0x%X",
                p->id, p->name, p->dist, pick.dx, pick.dy,
                group, p->full_rig, b->aa_bone,
                p->dead, p->hidden_in_object, p->relationships);
    }

    /* Runaway guard - the threshold scales with the configured FOV and is
     * clamped to [300, 600] px (default fov_px=55 -> 330 px, down from the
     * fixed 400 px that let 304.8 px saturation in session 165 run to the
     * 128-count cap for eight frames). A single high-error frame only
     * suspends injection; three consecutive high-error frames abort the lock
     * so the next snapshot starts clean. */
    float runaway_threshold = (float)b->aa_fov_px * 6.0f;
    if (runaway_threshold < 300.0f) runaway_threshold = 300.0f;
    if (runaway_threshold > 600.0f) runaway_threshold = 600.0f;
    if (fabsf(pick.dx) > runaway_threshold ||
        fabsf(pick.dy) > runaway_threshold) {
        ++runaway_frames;
        aimlogf("runaway-guard err=(%.0f,%.0f) dist=%.1f id=%d name=%.16s "
                "streak=%d limit=%.0f",
                pick.dx, pick.dy, p->dist, p->id, p->name, runaway_frames,
                runaway_threshold);
        if (runaway_frames >= 3) {
            AIM_HKLOG("aim: runaway-abort err=(%.0f,%.0f) dist=%.1f streak=%d",
                      pick.dx, pick.dy, p->dist, runaway_frames);
            steer = (RR_AIM_STEER){0};
            locked_addr = 0;
            locked_id = 0;
            locked_seen_at = 0;
            lock_started_at = 0;
            runaway_frames = 0;
            aimcal_note_lock_change();
        }
        return;
    }
    runaway_frames = 0;

    int mx, my;
    int firing = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    rr_aimbot_step(&steer, pick.dx, pick.dy, camera->fov, vw, vh,
                   b->aa_smooth, b->aa_aim_cal, elapsed, firing, &mx, &my);

    /* At close range a small world-space change can swing the projected joint
     * by many pixels. The cap was previously only applied below 1 m; the
     * 165/182 failures happened at 2-6 m, so grade it up to 5 m. */
    if (p->dist < 5.0f) {
        int close_limit = 96;
        if (p->dist < 1.0f) close_limit = 40;
        else if (p->dist < 2.5f) close_limit = 64;
        if (mx > close_limit) mx = close_limit;
        if (mx < -close_limit) mx = -close_limit;
        if (my > close_limit) my = close_limit;
        if (my < -close_limit) my = -close_limit;
    }

    if (mx || my) {
        const unsigned long lock_age = lock_started_at
            ? (unsigned long)(now - lock_started_at) : 0ul;
        AIM_HKLOG("aim: move mx=%+4d my=%+4d dist=%.1f err=(%.1f,%.1f) path=%d",
                  mx, my, p->dist, pick.dx, pick.dy, rr_drv_inject_path());
        aimlogf("move id=%d name=%.16s mx=%+4d my=%+4d "
                "err=(%.1f,%.1f) dist=%.1f fov=%.1f "
                "cal=%d smooth=%d el=%lums path=%d firing=%d "
                "seq=%u snap_age=%lu lock_ms=%lu x0=%.1f y0=%.1f pred=%d "
                "cpr=%.0f",
                p->id, p->name, mx, my, pick.dx, pick.dy,
                p->dist, camera->fov, b->aa_aim_cal, b->aa_smooth,
                (unsigned long)elapsed, rr_drv_inject_path(), firing,
                snapshot_seq, (unsigned long)(now - snapshot_at),
                lock_age, raw_dx, raw_dy, lead_applied, g_aa_cpr);
    }

    /* Suspend injection on physical mouse frames. N-frame limit prevents a
     * jittery mouse from suppressing the aimbot forever. */
#define PHYS_CONSEC_MAX 2
    static int phys_consec = 0;
    if (g_aa_phys_pending) {
        if (++phys_consec > PHYS_CONSEC_MAX) {
            InterlockedExchange(&g_aa_phys_pending, 0);
            phys_consec = 0;
        }
    } else {
        phys_consec = 0;
    }
    int consumed_mx = 0;
    AIM_MOVE_COUNTS frame_move_counts = {0};
    if (!g_aa_phys_pending &&
        !br_friend_excluded(b, p->id, p->addr) &&
        !(b->aa_ignore_party && p->same_party))
        consumed_mx = aimbot_move_mouse(mx, my, &frame_move_counts);
    if (b->aa_auto_calibrate)
        aimbot_adapt_cal(consumed_mx, frame_move_counts.path, camera,
                         vw, vh, camera->fov,
                         frame_move_counts.attempted,
                         frame_move_counts.consumed,
                         firing, p->dist, p->id, p->addr);
}
