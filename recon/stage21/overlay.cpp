// ROB RUN / Unity IL2CPP v39 - Discord framebuffer ESP with MouClass input.
// The desktop surface is shown only for the interactive settings menu.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <windowsx.h>
#include <tlhelp32.h>
#include <objbase.h>
#include <wincodec.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include <stdio.h>
#include <share.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <algorithm>
#include <fstream>
#include <string>
#include <vector>
#include <unordered_map>
#include "live_state.h"
#include "study2_esp.h"
#include "weapon_icon_tex.h"
#include "aimbot2.h"
#include "study2_recoil.h"
#include "third_party/imgui/imgui.h"
#include "third_party/imgui/backends/imgui_impl_win32.h"
#include "third_party/imgui/backends/imgui_impl_dx11.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

#include <winhttp.h>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "winhttp.lib")

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND, UINT, WPARAM, LPARAM);
extern "C" int snapshot_writer_run_inprocess(LiveGameState *state);
extern "C" void snapshot_writer_request_stop(void);

#define IDR_BRASA_LOGO 101
#define IDR_CHAR_IMAGE 102

namespace {

enum { CAM_MODE_LEGACY = 0, CAM_MODE_NATIVE = 1 };
enum EntityLoadState { ENTITY_LOAD_WAITING = 0, ENTITY_LOAD_DONE = 1 };
struct Vec2 { float x, y; };
struct Projection { float x, y, depth; };
struct BoxProjection { float left, top, right, bottom, height, depth; };
struct ProjectedRow { uint64_t addr; Vec3 world; Projection screen; };
struct DrawCamera {
    Vec3 pos, forward, right, up;
    float fov;
    float extrap_ms;
    bool valid, extrapolated;
};
struct CameraQuat { float x, y, z, w; };
struct GateState {
    bool g1 = false, g2 = false, g3 = false, g4 = false;
    bool g5 = false, g6 = false, g7 = false;
    float norms[3] = {};
    float dots[3] = {};
    float self_x = 0, self_y = 0;
    float ahead_x = 0, ahead_y = 0;
    float fov = 0, scale_near = 0, scale_far = 0;
    float fps = 0, age_ms = 1.0e9f;
    uint32_t entity_count = 0, screen_w = 0, screen_h = 0;
    uint32_t s6_heads = 0, s6_heads_in_box = 0;
    float s7_head_x = -1, s7_head_y = -1;
    uint64_t camera_addr = 0, camera_klass = 0;
    int fov_source = 0;
    bool s1=false,s2=false,s3=false,s4=false,s5=false,s6=false,s7=false,s8=false;
};

HANDLE g_poll_timer = nullptr;
HANDLE g_writer_thread = nullptr;
HANDLE g_overlay_instance_mutex = nullptr;
LiveGameState g_live_state = {};
const LiveGameState *g_live_state_ptr = &g_live_state;
ActorStateTable g_actor_state = {};
int64_t g_actor_qpc = 0;
int64_t g_pose_qpc = 0;
uint64_t g_last_pose_sequence = 0;
uint64_t g_pose_context_model = 0, g_pose_context_dictionary = 0;
int64_t g_pose_scene_epoch = -1;
int32_t g_pose_scene_ready = 0;
PoseDictionaryStats g_pose_stats = {};
struct PoseIdentity {
    uint64_t addr;
    int64_t entity_id;
    bool operator==(const PoseIdentity &other) const {
        return addr==other.addr&&entity_id==other.entity_id;
    }
};
struct PoseIdentityHash {
    size_t operator()(const PoseIdentity &key) const {
        uint64_t value=key.addr+0x9E3779B97F4A7C15ULL;
        value^=(uint64_t)key.entity_id+0x9E3779B97F4A7C15ULL+
            (value<<6)+(value>>2);
        value^=value>>30; value*=0xBF58476D1CE4E5B9ULL;
        value^=value>>27; value*=0x94D049BB133111EBULL;
        value^=value>>31;
        return (size_t)(value^(value>>32));
    }
};
std::unordered_map<PoseIdentity,LivePoseRecord,PoseIdentityHash> g_pose_records;
uint64_t g_camera_addr = 0, g_camera_klass = 0;
uint64_t g_updater_addr = 0, g_brain_addr = 0;
float g_brain_dutch = 0, g_brain_fov = 0, g_brain_raw[4] = {};
OverlayCache g_copy = {};
study2::Camera g_study2_camera = {};
Study2CameraSnapshot g_camera_snapshot = {};
int64_t g_last_camera_sequence = -1;
uint32_t g_camera_snapshot_pid = 0;
study2::RecoilState g_study2_recoil_state = {};
study2::Actor g_study2_actors[study2::kMaxActors] = {};
study2::Marker g_study2_markers[study2::kMaxMarkers] = {};
aimbot2::Settings g_aim2_settings = aimbot2::DefaultSettings();
aimbot2::State g_aim2_state = {};
aimbot2::Result g_aim2_result = {};
HWND g_hwnd = nullptr, g_game_hwnd = nullptr;
DWORD g_target_pid = 0;
uint64_t g_next_pid_scan_ms = 0;
ID3D11Device *g_device = nullptr;
ID3D11DeviceContext *g_context = nullptr;
IDXGISwapChain1 *g_swapchain = nullptr;
ID3D11RenderTargetView *g_rtv = nullptr;
ID3D11ShaderResourceView *g_logo_texture = nullptr;
UINT g_logo_width=0, g_logo_height=0;
ID3D11ShaderResourceView *g_char_texture = nullptr;
UINT g_char_width=0, g_char_height=0;
IDXGIDevice *g_dxgi_device = nullptr;
IDCompositionDevice *g_dcomp = nullptr;
IDCompositionTarget *g_dcomp_target = nullptr;
IDCompositionVisual *g_visual = nullptr;
FILE *g_log = nullptr;
wchar_t g_diagnostic_log_paths[2][MAX_PATH] = {};
wchar_t g_config_path[MAX_PATH] = {};
char g_config_status[96] = "not loaded";
int g_language=0; /* 0 Portuguese, 1 English */
int g_camera_mode=CAM_MODE_LEGACY;
int g_cam_extrap=0;
DrawCamera g_draw_camera = {};
int g_cam_motion_fallback_reason=-1;
EntityLoadState g_entity_load_state=ENTITY_LOAD_WAITING;
GateState g_gates;
bool g_menu_open = false, g_insert_was_down = false;
bool g_f9_was_down = false, g_f6_was_down = false;
bool g_focus_menu_next_frame=false;
/* Frozen legacy ESP draw code still compiles its disabled FOV-circle guard. */
bool g_aim_enabled=false, g_aim_show_fov=false;
float g_aim_fov_px=120.0f;
bool g_boxes = false, g_skeleton=false, g_names = false, g_distance = false, g_weapons = false;
bool g_weapon_icons = true;
float g_weapon_icon_size = 14.0f;
bool g_esp_enabled=false;
bool g_show_health_bar=false, g_show_armor_bar=true;
bool g_show_head_dot=false, g_pose_fallback=false;
bool g_adaptive_boxes=false, g_show_offscreen=false, g_show_states=false;
bool g_show_diagnostic_hud=false;
bool g_show_vehicle_state=false, g_show_dead=false;
bool g_show_local_view_angles=false;
bool g_esp_hide_teammates=false;
bool g_show_role_cop=false, g_show_role_robber=false, g_show_role_citizen=false;
bool g_show_role_settler=false, g_show_role_prisoner=false;
bool g_show_role_clan_member=false, g_show_role_hubber=false;
bool g_show_role_unknown=false;
bool g_show_clan=false;
enum EspFeatureColor {
    ESP_COLOR_BOX=0, ESP_COLOR_SKELETON, ESP_COLOR_NAME, ESP_COLOR_WEAPON,
    ESP_COLOR_DISTANCE, ESP_COLOR_DOWNED, ESP_COLOR_COUNT
};
enum EspLabelPosition { LABEL_ABOVE=0, LABEL_BELOW, LABEL_LEFT, LABEL_RIGHT };
enum EspLabel { LABEL_NAME=0, LABEL_WEAPON, LABEL_DISTANCE, LABEL_COUNT };
bool g_individual_esp_colors=false;
ImVec4 g_esp_feature_colors[ESP_COLOR_COUNT]={
    ImVec4(0.66f,0.34f,0.94f,1.0f), ImVec4(0.66f,0.34f,0.94f,1.0f),
    ImVec4(0.96f,0.92f,1.0f,1.0f), ImVec4(0.88f,0.84f,0.94f,1.0f),
    ImVec4(0.92f,0.88f,0.96f,1.0f), ImVec4(1.0f,0.74f,0.31f,1.0f)};
int g_esp_label_position[LABEL_COUNT]={LABEL_ABOVE,LABEL_LEFT,
    LABEL_RIGHT};
static int g_esp_font_index=0;
static float g_esp_font_size=18.0f;
static ImFont *g_esp_fonts[7]={};
static ImFont *g_esp_font=nullptr;
static ImFont *g_ui_font=nullptr;
static const char *g_esp_font_names[7]={"Default","Arial","Segoe UI",
    "Tahoma","Verdana","Consolas","Trebuchet MS"};
bool g_show_local = false;
bool g_role_colors=false, g_role_labels=false;
bool g_show_common=false, g_show_uncommon=false, g_show_rare=false;
bool g_show_epic=false, g_show_legendary=false, g_show_exotic=false;
bool g_show_unknown_loot=false;
bool g_show_loot_markers=false;
bool g_study2_world_layers[10]={true,true,true,true,true,true,true,true,true,true};
bool g_world_show_labels=false, g_world_show_distance=false;
bool g_world_coverage=true;
int g_world_marker_style=0;
float g_world_range_m=500.0f, g_world_marker_size=4.0f;
float g_world_marker_thickness=1.5f;
bool g_show_dead_loot=false;
bool g_show_keys=false;
bool g_ground_items_enabled=false;
bool g_ground_item_category[ESP_LOOT_CATEGORY_COUNT]={false,false,false,false,false,false,false};
ImVec4 g_ground_item_colors[ESP_LOOT_CATEGORY_COUNT]={
    ImVec4(0.98f,0.43f,0.24f,1.0f), ImVec4(0.95f,0.79f,0.24f,1.0f),
    ImVec4(0.31f,0.91f,0.46f,1.0f), ImVec4(0.35f,0.68f,1.0f,1.0f),
    ImVec4(0.78f,0.57f,0.96f,1.0f), ImVec4(0.28f,0.91f,0.84f,1.0f),
    ImVec4(1.0f,0.62f,0.12f,1.0f)};
bool g_recoil_enabled=false;
float g_recoil_strength=100.0f;
float g_recoil_gain=8.0f;
int g_recoil_yaw_sign=-1;
int g_recoil_pitch_sign=1;
int g_actor_range_cap_units=1000;
bool g_show_container_content=false;
bool g_show_settlers=false;
bool g_show_in_vehicle=true;
bool g_show_downed=false;
ImVec4 g_loot_marker_color=ImVec4(0.25f,0.9f,0.85f,1.0f);
struct JointPick {
    uint8_t bone,parent;
    float x,y,hit_radius;
    const char *pt,*en;
};
/* bone values must match kJointOptions joint indices in aimbot2.cpp:
   0=Hips,1=LShoulder,2=Chest,3=Neck,4=Head,10=RShoulder,12=LKnee,16=RKnee */
static const JointPick g_joint_pick_map[ESP_JOINT_CAPACITY]={
    {4,255,.4970f,.0839f,.090f,"Cabeca","Head"},
    {3,4,.4970f,.1571f,.055f,"Pescoco","Neck"},
    {2,3,.4970f,.1678f,.105f,"Peito","Chest"},
    {5,2,.4970f,.2536f,.090f,"Coluna","Spine"},
    {0,5,.5000f,.4281f,.105f,"Quadril","Pelvis"},
    {1,2,.3574f,.2054f,.100f,"Ombro esquerdo","Left shoulder"},
    {6,1,.2815f,.3804f,.095f,"Cotovelo esquerdo","Left elbow"},
    {7,6,.2481f,.5143f,.105f,"Mao esquerda","Left hand"},
    {10,2,.6301f,.2107f,.100f,"Ombro direito","Right shoulder"},
    {8,10,.6882f,.3550f,.095f,"Cotovelo direito","Right elbow"},
    {9,8,.7490f,.5036f,.105f,"Mao direita","Right hand"},
    {11,0,.3939f,.5090f,.100f,"Quadril esquerdo","Left hip"},
    {12,11,.3756f,.6842f,.095f,"Joelho esquerdo","Left knee"},
    {13,12,.3452f,.9232f,.085f,"Tornozelo esquerdo","Left ankle"},
    {14,13,.2969f,.9732f,.105f,"Pe esquerdo","Left foot"},
    {15,0,.6006f,.5090f,.100f,"Quadril direito","Right hip"},
    {16,15,.5972f,.6893f,.095f,"Joelho direito","Right knee"},
    {17,16,.6188f,.9110f,.085f,"Tornozelo direito","Right ankle"},
    {18,17,.6610f,.9625f,.105f,"Pe direito","Right foot"}
};
bool g_exclude_capture = false;
bool g_discord_fb_enabled = true;
struct DiscordFramebufferHeader {
    UINT Magic;
    volatile LONG FrameCount;
    UINT NoClue;
    UINT Width;
    UINT Height;
    BYTE Buffer[1];
};
HANDLE g_discord_fb_mapping = nullptr;
DiscordFramebufferHeader *g_discord_fb_header = nullptr;
DWORD g_discord_fb_pid = 0;
uint64_t g_discord_fb_retry_ms = 0;
uint64_t g_discord_fb_last_publish_ms = 0;
uint64_t g_discord_fb_report_ms = 0;
uint64_t g_discord_fb_published_frames = 0;
DWORD g_discord_fb_last_error = 0;
DWORD g_discord_fb_last_error_pid = 0;
int g_box_style = 0;
float g_box_thickness=1.5f, g_skeleton_thickness=1.35f;
float g_fallback_height=1.75f, g_offscreen_range=1000.0f;
bool g_box_fill=false;
bool g_glow=false;
float g_glow_radius=6.0f, g_glow_opacity=0.4f;
ImVec4 g_glow_color_v=ImVec4(0.0f,0.0f,0.0f,0.0f);
bool g_radar_enabled=false, g_radar_rotate=false;
float g_radar_size=180.0f, g_radar_range=250.0f, g_radar_opacity=0.55f;
float g_radar_dot_size=4.0f, g_radar_x=150.0f, g_radar_y=190.0f;
ImVec4 g_cop_color=ImVec4(0.28f,0.62f,1.00f,1.00f);
ImVec4 g_robber_color=ImVec4(1.00f,0.48f,0.16f,1.00f);
ImVec4 g_citizen_color=ImVec4(0.30f,0.85f,0.58f,1.00f);
ImVec4 g_loot_rarity_colors[7]={
    ImVec4(0.72f,0.72f,0.76f,1.0f), ImVec4(0.92f,0.92f,0.92f,1.0f),
    ImVec4(0.22f,0.86f,0.38f,1.0f), ImVec4(0.25f,0.56f,1.0f,1.0f),
    ImVec4(0.72f,0.34f,1.0f,1.0f), ImVec4(1.0f,0.72f,0.18f,1.0f),
    ImVec4(1.0f,0.42f,0.12f,1.0f)};
// User account data (read from %TEMP%\brasa_user.dat written by loader)
char g_user_name[128]     = {};
char g_user_plan[64]      = {};
int  g_user_days          = 0;
char g_user_avatar_url[512] = {};
ID3D11ShaderResourceView *g_user_avatar_srv = nullptr;
UINT g_user_avatar_w = 0, g_user_avatar_h = 0;

/* F1: ABI validation state */
bool g_abi_ok = false;
uint16_t g_abi_writer_ver = 0;
uint32_t g_abi_writer_struct_size = 0;

/* S2: skeleton draw modes */
enum SkeletonMode {
    SKEL_OFF      = 0,
    SKEL_BOX_ONLY = 1,
    SKEL_HEAD_ONLY= 2,
    SKEL_SIMPLE   = 3,
    SKEL_FULL     = 4,
};
int g_skeleton_mode = SKEL_OFF;

/* V5: render cutoff distance (configurable) */
float g_esp_render_distance = 400.0f;
/* bone detail (full hierarchy) distance threshold, metres */
float g_bone_detail_distance = 100.0f;
/* V5: distance at which we start shrinking text */
static constexpr float kFontScaleStartDist = 150.0f;

/* Phase 2 stubs */
static inline bool entitlement_check() { return true; }
static char g_license_token[256] = {}; /* --license-token arg, ignored */

/* V6: per-entity fade in/out Ã¢â‚¬â€ addr Ã¢â€ â€™ first-seen tick (ms) */
static std::unordered_map<uint64_t,uint64_t> g_entity_first_seen;
static constexpr float kFadeMs = 150.0f;

/* V8: occlusion explicit indicator */

/* V9: entity count cap per frame */

/* apply V6 alpha fade to any ImU32 color */
static ImU32 fade_color(ImU32 col, uint64_t addr, uint64_t now_ms) {
    if (kFadeMs <= 0.0f) return col;
    auto it = g_entity_first_seen.find(addr);
    if (it == g_entity_first_seen.end()) {
        g_entity_first_seen[addr] = now_ms;
        it = g_entity_first_seen.find(addr);
    }
    float t = (float)(now_ms - it->second) / kFadeMs;
    if (t >= 1.0f) return col;
    uint8_t a = (uint8_t)((col >> 24) * t);
    return (col & 0x00FFFFFFu) | ((uint32_t)a << 24);
}

bool g_alpha_enabled = false;
bool g_overlay_presented = false;
bool g_have_actor_state = false, g_warned_fullscreen = false;
bool g_fov_stable = false;
LONG g_width = 1, g_height = 1;
int64_t g_qpc_frequency = 0, g_frame_window_qpc = 0;
int64_t g_last_actor_sequence = -1;
uint32_t g_actor_empty_streak = 0;
uint64_t g_actor_blink_suppressed = 0;
uint64_t g_actor_blink_visible = 0;
uint64_t g_frame_window_count = 0;
float g_fps = 0;
uint64_t g_last_evidence_ms = 0, g_last_gate_log_ms = 0;
uint64_t g_last_skeleton_log_ms = 0;
uint64_t g_last_present_ms = 0;
/* Defect: seqlock retries, camera/entity skew, and present cadence were not measurable. */
uint64_t g_last_present_tick_ms = 0, g_overlay_present_interval_ms = 0;
volatile LONG64 g_discarded_seqlock_frames = 0;
bool g_last_render_stale = true;
uint32_t g_boxes_drawn = 0;
std::vector<ProjectedRow> g_first_projected;
uint64_t g_startup_session=0, g_success_toast_started=0;
bool g_success_toasts_queued=false;
bool g_success_toasts_completed=false;

bool g_writer_has_exited=false;
DWORD g_writer_last_exit_code=0;

void log_line(const char *fmt, ...) {
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    OutputDebugStringA(line);
    OutputDebugStringA("\n");
    if (g_log) { fprintf(g_log, "%s\n", line); fflush(g_log); }
}

// ===========================================================================
// Stage21: software ESP rasterizer for Discord MMF overlay
// ===========================================================================
static void sw_pixel(BYTE *buf, UINT w, UINT h, int x, int y,
    BYTE b, BYTE g, BYTE r)
{
    if (x < 0 || y < 0 || (UINT)x >= w || (UINT)y >= h) return;
    BYTE *p = buf + ((size_t)(UINT)y * w + (UINT)x) * 4;
    p[0] = b; p[1] = g; p[2] = r; p[3] = 128; // 50% alpha
}

static void sw_line(BYTE *buf, UINT w, UINT h,
    int x0, int y0, int x1, int y1, BYTE b, BYTE g, BYTE r)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        sw_pixel(buf, w, h, x0, y0, b, g, r);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = err * 2;
        if (e2 >= dy) { if (x0 == x1) break; err += dy; x0 += sx; }
        if (e2 <= dx) { if (y0 == y1) break; err += dx; y0 += sy; }
    }
}

static void sw_rect(BYTE *buf, UINT w, UINT h,
    int x0, int y0, int x1, int y1, BYTE b, BYTE g, BYTE r)
{
    sw_line(buf, w, h, x0, y0, x1, y0, b, g, r);
    sw_line(buf, w, h, x1, y0, x1, y1, b, g, r);
    sw_line(buf, w, h, x1, y1, x0, y1, b, g, r);
    sw_line(buf, w, h, x0, y1, x0, y0, b, g, r);
}

static void sw_fill_rect(BYTE *buf, UINT w, UINT h,
    int x0, int y0, int x1, int y1, BYTE b, BYTE g, BYTE r)
{
    for (int fy = y0; fy <= y1; ++fy)
        sw_line(buf, w, h, x0, fy, x1, fy, b, g, r);
}

static void sw_circle(BYTE *buf, UINT w, UINT h,
    int cx, int cy, int rad, BYTE b, BYTE g, BYTE r)
{
    if (rad <= 0) return;
    int x = 0, y = rad, d = 1 - rad;
    while (x <= y) {
        sw_pixel(buf, w, h, cx + x, cy + y, b, g, r);
        sw_pixel(buf, w, h, cx - x, cy + y, b, g, r);
        sw_pixel(buf, w, h, cx + x, cy - y, b, g, r);
        sw_pixel(buf, w, h, cx - x, cy - y, b, g, r);
        sw_pixel(buf, w, h, cx + y, cy + x, b, g, r);
        sw_pixel(buf, w, h, cx - y, cy + x, b, g, r);
        sw_pixel(buf, w, h, cx + y, cy - x, b, g, r);
        sw_pixel(buf, w, h, cx - y, cy - x, b, g, r);
        ++x;
        if (d < 0) d += 2 * x + 1;
        else { --y; d += 2 * (x - y) + 1; }
    }
}

