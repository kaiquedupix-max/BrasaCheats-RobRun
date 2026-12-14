#ifndef ROBRUN_ESP_LIVE_STATE_H
#define ROBRUN_ESP_LIVE_STATE_H

#include <stddef.h>
#include <stdint.h>

#define ESP_STATE_MAGIC 0x45535031u
#define ESP_STATE_VERSION 28u
#define ESP_ACTOR_CAPACITY 512u
#define ESP_BONE_CAPACITY 64u
#define ESP_JOINT_CAPACITY 19u
#define ESP_RARE_ITEM_CAPACITY 256u
#define ESP_LOOT_MARKER_CAPACITY 1024u
#define ESP_MAX_LOOT             256u
#define ESP_MAX_CONTAINER        64u

/* Compatibility shims for overlay.cpp built from stage13 base.
   The ABI banner is dead code (g_abi_ok is always true in stage14). */
#define ESP_ABI_VERSION         28u
#define ESP_LOOT_CATEGORY_COUNT 7

#pragma pack(push, 1)
typedef struct { float x, y, z; } Vec3;

typedef struct {
    Vec3 pos;
    uint64_t addr;
    float dist;
    uint8_t cat;
    uint8_t vis;
    uint8_t rarity;
    uint8_t flags;
    int32_t price;
    char owner[16];
    char name[16];
} GroundItemState;
typedef struct {
    uint8_t rarity;
    uint8_t category;
    uint8_t quantity;
    uint8_t flags;
    char name[24];
} ContainerItemState;
typedef struct {
    uint64_t addr;
    Vec3 pos;
    float dist;
    uint8_t content_count;
    uint8_t best_rarity;
    uint8_t flags;
    uint8_t reserved;
    char name[24];
    ContainerItemState content[8];
} ContainerState;
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t ready;
    uint32_t entity_count;
    uint32_t screen_w, screen_h;
    Vec3 cam_pos, cam_fwd, cam_right, cam_up;
    float fov_y;
    int fov_source;
    Vec3 local_pos;
    uint8_t has_local;
    uint8_t cam_orientation_source;
    uint8_t proj_ok;
    uint8_t pad;
    struct {
        uint64_t addr;
        int64_t entity_id;
        Vec3 pos;
        float dist;
        uint8_t is_local;
        uint8_t has_distance;
        uint8_t pad2[2];
        Vec3 head;
        uint8_t has_head;
        uint8_t pad3[3];
        int32_t head_index;
    } e[ESP_ACTOR_CAPACITY];
    /* Camera motion fields — written by stage13+ writers only.
       v18 writer leaves these zero; overlay gracefully disables extrapolation when cam_tick_us==0. */
    Vec3 cam_vel;
    float cam_quat[4];
    float cam_angvel[3];
    int64_t cam_tick_us;
    /* Ground items — written by stage13+ writers only. v18 writer leaves these zero. */
    uint32_t ground_item_count;
    GroundItemState ground_items[ESP_MAX_LOOT];
    uint64_t game_ptr;
    uint64_t local_addr;
    uint32_t local_weapon_id;
    uint32_t local_ammo;
    uint32_t local_shot_seq;
    uint8_t local_weapon_class;
    uint8_t local_reloading;
    uint8_t has_local_weapon;
    uint8_t health_pad;
    uint32_t read_fail_streak;
    uint32_t reinit_count;
    uint32_t cache_entries;
    uint32_t last_reinit_ms;
    float local_spread_x;  /* T11: spread_off_x read via char_private chain */
    float local_spread_y;  /* T11: spread_off_y */
    uint8_t roulette_index;    /* T12: 255=unknown, 0-N=predicted slot index */
    uint8_t roulette_decided;  /* T12: 1=server decided value read; 0=predicted */
    uint16_t roulette_pad;
    uint32_t fov_stale_ms;
    uint32_t container_count;
    ContainerState containers[ESP_MAX_CONTAINER];
    uint8_t offsets_stale;      /* T14: 1=chain validation pending but camera valid */
    uint8_t offsets_stale_pad[3];
} ActorStateTable;
#pragma pack(pop)

typedef struct {
    uint8_t count;
    uint8_t head_index;
    uint8_t fallback;
    uint8_t pad;
    uint32_t valid_mask;
    uint8_t parent[ESP_BONE_CAPACITY];
    Vec3 position[ESP_BONE_CAPACITY];
} PoseRig;

