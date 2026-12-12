#pragma once

#include <stdint.h>
#include <imgui.h>
#include "live_state.h"
#include "study2_esp.h"

namespace aimbot2 {

constexpr uint32_t kJointCount = 22;
constexpr uint32_t kAllJointBits = (1u << kJointCount) - 1u;
constexpr float kDollCanvasHeight = 220.0f; /* T6: shared doll height */

struct Settings {
    bool enabled;
    int key;
    float fov_deg;
    int smooth;
    uint32_t hitboxes;
    uint32_t ignore;
    bool ignore_police;
    bool ignore_party;
    bool ignore_clan;
    bool ignore_civilian;
    bool ignore_downed;
    bool only_visible;
    bool show_fov;
    int priority;
    int role_police;
    int role_civilian;
    float spread_x; /* T11: read-only spread offset; inverse added to aim step */
    float spread_y;
};

struct DollPoint {
    uint32_t joint;
    float x;
    float y;
    float hit_radius;
};

struct Result {
    bool active;
    bool snapshot_ok;
    bool target_valid;
    bool input_attempted;
    bool input_accepted;
    uint64_t target_addr;
    int joint;
    float residual;
    float predicted_residual; /* residual minus injected counts still in flight */
    float dx;
    float dy;
    float step_x;
    float step_y;
    float fov_px;
    uint32_t actors;
    uint32_t eligible;
    ImVec2 target_screen;
};

/* Mouse counts already handed to the driver that the camera sample the aimbot
   is looking at does not contain yet. The game applies them on its next frame,
   so they are subtracted from the residual before the next step is sized. */
constexpr int kInflightCapacity = 32;

struct InflightStep {
    uint64_t time_ms;
    float x;
    float y;
};

struct State {
    uint64_t target_addr;
    int target_joint;
    float remainder_x;
    float remainder_y;
    InflightStep inflight[kInflightCapacity];
    uint32_t inflight_next;
    uint64_t rng_state;
    uint64_t last_camera_sequence;
    uint64_t last_snapshot_log_ms;
    bool active_previous;
    bool disabled_release_logged;
    uint64_t watchdog_target;
    int watchdog_joint;
    uint32_t watchdog_frames;
    float watchdog_anchor_residual;
    uint64_t stall_until_ms;
    Result last_result;
};

using LogCallback = void (*)(const char *message);

bool InitializeInput(LogCallback log);
bool MoveRelative(int32_t dx, int32_t dy, LogCallback log);
void ShutdownInput();
Settings DefaultSettings();
void LoadSettings(const wchar_t *ini_path, Settings &settings);
bool SaveSettings(const wchar_t *ini_path, const Settings &settings);
bool DrawSettings(Settings &settings, bool english, ImTextureID mannequin,
    const DollPoint *points, uint32_t point_count);
void Update(State &state, const Settings &settings, LiveGameState *shared,
    bool menu_open, bool foreground, uint64_t now_ms,
    LogCallback log, Result &result);
void DrawOverlay(ImDrawList *draw_list, const Settings &settings,
    const Result &result, const State &state, const study2::Camera &camera,
    float camera_fov_y, uint64_t now_ms);
void Reset(State &state);

} // namespace aimbot2
