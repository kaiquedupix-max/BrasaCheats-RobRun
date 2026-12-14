#ifndef RR_BODY_JOINTS_H
#define RR_BODY_JOINTS_H
#include "rr_cham_types.h"
/* Attachment helpers remain available in the rig palette, but are not body
 * joints. A parked weapon helper can sit at the character origin. */
static int rr_rig_is_body_joint(int bone) {
    return bone>=0 && bone<RR_CHAM_BONES &&
           bone!=RR_RIG_WEAPONE1_JNT && bone!=RR_RIG_MAGAZINE1_JNT &&
           bone!=RR_RIG_BAG_JNT && bone!=RR_RIG_L_BAG_JNT && bone!=RR_RIG_R_BAG_JNT;
}
/* Keep the ESP skeleton to the 22 canonical body joints. Facial, finger, and
 * attachment helpers are useful to the rig but make noisy ESP lines. */
static int rr_rig_is_skeleton_joint(int bone) {
    switch (bone) {
    case RR_RIG_M_SPINE_1_JNT:
    case RR_RIG_M_SPINE_2_JNT:
    case RR_RIG_M_SPINE_3_JNT:
    case RR_RIG_M_NECK_JNT:
    case RR_RIG_M_HEAD_1_JNT:
    case RR_RIG_M_HEAD_2_JNT:
    case RR_RIG_L_ARM_0_JNT:
    case RR_RIG_L_ARM_1_JNT:
    case RR_RIG_L_ARM_2_JNT:
    case RR_RIG_L_ARM_3_JNT:
    case RR_RIG_R_ARM_0_JNT:
    case RR_RIG_R_ARM_1_JNT:
    case RR_RIG_R_ARM_2_JNT:
    case RR_RIG_R_ARM_3_JNT:
    case RR_RIG_L_LEG_1_JNT:
    case RR_RIG_L_LEG_2_JNT:
    case RR_RIG_L_LEG_3_JNT:
    case RR_RIG_L_FOOT_1_JNT:
    case RR_RIG_R_LEG_1_JNT:
    case RR_RIG_R_LEG_2_JNT:
    case RR_RIG_R_LEG_3_JNT:
    case RR_RIG_R_FOOT_1_JNT:
        return 1;
    default:
        return 0;
    }
}
#endif
