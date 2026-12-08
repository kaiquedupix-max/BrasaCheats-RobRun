// Study2 ESP renderer reconstructed from the static Ghidra evidence.
#define NOMINMAX
#include "study2_esp.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <limits>
#include <unordered_map>

namespace study2 {
namespace {

constexpr uint64_t kPoseFreshMs = 1500;
constexpr uint64_t kPoseStaleMs = 3500;
constexpr uint64_t kCameraGraceMs = 1500;
constexpr float kNearW = 0.001f;
constexpr float kMaxBoneLength = 2.5f;
constexpr float kRootSmoothingHz = 25.0f;
constexpr float kRootTeleportDistance = 15.0f;
constexpr uint64_t kRootHistoryKeepMs = 500;

struct RootHistory {
    Vec3 target{};
    Vec3 rendered{};
    Vec3 vehicle_target{};
    Vec3 vehicle_rendered{};
    int64_t entity_id = 0;
    uint64_t last_seen_ms = 0;
    bool vehicle_valid = false;
    bool initialized = false;
};

std::unordered_map<uint64_t, RootHistory> g_root_history;
uint64_t g_root_history_prune_ms = 0;
uint64_t g_last_draw_ms = 0;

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
    if (!actor.vehicle_root_valid || !finite3(actor.vehicle_root)) return false;
    uint32_t points = 0;
    for (uint32_t i = 0; i < kJointCount; ++i) {
        if ((actor.pose.valid_mask & (1u << i)) == 0) continue;
        const Vec3 point = actor.pose.world[i];
        if (!finite3(point) || length3(point, actor.vehicle_root) > 8.0f)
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
    Bounds &out, bool allow_stale = false)
{
    out = {};
    if (!allow_stale && !pose_fresh(actor.pose, now_ms)) return false;
    if (allow_stale && (!actor.pose.valid || !actor.pose.valid_mask)) return false;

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

void draw_box(ImDrawList *dl, const Bounds &b, ImU32 color, float thickness,
    int style, bool fill)
{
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
    int mode, bool head_dot)
{
    uint32_t drawn = 0;
    const Pose &pose = actor.pose;
    if (!pose.valid_mask) return 0;
    const bool have_head = (pose.valid_mask & (1u << 4)) != 0 &&
        finite3(pose.world[4]);
    if (have_head) {
        Vec3 head_world = pose.world[4];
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
        if ((pose.valid_mask & (1u << 5)) != 0 &&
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

        dl->AddLine(a, b, IM_COL32(0, 0, 0, 190), thickness + 3.0f);
        dl->AddLine(a, b, IM_COL32(12, 7, 3, 210), thickness + 1.8f);
        dl->AddLine(a, b, color, thickness);
        ++drawn;
    }
    return drawn;
}

void smooth_vec3(Vec3 &value, const Vec3 &target, float alpha)
{
    value.x += (target.x - value.x) * alpha;
    value.y += (target.y - value.y) * alpha;
    value.z += (target.z - value.z) * alpha;
}

void smooth_actor_root(Actor &actor, uint64_t now_ms, float dt_s)
{
    if (!actor.identity || !finite3(actor.root)) return;

    const Vec3 raw_root = actor.root;
    const Vec3 raw_vehicle = actor.vehicle_root;
    const bool vehicle_valid = actor.in_vehicle && actor.vehicle_root_valid &&
        finite3(raw_vehicle);

    RootHistory &history = g_root_history[actor.identity];
    const float jump = length3(raw_root, history.target);
    const bool reset = !history.initialized || history.entity_id != actor.entity_id ||
        !finite3(history.target) || !finite3(history.rendered) ||
        jump > kRootTeleportDistance;
    if (reset) {
        history.target = raw_root;
        history.rendered = raw_root;
        history.vehicle_target = raw_vehicle;
        history.vehicle_rendered = raw_vehicle;
        history.vehicle_valid = vehicle_valid;
    } else {
        history.target = raw_root;
        if (length3(history.rendered, history.target) > kRootTeleportDistance)
            history.rendered = history.target;
        if (vehicle_valid) {
            if (!history.vehicle_valid ||
                length3(raw_vehicle, history.vehicle_target) > kRootTeleportDistance) {
                history.vehicle_target = raw_vehicle;
                history.vehicle_rendered = raw_vehicle;
            } else {
                history.vehicle_target = raw_vehicle;
                if (length3(history.vehicle_rendered, history.vehicle_target) >
                    kRootTeleportDistance)
                    history.vehicle_rendered = history.vehicle_target;
            }
        } else {
            history.vehicle_valid = false;
        }
    }
    history.entity_id = actor.entity_id;
    history.initialized = true;
    history.last_seen_ms = now_ms;

    const float alpha = 1.0f - std::exp(-std::max(0.0f, dt_s) *
        kRootSmoothingHz);
    smooth_vec3(history.rendered, history.target, alpha);
    actor.root = history.rendered;
    if (vehicle_valid) {
        smooth_vec3(history.vehicle_rendered, history.vehicle_target, alpha);
        actor.vehicle_root = history.vehicle_rendered;
        history.vehicle_valid = true;
    }

    /* Keep the newest pose rigid. Translating every joint by the same root
       delta preserves bone lengths; interpolating joints independently is
       what causes stretched limbs. */
    if (actor.pose.valid) {
        const Vec3 delta = {
            actor.root.x - raw_root.x,
            actor.root.y - raw_root.y,
            actor.root.z - raw_root.z
        };
        for (uint32_t joint = 0; joint < kJointCount; ++joint) {
            if ((actor.pose.valid_mask & (1u << joint)) == 0 ||
                !finite3(actor.pose.world[joint])) continue;
            actor.pose.world[joint].x += delta.x;
            actor.pose.world[joint].y += delta.y;
            actor.pose.world[joint].z += delta.z;
        }
    }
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
        if (a.local || a.distance_m > settings.radar_range_m || !finite3(a.root)) continue;
        const Vec3 actor_world = a.in_vehicle && a.vehicle_root_valid ?
            a.vehicle_root : a.root;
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

} // namespace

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
    const uint64_t grace_ms = frame.camera.is_held ? 8000u : kCameraGraceMs;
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
    float dt_s = 0.0f;
    if (g_last_draw_ms && now_ms >= g_last_draw_ms)
        dt_s = std::min(0.1f, (float)(now_ms - g_last_draw_ms) * 0.001f);
    g_last_draw_ms = now_ms;

    const uint32_t actor_count = std::min(frame.actor_count, kMaxActors);
    for (uint32_t i = 0; i < actor_count; ++i) {
        Actor render_actor = frame.actors[i];
        smooth_actor_root(render_actor, now_ms, dt_s);
        const Actor &actor = render_actor;
        const Vec3 marker_world = actor.in_vehicle && actor.vehicle_root_valid ?
            actor.vehicle_root : actor.root;
        ++stats.actors_seen;
        if (!actor.identity || !finite3(actor.root) || actor.distance_m < 0.0f ||
            (actor.local && !settings.show_local) ||
            (actor.state == 2 && !settings.show_downed) ||
            (actor.state == 3 && !settings.show_dead) ||
            (actor.in_vehicle && !settings.show_vehicle)) continue;
        if (actor.distance_m > settings.max_distance_m) {
            const float arrow_range = settings.offscreen_range_m > 0.0f ?
                settings.offscreen_range_m : settings.max_distance_m;
            if (settings.offscreen_arrows && actor.distance_m <= arrow_range)
                draw_offscreen(dl, frame.camera, marker_world,
                    actor.color ? actor.color : settings.box_color);
            continue;
        }

        Bounds bounds{};
        const bool fresh_pose = pose_fresh(actor.pose, now_ms);
        const bool stale_ok = !fresh_pose && actor.pose.valid &&
            actor.pose.sampled_ms != 0 && now_ms >= actor.pose.sampled_ms &&
            now_ms - actor.pose.sampled_ms < kPoseStaleMs &&
            actor.pose.valid_mask != 0;
        const bool usable_pose = fresh_pose && vehicle_pose_near_root(actor);
        if (actor.in_vehicle && actor.pose.valid && fresh_pose && !usable_pose)
            ++stats.vehicle_pose_rejected;
        if (actor.in_vehicle && !actor.vehicle_root_valid)
            ++stats.vehicles_without_root;
        bool have_bounds = usable_pose &&
            pose_bounds(frame.camera, actor, now_ms, bounds);
        if (!have_bounds && stale_ok && vehicle_pose_near_root(actor))
            have_bounds = pose_bounds(frame.camera, actor, now_ms, bounds, true);
        bool vehicle_marker_fallback = false;
        if (actor.pose.valid && !fresh_pose && !stale_ok) ++stats.rejected_pose_stale;
        if (!have_bounds && actor.in_vehicle && actor.vehicle_root_valid) {
            ImVec2 marker{};
            float depth = 0.0f;
            if (Project(frame.camera, actor.vehicle_root, marker, &depth)) {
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
            actor.distance_m <= settings.skeleton_distance_m &&
            (usable_pose || stale_ok);
        if (!have_bounds && skeleton_pose_usable) {
            Bounds skeleton_bounds{0.0f, 0.0f, 0.0f, 48.0f, 0.0f, true};
            const uint32_t segments = draw_skeleton(dl, frame.camera, actor,
                skeleton_bounds,
                actor.color ? actor.color : settings.skeleton_color,
                std::max(0.8f, settings.line_thickness),
                settings.skeleton_mode, settings.head_dot);
            ImVec2 head_screen{};
            const bool head_visible = (actor.pose.valid_mask & (1u << 4)) &&
                Project(frame.camera, actor.pose.world[4], head_screen);
            stats.skeleton_segments += segments;
            if (segments || head_visible) {
                ++stats.actors_drawn;
                if (fresh_pose) ++stats.skel_ok;
                else ++stats.skel_stale_pose;
                continue;
            }
        }
        if (!have_bounds) {
            ++stats.actors_rejected_bounds;
            if (settings.offscreen_arrows) draw_offscreen(dl, frame.camera,
                marker_world, actor.color ? actor.color : settings.box_color);
            continue;
        }
        ++stats.actors_drawn;

        const ImU32 actor_color = actor.color ? actor.color : settings.box_color;
        // Classify skeleton reason; draw skeleton or fallback dot
        {
            int skel_reason = 0; // 0=ok
            if (settings.skeleton && settings.skeleton_mode >= 2) {
                if (!actor.pose.valid)
                    skel_reason = 1;  // null_model
                else if (!actor.pose.valid_mask)
                    skel_reason = 2;  // zero_bones
                else if (actor.in_vehicle && vehicle_marker_fallback)
                    skel_reason = 4;  // seated (vehicle compact marker drawn)
                else if (!fresh_pose && !stale_ok)
                    skel_reason = 6;  // class_reject (too old)
                else if (!fresh_pose)
                    skel_reason = 3;  // stale_pose (stale but within tolerance)
                else if (actor.distance_m > settings.skeleton_distance_m)
                    skel_reason = 5;  // dist_cull
            }
            const bool can_draw_skel = settings.skeleton && !vehicle_marker_fallback &&
                settings.skeleton_mode >= 2 &&
                actor.distance_m <= settings.skeleton_distance_m &&
                (usable_pose || stale_ok);
            if (can_draw_skel) {
                stats.skeleton_segments += draw_skeleton(dl, frame.camera, actor,
                    bounds, actor.color ? actor.color : settings.skeleton_color,
                    std::max(0.8f, settings.line_thickness),
                    settings.skeleton_mode, settings.head_dot);
                if (skel_reason == 3) ++stats.skel_stale_pose;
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
                if (skel_reason == 1 || skel_reason == 2 || skel_reason == 6) {
                    static const ImU32 fb_colors[] = {0,
                        IM_COL32(255,145,0,220),   // 1 null_model
                        IM_COL32(255,220,0,220),   // 2 zero_bones
                        IM_COL32(0,220,255,200),   // 3 stale (unused here)
                        IM_COL32(100,160,255,220), // 4 seated (unused here)
                        0,                          // 5 dist_cull (none)
                        IM_COL32(255,60,220,220)}; // 6 class_reject
                    static const char *fb_names[] = {
                        nullptr,nullptr,"ZERO","STALE","SEAT",nullptr,"REJ"};
                    const ImU32 fc = fb_colors[skel_reason];
                    const char *fn = fb_names[skel_reason];
                    Vec3 head_est = actor.root; head_est.y += 1.65f;
                    ImVec2 hs{};
                    if (Project(frame.camera, head_est, hs)) {
                        dl->AddCircleFilled(hs, 4.0f, fc, 16);
                        dl->AddCircle(hs, 4.0f, IM_COL32(0,0,0,180), 16, 1.5f);
                        if (fn) dl->AddText(ImVec2(hs.x+6.0f,hs.y-6.0f), fc, fn);
                        ++stats.skel_fallback_drawn;
                    }
                }
            }
        }
        if (settings.boxes) {
            draw_box(dl, bounds, actor_color,
                std::max(0.8f, settings.box_thickness), settings.box_style,
                settings.box_fill);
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
        if (settings.names) {
            char fallback[32]{};
            const char *name = actor.name[0] ? actor.name :
                (snprintf(fallback, sizeof(fallback), "#%lld",
                    (long long)actor.entity_id), fallback);
            draw_label(name, settings.name_position,
                actor.color ? actor.color : settings.label_color);
        }
        if (settings.state_labels && actor.state == 2)
            draw_label("DOWNED", settings.name_position,
                IM_COL32(255,190,80,245));
        else if (settings.state_labels && actor.state == 3)
            draw_label("DEAD", settings.name_position,
                IM_COL32(245,115,120,245));
        if (settings.vehicle_state_label && actor.in_vehicle)
            draw_label("IN VEHICLE", settings.name_position,
                IM_COL32(255,205,95,245));
        if (settings.weapons && actor.weapon[0]) {
            draw_label(actor.weapon, settings.weapon_position,
                settings.label_color);
        }
        if (settings.distance) {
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
        if (settings.marker_style == 1) {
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
            const ImVec2 pos(screen.x + 8.0f, screen.y - 7.0f);
            if (settings.label_font && settings.label_font_size > 0.0f)
                dl->AddText(settings.label_font, settings.label_font_size,
                    pos, marker.color, marker.label);
            else
                dl->AddText(pos, marker.color, marker.label);
        }
        ++stats.markers_drawn;
    }

    if (now_ms >= g_root_history_prune_ms + 1000) {
        g_root_history_prune_ms = now_ms;
        for (auto it = g_root_history.begin(); it != g_root_history.end();) {
            if (now_ms >= it->second.last_seen_ms &&
                now_ms - it->second.last_seen_ms > kRootHistoryKeepMs)
                it = g_root_history.erase(it);
            else
                ++it;
        }
    }
}

} // namespace study2