// 5x7 bitmap font, ASCII 32-126 (95 entries)
// Each glyph: 7 bytes, bits[4:0] = 5 pixels left-to-right per row (top to bottom)
static const BYTE sw_font_5x7[95][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // 32 ' '
    {0x04,0x04,0x04,0x04,0x00,0x04,0x00}, // 33 '!'
    {0x0a,0x0a,0x00,0x00,0x00,0x00,0x00}, // 34 '"'
    {0x0a,0x1f,0x0a,0x0a,0x1f,0x0a,0x00}, // 35 '#'
    {0x04,0x0f,0x14,0x0e,0x05,0x1e,0x04}, // 36 '$'
    {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, // 37 '%'
    {0x0c,0x12,0x14,0x08,0x15,0x12,0x0d}, // 38 '&'
    {0x0c,0x04,0x08,0x00,0x00,0x00,0x00}, // 39 '\''
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, // 40 '('
    {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, // 41 ')'
    {0x00,0x04,0x15,0x0e,0x15,0x04,0x00}, // 42 '*'
    {0x00,0x04,0x04,0x1f,0x04,0x04,0x00}, // 43 '+'
    {0x00,0x00,0x00,0x00,0x0c,0x04,0x08}, // 44 ','
    {0x00,0x00,0x00,0x1f,0x00,0x00,0x00}, // 45 '-'
    {0x00,0x00,0x00,0x00,0x00,0x0c,0x00}, // 46 '.'
    {0x01,0x02,0x02,0x04,0x08,0x10,0x10}, // 47 '/'
    {0x0e,0x11,0x13,0x15,0x19,0x11,0x0e}, // 48 '0'
    {0x04,0x0c,0x04,0x04,0x04,0x04,0x0e}, // 49 '1'
    {0x0e,0x11,0x01,0x06,0x08,0x10,0x1f}, // 50 '2'
    {0x1f,0x02,0x04,0x06,0x01,0x11,0x0e}, // 51 '3'
    {0x02,0x06,0x0a,0x12,0x1f,0x02,0x02}, // 52 '4'
    {0x1f,0x10,0x1e,0x01,0x01,0x11,0x0e}, // 53 '5'
    {0x06,0x08,0x10,0x1e,0x11,0x11,0x0e}, // 54 '6'
    {0x1f,0x01,0x02,0x04,0x08,0x08,0x08}, // 55 '7'
    {0x0e,0x11,0x11,0x0e,0x11,0x11,0x0e}, // 56 '8'
    {0x0e,0x11,0x11,0x0f,0x01,0x02,0x0c}, // 57 '9'
    {0x00,0x0c,0x00,0x00,0x0c,0x00,0x00}, // 58 ':'
    {0x00,0x0c,0x00,0x00,0x0c,0x04,0x08}, // 59 ';'
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, // 60 '<'
    {0x00,0x00,0x1f,0x00,0x1f,0x00,0x00}, // 61 '='
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, // 62 '>'
    {0x0e,0x11,0x01,0x06,0x04,0x00,0x04}, // 63 '?'
    {0x0e,0x11,0x17,0x15,0x17,0x10,0x0e}, // 64 '@'
    {0x04,0x0a,0x11,0x11,0x1f,0x11,0x11}, // 65 'A'
    {0x1e,0x11,0x11,0x1e,0x11,0x11,0x1e}, // 66 'B'
    {0x0e,0x11,0x10,0x10,0x10,0x11,0x0e}, // 67 'C'
    {0x1c,0x12,0x11,0x11,0x11,0x12,0x1c}, // 68 'D'
    {0x1f,0x10,0x10,0x1e,0x10,0x10,0x1f}, // 69 'E'
    {0x1f,0x10,0x10,0x1e,0x10,0x10,0x10}, // 70 'F'
    {0x0e,0x11,0x10,0x17,0x11,0x11,0x0f}, // 71 'G'
    {0x11,0x11,0x11,0x1f,0x11,0x11,0x11}, // 72 'H'
    {0x0e,0x04,0x04,0x04,0x04,0x04,0x0e}, // 73 'I'
    {0x07,0x02,0x02,0x02,0x02,0x12,0x0c}, // 74 'J'
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, // 75 'K'
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1f}, // 76 'L'
    {0x11,0x1b,0x15,0x11,0x11,0x11,0x11}, // 77 'M'
    {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, // 78 'N'
    {0x0e,0x11,0x11,0x11,0x11,0x11,0x0e}, // 79 'O'
    {0x1e,0x11,0x11,0x1e,0x10,0x10,0x10}, // 80 'P'
    {0x0e,0x11,0x11,0x11,0x15,0x12,0x0d}, // 81 'Q'
    {0x1e,0x11,0x11,0x1e,0x14,0x12,0x11}, // 82 'R'
    {0x0f,0x10,0x10,0x0e,0x01,0x01,0x1e}, // 83 'S'
    {0x1f,0x04,0x04,0x04,0x04,0x04,0x04}, // 84 'T'
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0e}, // 85 'U'
    {0x11,0x11,0x11,0x11,0x11,0x0a,0x04}, // 86 'V'
    {0x11,0x11,0x11,0x15,0x15,0x1b,0x11}, // 87 'W'
    {0x11,0x11,0x0a,0x04,0x0a,0x11,0x11}, // 88 'X'
    {0x11,0x11,0x0a,0x04,0x04,0x04,0x04}, // 89 'Y'
    {0x1f,0x01,0x02,0x04,0x08,0x10,0x1f}, // 90 'Z'
    {0x0e,0x08,0x08,0x08,0x08,0x08,0x0e}, // 91 '['
    {0x10,0x08,0x04,0x04,0x02,0x01,0x01}, // 92 '\'
    {0x0e,0x02,0x02,0x02,0x02,0x02,0x0e}, // 93 ']'
    {0x04,0x0a,0x11,0x00,0x00,0x00,0x00}, // 94 '^'
    {0x00,0x00,0x00,0x00,0x00,0x00,0x1f}, // 95 '_'
    {0x08,0x04,0x00,0x00,0x00,0x00,0x00}, // 96 '`'
    {0x00,0x00,0x0e,0x01,0x0f,0x11,0x0f}, // 97 'a'
    {0x10,0x10,0x1e,0x11,0x11,0x11,0x1e}, // 98 'b'
    {0x00,0x00,0x0e,0x10,0x10,0x11,0x0e}, // 99 'c'
    {0x01,0x01,0x0f,0x11,0x11,0x11,0x0f}, // 100 'd'
    {0x00,0x00,0x0e,0x11,0x1f,0x10,0x0e}, // 101 'e'
    {0x06,0x09,0x08,0x1c,0x08,0x08,0x08}, // 102 'f'
    {0x00,0x00,0x0f,0x11,0x11,0x0f,0x01}, // 103 'g'
    {0x10,0x10,0x1e,0x11,0x11,0x11,0x11}, // 104 'h'
    {0x00,0x04,0x00,0x04,0x04,0x04,0x0e}, // 105 'i'
    {0x00,0x02,0x00,0x02,0x02,0x12,0x0c}, // 106 'j'
    {0x10,0x10,0x12,0x14,0x18,0x14,0x12}, // 107 'k'
    {0x0c,0x04,0x04,0x04,0x04,0x04,0x0e}, // 108 'l'
    {0x00,0x00,0x1a,0x15,0x15,0x11,0x11}, // 109 'm'
    {0x00,0x00,0x1e,0x11,0x11,0x11,0x11}, // 110 'n'
    {0x00,0x00,0x0e,0x11,0x11,0x11,0x0e}, // 111 'o'
    {0x00,0x00,0x1e,0x11,0x11,0x1e,0x10}, // 112 'p'
    {0x00,0x00,0x0f,0x11,0x11,0x0f,0x01}, // 113 'q'
    {0x00,0x00,0x16,0x09,0x08,0x08,0x08}, // 114 'r'
    {0x00,0x00,0x0e,0x10,0x0e,0x01,0x1e}, // 115 's'
    {0x08,0x08,0x1c,0x08,0x08,0x09,0x06}, // 116 't'
    {0x00,0x00,0x11,0x11,0x11,0x13,0x0d}, // 117 'u'
    {0x00,0x00,0x11,0x11,0x11,0x0a,0x04}, // 118 'v'
    {0x00,0x00,0x11,0x11,0x15,0x15,0x0a}, // 119 'w'
    {0x00,0x00,0x11,0x0a,0x04,0x0a,0x11}, // 120 'x'
    {0x00,0x00,0x11,0x11,0x0f,0x01,0x0e}, // 121 'y'
    {0x00,0x00,0x1f,0x02,0x04,0x08,0x1f}, // 122 'z'
    {0x06,0x04,0x04,0x08,0x04,0x04,0x06}, // 123 '{'
    {0x04,0x04,0x04,0x04,0x04,0x04,0x04}, // 124 '|'
    {0x0c,0x04,0x04,0x02,0x04,0x04,0x0c}, // 125 '}'
    {0x00,0x08,0x15,0x02,0x00,0x00,0x00}, // 126 '~'
};

static void sw_char(BYTE *buf, UINT w, UINT h, int x, int y, char c,
    BYTE b, BYTE g, BYTE r)
{
    if (c < 32 || c > 126) c = '?';
    const BYTE *glyph = sw_font_5x7[(int)(unsigned char)c - 32];
    for (int row = 0; row < 7; ++row) {
        const BYTE bits = glyph[row];
        for (int col = 0; col < 5; ++col)
            if (bits & (1 << (4 - col)))
                sw_pixel(buf, w, h, x + col, y + row, b, g, r);
    }
}

static void sw_text(BYTE *buf, UINT w, UINT h, int x, int y,
    const char *text, BYTE b, BYTE g, BYTE r)
{
    if (!text) return;
    int cx = x;
    for (; *text; ++text) {
        if (*text == '\n') { cx = x; y += 9; continue; }
        sw_char(buf, w, h, cx, y, *text, b, g, r);
        cx += 6; // 5px wide + 1px spacing
    }
}

static float sw_fov_radius_px(float fov_deg, float camera_fov_y, UINT height)
{
    if (!height || !isfinite(fov_deg) || !isfinite(camera_fov_y) ||
        camera_fov_y < 5.0f || camera_fov_y > 120.0f) return 0.0f;
    const float kPi = 3.14159265f;
    const float wh = std::max(1.0f, std::min(90.0f, fov_deg)) * (kPi / 360.0f);
    const float ch = camera_fov_y * (kPi / 360.0f);
    const float ct = tanf(ch), wt = tanf(wh);
    if (!isfinite(ct) || ct <= 0.0f || !isfinite(wt) || wt <= 0.0f) return 0.0f;
    return wt / ct * ((float)height * 0.5f);
}
// ===========================================================================

static void discord_fb_disconnect(const char *reason)
{
    if(g_discord_fb_header||g_discord_fb_mapping)
        log_line("[DISCORD:FB] disconnected pid=%lu reason=%s frames=%llu",
            g_discord_fb_pid,reason?reason:"unknown",
            (unsigned long long)g_discord_fb_published_frames);
    if(g_discord_fb_header) UnmapViewOfFile(g_discord_fb_header);
    if(g_discord_fb_mapping) CloseHandle(g_discord_fb_mapping);
    g_discord_fb_header=nullptr;
    g_discord_fb_mapping=nullptr;
    g_discord_fb_pid=0;
    g_discord_fb_published_frames=0;
    g_discord_fb_last_publish_ms=0;
    g_discord_fb_report_ms=0;
}

static bool discord_fb_connect(DWORD pid,uint64_t now_ms)
{
    char name[128]={};
    if(!pid||_snprintf_s(name,sizeof(name),_TRUNCATE,
        "DiscordOverlay_Framebuffer_Memory_%lu",pid)<0) return false;
    HANDLE mapping=OpenFileMappingA(FILE_MAP_ALL_ACCESS,FALSE,name);
    if(!mapping) {
        const DWORD error=GetLastError();
        if(g_discord_fb_last_error_pid!=pid||g_discord_fb_last_error!=error) {
            log_line("[DISCORD:FB] retry pid=%lu error=%lu",pid,error);
            g_discord_fb_last_error_pid=pid;
            g_discord_fb_last_error=error;
        }
        g_discord_fb_retry_ms=now_ms+3000;
        return false;
    }
    auto *header=static_cast<DiscordFramebufferHeader *>(MapViewOfFile(
        mapping,FILE_MAP_ALL_ACCESS,0,0,0));
    if(!header) {
        const DWORD error=GetLastError();
        CloseHandle(mapping);
        if(g_discord_fb_last_error_pid!=pid||g_discord_fb_last_error!=error) {
            log_line("[DISCORD:FB] retry pid=%lu error=%lu stage=map",pid,error);
            g_discord_fb_last_error_pid=pid;
            g_discord_fb_last_error=error;
        }
        g_discord_fb_retry_ms=now_ms+3000;
        return false;
    }
    MEMORY_BASIC_INFORMATION mbi={};
    const SIZE_T header_bytes=offsetof(DiscordFramebufferHeader,Buffer);
    if(!VirtualQuery(header,&mbi,sizeof(mbi))||mbi.State!=MEM_COMMIT||
        mbi.RegionSize<header_bytes) {
        UnmapViewOfFile(header);
        CloseHandle(mapping);
        log_line("[DISCORD:FB] retry pid=%lu error=%lu stage=header",
            pid,ERROR_INVALID_DATA);
        g_discord_fb_retry_ms=now_ms+3000;
        return false;
    }
    g_discord_fb_mapping=mapping;
    g_discord_fb_header=header;
    g_discord_fb_pid=pid;
    g_discord_fb_last_error=0;
    g_discord_fb_last_error_pid=0;
    g_discord_fb_retry_ms=now_ms+3000;
    log_line("[DISCORD:FB] connected pid=%lu magic=0x%08lX size=%ux%u",
        pid,header->Magic,header->Width,header->Height);
    return true;
}

static void discord_fb_publish(uint64_t now_ms)
{
    static bool last_enabled=true;
    static UINT last_wait_width=0,last_wait_height=0;
    static uint64_t last_report_frames=0;
    if(!g_discord_fb_enabled||!g_target_pid) {
        if(g_discord_fb_header||g_discord_fb_mapping)
            discord_fb_disconnect(!g_discord_fb_enabled?"disabled":"no_target");
        if(last_enabled!=g_discord_fb_enabled) {
            log_line("[DISCORD:FB] enabled=%s",
                g_discord_fb_enabled?"yes":"no");
            last_enabled=g_discord_fb_enabled;
        }
        return;
    }
    if(!last_enabled) {
        log_line("[DISCORD:FB] enabled=yes");
        last_enabled=true;
    }
    if(g_discord_fb_header&&g_discord_fb_pid!=g_target_pid) {
        discord_fb_disconnect("target_pid_changed");
        g_discord_fb_retry_ms=0;
    }
    if(!g_discord_fb_header) {
        if(now_ms<g_discord_fb_retry_ms) return;
        if(!discord_fb_connect(g_target_pid,now_ms)) return;
        last_report_frames=0;
    }
    if(now_ms-g_discord_fb_last_publish_ms<8) return;

    const UINT target_width=g_discord_fb_header->Width;
    const UINT target_height=g_discord_fb_header->Height;
    if(!target_width||!target_height||target_width>16384||target_height>16384) {
        if(target_width!=last_wait_width||target_height!=last_wait_height) {
            log_line("[DISCORD:FB] waiting pid=%lu size=%ux%u",
                g_discord_fb_pid,target_width,target_height);
            last_wait_width=target_width;
            last_wait_height=target_height;
        }
        return;
    }
    const ULONGLONG required=(ULONGLONG)offsetof(
        DiscordFramebufferHeader,Buffer)+(ULONGLONG)target_width*
        (ULONGLONG)target_height*4ull;
    MEMORY_BASIC_INFORMATION mbi={};
    const uintptr_t view_begin=(uintptr_t)g_discord_fb_header;
    const bool region_ok=VirtualQuery(g_discord_fb_header,&mbi,sizeof(mbi))&&
        mbi.State==MEM_COMMIT;
    ULONGLONG available=0;
    if(region_ok) {
        const uintptr_t region_base=(uintptr_t)mbi.BaseAddress;
        if(view_begin>=region_base&&view_begin-region_base<=mbi.RegionSize)
            available=(ULONGLONG)(mbi.RegionSize-(view_begin-region_base));
    }
    if(!region_ok||required>available) {
        log_line("[DISCORD:FB] disconnected pid=%lu reason=capacity required=%llu available=%llu",
            g_discord_fb_pid,(unsigned long long)required,
            (unsigned long long)available);
        discord_fb_disconnect("capacity");
        g_discord_fb_retry_ms=now_ms+3000;
        return;
    }

    // Stage21: software rasterize ESP directly into MMF Buffer (no D3D11 readback)
    BYTE *buffer = g_discord_fb_header->Buffer;
    const UINT W = target_width, H = target_height;

    LARGE_INTEGER sw_t0, sw_t1, sw_freq;
    QueryPerformanceFrequency(&sw_freq);
    QueryPerformanceCounter(&sw_t0);

    memset(buffer, 0, (size_t)W * H * 4);

    if (g_study2_camera.valid && g_study2_camera.width && g_study2_camera.height) {
        // Draw actors: box + skeleton + name (<=120m)
        const UINT actor_count = g_esp_enabled
            ? std::min(g_actor_state.entity_count, (UINT)ESP_ACTOR_CAPACITY)
            : 0;
        for (UINT i = 0; i < actor_count; ++i) {
            const auto &actor = g_actor_state.e[i];
            if (!actor.addr || actor.is_local) continue;
            if (g_copy.downed[i] == 3) continue; // dead
            if (!g_show_downed && g_copy.downed[i] == 2) continue; // downed

            const PoseRig *rig_ptr=g_copy.pose_valid[i]&&
                !g_copy.bones[i].fallback?&g_copy.bones[i]:nullptr;
            if(!rig_ptr) {
                if(g_pose_fallback&&g_copy.in_vehicle[i]!=2&&
                    isfinite(actor.pos.x)&&isfinite(actor.pos.y)&&
                    isfinite(actor.pos.z)) {
                    const float height=g_fallback_height;
                    ImVec2 feet{},top{};
                    if(study2::Project(g_study2_camera,
                            study2::Vec3{actor.pos.x,actor.pos.y,actor.pos.z},
                            feet)&&
                        study2::Project(g_study2_camera,
                            study2::Vec3{actor.pos.x,actor.pos.y+height,
                                actor.pos.z},top)) {
                        const float box_height=std::fabs(feet.y-top.y);
                        if(isfinite(box_height)&&box_height>=3.0f&&
                            box_height<=(float)H*0.85f) {
                            const float half_width=std::max(2.0f,
                                box_height*0.20f);
                            const int bx0=(int)feet.x-(int)half_width;
                            const int bx1=(int)feet.x+(int)half_width;
                            const int by0=(int)std::min(feet.y,top.y);
                            const int by1=(int)std::max(feet.y,top.y);
                            if(g_boxes)
                                sw_rect(buffer,W,H,bx0,by0,bx1,by1,
                                    0,170,240);
                            if(g_names&&actor.has_distance&&
                                isfinite(actor.dist)&&actor.dist<=120.0f) {
                                const char *nick=g_copy.nickname[i];
                                if(nick[0])
                                    sw_text(buffer,W,H,bx0,by0-9,nick,
                                        245,236,255);
                            }
                        }
                    }
                }
                continue;
            }
            const PoseRig &rig = *rig_ptr;
            float mnx = 1e9f, mxx = -1e9f, mny = 1e9f, mxy = -1e9f;
            bool any = false;

            for (uint8_t j = 0; j < rig.count && j < (uint8_t)ESP_BONE_CAPACITY; ++j) {
                if (!(rig.valid_mask & (1u << j))) continue;
                const ::Vec3 &bp = rig.position[j];
                if (!isfinite(bp.x) || !isfinite(bp.y) || !isfinite(bp.z)) continue;
                ImVec2 sc;
                if (!study2::Project(g_study2_camera,
                    study2::Vec3{bp.x, bp.y, bp.z}, sc)) continue;
                if (sc.x < mnx) mnx = sc.x;
                if (sc.x > mxx) mxx = sc.x;
                if (sc.y < mny) mny = sc.y;
                if (sc.y > mxy) mxy = sc.y;
                any = true;
            }
            if (!any) continue;

            const int bx0 = (int)mnx - 4, by0 = (int)mny - 4;
            const int bx1 = (int)mxx + 4, by1 = (int)mxy + 4;
            if (g_boxes)
                sw_rect(buffer, W, H, bx0, by0, bx1, by1, 240, 87, 168);

            // Skeleton
            for (uint8_t j = 0; g_skeleton && j < rig.count &&
                    j < (uint8_t)ESP_BONE_CAPACITY; ++j) {
                if (!(rig.valid_mask & (1u << j))) continue;
                const uint8_t par = rig.parent[j];
                if (par >= rig.count || par == j || par >= ESP_BONE_CAPACITY) continue;
                if (!(rig.valid_mask & (1u << par))) continue;
                const ::Vec3 &p0 = rig.position[j], &p1 = rig.position[par];
                if (!isfinite(p0.x) || !isfinite(p1.x)) continue;
                ImVec2 s0, s1;
                if (!study2::Project(g_study2_camera,
                    study2::Vec3{p0.x, p0.y, p0.z}, s0)) continue;
                if (!study2::Project(g_study2_camera,
                    study2::Vec3{p1.x, p1.y, p1.z}, s1)) continue;
                const bool approximate=rig.fallback!=0;
                sw_line(buffer, W, H,
                    (int)s0.x, (int)s0.y, (int)s1.x, (int)s1.y,
                    approximate?0:240,approximate?170:87,
                    approximate?240:168);
            }

            // Name â€” skip if > 120m
            if (g_names && actor.has_distance && isfinite(actor.dist) &&
                actor.dist <= 120.0f) {
                const char *nick = g_copy.nickname[i];
                if (nick[0]) sw_text(buffer, W, H, bx0, by0 - 9, nick,
                    245, 236, 255);
            }
        }

        // FOV circle
        const bool cam_ok = g_camera_snapshot.valid &&
            isfinite(g_camera_snapshot.fov_y) &&
            g_camera_snapshot.fov_y >= 5.0f &&
            g_camera_snapshot.fov_y <= 120.0f;
        if (g_aim2_settings.show_fov) {
            /* The circle must describe the frame being drawn. Take the exact
               radius Aim2 gates on, otherwise the live camera FOV — never a
               cached radius, which looked like a FOV locked to the previous
               section while the camera was being re-probed. */
            float fpx = 0.0f;
            if (g_aim2_result.active && g_aim2_result.fov_px > 0.0f &&
                isfinite(g_aim2_result.fov_px))
                fpx = g_aim2_result.fov_px;
            else if (cam_ok && !g_camera_snapshot.is_held)
                fpx = sw_fov_radius_px(g_aim2_settings.fov_deg,
                    g_camera_snapshot.fov_y, H);
            if (fpx > 0.0f && fpx < (float)std::min(W, H)) {
                g_aim_fov_px = fpx;
                sw_circle(buffer, W, H, (int)(W / 2), (int)(H / 2),
                    (int)fpx, 100, 85, 218);
            }
        }
        if (g_aim2_result.active && g_aim2_result.snapshot_ok &&
            g_aim2_result.target_valid) {
            const int tx = (int)g_aim2_result.target_screen.x;
            const int ty = (int)g_aim2_result.target_screen.y;
            sw_circle(buffer, W, H, tx, ty, 5, 85, 70, 255);
            sw_line(buffer, W, H, tx - 8, ty, tx + 8, ty, 85, 70, 255);
            sw_line(buffer, W, H, tx, ty - 8, tx, ty + 8, 85, 70, 255);
        }
    }

    // Calibration banner â€” top-right, 16px margins, red, 8s timeout,
    // only while camera unvalidated; never for fov_stale alone
    {
        static uint64_t sw_banner_ms = 0;
        const bool cam_valid = g_study2_camera.valid && !g_study2_camera.is_held;
        if (!cam_valid) {
            if (!sw_banner_ms) sw_banner_ms = now_ms;
            const uint64_t elapsed = now_ms >= sw_banner_ms ?
                now_ms - sw_banner_ms : 0;
            const char *msg = elapsed < 8000 ?
                "CALIBRATING" : "CAMERA NOT CALIBRATED";
            const int tlen = (int)strlen(msg);
            const int tw = tlen * 6 - 1;
            const int bx = (int)W - 16 - tw - 6;
            const int by = 16;
            sw_fill_rect(buffer, W, H, bx - 3, by - 3, bx + tw + 3, by + 10,
                48, 48, 220);
            sw_text(buffer, W, H, bx, by, msg, 255, 255, 255);
        } else {
            sw_banner_ms = 0;
        }
    }

    QueryPerformanceCounter(&sw_t1);
    const double sw_ms = sw_freq.QuadPart ?
        (double)(sw_t1.QuadPart - sw_t0.QuadPart) * 1000.0 /
        (double)sw_freq.QuadPart : 0.0;

    InterlockedIncrement(&g_discord_fb_header->FrameCount);
    g_discord_fb_last_publish_ms=now_ms;
    ++g_discord_fb_published_frames;
    if(!g_discord_fb_report_ms||now_ms-g_discord_fb_report_ms>=10000) {
        log_line("[DISCORD:SW] pid=%lu frames=%llu interval_ms=%llu "
            "size=%ux%u raster_ms=%.2f",
            g_discord_fb_pid,
            (unsigned long long)(g_discord_fb_published_frames-last_report_frames),
            (unsigned long long)(g_discord_fb_report_ms?
                now_ms-g_discord_fb_report_ms:0),
            W, H, sw_ms);
        last_report_frames=g_discord_fb_published_frames;
        g_discord_fb_report_ms=now_ms;
    }
}

typedef LONG (NTAPI *NtQueryTimerResolutionFn)(PULONG, PULONG, PULONG);
typedef LONG (NTAPI *NtSetTimerResolutionFn)(ULONG, BOOLEAN, PULONG);
static NtSetTimerResolutionFn g_set_timer_resolution = nullptr;
static bool g_timer_resolution_requested = false;

/* Defect: timer resolution was assumed from a high-resolution waitable timer. */
static void request_one_ms_timer_resolution() {
    const HMODULE ntdll=GetModuleHandleW(L"ntdll.dll");
    const auto query=ntdll?reinterpret_cast<NtQueryTimerResolutionFn>(
        GetProcAddress(ntdll,"NtQueryTimerResolution")):nullptr;
    g_set_timer_resolution=ntdll?reinterpret_cast<NtSetTimerResolutionFn>(
        GetProcAddress(ntdll,"NtSetTimerResolution")):nullptr;
    ULONG minimum=0,maximum=0,current=0;
    const LONG before=query?query(&minimum,&maximum,&current):-1;
    const LONG set_status=g_set_timer_resolution?
        g_set_timer_resolution(10000,TRUE,&current):-1;
    g_timer_resolution_requested=set_status>=0;
    const LONG after=query?query(&minimum,&maximum,&current):-1;
    log_line("[CAPTURE] timer_resolution before=0x%08lX query_after=0x%08lX set=0x%08lX min_100ns=%lu max_100ns=%lu current_100ns=%lu current_ms=%.3f requested_1ms=%s",
        before,after,set_status,minimum,maximum,current,
        (double)current/10000.0,
        g_timer_resolution_requested&&after>=0&&current<=10000?"yes":"no");
}

static void restore_timer_resolution() {
    if(!g_timer_resolution_requested||!g_set_timer_resolution) return;
    ULONG current=0;
    const LONG status=g_set_timer_resolution(10000,FALSE,&current);
    log_line("[CAPTURE] timer_resolution restored status=0x%08lX current_100ns=%lu",
        status,current);
    g_timer_resolution_requested=false;
}

bool set_project_working_directory() {
    wchar_t module[MAX_PATH]={};
    const DWORD length=GetModuleFileNameW(nullptr,module,MAX_PATH);
    if(!length||length>=MAX_PATH) return false;
    wchar_t *slash=wcsrchr(module,L'\\');
    if(!slash) return false;
    *slash=0;
    for(int i=0;i<2;i++) {
        slash=wcsrchr(module,L'\\');
        if(!slash) return false;
        *slash=0;
    }
    wchar_t recon_dir[MAX_PATH]={};
    if(swprintf_s(recon_dir,_countof(recon_dir),L"%s\\recon",module)<0)
        return false;
    const DWORD attributes=GetFileAttributesW(recon_dir);
    if(attributes==INVALID_FILE_ATTRIBUTES||
        !(attributes&FILE_ATTRIBUTE_DIRECTORY)) return false;
    return SetCurrentDirectoryW(module)!=FALSE;
}

const char *ui(const char *pt,const char *en) {
    return g_language==0?pt:en;
}

const char *reader_exit_reason(DWORD code) {
    switch(code) {
        case 10: return ui("Layout de comunicacao invalido","Reader ABI mismatch");
        case 11: return ui("global-metadata.dat indisponivel","metadata not found/opened");
        case 12: return ui("Rob Run.exe nao encontrado","Rob Run.exe not found");
        case 13: return ui("Acesso ao driver RtcIo falhou","RtcIo driver access failed");
        case 14: return ui("Metadata do jogo nao validada","Game metadata validation failed");
        case 15: return ui("Classes do jogo nao resolvidas","Game classes were not resolved");
        case 16: return ui("Campos do jogo nao validados","Game fields failed validation");
        case 17: return ui("Classe de entidades nao resolvida","Entity class was not resolved");
        case 18: return ui("Falha ao iniciar o leitor","ActorStateTable reader setup failed");
        case 19: return ui("Acesso ao processo do jogo falhou","Game process access failed");
        case 20: return ui("Driver RtcIo indisponivel","RtcIo driver unavailable");
        case 21: return ui("Leitor encerrou antes de publicar entidades","Reader stopped before publishing entities");
        case 22: return ui("Identidade do driver nao confere","Driver build identity mismatch");
        default: return ui("Falha de inicializacao nao identificada","Unclassified startup failure");
    }
}

void format_price(int32_t price,char *out,size_t capacity) {
    if(!capacity) return;
    out[0]='\0';
    if(price<0) return;
    char digits[32];
    _snprintf_s(digits,sizeof(digits),_TRUNCATE,"%ld",(long)price);
    const size_t length=strlen(digits);
    size_t at=0;
    if(at+1<capacity) out[at++]='$';
    for(size_t i=0;i<length&&at+1<capacity;i++) {
        if(i&&(length-i)%3==0&&at+1<capacity) out[at++]=g_language==0?'.':',';
        if(at+1>=capacity) break;
        out[at++]=digits[i];
    }
    out[at]='\0';
}

void initialize_config_path() {
    wchar_t module_path[MAX_PATH] = {};
    const DWORD module_len = GetModuleFileNameW(nullptr, module_path,
        _countof(module_path));
    if (module_len && module_len < _countof(module_path)) {
        wchar_t *separator = wcsrchr(module_path, L'\\');
        if (separator) {
            *separator = L'\0';
            wchar_t adjacent_ini[MAX_PATH] = {};
            if (swprintf_s(adjacent_ini, _countof(adjacent_ini),
                L"%s\\RobRunESP.ini", module_path) >= 0) {
                const DWORD ini_attrs = GetFileAttributesW(adjacent_ini);
                if (ini_attrs != INVALID_FILE_ATTRIBUTES &&
                    !(ini_attrs & FILE_ATTRIBUTE_DIRECTORY)) {
                    wcscpy_s(g_config_path, _countof(g_config_path),
                        adjacent_ini);
                    return;
                }
            }
        }
    }

    wchar_t local_app_data[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local_app_data,
                                             _countof(local_app_data));
    if (!n || n >= _countof(local_app_data)) { g_config_path[0]=0; return; }

    wchar_t config_dir[MAX_PATH] = {};
    if (swprintf_s(config_dir, _countof(config_dir), L"%s\\BrasaCheats", local_app_data) < 0) {
        g_config_path[0]=0;
        return;
    }
    if (!CreateDirectoryW(config_dir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        g_config_path[0]=0;
        return;
    }
    const DWORD attrs = GetFileAttributesW(config_dir);
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        g_config_path[0]=0;
        return;
    }
    if (swprintf_s(g_config_path, _countof(g_config_path), L"%s\\RobRunESP.ini", config_dir) < 0)
        g_config_path[0]=0;
}

bool initialize_overlay_log() {
    wchar_t local_app_data[MAX_PATH]={};
    const DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",local_app_data,
        _countof(local_app_data));
    if(!n||n>=_countof(local_app_data)) return false;
    wchar_t log_dir[MAX_PATH]={},log_path[MAX_PATH]={};
    if(swprintf_s(log_dir,_countof(log_dir),L"%s\\BrasaCheats",
        local_app_data)<0) return false;
    if(!CreateDirectoryW(log_dir,nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)
        return false;
    if(swprintf_s(log_path,_countof(log_path),L"%s\\RobRunOverlay.log",
        log_dir)<0) return false;
    /* Defect: live capture could not read the overlay log while it was open. */
    g_log=_wfsopen(log_path,L"a",_SH_DENYNO);
    return g_log!=nullptr;
}

static void delete_overlay_runtime_logs()
{
    wchar_t local_app_data[MAX_PATH]={};
    const DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",local_app_data,
        (DWORD)_countof(local_app_data));
    if(n&&n<_countof(local_app_data)) {
        wchar_t path[MAX_PATH]={};
        if(swprintf_s(path,_countof(path),L"%s\\BrasaCheats\\RobRunOverlay.log",
            local_app_data)>=0)
            DeleteFileW(path);
    }
    DeleteFileW(L"recon\\stage21\\overlay.log");
    DeleteFileW(L"recon\\live_verified_reader.log");
    for(size_t i=0;i<_countof(g_diagnostic_log_paths);i++) {
        if(g_diagnostic_log_paths[i][0])
            DeleteFileW(g_diagnostic_log_paths[i]);
        g_diagnostic_log_paths[i][0]=L'\0';
    }
}

bool config_write_text(const wchar_t *key,const wchar_t *value) {
    return g_config_path[0]&&WritePrivateProfileStringW(L"Config",key,value,
        g_config_path)!=FALSE;
}

bool config_write_ascii(const wchar_t *key,const char *value) {
    wchar_t text[128]={};
    if(!value||MultiByteToWideChar(CP_ACP,0,value,-1,text,
        (int)_countof(text))<=0) return false;
    return config_write_text(key,text);
}

bool config_read_ascii(const wchar_t *key,char *value,size_t capacity) {
    if(!key||!value||capacity<2||!g_config_path[0]) return false;
    wchar_t text[128]={};
    if(!GetPrivateProfileStringW(L"Config",key,L"",text,
        (DWORD)_countof(text),g_config_path)||!text[0]) return false;
    const int converted=WideCharToMultiByte(CP_ACP,0,text,-1,value,
        (int)capacity,nullptr,nullptr);
    return converted>0;
}

bool config_write_int(const wchar_t *key,int value) {
    wchar_t text[32];
    if(swprintf_s(text,_countof(text),L"%d",value)<0) return false;
    return config_write_text(key,text);
}

bool config_write_float(const wchar_t *key,float value) {
    wchar_t text[48];
    if(!isfinite(value)||swprintf_s(text,_countof(text),L"%.6f",value)<0)
        return false;
    return config_write_text(key,text);
}

bool config_write_color(const wchar_t *key,const ImVec4 &color) {
    wchar_t text[96];
    if(!isfinite(color.x)||!isfinite(color.y)||!isfinite(color.z)||
        !isfinite(color.w)||swprintf_s(text,_countof(text),L"%.5f,%.5f,%.5f,%.5f",
            color.x,color.y,color.z,color.w)<0) return false;
    return config_write_text(key,text);
}

int config_read_int(const wchar_t *key,int fallback,int minimum,int maximum) {
    if(!g_config_path[0]) return fallback;
    int value=(int)GetPrivateProfileIntW(L"Config",key,(UINT)fallback,
        g_config_path);
    return std::max(minimum,std::min(maximum,value));
}

int config_read_camera_mode() {
    wchar_t value[32]={};
    if(!g_config_path[0]||!GetPrivateProfileStringW(L"Config",
        L"camera_mode",L"legacy",value,(DWORD)_countof(value),g_config_path))
        return CAM_MODE_LEGACY;
    if(_wcsicmp(value,L"legacy")==0||wcscmp(value,L"0")==0)
        return CAM_MODE_LEGACY;
    if(_wcsicmp(value,L"native")==0||wcscmp(value,L"1")==0)
        return CAM_MODE_NATIVE;
    return CAM_MODE_LEGACY;
}

float config_read_float(const wchar_t *key,float fallback,float minimum,
    float maximum) {
    wchar_t text[64]={};
    if(!g_config_path[0]||!GetPrivateProfileStringW(L"Config",key,L"",
        text,(DWORD)_countof(text),g_config_path)||!text[0]) return fallback;
    wchar_t *end=nullptr;
    float value=wcstof(text,&end);
    if(end==text||!isfinite(value)) return fallback;
    return std::max(minimum,std::min(maximum,value));
}

void config_read_color(const wchar_t *key,ImVec4 &color) {
    wchar_t text[128]={};
    float r=0,g=0,b=0,a=0;
    if(!g_config_path[0]||!GetPrivateProfileStringW(L"Config",key,L"",
        text,(DWORD)_countof(text),g_config_path)||
        swscanf_s(text,L"%f,%f,%f,%f",&r,&g,&b,&a)!=4||
        !isfinite(r)||!isfinite(g)||!isfinite(b)||!isfinite(a)) return;
    color=ImVec4(std::max(0.0f,std::min(1.0f,r)),
        std::max(0.0f,std::min(1.0f,g)),
        std::max(0.0f,std::min(1.0f,b)),
        std::max(0.0f,std::min(1.0f,a)));
}

static void select_esp_font()
{
    g_esp_font_index=std::max(0,std::min(6,g_esp_font_index));
    g_esp_font=g_esp_fonts[g_esp_font_index]?g_esp_fonts[g_esp_font_index]:
        g_esp_fonts[0];
}

static void initialize_esp_fonts()
{
    ImGuiIO &io=ImGui::GetIO();
    static const char *files[]={"segoeui.ttf","arial.ttf","segoeui.ttf",
        "tahoma.ttf","verdana.ttf","consola.ttf","trebuc.ttf"};
    ImFontConfig font_config{};
    font_config.OversampleH=3;
    font_config.OversampleV=2;
    font_config.PixelSnapH=false;
    font_config.RasterizerMultiply=1.0f;
    char windows_dir[MAX_PATH]={0};
    UINT length=GetWindowsDirectoryA(windows_dir,(UINT)sizeof(windows_dir));
    if(length&&length<sizeof(windows_dir)) {
        for(int i=0;i<7;i++) {
            char path[MAX_PATH]={0};
            if(_snprintf_s(path,sizeof(path),_TRUNCATE,"%s\\Fonts\\%s",
                windows_dir,files[i])<0) continue;
            if(GetFileAttributesA(path)==INVALID_FILE_ATTRIBUTES) continue;
            g_esp_fonts[i]=io.Fonts->AddFontFromFileTTF(path,32.0f,&font_config,
                io.Fonts->GetGlyphRangesDefault());
            if(!g_esp_fonts[i])
                log_line("[ESP] font unavailable name=%s path=%s; default font remains available.",
                    g_esp_font_names[i],path);
        }
    } else {
        log_line("[ESP] font discovery skipped reason=Windows_fonts_directory_unavailable; default font remains available.");
    }
    if(!g_esp_fonts[0]) {
        ImFontConfig fallback_config{};
        fallback_config.SizePixels=20.0f;
        fallback_config.OversampleH=2;
        fallback_config.OversampleV=2;
        fallback_config.PixelSnapH=false;
        g_esp_fonts[0]=io.Fonts->AddFontDefault(&fallback_config);
    }
    if(length&&length<sizeof(windows_dir)) {
        char ui_font_path[MAX_PATH]={0};
        if(_snprintf_s(ui_font_path,sizeof(ui_font_path),_TRUNCATE,
            "%s\\Fonts\\segoeui.ttf",windows_dir)>=0&&
            GetFileAttributesA(ui_font_path)!=INVALID_FILE_ATTRIBUTES)
            g_ui_font=io.Fonts->AddFontFromFileTTF(ui_font_path,16.0f,
                &font_config,io.Fonts->GetGlyphRangesDefault());
    }
    if(!g_ui_font) {
        ImFontConfig ui_fallback{};
        ui_fallback.SizePixels=16.0f;
        ui_fallback.OversampleH=2;
        ui_fallback.OversampleV=2;
        ui_fallback.PixelSnapH=false;
        g_ui_font=io.Fonts->AddFontDefault(&ui_fallback);
    }
    if(g_ui_font) io.FontDefault=g_ui_font;
    select_esp_font();
}

static ImVec2 esp_text_size(const char *text,float size=0.0f)
{
    if(!text) return ImVec2(0,0);
    ImFont *font=g_esp_font?g_esp_font:ImGui::GetFont();
    const float font_size=size>0.0f?size:
        (g_esp_font?g_esp_font_size:ImGui::GetFontSize());
    return font->CalcTextSizeA(font_size,
        std::numeric_limits<float>::max(),0.0f,text);
}

