#pragma once

#include <stdint.h>
#include <stddef.h>
#include "third_party/imgui/imgui.h"

namespace study2 {

constexpr uint32_t kJointCount = 22;
constexpr uint32_t kMaxActors = 512;
constexpr uint32_t kMaxMarkers = 1024;

struct Vec3 { float x, y, z; };

struct Camera {
    float world_to_clip[16];
    uint32_t width;
    uint32_t height;
    uint64_t sampled_ms;
    bool valid;
    bool is_held; /* mirrors Study2CameraSnapshot::is_held; grace period extends to 8 s when set */
};

struct Pose {
    Vec3 world[kJointCount];
    uint8_t parent[kJointCount];
    uint32_t valid_mask;
    uint64_t sampled_ms;
    uint64_t rig_identity;
    uint32_t rig_generation;
    uint8_t skel_reason; /* 0 ok, 1 null model, 2 pose not fresh, 3 stale/other */
    bool valid;
    bool fallback;
};

struct Actor {
    uint64_t identity;
    int64_t entity_id;
    Vec3 root;
    Vec3 vehicle_root;
    float distance_m;
    bool distance_valid;
    Pose pose;
    Vec3 head;
    uint64_t head_sampled_ms;
    float health;
    float health_max;
    float armor;
    float armor_max;
    uint8_t armor_item_state; // 0 unknown, 1 no vest, 2 vest equipped
    uint8_t role;
    uint8_t state;       // 0 unknown, 1 active, 2 downed, 3 dead
    uint8_t in_vehicle;
    bool vehicle_root_valid;
    bool has_head;
    bool local;
    ImU32 color;
    char name[64];
    char weapon[64];
};

enum MarkerIconKind : uint8_t {
    MARKER_ICON_NONE = 0,
    MARKER_ICON_ARMOR_PLATE = 1,
    MARKER_ICON_INJECTOR = 2,
    MARKER_ICON_WEAPON = 3,
    MARKER_ICON_AMMO = 4,
    MARKER_ICON_MEDICAL = 5,
    MARKER_ICON_CONTAINER = 6,
    MARKER_ICON_VALUABLE = 7,
    MARKER_ICON_KEY = 8,
    MARKER_ICON_GRENADE = 9,
    MARKER_ICON_GENERIC_ITEM = 10,
    MARKER_ICON_ACCESS = 11,
    MARKER_ICON_VEHICLE = 12
};

struct Marker {
    uint64_t identity;
    Vec3 world;
    float distance_m;
    uint32_t color;
    char label[96];
    char item_name[64];
    bool valid;
    bool distance_valid;
    MarkerIconKind icon_kind;
};

struct Frame {
    Camera camera;
    const Actor *actors;
    uint32_t actor_count;
    const Marker *markers;
    uint32_t marker_count;
    Vec3 local_position;
    Vec3 local_forward;
    bool local_position_valid;
};

struct Settings {
    bool enabled;
    bool boxes;
    bool skeleton;
    int skeleton_mode;  // 0 off, 1 box only, 2 head only, 3 simple, 4 full
    bool head_dot;
    bool names;
    bool weapons;
    bool weapon_icons;
    float weapon_icon_size;
    bool distance;
    bool health;
    bool armor;
    bool state_labels;
    bool vehicle_state_label;
    bool view_angles;
    bool show_local;
    bool show_downed;
    bool show_dead;
    bool show_vehicle;
    bool adaptive_boxes;
    bool offscreen_arrows;
    bool radar;
    bool marker_labels;
    bool radar_rotate;
    bool box_fill;
    int radar_x;
    int radar_y;
    float radar_size;
    float radar_opacity;
    int box_style;
    int name_position;
    int weapon_position;
    int distance_position;
    float max_distance_m;
    float offscreen_range_m;
    float skeleton_distance_m;
    float fallback_height_m;
    float line_thickness;
    float box_thickness;
    float radar_range_m;
    float radar_dot_size;
    float marker_size;
    float marker_thickness;
    int marker_style;
    ImFont *label_font;
    float label_font_size;
    bool glow;
    float glow_radius;
    float glow_opacity;
    ImU32 box_color;
    ImU32 skeleton_color;
    ImU32 label_color;
    ImU32 glow_color;
};

struct Stats {
    uint32_t actors_seen;
    uint32_t actors_drawn;
    uint32_t boxes_drawn;
    uint32_t skeleton_segments;
    uint32_t markers_drawn;
    uint32_t rejected_pose_stale;
    uint32_t rejected_projection;
    uint32_t actors_rejected_bounds;
    uint32_t vehicle_pose_rejected;
    uint32_t vehicle_marker_fallbacks;
    uint32_t vehicles_without_root;
    uint32_t skel_ok;
    uint32_t skel_null_model;
    uint32_t skel_zero_bones;
    uint32_t skel_stale_pose;
    uint32_t skel_seated;
    uint32_t skel_dist_cull;
    uint32_t skel_class_reject;
    uint32_t skel_fallback_drawn;
};

bool Project(const Camera &camera, Vec3 world, ImVec2 &screen, float *depth = nullptr);
MarkerIconKind MarkerIconForName(const char *name);
MarkerIconKind MarkerIconForCategory(uint8_t category);
MarkerIconKind MarkerIconForWorldKind(uint8_t kind);
void DrawWeaponIconPreview(ImDrawList *draw_list, ImVec2 origin, float height,
    const char *weapon_name, ImU32 color);
float WeaponIconWidth(const char *weapon_name, float height);
void Draw(ImDrawList *draw_list, const Frame &frame, const Settings &settings,
    uint64_t now_ms, Stats *stats = nullptr);

} // namespace study2
