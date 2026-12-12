// Study2 ESP renderer reconstructed from the static Ghidra evidence.
#define NOMINMAX
#include "study2_esp.h"
#include "weapon_icon_tex.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <limits>
#include <unordered_map>

namespace study2 {
namespace {

static const char *role_name(uint8_t role)
{
    switch (role) {
    case 1: return "POLICIAL";
    case 2: return "LADRAO";
    case 3: return "CIDADAO";
    case 4: return "COLONIZADOR";
    case 5: return "PRISIONEIRO";
    case 6: return "CLAN";
    case 7: return "CIVIL";
    default: return "";
    }
}

/* A pose is one complete sample of one character. The writer samples pose
   passes at a measured 20-45 Hz under load, so the draw gate needs the full
   writer reuse window plus reader scheduling slack. This matches the
   overlay's snapshot join window instead of expiring a coherent rig early. */
constexpr uint64_t kPoseFreshMs = 128;
/* A seated rig is compared against the live root, which keeps moving with the
   vehicle, so its window is tighter than the on-foot one. */
constexpr uint64_t kVehiclePoseFreshMs = 96;
constexpr uint64_t kCameraGraceMs = 1500;
constexpr float kNearW = 0.001f;
constexpr float kMaxBoneLength = 2.5f;

struct Bounds {
    float left, top, right, bottom, depth;
    bool valid;
};

bool finite3(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

float length3(Vec3 a, Vec3 b)
{
    const float x = a.x - b.x;
    const float y = a.y - b.y;
    const float z = a.z - b.z;
    return std::sqrt(x*x + y*y + z*z);
}

bool pose_fresh(const Pose &pose, uint64_t now_ms)
{
    return pose.valid && pose.sampled_ms != 0 && now_ms >= pose.sampled_ms &&
        now_ms - pose.sampled_ms < kPoseFreshMs;
}

bool vehicle_pose_near_root(const Actor &actor)
{
    if (!actor.in_vehicle) return true;
    if (!finite3(actor.root)) return false;
    uint32_t points = 0;
    for (uint32_t i = 0; i < kJointCount; ++i) {
        if ((actor.pose.valid_mask & (1u << i)) == 0) continue;
        const Vec3 point = actor.pose.world[i];
        if (!finite3(point) || length3(point, actor.root) > 2.5f)
            return false;
        ++points;
    }
    return points >= 4;
}

bool clip_segment(ImVec2 &a, ImVec2 &b, float width, float height)
{
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    float t0 = 0.0f, t1 = 1.0f;
    const float p[4] = {-dx, dx, -dy, dy};
    const float q[4] = {a.x, width - a.x, a.y, height - a.y};
    for (int i = 0; i < 4; ++i) {
        if (std::fabs(p[i]) < 1.0e-6f) {
            if (q[i] < 0.0f) return false;
            continue;
        }
        const float r = q[i] / p[i];
        if (p[i] < 0.0f) {
            if (r > t1) return false;
            t0 = std::max(t0, r);
        } else {
            if (r < t0) return false;
            t1 = std::min(t1, r);
        }
    }
    const ImVec2 start = a;
    a = ImVec2(start.x + t0 * dx, start.y + t0 * dy);
    b = ImVec2(start.x + t1 * dx, start.y + t1 * dy);
    return std::isfinite(a.x) && std::isfinite(a.y) &&
        std::isfinite(b.x) && std::isfinite(b.y);
}

bool pose_bounds(const Camera &camera, const Actor &actor, uint64_t now_ms,
    Bounds &out)
{
    out = {};
    if (!pose_fresh(actor.pose, now_ms)) return false;

    float left = camera.width + 32.0f;
    float top = camera.height + 32.0f;
    float right = -32.0f;
    float bottom = -32.0f;
    float nearest_depth = 3.402823466e+38F;
    uint32_t projected = 0;

    for (uint32_t i = 0; i < kJointCount; ++i) {
        if ((actor.pose.valid_mask & (1u << i)) == 0) continue;
        ImVec2 point{};
        float depth = 0.0f;
        if (!Project(camera, actor.pose.world[i], point, &depth)) continue;
        left = std::min(left, point.x);
        right = std::max(right, point.x);
        top = std::min(top, point.y);
        bottom = std::max(bottom, point.y);
        nearest_depth = std::min(nearest_depth, depth);
        ++projected;
    }

    if (projected < 4) return false;
    const float height = bottom - top;
    const float width = right - left;
    const float pad_x = std::max(2.0f, height * 0.035f);
    const float pad_y = std::max(2.0f, height * 0.025f);
    left -= pad_x;
    right += pad_x;
    top -= pad_y;
    bottom += pad_y;

    if (height < 2.0f || width < 2.0f || height > camera.height * 0.85f ||
        width > camera.width * 0.45f || width > height * 1.75f ||
        bottom < 0.0f || top > camera.height || right < 0.0f ||
        left > camera.width) return false;

    out = {left, top, right, bottom, nearest_depth, true};
    return true;
}

bool estimated_bounds(const Camera &camera, const Actor &actor,
    float height_m, Bounds &out)
{
    out = {};
    if (!finite3(actor.root) || !std::isfinite(height_m) ||
        height_m < 0.5f || height_m > 3.5f) return false;
    Vec3 top = actor.root;
    top.y += height_m;
    ImVec2 a{}, b{};
    float depth = 0.0f;
    if (!Project(camera, actor.root, a, &depth) ||
        !Project(camera, top, b, nullptr)) return false;
    const float h = std::fabs(a.y - b.y);
    if (!std::isfinite(h) || h < 3.0f) return false;
    const float half_width = std::max(2.0f, h * 0.20f);
    out = {a.x - half_width, std::min(a.y, b.y), a.x + half_width,
        std::max(a.y, b.y), depth, true};
    return out.bottom >= 0.0f && out.top <= camera.height &&
        out.right >= 0.0f && out.left <= camera.width && h <= camera.height * 0.85f;
}

bool anchored_bounds(const Camera &camera,const Actor &actor,uint64_t now_ms,
    Bounds &out)
{
    out={};
    if(!actor.has_head||!actor.head_sampled_ms||
        now_ms<actor.head_sampled_ms||
        now_ms-actor.head_sampled_ms>=kPoseFreshMs||
        !finite3(actor.root)||!finite3(actor.head)) return false;
    const float body_length=length3(actor.root,actor.head);
    if(!std::isfinite(body_length)||body_length<0.35f||body_length>3.5f)
        return false;
    ImVec2 root_screen{},head_screen{};
    float depth=0.0f;
    if(!Project(camera,actor.root,root_screen,&depth)||
        !Project(camera,actor.head,head_screen,nullptr)) return false;
    const float height=std::fabs(root_screen.y-head_screen.y);
    if(!std::isfinite(height)||height<3.0f||
        height>camera.height*0.85f) return false;
    const float half_width=std::max(2.0f,
        height*0.20f+std::fabs(root_screen.x-head_screen.x)*0.5f);
    const float left=std::min(root_screen.x,head_screen.x)-half_width;
    const float right=std::max(root_screen.x,head_screen.x)+half_width;
    const float top=std::min(root_screen.y,head_screen.y);
    const float bottom=std::max(root_screen.y,head_screen.y);
    if(right-left>camera.width*0.45f||bottom<0.0f||top>camera.height||
        right<0.0f||left>camera.width) return false;
    out={left,top,right,bottom,depth,true};
    return true;
}

void draw_glow_rect(ImDrawList *dl, const Bounds &b, ImU32 glow_color,
    float radius, float opacity)
{
    ImVec4 gc = ImGui::ColorConvertU32ToFloat4(glow_color);
    for (int layer = 3; layer >= 1; --layer) {
        float expand = radius * (float)layer * 0.4f;
        float alpha = opacity * (1.0f - (float)layer * 0.28f);
        if (alpha <= 0.0f) continue;
        ImVec4 c = gc;
        c.w = alpha;
        dl->AddRect(ImVec2(b.left - expand, b.top - expand),
            ImVec2(b.right + expand, b.bottom + expand),
            ImGui::ColorConvertFloat4ToU32(c), 0.0f, 0,
            expand * 0.6f + 1.0f);
    }
}

void draw_box(ImDrawList *dl, const Bounds &b, ImU32 color, float thickness,
    int style, bool fill, bool glow, ImU32 glow_color, float glow_radius,
    float glow_opacity)
{
    if (glow) draw_glow_rect(dl, b, glow_color ? glow_color : color,
        glow_radius, glow_opacity);
    const ImVec2 min(b.left, b.top), max(b.right, b.bottom);
    if (fill) {
        ImVec4 translucent = ImGui::ColorConvertU32ToFloat4(color);
        translucent.w *= 0.18f;
        dl->AddRectFilled(min, max,
            ImGui::ColorConvertFloat4ToU32(translucent));
    }
    dl->AddRect(min, max, IM_COL32(0, 0, 0, 190), 0.0f, 0, thickness + 2.0f);
    if (style == 2) {
        const float w = b.right - b.left, h = b.bottom - b.top;
        const float corner = std::max(5.0f, std::min(w, h) * 0.24f);
        const ImVec2 tl(b.left, b.top), tr(b.right, b.top);
        const ImVec2 bl(b.left, b.bottom), br(b.right, b.bottom);
        const ImVec2 x1(tl.x + corner, tl.y), y1(tl.x, tl.y + corner);
        const ImVec2 x2(tr.x - corner, tr.y), y2(tr.x, tr.y + corner);
        const ImVec2 x3(bl.x + corner, bl.y), y3(bl.x, bl.y - corner);
        const ImVec2 x4(br.x - corner, br.y), y4(br.x, br.y - corner);
        const ImVec2 points[][2] = {{tl,x1},{tl,y1},{tr,x2},{tr,y2},
            {bl,x3},{bl,y3},{br,x4},{br,y4}};
        for (const auto &line : points) {
            dl->AddLine(line[0], line[1], IM_COL32(0,0,0,190), thickness+2.0f);
            dl->AddLine(line[0], line[1], color, thickness);
        }
        return;
    }
    dl->AddRect(min, max, color, 0.0f, 0, thickness);
}

uint32_t draw_skeleton(ImDrawList *dl, const Camera &camera,
    const Actor &actor, const Bounds &bounds, ImU32 color, float thickness,
    int mode, bool head_dot, bool glow = false, ImU32 glow_color = 0,
    float glow_radius = 6.0f, float glow_opacity = 0.4f)
{
    uint32_t drawn = 0;
    const Pose &pose = actor.pose;
    const bool rig_head=(pose.valid_mask&(1u<<4))!=0&&
        finite3(pose.world[4]);
    const bool have_head=rig_head||(actor.has_head&&finite3(actor.head));
    if (have_head) {
        Vec3 head_world=rig_head?pose.world[4]:actor.head;
        Vec3 head_axis{};
        float neck_head = 0.0f;
        if ((pose.valid_mask & (1u << 3)) != 0 &&
            finite3(pose.world[3])) {
            neck_head = length3(pose.world[4], pose.world[3]);
            if (neck_head >= 0.035f && neck_head <= 0.45f) {
                head_axis = Vec3{(pose.world[4].x - pose.world[3].x) / neck_head,
                    (pose.world[4].y - pose.world[3].y) / neck_head,
                    (pose.world[4].z - pose.world[3].z) / neck_head};
                const float center_lift = std::min(0.08f, neck_head * 0.45f);
                head_world.x += head_axis.x * center_lift;
                head_world.y += head_axis.y * center_lift;
                head_world.z += head_axis.z * center_lift;
            }
        }
        if (rig_head && (pose.valid_mask & (1u << 5)) != 0 &&
            finite3(pose.world[5])) {
            const float head_pair = length3(pose.world[4], pose.world[5]);
            if (head_pair >= 0.04f && head_pair <= 0.32f) {
                head_world = Vec3{(pose.world[4].x + pose.world[5].x) * 0.5f,
                    (pose.world[4].y + pose.world[5].y) * 0.5f,
                    (pose.world[4].z + pose.world[5].z) * 0.5f};
                const float inv = 1.0f / head_pair;
                head_axis = Vec3{(pose.world[5].x - pose.world[4].x) * inv,
                    (pose.world[5].y - pose.world[4].y) * inv,
                    (pose.world[5].z - pose.world[4].z) * inv};
                neck_head = head_pair;
            }
        }
        ImVec2 head{};
        if (Project(camera, head_world, head)) {
            float radius_px = std::max(3.0f,
                (bounds.bottom - bounds.top) * 0.065f);
            if (neck_head >= 0.035f && neck_head <= 0.45f) {
                const float radius_world = std::max(0.07f,
                    std::min(0.14f, neck_head * 1.15f));
                const Vec3 edge{head_world.x + head_axis.x * radius_world,
                    head_world.y + head_axis.y * radius_world,
                    head_world.z + head_axis.z * radius_world};
                ImVec2 edge_screen{};
                if (Project(camera, edge, edge_screen)) {
                    const float dx = edge_screen.x - head.x;
                    const float dy = edge_screen.y - head.y;
                    const float projected_radius = std::sqrt(dx*dx + dy*dy);
                    if (std::isfinite(projected_radius) && projected_radius > 1.0f)
                        radius_px = projected_radius;
                }
            }
            radius_px = std::max(3.0f, std::min(radius_px,
                std::max(6.0f, (bounds.bottom - bounds.top) * 0.11f)));
            dl->AddCircleFilled(head, radius_px, IM_COL32(8, 7, 12, 72), 24);
            dl->AddCircle(head, radius_px, IM_COL32(0, 0, 0, 220), 24,
                thickness + 2.0f);
            dl->AddCircle(head, radius_px, color, 24, thickness);
            if (head_dot)
                dl->AddCircleFilled(head, std::max(1.5f, thickness + 0.5f),
                    IM_COL32(255, 255, 255, 235), 12);
        }
    }

    if (mode == 2) return 0;
    if (!pose.valid_mask) return 0;
    const auto simple_joint = [](uint32_t joint) {
        switch (joint) {
        case 0: case 1: case 2: case 3: case 4:
        case 6: case 9: case 10: case 13:
        case 14: case 16: case 18: case 20:
            return true;
        default:
            return false;
        }
    };
    for (uint32_t child = 0; child < kJointCount; ++child) {
        const uint32_t parent = pose.parent[child];
        if (mode == 3 && !simple_joint(child) && !simple_joint(parent))
            continue;
        if (parent >= kJointCount || parent == child ||
            child == 4 || child == 5 ||
            (pose.valid_mask & (1u << child)) == 0 ||
            (pose.valid_mask & (1u << parent)) == 0 ||
            !finite3(pose.world[child]) || !finite3(pose.world[parent]) ||
            length3(pose.world[child], pose.world[parent]) > kMaxBoneLength)
            continue;

        ImVec2 a{}, b{};
        if (!Project(camera, pose.world[child], a) ||
            !Project(camera, pose.world[parent], b) ||
            !clip_segment(a, b, (float)camera.width, (float)camera.height))
            continue;

        if (glow) {
            ImU32 gc = glow_color ? glow_color : color;
            ImVec4 gcv = ImGui::ColorConvertU32ToFloat4(gc);
            for (int layer = 3; layer >= 1; --layer) {
                float w = thickness + glow_radius * (float)layer * 0.5f;
                float a_val = glow_opacity * (1.0f - (float)layer * 0.28f);
                if (a_val <= 0.0f) continue;
                gcv.w = a_val;
                dl->AddLine(a, b, ImGui::ColorConvertFloat4ToU32(gcv), w);
            }
        }
        dl->AddLine(a, b, IM_COL32(0, 0, 0, 190), thickness + 3.0f);
        dl->AddLine(a, b, IM_COL32(12, 7, 3, 210), thickness + 1.8f);
        dl->AddLine(a, b, color, thickness);
        ++drawn;
    }
    return drawn;
}

void draw_offscreen(ImDrawList *dl, const Camera &camera, Vec3 world,
    ImU32 color)
{
    ImVec2 point{};
    if (!Project(camera, world, point)) return;
    if (point.x >= 0.0f && point.x <= camera.width && point.y >= 0.0f &&
        point.y <= camera.height) return;
    const float cx = camera.width * 0.5f, cy = camera.height * 0.5f;
    float dx = point.x - cx, dy = point.y - cy;
    const float len = std::sqrt(dx*dx + dy*dy);
    if (!std::isfinite(len) || len < 0.001f) return;
    dx /= len; dy /= len;
    const float edge_x = camera.width * 0.5f - 18.0f;
    const float edge_y = camera.height * 0.5f - 18.0f;
    float scale = 1.0f;
    if (std::fabs(dx) > 1.0e-5f) scale = std::min(scale, edge_x / std::fabs(dx));
    if (std::fabs(dy) > 1.0e-5f) scale = std::min(scale, edge_y / std::fabs(dy));
    const ImVec2 center(cx + dx * scale, cy + dy * scale);
    const ImVec2 tip(center.x + dx * 8.0f, center.y + dy * 8.0f);
    const ImVec2 left(center.x - dx * 4.0f - dy * 4.0f,
        center.y - dy * 4.0f + dx * 4.0f);
    const ImVec2 right(center.x - dx * 4.0f + dy * 4.0f,
        center.y - dy * 4.0f - dx * 4.0f);
    dl->AddTriangleFilled(tip, left, right, color);
}

void draw_radar(ImDrawList *dl, const Frame &frame, const Settings &settings)
{
    if (!settings.radar || !frame.local_position_valid ||
        !std::isfinite(settings.radar_range_m) || settings.radar_range_m <= 1.0f)
        return;
    const float size = std::min(std::max(40.0f, settings.radar_size),
        std::min((float)frame.camera.width, (float)frame.camera.height) - 8.0f);
    if (size < 40.0f) return;
    const float radius = size * 0.5f;
    const float x = std::max(4.0f, std::min((float)settings.radar_x,
        frame.camera.width - size - 4.0f));
    const float y = std::max(4.0f, std::min((float)settings.radar_y,
        frame.camera.height - size - 4.0f));
    const ImVec2 c(x + radius, y + radius);
    const int alpha = (int)(255.0f * std::max(0.1f,
        std::min(1.0f, settings.radar_opacity)));
    dl->AddCircleFilled(c, radius, IM_COL32(10, 10, 14, alpha), 48);
    dl->AddCircle(c, radius, IM_COL32(225, 55, 72, 220), 48, 1.5f);
    dl->AddCircle(c, radius * 0.5f, IM_COL32(230, 225, 240, 75), 48, 1.0f);
    dl->AddLine(ImVec2(c.x - radius, c.y), ImVec2(c.x + radius, c.y),
        IM_COL32(230, 225, 240, 55), 1.0f);
    dl->AddLine(ImVec2(c.x, c.y - radius), ImVec2(c.x, c.y + radius),
        IM_COL32(230, 225, 240, 55), 1.0f);
    dl->AddCircleFilled(c, 3.0f, IM_COL32(255, 255, 255, 240), 12);
    const float scale = radius / settings.radar_range_m;
    float fx = frame.local_forward.x, fz = frame.local_forward.z;
    const float f_len = std::sqrt(fx*fx + fz*fz);
    if (!std::isfinite(f_len) || f_len < 0.001f) { fx = 0.0f; fz = 1.0f; }
    else { fx /= f_len; fz /= f_len; }
    for (uint32_t i = 0; i < frame.actor_count; ++i) {
        const Actor &a = frame.actors[i];
        if (a.local || !a.distance_valid ||
            a.distance_m > settings.radar_range_m || !finite3(a.root)) continue;
        const Vec3 actor_world = a.root;
        const float world_x = actor_world.x - frame.local_position.x;
        const float world_z = actor_world.z - frame.local_position.z;
        const float right_x = settings.radar_rotate ? fz : 1.0f;
        const float right_z = settings.radar_rotate ? -fx : 0.0f;
        const float forward_x = settings.radar_rotate ? fx : 0.0f;
        const float forward_z = settings.radar_rotate ? fz : 1.0f;
        const float dx = (world_x * right_x + world_z * right_z) * scale;
        const float dy = -(world_x * forward_x + world_z * forward_z) * scale;
        if (dx*dx + dy*dy > radius*radius) continue;
        const ImU32 color = a.role == 1 ? IM_COL32(70,155,255,245) :
            a.role == 2 ? IM_COL32(255,115,60,245) : IM_COL32(235,225,245,235);
        dl->AddCircleFilled(ImVec2(c.x + dx, c.y + dy),
            std::max(1.0f, settings.radar_dot_size),
            a.color ? a.color : color, 10);
    }
}

enum WeaponIcon {
    WEAPON_ICON_RIFLE = 0,
    WEAPON_ICON_SMG,
    WEAPON_ICON_SHOTGUN,
    WEAPON_ICON_SNIPER,
    WEAPON_ICON_PISTOL,
    WEAPON_ICON_MELEE,
    WEAPON_ICON_LAUNCHER,
    WEAPON_ICON_GRENADE,
    WEAPON_ICON_GENERIC
};

constexpr float kWeaponIconAspect = 1.6f;

bool weapon_name_has(const char *name, const char *needle)
{
    if (!name || !*name || !needle || !*needle) return false;
    const size_t n = strlen(needle);
    for (const char *p = name; *p; ++p) {
        size_t i = 0;
        while (i < n && p[i] &&
            tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) ++i;
        if (i == n) return true;
    }
    return false;
}

bool starts_with_ci(const char *text, const char *prefix)
{
    if (!text || !prefix) return false;
    while (*prefix) {
        if (!*text || tolower((unsigned char)*text) !=
                tolower((unsigned char)*prefix))
            return false;
        ++text;
        ++prefix;
    }
    return true;
}

int weapon_level(const char *name)
{
    if (!name) return 0;
    for (const char *p = name; *p; ++p) {
        const char *value = nullptr;
        if (starts_with_ci(p, "mk")) {
            value = p + 2;
        } else if (starts_with_ci(p, "lvl")) {
            value = p + 3;
        } else if (starts_with_ci(p, "lv")) {
            value = p + 2;
        } else if (starts_with_ci(p, "level")) {
            value = p + 5;
        }
        if (!value) continue;
        while (*value == ' ' || *value == '_' || *value == '-' ||
            *value == '.' || *value == ':') ++value;
        if (*value >= '1' && *value <= '3') return *value - '0';
        if (tolower((unsigned char)value[0]) == 'i') {
            if (value[1] && tolower((unsigned char)value[1]) == 'i')
                return value[2] && tolower((unsigned char)value[2]) == 'i' ?
                    3 : 2;
            return 1;
        }
    }
    return 0;
}

void draw_weapon_level_badge(ImDrawList *dl, ImVec2 origin,
    float icon_width, float icon_height, int level)
{
    if (!dl || level < 1 || level > 3) return;
    static const ImU32 colors[3] = {
        IM_COL32(185, 197, 210, 255),
        IM_COL32(70, 185, 255, 255),
        IM_COL32(255, 194, 72, 255)
    };
    const float h = std::max(10.0f, std::min(16.0f, icon_height * 0.78f));
    const float w = h * 0.78f;
    const ImVec2 p0(origin.x + std::max(0.0f, icon_width - w),
        origin.y + std::max(0.0f, icon_height - h));
    const ImVec2 p1(p0.x + w, p0.y + h);
    dl->AddRectFilled(p0, p1, IM_COL32(12, 16, 22, 238), 2.0f);
    dl->AddRect(p0, p1, colors[level - 1], 2.0f, 0, 1.2f);
    char text[2] = {(char)('0' + level), '\0'};
    const float font_size = std::max(8.0f, h * 0.70f);
    ImFont *font = ImGui::GetFont();
    const ImVec2 text_size = font ?
        font->CalcTextSizeA(font_size,
            std::numeric_limits<float>::max(), 0.0f, text) :
        ImVec2(font_size * 0.55f, font_size);
    const ImVec2 text_pos(p0.x + (w - text_size.x) * 0.5f,
        p0.y + (h - text_size.y) * 0.5f);
    dl->AddText(font, font_size, ImVec2(text_pos.x + 0.5f,
        text_pos.y + 0.5f), IM_COL32(0, 0, 0, 230), text);
    dl->AddText(font, font_size, text_pos, IM_COL32_WHITE, text);
}

bool weapon_name_any(const char *name, const char *const *needles, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        if (weapon_name_has(name, needles[i])) return true;
    return false;
}

/* Classify from the held-item display name. Order matters: the most specific
   families are tested before the generic "has the word rifle" fallbacks. */
WeaponIcon classify_weapon(const char *name)
{
    static const char *const grenade[] = {
        "grenade", "granada", "flashbang", "smoke", "c4", "dynamite",
        "bomba", "molotov"};
    static const char *const launcher[] = {
        "rpg", "launcher", "bazooka", "rocket", "missile", "lancador"};
    static const char *const sniper[] = {
        "sniper", "awp", "svd", "dragunov", "barrett", "m24", "scope",
        "hunting", "rifle_hunt"};
    static const char *const shotgun[] = {
        "shotgun", "espingarda", "pump", "sawnoff", "remington", "cal12",
        "12g", "double_barrel", "shotgun_pump"};
    static const char *const smg[] = {
        "smg", "mp5", "mp7", "mp9", "uzi", "p90", "mac10", "mac-10",
        "skorpion", "vector", "micro", "scorpion"};
    static const char *const rifle[] = {
        "ak47", "ak-47", "ak74", "ak-74", "m4", "m16", "ar15", "ar-15",
        "scar", "fuzil", "carabina", "fal", "g36", "aug", "rifle"};
    static const char *const pistol[] = {
        "pistol", "pistola", "glock", "m1911", "1911", "revolver", "deagle",
        "beretta", "m9", "p99", "usp", "colt"};
    static const char *const melee[] = {
        "knife", "faca", "machete", "machado", "crowbar", "picareta",
        "bastao", "hammer", "martelo", "katana", "sword", "wrench",
        "axe", "bat_", "_bat", "taco"};
    if (weapon_name_any(name, grenade, _countof(grenade))) return WEAPON_ICON_GRENADE;
    if (weapon_name_any(name, launcher, _countof(launcher))) return WEAPON_ICON_LAUNCHER;
    if (weapon_name_any(name, sniper, _countof(sniper))) return WEAPON_ICON_SNIPER;
    if (weapon_name_any(name, shotgun, _countof(shotgun))) return WEAPON_ICON_SHOTGUN;
    if (weapon_name_any(name, smg, _countof(smg))) return WEAPON_ICON_SMG;
    if (weapon_name_any(name, rifle, _countof(rifle))) return WEAPON_ICON_RIFLE;
    if (weapon_name_any(name, pistol, _countof(pistol))) return WEAPON_ICON_PISTOL;
    if (weapon_name_any(name, melee, _countof(melee))) return WEAPON_ICON_MELEE;
    return WEAPON_ICON_GENERIC;
}

/* Flat silhouettes, drawn from primitives so the overlay needs no texture
   assets and nothing to load at runtime. Coordinates are 0..1 inside the icon
   box; x is stretched by kWeaponIconAspect. */
void draw_weapon_icon(ImDrawList *dl, ImVec2 origin, float height,
    WeaponIcon icon, ImU32 color)
{
    const float w = height * kWeaponIconAspect;
    auto px = [&](float x) { return origin.x + x * w; };
    auto py = [&](float y) { return origin.y + y * height; };
    auto rect = [&](float x0, float y0, float x1, float y1) {
        dl->AddRectFilled(ImVec2(px(x0), py(y0)), ImVec2(px(x1), py(y1)),
            color, 0.5f);
    };
    const float thin = std::max(0.8f, height * 0.06f);
    switch (icon) {
    case WEAPON_ICON_RIFLE:
        rect(0.10f, 0.42f, 0.72f, 0.58f);
        rect(0.72f, 0.46f, 0.98f, 0.54f);
        rect(0.00f, 0.44f, 0.10f, 0.58f);
        rect(0.40f, 0.58f, 0.52f, 0.86f);
        rect(0.58f, 0.58f, 0.67f, 0.80f);
        break;
    case WEAPON_ICON_SMG:
        rect(0.02f, 0.46f, 0.18f, 0.50f);
        rect(0.18f, 0.40f, 0.78f, 0.56f);
        rect(0.78f, 0.44f, 0.94f, 0.52f);
        rect(0.34f, 0.56f, 0.44f, 0.88f);
        rect(0.56f, 0.56f, 0.64f, 0.78f);
        break;
    case WEAPON_ICON_SHOTGUN:
        rect(0.00f, 0.44f, 0.14f, 0.58f);
        rect(0.14f, 0.42f, 0.80f, 0.54f);
        dl->AddLine(ImVec2(px(0.80f), py(0.45f)), ImVec2(px(0.99f), py(0.46f)),
            color, thin);
        dl->AddLine(ImVec2(px(0.80f), py(0.52f)), ImVec2(px(0.99f), py(0.53f)),
            color, thin);
        rect(0.44f, 0.54f, 0.62f, 0.64f);
        break;
    case WEAPON_ICON_SNIPER:
        rect(0.00f, 0.46f, 0.09f, 0.60f);
        rect(0.08f, 0.44f, 0.88f, 0.52f);
        rect(0.90f, 0.46f, 0.99f, 0.50f);
        rect(0.34f, 0.24f, 0.62f, 0.36f);
        dl->AddLine(ImVec2(px(0.40f), py(0.36f)), ImVec2(px(0.40f), py(0.44f)),
            color, thin);
        dl->AddLine(ImVec2(px(0.56f), py(0.36f)), ImVec2(px(0.56f), py(0.44f)),
            color, thin);
        rect(0.50f, 0.52f, 0.58f, 0.70f);
        break;
    case WEAPON_ICON_PISTOL:
        rect(0.22f, 0.32f, 0.84f, 0.46f);
        rect(0.84f, 0.36f, 0.96f, 0.43f);
        rect(0.28f, 0.46f, 0.44f, 0.92f);
        dl->AddLine(ImVec2(px(0.46f), py(0.46f)), ImVec2(px(0.46f), py(0.58f)),
            color, thin);
        dl->AddLine(ImVec2(px(0.46f), py(0.58f)), ImVec2(px(0.56f), py(0.58f)),
            color, thin);
        break;
    case WEAPON_ICON_MELEE:
        /* Diagonal blade with a guard and handle; a horizontal triangle here
           reads as an arrow, not a knife. */
        dl->AddQuadFilled(ImVec2(px(0.38f), py(0.60f)),
            ImVec2(px(0.80f), py(0.16f)), ImVec2(px(0.90f), py(0.26f)),
            ImVec2(px(0.48f), py(0.70f)), color);
        dl->AddLine(ImVec2(px(0.50f), py(0.58f)), ImVec2(px(0.36f), py(0.72f)),
            color, thin);
        dl->AddLine(ImVec2(px(0.42f), py(0.66f)), ImVec2(px(0.24f), py(0.86f)),
            color, height * 0.12f);
        break;
    case WEAPON_ICON_LAUNCHER:
        /* Rear blast cone plus a top sight, so the warhead tip is not the only
           feature distinguishing it from the rifle. */
        dl->AddTriangleFilled(ImVec2(px(0.02f), py(0.32f)),
            ImVec2(px(0.02f), py(0.66f)), ImVec2(px(0.16f), py(0.49f)), color);
        rect(0.14f, 0.40f, 0.76f, 0.58f);
        dl->AddTriangleFilled(ImVec2(px(0.76f), py(0.31f)),
            ImVec2(px(0.98f), py(0.49f)), ImVec2(px(0.76f), py(0.67f)), color);
        rect(0.30f, 0.31f, 0.46f, 0.40f);
        rect(0.44f, 0.58f, 0.54f, 0.88f);
        break;
    case WEAPON_ICON_GRENADE:
        dl->AddCircleFilled(ImVec2(px(0.48f), py(0.64f)), height * 0.26f, color,
            24);
        rect(0.41f, 0.24f, 0.55f, 0.36f);
        dl->AddLine(ImVec2(px(0.55f), py(0.28f)), ImVec2(px(0.76f), py(0.40f)),
            color, thin);
        break;
    default:
        rect(0.12f, 0.44f, 0.74f, 0.56f);
        rect(0.74f, 0.47f, 0.98f, 0.53f);
        rect(0.56f, 0.56f, 0.66f, 0.80f);
        break;
    }
}

ImVec2 label_position(const Bounds &b, ImVec2 size, int position, int stack)
{
    const float gap = 3.0f + stack * (size.y + 2.0f);
    if (position == 1) return ImVec2(b.left + (b.right-b.left-size.x)*0.5f,
        b.bottom + gap);
    if (position == 2) return ImVec2(b.left - size.x - gap, b.top + stack*size.y);
    if (position == 3) return ImVec2(b.right + gap, b.top + stack*size.y);
    return ImVec2(b.left + (b.right-b.left-size.x)*0.5f,
        b.top - size.y - gap);
}

void draw_armor_plate_icon(ImDrawList *dl, ImVec2 center, float height,
    ImU32 accent)
{
    if (!dl) return;
    const float half_w = height * 0.36f;
    const float top = center.y - height * 0.46f;
    const float shoulder = center.y - height * 0.25f;
    const float bottom = center.y + height * 0.46f;
    const ImVec2 points[5] = {
        ImVec2(center.x - half_w, top),
        ImVec2(center.x + half_w, top),
        ImVec2(center.x + half_w * 0.88f, shoulder),
        ImVec2(center.x, bottom),
        ImVec2(center.x - half_w * 0.88f, shoulder)
    };
    dl->AddConvexPolyFilled(points, 5, IM_COL32(17, 27, 38, 238));
    dl->AddPolyline(points, 5, IM_COL32(0, 0, 0, 230), 3.2f,
        ImDrawFlags_Closed);
    dl->AddPolyline(points, 5, accent, 1.5f, ImDrawFlags_Closed);
    dl->AddLine(ImVec2(center.x, top + height * 0.12f),
        ImVec2(center.x, bottom - height * 0.14f),
        IM_COL32(222, 235, 246, 220), 1.0f);
    dl->AddLine(ImVec2(center.x - half_w * 0.58f, shoulder),
        ImVec2(center.x + half_w * 0.58f, shoulder),
        IM_COL32(222, 235, 246, 190), 1.0f);
}

void draw_marker_icon(ImDrawList *dl, ImVec2 center, float height,
    MarkerIconKind kind, ImU32 accent)
{
    if (!dl || kind == MARKER_ICON_NONE) return;
    const float w = height * 0.78f;
    const ImVec2 left(center.x - w * 0.5f, center.y);
    const ImVec2 right(center.x + w * 0.5f, center.y);
    const ImU32 dark = IM_COL32(13, 20, 28, 240);
    const ImU32 detail = IM_COL32(235, 241, 248, 235);
    auto outline_line = [&](ImVec2 a, ImVec2 b, float thickness) {
        dl->AddLine(a, b, dark, thickness + 2.0f);
        dl->AddLine(a, b, accent, thickness);
    };
    if (kind == MARKER_ICON_ARMOR_PLATE) {
        draw_armor_plate_icon(dl, center, height, accent);
    } else if (kind == MARKER_ICON_INJECTOR) {
        const ImVec2 a(center.x - height * 0.25f, center.y + height * 0.24f);
        const ImVec2 b(center.x + height * 0.21f, center.y - height * 0.22f);
        outline_line(a, b, std::max(2.0f, height * 0.13f));
        outline_line(ImVec2(a.x - height * 0.11f, a.y + height * 0.11f),
            ImVec2(a.x + height * 0.08f, a.y - height * 0.08f),
            std::max(1.2f, height * 0.07f));
        outline_line(ImVec2(b.x - height * 0.08f, b.y - height * 0.08f),
            ImVec2(b.x + height * 0.08f, b.y + height * 0.08f),
            std::max(1.2f, height * 0.07f));
        outline_line(ImVec2(b.x + height * 0.04f, b.y - height * 0.04f),
            ImVec2(b.x + height * 0.19f, b.y - height * 0.19f),
            std::max(1.0f, height * 0.045f));
    } else if (kind == MARKER_ICON_WEAPON) {
        outline_line(ImVec2(center.x - w * 0.48f, center.y),
            ImVec2(center.x + w * 0.50f, center.y),
            std::max(2.0f, height * 0.11f));
        outline_line(ImVec2(center.x - w * 0.37f, center.y - height * 0.11f),
            ImVec2(center.x - w * 0.48f, center.y + height * 0.12f),
            std::max(1.2f, height * 0.07f));
        outline_line(ImVec2(center.x - w * 0.03f, center.y + height * 0.04f),
            ImVec2(center.x - w * 0.11f, center.y + height * 0.30f),
            std::max(1.2f, height * 0.07f));
        outline_line(ImVec2(center.x + w * 0.14f, center.y + height * 0.04f),
            ImVec2(center.x + w * 0.10f, center.y + height * 0.22f),
            std::max(1.2f, height * 0.07f));
    } else if (kind == MARKER_ICON_AMMO) {
        for (int i = -1; i <= 1; ++i) {
            const float x = center.x + i * height * 0.19f;
            dl->AddRectFilled(ImVec2(x - height * 0.075f,
                    center.y - height * 0.10f),
                ImVec2(x + height * 0.075f, center.y + height * 0.29f),
                dark, height * 0.07f);
            dl->AddRect(ImVec2(x - height * 0.075f,
                    center.y - height * 0.10f),
                ImVec2(x + height * 0.075f, center.y + height * 0.29f),
                accent, height * 0.07f, 0, 1.2f);
            dl->AddCircleFilled(ImVec2(x, center.y - height * 0.10f),
                height * 0.075f, accent, 8);
        }
    } else if (kind == MARKER_ICON_MEDICAL) {
        const float r = height * 0.34f;
        dl->AddRectFilled(ImVec2(center.x - r, center.y - r),
            ImVec2(center.x + r, center.y + r), dark, height * 0.12f);
        dl->AddRect(ImVec2(center.x - r, center.y - r),
            ImVec2(center.x + r, center.y + r), accent, height * 0.12f,
            0, 1.3f);
        const float arm = height * 0.075f;
        dl->AddRectFilled(ImVec2(center.x - arm, center.y - height * 0.22f),
            ImVec2(center.x + arm, center.y + height * 0.22f), detail, 1.0f);
        dl->AddRectFilled(ImVec2(center.x - height * 0.22f, center.y - arm),
            ImVec2(center.x + height * 0.22f, center.y + arm), detail, 1.0f);
    } else if (kind == MARKER_ICON_VALUABLE) {
        const ImVec2 points[4] = {
            ImVec2(center.x, center.y - height * 0.40f),
            ImVec2(center.x + w * 0.42f, center.y),
            ImVec2(center.x, center.y + height * 0.40f),
            ImVec2(center.x - w * 0.42f, center.y)
        };
        dl->AddConvexPolyFilled(points, 4, dark);
        dl->AddPolyline(points, 4, accent, 1.7f, ImDrawFlags_Closed);
        dl->AddLine(points[0], points[2], detail, 1.0f);
        dl->AddLine(points[1], points[3], detail, 1.0f);
    } else if (kind == MARKER_ICON_KEY) {
        dl->AddCircle(center, height * 0.17f, dark, 16, 3.0f);
        dl->AddCircle(center, height * 0.17f, accent, 16, 1.6f);
        outline_line(ImVec2(center.x + height * 0.15f, center.y),
            ImVec2(center.x + height * 0.42f, center.y),
            std::max(1.5f, height * 0.09f));
        outline_line(ImVec2(center.x + height * 0.30f, center.y),
            ImVec2(center.x + height * 0.30f, center.y + height * 0.13f),
            std::max(1.2f, height * 0.07f));
    } else if (kind == MARKER_ICON_GRENADE) {
        dl->AddCircleFilled(ImVec2(center.x, center.y + height * 0.06f),
            height * 0.28f, dark, 16);
        dl->AddCircle(ImVec2(center.x, center.y + height * 0.06f),
            height * 0.28f, accent, 16, 1.5f);
        dl->AddRectFilled(ImVec2(center.x - height * 0.10f,
                center.y - height * 0.34f),
            ImVec2(center.x + height * 0.10f,
                center.y - height * 0.18f), accent, 1.0f);
        outline_line(ImVec2(center.x + height * 0.08f,
                center.y - height * 0.28f),
            ImVec2(center.x + height * 0.27f,
                center.y - height * 0.39f),
            std::max(1.2f, height * 0.06f));
    } else if (kind == MARKER_ICON_ACCESS) {
        dl->AddRectFilled(ImVec2(center.x - w * 0.32f,
                center.y - height * 0.03f),
            ImVec2(center.x + w * 0.32f,
                center.y + height * 0.31f), dark, 2.0f);
        dl->AddRect(ImVec2(center.x - w * 0.32f,
                center.y - height * 0.03f),
            ImVec2(center.x + w * 0.32f,
                center.y + height * 0.31f), accent, 2.0f, 0, 1.3f);
        outline_line(ImVec2(center.x - height * 0.16f,
                center.y - height * 0.03f),
            ImVec2(center.x - height * 0.16f,
                center.y - height * 0.19f),
            std::max(1.2f, height * 0.06f));
        outline_line(ImVec2(center.x - height * 0.16f,
                center.y - height * 0.19f),
            ImVec2(center.x + height * 0.16f,
                center.y - height * 0.19f),
            std::max(1.2f, height * 0.06f));
        outline_line(ImVec2(center.x + height * 0.16f,
                center.y - height * 0.19f),
            ImVec2(center.x + height * 0.16f,
                center.y - height * 0.03f),
            std::max(1.2f, height * 0.06f));
    } else if (kind == MARKER_ICON_VEHICLE) {
        dl->AddRectFilled(ImVec2(center.x - w * 0.40f,
                center.y - height * 0.12f),
            ImVec2(center.x + w * 0.40f,
                center.y + height * 0.18f), dark, 2.0f);
        dl->AddRect(ImVec2(center.x - w * 0.40f,
                center.y - height * 0.12f),
            ImVec2(center.x + w * 0.40f,
                center.y + height * 0.18f), accent, 2.0f, 0, 1.2f);
        dl->AddLine(ImVec2(center.x - w * 0.23f,
                center.y - height * 0.12f),
            ImVec2(center.x - w * 0.10f,
                center.y - height * 0.29f), detail, 1.2f);
        dl->AddLine(ImVec2(center.x - w * 0.10f,
                center.y - height * 0.29f),
            ImVec2(center.x + w * 0.20f,
                center.y - height * 0.29f), detail, 1.2f);
        dl->AddCircleFilled(ImVec2(center.x - w * 0.23f,
                center.y + height * 0.18f), height * 0.075f, dark, 10);
        dl->AddCircleFilled(ImVec2(center.x + w * 0.23f,
                center.y + height * 0.18f), height * 0.075f, dark, 10);
    } else {
        dl->AddRectFilled(ImVec2(center.x - w * 0.34f,
                center.y - height * 0.28f),
            ImVec2(center.x + w * 0.34f,
                center.y + height * 0.28f), dark, 2.0f);
        dl->AddRect(ImVec2(center.x - w * 0.34f,
                center.y - height * 0.28f),
            ImVec2(center.x + w * 0.34f,
                center.y + height * 0.28f), accent, 2.0f, 0, 1.3f);
        dl->AddLine(left, right, detail, 1.0f);
    }
}

} // namespace

MarkerIconKind MarkerIconForName(const char *name)
{
    if (weapon_name_has(name, "injector") ||
        weapon_name_has(name, "stim")) return MARKER_ICON_INJECTOR;
    if (weapon_name_has(name, "grenade") ||
        weapon_name_has(name, "granada") ||
        weapon_name_has(name, "explosive")) return MARKER_ICON_GRENADE;
    if (weapon_name_has(name, "ammo") || weapon_name_has(name, "bullet") ||
        weapon_name_has(name, "cartridge") ||
        weapon_name_has(name, "munition")) return MARKER_ICON_AMMO;
    if (weapon_icon_tex::Find(name) >= 0 ||
        weapon_name_has(name, "weapon") || weapon_name_has(name, "rifle") ||
        weapon_name_has(name, "pistol") || weapon_name_has(name, "shotgun") ||
        weapon_name_has(name, "gun")) return MARKER_ICON_WEAPON;
    static const char *const armor_terms[] = {
        "plate", "armor", "armour", "armadura", "kevlar", "placa",
        "vest", "helmet", "colete", "blindagem"
    };
    for (const char *term : armor_terms)
        if (weapon_name_has(name, term)) return MARKER_ICON_ARMOR_PLATE;
    if (weapon_name_has(name, "med") || weapon_name_has(name, "heal") ||
        weapon_name_has(name, "health") || weapon_name_has(name, "bandage") ||
        weapon_name_has(name, "firstaid") || weapon_name_has(name, "syringe") ||
        weapon_name_has(name, "painkiller") ||
        weapon_name_has(name, "pain_killer") ||
        weapon_name_has(name, "medicine") ||
        weapon_name_has(name, "medkit") ||
        weapon_name_has(name, "tablet"))
        return MARKER_ICON_MEDICAL;
    if (weapon_name_has(name, "key") || weapon_name_has(name, "chave"))
        return MARKER_ICON_KEY;
    if (weapon_name_has(name, "cash") || weapon_name_has(name, "money") ||
        weapon_name_has(name, "valuable") || weapon_name_has(name, "gold") ||
        weapon_name_has(name, "diamond") || weapon_name_has(name, "jewel"))
        return MARKER_ICON_VALUABLE;
    if (weapon_name_has(name, "container") || weapon_name_has(name, "chest") ||
        weapon_name_has(name, "box") || weapon_name_has(name, "crate") ||
        weapon_name_has(name, "loot bag"))
        return MARKER_ICON_CONTAINER;
    if (weapon_name_has(name, "car") || weapon_name_has(name, "vehicle") ||
        weapon_name_has(name, "helicopter"))
        return MARKER_ICON_VEHICLE;
    if (weapon_name_has(name, "access") || weapon_name_has(name, "door") ||
        weapon_name_has(name, "lock"))
        return MARKER_ICON_ACCESS;
    return MARKER_ICON_GENERIC_ITEM;
}

MarkerIconKind MarkerIconForCategory(uint8_t category)
{
    switch (category) {
    case 0: return MARKER_ICON_WEAPON;
    case 1: return MARKER_ICON_AMMO;
    case 2: return MARKER_ICON_MEDICAL;
    case 3: return MARKER_ICON_ARMOR_PLATE;
    case 4: return MARKER_ICON_CONTAINER;
    case 6: return MARKER_ICON_VALUABLE;
    default: return MARKER_ICON_GENERIC_ITEM;
    }
}

MarkerIconKind MarkerIconForWorldKind(uint8_t kind)
{
    switch (kind) {
    case 32: return MARKER_ICON_CONTAINER;
    case 33: return MARKER_ICON_ACCESS;
    case 36: return MARKER_ICON_ACCESS;
    case 37:
    case 38:
    case 39: return MARKER_ICON_VEHICLE;
    case 40: return MARKER_ICON_CONTAINER;
    case 41: return MARKER_ICON_GRENADE;
    default: return MARKER_ICON_GENERIC_ITEM;
    }
}

/* Preview entry point for the settings window. Uses the same real icon the ESP
   draws, so the size slider previews exactly what goes on screen. */
void DrawWeaponIconPreview(ImDrawList *draw_list, ImVec2 origin, float height,
    const char *weapon_name, ImU32 color)
{
    if (!draw_list) return;
    const float h = std::max(6.0f, std::min(64.0f, height));
    const int index = weapon_icon_tex::Find(weapon_name);
    const ImTextureID tex = index >= 0 ?
        weapon_icon_tex::Texture(index) : (ImTextureID)0;
    if (tex) {
        float aspect = weapon_icon_tex::Aspect(index);
        if (!(aspect > 0.05f)) aspect = kWeaponIconAspect;
        const float width = h * aspect;
        draw_list->AddImage(tex, origin,
            ImVec2(origin.x + width, origin.y + h),
            ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
        draw_weapon_level_badge(draw_list, origin, width, h,
            weapon_level(weapon_name));
        return;
    }
    draw_weapon_icon(draw_list, origin, h, classify_weapon(weapon_name), color);
    draw_weapon_level_badge(draw_list, origin, h * kWeaponIconAspect, h,
        weapon_level(weapon_name));
}

float WeaponIconWidth(const char *weapon_name, float height)
{
    const float h = std::max(6.0f, std::min(64.0f, height));
    const int index = weapon_icon_tex::Find(weapon_name);
    if (index >= 0 && weapon_icon_tex::Texture(index)) {
        float aspect = weapon_icon_tex::Aspect(index);
        if (!(aspect > 0.05f)) aspect = kWeaponIconAspect;
        return h * aspect;
    }
    return h * kWeaponIconAspect;
}

bool Project(const Camera &camera, Vec3 world, ImVec2 &screen, float *depth)
{
    screen = ImVec2(-1.0f, -1.0f);
    if (!camera.valid || !camera.width || !camera.height || !finite3(world)) return false;
    if (camera.sampled_ms == 0) return false;
    float clip[4]{};
    const float v[4] = {world.x, world.y, world.z, 1.0f};
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col)
            clip[row] += camera.world_to_clip[row * 4 + col] * v[col];
    }
    if (!std::isfinite(clip[0]) || !std::isfinite(clip[1]) ||
        !std::isfinite(clip[2]) || !std::isfinite(clip[3]) || clip[3] <= kNearW)
        return false;
    const float x = (clip[0] / clip[3] * 0.5f + 0.5f) * camera.width;
    const float y = (1.0f - (clip[1] / clip[3] * 0.5f + 0.5f)) * camera.height;
    if (!std::isfinite(x) || !std::isfinite(y)) return false;
    screen = ImVec2(x, y);
    if (depth) *depth = clip[3];
    return true;
}

void Draw(ImDrawList *dl, const Frame &frame, const Settings &settings,
    uint64_t now_ms, Stats *stats_out)
{
    Stats local_stats{};
    Stats &stats = stats_out ? *stats_out : local_stats;
    stats = {};
    if (!dl || !settings.enabled || !frame.camera.valid ||
        !frame.actors || frame.camera.width == 0 || frame.camera.height == 0) return;
    /* A held matrix is the last good sample, not a live one: cut it fast so a
       frozen camera can never keep skeletons of players behind you on screen. */
    const uint64_t grace_ms = frame.camera.is_held ? 250u : kCameraGraceMs;
    if (!frame.camera.sampled_ms || now_ms < frame.camera.sampled_ms ||
        now_ms - frame.camera.sampled_ms >= grace_ms) return;

    draw_radar(dl, frame, settings);
    if (settings.view_angles && finite3(frame.local_forward)) {
        constexpr float kRadToDeg = 57.2957795131f;
        const float forward_length = std::sqrt(
            frame.local_forward.x*frame.local_forward.x +
            frame.local_forward.y*frame.local_forward.y +
            frame.local_forward.z*frame.local_forward.z);
        if (std::isfinite(forward_length) && forward_length > 0.5f) {
            const Vec3 f{frame.local_forward.x/forward_length,
                frame.local_forward.y/forward_length,
                frame.local_forward.z/forward_length};
            const float yaw = std::atan2(f.z, f.x) * kRadToDeg;
            const float pitch = std::asin(std::max(-1.0f,
                std::min(1.0f, f.y))) * kRadToDeg;
            char text[64]{};
            std::snprintf(text, sizeof(text), "VIEW %.1f / %.1f", yaw, pitch);
            const ImVec2 pos(18.0f, 74.0f);
            dl->AddText(ImVec2(pos.x+1.0f,pos.y+1.0f),
                IM_COL32(0,0,0,220), text);
            dl->AddText(pos, settings.label_color, text);
        }
    }
    const uint32_t actor_count = std::min(frame.actor_count, kMaxActors);
    for (uint32_t i = 0; i < actor_count; ++i) {
        const Actor &actor = frame.actors[i];
        const Vec3 marker_world = actor.root;
        ++stats.actors_seen;
        if (!actor.identity || !finite3(actor.root) ||
            (actor.distance_valid && (!std::isfinite(actor.distance_m) ||
                actor.distance_m < 0.0f)) ||
            (actor.local && !settings.show_local) ||
            (actor.state == 2 && !settings.show_downed) ||
            (actor.state == 3 && !settings.show_dead) ||
            (actor.in_vehicle && !settings.show_vehicle)) continue;
        if (actor.distance_valid &&
            actor.distance_m > settings.max_distance_m) {
            const float arrow_range = settings.offscreen_range_m > 0.0f ?
                settings.offscreen_range_m : settings.max_distance_m;
            if (settings.offscreen_arrows && actor.distance_m <= arrow_range)
                draw_offscreen(dl, frame.camera, marker_world,
                    actor.color ? actor.color : settings.box_color);
            continue;
        }

        Bounds bounds{};
        const bool fresh_pose = pose_fresh(actor.pose, now_ms) &&
            (!actor.in_vehicle ||
                now_ms - actor.pose.sampled_ms < kVehiclePoseFreshMs);
        const bool usable_pose = fresh_pose && vehicle_pose_near_root(actor);
        const bool head_anchor_fresh=actor.has_head&&actor.head_sampled_ms&&
            now_ms>=actor.head_sampled_ms&&
            now_ms-actor.head_sampled_ms<kPoseFreshMs&&finite3(actor.head);
        if (actor.in_vehicle && actor.pose.valid && fresh_pose && !usable_pose)
            ++stats.vehicle_pose_rejected;
        if (actor.in_vehicle && !actor.vehicle_root_valid)
            ++stats.vehicles_without_root;
        bool have_bounds = usable_pose &&
            pose_bounds(frame.camera, actor, now_ms, bounds);
        if(!have_bounds&&!actor.in_vehicle&&head_anchor_fresh)
            have_bounds=anchored_bounds(frame.camera,actor,now_ms,bounds);
        bool vehicle_marker_fallback = false;
        if (actor.pose.valid && !fresh_pose) ++stats.rejected_pose_stale;
        if (!have_bounds && actor.in_vehicle) {
            ImVec2 marker{};
            float depth = 0.0f;
            if (Project(frame.camera, actor.root, marker, &depth)) {
                constexpr float radius = 7.0f;
                bounds = {marker.x-radius, marker.y-radius,
                    marker.x+radius, marker.y+radius, depth, true};
                have_bounds = true;
                vehicle_marker_fallback = true;
                ++stats.vehicle_marker_fallbacks;
            }
        }
        /* A recent pose can still be incomplete or project to too few visible
           joints. Keep the actor visible with its live root when that happens;
           the skeleton remains limited to a usable pose. */
        if (!have_bounds && !actor.in_vehicle &&
            settings.fallback_height_m > 0.0f) {
            const float fallback_height = settings.adaptive_boxes &&
                actor.state == 2 ? 0.82f : settings.fallback_height_m;
            have_bounds = estimated_bounds(frame.camera, actor,
                fallback_height, bounds);
        }
        const bool skeleton_pose_usable = settings.skeleton &&
            settings.skeleton_mode >= 2 && !actor.in_vehicle &&
            (!actor.distance_valid ||
                actor.distance_m <= settings.skeleton_distance_m) &&
            usable_pose;
        const bool skeleton_head_usable=settings.skeleton&&
            settings.skeleton_mode>=2&&!actor.in_vehicle&&
            (!actor.distance_valid||
                actor.distance_m<=settings.skeleton_distance_m)&&
            head_anchor_fresh;
        if (!have_bounds && (skeleton_pose_usable||skeleton_head_usable)) {
            Bounds skeleton_bounds{0.0f, 0.0f, 0.0f, 48.0f, 0.0f, true};
            const uint32_t segments = draw_skeleton(dl, frame.camera, actor,
                skeleton_bounds,
                actor.color ? actor.color : settings.skeleton_color,
                std::max(0.8f, settings.line_thickness),
                settings.skeleton_mode, settings.head_dot,
                settings.glow,
                settings.glow_color ? settings.glow_color : (actor.color ? actor.color : settings.skeleton_color),
                settings.glow_radius, settings.glow_opacity);
            ImVec2 head_screen{};
            const bool head_visible=(actor.pose.valid_mask&(1u<<4))&&
                Project(frame.camera,actor.pose.world[4],head_screen)||
                (skeleton_head_usable&&
                    Project(frame.camera,actor.head,head_screen));
            stats.skeleton_segments += segments;
            if (segments || head_visible) {
                ++stats.actors_drawn;
                if (actor.pose.fallback) ++stats.skel_fallback_drawn;
                else if(!actor.pose.valid&&skeleton_head_usable)
                    ++stats.skel_null_model;
                else ++stats.skel_ok;
                continue;
            }
        }
        if (!have_bounds) {
            ++stats.actors_rejected_bounds;
            if(actor.armor_item_state==2) {
                ImVec2 marker{};
                if(Project(frame.camera,actor.root,marker)&&
                    marker.x>=0.0f&&marker.y>=0.0f&&
                    marker.x<(float)frame.camera.width&&
                    marker.y<(float)frame.camera.height) {
                    marker.x=std::min(marker.x+12.0f,
                        (float)frame.camera.width-10.0f);
                    marker.y=std::max(10.0f,marker.y-10.0f);
                    draw_armor_plate_icon(dl,marker,18.0f,
                        IM_COL32(106,205,140,245));
                }
            }
            if (settings.offscreen_arrows) draw_offscreen(dl, frame.camera,
                marker_world, actor.color ? actor.color : settings.box_color);
            continue;
        }
        ++stats.actors_drawn;

        const ImU32 actor_color = actor.color ? actor.color : settings.box_color;
        // Classify the pose state without synthesizing missing joints.
        {
            int skel_reason = 0; // 0=ok
            if (settings.skeleton && settings.skeleton_mode >= 2) {
                if (!actor.pose.valid)
                    skel_reason = 1;  // null_model
                else if (!actor.pose.valid_mask)
                    skel_reason = 2;  // zero_bones
                else if (actor.in_vehicle && vehicle_marker_fallback)
                    skel_reason = 4;  // seated (vehicle compact marker drawn)
                else if (!fresh_pose)
                    skel_reason = 6;  // class_reject (too old)
                else if (actor.distance_valid &&
                    actor.distance_m > settings.skeleton_distance_m)
                    skel_reason = 5;  // dist_cull
            }
            const bool can_draw_skel = settings.skeleton && !vehicle_marker_fallback &&
                settings.skeleton_mode >= 2 &&
                (!actor.distance_valid ||
                    actor.distance_m <= settings.skeleton_distance_m) &&
                (usable_pose || skeleton_head_usable);
            if (can_draw_skel) {
                stats.skeleton_segments += draw_skeleton(dl, frame.camera, actor,
                    bounds, actor.color ? actor.color : settings.skeleton_color,
                    std::max(0.8f, settings.line_thickness),
                    settings.skeleton_mode, settings.head_dot,
                    settings.glow,
                     settings.glow_color ? settings.glow_color : (actor.color ? actor.color : settings.skeleton_color),
                     settings.glow_radius, settings.glow_opacity);
                if (actor.pose.fallback) ++stats.skel_fallback_drawn;
                else if(!actor.pose.valid&&skeleton_head_usable)
                    ++stats.skel_null_model;
                else ++stats.skel_ok;
            } else if (settings.skeleton && settings.skeleton_mode >= 2) {
                switch (skel_reason) {
                    case 1: ++stats.skel_null_model; break;
                    case 2: ++stats.skel_zero_bones; break;
                    case 3: ++stats.skel_stale_pose; break;
                    case 4: ++stats.skel_seated; break;
                    case 5: ++stats.skel_dist_cull; break;
                    default: ++stats.skel_class_reject; break;
                }
            }
        }
        if (settings.boxes) {
            draw_box(dl, bounds, actor_color,
                std::max(0.8f, settings.box_thickness), settings.box_style,
                settings.box_fill, settings.glow,
                settings.glow_color ? settings.glow_color : actor_color,
                settings.glow_radius, settings.glow_opacity);
            ++stats.boxes_drawn;
        }
        if (settings.health && !vehicle_marker_fallback &&
            std::isfinite(actor.health) &&
            std::isfinite(actor.health_max) && actor.health_max > 0.0f) {
            const float ratio = std::max(0.0f, std::min(1.0f,
                actor.health / actor.health_max));
            const float x = bounds.left - 6.0f;
            dl->AddRectFilled(ImVec2(x - 1.0f, bounds.top - 1.0f),
                ImVec2(x + 3.0f, bounds.bottom + 1.0f), IM_COL32(0,0,0,190));
            dl->AddRectFilled(ImVec2(x, bounds.top + (bounds.bottom - bounds.top) * (1.0f-ratio)),
                ImVec2(x + 2.0f, bounds.bottom), IM_COL32(70,230,105,245));
        }
        const bool armor_value_valid=std::isfinite(actor.armor)&&
            std::isfinite(actor.armor_max)&&actor.armor_max>0.0f&&
            actor.armor>=0.0f&&actor.armor<=actor.armor_max;
        if(settings.armor&&!vehicle_marker_fallback&&armor_value_valid) {
            const float x=bounds.right+4.0f;
            const ImVec2 track_min(x-1.0f,bounds.top-1.0f);
            const ImVec2 track_max(x+3.0f,bounds.bottom+1.0f);
            dl->AddRectFilled(track_min,track_max,IM_COL32(0,0,0,190));
            const float ratio=std::max(0.0f,std::min(1.0f,
                actor.armor/actor.armor_max));
            const float fill_top=bounds.top+
                (bounds.bottom-bounds.top)*(1.0f-ratio);
            if(ratio>0.0f)
                dl->AddRectFilled(ImVec2(x,fill_top),
                    ImVec2(x+2.0f,bounds.bottom),
                    IM_COL32(70,175,255,245));
        }

        int label_stacks[4] = {};
        auto draw_label = [&](const char *text, int position, ImU32 color) {
            if (!text || !text[0]) return;
            const float font_size = settings.label_font_size > 0.0f ?
                settings.label_font_size : ImGui::GetFontSize();
            const ImVec2 size = settings.label_font ?
                settings.label_font->CalcTextSizeA(font_size,
                    std::numeric_limits<float>::max(), 0.0f, text) :
                ImGui::CalcTextSize(text);
            const int slot = std::max(0, std::min(3, position));
            ImVec2 pos = label_position(bounds, size, slot, label_stacks[slot]++);
            pos.x = std::max(2.0f, std::min(pos.x,
                (float)frame.camera.width - size.x - 2.0f));
            pos.y = std::max(2.0f, std::min(pos.y,
                (float)frame.camera.height - size.y - 2.0f));
            if (settings.label_font) {
                dl->AddText(settings.label_font, font_size,
                    ImVec2(pos.x + 1.0f, pos.y + 1.0f),
                    IM_COL32(0,0,0,220), text);
                dl->AddText(settings.label_font, font_size, pos, color, text);
            } else {
                dl->AddText(ImVec2(pos.x + 1.0f, pos.y + 1.0f),
                    IM_COL32(0,0,0,220), text);
                dl->AddText(pos, color, text);
            }
        };
        auto draw_badge = [&](const char *text, int position, ImU32 bg_color, ImU32 text_color) {
            if (!text || !text[0]) return;
            const float font_size = settings.label_font_size > 0.0f ?
                settings.label_font_size : ImGui::GetFontSize();
            const ImVec2 size = settings.label_font ?
                settings.label_font->CalcTextSizeA(font_size,
                    std::numeric_limits<float>::max(), 0.0f, text) :
                ImGui::CalcTextSize(text);
            const float pad_x = 5.0f, pad_y = 2.0f;
            ImVec2 badge_size(size.x + pad_x * 2.0f, size.y + pad_y * 2.0f);
            const int slot = std::max(0, std::min(3, position));
            ImVec2 pos = label_position(bounds, badge_size, slot, label_stacks[slot]++);
            pos.x = std::max(2.0f, std::min(pos.x,
                (float)frame.camera.width - badge_size.x - 2.0f));
            pos.y = std::max(2.0f, std::min(pos.y,
                (float)frame.camera.height - badge_size.y - 2.0f));
            float rounding = badge_size.y * 0.5f;
            dl->AddRectFilled(pos, ImVec2(pos.x + badge_size.x, pos.y + badge_size.y),
                bg_color, rounding);
            ImVec2 text_pos(pos.x + pad_x, pos.y + pad_y);
            if (settings.label_font)
                dl->AddText(settings.label_font, font_size, text_pos, text_color, text);
            else
                dl->AddText(text_pos, text_color, text);
        };
        auto measure = [&](const char *text) {
            const float font_size = settings.label_font_size > 0.0f ?
                settings.label_font_size : ImGui::GetFontSize();
            if (settings.label_font)
                return settings.label_font->CalcTextSizeA(font_size,
                    std::numeric_limits<float>::max(), 0.0f, text);
            return ImGui::CalcTextSize(text);
        };
        /* Weapon row: silhouette icon on the left, name on the right, placed as
           one unit so the icon never lands on top of another label. */
        auto draw_weapon_row = [&](const char *text, int position, ImU32 color) {
            if (!text || !text[0]) return;
            const float font_size = settings.label_font_size > 0.0f ?
                settings.label_font_size : ImGui::GetFontSize();
            /* Icon only: the weapon name is intentionally not drawn on the ESP,
               so the row is sized from the glyph alone. */
            float box_h = settings.weapon_icon_size > 0.0f ?
                settings.weapon_icon_size : font_size;
            box_h = std::max(6.0f, std::min(64.0f, box_h));

            /* Real icon from the game build when the weapon is recognised. */
            const int icon_index = weapon_icon_tex::Find(text);
            const ImTextureID icon_tex = icon_index >= 0 ?
                weapon_icon_tex::Texture(icon_index) : (ImTextureID)0;
            char fallback_name[40]{};
            if (!icon_tex) {
                strncpy_s(fallback_name,sizeof(fallback_name),text,_TRUNCATE);
            }
            const ImVec2 name_size=fallback_name[0]?
                measure(fallback_name):ImVec2(0.0f,0.0f);
            float icon_w, icon_h;
            if (icon_tex) {
                float aspect = weapon_icon_tex::Aspect(icon_index);
                if (!(aspect > 0.05f)) aspect = kWeaponIconAspect;
                icon_h = box_h;
                icon_w = box_h * aspect;
                /* A full-length rifle icon is extremely wide; cap the row so a
                   single label cannot push across half the screen. */
                const float max_w = box_h * 3.4f;
                if (icon_w > max_w) {
                    icon_h = box_h * (max_w / icon_w);
                    icon_w = max_w;
                }
            } else {
                icon_h = box_h;
                icon_w = box_h * kWeaponIconAspect;
            }

            const float name_gap=name_size.x>0.0f?4.0f:0.0f;
            const ImVec2 total(icon_w+name_gap+name_size.x,
                std::max(icon_h,name_size.y));
            const int slot = std::max(0, std::min(3, position));
            ImVec2 pos = label_position(bounds, total, slot,
                label_stacks[slot]++);
            pos.x = std::max(2.0f, std::min(pos.x,
                (float)frame.camera.width - total.x - 2.0f));
            pos.y = std::max(2.0f, std::min(pos.y,
                (float)frame.camera.height - total.y - 2.0f));
            const ImVec2 icon_origin(pos.x,
                pos.y + (total.y - icon_h) * 0.5f);
            if (icon_tex) {
                /* Untinted: these are the game's own full-colour icons. */
                dl->AddImage(icon_tex, icon_origin,
                    ImVec2(icon_origin.x + icon_w, icon_origin.y + icon_h),
                    ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                    IM_COL32_WHITE);
            } else {
                draw_weapon_icon(dl, icon_origin, icon_h,
                    classify_weapon(text), color);
            }
            draw_weapon_level_badge(dl, icon_origin, icon_w, icon_h,
                weapon_level(text));
            if (name_size.x>0.0f) {
                const ImVec2 text_pos(pos.x+icon_w+name_gap,
                    pos.y+(total.y-name_size.y)*0.5f);
                if (settings.label_font) {
                    dl->AddText(settings.label_font,font_size,
                        ImVec2(text_pos.x+1.0f,text_pos.y+1.0f),
                        IM_COL32(0,0,0,220),fallback_name);
                    dl->AddText(settings.label_font,font_size,text_pos,
                        color,fallback_name);
                } else {
                    dl->AddText(ImVec2(text_pos.x+1.0f,text_pos.y+1.0f),
                        IM_COL32(0,0,0,220),fallback_name);
                    dl->AddText(text_pos,color,fallback_name);
                }
            }
        };
        auto draw_armor_row = [&](int position, ImU32 accent) {
            const float font_size = settings.label_font_size > 0.0f ?
                settings.label_font_size : ImGui::GetFontSize();
            const float icon_h = std::max(8.0f,std::min(32.0f,font_size+4.0f));
            const float icon_w = icon_h*0.78f;
            const ImVec2 row_size(icon_w,icon_h);
            const int slot = std::max(0,std::min(3,position));
            ImVec2 pos = label_position(bounds,row_size,
                slot,label_stacks[slot]++);
            pos.x = std::max(2.0f,std::min(pos.x,
                (float)frame.camera.width-icon_w-2.0f));
            pos.y = std::max(2.0f,std::min(pos.y,
                (float)frame.camera.height-icon_h-2.0f));
            draw_armor_plate_icon(dl,
                ImVec2(pos.x+icon_w*0.5f,pos.y+icon_h*0.5f),icon_h,accent);
        };
        if (settings.names && actor.name[0]) {
            draw_label(actor.name, settings.name_position,
                actor.color ? actor.color : settings.label_color);
        }
        if (settings.names && actor.role >= 1 && actor.role <= 7) {
            const char *role_text = role_name(actor.role);
            if (role_text[0]) {
                ImU32 role_bg = (actor.color & 0x00FFFFFFu) | (0xBBu << 24);
                draw_badge(role_text, settings.name_position,
                    role_bg, IM_COL32(255,255,255,255));
            }
        }
        if (actor.armor_item_state == 2) {
            draw_armor_row(settings.name_position,IM_COL32(106,205,140,245));
            draw_badge("COLETE", settings.name_position,
                IM_COL32(50,170,80,200), IM_COL32(255,255,255,255));
        } else if (actor.armor_item_state == 1) {
            draw_badge("SEM COLETE", settings.name_position,
                IM_COL32(180,55,65,210), IM_COL32(255,255,255,255));
        }
        if (settings.state_labels && actor.state == 2)
            draw_badge("CAIDO", settings.name_position,
                IM_COL32(255,190,80,200), IM_COL32(0,0,0,220));
        else if (settings.state_labels && actor.state == 3)
            draw_badge("MORTO", settings.name_position,
                IM_COL32(245,115,120,200), IM_COL32(0,0,0,220));
        if (settings.vehicle_state_label && actor.in_vehicle)
            draw_badge("VEICULO", settings.name_position,
                IM_COL32(255,205,95,200), IM_COL32(0,0,0,220));
        if (settings.weapon_icons && actor.weapon[0]) {
            draw_weapon_row(actor.weapon, settings.weapon_position,
                settings.label_color);
        }
        if (settings.distance && actor.distance_valid) {
            char distance[32]{};
            snprintf(distance, sizeof(distance), "%.0fm", actor.distance_m);
            draw_label(distance, settings.distance_position,
                settings.label_color);
        }
    }

    const uint32_t marker_count = std::min(frame.marker_count, kMaxMarkers);
    for (uint32_t i = 0; i < marker_count; ++i) {
        const Marker &marker = frame.markers[i];
        if (!marker.valid || !finite3(marker.world)) continue;
        ImVec2 screen{};
        if (!Project(frame.camera, marker.world, screen)) {
            ++stats.rejected_projection;
            continue;
        }
        const float radius = std::max(2.0f, settings.marker_size);
        const float thickness = std::max(0.5f, settings.marker_thickness);
        float marker_label_offset = radius + 8.0f;
        bool drew_weapon_texture = false;
        if (marker.icon_kind == MARKER_ICON_WEAPON &&
            marker.item_name[0]) {
            const int icon_index = weapon_icon_tex::Find(marker.item_name);
            const ImTextureID icon_tex = icon_index >= 0 ?
                weapon_icon_tex::Texture(icon_index) : (ImTextureID)0;
            if (icon_tex) {
                const float icon_h = std::max(16.0f, radius * 2.8f);
                float aspect = weapon_icon_tex::Aspect(icon_index);
                if (!(aspect > 0.05f)) aspect = kWeaponIconAspect;
                float icon_w = icon_h * aspect;
                const float max_w = icon_h * 3.4f;
                if (icon_w > max_w) icon_w = max_w;
                const ImVec2 icon_origin(screen.x - icon_w * 0.5f,
                    screen.y - icon_h * 0.5f);
                dl->AddImage(icon_tex, icon_origin,
                    ImVec2(icon_origin.x + icon_w, icon_origin.y + icon_h),
                    ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
                draw_weapon_level_badge(dl, icon_origin, icon_w, icon_h,
                    weapon_level(marker.item_name));
                marker_label_offset = icon_w * 0.5f + 5.0f;
                drew_weapon_texture = true;
            }
        }
        if (!drew_weapon_texture && marker.icon_kind != MARKER_ICON_NONE) {
            const float icon_h = std::max(16.0f, radius * 2.8f);
            draw_marker_icon(dl, screen, icon_h, marker.icon_kind,
                marker.color);
            marker_label_offset = icon_h * 0.39f + 5.0f;
        } else if (settings.marker_style == 1) {
            dl->AddRect(ImVec2(screen.x-radius,screen.y-radius),
                ImVec2(screen.x+radius,screen.y+radius),marker.color,1.5f,0,thickness);
        } else if (settings.marker_style == 2) {
            const ImVec2 top(screen.x,screen.y-radius),right(screen.x+radius,screen.y);
            const ImVec2 bottom(screen.x,screen.y+radius),left(screen.x-radius,screen.y);
            dl->AddLine(top,right,marker.color,thickness);
            dl->AddLine(right,bottom,marker.color,thickness);
            dl->AddLine(bottom,left,marker.color,thickness);
            dl->AddLine(left,top,marker.color,thickness);
        } else {
            dl->AddCircle(screen,radius,marker.color,16,thickness);
            dl->AddCircleFilled(screen,std::max(1.0f,radius*0.3f),marker.color,10);
        }
        if (settings.marker_labels && marker.label[0]) {
            const ImVec2 pos(screen.x + marker_label_offset, screen.y - 7.0f);
            if (settings.label_font && settings.label_font_size > 0.0f)
                dl->AddText(settings.label_font, settings.label_font_size,
                    pos, marker.color, marker.label);
            else
                dl->AddText(pos, marker.color, marker.label);
        }
        ++stats.markers_drawn;
    }
}

} // namespace study2