bool save_config() {
    if(!g_config_path[0]) { strcpy_s(g_config_status,"config path unavailable"); return false; }
    bool ok=true;
#define CFG_SAVE_INT(key,value) do { if(!config_write_int(L##key,(int)(value))) ok=false; } while(0)
#define CFG_SAVE_FLOAT(key,value) do { if(!config_write_float(L##key,(float)(value))) ok=false; } while(0)
#define CFG_SAVE_COLOR(key,value) do { if(!config_write_color(L##key,(value))) ok=false; } while(0)
    CFG_SAVE_INT("Version",1);
    CFG_SAVE_INT("Language",g_language);
    {
        static const wchar_t *camera_modes[]={L"legacy",L"native"};
        int mode=g_camera_mode;
        if(mode<CAM_MODE_LEGACY||mode>CAM_MODE_NATIVE) mode=CAM_MODE_LEGACY;
        if(!config_write_text(L"camera_mode",camera_modes[mode])) ok=false;
    }
    CFG_SAVE_INT("cam_extrap",0);
    if(!aimbot2::SaveSettings(g_config_path,g_aim2_settings)) ok=false;
    CFG_SAVE_INT("ActorRangeCapUnits",g_actor_range_cap_units);
    CFG_SAVE_INT("Boxes",g_boxes); CFG_SAVE_INT("showSkeleton",g_skeleton);
    CFG_SAVE_INT("enabled",g_esp_enabled);
    CFG_SAVE_INT("showName",g_names); CFG_SAVE_INT("showDistance",g_distance);
    CFG_SAVE_INT("showHeldItem",g_weapons);
    CFG_SAVE_INT("showWeaponIcon",g_weapon_icons);
    CFG_SAVE_INT("weaponIconSize",(int)(g_weapon_icon_size+0.5f)); CFG_SAVE_INT("showLocal",g_show_local);
    CFG_SAVE_INT("showHealthBar",g_show_health_bar);
    CFG_SAVE_INT("showArmorBar",g_show_armor_bar);
    CFG_SAVE_INT("showHeadDot",g_show_head_dot);
    CFG_SAVE_INT("poseFallback",g_pose_fallback);
    CFG_SAVE_INT("adaptiveBoxes",g_adaptive_boxes);
    CFG_SAVE_INT("showOffscreen",g_show_offscreen);
    CFG_SAVE_INT("showStates",g_show_states);
    CFG_SAVE_INT("showStatus",g_show_states);
    CFG_SAVE_INT("ShowDiagnosticHud",g_show_diagnostic_hud);
    CFG_SAVE_INT("vehicleState",g_show_vehicle_state);
    CFG_SAVE_INT("localViewAngles",g_show_local_view_angles);
    CFG_SAVE_INT("showDead",g_show_dead);
    CFG_SAVE_INT("HideTeammates",g_esp_hide_teammates);
    CFG_SAVE_INT("showClan",g_show_clan);
    CFG_SAVE_INT("showRoleCop",g_show_role_cop);
    CFG_SAVE_INT("showRoleRobber",g_show_role_robber);
    CFG_SAVE_INT("showRoleCitizen",g_show_role_citizen);
    CFG_SAVE_INT("showRoleSettler",g_show_role_settler);
    CFG_SAVE_INT("showRolePrisoner",g_show_role_prisoner);
    CFG_SAVE_INT("showRoleClanMember",g_show_role_clan_member);
    CFG_SAVE_INT("showRoleHubber",g_show_role_hubber);
    CFG_SAVE_INT("showRoleUnknown",g_show_role_unknown);
    CFG_SAVE_FLOAT("boxThickness",g_box_thickness);
    CFG_SAVE_FLOAT("skeletonThickness",g_skeleton_thickness);
    CFG_SAVE_FLOAT("FallbackHeight",g_fallback_height);
    CFG_SAVE_FLOAT("offscreenRange",g_offscreen_range);
    CFG_SAVE_INT("boxFill",g_box_fill);
    CFG_SAVE_INT("espGlow",g_glow);
    CFG_SAVE_FLOAT("glowRadius",g_glow_radius);
    CFG_SAVE_FLOAT("glowOpacity",g_glow_opacity);
    CFG_SAVE_FLOAT("glowColorR",g_glow_color_v.x);
    CFG_SAVE_FLOAT("glowColorG",g_glow_color_v.y);
    CFG_SAVE_FLOAT("glowColorB",g_glow_color_v.z);
    CFG_SAVE_INT("RadarEnabled",g_radar_enabled);
    CFG_SAVE_INT("RadarRotate",g_radar_rotate);
    CFG_SAVE_FLOAT("RadarSize",g_radar_size);
    CFG_SAVE_FLOAT("RadarRange",g_radar_range);
    CFG_SAVE_FLOAT("RadarOpacity",g_radar_opacity);
    CFG_SAVE_FLOAT("RadarDotSize",g_radar_dot_size);
    CFG_SAVE_FLOAT("RadarX",g_radar_x);
    CFG_SAVE_FLOAT("RadarY",g_radar_y);
    CFG_SAVE_INT("IndividualEspColors",g_individual_esp_colors);
    CFG_SAVE_INT("EspFont",g_esp_font_index);
    CFG_SAVE_FLOAT("EspFontSize",g_esp_font_size);
    CFG_SAVE_INT("NamePosition",g_esp_label_position[LABEL_NAME]);
    CFG_SAVE_INT("WeaponPosition",g_esp_label_position[LABEL_WEAPON]);
    CFG_SAVE_INT("DistancePosition",g_esp_label_position[LABEL_DISTANCE]);
    CFG_SAVE_COLOR("EspBoxColor",g_esp_feature_colors[ESP_COLOR_BOX]);
    CFG_SAVE_COLOR("EspSkeletonColor",g_esp_feature_colors[ESP_COLOR_SKELETON]);
    CFG_SAVE_COLOR("EspNameColor",g_esp_feature_colors[ESP_COLOR_NAME]);
    CFG_SAVE_COLOR("EspWeaponColor",g_esp_feature_colors[ESP_COLOR_WEAPON]);
    CFG_SAVE_COLOR("EspDistanceColor",g_esp_feature_colors[ESP_COLOR_DISTANCE]);
    CFG_SAVE_COLOR("EspDownedColor",g_esp_feature_colors[ESP_COLOR_DOWNED]);
    CFG_SAVE_INT("BoxStyle",g_box_style);
    CFG_SAVE_INT("colorByRole",g_role_colors);
    CFG_SAVE_INT("showRole",g_role_labels);
    CFG_SAVE_COLOR("CopColor",g_cop_color); CFG_SAVE_COLOR("RobberColor",g_robber_color);
    CFG_SAVE_COLOR("CitizenColor",g_citizen_color);
    CFG_SAVE_INT("LocateLoot",g_show_loot_markers);
    for(int i=0;i<10;i++) {
        wchar_t key[32];
        swprintf_s(key,_countof(key),L"Study2World%d",i);
        if(!config_write_int(key,g_study2_world_layers[i]?1:0)) ok=false;
    }
    CFG_SAVE_FLOAT("worldRange",g_world_range_m);
    CFG_SAVE_INT("showLabels",g_world_show_labels);
    CFG_SAVE_INT("worldDistances",g_world_show_distance);
    CFG_SAVE_INT("worldCoverage",g_world_coverage);
    CFG_SAVE_INT("markerStyle",g_world_marker_style);
    CFG_SAVE_FLOAT("markerSize",g_world_marker_size);
    CFG_SAVE_FLOAT("markerThickness",g_world_marker_thickness);
    for(int i=0;i<ESP_LOOT_CATEGORY_COUNT;i++) {
        char key[32];
        _snprintf_s(key,sizeof(key),_TRUNCATE,"LootCategory%d",i);
        wchar_t wkey[32]; MultiByteToWideChar(CP_ACP,0,key,-1,wkey,(int)_countof(wkey));
        if(!config_write_int(wkey,g_ground_item_category[i]?1:0)) ok=false;
        _snprintf_s(key,sizeof(key),_TRUNCATE,"LootColor%d",i);
        MultiByteToWideChar(CP_ACP,0,key,-1,wkey,(int)_countof(wkey));
        if(!config_write_color(wkey,g_ground_item_colors[i])) ok=false;
    }
    CFG_SAVE_INT("RecoilEnabled",g_recoil_enabled);
    CFG_SAVE_FLOAT("strength",g_recoil_strength);
    CFG_SAVE_FLOAT("gain",g_recoil_gain);
    CFG_SAVE_INT("yawSign",g_recoil_yaw_sign);
    CFG_SAVE_INT("pitchSign",g_recoil_pitch_sign);



    CFG_SAVE_INT("ShowContainerContent",g_show_container_content);
    CFG_SAVE_COLOR("LootColor",g_loot_marker_color);
    CFG_SAVE_INT("ShowEpic",g_show_epic);
    CFG_SAVE_INT("ShowLegendary",g_show_legendary);
    CFG_SAVE_INT("ShowCommon",g_show_common);
    CFG_SAVE_INT("ShowUncommon",g_show_uncommon);
    CFG_SAVE_INT("ShowRare",g_show_rare);
    CFG_SAVE_INT("ShowExotic",g_show_exotic);
    CFG_SAVE_INT("ShowUnknownLoot",g_show_unknown_loot);
    CFG_SAVE_COLOR("CommonLootColor",g_loot_rarity_colors[1]);
    CFG_SAVE_COLOR("UncommonLootColor",g_loot_rarity_colors[2]);
    CFG_SAVE_COLOR("RareLootColor",g_loot_rarity_colors[3]);
    CFG_SAVE_COLOR("EpicLootColor",g_loot_rarity_colors[4]);
    CFG_SAVE_COLOR("LegendaryLootColor",g_loot_rarity_colors[5]);
    CFG_SAVE_COLOR("ExoticLootColor",g_loot_rarity_colors[6]);
    CFG_SAVE_INT("ExcludeCapture",g_exclude_capture);
    CFG_SAVE_INT("ShowSettlers",g_show_settlers);
    CFG_SAVE_INT("ShowInVehicle",g_show_in_vehicle);
    CFG_SAVE_INT("ShowDowned",g_show_downed);
    CFG_SAVE_INT("SkeletonMode",g_skeleton_mode);
    CFG_SAVE_FLOAT("maxDistance",g_esp_render_distance);
    CFG_SAVE_FLOAT("skeletonDistance",g_bone_detail_distance);
#undef CFG_SAVE_INT
#undef CFG_SAVE_FLOAT
#undef CFG_SAVE_COLOR
    strcpy_s(g_config_status,ok?"saved":"save failed");
    return ok;
}

bool load_config() {
    if(!g_config_path[0]) { strcpy_s(g_config_status,"config path unavailable"); return false; }
    const bool exists=GetFileAttributesW(g_config_path)!=INVALID_FILE_ATTRIBUTES;
#define CFG_LOAD_BOOL(key,value) value=config_read_int(L##key,(value)?1:0,0,1)!=0
    g_language=config_read_int(L"Language",g_language,0,1);
    /* Restore the pre-metadata-fix camera path (Legacy). Ignore a persisted
       Native selection so an older user config cannot reintroduce its lag. */
    g_camera_mode=CAM_MODE_LEGACY;
    g_cam_extrap=0;
    aimbot2::LoadSettings(g_config_path,g_aim2_settings);
    g_actor_range_cap_units=config_read_int(L"ActorRangeCapUnits",
        g_actor_range_cap_units,100,5000);
    CFG_LOAD_BOOL("Boxes",g_boxes); CFG_LOAD_BOOL("showSkeleton",g_skeleton);
    CFG_LOAD_BOOL("enabled",g_esp_enabled);
    CFG_LOAD_BOOL("showName",g_names); CFG_LOAD_BOOL("showDistance",g_distance);
    CFG_LOAD_BOOL("showHeldItem",g_weapons);
    CFG_LOAD_BOOL("showWeaponIcon",g_weapon_icons);
    g_weapon_icon_size=(float)config_read_int(L"weaponIconSize",
        (int)(g_weapon_icon_size+0.5f),8,32); CFG_LOAD_BOOL("showLocal",g_show_local);
    CFG_LOAD_BOOL("showHealthBar",g_show_health_bar);
    CFG_LOAD_BOOL("showArmorBar",g_show_armor_bar);
    CFG_LOAD_BOOL("showHeadDot",g_show_head_dot);
    CFG_LOAD_BOOL("poseFallback",g_pose_fallback);
    CFG_LOAD_BOOL("adaptiveBoxes",g_adaptive_boxes);
    CFG_LOAD_BOOL("showOffscreen",g_show_offscreen);
    CFG_LOAD_BOOL("showStates",g_show_states);
    CFG_LOAD_BOOL("showStatus",g_show_states);
    CFG_LOAD_BOOL("ShowDiagnosticHud",g_show_diagnostic_hud);
    CFG_LOAD_BOOL("vehicleState",g_show_vehicle_state);
    CFG_LOAD_BOOL("localViewAngles",g_show_local_view_angles);
    CFG_LOAD_BOOL("showDead",g_show_dead);
    CFG_LOAD_BOOL("HideTeammates",g_esp_hide_teammates);
    CFG_LOAD_BOOL("showClan",g_show_clan);
    CFG_LOAD_BOOL("showRoleCop",g_show_role_cop);
    CFG_LOAD_BOOL("showRoleRobber",g_show_role_robber);
    CFG_LOAD_BOOL("showRoleCitizen",g_show_role_citizen);
    CFG_LOAD_BOOL("showRoleSettler",g_show_role_settler);
    CFG_LOAD_BOOL("showRolePrisoner",g_show_role_prisoner);
    CFG_LOAD_BOOL("showRoleClanMember",g_show_role_clan_member);
    CFG_LOAD_BOOL("showRoleHubber",g_show_role_hubber);
    CFG_LOAD_BOOL("showRoleUnknown",g_show_role_unknown);
    g_box_thickness=config_read_float(L"boxThickness",g_box_thickness,0.5f,5.0f);
    g_skeleton_thickness=config_read_float(L"skeletonThickness",g_skeleton_thickness,0.5f,5.0f);
    g_fallback_height=config_read_float(L"FallbackHeight",g_fallback_height,0.8f,2.4f);
    g_offscreen_range=config_read_float(L"offscreenRange",g_offscreen_range,25.0f,1500.0f);
    CFG_LOAD_BOOL("boxFill",g_box_fill);
    CFG_LOAD_BOOL("espGlow",g_glow);
    g_glow_radius=config_read_float(L"glowRadius",g_glow_radius,1.0f,20.0f);
    g_glow_opacity=config_read_float(L"glowOpacity",g_glow_opacity,0.05f,1.0f);
    g_glow_color_v.x=config_read_float(L"glowColorR",g_glow_color_v.x,0.0f,1.0f);
    g_glow_color_v.y=config_read_float(L"glowColorG",g_glow_color_v.y,0.0f,1.0f);
    g_glow_color_v.z=config_read_float(L"glowColorB",g_glow_color_v.z,0.0f,1.0f);
    CFG_LOAD_BOOL("RadarEnabled",g_radar_enabled);
    CFG_LOAD_BOOL("RadarRotate",g_radar_rotate);
    g_radar_size=config_read_float(L"RadarSize",g_radar_size,100.0f,300.0f);
    g_radar_range=config_read_float(L"RadarRange",g_radar_range,25.0f,1000.0f);
    g_radar_opacity=config_read_float(L"RadarOpacity",g_radar_opacity,0.1f,1.0f);
    g_radar_dot_size=config_read_float(L"RadarDotSize",g_radar_dot_size,1.0f,8.0f);
    g_radar_x=config_read_float(L"RadarX",g_radar_x,0.0f,3000.0f);
    g_radar_y=config_read_float(L"RadarY",g_radar_y,0.0f,2000.0f);
    CFG_LOAD_BOOL("IndividualEspColors",g_individual_esp_colors);
    g_esp_font_index=config_read_int(L"EspFont",g_esp_font_index,0,6);
    g_esp_font_size=config_read_float(L"EspFontSize",g_esp_font_size,
        16.0f,24.0f);
    select_esp_font();
    g_esp_label_position[LABEL_NAME]=config_read_int(L"NamePosition",
        g_esp_label_position[LABEL_NAME],0,3);
    g_esp_label_position[LABEL_WEAPON]=config_read_int(L"WeaponPosition",
        g_esp_label_position[LABEL_WEAPON],0,3);
    g_esp_label_position[LABEL_DISTANCE]=config_read_int(L"DistancePosition",
        g_esp_label_position[LABEL_DISTANCE],0,3);
    config_read_color(L"EspBoxColor",g_esp_feature_colors[ESP_COLOR_BOX]);
    config_read_color(L"EspSkeletonColor",g_esp_feature_colors[ESP_COLOR_SKELETON]);
    config_read_color(L"EspNameColor",g_esp_feature_colors[ESP_COLOR_NAME]);
    config_read_color(L"EspWeaponColor",g_esp_feature_colors[ESP_COLOR_WEAPON]);
    config_read_color(L"EspDistanceColor",g_esp_feature_colors[ESP_COLOR_DISTANCE]);
    config_read_color(L"EspDownedColor",g_esp_feature_colors[ESP_COLOR_DOWNED]);
    g_box_style=config_read_int(L"BoxStyle",g_box_style,0,3);
    CFG_LOAD_BOOL("colorByRole",g_role_colors);
    CFG_LOAD_BOOL("showRole",g_role_labels);
    config_read_color(L"CopColor",g_cop_color); config_read_color(L"RobberColor",g_robber_color);
    config_read_color(L"CitizenColor",g_citizen_color);
    CFG_LOAD_BOOL("LocateLoot",g_show_loot_markers);
    for(int i=0;i<10;i++) {
        wchar_t key[32];
        swprintf_s(key,_countof(key),L"Study2World%d",i);
        g_study2_world_layers[i]=config_read_int(key,1,0,1)!=0;
    }
    g_world_range_m=config_read_float(L"worldRange",
        config_read_float(L"LootDistance",g_world_range_m,25.0f,2000.0f),
        25.0f,2000.0f);
    CFG_LOAD_BOOL("showLabels",g_world_show_labels);
    CFG_LOAD_BOOL("worldDistances",g_world_show_distance);
    CFG_LOAD_BOOL("worldCoverage",g_world_coverage);
    g_world_marker_style=config_read_int(L"markerStyle",g_world_marker_style,0,2);
    g_world_marker_size=config_read_float(L"markerSize",g_world_marker_size,2.0f,16.0f);
    g_world_marker_thickness=config_read_float(L"markerThickness",
        g_world_marker_thickness,0.5f,5.0f);
    for(int i=0;i<ESP_LOOT_CATEGORY_COUNT;i++) {
        wchar_t key[32];
        swprintf_s(key,_countof(key),L"LootCategory%d",i);
        g_ground_item_category[i]=config_read_int(key,0,0,1)!=0;
        swprintf_s(key,_countof(key),L"LootColor%d",i);
        config_read_color(key,g_ground_item_colors[i]);
    }
    CFG_LOAD_BOOL("RecoilEnabled",g_recoil_enabled);
    g_recoil_strength=config_read_float(L"strength",g_recoil_strength,0.0f,100.0f);
    g_recoil_gain=config_read_float(L"gain",g_recoil_gain,0.0f,300.0f);
    g_recoil_yaw_sign=config_read_int(L"yawSign",g_recoil_yaw_sign,-1,1);
    g_recoil_pitch_sign=config_read_int(L"pitchSign",g_recoil_pitch_sign,-1,1);



    CFG_LOAD_BOOL("ShowContainerContent",g_show_container_content);
    config_read_color(L"LootColor",g_loot_marker_color);
    CFG_LOAD_BOOL("ShowCommon",g_show_common);
    CFG_LOAD_BOOL("ShowUncommon",g_show_uncommon);
    CFG_LOAD_BOOL("ShowRare",g_show_rare);
    CFG_LOAD_BOOL("ShowExotic",g_show_exotic);
    g_show_unknown_loot=false;
    CFG_LOAD_BOOL("ShowEpic",g_show_epic);
    CFG_LOAD_BOOL("ShowLegendary",g_show_legendary);
    config_read_color(L"CommonLootColor",g_loot_rarity_colors[1]);
    config_read_color(L"UncommonLootColor",g_loot_rarity_colors[2]);
    config_read_color(L"RareLootColor",g_loot_rarity_colors[3]);
    config_read_color(L"EpicLootColor",g_loot_rarity_colors[4]);
    config_read_color(L"LegendaryLootColor",g_loot_rarity_colors[5]);
    config_read_color(L"ExoticLootColor",g_loot_rarity_colors[6]);
    CFG_LOAD_BOOL("ExcludeCapture",g_exclude_capture);
    CFG_LOAD_BOOL("ShowSettlers",g_show_settlers);
    CFG_LOAD_BOOL("ShowInVehicle",g_show_in_vehicle);
    CFG_LOAD_BOOL("ShowDowned",g_show_downed);
    g_skeleton_mode=config_read_int(L"SkeletonMode",g_skeleton_mode,0,4);
    g_skeleton=(g_skeleton_mode!=SKEL_OFF&&g_skeleton_mode!=SKEL_BOX_ONLY);
    g_esp_render_distance=config_read_float(L"maxDistance",g_esp_render_distance,50.0f,1500.0f);
    g_bone_detail_distance=config_read_float(L"skeletonDistance",
        config_read_float(L"BoneDetailDistance",g_bone_detail_distance,0.0f,500.0f),
        0.0f,500.0f);
    g_discord_fb_enabled=true;
#undef CFG_LOAD_BOOL
    strcpy_s(g_config_status,exists?"loaded":"defaults active; no saved file");
    return exists;
}

template<class T> void release(T *&p) { if (p) { p->Release(); p = nullptr; } }