typedef struct {
    uint64_t battle_model;
    uint64_t battle_updater;
    uint64_t entities_updater;
    uint64_t view_dictionary;
    uint32_t view_count;
    uint32_t model_count;
    uint32_t views_seen;
    uint32_t animation_valid;
    uint32_t refs_valid;
    uint32_t pointer_checks;
    uint32_t pointer_passes;
    uint32_t rigs_seen;
    uint32_t rigs_mapped;
    uint32_t best_joint_count;
    uint32_t head_mapped;
    int32_t joint_index[22];
    uint32_t chains_checked;
    uint32_t chains_valid;
    uint32_t fallback_count;
    uint64_t trace_entity;
    uint64_t trace_view;
    uint64_t trace_animation;
    uint64_t trace_head_ref;
    uint64_t trace_torso_ref;
    uint64_t trace_managed_transform[5];
    uint64_t trace_native_transform[5];
    uint64_t trace_hierarchy;
    uint64_t trace_head_native;
    int32_t trace_head_index;
    Vec3 trace_head_world;
} PoseDictionaryStats;

typedef struct {
    uint64_t addr;
    Vec3 pos;
    float dist;
    uint8_t rarity; /* 1=Common,2=Uncommon,3=Rare,4=Epic,5=Legendary,6=Exotic */
    int32_t price;
    uint8_t price_valid;
    uint8_t pad[3];
    char name[64];
} RareItemState;

typedef struct {
    uint64_t addr;
    Vec3 pos;
    float dist;
    uint8_t kind;   /* 1 random, 2 static, 3 node, 4 loot bag, 5 vehicle loot */
    uint8_t rarity; /* 0 no rarity, 1 common, 2 uncommon, 3 rare, 4 epic, 5 legendary, 6 exotic, 255 unresolved */
    int32_t price;
    uint8_t price_valid;
    uint8_t is_key; /* InventoryItemDescription.IsKey */
    uint8_t pad[2];
    char name[64];
} LootMarkerState;

typedef struct {
    uint32_t entry_count;
    uint32_t scan_cursor;
    uint32_t positioned_markers;
} Study2WorldLayerStats;

typedef struct {
    uint64_t addr;
    int64_t entity_id;
    uint64_t updated_ms;
    uint64_t point_updated_ms;
    uint64_t head_updated_ms;
    uint64_t rig_identity;
    uint32_t rig_generation;
    uint32_t rig_pad;
    uint8_t valid;
    uint8_t aim_point_valid;
    uint8_t has_head;
    uint8_t root_valid;
    uint8_t pad[4];
    int32_t head_index;
    Vec3 head;
    Vec3 aim_point;
    PoseRig rig;
    Vec3 root_at_sample;
} LivePoseRecord;

typedef struct {
    float value;
    float maximum;
    uint8_t state;
    uint8_t pad[3];
} ActorHealth;

typedef struct {
    float value;
    float maximum;
    uint8_t state;
    uint8_t presence_state; /* 0 unknown, 1 no vest, 2 vest equipped */
    uint8_t pad[2];
} ActorArmor;

/* Actor table and parallel per-actor metadata are published as one pinned
   double buffer. Camera and world-marker publication remain independent. */
typedef struct {
    ActorStateTable actors;
    uint8_t entity_kind[ESP_ACTOR_CAPACITY];
    uint8_t in_vehicle[ESP_ACTOR_CAPACITY];
    Vec3 vehicle_position[ESP_ACTOR_CAPACITY];
    uint8_t vehicle_position_valid[ESP_ACTOR_CAPACITY];
    uint8_t downed[ESP_ACTOR_CAPACITY];
    uint8_t overlay_visibility[ESP_ACTOR_CAPACITY];
    ActorHealth health[ESP_ACTOR_CAPACITY];
    ActorArmor armor[ESP_ACTOR_CAPACITY];
    int32_t inventory_value[ESP_ACTOR_CAPACITY];
    uint8_t inventory_value_state[ESP_ACTOR_CAPACITY];
    uint8_t visibility[ESP_ACTOR_CAPACITY];
    char nickname[ESP_ACTOR_CAPACITY][64];
    char weapon[ESP_ACTOR_CAPACITY][64];
    uint8_t role[ESP_ACTOR_CAPACITY];
    uint8_t role_value[ESP_ACTOR_CAPACITY];
    uint8_t role_value_valid[ESP_ACTOR_CAPACITY];
    uint8_t party_data_ready;
    uint8_t same_party[ESP_ACTOR_CAPACITY];
    char clan_tag[ESP_ACTOR_CAPACITY][32];
    char local_clan_tag[32];
    uint8_t local_role;
    int32_t vehicle_entity_id[ESP_ACTOR_CAPACITY];
    int32_t local_vehicle_entity_id;
} ActorStateBuffer;

