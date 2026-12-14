#define NOMINMAX
#include "study2_recoil.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace study2 {
namespace {

constexpr float kRadiansToDegrees = 57.29577951308232f;

float wrap_degrees(float angle)
{
    while (angle > 180.0f) angle -= 360.0f;
    while (angle < -180.0f) angle += 360.0f;
    return angle;
}

bool camera_angles(Vec3 forward, float &yaw, float &pitch)
{
    const float length = std::sqrt(forward.x * forward.x +
        forward.y * forward.y + forward.z * forward.z);
    if (!std::isfinite(length) || length < 0.001f) return false;
    forward.x /= length;
    forward.y /= length;
    forward.z /= length;
    yaw = std::atan2(forward.x, forward.z) * kRadiansToDegrees;
    pitch = std::asin(std::max(-1.0f, std::min(1.0f, forward.y))) *
        kRadiansToDegrees;
    return std::isfinite(yaw) && std::isfinite(pitch);
}

} // namespace

void ResetRecoil(RecoilState &state)
{
    state = {};
}

RecoilResult UpdateRecoil(RecoilState &state, Vec3 camera_forward,
    int64_t camera_tick_us, const RecoilSettings &settings,
    bool new_camera_sample)
{
    RecoilResult result{};
    if (!new_camera_sample || camera_tick_us <= 0) return result;

    float yaw = 0.0f, pitch = 0.0f;
    if (!camera_angles(camera_forward, yaw, pitch)) {
        state.previous_valid = false;
        return result;
    }
    if (!state.previous_valid || camera_tick_us <= state.previous_tick_us) {
        state.previous_valid = true;
        state.previous_tick_us = camera_tick_us;
        state.previous_yaw = yaw;
        state.previous_pitch = pitch;
        return result;
    }

    const float delta_yaw = wrap_degrees(yaw - state.previous_yaw);
    const float delta_pitch = pitch - state.previous_pitch;
    state.previous_tick_us = camera_tick_us;
    state.previous_yaw = yaw;
    state.previous_pitch = pitch;

    /* T10: probe phase — 5 rising-edge fire events, log camera motion. */
    if (!state.probe_done && settings.foreground && settings.local_ready) {
        const bool fire_rising = settings.primary_fire_held && !state.fire_prev;
        state.fire_prev = settings.primary_fire_held;
        if (fire_rising) {
            state.probe_shots++;
            const float ap = std::fabs(delta_pitch), ay = std::fabs(delta_yaw);
            if (ap > state.probe_max_pitch) state.probe_max_pitch = ap;
            if (ay > state.probe_max_yaw) state.probe_max_yaw = ay;
            if (ap > 0.01f || ay > 0.01f) state.probe_motion_found = true;
        }
        if (state.probe_shots >= 5) {
            state.probe_done = true;
            if (!state.probe_motion_found)
                std::snprintf(state.probe_log, sizeof(state.probe_log),
                    "[RECOIL:PROBE] shots=%d max_pitch=%.4f max_yaw=%.4f [!] no_camera_motion — auto-disabled",
                    state.probe_shots, state.probe_max_pitch, state.probe_max_yaw);
            else
                std::snprintf(state.probe_log, sizeof(state.probe_log),
                    "[RECOIL:PROBE] shots=%d max_pitch=%.4f max_yaw=%.4f motion=ok — recoil active",
                    state.probe_shots, state.probe_max_pitch, state.probe_max_yaw);
        }
    }
    state.fire_prev = settings.primary_fire_held;

    if (!settings.enabled || settings.menu_open || !settings.foreground ||
        !settings.local_ready || !settings.primary_fire_held ||
        settings.aim_locked || !std::isfinite(delta_yaw) ||
        !std::isfinite(delta_pitch) || std::fabs(delta_yaw) > 20.0f ||
        std::fabs(delta_pitch) > 20.0f)
        return result;
    if (state.probe_done && !state.probe_motion_found) return result; /* T10: auto-disabled */

    const float strength = std::max(0.0f,
        std::min(100.0f, settings.strength_percent)) * 0.01f;
    const float gain = std::max(0.0f,
        std::min(300.0f, settings.counts_per_degree)) * strength;
    const float dx = delta_yaw * (float)settings.yaw_sign * gain;
    const float dy = delta_pitch * (float)settings.pitch_sign * gain;
    if (!std::isfinite(dx) || !std::isfinite(dy)) return result;

    result.move_x = (int32_t)std::lround(std::max(-1200.0f,
        std::min(1200.0f, dx)));
    result.move_y = (int32_t)std::lround(std::max(-1200.0f,
        std::min(1200.0f, dy)));
    result.apply = result.move_x != 0 || result.move_y != 0;
    return result;
}

} // namespace study2