float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
float norm(Vec3 a) { return sqrtf(dot(a, a)); }
Vec3 add(Vec3 a, Vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
Vec3 scale(Vec3 a, float s) { return {a.x*s, a.y*s, a.z*s}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }

bool finite_vec(Vec3 v) {
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static bool pose_timestamp_fresh(uint64_t timestamp,uint64_t now,
    uint64_t maximum_age_ms)
{
    return timestamp&&now>=timestamp&&now-timestamp<=maximum_age_ms;
}

/* A pose record is one complete sample of one character. The writer may
   legitimately take 60-106 ms between pose passes under load, while its own
   reuse validity ends at 96 ms. Accept the full writer window plus reader
   scheduling slack; never blend a record older than this with a newer root. */
static const uint64_t kPoseSnapshotWindowMs = 128;

static bool pose_record_rig_coherent(const LivePoseRecord &record)
{
    const PoseRig &rig=record.rig;
    if(!record.valid||!record.rig_identity||rig.fallback||
        rig.count<2||rig.count>study2::kJointCount) return false;
    const uint32_t allowed=(1u<<(uint32_t)rig.count)-1u;
    if(!rig.valid_mask||(rig.valid_mask&~allowed)) return false;
    uint32_t valid_count=0;
    for(uint32_t joint=0;joint<rig.count;joint++) {
        if(!(rig.valid_mask&(1u<<joint))) continue;
        const Vec3 point=rig.position[joint];
        if(!finite_vec(point)||fabsf(point.x)>100000.0f||
            fabsf(point.y)>100000.0f||fabsf(point.z)>100000.0f)
            return false;
        const uint8_t parent=rig.parent[joint];
        if(parent!=0xFF&&(parent>=rig.count||parent==joint)) return false;
        valid_count++;
    }
    if(valid_count<2) return false;
    for(uint32_t joint=0;joint<rig.count;joint++) {
        if(!(rig.valid_mask&(1u<<joint))) continue;
        uint8_t seen[study2::kJointCount]={0};
        uint32_t current=joint;
        for(uint32_t depth=0;depth<rig.count;depth++) {
            if(current>=rig.count||seen[current]) return false;
            seen[current]=1;
            const uint8_t parent=rig.parent[current];
            if(parent==0xFF) break;
            current=parent;
            if(depth+1==rig.count) return false;
        }
    }
    return true;
}

int64_t camera_now_us() {
    LARGE_INTEGER qpc{};
    if(g_qpc_frequency<=0||!QueryPerformanceCounter(&qpc)||qpc.QuadPart<0)
        return 0;
    const int64_t whole=qpc.QuadPart/g_qpc_frequency;
    const int64_t remainder=qpc.QuadPart%g_qpc_frequency;
    if(whole>INT64_MAX/1000000LL) return 0;
    return whole*1000000LL+remainder*1000000LL/g_qpc_frequency;
}

Vec3 rotate_camera_vector(Vec3 value,float qx,float qy,float qz,float qw) {
    const Vec3 axis={qx,qy,qz};
    const Vec3 cross1={axis.y*value.z-axis.z*value.y,
        axis.z*value.x-axis.x*value.z,axis.x*value.y-axis.y*value.x};
    const Vec3 cross2={axis.y*cross1.z-axis.z*cross1.y,
        axis.z*cross1.x-axis.x*cross1.z,axis.x*cross1.y-axis.y*cross1.x};
    return {value.x+2.0f*(qw*cross1.x+cross2.x),
        value.y+2.0f*(qw*cross1.y+cross2.y),
        value.z+2.0f*(qw*cross1.z+cross2.z)};
}

CameraQuat multiply_camera_quat(CameraQuat a,CameraQuat b) {
    return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,
        a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
        a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,
        a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}

bool normalize_camera_quat(CameraQuat &q) {
    const float length=sqrtf(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
    if(!isfinite(length)||length<0.5f||length>1.5f) return false;
    q.x/=length; q.y/=length; q.z/=length; q.w/=length;
    return true;
}

void camera_motion_fallback(int reason) {
    if(g_cam_motion_fallback_reason==reason) return;
    g_cam_motion_fallback_reason=reason;
    const char *text=reason==1?"invalid_motion_sample":
        reason==2?"qpc_clock_unavailable":
        reason==3?"camera_timestamp_unavailable":"unknown";
    log_line("[CAM:MOTION] overlay fallback reason=%s; legacy ActorStateTable camera remains active.",text);
}

void prepare_draw_camera() {
    g_draw_camera={};
    if(g_study2_camera.valid&&g_camera_snapshot.valid) {
        g_draw_camera.pos=g_camera_snapshot.position;
        g_draw_camera.forward=g_camera_snapshot.forward;
        g_draw_camera.right=g_camera_snapshot.right;
        g_draw_camera.up=g_camera_snapshot.up;
        g_draw_camera.fov=g_camera_snapshot.fov_y;
        g_draw_camera.valid=finite_vec(g_draw_camera.pos)&&
            finite_vec(g_draw_camera.forward)&&finite_vec(g_draw_camera.right)&&
            finite_vec(g_draw_camera.up)&&isfinite(g_draw_camera.fov)&&
            g_draw_camera.fov>20.0f&&g_draw_camera.fov<120.0f;
        return;
    }
    if(!g_have_actor_state) return;
    const ActorStateTable &s=g_actor_state;
    g_draw_camera.pos=s.cam_pos;
    g_draw_camera.forward=s.cam_fwd;
    g_draw_camera.right=s.cam_right;
    g_draw_camera.up=s.cam_up;
    g_draw_camera.fov=s.fov_y;
    if(!isfinite(g_draw_camera.fov)||g_draw_camera.fov<=20.0f||
        g_draw_camera.fov>=120.0f) return;
    g_draw_camera.valid=finite_vec(g_draw_camera.pos)&&
        finite_vec(g_draw_camera.forward)&&finite_vec(g_draw_camera.right)&&
        finite_vec(g_draw_camera.up);
    if(!g_draw_camera.valid) return;
    if(g_camera_mode==CAM_MODE_NATIVE&&s.cam_orientation_source) {
        CameraQuat native_orientation={s.cam_quat[0],s.cam_quat[1],
            s.cam_quat[2],s.cam_quat[3]};
        if(normalize_camera_quat(native_orientation)) {
            Vec3 forward=rotate_camera_vector({0,0,-1},
                native_orientation.x,native_orientation.y,
                native_orientation.z,native_orientation.w);
            Vec3 right=rotate_camera_vector({-1,0,0},
                native_orientation.x,native_orientation.y,
                native_orientation.z,native_orientation.w);
            Vec3 up=rotate_camera_vector({0,1,0},
                native_orientation.x,native_orientation.y,
                native_orientation.z,native_orientation.w);
            if(s.fov_source==1&&isfinite(g_brain_dutch)&&
                fabsf(g_brain_dutch)<=360.0f&&g_brain_dutch!=0.0f) {
                const float angle=g_brain_dutch*0.0174532925f;
                const float ca=cosf(angle),sa=sinf(angle);
                const Vec3 old_up=up,old_right=right;
                up=add(scale(old_up,ca),scale(old_right,sa));
                right=add(scale(old_right,ca),scale(old_up,-sa));
            }
            if(finite_vec(forward)&&finite_vec(right)&&finite_vec(up)&&
                norm(forward)>0.5f&&norm(right)>0.5f&&norm(up)>0.5f&&
                dot(forward,s.cam_fwd)>0.80f&&
                dot(right,s.cam_right)>0.80f&&dot(up,s.cam_up)>0.80f) {
                g_draw_camera.forward=forward;
                g_draw_camera.right=right;
                g_draw_camera.up=up;
            }
        }
    }
    if(g_cam_extrap==0) return;
    const uint32_t entity_count=std::min(g_actor_state.entity_count,
        ESP_ACTOR_CAPACITY);
    bool local_state_known=false;
    for(uint32_t i=0;i<entity_count;i++) {
        if(!g_actor_state.e[i].is_local) continue;
        /* 1 is confirmed on foot; 2 is in a vehicle; 0 is unknown. Never
           project from an extrapolated camera unless on-foot was validated. */
        if(g_copy.in_vehicle[i]!=1) return;
        local_state_known=true;
        break;
    }
    if(!local_state_known) return;
    if(!finite_vec(s.cam_vel)||!isfinite(s.cam_angvel[0])||
        !isfinite(s.cam_angvel[1])||!isfinite(s.cam_angvel[2])) {
        camera_motion_fallback(1);
        return;
    }
    const float qnorm=s.cam_quat[0]*s.cam_quat[0]+
        s.cam_quat[1]*s.cam_quat[1]+s.cam_quat[2]*s.cam_quat[2]+
        s.cam_quat[3]*s.cam_quat[3];
    const float linear_speed=norm(s.cam_vel);
    const Vec3 angular={s.cam_angvel[0],s.cam_angvel[1],s.cam_angvel[2]};
    const float angular_speed=norm(angular);
    if(!isfinite(qnorm)||qnorm<0.9f||qnorm>1.1f||
        !isfinite(linear_speed)||linear_speed>4000.5f||
        !isfinite(angular_speed)||angular_speed>20.05f) {
        camera_motion_fallback(1);
        return;
    }
    if(s.cam_tick_us<=0) {
        camera_motion_fallback(3);
        return;
    }
    const int64_t now=camera_now_us();
    if(!now) {
        camera_motion_fallback(2);
        return;
    }
    float dt=(float)(now-s.cam_tick_us)*1.0e-6f;
    if(!isfinite(dt)) {
        camera_motion_fallback(1);
        return;
    }
    if(dt<0.0f) dt=0.0f;
    if(dt>0.025f) dt=0.025f;
    dt*=static_cast<float>(g_cam_extrap);
    if(dt>0.050f) dt=0.050f;
    if(dt<=0.0f) return;
    g_draw_camera.pos=add(s.cam_pos,scale(s.cam_vel,dt));
    if(angular_speed>1.0e-7f) {
        /* The writer samples at about 60 Hz. Do not project the orientation
           farther than one validated sample interval when a turn accelerates. */
        const float angular_dt=std::min(dt,1.0f/90.0f);
        const float angle=angular_speed*angular_dt;
        const float half=angle*0.5f;
        const float sin_half=sinf(half)/angular_speed;
        CameraQuat current={s.cam_quat[0],s.cam_quat[1],
            s.cam_quat[2],s.cam_quat[3]};
        CameraQuat delta={s.cam_angvel[0]*sin_half,
            s.cam_angvel[1]*sin_half,s.cam_angvel[2]*sin_half,cosf(half)};
        CameraQuat future=multiply_camera_quat(delta,current);
        if(!normalize_camera_quat(future)) {
            camera_motion_fallback(1);
            g_draw_camera.pos=s.cam_pos;
            g_draw_camera.forward=s.cam_fwd;
            g_draw_camera.right=s.cam_right;
            g_draw_camera.up=s.cam_up;
            return;
        }
        g_draw_camera.forward=rotate_camera_vector({0,0,1},
            future.x,future.y,future.z,future.w);
        g_draw_camera.right=rotate_camera_vector({1,0,0},
            future.x,future.y,future.z,future.w);
        g_draw_camera.up=rotate_camera_vector({0,1,0},
            future.x,future.y,future.z,future.w);
    }
    if(s.fov_source==1&&isfinite(g_brain_dutch)&&
        fabsf(g_brain_dutch)<=360.0f&&g_brain_dutch!=0.0f) {
        const float angle=g_brain_dutch*0.0174532925f;
        const float ca=cosf(angle),sa=sinf(angle);
        const Vec3 old_up=g_draw_camera.up,old_right=g_draw_camera.right;
        g_draw_camera.up=add(scale(old_up,ca),scale(old_right,sa));
        g_draw_camera.right=add(scale(old_right,ca),scale(old_up,-sa));
    }
    if(!finite_vec(g_draw_camera.pos)||
        !finite_vec(g_draw_camera.forward)||
        !finite_vec(g_draw_camera.right)||!finite_vec(g_draw_camera.up)) {
        camera_motion_fallback(1);
        g_draw_camera.pos=s.cam_pos;
        g_draw_camera.forward=s.cam_fwd;
        g_draw_camera.right=s.cam_right;
        g_draw_camera.up=s.cam_up;
        return;
    }
    g_draw_camera.extrap_ms=dt*1000.0f;
    g_draw_camera.extrapolated=(linear_speed>0.0f||angular_speed>0.0f);
    g_cam_motion_fallback_reason=0;
}

void log_camera_motion_sample(uint64_t now_ms) {
    static uint64_t last_log_ms;
    if(!g_have_actor_state||
        (last_log_ms&&now_ms-last_log_ms<1000)) return;
    log_line("[CAM:MOTION] ActorStateTable tick_us=%lld cam_extrap=%d draw_dt_ms=%.3f applied=%d pos=(%.2f,%.2f,%.2f) vel=(%.2f,%.2f,%.2f) angvel=(%.3f,%.3f,%.3f).",
        (long long)g_actor_state.cam_tick_us,g_cam_extrap,
        g_draw_camera.extrap_ms,g_draw_camera.extrapolated?1:0,
        g_actor_state.cam_pos.x,g_actor_state.cam_pos.y,g_actor_state.cam_pos.z,
        g_actor_state.cam_vel.x,g_actor_state.cam_vel.y,g_actor_state.cam_vel.z,
        g_actor_state.cam_angvel[0],g_actor_state.cam_angvel[1],
        g_actor_state.cam_angvel[2]);
    last_log_ms=now_ms;
}

bool read_actor_state() {
    if (!g_live_state_ptr) return false;
    static OverlayCache candidate_meta;
    static ActorStateBuffer candidate_buffer;
    InterlockedExchange((volatile LONG *)&g_live_state_ptr->actor_range_cap_units,
        std::max(50,std::min(5000,g_actor_range_cap_units)));
    for (int attempt = 0; attempt < 8; ++attempt) {
        const volatile LONG64 *seq_ptr =
            reinterpret_cast<const volatile LONG64 *>(&g_live_state_ptr->actor_sequence);
        LONG64 first = InterlockedCompareExchange64(
            const_cast<volatile LONG64 *>(seq_ptr),0,0);
        if (first & 1) continue;
        if (first == g_last_actor_sequence) return false;
        const LONG selected_buffer=InterlockedCompareExchange(
            (volatile LONG *)&g_live_state_ptr->actor_active_buffer,0,0)&1;
        InterlockedIncrement((volatile LONG *)&g_live_state_ptr->actor_readers[
            selected_buffer]);
        MemoryBarrier();
        LONG64 pinned_sequence=InterlockedCompareExchange64(
            const_cast<volatile LONG64 *>(seq_ptr),0,0);
        LONG pinned_buffer=InterlockedCompareExchange(
            (volatile LONG *)&g_live_state_ptr->actor_active_buffer,0,0)&1;
        if(pinned_sequence!=first||(pinned_sequence&1)||
            pinned_buffer!=selected_buffer) {
            InterlockedDecrement((volatile LONG *)&
                g_live_state_ptr->actor_readers[selected_buffer]);
            continue;
        }
        memcpy(&candidate_buffer,
            &g_live_state_ptr->actor_buffers[selected_buffer],
            sizeof(candidate_buffer));
        const ActorStateTable &candidate_actors=candidate_buffer.actors;
        const LONG64 candidate_qpc =
            *reinterpret_cast<const volatile LONG64 *>(&g_live_state_ptr->actor_qpc);
        const uint64_t candidate_camera_addr = g_live_state_ptr->camera_addr;
        const uint64_t candidate_camera_klass = g_live_state_ptr->camera_klass;
        const uint64_t candidate_updater_addr = g_live_state_ptr->aim_updater_addr;
        const uint64_t candidate_brain_addr = g_live_state_ptr->brain_addr;
        const bool candidate_fov_stable = g_live_state_ptr->fov_stable != 0;
        const float candidate_brain_dutch = g_live_state_ptr->brain_dutch;
        const float candidate_brain_fov = g_live_state_ptr->brain_fov;
        float candidate_brain_raw[4];
        memcpy(candidate_brain_raw, g_live_state_ptr->brain_raw_orientation,
            sizeof(candidate_brain_raw));
        memcpy(candidate_meta.health,candidate_buffer.health,
            sizeof(candidate_meta.health));
        memcpy(candidate_meta.armor,candidate_buffer.armor,
            sizeof(candidate_meta.armor));
        memcpy(candidate_meta.inventory_value,candidate_buffer.inventory_value,
            sizeof(candidate_meta.inventory_value));
        memcpy(candidate_meta.inventory_value_state,
            candidate_buffer.inventory_value_state,
            sizeof(candidate_meta.inventory_value_state));
        memcpy(candidate_meta.visibility,candidate_buffer.visibility,
            sizeof(candidate_meta.visibility));
        memcpy(candidate_meta.downed,candidate_buffer.downed,
            sizeof(candidate_meta.downed));
        memcpy(candidate_meta.overlay_visibility,candidate_buffer.overlay_visibility,
            sizeof(candidate_meta.overlay_visibility));
        memcpy(candidate_meta.nickname,candidate_buffer.nickname,
            sizeof(candidate_meta.nickname));
        memcpy(candidate_meta.weapon,candidate_buffer.weapon,
            sizeof(candidate_meta.weapon));
        memcpy(candidate_meta.role,candidate_buffer.role,
            sizeof(candidate_meta.role));
        memcpy(candidate_meta.role_value,candidate_buffer.role_value,
            sizeof(candidate_meta.role_value));
        memcpy(candidate_meta.role_value_valid,
            candidate_buffer.role_value_valid,
            sizeof(candidate_meta.role_value_valid));
        memcpy(candidate_meta.in_vehicle,candidate_buffer.in_vehicle,
            sizeof(candidate_meta.in_vehicle));
        memcpy(candidate_meta.vehicle_position,candidate_buffer.vehicle_position,
            sizeof(candidate_meta.vehicle_position));
        memcpy(candidate_meta.vehicle_position_valid,
            candidate_buffer.vehicle_position_valid,
            sizeof(candidate_meta.vehicle_position_valid));
        memcpy(candidate_meta.same_party,candidate_buffer.same_party,
            sizeof(candidate_meta.same_party));
        candidate_meta.party_data_ready=candidate_buffer.party_data_ready;
        candidate_meta.local_role=candidate_buffer.local_role;
        memcpy(candidate_meta.vehicle_entity_id,candidate_buffer.vehicle_entity_id,
            sizeof(candidate_meta.vehicle_entity_id));
        candidate_meta.local_vehicle_entity_id=candidate_buffer.local_vehicle_entity_id;
        memcpy(candidate_meta.entity_kind,candidate_buffer.entity_kind,
            sizeof(candidate_meta.entity_kind));
        candidate_meta.rare_item_count=g_live_state_ptr->rare_item_count;
        if(candidate_meta.rare_item_count>ESP_RARE_ITEM_CAPACITY)
            candidate_meta.rare_item_count=ESP_RARE_ITEM_CAPACITY;
        memcpy(candidate_meta.rare_items,g_live_state_ptr->rare_items,
            sizeof(candidate_meta.rare_items));
        candidate_meta.loot_marker_count=g_live_state_ptr->loot_marker_count;
        if(candidate_meta.loot_marker_count>ESP_LOOT_MARKER_CAPACITY)
            candidate_meta.loot_marker_count=ESP_LOOT_MARKER_CAPACITY;
        memcpy(candidate_meta.loot_markers,g_live_state_ptr->loot_markers,
            sizeof(candidate_meta.loot_markers));
        memcpy(candidate_meta.study2_world_stats,
            g_live_state_ptr->study2_world_stats,
            sizeof(candidate_meta.study2_world_stats));
        const char *invalid_reason = nullptr;
        if (candidate_actors.magic != ESP_STATE_MAGIC)
            invalid_reason = "actor_state_magic_mismatch";
        else if (candidate_actors.version != ESP_STATE_VERSION)
            invalid_reason = "actor_state_version_mismatch";
        else if (candidate_actors.entity_count > ESP_ACTOR_CAPACITY)
            invalid_reason = "entity_count_out_of_range";
        else if (!candidate_qpc)
            invalid_reason = "actor_state_qpc_zero";
        MemoryBarrier();
        LONG64 second=InterlockedCompareExchange64(
            const_cast<volatile LONG64 *>(seq_ptr),0,0);
        LONG selected_after=InterlockedCompareExchange(
            (volatile LONG *)&g_live_state_ptr->actor_active_buffer,0,0)&1;
        InterlockedDecrement((volatile LONG *)&
            g_live_state_ptr->actor_readers[selected_buffer]);
        if(first!=second||(second&1)||selected_after!=selected_buffer)
            continue;
        if (invalid_reason) {
            /* Keep the last valid frame and its timestamp; normal age gating
               stops stale drawing until the writer publishes a new frame. */
            g_last_actor_sequence = second;
            InterlockedIncrement64(&g_discarded_seqlock_frames);
            log_line("[ActorStateTable] ignored frame seq=%lld reason=%s; retaining last valid frame and load state.",
                (long long)second, invalid_reason);
            return false;
        }
        const LONG64 final_sequence=second;
        if(candidate_actors.entity_count==0&&g_have_actor_state&&
            g_actor_state.entity_count>0) {
            g_actor_empty_streak++;
            g_last_actor_sequence=final_sequence;
            if(g_actor_empty_streak<2) {
                g_actor_blink_suppressed++;
                log_line("[OVERLAY:ACTOR:BLINK] suppressed isolated empty frame streak=%u blink_suppressed=%llu blink_visible=%llu; retaining prior actor snapshot.",
                    g_actor_empty_streak,
                    (unsigned long long)g_actor_blink_suppressed,
                    (unsigned long long)g_actor_blink_visible);
                return false;
            }
        } else if(candidate_actors.entity_count) {
            g_actor_empty_streak=0;
        }
        g_last_actor_sequence = final_sequence;
        g_actor_qpc = candidate_qpc;
        g_camera_addr = candidate_camera_addr;
        g_camera_klass = candidate_camera_klass;
        g_updater_addr = candidate_updater_addr;
        g_brain_addr = candidate_brain_addr;
        g_fov_stable = candidate_fov_stable;
        g_brain_dutch = candidate_brain_dutch;
        g_brain_fov = candidate_brain_fov;
        memcpy(g_brain_raw, candidate_brain_raw, sizeof(g_brain_raw));
        g_actor_state = candidate_actors;
        memcpy(g_copy.health,candidate_meta.health,sizeof(g_copy.health));
        memcpy(g_copy.armor,candidate_meta.armor,sizeof(g_copy.armor));
        memcpy(g_copy.inventory_value,candidate_meta.inventory_value,
            sizeof(g_copy.inventory_value));
        memcpy(g_copy.inventory_value_state,candidate_meta.inventory_value_state,
            sizeof(g_copy.inventory_value_state));
        memcpy(g_copy.visibility,candidate_meta.visibility,
            sizeof(g_copy.visibility));
        memcpy(g_copy.downed,candidate_meta.downed,sizeof(g_copy.downed));
        memcpy(g_copy.overlay_visibility,candidate_meta.overlay_visibility,
            sizeof(g_copy.overlay_visibility));
        memcpy(g_copy.nickname,candidate_meta.nickname,sizeof(g_copy.nickname));
        memcpy(g_copy.weapon,candidate_meta.weapon,sizeof(g_copy.weapon));
        memcpy(g_copy.role,candidate_meta.role,sizeof(g_copy.role));
        memcpy(g_copy.role_value,candidate_meta.role_value,
            sizeof(g_copy.role_value));
        memcpy(g_copy.role_value_valid,candidate_meta.role_value_valid,
            sizeof(g_copy.role_value_valid));
        memcpy(g_copy.in_vehicle,candidate_meta.in_vehicle,
            sizeof(g_copy.in_vehicle));
        memcpy(g_copy.vehicle_position,candidate_meta.vehicle_position,
            sizeof(g_copy.vehicle_position));
        memcpy(g_copy.vehicle_position_valid,candidate_meta.vehicle_position_valid,
            sizeof(g_copy.vehicle_position_valid));
        memcpy(g_copy.same_party,candidate_meta.same_party,
            sizeof(g_copy.same_party));
        g_copy.party_data_ready=candidate_meta.party_data_ready;
        g_copy.local_role=candidate_meta.local_role;
        memcpy(g_copy.vehicle_entity_id,candidate_meta.vehicle_entity_id,
            sizeof(g_copy.vehicle_entity_id));
        g_copy.local_vehicle_entity_id=candidate_meta.local_vehicle_entity_id;
        memcpy(g_copy.entity_kind,candidate_meta.entity_kind,
            sizeof(g_copy.entity_kind));
        g_copy.rare_item_count=candidate_meta.rare_item_count;
        memcpy(g_copy.rare_items,candidate_meta.rare_items,
            sizeof(g_copy.rare_items));
        g_copy.loot_marker_count=candidate_meta.loot_marker_count;
        memcpy(g_copy.loot_markers,candidate_meta.loot_markers,
            sizeof(g_copy.loot_markers));
        memcpy(g_copy.study2_world_stats,candidate_meta.study2_world_stats,
            sizeof(g_copy.study2_world_stats));
        g_have_actor_state = true;
        g_entity_load_state=ENTITY_LOAD_DONE;
        g_writer_has_exited = false;
        return true;
    }
    InterlockedIncrement64(&g_discarded_seqlock_frames);
    return false;
}

bool read_camera_state() {
    if(!g_live_state_ptr) return false;
    const uint32_t target_pid=g_live_state_ptr->target_pid;
    if(target_pid&&target_pid!=g_camera_snapshot_pid) {
        g_camera_snapshot_pid=target_pid;
        g_last_camera_sequence=-1;
        ZeroMemory(&g_camera_snapshot,sizeof(g_camera_snapshot));
        g_study2_camera.valid=false;
    }
    const volatile LONG64 *seq_ptr=reinterpret_cast<const volatile LONG64 *>(
        &g_live_state_ptr->camera.sequence);
    for(int attempt=0;attempt<8;attempt++) {
        const LONG64 first=*seq_ptr;
        if(first&1) continue;
        if(first==g_last_camera_sequence) return false;
        if(first==0) {
            ZeroMemory(&g_camera_snapshot,sizeof(g_camera_snapshot));
            g_study2_camera.valid=false;
            g_last_camera_sequence=0;
            return false;
        }
        Study2CameraSnapshot candidate{};
        memcpy(&candidate,&g_live_state_ptr->camera,sizeof(candidate));
        MemoryBarrier();
        const LONG64 second=*seq_ptr;
        if(first!=second||(second&1)) continue;
        if(candidate.camera_generation!=g_camera_snapshot.camera_generation) {
            const uint32_t previous_generation=
                g_camera_snapshot.camera_generation;
            ZeroMemory(&g_camera_snapshot,sizeof(g_camera_snapshot));
            g_camera_snapshot.camera_generation=candidate.camera_generation;
            g_study2_camera.valid=false;
            log_line("[CAM:GEN] overlay snapshot reset old=%u new=%u; prior-map projection dropped.",
                previous_generation,candidate.camera_generation);
        }
        bool valid=candidate.valid&&candidate.width&&candidate.height&&
            candidate.sampled_ms&&candidate.sampled_qpc>0&&
            finite_vec(candidate.position)&&
            finite_vec(candidate.forward)&&finite_vec(candidate.right)&&
            finite_vec(candidate.up);
        if(valid&&candidate.proj_ok) {
            if(!isfinite(candidate.fov_y)||candidate.fov_y<5.0f||
                candidate.fov_y>120.0f) valid=false;
            for(float value:candidate.world_to_clip)
                if(!isfinite(value)) { valid=false; break; }
        }
        if(!valid) {
            g_last_camera_sequence=second;
            /* Keep the last coherent independent camera snapshot. Its original
               timestamp enforces the existing 1500 ms grace in the consumers. */
            return false;
        }
        g_last_camera_sequence=second;
        memcpy(&g_camera_snapshot,&candidate,sizeof(candidate));
        memcpy(g_study2_camera.world_to_clip,candidate.world_to_clip,
            sizeof(g_study2_camera.world_to_clip));
        g_study2_camera.width=candidate.width;
        g_study2_camera.height=candidate.height;
        g_study2_camera.sampled_ms=candidate.sampled_ms;
        g_study2_camera.is_held=candidate.is_held!=0;
        g_study2_camera.valid=candidate.proj_ok!=0;
        return true;
    }
    return false;
}

bool read_pose_state() {
    if(!g_live_state_ptr) return false;
    static LivePoseRecord candidate[ESP_ACTOR_CAPACITY];
    for(int attempt=0;attempt<8;attempt++) {
        const volatile LONG64 *seq_ptr=
            reinterpret_cast<const volatile LONG64 *>(&g_live_state_ptr->pose_sequence);
        const LONG64 first=*seq_ptr;
        if(first&1) continue;
        if((uint64_t)first==g_last_pose_sequence) return false;
        const LONG64 candidate_qpc=
            *reinterpret_cast<const volatile LONG64 *>(&g_live_state_ptr->pose_qpc);
        const uint64_t candidate_model=g_live_state_ptr->pose_battle_model;
        const uint64_t candidate_dictionary=g_live_state_ptr->pose_view_dictionary;
        const int64_t candidate_epoch=(int64_t)g_live_state_ptr->pose_scene_epoch;
        const int32_t candidate_ready=g_live_state_ptr->pose_scene_ready;
        uint32_t candidate_count=g_live_state_ptr->pose_count;
        PoseDictionaryStats candidate_stats=g_live_state_ptr->pose_stats;
        if(candidate_count>ESP_ACTOR_CAPACITY) candidate_count=0;
        if(candidate_count)
            memcpy(candidate,g_live_state_ptr->poses,
                candidate_count*sizeof(candidate[0]));
        MemoryBarrier();
        const LONG64 second=*seq_ptr;
        if(first!=second||(second&1)) continue;
        if(!candidate_qpc) {
            g_last_pose_sequence=(uint64_t)second;
            return false;
        }
        /* A new world or camera is a new scene: every joined record belongs to
           the previous one and is dropped instead of being carried over. */
        if(candidate_epoch!=g_pose_scene_epoch) {
            if(g_pose_scene_epoch>=0)
                log_line("[POSE:SCENE] overlay epoch %lld->%lld; %zu joined pose records dropped.",
                    (long long)g_pose_scene_epoch,(long long)candidate_epoch,
                    g_pose_records.size());
            g_pose_records.clear();
            g_pose_scene_epoch=candidate_epoch;
        }
        g_pose_scene_ready=candidate_ready;
        if(candidate_model!=g_pose_context_model) {
            g_pose_records.clear();
            g_pose_context_model=candidate_model;
            g_pose_context_dictionary=0;
        }
        if(candidate_dictionary!=g_pose_context_dictionary) {
            if(g_pose_context_dictionary&&candidate_dictionary)
                log_line("[SKELETON] view dictionary changed 0x%llX->0x%llX.",
                    (unsigned long long)g_pose_context_dictionary,
                    (unsigned long long)candidate_dictionary);
            g_pose_context_dictionary=candidate_dictionary;
        }
        const uint64_t now=GetTickCount64();
        /* Each record is taken exactly as published. No previous sample is
           carried into a newer one: a carried rig mixed with a fresh root is
           what produced the freeze-then-teleport during jumps. */
        for(uint32_t i=0;i<candidate_count;i++) {
            const LivePoseRecord &source=candidate[i];
            if(!source.addr) continue;
            const PoseIdentity key={source.addr,source.entity_id};
            LivePoseRecord incoming=source;
            const bool rig_fresh=pose_timestamp_fresh(source.updated_ms,now,
                kPoseSnapshotWindowMs)&&pose_record_rig_coherent(source);
            const bool point_fresh=source.aim_point_valid&&
                pose_timestamp_fresh(source.point_updated_ms,now,
                    kPoseSnapshotWindowMs)&&
                finite_vec(source.aim_point);
            const bool head_fresh=source.has_head&&
                pose_timestamp_fresh(source.head_updated_ms,now,
                    kPoseSnapshotWindowMs)&&
                finite_vec(source.head);
            incoming.valid=(uint8_t)(rig_fresh!=0);
            incoming.aim_point_valid=(uint8_t)(point_fresh!=0);
            incoming.has_head=(uint8_t)(head_fresh!=0);
            g_pose_records[key]=incoming;
        }
        for(auto it=g_pose_records.begin();it!=g_pose_records.end();) {
            const LivePoseRecord &record=it->second;
            const bool rig_fresh=record.valid&&
                pose_timestamp_fresh(record.updated_ms,now,kPoseSnapshotWindowMs)&&
                pose_record_rig_coherent(record);
            const bool point_fresh=record.aim_point_valid&&
                pose_timestamp_fresh(record.point_updated_ms,now,kPoseSnapshotWindowMs);
            const bool head_fresh=record.has_head&&
                pose_timestamp_fresh(record.head_updated_ms,now,kPoseSnapshotWindowMs);
            if(!rig_fresh&&!point_fresh&&!head_fresh)
                it=g_pose_records.erase(it);
            else ++it;
        }
        g_pose_stats=candidate_stats;
        g_pose_qpc=candidate_qpc;
        g_last_pose_sequence=(uint64_t)second;
        return true;
    }
    return false;
}


void merge_live_poses() {
    memset(g_copy.bones,0,sizeof(g_copy.bones));
    memset(g_copy.pose_valid,0,sizeof(g_copy.pose_valid));
    memset(g_copy.aim_point,0,sizeof(g_copy.aim_point));
    memset(g_copy.aim_point_valid,0,sizeof(g_copy.aim_point_valid));
    g_copy.skeleton=g_pose_stats;
    const uint64_t now=GetTickCount64();
    uint32_t joined_rigs=0,joined_points=0,joined_heads=0;
    uint32_t exact_identity_misses=0;
    const uint32_t count=std::min(g_actor_state.entity_count,
        (uint32_t)ESP_ACTOR_CAPACITY);
    for(uint32_t i=0;i<count;i++) {
        auto &actor=g_actor_state.e[i];
        const PoseIdentity key={actor.addr,actor.entity_id};
        auto found=g_pose_records.find(key);
        actor.has_head=0;
        actor.head={};
        actor.head_index=-1;
        if(found==g_pose_records.end()) {
            exact_identity_misses++;
            continue;
        }
        const LivePoseRecord &record=found->second;
        if(record.addr!=actor.addr||record.entity_id!=actor.entity_id) continue;
        const bool pose_ok=record.root_valid&&finite_vec(record.root_at_sample)&&
            finite_vec(actor.pos);
        const float dx=pose_ok?actor.pos.x-record.root_at_sample.x:0.0f;
        const float dy=pose_ok?actor.pos.y-record.root_at_sample.y:0.0f;
        const float dz=pose_ok?actor.pos.z-record.root_at_sample.z:0.0f;
        const float root_delta=pose_ok?sqrtf(dx*dx+dy*dy+dz*dz):1.0e9f;
        const bool root_coherent=pose_ok&&isfinite(root_delta)&&
            root_delta<=0.75f;
        /* The rig, its aim point and its head were sampled together in the
           writer, so they are drawn in the frame they were read in. They are
           never translated onto the actor root, which is sampled at a
           different time. Reject a join whose pose root has already moved
           away from the actor root; drawing it would teleport the skeleton. */
        if(record.valid&&root_coherent&&
            pose_timestamp_fresh(record.updated_ms,now,kPoseSnapshotWindowMs)&&
            pose_record_rig_coherent(record)) {
            g_copy.bones[i]=record.rig;
            g_copy.pose_valid[i]=1;
            joined_rigs++;
        }
        if(record.aim_point_valid&&root_coherent&&
            pose_timestamp_fresh(record.point_updated_ms,now,kPoseSnapshotWindowMs)&&
            finite_vec(record.aim_point)) {
            g_copy.aim_point[i]=record.aim_point;
            g_copy.aim_point_valid[i]=1;
            joined_points++;
        }
        if(record.has_head&&root_coherent&&
            pose_timestamp_fresh(record.head_updated_ms,now,kPoseSnapshotWindowMs)&&
            finite_vec(record.head)) {
            actor.head=record.head;
            actor.has_head=1;
            actor.head_index=record.head_index;
            joined_heads++;
        }
    }
    static uint64_t last_alignment_report_ms=0;
    if(!last_alignment_report_ms||now-last_alignment_report_ms>=2000) {
        log_line("[POSE:JOIN] actors=%u rigs=%u aim_points=%u heads=%u identity_misses=%u scene_ready=%d epoch=%lld window_ms=%llu",
            count,joined_rigs,joined_points,joined_heads,exact_identity_misses,
            g_pose_scene_ready,(long long)g_pose_scene_epoch,
            (unsigned long long)kPoseSnapshotWindowMs);
        last_alignment_report_ms=now;
    }
}

static inline uint32_t eff_sw() {
    uint32_t w = g_actor_state.screen_w;
    return w ? w : (g_width > 0 ? (uint32_t)g_width : 1920u);
}
static inline uint32_t eff_sh() {
    uint32_t h = g_actor_state.screen_h;
    return h ? h : (g_height > 0 ? (uint32_t)g_height : 1080u);
}

bool project(Vec3 world, Projection &out) {
    out={};
    if(!finite_vec(world)||!g_study2_camera.valid||
        !g_camera_snapshot.valid) return false;
    ImVec2 screen{};
    float depth=0.0f;
    if(!study2::Project(g_study2_camera,
        study2::Vec3{world.x,world.y,world.z},screen,&depth)) return false;
    out.x=screen.x; out.y=screen.y; out.depth=depth;
    return isfinite(out.x)&&isfinite(out.y)&&isfinite(out.depth);
}

static Vec3 esp_entity_world_position(uint32_t index) {
    if(index<ESP_ACTOR_CAPACITY&&g_copy.in_vehicle[index]==2&&
        g_copy.vehicle_position_valid[index]&&
        finite_vec(g_copy.vehicle_position[index]))
        return g_copy.vehicle_position[index];
    return index<ESP_ACTOR_CAPACITY?g_actor_state.e[index].pos:Vec3{};
}

bool project_entity_box(uint32_t index, Vec3 pos, BoxProjection &box) {
    if (index >= ESP_ACTOR_CAPACITY) return false;
    const bool in_vehicle=g_copy.in_vehicle[index]==2;
    const PoseRig &bones = g_copy.bones[index];
    bool verified_pose=g_copy.pose_valid[index]&&
        !bones.fallback&&bones.count>=4&&
        bones.count<=study2::kJointCount;
    if(verified_pose&&(bones.valid_mask&((1u<<0)|(1u<<4)))==
        ((1u<<0)|(1u<<4))) {
        const Vec3 head=bones.position[0],pelvis=bones.position[4];
        const float dx=head.x-pelvis.x,dy=head.y-pelvis.y,dz=head.z-pelvis.z;
        const float body_height=sqrtf(dx*dx+dy*dy+dz*dz);
        verified_pose=finite_vec(head)&&finite_vec(pelvis)&&
            isfinite(body_height)&&body_height>=0.35f&&body_height<=2.75f;
    } else verified_pose=false;
    if(in_vehicle&&!verified_pose) {
        if(!g_copy.vehicle_position_valid[index]||
            !finite_vec(g_copy.vehicle_position[index])) return false;
        pos=g_copy.vehicle_position[index];
    }
    if(!verified_pose) {
        if((!g_pose_fallback&&!in_vehicle)||!finite_vec(pos)) return false;
        float height=g_fallback_height;
        if(g_adaptive_boxes&&g_copy.downed[index]==2) height=0.82f;
        else if(g_adaptive_boxes&&in_vehicle)
            height=std::min(height,1.12f);
        Vec3 top_world=pos,bottom_world=pos;
        if(in_vehicle) {
            top_world.y+=height*0.55f;
            bottom_world.y-=height*0.45f;
        } else top_world.y+=height;
        Projection bottom{},top{};
        if(!project(bottom_world,bottom)||!project(top_world,top)) return false;
        const float box_height=std::fabs(bottom.y-top.y);
        if(!isfinite(box_height)||box_height<3.0f) return false;
        const float half_width=std::max(2.0f,
            box_height*(in_vehicle?0.55f:0.20f));
        box.left=bottom.x-half_width;
        box.right=bottom.x+half_width;
        box.top=std::min(bottom.y,top.y);
        box.bottom=std::max(bottom.y,top.y);
        box.height=box.bottom-box.top;
        box.depth=bottom.depth;
        const float sw=(float)eff_sw(),sh=(float)eff_sh();
        if(box.height>sh*0.85f||box.right-box.left>sw*0.45f||
            box.bottom<0.0f||box.top>sh||box.right<0.0f||box.left>sw)
            return false;
        return true;
    }
    Vec3 projection_root=pos;
    if(bones.count>4&&
        (bones.valid_mask&(1u<<4))&&finite_vec(bones.position[4]))
        projection_root=bones.position[4];
    Projection root{};
    if (!project(projection_root, root)) return false;
    float left = root.x, right = root.x, top = root.y, bottom = root.y;
    uint32_t projected = 0;
    for (uint32_t i = 0; i < bones.count; ++i) {
        if (!(bones.valid_mask & (1u << i))) continue;
        Projection joint{};
        if (!project(bones.position[i], joint)) continue;
        left = std::min(left, joint.x); right = std::max(right, joint.x);
        top = std::min(top, joint.y); bottom = std::max(bottom, joint.y);
        ++projected;
    }
    if (projected < 4) return false;
    const float height = bottom - top;
    const float width=right-left;
    const float pad_x = std::max(2.0f, height * 0.035f);
    const float pad_y = std::max(2.0f, height * 0.025f);
    left -= pad_x; right += pad_x; top -= pad_y; bottom += pad_y;
    const float sw = (float)eff_sw();
    const float sh = (float)eff_sh();
    if (height < 2.0f || width < 2.0f || height>sh*0.85f ||
        width>sw*0.45f || width>height*1.75f || bottom<0.0f ||
        top>sh || right<0.0f || left>sw)
        return false;
    box.left = left; box.right = right; box.top = top; box.bottom = bottom;
    box.height = bottom - top; box.depth = root.depth;
    return true;
}

struct WindowChoice {
    DWORD pid;
    HWND hwnd;
    long long area;
    uint32_t visible_count;
    uint32_t owned_count;
    uint32_t sized_count;
};
BOOL CALLBACK choose_game_window(HWND hwnd, LPARAM raw) {
    WindowChoice *choice = reinterpret_cast<WindowChoice *>(raw);
    DWORD owner = 0;
    GetWindowThreadProcessId(hwnd, &owner);
    if (owner != choice->pid || !IsWindowVisible(hwnd))
        return TRUE;
    ++choice->visible_count;
    if (GetWindow(hwnd, GW_OWNER)) ++choice->owned_count;
    RECT r{};
    if (!GetClientRect(hwnd, &r)) return TRUE;
    const LONG w = r.right-r.left, h = r.bottom-r.top;
    if (w <= 0 || h <= 0) return TRUE;
    ++choice->sized_count;
    const long long area = (long long)w*h;
    if (area > choice->area) { choice->area = area; choice->hwnd = hwnd; }
    return TRUE;
}

HWND find_game_window() {
    WindowChoice choice{};
    const uint64_t now = GetTickCount64();
    const DWORD section_pid = g_live_state_ptr ? g_live_state_ptr->target_pid : 0;
    if (section_pid) {
        g_target_pid = section_pid;
    } else if (!g_target_pid || now >= g_next_pid_scan_ms) {
        g_next_pid_scan_ms = now + 1000;
        HANDLE processes = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (processes != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            if (Process32FirstW(processes, &entry)) {
                do {
                    if (_wcsicmp(entry.szExeFile, L"ROB RUN.exe") == 0) {
                        g_target_pid = entry.th32ProcessID;
                        break;
                    }
                } while (Process32NextW(processes, &entry));
            }
            CloseHandle(processes);
        }
    }
    choice.pid = g_target_pid;
    if (!choice.pid) return nullptr;
    EnumWindows(choose_game_window, reinterpret_cast<LPARAM>(&choice));
    if (!choice.hwnd) {
        HWND titled = FindWindowW(nullptr, L"ROB RUN");
        DWORD owner = 0;
        if (titled && GetWindowThreadProcessId(titled, &owner) &&
            owner == choice.pid && IsWindowVisible(titled))
            choice.hwnd = titled;
    }
    static uint64_t last_scan_log_ms = 0;
    if (now-last_scan_log_ms >= 1000) {
        log_line("[WINDOW:SCAN] pid=%lu visible=%u owned=%u sized=%u selected=%p",
            choice.pid,choice.visible_count,choice.owned_count,
            choice.sized_count,choice.hwnd);
        last_scan_log_ms = now;
    }
    return choice.hwnd;
}

void apply_overlay_style() {
    if (!g_hwnd) return;
    LONG_PTR ex = GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE);
    if (g_menu_open) ex &= ~(WS_EX_TRANSPARENT|WS_EX_NOACTIVATE);
    else ex |= (WS_EX_TRANSPARENT|WS_EX_NOACTIVATE);
    SetLastError(ERROR_SUCCESS);
    SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, ex);
    const DWORD style_error=GetLastError();
    const LONG_PTR actual=GetWindowLongPtrW(g_hwnd,GWL_EXSTYLE);
    UINT flags=SWP_NOMOVE|SWP_NOSIZE|SWP_FRAMECHANGED|SWP_NOZORDER;
    if(!g_menu_open) flags|=SWP_NOACTIVATE;
    BOOL positioned=SetWindowPos(g_hwnd, nullptr, 0, 0, 0, 0, flags);
    log_line("menu style=%s ex=0x%llX transparent=%s noactivate=%s style_error=%lu frame_change=%s",
        g_menu_open?"interactive":"click-through",(unsigned long long)actual,
        (actual&WS_EX_TRANSPARENT)?"yes":"no",
        (actual&WS_EX_NOACTIVATE)?"yes":"no",style_error,
        positioned?"PASS":"FAIL");
}

bool discord_overlay_window(HWND window) {
    for(HWND current=window;current;) {
        wchar_t class_name[128]={};
        const int length=GetClassNameW(current,class_name,
            (int)_countof(class_name));
        if(length>0&&(_wcsnicmp(class_name,L"DiscordOverlay",14)==0||
            _wcsnicmp(class_name,L"DiscordHook",11)==0)) return true;
        HWND owner=GetWindow(current,GW_OWNER);
        HWND parent=GetParent(current);
        current=owner?owner:parent;
    }
    return false;
}

void apply_capture_affinity() {
    if(!g_hwnd) return;
    const DWORD affinity=g_exclude_capture?WDA_EXCLUDEFROMCAPTURE:WDA_NONE;
    if(!SetWindowDisplayAffinity(g_hwnd,affinity))
        log_line("SetWindowDisplayAffinity(%s) failed win32=%lu.",
            g_exclude_capture?"WDA_EXCLUDEFROMCAPTURE":"WDA_NONE",
            GetLastError());
}

bool rob_run_is_foreground(HWND game) {
    HWND foreground = GetForegroundWindow();
    if (foreground == g_hwnd) return g_menu_open;
    if(foreground&&discord_overlay_window(foreground)&&game&&
        IsWindow(game)&&!IsIconic(game)) return true;
    if (!foreground || !game) return false;
    HWND root = GetAncestor(foreground, GA_ROOT);
    if (!root) root = foreground;
    if (root != game) return false;
    DWORD owner = 0;
    GetWindowThreadProcessId(root, &owner);
    const DWORD expected_pid = g_live_state_ptr && g_live_state_ptr->target_pid
        ? g_live_state_ptr->target_pid : g_target_pid;
    return expected_pid && owner == expected_pid;
}

void update_menu_mouse_input() {
    if(!g_menu_open||!g_hwnd) return;
    POINT cursor{};
    if(!GetCursorPos(&cursor)||!ScreenToClient(g_hwnd,&cursor)) return;
    ImGuiIO &io=ImGui::GetIO();
    io.AddMousePosEvent((float)cursor.x,(float)cursor.y);
    io.AddMouseButtonEvent(0,(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0);
    io.AddMouseButtonEvent(1,(GetAsyncKeyState(VK_RBUTTON)&0x8000)!=0);
}

void show_menu_on_primary_monitor(const char *reason) {
    if (!g_hwnd || !g_menu_open) return;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    HMONITOR monitor = MonitorFromPoint(POINT{0,0},MONITOR_DEFAULTTOPRIMARY);
    if (!monitor || !GetMonitorInfoW(monitor,&mi)) {
        mi.rcMonitor.left = 0;
        mi.rcMonitor.top = 0;
        mi.rcMonitor.right = GetSystemMetrics(SM_CXSCREEN);
        mi.rcMonitor.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    const int width = mi.rcMonitor.right-mi.rcMonitor.left;
    const int height = mi.rcMonitor.bottom-mi.rcMonitor.top;
    if (width <= 0 || height <= 0) return;
    bool resized = false;
    if (g_width != width || g_height != height) {
        release(g_rtv);
        HRESULT hr = g_swapchain->ResizeBuffers(0,(UINT)width,(UINT)height,
            DXGI_FORMAT_UNKNOWN,0);
        if (SUCCEEDED(hr)) {
            ID3D11Texture2D *back = nullptr;
            hr = g_swapchain->GetBuffer(0,__uuidof(ID3D11Texture2D),
                reinterpret_cast<void **>(&back));
            if (SUCCEEDED(hr)) {
                hr = g_device->CreateRenderTargetView(back,nullptr,&g_rtv);
                release(back);
            }
        }
        if (FAILED(hr)) {
            log_line("[WINDOW:FALLBACK] resize failed hr=0x%08lX",hr);
            return;
        }
        g_width=width;
        g_height=height;
        resized = true;
    }
    RECT current{};
    const bool already_positioned=IsWindowVisible(g_hwnd)&&
        GetWindowRect(g_hwnd,&current)&&current.left==mi.rcMonitor.left&&
        current.top==mi.rcMonitor.top&&current.right==mi.rcMonitor.right&&
        current.bottom==mi.rcMonitor.bottom;
    if(!already_positioned) {
        SetWindowPos(g_hwnd,HWND_TOPMOST,mi.rcMonitor.left,mi.rcMonitor.top,
            width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        ShowWindow(g_hwnd,SW_SHOWNOACTIVATE);
        apply_capture_affinity();
    }
    static uint64_t last_log_ms=0;
    const uint64_t now=GetTickCount64();
    if(resized||!already_positioned||now-last_log_ms>=1000) {
        log_line("[WINDOW:FALLBACK] visible=1 reason=%s rect=(%ld,%ld %dx%d)",
            reason,mi.rcMonitor.left,mi.rcMonitor.top,width,height);
        last_log_ms=now;
    }
}

void update_game_bounds() {
    HWND best = find_game_window();
    if (!best || !IsWindow(best)) {
        g_game_hwnd = nullptr;
        if (g_menu_open) show_menu_on_primary_monitor("no_game_window");
        else if (g_hwnd) ShowWindow(g_hwnd,SW_HIDE);
        return;
    }
    RECT client{};
    if (IsIconic(best) || !GetClientRect(best, &client) ||
        client.right <= 0 || client.bottom <= 0) {
        g_game_hwnd = best;
        if (g_menu_open) show_menu_on_primary_monitor("invalid_game_client");
        else ShowWindow(g_hwnd,SW_HIDE);
        return;
    }
    POINT origin{0,0};
    ClientToScreen(best, &origin);
    const int w = client.right-client.left, h = client.bottom-client.top;
    RECT monitor{};
    HMONITOR mon = MonitorFromWindow(best, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{}; mi.cbSize = sizeof(mi);
    bool full_monitor = mon && GetMonitorInfoW(mon, &mi);
    if (full_monitor) {
        monitor = mi.rcMonitor;
        full_monitor = origin.x == monitor.left && origin.y == monitor.top &&
            origin.x+w == monitor.right && origin.y+h == monitor.bottom;
    }
    if (!full_monitor && !g_warned_fullscreen) {
        log_line("WARN possible exclusive fullscreen: client=(%d,%d %dx%d) monitor=(%ld,%ld %ldx%ld); overlay visibility may be unavailable.",
            origin.x, origin.y, w, h, monitor.left, monitor.top,
            monitor.right-monitor.left, monitor.bottom-monitor.top);
        g_warned_fullscreen = true;
    }
    if (g_width != w || g_height != h) {
        if (g_swapchain && w > 0 && h > 0) {
            release(g_rtv);
            HRESULT hr = g_swapchain->ResizeBuffers(0, (UINT)w, (UINT)h,
                DXGI_FORMAT_UNKNOWN, 0);
            if (SUCCEEDED(hr)) {
                ID3D11Texture2D *back = nullptr;
                hr = g_swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                    reinterpret_cast<void **>(&back));
                if (SUCCEEDED(hr)) {
                    hr = g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
                    release(back);
                }
            }
            if (FAILED(hr)) log_line("swapchain resize failed hr=0x%08lX", hr);
        }
        g_width = w; g_height = h;
    }
    g_game_hwnd = best;
    const bool should_show = g_menu_open;
    UINT position_flags = SWP_NOACTIVATE;
    if (should_show) position_flags |= SWP_SHOWWINDOW;
    else position_flags |= SWP_HIDEWINDOW;
    SetWindowPos(g_hwnd, HWND_TOPMOST, origin.x, origin.y, w, h,
        position_flags);
    if (should_show) ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    else ShowWindow(g_hwnd, SW_HIDE);
    apply_capture_affinity();
}

void sync_game_visibility() {
    if(!g_hwnd) return;
    static uint64_t last_topmost_ms=0;
    const uint64_t now=GetTickCount64();
    const bool game_available=g_game_hwnd&&IsWindow(g_game_hwnd)&&
        !IsIconic(g_game_hwnd);
    if(!game_available||!rob_run_is_foreground(g_game_hwnd)) {
        if (g_menu_open) show_menu_on_primary_monitor("menu_open_background");
        else if (g_hwnd && IsWindowVisible(g_hwnd)) ShowWindow(g_hwnd, SW_HIDE);
        return;
    }
    if (!g_menu_open) {
        if (g_esp_enabled && g_have_actor_state) {
            if (!IsWindowVisible(g_hwnd)) {
                SetWindowPos(g_hwnd,HWND_TOPMOST,0,0,0,0,
                    SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER|
                    SWP_SHOWWINDOW);
            }
        } else {
            if (IsWindowVisible(g_hwnd)) ShowWindow(g_hwnd, SW_HIDE);
        }
        return;
    }
    if (!IsWindowVisible(g_hwnd)) update_game_bounds();
    if(!last_topmost_ms||now-last_topmost_ms>=500) {
        SetWindowPos(g_hwnd,HWND_TOPMOST,0,0,0,0,
            SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER|
            SWP_SHOWWINDOW);
        last_topmost_ms=now;
    }
}

LRESULT CALLBACK overlay_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam,
    LPARAM lparam) {
    if (msg == WM_DISPLAYCHANGE) {
        if (g_hwnd) update_game_bounds();
        return 0;
    }
    if (msg == WM_NCHITTEST && g_menu_open) return HTCLIENT;
    if (msg == WM_MOUSEACTIVATE)
        return g_menu_open ? MA_ACTIVATE : MA_NOACTIVATE;
    if (msg == WM_SETCURSOR && g_menu_open) {
        SetCursor(LoadCursorW(nullptr,MAKEINTRESOURCEW(32512)));
        return TRUE;
    }
    if(msg==WM_LBUTTONDOWN&&g_menu_open) {
        static ULONG logged_clicks;
        if(logged_clicks++<8)
            log_line("menu received WM_LBUTTONDOWN client=(%d,%d) ex=0x%llX",
                GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam),
                (unsigned long long)GetWindowLongPtrW(hwnd,GWL_EXSTYLE));
    }
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam)) return 1;
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

bool create_device_and_composition() {
    D3D_FEATURE_LEVEL level{};
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
    };
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
        (UINT)(sizeof(levels)/sizeof(levels[0])), D3D11_SDK_VERSION,
        &g_device, &level, &g_context);
    if (FAILED(hr)) { log_line("D3D11CreateDevice failed hr=0x%08lX", hr); return false; }
    hr = g_device->QueryInterface(__uuidof(IDXGIDevice),
        reinterpret_cast<void **>(&g_dxgi_device));
    if (FAILED(hr)) { log_line("IDXGIDevice query failed hr=0x%08lX", hr); return false; }
    IDXGIAdapter *adapter = nullptr;
    hr = g_dxgi_device->GetAdapter(&adapter);
    IDXGIFactory2 *factory = nullptr;
    if (SUCCEEDED(hr)) hr = adapter->GetParent(__uuidof(IDXGIFactory2),
        reinterpret_cast<void **>(&factory));
    release(adapter);
    if (FAILED(hr)) { log_line("IDXGIFactory2 query failed hr=0x%08lX", hr); return false; }
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = 1; desc.Height = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Stereo = FALSE;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    hr = factory->CreateSwapChainForComposition(g_device, &desc, nullptr,
        &g_swapchain);
    release(factory);
    if (FAILED(hr)) { log_line("CreateSwapChainForComposition failed hr=0x%08lX", hr); return false; }
    ID3D11Texture2D *back = nullptr;
    hr = g_swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D),
        reinterpret_cast<void **>(&back));
    if (SUCCEEDED(hr)) hr = g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
    release(back);
    if (FAILED(hr)) { log_line("initial render target creation failed hr=0x%08lX", hr); return false; }
    hr = DCompositionCreateDevice(g_dxgi_device, __uuidof(IDCompositionDevice),
        reinterpret_cast<void **>(&g_dcomp));
    if (SUCCEEDED(hr)) hr = g_dcomp->CreateTargetForHwnd(g_hwnd, TRUE,
        &g_dcomp_target);
    if (SUCCEEDED(hr)) hr = g_dcomp->CreateVisual(&g_visual);
    if (SUCCEEDED(hr)) hr = g_visual->SetContent(g_swapchain);
    if (SUCCEEDED(hr)) hr = g_dcomp_target->SetRoot(g_visual);
    if (SUCCEEDED(hr)) hr = g_dcomp->Commit();
    if (FAILED(hr)) { log_line("DirectComposition visual setup failed hr=0x%08lX", hr); return false; }
    ImGui_ImplWin32_EnableAlphaCompositing(g_hwnd);
    g_alpha_enabled = true;
    log_line("composition swapchain ready format=BGRA8 alpha=PREMULTIPLIED buffers=2 scaling=STRETCH; ImGui alpha compositing enabled.");
    return true;
}