/* Camera data has its own seqlock so rendering can consume a fresh view even
   while the actor dictionary and metadata are being refreshed. */
typedef struct {
    volatile int64_t sequence;
    float world_to_clip[16];
    Vec3 position, forward, right, up;
    float fov_y;
    uint32_t width, height;
    uint64_t sampled_ms;
    int64_t sampled_qpc;
    uint8_t valid; /* camera sample is valid, independent of projection */
    uint8_t is_held; /* 1 while the last good sample is bridged; sampled_ms stays at capture time and expires quickly */
    uint8_t fov_stale;
    uint8_t fov_source; /* 1=CameraState, 2=projection, 3=held, 4=Camera +0x168/+0x170, 5=vcam +0xB8, 6=validated cache */
    uint8_t proj_ok;
    uint8_t reserved[3];
    uint32_t camera_generation;
} Study2CameraSnapshot;

/* Actor state and the view/pose dictionary have independent publication
   counters. Readers merge their records by stable actor identity. */
typedef struct {
    /* Defect: stale build offsets could otherwise feed a partially valid frame to the renderer. */
    volatile uint32_t offset_self_test_state; /* 0 pending, 1 valid, 2 OFFSETS STALE, 3 chain pending */
    char offset_self_test_reason[96];
    volatile int32_t actor_active_buffer;
    volatile int32_t actor_readers[2];
    volatile int64_t actor_sequence;
    ActorStateBuffer actor_buffers[2];
    Study2CameraSnapshot camera;
    volatile int64_t actor_qpc;
    volatile int64_t pose_sequence;
    volatile int64_t pose_qpc;
    uint64_t pose_battle_model;
    uint64_t pose_view_dictionary;
    uint32_t pose_count;
    uint32_t pose_pad;
    PoseDictionaryStats pose_stats;
    LivePoseRecord poses[ESP_ACTOR_CAPACITY];
    uint64_t camera_addr;
    uint64_t camera_klass;
    uint64_t aim_updater_addr;
    uint64_t rotation_model_addr; /* Runtime FieldInfo-validated PlayerRotationInputModel. */
    uint64_t brain_addr;
    uint32_t target_pid;
    uint32_t fov_stable;
    volatile int32_t actor_range_cap_units;
    char game_assembly_sha256[65];
    float brain_dutch;
    float brain_fov;
    float brain_raw_orientation[4];
    uint32_t rare_item_count;
    RareItemState rare_items[ESP_RARE_ITEM_CAPACITY];
    uint32_t loot_marker_count;
    LootMarkerState loot_markers[ESP_LOOT_MARKER_CAPACITY];
    Study2WorldLayerStats study2_world_stats[10];
    /* Scene identity of the pass that published the pose table. A new epoch
       means a new world or camera: the consumer drops its joined records. */
    volatile int64_t pose_scene_epoch;
    volatile int32_t pose_scene_ready;
    uint32_t pose_scene_pad;
} LiveGameState;

/* Local overlay view rebuilt by joining live actors with the independent
   pose table. These arrays are never published as one combined frame. */