bool load_embedded_logo() {
    const HRESULT com_hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    const bool com_owned=SUCCEEDED(com_hr);
    if(FAILED(com_hr)&&com_hr!=RPC_E_CHANGED_MODE) return false;
    HRSRC resource=FindResourceW(GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(IDR_BRASA_LOGO),MAKEINTRESOURCEW(10));
    HGLOBAL loaded=resource?LoadResource(GetModuleHandleW(nullptr),resource):nullptr;
    DWORD bytes=resource?SizeofResource(GetModuleHandleW(nullptr),resource):0;
    const void *data=loaded?LockResource(loaded):nullptr;
    if(!data||!bytes) { if(com_owned) CoUninitialize(); return false; }
    HGLOBAL buffer=GlobalAlloc(GMEM_MOVEABLE,bytes);
    if(!buffer) { if(com_owned) CoUninitialize(); return false; }
    void *copy=GlobalLock(buffer);
    if(!copy) { GlobalFree(buffer); if(com_owned) CoUninitialize(); return false; }
    memcpy(copy,data,bytes);
    GlobalUnlock(buffer);
    IStream *stream=nullptr;
    HRESULT hr=CreateStreamOnHGlobal(buffer,TRUE,&stream);
    if(FAILED(hr)) { GlobalFree(buffer); if(com_owned) CoUninitialize(); return false; }
    IWICImagingFactory *factory=nullptr;
    IWICBitmapDecoder *decoder=nullptr;
    IWICBitmapFrameDecode *frame=nullptr;
    IWICFormatConverter *converter=nullptr;
    hr=CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory));
    if(SUCCEEDED(hr)) hr=factory->CreateDecoderFromStream(stream,nullptr,
        WICDecodeMetadataCacheOnLoad,&decoder);
    if(SUCCEEDED(hr)) hr=decoder->GetFrame(0,&frame);
    if(SUCCEEDED(hr)) hr=frame->GetSize(&g_logo_width,&g_logo_height);
    if(SUCCEEDED(hr)) hr=factory->CreateFormatConverter(&converter);
    if(SUCCEEDED(hr)) hr=converter->Initialize(frame,
        GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0.0,
        WICBitmapPaletteTypeCustom);
    std::vector<BYTE> pixels;
    if(SUCCEEDED(hr)&&g_logo_width&&g_logo_height&&
        (uint64_t)g_logo_width*g_logo_height<=16u*1024u*1024u) {
        pixels.resize((size_t)g_logo_width*g_logo_height*4u);
        hr=converter->CopyPixels(nullptr,g_logo_width*4u,
            (UINT)pixels.size(),pixels.data());
    } else if(SUCCEEDED(hr)) hr=E_INVALIDARG;
    ID3D11Texture2D *texture=nullptr;
    if(SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=g_logo_width; desc.Height=g_logo_height;
        desc.MipLevels=1; desc.ArraySize=1; desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count=1; desc.Usage=D3D11_USAGE_DEFAULT;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{};
        init.pSysMem=pixels.data(); init.SysMemPitch=g_logo_width*4u;
        hr=g_device->CreateTexture2D(&desc,&init,&texture);
        if(SUCCEEDED(hr)) hr=g_device->CreateShaderResourceView(texture,nullptr,
            &g_logo_texture);
    }
    release(texture); release(converter); release(frame); release(decoder);
    release(factory); release(stream);
    if(com_owned) CoUninitialize();
    if(FAILED(hr)) {
        log_line("embedded Brasa logo load failed hr=0x%08lX",hr);
        return false;
    }
    return true;
}

bool load_embedded_char() {
    const HRESULT com_hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    const bool com_owned=SUCCEEDED(com_hr);
    if(FAILED(com_hr)&&com_hr!=RPC_E_CHANGED_MODE) return false;
    HRSRC resource=FindResourceW(GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(IDR_CHAR_IMAGE),MAKEINTRESOURCEW(10));
    HGLOBAL loaded=resource?LoadResource(GetModuleHandleW(nullptr),resource):nullptr;
    DWORD bytes=resource?SizeofResource(GetModuleHandleW(nullptr),resource):0;
    const void *data=loaded?LockResource(loaded):nullptr;
    if(!data||!bytes) { if(com_owned) CoUninitialize(); return false; }
    HGLOBAL buffer=GlobalAlloc(GMEM_MOVEABLE,bytes);
    if(!buffer) { if(com_owned) CoUninitialize(); return false; }
    void *copy=GlobalLock(buffer);
    if(!copy) { GlobalFree(buffer); if(com_owned) CoUninitialize(); return false; }
    memcpy(copy,data,bytes);
    GlobalUnlock(buffer);
    IStream *stream=nullptr;
    HRESULT hr=CreateStreamOnHGlobal(buffer,TRUE,&stream);
    if(FAILED(hr)) { GlobalFree(buffer); if(com_owned) CoUninitialize(); return false; }
    IWICImagingFactory *factory=nullptr;
    IWICBitmapDecoder *decoder=nullptr;
    IWICBitmapFrameDecode *frame=nullptr;
    IWICFormatConverter *converter=nullptr;
    hr=CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory));
    if(SUCCEEDED(hr)) hr=factory->CreateDecoderFromStream(stream,nullptr,
        WICDecodeMetadataCacheOnLoad,&decoder);
    if(SUCCEEDED(hr)) hr=decoder->GetFrame(0,&frame);
    if(SUCCEEDED(hr)) hr=frame->GetSize(&g_char_width,&g_char_height);
    if(SUCCEEDED(hr)) hr=factory->CreateFormatConverter(&converter);
    if(SUCCEEDED(hr)) hr=converter->Initialize(frame,
        GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0.0,
        WICBitmapPaletteTypeCustom);
    std::vector<BYTE> pixels;
    if(SUCCEEDED(hr)&&g_char_width&&g_char_height&&
        (uint64_t)g_char_width*g_char_height<=16u*1024u*1024u) {
        pixels.resize((size_t)g_char_width*g_char_height*4u);
        hr=converter->CopyPixels(nullptr,g_char_width*4u,
            (UINT)pixels.size(),pixels.data());
        // white background keying (RGBA)
        if(SUCCEEDED(hr)) {
            for(size_t i=0;i<pixels.size();i+=4) {
                uint8_t r=pixels[i],g2=pixels[i+1],b=pixels[i+2];
                if(r>230&&g2>230&&b>230) {
                    pixels[i+3]=0;
                } else if(r>200&&g2>200&&b>200) {
                    float bright=(r+g2+b)/3.0f;
                    uint8_t a=(uint8_t)((255.0f-bright)/55.0f*255.0f);
                    if(a<pixels[i+3]) pixels[i+3]=a;
                }
            }
        }
    } else if(SUCCEEDED(hr)) hr=E_INVALIDARG;
    ID3D11Texture2D *texture=nullptr;
    if(SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=g_char_width; desc.Height=g_char_height;
        desc.MipLevels=1; desc.ArraySize=1; desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count=1; desc.Usage=D3D11_USAGE_DEFAULT;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{};
        init.pSysMem=pixels.data(); init.SysMemPitch=g_char_width*4u;
        hr=g_device->CreateTexture2D(&desc,&init,&texture);
        if(SUCCEEDED(hr)) hr=g_device->CreateShaderResourceView(texture,nullptr,
            &g_char_texture);
    }
    release(texture); release(converter); release(frame); release(decoder);
    release(factory); release(stream);
    if(com_owned) CoUninitialize();
    return SUCCEEDED(hr);
}

// Load a texture from raw bytes via WIC (PNG/JPG)
bool wic_bytes_to_srv(const std::vector<BYTE> &raw,
                      ID3D11ShaderResourceView **out_srv, UINT &out_w, UINT &out_h) {
    if (raw.empty()) return false;
    HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool com_owned = SUCCEEDED(com_hr);
    if (FAILED(com_hr) && com_hr != RPC_E_CHANGED_MODE) return false;
    HGLOBAL buf = GlobalAlloc(GMEM_MOVEABLE, raw.size());
    if (!buf) { if(com_owned) CoUninitialize(); return false; }
    memcpy(GlobalLock(buf), raw.data(), raw.size()); GlobalUnlock(buf);
    IStream *stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(buf, TRUE, &stream))) {
        GlobalFree(buf); if(com_owned) CoUninitialize(); return false;
    }
    IWICImagingFactory *fac = nullptr; IWICBitmapDecoder *dec = nullptr;
    IWICBitmapFrameDecode *frm = nullptr; IWICFormatConverter *cnv = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac));
    if (SUCCEEDED(hr)) hr = fac->CreateDecoderFromStream(stream, nullptr,
        WICDecodeMetadataCacheOnLoad, &dec);
    if (SUCCEEDED(hr)) hr = dec->GetFrame(0, &frm);
    if (SUCCEEDED(hr)) hr = frm->GetSize(&out_w, &out_h);
    if (SUCCEEDED(hr)) hr = fac->CreateFormatConverter(&cnv);
    if (SUCCEEDED(hr)) hr = cnv->Initialize(frm, GUID_WICPixelFormat32bppRGBA,
        WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    std::vector<BYTE> px;
    if (SUCCEEDED(hr) && out_w && out_h &&
        (uint64_t)out_w * out_h <= 16u*1024u*1024u) {
        px.resize((size_t)out_w * out_h * 4u);
        hr = cnv->CopyPixels(nullptr, out_w*4u, (UINT)px.size(), px.data());
    } else if (SUCCEEDED(hr)) hr = E_INVALIDARG;
    ID3D11Texture2D *tex = nullptr;
    if (SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=out_w; d.Height=out_h; d.MipLevels=1; d.ArraySize=1;
        d.Format=DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count=1;
        d.Usage=D3D11_USAGE_DEFAULT; d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{}; init.pSysMem=px.data(); init.SysMemPitch=out_w*4u;
        hr = g_device->CreateTexture2D(&d, &init, &tex);
        if (SUCCEEDED(hr)) hr = g_device->CreateShaderResourceView(tex, nullptr, out_srv);
    }
    release(tex); release(cnv); release(frm); release(dec); release(fac); release(stream);
    if (com_owned) CoUninitialize();
    return SUCCEEDED(hr) && *out_srv;
}

// Read user data from %TEMP%\brasa_user.dat and optionally load avatar
void load_user_data() {
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    wchar_t path[MAX_PATH]; swprintf_s(path, L"%sbrasa_user.dat", tmp);
    HANDLE fh = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (fh == INVALID_HANDLE_VALUE) return;
    char buf[1024] = {}; DWORD rd = 0;
    ReadFile(fh, buf, sizeof(buf)-1, &rd, nullptr);
    CloseHandle(fh);
    buf[rd] = 0;
    // parse: username\nplan\ndays\navatar_url
    char *p = buf;
    char *nl;
    auto nextline = [&](char *dst, int dlen) {
        nl = strchr(p, '\n');
        if (nl) { int n = (int)(nl-p); if(n>=dlen) n=dlen-1;
            strncpy_s(dst, dlen, p, n); dst[n]=0; p = nl+1; }
    };
    nextline(g_user_name,     sizeof(g_user_name));
    nextline(g_user_plan,     sizeof(g_user_plan));
    char days_s[16] = {}; nextline(days_s, sizeof(days_s));
    g_user_days = atoi(days_s);
    nextline(g_user_avatar_url, sizeof(g_user_avatar_url));

    // Try to download avatar (CDN URL, usually https://cdn.discordapp.com/...)
    if (g_user_avatar_url[0] && g_device) {
        wchar_t urlw[512] = {};
        MultiByteToWideChar(CP_UTF8, 0, g_user_avatar_url, -1, urlw, 512);
        // Use WinHTTP to fetch
        HINTERNET s = WinHttpOpen(L"BrasaOverlay/1.0",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, 0, 0, 0);
        if (s) {
            URL_COMPONENTS uc{}; uc.dwStructSize=sizeof(uc);
            wchar_t host[128]={}, upath[512]={};
            uc.lpszHostName=host; uc.dwHostNameLength=_countof(host);
            uc.lpszUrlPath=upath; uc.dwUrlPathLength=_countof(upath);
            WinHttpCrackUrl(urlw, 0, 0, &uc);
            HINTERNET c = WinHttpConnect(s, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
            std::vector<BYTE> data;
            if (c) {
                HINTERNET q = WinHttpOpenRequest(c, L"GET", upath, nullptr, 0,
                    WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
                if (q && WinHttpSendRequest(q,0,0,nullptr,0,0,0) &&
                    WinHttpReceiveResponse(q,nullptr)) {
                    DWORD av=0;
                    while (WinHttpQueryDataAvailable(q,&av) && av>0) {
                        DWORD rd2=0; size_t off=data.size(); data.resize(off+av);
                        WinHttpReadData(q, data.data()+off, av, &rd2); data.resize(off+rd2);
                    }
                }
                if (q) WinHttpCloseHandle(q);
                WinHttpCloseHandle(c);
            }
            WinHttpCloseHandle(s);
            if (!data.empty())
                wic_bytes_to_srv(data, &g_user_avatar_srv, g_user_avatar_w, g_user_avatar_h);
        }
    }
}

void set_red_theme() {
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowRounding = 10.0f; s.ChildRounding = 8.0f;
    s.FrameRounding = 5.0f; s.PopupRounding = 7.0f;
    s.ScrollbarRounding = 5.0f; s.GrabRounding = 5.0f;
    s.WindowPadding = ImVec2(13, 11); s.FramePadding = ImVec2(8, 5);
    s.ItemSpacing = ImVec2(8, 6);
    ImVec4 *c = s.Colors;
    c[ImGuiCol_Text] = ImVec4(0.94f,0.93f,0.92f,1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.55f,0.53f,0.54f,1.00f);
    c[ImGuiCol_WindowBg] = ImVec4(0.055f,0.055f,0.065f,0.99f);
    c[ImGuiCol_ChildBg] = ImVec4(0.085f,0.085f,0.10f,1.00f);
    c[ImGuiCol_PopupBg] = ImVec4(0.09f,0.085f,0.095f,1.00f);
    c[ImGuiCol_Border] = ImVec4(0.78f,0.06f,0.12f,0.92f);
    c[ImGuiCol_FrameBg] = ImVec4(0.14f,0.14f,0.16f,1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.25f,0.10f,0.12f,1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.34f,0.08f,0.12f,1.00f);
    c[ImGuiCol_CheckMark] = ImVec4(1.00f,0.10f,0.18f,1.00f);
    c[ImGuiCol_SliderGrab] = ImVec4(0.83f,0.08f,0.15f,1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(1.00f,0.16f,0.23f,1.00f);
    c[ImGuiCol_Button] = ImVec4(0.18f,0.17f,0.19f,1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.38f,0.07f,0.12f,1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.65f,0.04f,0.10f,1.00f);
    c[ImGuiCol_Header] = ImVec4(0.32f,0.06f,0.10f,0.72f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.48f,0.07f,0.12f,0.90f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.68f,0.04f,0.11f,0.95f);
    c[ImGuiCol_Tab] = ImVec4(0.13f,0.13f,0.15f,1.00f);
    c[ImGuiCol_TabHovered] = ImVec4(0.43f,0.06f,0.11f,1.00f);
    c[ImGuiCol_TabSelected] = ImVec4(0.30f,0.055f,0.085f,1.00f);
    c[ImGuiCol_TabSelectedOverline] = ImVec4(0.95f,0.06f,0.14f,1.00f);
    c[ImGuiCol_TitleBg] = ImVec4(0.075f,0.075f,0.085f,1.00f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.11f,0.085f,0.095f,1.00f);
    c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.075f,0.075f,0.085f,0.85f);
}

void evaluate_gates(float age_ms) {
    g_gates.age_ms = age_ms;
    if (!g_have_actor_state) { g_gates.g1 = g_gates.g2 = g_gates.g3 = g_gates.g4 = g_gates.g6 = g_gates.g7 = false; return; }
    const ActorStateTable &s = g_actor_state;
    g_gates.entity_count = s.entity_count;
    g_gates.screen_w = s.screen_w; g_gates.screen_h = s.screen_h;
    g_gates.camera_addr = g_camera_addr; g_gates.camera_klass = g_camera_klass;
    g_gates.fov = s.fov_y; g_gates.fov_source = s.fov_source;
    if(g_camera_snapshot.valid) {
        g_gates.fov=g_camera_snapshot.fov_y;
        g_gates.fov_source=g_camera_snapshot.fov_source;
    }
    g_gates.norms[0] = norm(s.cam_fwd); g_gates.norms[1] = norm(s.cam_right); g_gates.norms[2] = norm(s.cam_up);
    g_gates.dots[0] = fabsf(dot(s.cam_fwd,s.cam_right));
    g_gates.dots[1] = fabsf(dot(s.cam_fwd,s.cam_up));
    g_gates.dots[2] = fabsf(dot(s.cam_right,s.cam_up));
    const bool aligned = g_study2_camera.valid ||
        (g_camera_addr && !(g_camera_addr & 7) && g_camera_klass);
    g_gates.g1 = aligned &&
        g_gates.norms[0] >= 0.99f && g_gates.norms[0] <= 1.01f &&
        g_gates.norms[1] >= 0.99f && g_gates.norms[1] <= 1.01f &&
        g_gates.norms[2] >= 0.99f && g_gates.norms[2] <= 1.01f &&
        g_gates.dots[0] < 0.05f && g_gates.dots[1] < 0.05f && g_gates.dots[2] < 0.05f;
    g_gates.g2 = g_gates.fov_source != 0 &&
        isfinite(g_gates.fov) && g_gates.fov >= 5.0f &&
        g_gates.fov <= 120.0f;
    Vec3 local_anchor=s.local_pos;
    local_anchor.y+=1.80f;
    Projection self{};
    const bool self_ok = s.has_local && project(local_anchor, self);
    g_gates.self_x = self_ok ? self.x : -1.0f;
    g_gates.self_y = self_ok ? self.y : -1.0f;
    g_gates.g3 = self_ok && self.x >= 0.30f*s.screen_w && self.x <= 0.70f*s.screen_w &&
        self.y >= 0.30f*s.screen_h && self.y <= 0.70f*s.screen_h;
    const DrawCamera &camera=g_draw_camera.valid?g_draw_camera:DrawCamera{
        s.cam_pos,s.cam_fwd,s.cam_right,s.cam_up,s.fov_y,0.0f,true,false};
    Vec3 ahead = add(camera.pos, scale(camera.forward, 15.0f));
    Vec3 behind = sub(camera.pos, scale(camera.forward, 15.0f));
    Projection ahead_screen{}, behind_screen{};
    const bool ahead_projection = project(ahead, ahead_screen);
    const bool behind_projection = project(behind, behind_screen);
    g_gates.ahead_x = ahead_projection ? ahead_screen.x : -1.0f;
    g_gates.ahead_y = ahead_projection ? ahead_screen.y : -1.0f;
    const bool ahead_on = ahead_projection && ahead_screen.x >= 0 && ahead_screen.x <= s.screen_w &&
        ahead_screen.y >= 0 && ahead_screen.y <= s.screen_h;
    g_gates.g4 = ahead_on && !behind_projection;
    g_gates.g5 = g_alpha_enabled && g_overlay_presented && g_swapchain && g_rtv;

    g_gates.g6 = false; g_gates.scale_near = g_gates.scale_far = 0;
    bool found_pair = false;
    BoxProjection boxes[ESP_ACTOR_CAPACITY];
    bool valid[ESP_ACTOR_CAPACITY] = {};
    const uint32_t count = std::min(s.entity_count, ESP_ACTOR_CAPACITY);
    for (uint32_t i=0;i<count;i++)
        valid[i] = project_entity_box(i,s.e[i].pos,boxes[i]);
    for (uint32_t i=0;i<count && !found_pair;i++) if (valid[i]) {
        for (uint32_t j=0;j<count;j++) if (valid[j] && boxes[i].depth < boxes[j].depth &&
            boxes[i].height > boxes[j].height) {
            g_gates.scale_near = boxes[i].height;
            g_gates.scale_far = boxes[j].height;
            found_pair = true; break;
        }
    }
    g_gates.g6 = count >= 3 && found_pair;
    g_gates.fps = g_fps;
    g_gates.g7 = count >= 30 && g_fps >= 60.0f && age_ms < 50.0f;

    const PoseDictionaryStats &sk=g_copy.skeleton;
    g_gates.s1=sk.entities_updater&&sk.view_dictionary&&sk.view_count;
    g_gates.s2=sk.views_seen&&
        100u*sk.animation_valid>=90u*sk.views_seen&&
        100u*sk.refs_valid>=90u*sk.views_seen;
    g_gates.s3=sk.pointer_checks&&
        100u*sk.pointer_passes>=95u*sk.pointer_checks;
    g_gates.s4=sk.best_joint_count>=12&&sk.head_mapped;
    g_gates.s5=sk.chains_checked&&sk.chains_valid==sk.chains_checked;
    g_gates.s6_heads=g_gates.s6_heads_in_box=0;
    for(uint32_t i=0;i<count;i++) {
        const PoseRig &bones=g_copy.bones[i];
        if(!valid[i]||bones.fallback||!s.e[i].has_head) continue;
        Projection head{};
        if(!project(s.e[i].head,head)) continue;
        g_gates.s6_heads++;
        if(head.y>=boxes[i].top&&head.y<=boxes[i].top+boxes[i].height/3.0f)
            g_gates.s6_heads_in_box++;
    }
    g_gates.s6=g_gates.s6_heads&&
        g_gates.s6_heads_in_box==g_gates.s6_heads;
    g_gates.s7_head_x=g_gates.s7_head_y=-1;
    g_gates.s7=false;
    for(uint32_t i=0;i<count;i++) {
        if(!s.e[i].is_local||!s.e[i].has_head||g_copy.bones[i].fallback) continue;
        Projection head{};
        if(!project(s.e[i].head,head)) continue;
        g_gates.s7_head_x=head.x; g_gates.s7_head_y=head.y;
        g_gates.s7=head.x>=0.30f*s.screen_w&&head.x<=0.70f*s.screen_w&&
            head.y>=0.30f*s.screen_h&&head.y<=0.70f*s.screen_h;
        break;
    }
    g_gates.s8=g_skeleton&&count>=30&&g_fps>=60.0f;
}

void write_evidence() {
    FILE *f = nullptr;
    if (fopen_s(&f, "recon/stage21/OVERLAY_EVIDENCE.md", "wb") || !f) return;
    fprintf(f, "# ROB RUN external ESP overlay evidence\n\n");
    fprintf(f, "Read-only in-process reader. Screen: %ux%u. Entities: %u. actor state age: %.3f ms.\n\n",
        g_gates.screen_w,g_gates.screen_h,g_gates.entity_count,g_gates.age_ms);
    fprintf(f, "- Camera instance=0x%llX klass=0x%llX; position=(%.6f,%.6f,%.6f).\n",
        (unsigned long long)g_camera_addr,(unsigned long long)g_camera_klass,
        g_actor_state.cam_pos.x,g_actor_state.cam_pos.y,g_actor_state.cam_pos.z);
    fprintf(f, "- Basis raw: forward=(%.6f,%.6f,%.6f), right=(%.6f,%.6f,%.6f), up=(%.6f,%.6f,%.6f).\n",
        g_actor_state.cam_fwd.x,g_actor_state.cam_fwd.y,g_actor_state.cam_fwd.z,
        g_actor_state.cam_right.x,g_actor_state.cam_right.y,g_actor_state.cam_right.z,
        g_actor_state.cam_up.x,g_actor_state.cam_up.y,g_actor_state.cam_up.z);
    fprintf(f, "- Basis norms=(%.6f, %.6f, %.6f), dots=(%.6f, %.6f, %.6f).\n",
        g_gates.norms[0],g_gates.norms[1],g_gates.norms[2],
        g_gates.dots[0],g_gates.dots[1],g_gates.dots[2]);
    fprintf(f, "- FOV=%.3f degrees, fov_source=%d%s; updater=0x%llX brain=0x%llX Dutch=%.4f CorrectedOrientation=(%.5f,%.5f,%.5f,%.5f).\n\n",
        g_gates.fov,g_gates.fov_source,g_gates.fov_source==3?" DEGRADED":"",
        (unsigned long long)g_updater_addr,(unsigned long long)g_brain_addr,
        g_brain_dutch,g_brain_raw[0],g_brain_raw[1],g_brain_raw[2],g_brain_raw[3]);
    fprintf(f, "| Gate | Result | Evidence |\n|---|---|---|\n");
    fprintf(f, "| G1 camera | %s | address=0x%llX aligned=%s pos_nonzero=%s norms=(%.5f,%.5f,%.5f) dots=(%.5f,%.5f,%.5f) |\n",
        g_gates.g1?"PASS":"FAIL",(unsigned long long)g_camera_addr,
        (g_camera_addr && !(g_camera_addr&7))?"yes":"no",norm(g_actor_state.cam_pos)>0.001f?"yes":"no",
        g_gates.norms[0],g_gates.norms[1],g_gates.norms[2],g_gates.dots[0],g_gates.dots[1],g_gates.dots[2]);
    fprintf(f, "| G2 FOV | %s | %.3f degrees, fov_source=%d%s |\n",g_gates.g2?"PASS":"FAIL",
        g_gates.fov,g_gates.fov_source,g_gates.fov_source==3?" DEGRADED":"");
    fprintf(f, "| G3 local projection | %s | transform root=(%.6f,%.6f,%.6f), head anchor=(%.6f,%.6f,%.6f), screen=(%.2f,%.2f), central bounds=[%.1f..%.1f]x[%.1f..%.1f] |\n",
        g_gates.g3?"PASS":"FAIL",g_actor_state.local_pos.x,g_actor_state.local_pos.y,g_actor_state.local_pos.z,
        g_actor_state.local_pos.x,g_actor_state.local_pos.y+1.80f,g_actor_state.local_pos.z,
        g_gates.self_x,g_gates.self_y,0.30f*g_gates.screen_w,0.70f*g_gates.screen_w,
        0.30f*g_gates.screen_h,0.70f*g_gates.screen_h);
    Projection root_screen{};
    const bool root_ok=project(g_actor_state.local_pos,root_screen);
    Vec3 local_torso=g_actor_state.local_pos; local_torso.y+=0.90f;
    Vec3 local_head=g_actor_state.local_pos; local_head.y+=1.80f;
    Projection torso_screen{},head_screen{};
    const bool torso_ok=project(local_torso,torso_screen);
    const bool head_ok=project(local_head,head_screen);
    fprintf(f, "- G3 anchor diagnostic: root=(%s%.2f,%.2f); torso +0.90m=(%s%.2f,%.2f); head +1.80m=(%s%.2f,%.2f).\n",
        root_ok?"":"rejected ",root_ok?root_screen.x:-1.0f,root_ok?root_screen.y:-1.0f,
        torso_ok?"":"rejected ",torso_ok?torso_screen.x:-1.0f,
        torso_ok?torso_screen.y:-1.0f,head_ok?"":"rejected ",head_ok?head_screen.x:-1.0f,
        head_ok?head_screen.y:-1.0f);
    fprintf(f, "| G4 projection sanity | %s | ahead=(%.2f,%.2f) at 15m; behind rejected=%s |\n",
        g_gates.g4?"PASS":"FAIL",g_gates.ahead_x,g_gates.ahead_y,g_gates.g4?"yes":"no");
    fprintf(f, "| G5 overlay | %s | D3D11 composition swapchain=%s alpha=%s frame_presented=%s |\n",
        g_gates.g5?"PASS":"FAIL",g_swapchain?"yes":"no",g_alpha_enabled?"yes":"no",
        g_overlay_presented?"yes":"no");
    fprintf(f, "- Current projected boxes submitted to ImGui draw list: %u.\n",g_boxes_drawn);
    fprintf(f, "| G6 scaling | %s | nearer height=%.2f px, farther height=%.2f px, entities=%u |\n",
        g_gates.g6?"PASS":"FAIL",g_gates.scale_near,g_gates.scale_far,g_gates.entity_count);
    fprintf(f, "| G7 performance | %s | FPS=%.2f, entities=%u, actor state age=%.3f ms (<50 required) |\n\n",
        g_gates.g7?"PASS":"FAIL",g_gates.fps,g_gates.entity_count,g_gates.age_ms);
    fprintf(f, "## First projected entities\n\n| Address | World (x,y,z) | Screen (x,y) |\n|---|---|---|\n");
    for (const auto &r : g_first_projected)
        fprintf(f,"| 0x%llX | (%.5f, %.5f, %.5f) | (%.2f, %.2f) |\n",
            (unsigned long long)r.addr,r.world.x,r.world.y,r.world.z,r.screen.x,r.screen.y);
    fclose(f);
}

void write_skeleton_evidence() {
    static const char *joint_names[study2::kJointCount]={
        "M_spine_1_jnt","M_spine_2_jnt","M_spine_3_jnt","M_neck_jnt",
        "M_head_1_jnt","M_head_2_jnt","L_arm_0_jnt","L_arm_1_jnt",
        "L_arm_2_jnt","L_arm_3_jnt","R_arm_0_jnt","R_arm_1_jnt",
        "R_arm_2_jnt","R_arm_3_jnt","L_leg_1_jnt","L_leg_2_jnt",
        "L_leg_3_jnt","L_foot_1_jnt","R_leg_1_jnt","R_leg_2_jnt",
        "R_leg_3_jnt","R_foot_1_jnt"};
    const PoseDictionaryStats &s=g_copy.skeleton;
    ImVec2 screen{};
    bool projected=s.trace_entity&&study2::Project(g_study2_camera,
        study2::Vec3{s.trace_head_world.x,s.trace_head_world.y,
            s.trace_head_world.z},screen);
    FILE *f=nullptr;
    if(fopen_s(&f,"recon/stage21/SKELETON_EVIDENCE.md","wb")||!f) return;
    fprintf(f,"# Rob Run Stage 2 skeleton evidence\n\n");
    fprintf(f,"ActorStateTable version=%u, entities=%u, overlay FPS=%.2f, screen=%ux%u.\n\n",
        g_actor_state.version,g_actor_state.entity_count,g_fps,g_actor_state.screen_w,
        g_actor_state.screen_h);
    fprintf(f,"## Runtime path\n\n");
    if(s.battle_updater)
        fprintf(f,"- BattleModel=0x%llX; BattleUpdater=0x%llX -> +0x90 BattleEntitiesUpdater=0x%llX -> +0x110 view dictionary=0x%llX.\n",
            (unsigned long long)s.battle_model,(unsigned long long)s.battle_updater,
            (unsigned long long)s.entities_updater,(unsigned long long)s.view_dictionary);
    else
        fprintf(f,"- BattleModel=0x%llX; directly validated BattleEntitiesUpdater=0x%llX -> +0x110 view dictionary=0x%llX (parent BattleUpdater unresolved).\n",
            (unsigned long long)s.battle_model,
            (unsigned long long)s.entities_updater,
            (unsigned long long)s.view_dictionary);
    fprintf(f,"- View dictionary count=%u; model dictionary count=%u; views sampled=%u.\n",
        s.view_count,s.model_count,s.views_seen);
    fprintf(f,"- Head trace: entity=0x%llX, view=0x%llX -> animation=0x%llX -> head refs=0x%llX, torso refs=0x%llX.\n",
        (unsigned long long)s.trace_entity,(unsigned long long)s.trace_view,
        (unsigned long long)s.trace_animation,(unsigned long long)s.trace_head_ref,
        (unsigned long long)s.trace_torso_ref);
    fprintf(f,"- Managed Transform slots: head+0x28=0x%llX, head+0x20=0x%llX, torso+0x30=0x%llX, torso+0x28=0x%llX, torso+0x20=0x%llX.\n",
        (unsigned long long)s.trace_managed_transform[0],
        (unsigned long long)s.trace_managed_transform[1],
        (unsigned long long)s.trace_managed_transform[2],
        (unsigned long long)s.trace_managed_transform[3],
        (unsigned long long)s.trace_managed_transform[4]);
    fprintf(f,"- Native Transform pointers: 0x%llX, 0x%llX, 0x%llX, 0x%llX, 0x%llX. Selected hierarchy=0x%llX; head native=0x%llX index=%d.\n\n",
        (unsigned long long)s.trace_native_transform[0],
        (unsigned long long)s.trace_native_transform[1],
        (unsigned long long)s.trace_native_transform[2],
        (unsigned long long)s.trace_native_transform[3],
        (unsigned long long)s.trace_native_transform[4],
        (unsigned long long)s.trace_hierarchy,
        (unsigned long long)s.trace_head_native,s.trace_head_index);
    fprintf(f,"## Gates\n\n| Gate | Result | Measured evidence |\n|---|---|---|\n");
    uint32_t delta=s.view_count>s.model_count?s.view_count-s.model_count:
        s.model_count-s.view_count;
    uint32_t anim_pct=s.views_seen?100u*s.animation_valid/s.views_seen:0;
    uint32_t refs_pct=s.views_seen?100u*s.refs_valid/s.views_seen:0;
    uint32_t pointer_pct=s.pointer_checks?100u*s.pointer_passes/s.pointer_checks:0;
    fprintf(f,"| S1 updater chain | %s | BattleUpdater=0x%llX, validated EntitiesUpdater=0x%llX, view dictionary=0x%llX, view=%u model=%u delta=%u (count delta is diagnostic; exact runtime dictionaries differ) |\n",
        g_gates.s1?"PASS":"FAIL",(unsigned long long)s.battle_updater,
        (unsigned long long)s.entities_updater,(unsigned long long)s.view_dictionary,
        s.view_count,s.model_count,delta);
    fprintf(f,"| S2 animation and refs | %s | views=%u, Animation klass=%u (%u%%), non-null head/torso=%u (%u%%), minimum 90%% |\n",
        g_gates.s2?"PASS":"FAIL",s.views_seen,s.animation_valid,anim_pct,
        s.refs_valid,refs_pct);
    fprintf(f,"| S3 index/pointer validation | %s | %u/%u passed (%u%%), minimum 95%%; checks run every writer bone refresh |\n",
        g_gates.s3?"PASS":"FAIL",s.pointer_passes,s.pointer_checks,pointer_pct);
    fprintf(f,"| S4 mapped rig | %s | best map=%u/22, head mapped=%s, mapped rigs=%u/%u |\n",
        g_gates.s4?"PASS":"FAIL",s.best_joint_count,s.head_mapped?"yes":"no",
        s.rigs_mapped,s.rigs_seen);
    fprintf(f,"| S5 chain sanity | %s | valid=%u checked=%u; head-pelvis 0.9..2.2m and mapped adjacent links 0.05..0.8m |\n",
        g_gates.s5?"PASS":"FAIL",s.chains_valid,s.chains_checked);
    fprintf(f,"| S6 head in own box | %s | %u/%u real heads project into the box top third |\n",
        g_gates.s6?"PASS":"FAIL",g_gates.s6_heads_in_box,g_gates.s6_heads);
    fprintf(f,"| S7 local head projection | %s | screen=(%.2f,%.2f), central bounds=[%.1f..%.1f]x[%.1f..%.1f] |\n",
        g_gates.s7?"PASS":"FAIL",g_gates.s7_head_x,g_gates.s7_head_y,
        0.30f*g_actor_state.screen_w,0.70f*g_actor_state.screen_w,
        0.30f*g_actor_state.screen_h,0.70f*g_actor_state.screen_h);
    fprintf(f,"| S8 performance | %s | skeleton=%s, FPS=%.2f, entities=%u (minimum 30) |\n\n",
        g_gates.s8?"PASS":"FAIL",g_skeleton?"on":"off",g_fps,
        g_actor_state.entity_count);
    fprintf(f,"## Joint map\n\n");
    for(uint32_t i=0;i<study2::kJointCount;i++)
        fprintf(f,"- %s: runtime index %d\n",joint_names[i],s.joint_index[i]);
    fprintf(f,"\n## Full head trace\n\n");
    fprintf(f,"- Entity address=0x%llX; native head=0x%llX; index=%d.\n",
        (unsigned long long)s.trace_entity,(unsigned long long)s.trace_head_native,
        s.trace_head_index);
    fprintf(f,"- World=(%.6f, %.6f, %.6f); screen=(%s%.2f, %s%.2f).\n",
        s.trace_head_world.x,s.trace_head_world.y,s.trace_head_world.z,
        projected?"":"rejected ",projected?screen.x:-1.0f,
        projected?"":"rejected ",projected?screen.y:-1.0f);
    fprintf(f,"- Hierarchy source: native Transform +0x28=hierarchy; +0x30=index; hierarchy +0x10=count, +0x18=TRS array, +0x20=parent array, +0x30=native pointer array.\n");
    fprintf(f,"- TRS composition uses 0x30-byte records; reads are chunked at 84 records; parent traversal rejects cycles, non-finite coordinates, and |position| > 100000.\n");
    fprintf(f,"- Unverified fallback poses retained for %u entities; fallback geometry is not drawn as a real skeleton.\n",
        s.fallback_count);
    fclose(f);
    uint64_t now=GetTickCount64();
    if(now-g_last_skeleton_log_ms>=2000) {
        log_line("S1=%s S2=%s S3=%s S4=%s S5=%s S6=%s S7=%s S8=%s updater=0x%llX view=0x%llX rigs=%u/%u joints=%u/22 pointer=%u/%u chains=%u/%u heads=%u/%u FPS=%.2f entities=%u trace=0x%llX index=%d world=(%.3f,%.3f,%.3f) screen=(%s%.1f,%s%.1f)",
            g_gates.s1?"PASS":"FAIL",g_gates.s2?"PASS":"FAIL",
            g_gates.s3?"PASS":"FAIL",g_gates.s4?"PASS":"FAIL",
            g_gates.s5?"PASS":"FAIL",g_gates.s6?"PASS":"FAIL",
            g_gates.s7?"PASS":"FAIL",g_gates.s8?"PASS":"FAIL",
            (unsigned long long)s.battle_updater,(unsigned long long)s.view_dictionary,
            s.rigs_mapped,s.rigs_seen,s.best_joint_count,s.pointer_passes,
            s.pointer_checks,s.chains_valid,s.chains_checked,
            g_gates.s6_heads_in_box,g_gates.s6_heads,g_fps,g_actor_state.entity_count,
            (unsigned long long)s.trace_entity,s.trace_head_index,
            s.trace_head_world.x,s.trace_head_world.y,s.trace_head_world.z,
            projected?"":"rejected ",projected?screen.x:-1.0f,
            projected?"":"rejected ",projected?screen.y:-1.0f);
        log_line("SKELETON path: BattleUpdater 0x%llX +0x90 -> updater 0x%llX +0x110 -> dict 0x%llX; view 0x%llX +0x28 -> animation 0x%llX +0x28/+0x30 -> refs 0x%llX/0x%llX; managed transforms=(0x%llX,0x%llX,0x%llX,0x%llX,0x%llX); native head=0x%llX +0x28 hierarchy=0x%llX +0x30 index=%d; head world=(%.4f,%.4f,%.4f) screen=(%s%.2f,%s%.2f).",
            (unsigned long long)s.battle_updater,
            (unsigned long long)s.entities_updater,
            (unsigned long long)s.view_dictionary,
            (unsigned long long)s.trace_view,
            (unsigned long long)s.trace_animation,
            (unsigned long long)s.trace_head_ref,
            (unsigned long long)s.trace_torso_ref,
            (unsigned long long)s.trace_managed_transform[0],
            (unsigned long long)s.trace_managed_transform[1],
            (unsigned long long)s.trace_managed_transform[2],
            (unsigned long long)s.trace_managed_transform[3],
            (unsigned long long)s.trace_managed_transform[4],
            (unsigned long long)s.trace_head_native,
            (unsigned long long)s.trace_hierarchy,s.trace_head_index,
            s.trace_head_world.x,s.trace_head_world.y,s.trace_head_world.z,
            projected?"":"rejected ",projected?screen.x:-1.0f,
            projected?"":"rejected ",projected?screen.y:-1.0f);
        g_last_skeleton_log_ms=now;
    }
}

void log_gate_state() {
    log_line("G1=%s camera=0x%llX klass=0x%llX pos=(%.4f,%.4f,%.4f) norms=(%.4f,%.4f,%.4f) dots=(%.4f,%.4f,%.4f); G2=%s fov=%.3f source=%d; G3=%s local-screen=(%.1f,%.1f) bounds=(%.1f..%.1f,%.1f..%.1f); G4=%s ahead=(%.1f,%.1f); G5=%s boxes_drawn=%u; G6=%s near/far=%.2f/%.2f; G7=%s fps=%.2f entities=%u age=%.3fms screen=%ux%u",
        g_gates.g1?"PASS":"FAIL",(unsigned long long)g_camera_addr,(unsigned long long)g_camera_klass,
        g_actor_state.cam_pos.x,g_actor_state.cam_pos.y,g_actor_state.cam_pos.z,
        g_gates.norms[0],g_gates.norms[1],g_gates.norms[2],g_gates.dots[0],g_gates.dots[1],g_gates.dots[2],
        g_gates.g2?"PASS":"FAIL",g_gates.fov,g_gates.fov_source,g_gates.g3?"PASS":"FAIL",
        g_gates.self_x,g_gates.self_y,0.30f*g_gates.screen_w,0.70f*g_gates.screen_w,
        0.30f*g_gates.screen_h,0.70f*g_gates.screen_h,g_gates.g4?"PASS":"FAIL",
        g_gates.ahead_x,g_gates.ahead_y,g_gates.g5?"PASS":"FAIL",g_boxes_drawn,g_gates.g6?"PASS":"FAIL",
        g_gates.scale_near,g_gates.scale_far,g_gates.g7?"PASS":"FAIL",g_gates.fps,
        g_gates.entity_count,g_gates.age_ms,g_gates.screen_w,g_gates.screen_h);
}

void draw_box_style(ImDrawList *dl, const BoxProjection &box, ImU32 color,
    int style, bool local, float thickness, bool fill_enabled)
{
    const ImVec2 a(box.left,box.top), b(box.right,box.bottom);
    const float width=box.right-box.left, height=box.bottom-box.top;
    const float line=std::max(0.5f,thickness)*(local?1.2f:1.0f);
    if(fill_enabled&&(style==1||style==3)) {
        ImVec4 fill=ImGui::ColorConvertU32ToFloat4(color);
        fill.w=0.20f;
        dl->AddRectFilled(a,b,ImGui::ColorConvertFloat4ToU32(fill));
    }
    if(style==0||style==1) {
        dl->AddRect(a,b,color,0.0f,0,line);
        return;
    }
    const float corner=std::max(5.0f,std::min(width,height)*0.26f);
    dl->AddLine(a,ImVec2(a.x+corner,a.y),color,line);
    dl->AddLine(a,ImVec2(a.x,a.y+corner),color,line);
    dl->AddLine(ImVec2(b.x,a.y),ImVec2(b.x-corner,a.y),color,line);
    dl->AddLine(ImVec2(b.x,a.y),ImVec2(b.x,a.y+corner),color,line);
    dl->AddLine(ImVec2(a.x,b.y),ImVec2(a.x+corner,b.y),color,line);
    dl->AddLine(ImVec2(a.x,b.y),ImVec2(a.x,b.y-corner),color,line);
    dl->AddLine(b,ImVec2(b.x-corner,b.y),color,line);
    dl->AddLine(b,ImVec2(b.x,b.y-corner),color,line);
}

void draw_skeleton(ImDrawList *dl, uint32_t index, Vec3 root,
    const BoxProjection &box, ImU32 color, bool local)
{
    if (index >= ESP_ACTOR_CAPACITY) return;
    const PoseRig &bones = g_copy.bones[index];
    if (!g_copy.pose_valid[index]||bones.fallback||bones.count < 2 ||
        bones.count > study2::kJointCount) return;
    if((bones.valid_mask&((1u<<0)|(1u<<4)))!=((1u<<0)|(1u<<4))) return;
    const Vec3 head=bones.position[0],pelvis=bones.position[4];
    const float body_dx=head.x-pelvis.x,body_dy=head.y-pelvis.y,
        body_dz=head.z-pelvis.z;
    const float body_height=sqrtf(body_dx*body_dx+body_dy*body_dy+
        body_dz*body_dz);
    if(!finite_vec(head)||!finite_vec(pelvis)||!isfinite(body_height)||
        body_height<0.35f||body_height>2.75f) return;
    if(!bones.fallback&&bones.count>4&&
        (bones.valid_mask&(1u<<4))&&finite_vec(bones.position[4]))
        root=bones.position[4];
    const float line = std::max(0.5f,g_skeleton_thickness)*(local?1.2f:1.0f);
    Projection projected[ESP_BONE_CAPACITY] = {};
    bool valid[ESP_BONE_CAPACITY] = {};
    const float width = (float)g_actor_state.screen_w;
    const float height = (float)g_actor_state.screen_h;
    const float box_width=box.right-box.left;
    const float box_height=box.bottom-box.top;
    if(!isfinite(box_width)||!isfinite(box_height)||box_width<2.0f||
        box_height<4.0f) return;
    for (uint32_t i = 0; i < bones.count; ++i)
        if ((bones.valid_mask & (1u << i))&&finite_vec(bones.position[i])) {
            Vec3 from_root={bones.position[i].x-root.x,
                bones.position[i].y-root.y,bones.position[i].z-root.z};
            const float root_distance=sqrtf(from_root.x*from_root.x+
                from_root.y*from_root.y+from_root.z*from_root.z);
            if(!isfinite(root_distance)||root_distance>3.0f) continue;
            if (project(bones.position[i], projected[i]))
                valid[i] = projected[i].x >= -width * 0.05f &&
                    projected[i].x <= width * 1.05f &&
                    projected[i].y >= -height * 0.05f &&
                    projected[i].y <= height * 1.05f;
        }
    for (uint32_t i = 0; i < bones.count; ++i) {
        if (!valid[i]) continue;
        const uint8_t parent = bones.parent[i];
        if (parent == 0xFF || parent >= bones.count || !valid[parent]) continue;
        Vec3 delta={bones.position[i].x-bones.position[parent].x,
            bones.position[i].y-bones.position[parent].y,
            bones.position[i].z-bones.position[parent].z};
        const float segment_length=sqrtf(delta.x*delta.x+delta.y*delta.y+
            delta.z*delta.z);
        const float screen_dx=projected[i].x-projected[parent].x;
        const float screen_dy=projected[i].y-projected[parent].y;
        const float screen_length=sqrtf(screen_dx*screen_dx+screen_dy*screen_dy);
        if (!isfinite(segment_length) || segment_length < 0.02f ||
            segment_length > 1.25f||!isfinite(screen_length)||
            screen_length>std::max(18.0f,box_height*0.72f)) continue;
        dl->AddLine(ImVec2(projected[parent].x,projected[parent].y),
            ImVec2(projected[i].x,projected[i].y),color,line);
    }
    if (bones.head_index < bones.count && valid[bones.head_index])
        dl->AddCircle(ImVec2(projected[bones.head_index].x,
            projected[bones.head_index].y),2.2f,color,10,line);
}

/* V1: draw text with a 1-pixel black outline for readability over any background. */
static void add_outlined_text(ImDrawList *dl, ImVec2 pos, ImU32 color,
    const char *text, float font_size = 0.0f)
{
    ImFont *font = g_esp_font?g_esp_font:ImGui::GetFont();
    const float sz = font_size > 0.0f ? font_size :
        (g_esp_font?g_esp_font_size:ImGui::GetFontSize());
    const ImU32 shadow = IM_COL32(0, 0, 0, 220);
    for (int dx = -1; dx <= 1; ++dx)
        for (int dy = -1; dy <= 1; ++dy)
            if (dx || dy)
                dl->AddText(font, sz, ImVec2(pos.x+(float)dx, pos.y+(float)dy), shadow, text);
    dl->AddText(font, sz, pos, color, text);
}

static ImU32 esp_feature_color(int feature,float fade=1.0f)
{
    if(feature<0||feature>=ESP_COLOR_COUNT) return IM_COL32(255,255,255,255);
    ImVec4 color=g_esp_feature_colors[feature];
    color.w=std::max(0.0f,std::min(1.0f,color.w*fade));
    return ImGui::ColorConvertFloat4ToU32(color);
}

static ImVec2 esp_label_position(const BoxProjection &box,ImVec2 size,
    int placement,int stack)
{
    const float gap=3.0f;
    const float step=size.y+2.0f;
    switch(placement) {
    case LABEL_BELOW:
        return ImVec2((box.left+box.right-size.x)*0.5f,
            box.bottom+gap+(float)stack*step);
    case LABEL_LEFT:
        return ImVec2(box.left-size.x-gap,
            box.top+(box.bottom-box.top-size.y)*0.5f+(float)stack*step);
    case LABEL_RIGHT:
        return ImVec2(box.right+gap,
            box.top+(box.bottom-box.top-size.y)*0.5f+(float)stack*step);
    case LABEL_ABOVE:
    default:
        return ImVec2((box.left+box.right-size.x)*0.5f,
            box.top-gap-size.y-(float)stack*step);
    }
}

/* V4: draw a vertical HP bar on the left side of an entity box. */
static void draw_hp_bar(ImDrawList *dl, const BoxProjection &box,
    float value, float maximum)
{
    if (maximum <= 0.0f) return;
    const float pct = value / maximum < 0.0f ? 0.0f :
                      value / maximum > 1.0f ? 1.0f : value / maximum;
    const float bx   = box.left - 6.0f;
    const float top  = box.top;
    const float bot  = box.bottom;
    const float barh = bot - top;
    /* background */
    dl->AddRectFilled(ImVec2(bx-1.0f, top-1.0f), ImVec2(bx+3.0f, bot+1.0f),
        IM_COL32(0, 0, 0, 180));
    /* fill Ã¢â‚¬â€ green Ã¢â€°Â¥50 %, yellow 25-50 %, red <25 % */
    const float fill_top = bot - barh * pct;
    ImU32 hp_col;
    if (pct > 0.5f)
        hp_col = IM_COL32(50, 210, 60, 255);
    else if (pct > 0.25f)
        hp_col = IM_COL32(220, 190, 40, 255);
    else
        hp_col = IM_COL32(220, 50, 40, 255);
    dl->AddRectFilled(ImVec2(bx, fill_top), ImVec2(bx+2.0f, bot), hp_col);
}

static void draw_hitbox_picker_aim2() {
    ImGui::Text(ui("CLIQUE DIRETAMENTE NO MEMBRO","CLICK DIRECTLY ON A BODY PART"));
    ImGui::Dummy(ImVec2(0,2));
    const ImVec2 origin=ImGui::GetCursorScreenPos();
    const ImVec2 avail=ImGui::GetContentRegionAvail();
    ImDrawList *dl=ImGui::GetWindowDrawList();
    const float image_h=std::max(160.0f,std::min(340.0f,avail.y-44.0f));
    const float aspect=(g_char_texture&&g_char_height)?(float)g_char_width/(float)g_char_height:0.575f;
    const float image_w=image_h*aspect;
    const ImVec2 image_min(origin.x+(avail.x-image_w)*0.5f,origin.y+5.0f);
    const ImVec2 image_max(image_min.x+image_w,image_min.y+image_h);
    if(g_char_texture)
        dl->AddImage((ImTextureID)g_char_texture,image_min,image_max,
            ImVec2(0,0),ImVec2(1,1),IM_COL32(255,255,255,240));
    ImGui::SetCursorScreenPos(image_min);
    ImGui::InvisibleButton("##HitboxPickerAim2",ImVec2(image_w,image_h));
    const bool hovered=ImGui::IsItemHovered();
    const ImVec2 mouse=ImGui::GetIO().MousePos;
    int hovered_bone=-1;
    float closest_ratio=1.0f;
    if(hovered) {
        for(int i=0;i<ESP_JOINT_CAPACITY;i++) {
            const JointPick &j=g_joint_pick_map[i];
            const ImVec2 pt(image_min.x+j.x*image_w,image_min.y+j.y*image_h);
            const float r=j.hit_radius*std::min(image_w,image_h);
            const float dx=mouse.x-pt.x,dy=mouse.y-pt.y;
            const float ratio=sqrtf(dx*dx+dy*dy)/std::max(r,1.0f);
            if(ratio<closest_ratio){closest_ratio=ratio;hovered_bone=j.bone;}
        }
    }
    if(hovered&&ImGui::IsItemClicked(ImGuiMouseButton_Left)&&hovered_bone>=0){
        g_aim2_settings.hitboxes^=(1u<<(uint32_t)hovered_bone);
        save_config();
    }
    if(hovered_bone>=0){
        for(int i=0;i<ESP_JOINT_CAPACITY;i++) if(g_joint_pick_map[i].bone==hovered_bone){
            ImGui::BeginTooltip();
            ImGui::TextUnformatted(g_language==0?g_joint_pick_map[i].pt:g_joint_pick_map[i].en);
            ImGui::EndTooltip();
            break;
        }
    }
    for(int i=0;i<ESP_JOINT_CAPACITY;i++){
        const JointPick &j=g_joint_pick_map[i];
        const ImVec2 b(image_min.x+j.x*image_w,image_min.y+j.y*image_h);
        const bool sel=(g_aim2_settings.hitboxes&(1u<<(uint32_t)j.bone))!=0;
        const bool hov=(hovered_bone==j.bone);
        if(j.parent!=255){
            for(int k=0;k<ESP_JOINT_CAPACITY;k++) if(g_joint_pick_map[k].bone==j.parent){
                const ImVec2 a(image_min.x+g_joint_pick_map[k].x*image_w,
                    image_min.y+g_joint_pick_map[k].y*image_h);
                dl->AddLine(a,b,sel?IM_COL32(255,55,75,145):IM_COL32(160,185,200,105),sel?13.0f:2.0f);
                if(sel) dl->AddLine(a,b,IM_COL32(255,67,83,245),6.0f);
                else if(hov) dl->AddLine(a,b,IM_COL32(255,170,180,235),7.0f);
                break;
            }
        }
        const float pr=j.hit_radius*std::min(image_w,image_h)*0.48f;
        if(sel){
            dl->AddCircleFilled(b,pr,IM_COL32(255,55,75,165),16);
            dl->AddCircle(b,pr,IM_COL32(255,80,95,245),16,2.0f);
        } else if(hov){
            dl->AddCircle(b,pr,IM_COL32(255,175,185,230),16,1.5f);
        }
    }
    const float footer_y=origin.y+avail.y-28.0f;
    ImGui::SetCursorScreenPos(ImVec2(origin.x,footer_y));
    int first_sel=-1;
    for(int i=0;i<ESP_JOINT_CAPACITY&&first_sel<0;i++)
        if(g_aim2_settings.hitboxes&(1u<<(uint32_t)g_joint_pick_map[i].bone)) first_sel=i;
    int safe=first_sel<0?0:first_sel;
    ImGui::TextDisabled(ui("Articulacao: %s","Joint: %s"),
        g_language==0?g_joint_pick_map[safe].pt:g_joint_pick_map[safe].en);
}

void draw_menu() {
    if(!g_menu_open) return;
    ImGui::SetNextWindowBgAlpha(0.99f);
    ImGui::SetNextWindowPos(ImVec2(24,24),ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(820,500),ImGuiCond_Always);
    if(g_focus_menu_next_frame) {
        ImGui::SetNextWindowFocus();
        g_focus_menu_next_frame=false;
    }
    ImGui::Begin("Brasa Cheats | Rob Run##BrasaMenuV2",nullptr,
        ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoResize);
    if(g_logo_texture) {
        const float logo_h=48.0f;
        const float logo_w=logo_h*(float)g_logo_width/(float)g_logo_height;
        ImGui::Image((ImTextureID)g_logo_texture,ImVec2(logo_w,logo_h));
        ImGui::SameLine(0,13.0f);
    }
    ImGui::BeginGroup();
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),"BRASA CHEATS");
    ImGui::TextDisabled(ui("ROB RUN  /  EXTERNO","ROB RUN  /  EXTERNAL"));
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowWidth()-205.0f);
    ImGui::TextColored(ImVec4(0.43f,0.30f,0.30f,1.0f),"%s",
        ui("ENTRADA RELATIVA","RELATIVE INPUT"));
    ImGui::Separator();

    static const char *box_pt[]={"Contorno","Preenchida","Cantos",
        "Cantos preenchidos"};
    static const char *box_en[]={"Outline","Filled","Corners","Filled corners"};
    if(ImGui::BeginTabBar("##BrasaTabsV2")) {
    if(ImGui::BeginTabItem(ui("Mira","Aim assist"))) {
    static const char *aim_bind_pt[]={"Botao direito","Botao esquerdo","Botao do meio","Mouse 4","Mouse 5","Shift"};
    static const char *aim_bind_en[]={"Right mouse","Left mouse","Middle mouse","Mouse 4","Mouse 5","Shift"};
    static const int aim_bind_keys[]={(int)VK_RBUTTON,(int)VK_LBUTTON,(int)VK_MBUTTON,(int)VK_XBUTTON1,(int)VK_XBUTTON2,(int)VK_SHIFT};
    ImGui::BeginChild("##AimControls",ImVec2(350,0),ImGuiChildFlags_Borders);
    ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),ui("ASSISTENCIA DE MIRA","AIM ASSIST"));
    ImGui::Separator();
    if(ImGui::Checkbox(ui("Aimbot ativo (F6)","Aimbot master (F6)"),&g_aim2_settings.enabled)) save_config();
    ImGui::TextDisabled(ui("F6 liga/desliga; segure o bind escolhido.","F6 toggles; hold the selected bind."));
    int bind_index=0;
    for(int _i=0;_i<(int)_countof(aim_bind_keys);_i++) if(aim_bind_keys[_i]==(int)g_aim2_settings.key){bind_index=_i;break;}
    if(ImGui::Combo(ui("Bind de ativacao","Activation bind"),&bind_index,
        g_language==0?aim_bind_pt:aim_bind_en,(int)_countof(aim_bind_en))) {
        g_aim2_settings.key=(uint8_t)aim_bind_keys[bind_index]; save_config();
    }
    if(ImGui::SliderInt(ui("Suavizacao (ms)","Smoothing (ms)"),&g_aim2_settings.smooth,1,20)) save_config();
    if(ImGui::SliderFloat(ui("Tamanho do FOV (px)","FOV radius (px)"),
        &g_aim2_settings.fov_deg,1.0f,90.0f,"%.1f")) save_config();
    if(ImGui::Checkbox(ui("Exibir circulo do FOV","Show FOV circle"),
        &g_aim2_settings.show_fov)) save_config();
    ImGui::Separator();
    if(ImGui::Checkbox(ui("Ignorar aliados do time","Ignore teammates"),
        &g_aim2_settings.ignore_party)) save_config();
    if(ImGui::Checkbox(ui("Ignorar membros do cla","Ignore clan"),
        &g_aim2_settings.ignore_clan)) save_config();
    if(ImGui::Checkbox(ui("Ignorar derrubados","Ignore downed"),
        &g_aim2_settings.ignore_downed)) save_config();
    if(ImGui::Checkbox(ui("Visible targets only","Visible targets only"),
        &g_aim2_settings.only_visible)) save_config();
    ImGui::TextDisabled(ui("Uses IsVisible; no separate occlusion test.",
        "Uses IsVisible; no separate occlusion test."));
    if(ImGui::Checkbox(ui("Ignorar policiais","Ignore police"),
        &g_aim2_settings.ignore_police)) save_config();
    ImGui::EndChild();
    ImGui::SameLine(0,12.0f);
    ImGui::BeginChild("##AimJointPicker",ImVec2(0,0),ImGuiChildFlags_Borders);
    draw_hitbox_picker_aim2();
    ImGui::EndChild();
    ImGui::EndTabItem();
    }
    if(ImGui::BeginTabItem("ESP")) {
            ImGui::BeginChild("##EspOptions",ImVec2(360,0),ImGuiChildFlags_Borders);
            ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),ui("ELEMENTOS NA TELA","ON-SCREEN ELEMENTS"));
            ImGui::Separator();
            if(ImGui::Checkbox(ui("Ativar ESP (F9)","Enable ESP (F9)"),&g_esp_enabled)) save_config();
            ImGui::Checkbox(ui("Caixas","Boxes"),&g_boxes);
            {
                static const char *pt[]={"Desligado","Apenas caixa","Apenas cabeca","Simples","Completo"};
                static const char *en[]={"Off","Box only","Head only","Simple","Full"};
                if(ImGui::Combo(ui("Esqueleto","Skeleton"),&g_skeleton_mode,g_language==0?pt:en,5)) save_config();
                g_skeleton=(g_skeleton_mode!=SKEL_OFF&&g_skeleton_mode!=SKEL_BOX_ONLY);
            }
            ImGui::Checkbox(ui("Nomes","Names"),&g_names); ImGui::SameLine();
            ImGui::Checkbox(ui("Distancia","Distance"),&g_distance);
            /* Weapon ESP is icon-only: there is no name label to toggle. */
            if(ImGui::Checkbox(ui("Icone da arma","Weapon icon"),&g_weapon_icons))
                save_config();
            if(ImGui::SliderFloat(ui("Tamanho do icone","Icon size"),
                &g_weapon_icon_size,8.0f,32.0f,"%.0f px")) save_config();
            ImGui::Checkbox(ui("Mostrar tombados","Show downed"),&g_show_downed);
            ImGui::Checkbox(ui("Mostrar meu personagem","Show my character"),&g_show_local);
            if(ImGui::Checkbox(ui("Mostrar estados","Show player states"),&g_show_states)) save_config();
            if(ImGui::Checkbox(ui("HUD de diagnostico (entidades/camera)",
                "Diagnostic HUD (entities/camera)"),&g_show_diagnostic_hud))
                save_config();
            if(ImGui::Checkbox(ui("Mostrar veiculos ocupados","Show vehicle state"),&g_show_vehicle_state)) save_config();
            if(ImGui::Checkbox(ui("Linha de direcao da camera","Camera view direction line"),&g_show_local_view_angles)) save_config();
            if(ImGui::Checkbox(ui("Mostrar mortos","Show dead characters"),&g_show_dead)) save_config();
            if(ImGui::Checkbox(ui("Ocultar membros do time","Hide teammates from ESP"),&g_esp_hide_teammates)) save_config();
            if(ImGui::SliderInt(ui("Alcance maximo de atores","Actor range cap"),
                &g_actor_range_cap_units,100,5000,"%d units")) save_config();
            ImGui::Separator();
            ImGui::TextDisabled(ui("PAPEIS VISIVEIS","VISIBLE ROLES"));
            if(ImGui::Checkbox(ui("Policiais##role","Police##role"),&g_show_role_cop)) save_config();
            ImGui::SameLine();
            if(ImGui::Checkbox(ui("Criminosos##role","Criminals##role"),&g_show_role_robber)) save_config();
            if(ImGui::Checkbox(ui("Cidadaos##role","Citizens##role"),&g_show_role_citizen)) save_config();
            ImGui::SameLine();
            if(ImGui::Checkbox(ui("Colonizadores##role","Settlers##role"),&g_show_role_settler)) save_config();
            if(ImGui::Checkbox(ui("Prisioneiros##role","Prisoners##role"),&g_show_role_prisoner)) save_config();
            ImGui::SameLine();
            if(ImGui::Checkbox(ui("Membros do cla##role","Clan members##role"),&g_show_role_clan_member)) save_config();
            if(ImGui::Checkbox(ui("Hubbers##role","Hubbers##role"),&g_show_role_hubber)) save_config();
            if(ImGui::Checkbox(ui("Papeis desconhecidos##role","Unknown roles##role"),&g_show_role_unknown)) save_config();
            if(ImGui::Checkbox(ui("Mostrar etiqueta do cla","Show clan label"),&g_show_clan)) save_config();
            ImGui::Separator();
            if(ImGui::Combo(ui("Estilo da caixa","Box style"),&g_box_style,g_language==0?box_pt:box_en,4)) save_config();
            if(ImGui::Checkbox(ui("Preenchimento suave","Subtle box fill"),&g_box_fill)) save_config();
            if(ImGui::Checkbox(ui("Brilho ESP","ESP Glow"),&g_glow)) save_config();
            if(g_glow) {
                if(ImGui::SliderFloat(ui("Raio do brilho","Glow radius"),&g_glow_radius,1.0f,20.0f,"%.1f")) save_config();
                if(ImGui::SliderFloat(ui("Opacidade do brilho","Glow opacity"),&g_glow_opacity,0.05f,1.0f,"%.2f")) save_config();
                if(ImGui::ColorEdit3(ui("Cor do brilho","Glow color"),(float*)&g_glow_color_v)) save_config();
            }
            if(ImGui::SliderFloat(ui("Espessura das caixas","Box thickness"),&g_box_thickness,0.5f,5.0f,"%.1f")) save_config();
            if(ImGui::SliderFloat(ui("Distancia visual (m)","Visual range (m)"),&g_esp_render_distance,50.0f,1500.0f,"%.0f m")) save_config();
            if(ImGui::SliderFloat(ui("Distancia dos ossos (m)","Skeleton range (m)"),&g_bone_detail_distance,0.0f,500.0f,"%.0f m")) save_config();
            if(ImGui::Checkbox(ui("Barras de vida","Health bars"),&g_show_health_bar)) save_config();
            if(ImGui::Checkbox(ui("Barra de colete","Armor bars"),&g_show_armor_bar)) save_config();
            if(ImGui::Checkbox(ui("Ponto na cabeca","Head dot"),&g_show_head_dot)) save_config();
            if(ImGui::Checkbox(ui("Setas fora da tela","Off-screen arrows"),&g_show_offscreen)) save_config();
            if(ImGui::SliderFloat(ui("Alcance das setas (m)","Arrow range (m)"),&g_offscreen_range,25.0f,1500.0f,"%.0f m")) save_config();
            if(ImGui::Checkbox(ui("Fallback sem esqueleto","Pose fallback"),&g_pose_fallback)) save_config();
            if(g_pose_fallback&&ImGui::SliderFloat(ui("Altura alternativa (m)","Fallback height (m)"),&g_fallback_height,0.8f,2.4f,"%.2f m")) save_config();
            if(ImGui::Checkbox(ui("Caixas adaptativas","Adaptive posture boxes"),&g_adaptive_boxes)) save_config();
            if(ImGui::SliderFloat(ui("Espessura dos ossos","Skeleton thickness"),&g_skeleton_thickness,0.5f,5.0f,"%.1f")) save_config();
            ImGui::Checkbox(ui("Cor por funcao","Color by role"),&g_role_colors);
            ImGui::SameLine(); ImGui::Checkbox(ui("Rotulo da funcao","Role label"),&g_role_labels);
            if(ImGui::Checkbox(ui("Cores individuais","Individual ESP colors"),&g_individual_esp_colors)) save_config();
            static const char *pos_pt[]={"Acima","Abaixo","Esquerda","Direita"};
            static const char *pos_en[]={"Above","Below","Left","Right"};
            const char **pos_items=g_language==0?pos_pt:pos_en;
            auto position_combo=[&](const char *pt,const char *en,int slot) {
                if(ImGui::Combo(ui(pt,en),&g_esp_label_position[slot],pos_items,4)) save_config();
            };
            position_combo("Nome: posicao","Name: position",LABEL_NAME);
            position_combo("Arma: posicao","Weapon: position",LABEL_WEAPON);
            position_combo("Distancia: posicao","Distance: position",LABEL_DISTANCE);
            {
                const char *font_label=ui("Fonte do ESP","ESP font");
                const char *preview=g_esp_font_names[
                    std::max(0,std::min(6,g_esp_font_index))];
                if(ImGui::BeginCombo(font_label,preview)) {
                    for(int i=0;i<7;i++) {
                        const bool available=i==0||g_esp_fonts[i]!=nullptr;
                        if(!available) ImGui::BeginDisabled();
                        if(ImGui::Selectable(g_esp_font_names[i],
                            g_esp_font_index==i)&&available) {
                            g_esp_font_index=i;
                            select_esp_font();
                            save_config();
                        }
                        if(!available) {
                            ImGui::SameLine();
                            ImGui::TextDisabled("%s",ui("(indisponivel)",
                                "(unavailable)"));
                            ImGui::EndDisabled();
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            if(ImGui::SliderFloat(ui("Tamanho da fonte ESP",
                "ESP font size"),&g_esp_font_size,16.0f,24.0f,"%.0f"))
                save_config();
            auto color_control=[&](const char *pt,const char *en,int feature) {
                if(ImGui::ColorEdit4(ui(pt,en),&g_esp_feature_colors[feature].x,ImGuiColorEditFlags_NoInputs)) save_config();
            };
            if(g_individual_esp_colors) {
                ImGui::Separator();
                color_control("Caixa##espbox","Box##espbox",ESP_COLOR_BOX);
                ImGui::SameLine(); color_control("Esqueleto##espskel","Skeleton##espskel",ESP_COLOR_SKELETON);
                color_control("Nome##espname","Name##espname",ESP_COLOR_NAME);
                ImGui::SameLine(); color_control("Arma##espweapon","Weapon##espweapon",ESP_COLOR_WEAPON);
                color_control("Distancia##espdist","Distance##espdist",ESP_COLOR_DISTANCE);
                ImGui::SameLine(); color_control("Tombado##espdown","Downed##espdown",ESP_COLOR_DOWNED);
            }
            if(g_role_colors) {
                if(ImGui::ColorEdit4(ui("Policial##r","Cop##r"),&g_cop_color.x,ImGuiColorEditFlags_NoInputs)) save_config();
                ImGui::SameLine(); if(ImGui::ColorEdit4(ui("Ladrao##r","Robber##r"),&g_robber_color.x,ImGuiColorEditFlags_NoInputs)) save_config();
                if(ImGui::ColorEdit4(ui("Cidadao##r","Citizen##r"),&g_citizen_color.x,ImGuiColorEditFlags_NoInputs)) save_config();
            }
            ImGui::EndChild();
            ImGui::SameLine(0,12.0f);
            ImGui::BeginChild("##EspPreview",ImVec2(0,0),ImGuiChildFlags_Borders);
            ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),ui("PREVIA NO BONECO","PREVIEW ON THE CHARACTER"));
            ImGui::TextDisabled(ui("Mesma imagem da selecao de membros","Same mannequin used by the body-part picker"));
            ImGui::Separator();
            {
                const ImVec2 avail=ImGui::GetContentRegionAvail();
                const float aspect=(g_char_texture&&g_char_height)?(float)g_char_width/(float)g_char_height:0.575f;
                float ih=std::max(170.0f,std::min(300.0f,avail.y-8.0f)),iw=ih*aspect;
                if(iw>avail.x-12.0f) { iw=std::max(90.0f,avail.x-12.0f); ih=iw/aspect; }
                const ImVec2 origin=ImGui::GetCursorScreenPos();
                const ImVec2 mn(origin.x+(avail.x-iw)*0.5f,origin.y+4.0f),mx(mn.x+iw,mn.y+ih);
                ImDrawList *dl=ImGui::GetWindowDrawList();
                if(g_char_texture) dl->AddImage((ImTextureID)g_char_texture,mn,mx,ImVec2(0,0),ImVec2(1,1),IM_COL32(255,255,255,240));
                else dl->AddText(mn,IM_COL32(230,230,230,255),ui("Imagem indisponivel","Image unavailable"));
                BoxProjection box={mn.x+iw*.205f,mn.y+ih*.015f,
                    mn.x+iw*.795f,mn.y+ih*.990f,ih,1.0f};
                if(g_boxes) dl->AddRect(ImVec2(box.left,box.top),ImVec2(box.right,box.bottom),
                    g_individual_esp_colors?esp_feature_color(ESP_COLOR_BOX):IM_COL32(180,70,90,235),0,0,1.5f);
                if(g_skeleton_mode==SKEL_FULL||g_skeleton_mode==SKEL_SIMPLE||g_skeleton_mode==SKEL_HEAD_ONLY) {
                    ImU32 c=g_individual_esp_colors?esp_feature_color(ESP_COLOR_SKELETON):IM_COL32(175,225,220,230);
                    auto point=[&](const JointPick &joint) {
                        return ImVec2(mn.x+joint.x*iw,mn.y+joint.y*ih);
                    };
                    auto parent_for=[&](uint8_t parent)->const JointPick * {
                        for(int j=0;j<ESP_JOINT_CAPACITY;j++)
                            if(g_joint_pick_map[j].bone==parent)
                                return &g_joint_pick_map[j];
                        return nullptr;
                    };
                    const float line_width=std::max(1.2f,ih/210.0f);
                    dl->PushClipRect(mn,mx,true);
                    for(int j=0;j<ESP_JOINT_CAPACITY;j++) {
                        const JointPick &joint=g_joint_pick_map[j];
                        const bool selected=false;
                        const bool draw_full=g_skeleton_mode==SKEL_FULL;
                        const bool draw_simple=g_skeleton_mode==SKEL_SIMPLE&&
                            (joint.bone==1||joint.bone==2||joint.bone==4||
                             joint.bone>=5);
                        if(joint.parent!=255&&(draw_full||draw_simple)) {
                            const JointPick *parent=parent_for(joint.parent);
                            if(parent) {
                                const ImVec2 a=point(*parent),b=point(joint);
                                const ImU32 line=selected?
                                    IM_COL32(255,70,88,245):c;
                                dl->AddLine(a,b,line,
                                    selected?line_width+0.7f:line_width);
                            }
                        }
                        if(joint.bone==0||selected) {
                            const ImVec2 center=point(joint);
                            const float radius=joint.bone==0?
                                std::max(2.0f,ih*0.009f):
                                std::max(1.5f,ih*0.006f);
                            if(selected)
                                dl->AddCircleFilled(center,radius,
                                    IM_COL32(255,55,75,185),12);
                            dl->AddCircle(center,radius,
                                selected?IM_COL32(255,75,95,245):c,12,
                                selected?1.4f:1.0f);
                        }
                    }
                    dl->PopClipRect();
                }
                int stack[4]={0,0,0,0};
                auto label=[&](int slot,const char *text,int feature,ImU32 fallback) {
                    ImVec2 size=esp_text_size(text);
                    int place=std::max(0,std::min(3,g_esp_label_position[slot]));
                    ImVec2 at=esp_label_position(box,size,place,stack[place]++);
                    at.x=std::max(origin.x+3.0f,std::min(at.x,origin.x+avail.x-size.x-3.0f));
                    at.y=std::max(origin.y+3.0f,std::min(at.y,origin.y+avail.y-size.y-3.0f));
                    add_outlined_text(dl,at,g_individual_esp_colors?esp_feature_color(feature):fallback,text);
                    return at;
                };
                if(g_names) label(LABEL_NAME,"Maciota",ESP_COLOR_NAME,IM_COL32(245,235,255,245));
                if(g_weapons||g_weapon_icons) {
                    const ImU32 weapon_preview_color=g_individual_esp_colors?
                        esp_feature_color(ESP_COLOR_WEAPON):IM_COL32(225,215,240,230);
                    if(g_weapon_icons) {
                        /* Icon only, placed exactly where the ESP row would be. */
                        const float preview_h=std::max(8.0f,
                            std::min(32.0f,g_weapon_icon_size));
                        const float preview_w=study2::WeaponIconWidth(
                            "KL-545",preview_h);
                        const int place=std::max(0,std::min(3,
                            g_esp_label_position[LABEL_WEAPON]));
                        ImVec2 at=esp_label_position(box,
                            ImVec2(preview_w,preview_h),place,stack[place]++);
                        at.x=std::max(origin.x+3.0f,std::min(at.x,
                            origin.x+avail.x-preview_w-3.0f));
                        at.y=std::max(origin.y+3.0f,std::min(at.y,
                            origin.y+avail.y-preview_h-3.0f));
                        study2::DrawWeaponIconPreview(dl,at,preview_h,
                            "KL-545",weapon_preview_color);
                    }
                }
                if(g_distance) label(LABEL_DISTANCE,"18m",ESP_COLOR_DISTANCE,IM_COL32(235,225,245,230));
                ImGui::Dummy(ImVec2(avail.x,ih+14.0f));
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if(ImGui::BeginTabItem(ui("Mundo","World"))) {
            static const char *world_pt[10]={
                "Containers","Acessos","Loot","Loot de veiculo",
                "Portas","Veiculos","Carros","Helicopteros","Carga","Granadas"};
            static const char *world_en[10]={
                "Containers","Access entities","Loot","Vehicle loot",
                "Doors","Vehicles","Cars","Helicopters","Cargo","Grenades"};
            ImGui::BeginChild("##MundoLeft",ImVec2(360,0),ImGuiChildFlags_Borders);
            ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),
                ui("ELEMENTOS DO MUNDO","WORLD ELEMENTS"));
            ImGui::Separator();
            if(ImGui::Checkbox(ui("Ativar ESP de mundo","Enable world ESP"),
                &g_ground_items_enabled)) save_config();
            if(ImGui::SliderFloat(ui("Alcance (m)","Range (m)"),
                &g_world_range_m,25.0f,2000.0f,"%.0f m")) save_config();
            if(ImGui::Checkbox(ui("Rotulos","Labels"),&g_world_show_labels)) save_config();
            if(ImGui::Checkbox(ui("Distancias","Distances"),&g_world_show_distance)) save_config();
            ImGui::Separator();
            for(int layer=0;layer<10;layer++) {
                ImGui::PushID(200+layer);
                if(ImGui::Checkbox(g_language==0?world_pt[layer]:world_en[layer],
                    &g_study2_world_layers[layer])) save_config();
                if((layer&1)==0) ImGui::SameLine();
                ImGui::PopID();
            }
            ImGui::EndChild();
            ImGui::SameLine(0,12.0f);
            ImGui::BeginChild("##MundoRight",ImVec2(0,0),ImGuiChildFlags_Borders);
            ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),
                ui("MARCADORES","MARKERS"));
            ImGui::Separator();
            static const char *marker_style_pt[]={"Circulo","Quadrado","Losango"};
            static const char *marker_style_en[]={"Circle","Square","Diamond"};
            if(ImGui::Combo(ui("Estilo","Style"),
                &g_world_marker_style,
                g_language==0?marker_style_pt:marker_style_en,3)) save_config();
            if(ImGui::SliderFloat(ui("Tamanho (px)","Size (px)"),
                &g_world_marker_size,2.0f,16.0f,"%.1f")) save_config();
            if(ImGui::SliderFloat(ui("Espessura","Thickness"),
                &g_world_marker_thickness,0.5f,5.0f,"%.1f")) save_config();
            ImGui::Separator();
            ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),
                ui("COBERTURA","COVERAGE"));
            if(ImGui::Checkbox(ui("Mostrar contadores","Show counters"),
                &g_world_coverage)) save_config();
            if(g_world_coverage) {
                ImGui::BeginChild("##MundoCoverage",ImVec2(0,120),
                    ImGuiChildFlags_Borders);
                for(int layer=0;layer<10;layer++) {
                    const Study2WorldLayerStats &stats=
                        g_copy.study2_world_stats[layer];
                    ImGui::Text("%s: %u/%u (%u)",
                        g_language==0?world_pt[layer]:world_en[layer],
                        (unsigned)stats.positioned_markers,
                        (unsigned)stats.entry_count,
                        (unsigned)stats.scan_cursor);
                }
                ImGui::EndChild();
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        if(ImGui::BeginTabItem(ui("Configuracoes","Settings"))) {
            ImGui::BeginChild("##ConfigLanguage",ImVec2(360,0),
                ImGuiChildFlags_Borders);
            ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),
                ui("PREFERENCIAS","PREFERENCES"));
            ImGui::Separator();
            const char *languages[]={"Portugues","English"};
            ImGui::Combo(ui("Idioma","Language"),&g_language,languages,2);
            static const char *camera_modes_pt[]={"Legado","Nativo"};
            static const char *camera_modes_en[]={"Legacy","Native"};
            if(ImGui::Combo(ui("Modo da camera","Camera mode"),&g_camera_mode,
                g_language==0?camera_modes_pt:camera_modes_en,2)) save_config();
            g_cam_extrap=0;
            ImGui::TextDisabled(ui("Extrapolacao da camera: 0 (desativada)",
                "Camera extrapolation: 0 (off)"));
            ImGui::TextWrapped(ui(
                "Legado usa a base publicada; nativo usa a orientacao validada da camera. A extrapolacao fica desativada.",
                "Legacy uses the published basis; Native uses the validated camera orientation. Extrapolation stays off."));
            ImGui::TextWrapped(ui(
                "As opcoes sao salvas em RobRunESP.ini, ao lado do programa.",
                "Settings are saved to RobRunESP.ini beside the program."));
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),
                ui("MINHA CONTA","MY ACCOUNT"));
            ImGui::Spacing();
            if(g_user_avatar_srv) {
                ImGui::Image((ImTextureID)(intptr_t)g_user_avatar_srv,
                    ImVec2(52.0f,52.0f));
                ImGui::SameLine(0,10.0f);
            }
            ImGui::BeginGroup();
            if(g_user_name[0]) ImGui::TextUnformatted(g_user_name);
            else ImGui::TextDisabled(ui("Desconhecido","Unknown"));
            if(g_user_plan[0]) ImGui::TextDisabled("Plano: %s",g_user_plan);
            if(g_language==0)
                ImGui::TextColored(ImVec4(0.30f,0.95f,0.45f,1.0f),
                    "%d dia%s restante%s",g_user_days,
                    g_user_days==1?"":"s",g_user_days==1?"":"s");
            else
                ImGui::TextColored(ImVec4(0.30f,0.95f,0.45f,1.0f),
                    "%d day%s remaining",g_user_days,g_user_days==1?"":"s");
            ImGui::TextDisabled(ui("Discord ID vinculado ao cheat.",
                "Discord ID linked to the cheat."));
            ImGui::EndGroup();
            ImGui::EndChild();
            ImGui::SameLine(0,12.0f);
            ImGui::BeginChild("##ConfigActions",ImVec2(0,0),
                ImGuiChildFlags_Borders);
            ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),
                ui("CONFIGURACAO","CONFIGURATION"));
            ImGui::Separator();
            /* V10: presets */
            ImGui::Text(ui("Presets:","Presets:"));
            ImGui::SameLine();
            if(ImGui::Button("LIMPO")) {
                g_boxes=true; g_skeleton=false; g_skeleton_mode=SKEL_BOX_ONLY;
                g_names=true; g_distance=false; g_weapons=false;
                g_show_loot_markers=false;
                g_show_common=false; g_show_uncommon=false; g_show_rare=false;
                g_show_epic=false; g_show_legendary=false;
                g_role_colors=true; g_role_labels=false;
                g_esp_render_distance=250.0f;
            }
            ImGui::SameLine();
            if(ImGui::Button("COMPLETO")) {
                g_boxes=true; g_skeleton=true; g_skeleton_mode=SKEL_FULL;
                g_names=true; g_distance=true; g_weapons=true;
                g_show_loot_markers=true;
                g_show_common=true; g_show_uncommon=true; g_show_rare=true;
                g_show_epic=true; g_show_legendary=true;
                g_role_colors=true; g_role_labels=true;
                g_esp_render_distance=400.0f;
            }
            ImGui::SameLine();
            if(ImGui::Button("STREAMING")) {
                g_boxes=true; g_skeleton=false; g_skeleton_mode=SKEL_BOX_ONLY;
                g_names=false; g_distance=false; g_weapons=false;
                g_show_loot_markers=false;
                g_show_common=false; g_show_uncommon=false; g_show_rare=false;
                g_show_epic=false; g_show_legendary=false;
                g_role_colors=false; g_role_labels=false;
                g_esp_render_distance=150.0f;
            }
            ImGui::Separator();
            ImGui::Separator();
            if(ImGui::Button(ui("Salvar configuracao","Save settings"))) {
                if(save_config()) log_line("configuration saved beside candidate executable.");
                else log_line("configuration save failed; check candidate folder permissions.");
            }
            ImGui::SameLine();
            if(ImGui::Button(ui("Carregar configuracao","Load settings"))) {
                if(load_config()) log_line("configuration loaded from RobRunESP.ini.");
                else log_line("no saved RobRunESP.ini; defaults remain active.");
            }
            const char *config_status=g_config_status;
            if(g_language==0) {
                if(strstr(g_config_status,"saved")) config_status="Salvo";
                else if(strstr(g_config_status,"loaded")) config_status="Carregado";
                else if(strstr(g_config_status,"failed")) config_status="Falha ao salvar";
                else if(strstr(g_config_status,"defaults")) config_status="Padroes ativos";
                else if(strstr(g_config_status,"unavailable"))
                    config_status="Caminho indisponivel";
            }
            ImGui::Text(ui("Estado: %s","Status: %s"),config_status);
            ImGui::Separator();
            ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(0.55f,0.08f,0.08f,1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImVec4(0.72f,0.10f,0.10f,1.0f));
            if(ImGui::Button(ui("Descarregar","Unload"),ImVec2(-1,0))) {
                PostQuitMessage(0);
            }
            ImGui::PopStyleColor(2);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }
    ImGui::End();
}