typedef struct {
    uint8_t entity_kind[ESP_ACTOR_CAPACITY];
    uint8_t in_vehicle[ESP_ACTOR_CAPACITY];
    Vec3 vehicle_position[ESP_ACTOR_CAPACITY];
    uint8_t vehicle_position_valid[ESP_ACTOR_CAPACITY];
    uint8_t downed[ESP_ACTOR_CAPACITY];
    uint8_t overlay_visibility[ESP_ACTOR_CAPACITY];
    ActorHealth health[ESP_ACTOR_CAPACITY];
    ActorArmor armor[ESP_ACTOR_CAPACITY];
    int32_t inventory_value[ESP_ACTOR_CAPACITY];
    uint8_t inventory_value_state[ESP_ACTOR_CAPACITY];
    uint8_t visibility[ESP_ACTOR_CAPACITY];
    char nickname[ESP_ACTOR_CAPACITY][64];
    char weapon[ESP_ACTOR_CAPACITY][64];
    uint8_t role[ESP_ACTOR_CAPACITY];
    uint8_t role_value[ESP_ACTOR_CAPACITY];
    uint8_t role_value_valid[ESP_ACTOR_CAPACITY];
    uint8_t party_data_ready;
    uint8_t same_party[ESP_ACTOR_CAPACITY];
    uint8_t local_role;
    int32_t vehicle_entity_id[ESP_ACTOR_CAPACITY];
    int32_t local_vehicle_entity_id;
    PoseRig bones[ESP_ACTOR_CAPACITY];
    uint8_t pose_valid[ESP_ACTOR_CAPACITY];
    Vec3 aim_point[ESP_ACTOR_CAPACITY];
    uint8_t aim_point_valid[ESP_ACTOR_CAPACITY];
    PoseDictionaryStats skeleton;
    uint32_t rare_item_count;
    RareItemState rare_items[ESP_RARE_ITEM_CAPACITY];
    uint32_t loot_marker_count;
    LootMarkerState loot_markers[ESP_LOOT_MARKER_CAPACITY];
    Study2WorldLayerStats study2_world_stats[10];
} OverlayCache;

typedef char esp_state_size_check[(sizeof(ActorStateTable) == 40596u +
    ESP_MAX_LOOT * (64u - 46u) +
    sizeof(uint64_t) * 2u + sizeof(uint32_t) * 9u + 4u +
    sizeof(ContainerState) * ESP_MAX_CONTAINER +
    8u /* T11: local_spread_x/y */ + 4u /* T12: roulette fields */ +
    4u /* T14: offsets_stale */) ? 1 : -1];
typedef char esp_state_header_check[(offsetof(ActorStateTable, cam_pos) == 24) ? 1 : -1];
typedef char esp_state_entities_check[(offsetof(ActorStateTable, e) == 96) ? 1 : -1];
typedef char esp_state_entity_stride_check[(sizeof(((ActorStateTable *)0)->e[0]) == 56) ? 1 : -1];
typedef char esp_state_proj_ok_offset_check[(offsetof(ActorStateTable, proj_ok) == 94u &&
    offsetof(ActorStateTable, e) == 96u) ? 1 : -1];
typedef char esp_state_ground_item_stride_check[(sizeof(GroundItemState) == 64) ? 1 : -1];
typedef char esp_state_container_item_check[(sizeof(ContainerItemState) == 28) ? 1 : -1];
typedef char esp_state_container_check[(sizeof(ContainerState) == 276) ? 1 : -1];
typedef char esp_state_container_array_check[(offsetof(ActorStateTable, containers) ==
    offsetof(ActorStateTable, container_count) + sizeof(uint32_t)) ? 1 : -1];
/* The pinning counters and sequence remain naturally aligned. */
typedef char esp_actor_sequence_check[(
    offsetof(LiveGameState, actor_sequence) % 8u == 0u &&
    offsetof(LiveGameState, actor_buffers) % 8u == 0u &&
    offsetof(LiveGameState, actor_readers) % 4u == 0u) ? 1 : -1];
typedef char esp_camera_state_alignment_check[(
    offsetof(LiveGameState, camera) % 8u == 0u &&
    offsetof(LiveGameState, camera) + sizeof(Study2CameraSnapshot) ==
        offsetof(LiveGameState, actor_qpc)) ? 1 : -1];
typedef char esp_camera_sequence_alignment_check[(
    offsetof(LiveGameState, camera) % 8u == 0u &&
    sizeof(Study2CameraSnapshot) % 8u == 0u) ? 1 : -1];
typedef char esp_camera_snapshot_size_check[(sizeof(Study2CameraSnapshot) == 168u &&
    offsetof(Study2CameraSnapshot, proj_ok) ==
        offsetof(Study2CameraSnapshot, fov_source) + 1u &&
    offsetof(Study2CameraSnapshot, camera_generation) == 160u) ? 1 : -1];

#endif