static bool study2_projection_sanity()
{
    const uint64_t now=GetTickCount64();
    if(!g_study2_camera.valid||!g_study2_camera.width||
        !g_study2_camera.height||!g_study2_camera.sampled_ms||
        now<g_study2_camera.sampled_ms||
        now-g_study2_camera.sampled_ms>=1500) return false;
    const bool have_live_camera=g_camera_snapshot.valid&&
        g_camera_snapshot.sampled_ms&&
        now>=g_camera_snapshot.sampled_ms&&
        now-g_camera_snapshot.sampled_ms<1500;
    if(!have_live_camera) return false;
    const Vec3 camera_position=g_camera_snapshot.position;
    const Vec3 camera_forward=g_camera_snapshot.forward;
    if(!finite_vec(camera_position)||!finite_vec(camera_forward))
        return false;
    const Vec3 ahead=add(camera_position,scale(camera_forward,15.0f));
    const Vec3 behind=sub(camera_position,scale(camera_forward,15.0f));
    ImVec2 screen{},behind_screen{};
    if(!study2::Project(g_study2_camera,
        study2::Vec3{ahead.x,ahead.y,ahead.z},screen)||
        study2::Project(g_study2_camera,
            study2::Vec3{behind.x,behind.y,behind.z},behind_screen))
        return false;
    return screen.x>=g_study2_camera.width*0.15f&&
        screen.x<=g_study2_camera.width*0.85f&&
        screen.y>=g_study2_camera.height*0.15f&&
        screen.y<=g_study2_camera.height*0.85f;
}

static bool study2_projection_ready()
{
    /* Drawing remains bound to the persistent camera seqlock snapshot. A
       failed sample must not replace it with camera fields from ActorState. */
    return study2_projection_sanity();
}

static bool projection_gate_ready()
{
    static uint64_t ready_hold_until_ms=0;
    static uint64_t ready_session=0;
    const uint64_t now=GetTickCount64();
    const uint64_t session=g_have_actor_state?
        g_copy.skeleton.battle_model:0;
    if(session!=ready_session) {
        ready_session=session;
        ready_hold_until_ms=0;
    }
    if(study2_projection_ready()) {
        ready_hold_until_ms=now+1500;
        return true;
    }
    /* A same-session camera sample can be cleared for a frame during rebind.
       Keep the short readiness latch; a new/invalid actor session resets it. */
    return session&&now<ready_hold_until_ms;
}

static bool projection_draw_ready()
{
    static uint64_t draw_hold_until_ms=0;
    static uint64_t draw_session=0;
    const uint64_t now=GetTickCount64();
    const uint64_t session=g_have_actor_state?
        g_copy.skeleton.battle_model:0;
    if(session!=draw_session) {
        draw_session=session;
        draw_hold_until_ms=0;
    }
    if(study2_projection_sanity()) {
        draw_hold_until_ms=now+125;
        return true;
    }
    /* Bridge one or two transient camera samples, but never carry a projection
       across a battle-model change. */
    return session&&now<draw_hold_until_ms;
}

static bool live_overlay_data_ready()
{
    static uint64_t ready_hold_until_ms=0;
    static uint64_t ready_session=0;
    const uint64_t now=GetTickCount64();
    const uint64_t session=g_have_actor_state?
        g_copy.skeleton.battle_model:0;
    if(session!=ready_session) {
        ready_session=session;
        ready_hold_until_ms=0;
    }
    const bool frame_fresh=g_have_actor_state&&
        g_entity_load_state==ENTITY_LOAD_DONE&&session&&
        g_gates.age_ms>=0.0f&&g_gates.age_ms<250.0f;
    if(g_writer_has_exited) return false;
    if(frame_fresh&&projection_gate_ready()) {
        ready_hold_until_ms=now+500;
        return true;
    }
    /* Avoid flashing "pending" over a brief producer hiccup on the same map. */
    return session&&now<ready_hold_until_ms;
}

void draw_startup_popup(ImDrawList *dl) {
    static uint64_t ready_since_ms=0;
    static uint64_t no_data_since_ms=0;
    static uint64_t writer_exit_since_ms=0;
    static bool failure_latched=false;
    static int last_diag_writer_exit=-1;
    static LONG last_diag_offset_state=-999;
    static int last_diag_synchronized=-1;
    const uint64_t now=GetTickCount64();
    const uint64_t session=g_have_actor_state?g_copy.skeleton.battle_model:0;
    if(session&&session!=g_startup_session) {
        g_startup_session=session;
        ready_since_ms=0;
        g_success_toasts_queued=false;
        g_success_toasts_completed=false;
    }
    const LONG offset_state=g_live_state_ptr?InterlockedCompareExchange(
        (volatile LONG *)&g_live_state_ptr->offset_self_test_state,0,0):0;
    const bool synchronized=live_overlay_data_ready();
    if(g_writer_has_exited) {
        if(!writer_exit_since_ms) writer_exit_since_ms=now;
    } else {
        writer_exit_since_ms=0;
    }
    const uint64_t writer_exit_age_ms=writer_exit_since_ms&&
        now>=writer_exit_since_ms?now-writer_exit_since_ms:0;
    const bool writer_exit_failure=g_writer_has_exited&&
        writer_exit_age_ms>=1200;
    if(last_diag_writer_exit!=(int)g_writer_has_exited||
        last_diag_offset_state!=offset_state||
        last_diag_synchronized!=(int)synchronized) {
        log_line("[OVERLAY:TOAST:DIAG] writer_exited=%d exit_age_ms=%llu offset_state=%ld synchronized=%d session=0x%llX.",
            g_writer_has_exited?1:0,
            (unsigned long long)writer_exit_age_ms,(long)offset_state,
            synchronized?1:0,(unsigned long long)session);
        last_diag_writer_exit=g_writer_has_exited?1:0;
        last_diag_offset_state=offset_state;
        last_diag_synchronized=synchronized?1:0;
    }
    if(synchronized) {
        if(!ready_since_ms) ready_since_ms=now;
        no_data_since_ms=0;
        failure_latched=false;
    } else {
        ready_since_ms=0;
        if(!no_data_since_ms) no_data_since_ms=now;
        if(offset_state==2&&now>=no_data_since_ms&&
            now-no_data_since_ms>=5000)
            failure_latched=true;
    }
    const bool settled=synchronized&&ready_since_ms&&
        now>=ready_since_ms&&now-ready_since_ms>=500;
    /* Keep the failure latched for readiness diagnostics, but do not display
       the validation/contact-support toast over the game. */
    if(writer_exit_failure||failure_latched) return;
    const char *message=nullptr;
    bool success=false;
    if(!settled) {
        message=ui("Validando, aguarde...",
            "Validating, please wait...");
    } else if(!g_success_toasts_completed) {
        if(!g_success_toasts_queued) {
            g_success_toasts_queued=true;
            g_success_toast_started=now;
        }
        if(now-g_success_toast_started>=2400) {
            g_success_toasts_queued=false;
            g_success_toasts_completed=true;
        } else {
            message=ui("Dados do jogo sincronizados",
                "Game data synchronized");
            success=true;
        }
    }
    if(!message) return;
    float alpha=1.0f;
    if(success) {
        const uint64_t elapsed=now-g_success_toast_started;
        if(elapsed<140) alpha=(float)elapsed/140.0f;
        else if(elapsed>2000) alpha=(float)(2400-elapsed)/400.0f;
    }
    alpha=std::max(0.0f,std::min(1.0f,alpha));
    const ImVec2 text_size=ImGui::CalcTextSize(message);
    const float width=text_size.x+58.0f, height=46.0f;
    const float x=std::max(12.0f,(float)g_width-width-24.0f);
    const float y=24.0f;
    const ImU32 bg=ImGui::ColorConvertFloat4ToU32(
        ImVec4(0.045f,0.043f,0.052f,0.98f*alpha));
    const ImU32 border=ImGui::ColorConvertFloat4ToU32(
        ImVec4(success?0.16f:0.78f,success?0.56f:0.10f,
            success?0.27f:0.12f,0.98f*alpha));
    const ImU32 fg=ImGui::ColorConvertFloat4ToU32(
        ImVec4(0.95f,0.93f,0.93f,alpha));
    dl->AddRectFilled(ImVec2(x,y),ImVec2(x+width,y+height),bg,8.0f);
    dl->AddRect(ImVec2(x,y),ImVec2(x+width,y+height),border,8.0f,0,1.5f);
    dl->AddText(ImVec2(x+41.0f,y+15.0f),fg,message);
    const ImVec2 icon_center(x+20.0f,y+height*0.5f);
    if(success) {
        dl->AddLine(ImVec2(icon_center.x-6.0f,icon_center.y),
            ImVec2(icon_center.x-1.0f,icon_center.y+5.0f),border,2.6f);
        dl->AddLine(ImVec2(icon_center.x-1.0f,icon_center.y+5.0f),
            ImVec2(icon_center.x+8.0f,icon_center.y-6.0f),border,2.6f);
    } else {
        const int active=(int)((now/85u)%8u);
        for(int i=0;i<8;i++) {
            const float angle=(float)i*0.785398163f;
            const float px=icon_center.x+cosf(angle)*7.0f;
            const float py=icon_center.y+sinf(angle)*7.0f;
            const int fade=(i-active+8)%8;
            const int shade=std::max(70,235-fade*22);
            dl->AddCircleFilled(ImVec2(px,py),1.8f,
                IM_COL32(190,32,46,(int)(shade*alpha)),8);
        }
    }
}

static bool rarity_visible(uint8_t r) {
    switch(r) {
    case 1: return g_show_common;
    case 2: return g_show_uncommon;
    case 3: return g_show_rare;
    case 4: return g_show_epic;
    case 5: return g_show_legendary;
    case 6: return g_show_exotic;
    default: return false;
    }
}

static bool ground_rarity_visible(uint8_t r) {
    switch(r) {
    case 1: return g_show_common;
    case 2: return g_show_uncommon;
    case 3: return g_show_rare;
    case 4: return g_show_epic;
    case 5: return g_show_legendary;
    case 6: return g_show_exotic;
    default: return false;
    }
}

static ImVec4 ground_rarity_color(uint8_t r, uint8_t category) {
    return r>=1&&r<=6?g_loot_rarity_colors[r]:g_ground_item_colors[category];
}

static const char *ground_rarity_name(uint8_t r) {
    static const char *pt[]={"", "COMUM", "INCOMUM", "RARO", "EPICO",
        "LENDARIO", "EXOTICO"};
    static const char *en[]={"", "COMMON", "UNCOMMON", "RARE", "EPIC",
        "LEGENDARY", "EXOTIC"};
    if(r<1||r>6) return ui("LOOT DESCONHECIDO","UNKNOWN LOOT");
    return g_language==0?pt[r]:en[r];
}

static bool ground_name_is_placeholder(const char *name) {
    if(!name||!name[0]) return true;
    return _stricmp(name,"Random loot")==0||
        _stricmp(name,"Static loot")==0||
        _stricmp(name,"Loot node")==0||
        _stricmp(name,"Loot bag")==0||
        _stricmp(name,"Vehicle loot")==0;
}

static void update_study2_recoil(bool new_actor_state)
{
    if(!new_actor_state||!g_have_actor_state) return;
    study2::RecoilSettings settings{};
    settings.enabled=g_recoil_enabled;
    settings.menu_open=g_menu_open;
    settings.foreground=g_game_hwnd&&rob_run_is_foreground(g_game_hwnd);
    settings.local_ready=g_actor_state.has_local&&g_actor_state.local_addr;
    settings.primary_fire_held=(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0;
    settings.aim_locked=g_aim2_result.target_valid;
    settings.strength_percent=g_recoil_strength;
    settings.counts_per_degree=g_recoil_gain;
    settings.yaw_sign=g_recoil_yaw_sign;
    settings.pitch_sign=g_recoil_pitch_sign;
    const study2::RecoilResult result=study2::UpdateRecoil(
        g_study2_recoil_state,
        study2::Vec3{g_actor_state.cam_fwd.x,g_actor_state.cam_fwd.y,
            g_actor_state.cam_fwd.z},
        g_actor_state.cam_tick_us,settings,true);
    if(!result.apply) return;
    aimbot2::MoveRelative(result.move_x,result.move_y,
        [](const char *message) { log_line("%s",message); });
}
static bool esp_role_visible(UCHAR role,uint32_t index) {
    if(index>=ESP_ACTOR_CAPACITY) return false;
    if(g_esp_hide_teammates&&g_copy.same_party[index]) return false;
    if(role==1) return g_show_role_cop;
    if(role==2) return g_show_role_robber;
    if(role==3) return g_show_role_citizen;
    if(role==4) return g_show_role_settler;
    if(role==5) return g_show_role_prisoner;
    if(role==6) return g_show_role_clan_member;
    if(role==7) return g_show_role_hubber;
    return g_show_role_unknown;
}

static bool esp_role_known(UCHAR role)
{
    return role>=1&&role<=7;
}

static ImVec4 esp_role_color(UCHAR role)
{
    if(role==1) return g_cop_color;
    if(role==2) return g_robber_color;
    if(role==3) return g_citizen_color;
    if(role==4) return ImVec4(0.42f,0.78f,0.84f,1.0f);
    if(role==5) return ImVec4(1.0f,0.76f,0.30f,1.0f);
    if(role==6) return ImVec4(0.76f,0.48f,0.96f,1.0f);
    if(role==7) return ImVec4(0.38f,0.78f,1.0f,1.0f);
    return ImVec4(0.66f,0.34f,0.94f,1.0f);
}

static const char *esp_role_name(UCHAR role)
{
    if(role==1) return "POLICIAL";
    if(role==2) return "LADRAO";
    if(role==3) return "CIDADAO";
    if(role==4) return "COLONIZADOR";
    if(role==5) return "PRISIONEIRO";
    if(role==6) return "CLAN";
    if(role==7) return "CIVIL";
    return "";
}


#include "study2_overlay.inc"

bool initialize_window() {
    ImGui_ImplWin32_EnableDpiAwareness();
    WNDCLASSEXW wc{}; wc.cbSize=sizeof(wc); wc.lpfnWndProc=overlay_wnd_proc;
    wc.hInstance=GetModuleHandleW(nullptr); wc.lpszClassName=L"RobRunExternalOverlay";
    wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    if (!RegisterClassExW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) {
        log_line("RegisterClassExW failed win32=%lu",GetLastError()); return false;
    }
    const DWORD ex=WS_EX_NOREDIRECTIONBITMAP|WS_EX_LAYERED|
        WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW;
    g_hwnd=CreateWindowExW(ex,wc.lpszClassName,L"Brasa Cheats - Rob Run External",WS_POPUP,
        0,0,1,1,nullptr,nullptr,wc.hInstance,nullptr);
    if (!g_hwnd) { log_line("CreateWindowExW failed win32=%lu",GetLastError()); return false; }
    if (!create_device_and_composition()) return false;
    load_embedded_logo();
    load_embedded_char();
    IMGUI_CHECKVERSION(); ImGui::CreateContext();
    initialize_esp_fonts();
    set_red_theme();
    ImGuiIO &io=ImGui::GetIO(); io.IniFilename=nullptr;
    if (!ImGui_ImplWin32_Init(g_hwnd) || !ImGui_ImplDX11_Init(g_device,g_context)) {
        log_line("Dear ImGui Win32/DX11 backend init failed"); return false;
    }
    /* Weapon icons are uploaded once from the embedded RGBA data taken out of
       the game's own UI atlas. */
    weapon_icon_tex::CreateTextures(g_device);
    apply_overlay_style();
    ImGui::GetStyle().AntiAliasedLines=true;
    ImGui::GetStyle().AntiAliasedFill=true;
    apply_capture_affinity();
    ShowWindow(g_hwnd,SW_HIDE);
    log_line("Discord-first mode ready; desktop composition surface is reserved for the menu.");
    return true;
}

void update_fps() {
    LARGE_INTEGER now{}; QueryPerformanceCounter(&now);
    if (!g_frame_window_qpc) g_frame_window_qpc=now.QuadPart;
    ++g_frame_window_count;
    const int64_t elapsed=now.QuadPart-g_frame_window_qpc;
    if (elapsed>=g_qpc_frequency) {
        g_fps=(float)((double)g_frame_window_count*(double)g_qpc_frequency/(double)elapsed);
        g_frame_window_count=0; g_frame_window_qpc=now.QuadPart;
    }
}


void process_keys() {
    const bool down=(GetAsyncKeyState(VK_INSERT)&0x8000)!=0;
    if (down&&!g_insert_was_down) {
        g_menu_open=!g_menu_open;
        g_focus_menu_next_frame=g_menu_open;
        apply_overlay_style();
        log_line("menu %s; overlay mouse input %s.",
            g_menu_open?"open":"closed",g_menu_open?"enabled":"click-through");
    }
    g_insert_was_down=down;
    const bool f9_down=(GetAsyncKeyState(VK_F9)&0x8000)!=0;
    if(f9_down&&!g_f9_was_down) {
        g_esp_enabled=!g_esp_enabled;
        save_config();
        log_line("ESP %s via F9",g_esp_enabled?"enabled":"disabled");
    }
    g_f9_was_down=f9_down;
    const bool f6_down=(GetAsyncKeyState(VK_F6)&0x8000)!=0;
    if(f6_down&&!g_f6_was_down) {
        g_aim2_settings.enabled=!g_aim2_settings.enabled;
        save_config();
        log_line("Aim2 %s via F6",g_aim2_settings.enabled?"enabled":"disabled");
    }
    g_f6_was_down=f6_down;
}

DWORD WINAPI live_reader_thread_entry(LPVOID state)
{
    return (DWORD)snapshot_writer_run_inprocess(
        static_cast<LiveGameState *>(state));
}

bool start_live_reader()
{
    if(g_writer_thread) return true;
    ZeroMemory(&g_live_state,sizeof(g_live_state));
    ZeroMemory(&g_actor_state,sizeof(g_actor_state));
    ZeroMemory(&g_copy,sizeof(g_copy));
    g_have_actor_state=false;
    g_last_actor_sequence=0;
    g_actor_empty_streak=0;
    g_actor_blink_suppressed=0;
    g_actor_blink_visible=0;
    g_last_pose_sequence=0;
    g_pose_scene_epoch=-1;
    g_pose_scene_ready=0;
    g_actor_qpc=0;
    g_pose_qpc=0;
    g_writer_has_exited=false;
    g_writer_last_exit_code=0;
    g_pose_records.clear();
    g_live_state_ptr=&g_live_state;
    g_abi_ok=true;
    g_writer_thread=CreateThread(nullptr,0,live_reader_thread_entry,
        &g_live_state,0,nullptr);
    if(!g_writer_thread) {
        log_line("in-process study2-style reader start failed win32=%lu",
            GetLastError());
        strncpy_s(g_live_state.offset_self_test_reason,
            sizeof(g_live_state.offset_self_test_reason),
            "reader thread creation failed",_TRUNCATE);
        MemoryBarrier();
        InterlockedExchange((volatile LONG *)&g_live_state.offset_self_test_state,2);
        return false;
    }
    log_line("live reader started in-process; actor and pose state are kept in the overlay process.");
    return true;
}

void cleanup() {
    restore_timer_resolution();
    discord_fb_disconnect("shutdown");
    aimbot2::ShutdownInput();
    if(g_writer_thread) {
        snapshot_writer_request_stop();
        WaitForSingleObject(g_writer_thread,3000);
        CloseHandle(g_writer_thread);
        g_writer_thread=nullptr;
    }
    if (g_hwnd) SetWindowDisplayAffinity(g_hwnd,WDA_NONE);
    ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    weapon_icon_tex::DestroyTextures();
    release(g_user_avatar_srv); release(g_logo_texture); release(g_rtv); release(g_swapchain); release(g_visual); release(g_dcomp_target);
    release(g_dcomp); release(g_dxgi_device); release(g_context); release(g_device);
    if (g_hwnd) DestroyWindow(g_hwnd);
    if (g_poll_timer) CloseHandle(g_poll_timer);
    if (g_overlay_instance_mutex) CloseHandle(g_overlay_instance_mutex);
    if (g_log) {
        fclose(g_log);
        g_log=nullptr;
    }
    delete_overlay_runtime_logs();
}

bool make_diagnostic_log_path(wchar_t *out, size_t capacity,
    const wchar_t *prefix)
{
    wchar_t temp[MAX_PATH] = {};
    const DWORD temp_length = GetTempPathW((DWORD)_countof(temp), temp);
    if (!temp_length || temp_length >= _countof(temp)) return false;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const int written = swprintf_s(out, capacity,
        L"%s%s_%04u%02u%02u_%02u%02u%02u.log", temp, prefix,
        now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
        now.wSecond);
    return written > 0;
}

void log_diagnostic_environment(bool project_cwd)
{
    using RtlGetVersionFn = LONG (WINAPI *)(OSVERSIONINFOW *);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto rtl_get_version = ntdll ? reinterpret_cast<RtlGetVersionFn>(
        GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
    OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    if (rtl_get_version && rtl_get_version(&version) == 0) {
        log_line("[DIAG] os=%lu.%lu build=%lu service_pack=%ls",
            version.dwMajorVersion, version.dwMinorVersion,
            version.dwBuildNumber, version.szCSDVersion);
    } else {
        log_line("[DIAG] RtlGetVersion unavailable; win32=%lu",
            GetLastError());
    }

    SYSTEM_INFO system_info{};
    GetNativeSystemInfo(&system_info);
    const char *architecture = "unknown";
    switch (system_info.wProcessorArchitecture) {
        case PROCESSOR_ARCHITECTURE_AMD64: architecture = "x64"; break;
        case PROCESSOR_ARCHITECTURE_INTEL: architecture = "x86"; break;
        case PROCESSOR_ARCHITECTURE_ARM64: architecture = "ARM64"; break;
        case PROCESSOR_ARCHITECTURE_ARM: architecture = "ARM"; break;
    }
    log_line("[DIAG] process_bits=%u native_arch=%s page_size=%lu",
        (unsigned)(sizeof(void *) * 8), architecture,
        system_info.dwPageSize);

    BOOL elevated = FALSE;
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION elevation{};
        DWORD returned = 0;
        if (GetTokenInformation(token, TokenElevation, &elevation,
                sizeof(elevation), &returned))
            elevated = elevation.TokenIsElevated != 0;
        CloseHandle(token);
    }
    log_line("[DIAG] elevated=%s project_working_directory=%s",
        elevated ? "yes" : "no", project_cwd ? "resolved" : "unresolved");

    wchar_t executable[MAX_PATH] = {};
    wchar_t current_dir[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, executable, (DWORD)_countof(executable));
    GetCurrentDirectoryW((DWORD)_countof(current_dir), current_dir);
    char executable_utf8[MAX_PATH * 3] = {};
    char current_utf8[MAX_PATH * 3] = {};
    WideCharToMultiByte(CP_UTF8, 0, executable, -1, executable_utf8,
        (int)_countof(executable_utf8), nullptr, nullptr);
    WideCharToMultiByte(CP_UTF8, 0, current_dir, -1, current_utf8,
        (int)_countof(current_utf8), nullptr, nullptr);
    log_line("[DIAG] exe=%s", executable_utf8);
    log_line("[DIAG] cwd=%s", current_utf8);

    HANDLE high_resolution_timer = CreateWaitableTimerExW(nullptr, nullptr,
        CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    log_line("[DIAG] high_resolution_timer=%s win32=%lu",
        high_resolution_timer ? "available" : "fallback_required",
        high_resolution_timer ? 0UL : GetLastError());
    if (high_resolution_timer) CloseHandle(high_resolution_timer);
}

int run_log_only_diagnostic(bool project_cwd)
{
    g_language = 1;
    wchar_t overlay_log_path[MAX_PATH] = {};
    wchar_t writer_log_path[MAX_PATH] = {};
    if (!make_diagnostic_log_path(overlay_log_path,
            _countof(overlay_log_path), L"BrasaRobRun_Diagnostic") ||
        !make_diagnostic_log_path(writer_log_path,
            _countof(writer_log_path), L"BrasaRobRun_ReaderDetails")) {
        MessageBoxW(nullptr, L"Could not create diagnostic log paths in %TEMP%.",
            L"Reader diagnostic", MB_OK | MB_ICONERROR);
        return 2;
    }
    wcscpy_s(g_diagnostic_log_paths[0],_countof(g_diagnostic_log_paths[0]),
        overlay_log_path);
    wcscpy_s(g_diagnostic_log_paths[1],_countof(g_diagnostic_log_paths[1]),
        writer_log_path);
    if (_wfopen_s(&g_log, overlay_log_path, L"wb") != 0 || !g_log) {
        MessageBoxW(nullptr, L"Could not open the diagnostic log in %TEMP%.",
            L"Reader diagnostic", MB_OK | MB_ICONERROR);
        return 2;
    }
    if (!SetEnvironmentVariableW(L"BRASA_DIAGNOSTIC_WRITER_LOG",
            writer_log_path)) {
        log_line("[DIAG] SetEnvironmentVariableW failed win32=%lu",
            GetLastError());
    }
    FILE *writer_log_seed = nullptr;
    if (_wfopen_s(&writer_log_seed, writer_log_path, L"wb") == 0 &&
        writer_log_seed) {
        fclose(writer_log_seed);
    } else {
        log_line("[DIAG] could not pre-create reader detail log win32=%lu",
            GetLastError());
    }

    log_line("[DIAG] format=1 mode=log-only duration_seconds=90; entity markers and aim/recoil features are disabled.");
    log_line("[DIAG] overlay_log=%ls", overlay_log_path);
    log_line("[DIAG] reader_log=%ls", writer_log_path);
    log_diagnostic_environment(project_cwd);

    SetLastError(ERROR_SUCCESS);
    g_overlay_instance_mutex = CreateMutexW(nullptr, FALSE,
        L"Local\\BrasaCheats.RobRun.Stage20.Overlay");
    if (!g_overlay_instance_mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        log_line("[DIAG] another Stage20 overlay instance is already running; close it before collecting a clean trace.");
        MessageBoxW(nullptr,
            L"Close the normal overlay first, then run this diagnostic build again.",
            L"Reader diagnostic", MB_OK | MB_ICONWARNING);
        if (g_overlay_instance_mutex) CloseHandle(g_overlay_instance_mutex);
        g_overlay_instance_mutex = nullptr;
        fclose(g_log);
        g_log = nullptr;
        delete_overlay_runtime_logs();
        return 3;
    }

    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    g_qpc_frequency = frequency.QuadPart;
    MessageBoxW(nullptr,
        L"The log-only reader diagnostic will collect for 90 seconds.\n"
        L"Launch it in the same state as the failing test and leave it open until the completion message.",
        L"Reader diagnostic", MB_OK | MB_ICONINFORMATION);

    log_line("[DIAG] collection_started");
    bool writer_started = start_live_reader();
    uint64_t next_status_log_ms = 0;
    uint64_t actor_updates = 0;
    bool writer_exit_seen = false;
    bool writer_exit_code_valid = false;
    bool reader_done = false;
    const uint64_t started_ms = GetTickCount64();

    while (!reader_done&&GetTickCount64() - started_ms < 90000) {
        const uint64_t now_ms = GetTickCount64();
        if (g_writer_thread &&
            WaitForSingleObject(g_writer_thread, 0) == WAIT_OBJECT_0) {
            DWORD exit_code = 1;
            writer_exit_seen = true;
            writer_exit_code_valid = GetExitCodeThread(g_writer_thread,
                &exit_code) != FALSE;
            if (!writer_exit_code_valid) {
                const DWORD error = GetLastError();
                log_line("[DIAG] GetExitCodeThread failed win32=%lu", error);
            } else {
                g_writer_last_exit_code = exit_code;
                g_writer_has_exited = exit_code != 0;
                log_line("[DIAG] reader_exit=%lu reason=%s",
                    exit_code, reader_exit_reason(exit_code));
            }
            CloseHandle(g_writer_thread);
            g_writer_thread = nullptr;
            reader_done=true;
        }

        const bool initial_actor_update=g_live_state_ptr&&read_actor_state();
        if(g_live_state_ptr) read_camera_state();
        const bool initial_pose_update=g_live_state_ptr&&read_pose_state();
        if(initial_actor_update||initial_pose_update) merge_live_poses();
        if (initial_actor_update) {
            ++actor_updates;
            const DWORD target_pid = g_live_state_ptr->target_pid;
            log_line("[DIAG] actor_state seq=%lld pid=%lu ready=%u entities=%u local=%u screen=%ux%u fov=%.2f source=%d camera=0x%llX",
                (long long)g_last_actor_sequence, target_pid,
                g_actor_state.ready, g_actor_state.entity_count,
                g_actor_state.has_local, g_actor_state.screen_w,
                g_actor_state.screen_h, g_actor_state.fov_y,
                g_actor_state.fov_source,
                (unsigned long long)g_camera_addr);
        }

        if (now_ms >= next_status_log_ms) {
            const char *exit_status = !writer_exit_seen ? "not_seen" :
                (writer_exit_code_valid ? "known" : "unavailable");
            const char *exit_reason = writer_exit_code_valid ?
                reader_exit_reason(g_writer_last_exit_code) : "none";
            float age_ms = 1.0e9f;
            if (g_have_actor_state && g_actor_qpc && g_qpc_frequency > 0) {
                LARGE_INTEGER now_qpc{};
                QueryPerformanceCounter(&now_qpc);
                age_ms = (float)((double)(now_qpc.QuadPart - g_actor_qpc) *
                    1000.0 / (double)g_qpc_frequency);
            }
            /* Defect: the capture protocol lacked a measured camera/entity sample delta. */
            double camera_entity_delta_ms=-1.0;
            if(g_have_actor_state&&g_study2_camera.sampled_ms&&
                age_ms<1000000.0f) {
                const uint64_t tick_now=GetTickCount64();
                const double actor_sample_tick=(double)tick_now-age_ms;
                camera_entity_delta_ms=(double)g_study2_camera.sampled_ms-
                    actor_sample_tick;
            }
            const LONG64 discarded=InterlockedCompareExchange64(
                &g_discarded_seqlock_frames,0,0);
            log_line("[DIAG] heartbeat elapsed_ms=%llu reader_thread=%s started=%s exit_status=%s exit=%lu(%s) live_state=%s actor_state=%s updates=%llu age_ms=%.1f fps=%.1f camera_entity_delta_ms=%.3f discarded_frames=%lld overlay_present_interval_ms=%llu pid=%lu entities=%u abi_ok=%s",
                (unsigned long long)(now_ms - started_ms),
                g_writer_thread ? "running" : "stopped",
                writer_started ? "yes" : "no",
                exit_status,
                g_writer_last_exit_code,
                exit_reason,
                g_live_state_ptr ? "in-process" : "unavailable",
                g_have_actor_state ? "present" : "missing",
                (unsigned long long)actor_updates, age_ms,g_fps,
                camera_entity_delta_ms,(long long)discarded,
                (unsigned long long)g_overlay_present_interval_ms,
                g_live_state_ptr ? g_live_state_ptr->target_pid : 0,
                g_have_actor_state ? g_actor_state.entity_count : 0,
                g_abi_ok ? "yes" : "no");
            next_status_log_ms = now_ms + 2000;
        }
        Sleep(10);
    }

    log_line("[DIAG] collection_finished actor_updates=%llu", 
        (unsigned long long)actor_updates);
    if (g_writer_thread) {
        snapshot_writer_request_stop();
        WaitForSingleObject(g_writer_thread, 3000);
        CloseHandle(g_writer_thread);
        g_writer_thread = nullptr;
    }
    if (g_overlay_instance_mutex) {
        CloseHandle(g_overlay_instance_mutex);
        g_overlay_instance_mutex = nullptr;
    }
    fclose(g_log);
    g_log = nullptr;

    wchar_t completion[2 * MAX_PATH + 256] = {};
    swprintf_s(completion, _countof(completion),
        L"Diagnostic finished. These temporary logs will be deleted when you close this message:\n\n%s\n%s",
        overlay_log_path, writer_log_path);
    MessageBoxW(nullptr, completion, L"Reader diagnostic complete",
        MB_OK | MB_ICONINFORMATION);
    delete_overlay_runtime_logs();
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const bool project_cwd=set_project_working_directory();
    if(!project_cwd) OutputDebugStringA("Could not set project-root working directory; relative evidence/log paths may fail.\n");
#ifdef BRASA_LOG_ONLY
    return run_log_only_diagnostic(project_cwd);
#else
    // Block if any BrasaCheats stage is already running (driver is single-client)
    HANDLE stage20_mutex=OpenMutexW(SYNCHRONIZE,FALSE,
        L"Local\\BrasaCheats.RobRun.Stage20.Overlay");
    if(stage20_mutex) {
        CloseHandle(stage20_mutex);
        MessageBoxW(nullptr,
            L"Stage 20 overlay is running.\nClose it first, then launch Stage 21.",
            L"BrasaCheats Stage 21",MB_OK|MB_ICONWARNING);
        return 0;
    }
    g_overlay_instance_mutex=CreateMutexW(nullptr,FALSE,
        L"Local\\BrasaCheats.RobRun.Stage21.Overlay");
    if(!g_overlay_instance_mutex) {
        OutputDebugStringA("Could not create the Stage21 overlay instance mutex.\n");
        return 1;
    }
    if(GetLastError()==ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr,
            L"Stage 21 overlay is already running.",
            L"BrasaCheats Stage 21",MB_OK|MB_ICONWARNING);
        CloseHandle(g_overlay_instance_mutex);
        g_overlay_instance_mutex=nullptr;
        return 0;
    }
    /* phase-2 stub: --license-token <token> is accepted but ignored */
    const wchar_t *command_line=GetCommandLineW();
    if(command_line) {
        const wchar_t *tok=wcsstr(command_line,L"--license-token");
        if(tok) {
            tok+=wcslen(L"--license-token");
            while(*tok==L' ') ++tok;
            WideCharToMultiByte(CP_UTF8,0,tok,-1,g_license_token,
                sizeof(g_license_token),nullptr,nullptr);
        }
    }
    if(!initialize_overlay_log())
        fopen_s(&g_log,"recon/stage21/overlay.log","a");
    aimbot2::InitializeInput(
        [](const char *message) { log_line("%s",message); });
    wchar_t current_dir[MAX_PATH]={};
    GetCurrentDirectoryW(MAX_PATH,current_dir);
    log_line("project working directory %s: %ls",project_cwd?"resolved":"unresolved",current_dir);
    initialize_config_path();
    const bool config_exists=g_config_path[0]&&
        GetFileAttributesW(g_config_path)!=INVALID_FILE_ATTRIBUTES;
    load_config();
    log_line("[CONFIG:ESP] path=%ls enabled=%d boxes=%d skeleton=%d mode=%d fallback=%d",
        g_config_path,g_esp_enabled?1:0,g_boxes?1:0,g_skeleton?1:0,
        g_skeleton_mode,g_pose_fallback?1:0);
    if(!config_exists)
        strcpy_s(g_config_status,"defaults active; save to create file");
    log_line("[CAM:MOTION] camera mode=%s cam_extrap=%d; extrapolation is fixed at zero.",
        g_camera_mode==CAM_MODE_NATIVE?"native":"legacy",
        g_cam_extrap);
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    g_qpc_frequency=freq.QuadPart;
    request_one_ms_timer_resolution();
    g_poll_timer=CreateWaitableTimerExW(nullptr,nullptr,
        CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
    log_line("overlay polling timer: %s; live actor and pose state render as they update.",
        g_poll_timer?"high-resolution":"1ms message-wait fallback");
    log_line("Brasa Cheats Stage21 starting with the estudio2-style in-process reader; no shared-memory handoff.");
    start_live_reader();
    uint64_t next_reader_start_ms=0;
    uint32_t reader_retry_delay_ms=1000;
    bool reader_start_attempted=false;
    if(!initialize_window()) { cleanup(); return 1; }
    if(config_read_int(L"OpenMenuOnLaunch",0,0,1)!=0) {
        g_menu_open=true;
        g_focus_menu_next_frame=true;
        apply_overlay_style();
        log_line("[MENU:START] open=1 source=ini");
    }
    load_user_data(); // read %TEMP%\brasa_user.dat written by loader
    update_game_bounds();
    MSG msg{};
    bool running=true;
    while(running) {
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            if(msg.message==WM_QUIT) { running=false; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if(!running) break;
        const bool menu_was_open=g_menu_open;
        process_keys();
        const bool menu_changed=menu_was_open!=g_menu_open;
        const uint64_t now_ms=GetTickCount64();
        if(!g_game_hwnd||(now_ms%1000)<12) update_game_bounds();
        {
            static bool game_was_seen=false;
            static uint64_t game_absent_ms=0;
            if(g_game_hwnd&&IsWindow(g_game_hwnd)) {
                game_was_seen=true; game_absent_ms=0;
            } else if(game_was_seen) {
                if(!game_absent_ms) game_absent_ms=now_ms;
                if(now_ms-game_absent_ms>5000) PostQuitMessage(0);
            }
        }
        if(!reader_start_attempted&&g_game_hwnd&&now_ms>=next_reader_start_ms) {
            reader_start_attempted=start_live_reader();
            if(!reader_start_attempted) next_reader_start_ms=now_ms+1000;
        }
        if(g_writer_thread&&WaitForSingleObject(g_writer_thread,0)==WAIT_OBJECT_0) {
            DWORD exit_code=1;
            GetExitCodeThread(g_writer_thread,&exit_code);
            g_have_actor_state=false;
            g_pose_records.clear();
            g_writer_has_exited=true;
            g_writer_last_exit_code=exit_code?exit_code:21;
            CloseHandle(g_writer_thread);
            g_writer_thread=nullptr;
            log_line("live reader stopped with code=%lu (%s); overlay remains open for diagnosis.",
                exit_code,reader_exit_reason(g_writer_last_exit_code));
            /* Defect: a failed attach ended the reader permanently while the overlay stayed open. */
            reader_start_attempted=false;
            const uint32_t retry_delay_ms=reader_retry_delay_ms;
            next_reader_start_ms=GetTickCount64()+retry_delay_ms;
            reader_retry_delay_ms=std::min<uint32_t>(
                reader_retry_delay_ms*2,8000);
            log_line("live reader retry scheduled in %lu ms; overlay remains active.",
                (unsigned long)retry_delay_ms);
        }
        sync_game_visibility();
        const bool new_actor_state=read_actor_state();
        const bool new_pose_state=read_pose_state();
        const bool new_camera_state=read_camera_state();
        const bool new_live_state=new_actor_state||new_pose_state||
            new_camera_state;
        if(new_live_state) reader_retry_delay_ms=1000;
        merge_live_poses();
        float age=1.0e9f;
        if(g_have_actor_state&&g_actor_qpc) {
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            age=(float)((double)(now.QuadPart-g_actor_qpc)*1000.0/
                (double)g_qpc_frequency);
        }
        prepare_draw_camera();
        log_camera_motion_sample(now_ms);
        evaluate_gates(age);
        aimbot2::Update(g_aim2_state,g_aim2_settings,
            const_cast<LiveGameState *>(g_live_state_ptr),g_menu_open,
            g_game_hwnd&&rob_run_is_foreground(g_game_hwnd),now_ms,
            [](const char *message) { log_line("%s",message); },
            g_aim2_result);

        update_study2_recoil(new_actor_state&&!g_aim2_result.input_attempted);
        const bool stale=!g_have_actor_state||age>=250.0f;
        const bool menu_frame=g_menu_open&&now_ms-g_last_present_ms>=16;
        const bool startup_ready=g_have_actor_state&&projection_gate_ready();
        const bool loading_frame=!startup_ready&&
            now_ms-g_last_present_ms>=16;
        const bool toast_frame=g_success_toasts_queued&&
            now_ms-g_last_present_ms>=16;
        const bool stale_transition=stale!=g_last_render_stale;
        const bool esp_tick=g_have_actor_state&&g_esp_enabled&&
            now_ms-g_last_present_ms>=8;
        const bool render_frame=new_live_state||menu_changed||menu_frame||
            loading_frame||toast_frame||stale_transition||esp_tick||
            !g_overlay_presented;
        if(render_frame) {
            update_fps();
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            update_menu_mouse_input();
            ImGui::NewFrame();
            draw_overlay();
            aimbot2::DrawOverlay(ImGui::GetBackgroundDrawList(),
                g_aim2_settings,g_aim2_result,g_aim2_state,g_study2_camera,
                g_camera_snapshot.fov_y,now_ms);
            draw_menu();
            ImGui::Render();
            const float clear[4]={0,0,0,0};
            g_context->OMSetRenderTargets(1,&g_rtv,nullptr);
            g_context->ClearRenderTargetView(g_rtv,clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            discord_fb_publish(now_ms);
            HRESULT present=g_swapchain->Present(0,0);
            if(SUCCEEDED(present)) {
                g_overlay_presented=true;
                const uint64_t present_tick=GetTickCount64();
                if(g_last_present_tick_ms&&present_tick>=g_last_present_tick_ms)
                    g_overlay_present_interval_ms=present_tick-g_last_present_tick_ms;
                g_last_present_tick_ms=present_tick;
            } else if(present!=DXGI_STATUS_OCCLUDED) {
                log_line("Present failed hr=0x%08lX",present);
            }
            g_last_present_ms=now_ms;
            g_last_render_stale=stale;
        }
        if(now_ms-g_last_gate_log_ms>=2000) {
            log_gate_state();
            const bool capture_attached=g_have_actor_state&&g_target_pid&&
                g_live_state_ptr&&g_live_state_ptr->target_pid==g_target_pid;
            double camera_entity_delta_ms=-1.0;
            if(capture_attached&&g_study2_camera.sampled_ms&&
                age<1000000.0f) {
                const double actor_sample_tick=(double)now_ms-(double)age;
                camera_entity_delta_ms=(double)g_study2_camera.sampled_ms-
                    actor_sample_tick;
            }
            const LONG64 discarded=InterlockedCompareExchange64(
                &g_discarded_seqlock_frames,0,0);
            log_line("[CAPTURE] overlay_attached=%s render_path=discord_framebuffer discord_fb=%s desktop_menu=%s pid=%lu age_ms=%.3f camera_entity_delta_ms=%.3f fps=%.2f overlay_present_interval_ms=%llu discarded_frames=%lld entities=%u",
                capture_attached?"yes":"no",
                g_discord_fb_header?"connected":"waiting",
                g_menu_open?"visible":"hidden",g_target_pid,age,
                camera_entity_delta_ms,g_fps,
                (unsigned long long)g_overlay_present_interval_ms,
                (long long)discarded,g_actor_state.entity_count);
            g_last_gate_log_ms=now_ms;
        }
        if(now_ms-g_last_evidence_ms>=1000) {
            write_evidence();
            write_skeleton_evidence();
            g_last_evidence_ms=now_ms;
        }
        if(g_poll_timer) {
            LARGE_INTEGER due{};
            due.QuadPart=-10000;
            if(SetWaitableTimer(g_poll_timer,&due,0,nullptr,nullptr,FALSE)) {
                HANDLE timer=g_poll_timer;
                MsgWaitForMultipleObjectsEx(1,&timer,INFINITE,QS_ALLINPUT,
                    MWMO_INPUTAVAILABLE);
            } else {
                MsgWaitForMultipleObjectsEx(0,nullptr,1,QS_ALLINPUT,
                    MWMO_INPUTAVAILABLE);
            }
        } else {
            MsgWaitForMultipleObjectsEx(0,nullptr,1,QS_ALLINPUT,
                MWMO_INPUTAVAILABLE);
        }
    }
    cleanup();
    return 0;
#endif
}






