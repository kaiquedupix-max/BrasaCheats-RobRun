#define NOMINMAX
#include "aimbot2.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include "../../../shared/kdrv4mc_shared.h"

namespace aimbot2 {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr uint64_t kPoseFreshMs = 800;
constexpr uint64_t kCameraFreshMs = 250;
constexpr int kSnapshotRetries = 8;
HANDLE g_mouse_device = INVALID_HANDLE_VALUE;
bool g_mouse_inject_error_logged = false;
bool g_mouse_device_failed = false;
uint64_t g_mouse_fail_tick = 0;
uint64_t g_mouse_fail_since = 0;
constexpr uint64_t kMouseRetryCooldownMs = 250;
constexpr uint64_t kMouseHandleReopenMs = 4000;

struct Snapshot {
    ActorStateBuffer actors;
    LivePoseRecord poses[ESP_ACTOR_CAPACITY];
    uint32_t pose_count;
    Study2CameraSnapshot camera;
};

struct JointOption {
    uint32_t joint;
    const char *english;
    const char *portuguese;
};

/* Keep this set aligned with the Stage20 handoff's joint-index convention.
   Index 3 = m_neck_jnt (neck), confirmed from study2_joint_names. */
const JointOption kJointOptions[] = {
    {0, "Hips", "Quadris"},
    {1, "Left shoulder", "Ombro esquerdo"},
    {2, "Chest", "Peito"},
    {3, "Neck", "Pescoco"},      /* T5: was mislabeled Right shoulder; bone=m_neck_jnt */
    {4, "Head", "Cabeca"},
    {10, "Right shoulder", "Ombro direito"},  /* T5b: r_arm_0_jnt */
    {12, "Left knee", "Joelho esquerdo"},
    {16, "Right knee", "Joelho direito"}
};

void emit(LogCallback log, const char *format, ...)
{
    if (!log || !format) return;
    char message[768] = {};
    va_list args;
    va_start(args, format);
    _vsnprintf_s(message, sizeof(message), _TRUNCATE, format, args);
    va_end(args);
    log(message);
}

int64_t read_sequence(const volatile int64_t *sequence)
{
    return InterlockedCompareExchange64(
        reinterpret_cast<volatile LONG64 *>(const_cast<volatile int64_t *>(sequence)),
        0, 0);
}

bool read_actor_buffer(LiveGameState *shared, ActorStateBuffer &out)
{
    if (!shared) return false;
    for (int attempt = 0; attempt < kSnapshotRetries; ++attempt) {
        const int64_t first = read_sequence(&shared->actor_sequence);
        if (first & 1) continue;

        const LONG selected = InterlockedCompareExchange(
            reinterpret_cast<volatile LONG *>(&shared->actor_active_buffer),
            0, 0) & 1;
        InterlockedIncrement(reinterpret_cast<volatile LONG *>(
            &shared->actor_readers[selected]));
        MemoryBarrier();

        const int64_t pinned_sequence = read_sequence(&shared->actor_sequence);
        const LONG pinned_buffer = InterlockedCompareExchange(
            reinterpret_cast<volatile LONG *>(&shared->actor_active_buffer),
            0, 0) & 1;
        if (pinned_sequence != first || (pinned_sequence & 1) ||
            pinned_buffer != selected) {
            InterlockedDecrement(reinterpret_cast<volatile LONG *>(
                &shared->actor_readers[selected]));
            continue;
        }

        memcpy(&out, &shared->actor_buffers[selected], sizeof(out));
        MemoryBarrier();
        const int64_t second = read_sequence(&shared->actor_sequence);
        const LONG active_after = InterlockedCompareExchange(
            reinterpret_cast<volatile LONG *>(&shared->actor_active_buffer),
            0, 0) & 1;
        InterlockedDecrement(reinterpret_cast<volatile LONG *>(
            &shared->actor_readers[selected]));

        if (first != second || (second & 1) || active_after != selected)
            continue;
        if (out.actors.magic != ESP_STATE_MAGIC ||
            out.actors.version != ESP_STATE_VERSION ||
            out.actors.entity_count > ESP_ACTOR_CAPACITY)
            return false;
        return true;
    }
    return false;
}

bool read_pose_snapshot(LiveGameState *shared, Snapshot &out)
{
    if (!shared) return false;
    for (int attempt = 0; attempt < kSnapshotRetries; ++attempt) {
        const int64_t first = read_sequence(&shared->pose_sequence);
        if (first & 1) continue;
        const uint32_t count = shared->pose_count;
        if (count > ESP_ACTOR_CAPACITY) return false;
        out.pose_count = count;
        if (count) memcpy(out.poses, shared->poses,
            count * sizeof(out.poses[0]));
        MemoryBarrier();
        const int64_t second = read_sequence(&shared->pose_sequence);
        if (first == second && !(second & 1)) return true;
    }
    return false;
}

bool read_camera_snapshot(LiveGameState *shared, Snapshot &out)
{
    if (!shared) return false;
    const volatile int64_t *sequence = &shared->camera.sequence;
    for (int attempt = 0; attempt < kSnapshotRetries; ++attempt) {
        const int64_t first = read_sequence(sequence);
        if (first & 1) continue;
        memcpy(&out.camera, &shared->camera, sizeof(out.camera));
        MemoryBarrier();
        const int64_t second = read_sequence(sequence);
        if (first == second && !(second & 1)) return true;
    }
    return false;
}

bool read_snapshot(LiveGameState *shared, Snapshot &out)
{
    return read_actor_buffer(shared, out.actors) &&
        read_pose_snapshot(shared, out) &&
        read_camera_snapshot(shared, out);
}

bool finite3(Vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) &&
        std::isfinite(value.z);
}

bool finite3(study2::Vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) &&
        std::isfinite(value.z);
}

uint32_t parse_joint_list(const wchar_t *text, uint32_t fallback)
{
    if (!text) return fallback;
    const wchar_t *cursor = text;
    uint32_t mask = 0;
    bool parsed = false;
    while (*cursor) {
        while (*cursor == L' ' || *cursor == L'\t' || *cursor == L',')
            ++cursor;
        if (!*cursor) break;
        wchar_t *end = nullptr;
        const long joint = wcstol(cursor, &end, 10);
        if (end == cursor) return fallback;
        parsed = true;
        if (joint >= 0 && joint < (long)kJointCount)
            mask |= 1u << (uint32_t)joint;
        cursor = end;
        while (*cursor == L' ' || *cursor == L'\t') ++cursor;
        if (*cursor && *cursor != L',') return fallback;
    }
    return parsed || !text[0] ? mask : fallback;
}

const LivePoseRecord *find_pose(const Snapshot &snapshot,
    const ActorStateTable &actors, uint32_t actor_index)
{
    const auto &actor = actors.e[actor_index];
    const LivePoseRecord *address_match = nullptr;
    for (uint32_t i = 0; i < snapshot.pose_count; ++i) {
        const LivePoseRecord &pose = snapshot.poses[i];
        if (!pose.addr) continue;
        if (actor.entity_id && pose.entity_id == actor.entity_id)
            return &pose;
        if (pose.addr == actor.addr) address_match = &pose;
    }
    return address_match;
}

float fov_radius_px(float fov_deg, float camera_fov_y, uint32_t height)
{
    if (!height || !std::isfinite(fov_deg) ||
        !std::isfinite(camera_fov_y) || camera_fov_y < 5.0f ||
        camera_fov_y > 120.0f)
        return 0.0f;
    const float wanted_half = std::max(1.0f, std::min(90.0f, fov_deg)) *
        (kPi / 360.0f);
    const float camera_half = camera_fov_y * (kPi / 360.0f);
    const float camera_tan = std::tan(camera_half);
    const float wanted_tan = std::tan(wanted_half);
    if (!std::isfinite(camera_tan) || camera_tan <= 0.0f ||
        !std::isfinite(wanted_tan) || wanted_tan <= 0.0f)
        return 0.0f;
    return wanted_tan / camera_tan * ((float)height * 0.5f);
}

uint32_t effective_pool(const Settings &settings)
{
    return settings.hitboxes & ~settings.ignore & kAllJointBits;
}

uint64_t next_random(State &state)
{
    if (!state.rng_state) {
        LARGE_INTEGER qpc{};
        QueryPerformanceCounter(&qpc);
        state.rng_state = (uint64_t)qpc.QuadPart ^ GetTickCount64() ^
            ((uint64_t)GetCurrentProcessId() << 32) ^ (uint64_t)GetCurrentThreadId();
        if (!state.rng_state) state.rng_state = 0x9E3779B97F4A7C15ULL;
    }
    uint64_t x = state.rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    state.rng_state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

uint32_t random_index(State &state, uint32_t count)
{
    if (count <= 1) return 0;
    const uint64_t threshold = ((uint64_t)0 - (uint64_t)count) % count;
    uint64_t value = 0;
    do { value = next_random(state); } while (value < threshold);
    return (uint32_t)(value % count);
}

void log_pool(LogCallback log, uint64_t actor, int selected,
    const int *pool, uint32_t count)
{
    char contents[192] = {};
    size_t used = 0;
    used += (size_t)_snprintf_s(contents, sizeof(contents), _TRUNCATE, "[");
    for (uint32_t i = 0; i < count && used < sizeof(contents) - 8; ++i) {
        const int written = _snprintf_s(contents + used,
            sizeof(contents) - used, _TRUNCATE, "%s%d", i ? "," : "",
            pool[i]);
        if (written < 0) break;
        used += (size_t)written;
    }
    _snprintf_s(contents + std::min(used, sizeof(contents) - 2),
        sizeof(contents) - std::min(used, sizeof(contents) - 2),
        _TRUNCATE, "]");
    emit(log, "[AIM2:RNG] actor=0x%llX joint=%d pool=%u contents=%s",
        (unsigned long long)actor, selected, count, contents);
}

void log_frame(LogCallback log, const Result &result, int smooth)
{
    emit(log, "[AIM2:FRAME] target=0x%llX joint=%d residual=%.3f dx=%.3f dy=%.3f step=%.0f,%.0f smooth=%d fov_px=%.3f actors=%u eligible=%u",
        (unsigned long long)result.target_addr, result.joint,
        result.residual, result.dx, result.dy, result.step_x, result.step_y,
        smooth, result.fov_px, result.actors, result.eligible);
}

void clear_target(State &state)
{
    state.target_addr = 0;
    state.target_joint = -1;
    state.remainder_x = 0.0f;
    state.remainder_y = 0.0f;
    state.watchdog_target = 0;
    state.watchdog_joint = -1;
    state.watchdog_frames = 0;
    state.watchdog_anchor_residual = 0.0f;
}

bool point_in_view(const ImVec2 &point, uint32_t width, uint32_t height)
{
    return std::isfinite(point.x) && std::isfinite(point.y) &&
        point.x >= 0.0f && point.y >= 0.0f &&
        point.x < (float)width && point.y < (float)height;
}

} // namespace

bool InitializeInput(LogCallback log)
{
    if (g_mouse_device != INVALID_HANDLE_VALUE) return true;
    g_mouse_device = CreateFileW(L"\\\\.\\RtcIo",
        GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_mouse_device == INVALID_HANDLE_VALUE) {
        emit(log, "[AIM2:INPUT] RtcIo device open failed win32=%lu; input disabled",
            GetLastError());
        return false;
    }
    g_mouse_inject_error_logged = false;
    g_mouse_device_failed = false;
    g_mouse_fail_since = 0;
    emit(log, "[AIM2:INPUT] path=MouClass device=RtcIo");
    return true;
}

bool MoveRelative(int32_t dx, int32_t dy, LogCallback log)
{
    if (dx == 0 && dy == 0) return true;
    if (g_mouse_device == INVALID_HANDLE_VALUE) return false;
    if (g_mouse_device_failed) {
        const uint64_t now = GetTickCount64();
        if (now - g_mouse_fail_tick < kMouseRetryCooldownMs) return false;
        if (g_mouse_fail_since && now - g_mouse_fail_since >= kMouseHandleReopenMs) {
            /* A driver service restart replaces the device object behind this
               handle, so every IOCTL on it keeps failing with a stale status.
               Re-open once the outage stops looking transient. */
            CloseHandle(g_mouse_device);
            g_mouse_device = INVALID_HANDLE_VALUE;
            g_mouse_fail_since = 0;
            InitializeInput(log);
        }
        g_mouse_device_failed = false;
        g_mouse_inject_error_logged = false;
        emit(log, "[AIM2:INPUT] retrying MouClass injection after cooldown");
    }

    KDRV4MC_INJECT input{};
    input.requested_count = 1;
    input.moves[0].dx = dx;
    input.moves[0].dy = dy;
    DWORD returned = 0;
    const BOOL ok_svc = DeviceIoControl(g_mouse_device, IOCTL_KDRV4MC_INJECT_RAW,
        &input, sizeof(input), &input, sizeof(input), &returned, nullptr);
    const DWORD svc_err = ok_svc ? 0 : GetLastError();
    const ULONG svc_consumed = input.consumed;

    if (ok_svc && returned >= 12 && svc_consumed >= 1) {
        static uint64_t last_diag_ms = 0;
        const uint64_t now = GetTickCount64();
        if (!last_diag_ms || now - last_diag_ms >= 500) {
            emit(log, "[AIM2:INJECT] svc OK consumed=%lu dx=%ld dy=%ld bytes=%lu",
                svc_consumed, (long)dx, (long)dy, returned);
            last_diag_ms = now;
        }
        if (g_mouse_fail_since) {
            emit(log, "[AIM2:INPUT] inject recovered after %llu ms (path=service)",
                (unsigned long long)(GetTickCount64() - g_mouse_fail_since));
            g_mouse_fail_since = 0;
        }
        return true;
    }

    if (!g_mouse_inject_error_logged) {
        emit(log, "[AIM2:INPUT] RtcIo service-callback failed ok=%d win32=%lu consumed=%lu bytes=%lu; trying INJECT_BUFFERED",
            ok_svc ? 1 : 0, svc_err, (unsigned long)svc_consumed, returned);
    }

    input = {};
    input.requested_count = 1;
    input.moves[0].dx = dx;
    input.moves[0].dy = dy;
    returned = 0;
    const BOOL ok_buf = DeviceIoControl(g_mouse_device, IOCTL_KDRV4MC_INJECT,
        &input, sizeof(input), &input, sizeof(input), &returned, nullptr);
    if (ok_buf && returned >= 12 && input.consumed >= 1) {
        if (!g_mouse_inject_error_logged) {
            emit(log, "[AIM2:INPUT] INJECT_BUFFERED fallback OK consumed=%lu", input.consumed);
            g_mouse_inject_error_logged = true;
        }
        if (g_mouse_fail_since) {
            emit(log, "[AIM2:INPUT] inject recovered after %llu ms (path=buffered)",
                (unsigned long long)(GetTickCount64() - g_mouse_fail_since));
            g_mouse_fail_since = 0;
        }
        return true;
    }

    if (!g_mouse_inject_error_logged) {
        emit(log, "[AIM2:INPUT] both paths failed svc=%d/%lu buf=%d/%lu; input disabled",
            ok_svc ? 1 : 0, svc_err, ok_buf ? 1 : 0, ok_buf ? 0UL : GetLastError());
        g_mouse_inject_error_logged = true;
    }
    if (!g_mouse_fail_since) g_mouse_fail_since = GetTickCount64();
    g_mouse_device_failed = true;
    g_mouse_fail_tick = GetTickCount64();
    return false;
}

void ShutdownInput()
{
    if (g_mouse_device != INVALID_HANDLE_VALUE) {
        CloseHandle(g_mouse_device);
        g_mouse_device = INVALID_HANDLE_VALUE;
    }
    g_mouse_device_failed = false;
    g_mouse_fail_since = 0;
}

Settings DefaultSettings()
{
    Settings settings{};
    settings.enabled = true;
    settings.key = 0x02;
    settings.fov_deg = 12.0f;
    settings.smooth = 4;
    settings.hitboxes = 1u << 4;
    settings.ignore = 1u << 2;
    settings.show_fov = true;
    settings.priority = 0;
    settings.role_police = -1;
    settings.role_civilian = -1;
    settings.ignore_downed = false;
    return settings;
}

void LoadSettings(const wchar_t *ini_path, Settings &settings)
{
    settings = DefaultSettings();
    if (!ini_path || !ini_path[0]) return;

    wchar_t text[128] = {};
    GetPrivateProfileStringW(L"Aim2", L"Enabled", L"1", text,
        (DWORD)_countof(text), ini_path);
    settings.enabled = wcstol(text, nullptr, 10) != 0;

    GetPrivateProfileStringW(L"Aim2", L"Key", L"0x02", text,
        (DWORD)_countof(text), ini_path);
    wchar_t *end = nullptr;
    long key = wcstol(text, &end, 0);
    if (end != text) settings.key = (int)std::max(1L, std::min(255L, key));

    GetPrivateProfileStringW(L"Aim2", L"FovDeg", L"12.0", text,
        (DWORD)_countof(text), ini_path);
    end = nullptr;
    const float fov = wcstof(text, &end);
    if (end != text && std::isfinite(fov))
        settings.fov_deg = std::max(1.0f, std::min(90.0f, fov));

    GetPrivateProfileStringW(L"Aim2", L"Smooth", L"4", text,
        (DWORD)_countof(text), ini_path);
    end = nullptr;
    const long smooth = wcstol(text, &end, 10);
    if (end != text) settings.smooth = (int)std::max(1L, std::min(20L, smooth));

    GetPrivateProfileStringW(L"Aim2", L"Hitboxes", L"4", text,
        (DWORD)_countof(text), ini_path);
    settings.hitboxes = parse_joint_list(text, settings.hitboxes);
    GetPrivateProfileStringW(L"Aim2", L"Ignore", L"2", text,
        (DWORD)_countof(text), ini_path);
    settings.ignore = parse_joint_list(text, settings.ignore);

    GetPrivateProfileStringW(L"Aim2", L"IgnorePolice", L"0", text,
        (DWORD)_countof(text), ini_path);
    settings.ignore_police = wcstol(text, nullptr, 10) != 0;
    GetPrivateProfileStringW(L"Aim2", L"IgnoreParty", L"0", text,
        (DWORD)_countof(text), ini_path);
    settings.ignore_party = wcstol(text, nullptr, 10) != 0;
    GetPrivateProfileStringW(L"Aim2", L"IgnoreClan", L"0", text,
        (DWORD)_countof(text), ini_path);
    settings.ignore_clan = wcstol(text, nullptr, 10) != 0;
    GetPrivateProfileStringW(L"Aim2", L"IgnoreCivilian", L"0", text,
        (DWORD)_countof(text), ini_path);
    settings.ignore_civilian = wcstol(text, nullptr, 10) != 0;
    GetPrivateProfileStringW(L"Aim2", L"IgnoreDowned", L"0", text,
        (DWORD)_countof(text), ini_path);
    settings.ignore_downed = wcstol(text, nullptr, 10) != 0;
    GetPrivateProfileStringW(L"Aim2", L"ShowFov", L"1", text,
        (DWORD)_countof(text), ini_path);
    settings.show_fov = wcstol(text, nullptr, 10) != 0;

    GetPrivateProfileStringW(L"Aim2", L"Priority", L"crosshair", text,
        (DWORD)_countof(text), ini_path);
    if (_wcsicmp(text, L"character") == 0) settings.priority = 1;
    else if (_wcsicmp(text, L"balanced") == 0) settings.priority = 2;
    else if (_wcsicmp(text, L"crosshair") == 0) settings.priority = 0;
    else {
        end = nullptr;
        const long priority = wcstol(text, &end, 10);
        if (end != text) settings.priority = (int)priority;
    }
    settings.priority = std::max(0, std::min(2, settings.priority));

    GetPrivateProfileStringW(L"Aim2", L"RolePolice", L"-1", text,
        (DWORD)_countof(text), ini_path);
    end = nullptr;
    long role = wcstol(text, &end, 10);
    if (end != text) settings.role_police = (int)std::max(-1L,
        std::min(255L, role));
    GetPrivateProfileStringW(L"Aim2", L"RoleCivilian", L"-1", text,
        (DWORD)_countof(text), ini_path);
    end = nullptr;
    role = wcstol(text, &end, 10);
    if (end != text) settings.role_civilian = (int)std::max(-1L,
        std::min(255L, role));
}

bool SaveSettings(const wchar_t *ini_path, const Settings &source)
{
    if (!ini_path || !ini_path[0]) return false;
    Settings settings = source;
    settings.key = std::max(1, std::min(255, settings.key));
    settings.fov_deg = std::max(1.0f, std::min(90.0f, settings.fov_deg));
    settings.smooth = std::max(1, std::min(20, settings.smooth));
    settings.hitboxes &= kAllJointBits;
    settings.ignore &= kAllJointBits;
    settings.priority = std::max(0, std::min(2, settings.priority));
    settings.role_police = std::max(-1, std::min(255, settings.role_police));
    settings.role_civilian = std::max(-1, std::min(255, settings.role_civilian));

    wchar_t text[128] = {};
    bool ok = true;
    auto write = [&](const wchar_t *key, const wchar_t *value) {
        if (!WritePrivateProfileStringW(L"Aim2", key, value, ini_path))
            ok = false;
    };
    write(L"Enabled", settings.enabled ? L"1" : L"0");
    swprintf_s(text, _countof(text), L"0x%02X", (unsigned)settings.key);
    write(L"Key", text);
    swprintf_s(text, _countof(text), L"%.1f", settings.fov_deg);
    write(L"FovDeg", text);
    swprintf_s(text, _countof(text), L"%d", settings.smooth);
    write(L"Smooth", text);

    auto write_list = [&](const wchar_t *key, uint32_t mask) {
        wchar_t list[96] = {};
        size_t used = 0;
        for (uint32_t joint = 0; joint < kJointCount; ++joint) {
            if (!(mask & (1u << joint))) continue;
            const int written = _snwprintf_s(list + used, _countof(list) - used,
                _TRUNCATE, L"%s%u", used ? L"," : L"", joint);
            if (written < 0) { ok = false; return; }
            used += (size_t)written;
        }
        write(key, list);
    };
    write_list(L"Hitboxes", settings.hitboxes);
    write_list(L"Ignore", settings.ignore);
    write(L"IgnorePolice", settings.ignore_police ? L"1" : L"0");
    write(L"IgnoreParty", settings.ignore_party ? L"1" : L"0");
    write(L"IgnoreClan", settings.ignore_clan ? L"1" : L"0");
    write(L"IgnoreCivilian", settings.ignore_civilian ? L"1" : L"0");
    write(L"IgnoreDowned", settings.ignore_downed ? L"1" : L"0");
    write(L"ShowFov", settings.show_fov ? L"1" : L"0");
    static const wchar_t *priority_names[] = {
        L"crosshair", L"character", L"balanced"};
    write(L"Priority", priority_names[settings.priority]);
    swprintf_s(text, _countof(text), L"%d", settings.role_police);
    write(L"RolePolice", text);
    swprintf_s(text, _countof(text), L"%d", settings.role_civilian);
    write(L"RoleCivilian", text);
    return ok;
}

static bool draw_hitbox_mannequin(Settings &settings, bool english,
    ImTextureID mannequin, const DollPoint *points, uint32_t point_count,
    float canvas_height)
{
    bool changed = false;
    /* T6: no black rect — draw over panel background. */
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const float canvas_width = std::max(120.0f, available.x);
    ImVec2 canvas_size(canvas_width, canvas_height);
    const ImVec2 canvas_origin = ImGui::GetCursorScreenPos();
    const float image_height = std::max(120.0f, canvas_height - 12.0f);
    const float aspect = 0.575f;
    const float image_width = std::min(image_height * aspect,
        std::max(80.0f, canvas_size.x - 24.0f));
    const ImVec2 image_min(canvas_origin.x + (canvas_size.x - image_width) * 0.5f,
        canvas_origin.y + 6.0f);
    const ImVec2 image_max(image_min.x + image_width,
        image_min.y + image_height);
    if (mannequin) {
        ImGui::SetCursorScreenPos(image_min);
        ImGui::Image(mannequin, ImVec2(image_width, image_height),
            ImVec2(0, 0), ImVec2(1, 1));
        ImGui::SetCursorScreenPos(canvas_origin);
    }
    ImGui::InvisibleButton("##Aim2HitboxMannequin", canvas_size);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList *draw = ImGui::GetWindowDrawList();
    if (!mannequin) {
        const ImVec2 head(image_min.x + image_width * 0.5f,
            image_min.y + image_height * 0.11f);
        const ImVec2 neck(head.x, image_min.y + image_height * 0.20f);
        const ImVec2 chest(head.x, image_min.y + image_height * 0.39f);
        const ImVec2 hips(head.x, image_min.y + image_height * 0.57f);
        const ImVec2 left_shoulder(image_min.x + image_width * 0.30f,
            image_min.y + image_height * 0.30f);
        const ImVec2 right_shoulder(image_min.x + image_width * 0.70f,
            image_min.y + image_height * 0.30f);
        draw->AddCircleFilled(head, 24.0f, IM_COL32(76, 78, 86, 255), 24);
        draw->AddLine(neck, hips, IM_COL32(76, 78, 86, 255), 28.0f);
        draw->AddLine(left_shoulder, right_shoulder,
            IM_COL32(76, 78, 86, 255), 18.0f);
        draw->AddLine(hips, ImVec2(image_min.x + image_width * 0.38f,
            image_min.y + image_height * 0.82f), IM_COL32(76, 78, 86, 255), 18.0f);
        draw->AddLine(hips, ImVec2(image_min.x + image_width * 0.62f,
            image_min.y + image_height * 0.82f), IM_COL32(76, 78, 86, 255), 18.0f);
    }

    int clicked_joint = -1;
    float clicked_distance = INFINITY;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (points && hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
        ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
        for (uint32_t i = 0; i < point_count; ++i) {
            const DollPoint &point = points[i];
            if (point.joint >= kJointCount) continue;
            const ImVec2 center(image_min.x + point.x * image_width,
                image_min.y + point.y * image_height);
            const float dx = mouse.x - center.x;
            const float dy = mouse.y - center.y;
            const float radius = std::max(12.0f,
                point.hit_radius * image_height * 0.42f);
            const float distance = dx * dx + dy * dy;
            if (distance <= radius * radius && distance < clicked_distance) {
                clicked_joint = (int)point.joint;
                clicked_distance = distance;
            }
        }
    }
    if (clicked_joint >= 0) {
        const uint32_t bit = 1u << (uint32_t)clicked_joint;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            settings.hitboxes ^= bit;
        else
            settings.ignore ^= bit;
        changed = true;
    }

    if (points) {
        for (uint32_t i = 0; i < point_count; ++i) {
            const DollPoint &point = points[i];
            if (point.joint >= kJointCount) continue;
            const uint32_t bit = 1u << point.joint;
            const bool selected = (settings.hitboxes & bit) != 0;
            const bool ignored = (settings.ignore & bit) != 0;
            const ImVec2 center(image_min.x + point.x * image_width,
                image_min.y + point.y * image_height);
            const float radius = std::max(7.0f,
                point.hit_radius * image_height * 0.16f);
            const ImU32 fill = ignored ? IM_COL32(120, 120, 128, 92) :
                selected ? IM_COL32(255, 64, 76, 220) :
                IM_COL32(105, 205, 220, 150);
            const ImU32 outline = ignored ? IM_COL32(145, 145, 152, 135) :
                selected ? IM_COL32(255, 90, 100, 255) :
                IM_COL32(120, 225, 238, 230);
            draw->AddCircleFilled(center, radius, fill, 20);
            draw->AddCircle(center, radius, outline, 20,
                selected && !ignored ? 2.0f : 1.0f);
        }
    }
    const char *joint_name = english ? "none" : "nenhum";
    for (uint32_t i = 0; i < sizeof(kJointOptions)/sizeof(kJointOptions[0]); i++) {
        if (settings.hitboxes & (1u << kJointOptions[i].joint)) {
            joint_name = english ? kJointOptions[i].english : kJointOptions[i].portuguese;
            break;
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(canvas_origin.x, canvas_origin.y + canvas_height + 2.0f));
    ImGui::TextDisabled(english ? "Joint: %s" : "Articulacao: %s", joint_name);
    return changed;
}

bool DrawSettings(Settings &settings, bool english, ImTextureID mannequin,
    const DollPoint *points, uint32_t point_count)
{
    bool changed = false;
    static bool waiting_for_key = false;
    static bool wait_for_input_release = false;
    static uint64_t listen_after_ms = 0;

    if (ImGui::BeginTable("##Aim2TwoColumnLayout", 2,
        ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp,
        ImVec2(0, 0))) {
        ImGui::TableSetupColumn("##Aim2Controls",
            ImGuiTableColumnFlags_WidthFixed, 310.0f);
        ImGui::TableSetupColumn("##Aim2Doll", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextColumn();

        ImGui::TextColored(ImVec4(0.72f,0.07f,0.13f,1.0f),
            english ? "AIM ASSIST" : "ASSISTENCIA DE MIRA");
        ImGui::Separator();
        if (ImGui::Checkbox(english ? "Aimbot active (F6)" : "Aimbot ativo (F6)", &settings.enabled))
            changed = true;
        char bind_button[96] = {};
        if (waiting_for_key) {
            snprintf(bind_button, sizeof(bind_button), "%s",
                english ? "Press a key or mouse button..." :
                    "Aperte uma tecla ou botao do mouse...");
        } else {
            snprintf(bind_button, sizeof(bind_button), "%s: 0x%02X",
                english ? "Change aim key" : "Alterar tecla da mira",
                (unsigned)settings.key);
        }
        if (ImGui::Button(bind_button, ImVec2(-1.0f, 0.0f))) {
            waiting_for_key = true;
            wait_for_input_release = true;
            listen_after_ms = GetTickCount64() + 120;
        }
        if (waiting_for_key && GetTickCount64() >= listen_after_ms) {
            int pressed_key = 0;
            for (int key = 1; key < 256; ++key) {
                if (GetAsyncKeyState(key) & 0x8000) {
                    pressed_key = key;
                    break;
                }
            }
            if (wait_for_input_release) {
                if (!pressed_key) wait_for_input_release = false;
            } else if (pressed_key == VK_ESCAPE) {
                waiting_for_key = false;
            } else if (pressed_key) {
                settings.key = pressed_key;
                waiting_for_key = false;
                changed = true;
            }
        }
        ImGui::TextDisabled(english ? "Current bind: 0x%02X" :
            "Tecla atual: 0x%02X", (unsigned)settings.key);

        ImGui::Spacing();
        if (ImGui::SliderFloat(english ? "FOV (degrees)" : "FOV (graus)",
            &settings.fov_deg, 1.0f, 90.0f, "%.1f deg")) {
            settings.fov_deg = std::max(1.0f, std::min(90.0f, settings.fov_deg));
            changed = true;
        }
        if (ImGui::SliderInt(english ? "Smoothing" : "Suaviza\xc3\xa7\xc3\xa3o",
            &settings.smooth, 1, 20)) {
            settings.smooth = std::max(1, std::min(20, settings.smooth));
            changed = true;
        }
        if (ImGui::Checkbox(english ? "Show FOV circle" : "Exibir c\xc3\xadrculo FOV",
            &settings.show_fov)) changed = true;
        static const char *priority_en[] = {"Crosshair", "Character", "Balanced"};
        static const char *priority_pt[] = {"Mira", "Personagem", "Equilibrado"};
        if (ImGui::Combo(english ? "Priority" : "Prioridade", &settings.priority,
            english ? priority_en : priority_pt, 3)) changed = true;

        ImGui::Separator();
        if (ImGui::Checkbox(english ? "Ignore police" : "Ignorar policiais",
            &settings.ignore_police)) changed = true;
        if (ImGui::Checkbox(english ? "Ignore party" : "Ignorar grupo",
            &settings.ignore_party)) changed = true;
        if (ImGui::Checkbox(english ? "Ignore clan" : "Ignorar cl\xc3\xa3",
            &settings.ignore_clan)) changed = true;
        if (ImGui::Checkbox(english ? "Ignore civilians" : "Ignorar civis",
            &settings.ignore_civilian)) changed = true;
        if (ImGui::Checkbox(english ? "Ignore downed" : "Ignorar derrubados",
            &settings.ignore_downed)) changed = true;
        ImGui::TextDisabled(english ? "Role mapping: police=%d civilian=%d (Aim2 ini)" :
            "Mapa de fun\xc3\xa7\xc3\xa3o: policial=%d civil=%d (ini Aim2)",
            settings.role_police, settings.role_civilian);

        ImGui::TableNextColumn();
        ImGui::TextUnformatted(english ? "CLICK DIRECTLY ON A BODY PART" : "CLIQUE DIRETAMENTE NO MEMBRO");
        ImGui::Separator();
        /* T6: fixed height from constant. */
        if (draw_hitbox_mannequin(settings, english, mannequin, points,
            point_count, kDollCanvasHeight)) changed = true;
        ImGui::EndTable();
    }
    return changed;
}

void Reset(State &state)
{
    const uint64_t rng = state.rng_state;
    state = {};
    state.rng_state = rng;
    state.target_joint = -1;
    state.watchdog_joint = -1;
}

void Update(State &state, const Settings &settings, LiveGameState *shared,
    bool menu_open, bool foreground, uint64_t now_ms,
    LogCallback log, Result &result)
{
    static Snapshot snapshot{};
    result = {};
    result.joint = -1;
    result.fov_px = state.last_result.fov_px;

    /* T5: log joint table once per session */
    static bool joints_logged = false;
    if (!joints_logged && log) {
        joints_logged = true;
        for (uint32_t i = 0; i < (uint32_t)(sizeof(kJointOptions)/sizeof(kJointOptions[0])); ++i)
            emit(log, "[JOINTS] i=%u name_en=%s name_pt=%s",
                kJointOptions[i].joint, kJointOptions[i].english, kJointOptions[i].portuguese);
    }

    const bool key_down = settings.key > 0 &&
        (GetAsyncKeyState(settings.key) & 0x8000) != 0;
    const bool armed = settings.enabled && key_down && !menu_open && foreground;
    if (!armed) {
        if (state.active_previous ||
            (!settings.enabled && !state.disabled_release_logged)) {
            emit(log, "[AIM2:RELEASE] enabled=%d key_down=%d menu=%d foreground=%d",
                settings.enabled ? 1 : 0, key_down ? 1 : 0,
                menu_open ? 1 : 0, foreground ? 1 : 0);
        }
        state.disabled_release_logged = !settings.enabled;
        state.active_previous = false;
        state.last_camera_sequence = 0;
        clear_target(state);
        result.active = false;
        state.last_result = result;
        return;
    }

    result.active = true;
    state.disabled_release_logged = false;
    if (!state.active_previous) {
        clear_target(state);
        state.last_camera_sequence = 0;
    }
    state.active_previous = true;

    if (!shared) {
        result = state.last_result;
        result.active = true;
        result.snapshot_ok = false;
        result.input_attempted = false;
        result.input_accepted = false;
        result.step_x = result.step_y = 0.0f;
        return;
    }
    const int64_t published_camera_sequence =
        read_sequence(&shared->camera.sequence);
    if (!(published_camera_sequence & 1) && published_camera_sequence == 0) {
        result = state.last_result;
        result.active = true;
        result.snapshot_ok = false;
        result.input_attempted = false;
        result.input_accepted = false;
        result.step_x = result.step_y = 0.0f;
        return;
    }
    if (!(published_camera_sequence & 1) &&
        (uint64_t)published_camera_sequence == state.last_camera_sequence) {
        result = state.last_result;
        result.active = true;
        result.snapshot_ok = true;
        result.input_attempted = false;
        result.input_accepted = false;
        result.step_x = result.step_y = 0.0f;
        return;
    }
    if (published_camera_sequence & 1) {
        result = state.last_result;
        result.active = true;
        result.snapshot_ok = false;
        result.input_attempted = false;
        result.input_accepted = false;
        result.step_x = result.step_y = 0.0f;
        if (!state.last_snapshot_log_ms ||
            now_ms - state.last_snapshot_log_ms >= 250) {
            emit(log, "[AIM2:SNAPSHOT] camera sequence is odd; retaining target=0x%llX and sending no input",
                (unsigned long long)state.target_addr);
            state.last_snapshot_log_ms = now_ms;
        }
        return;
    }

    if (!read_snapshot(shared, snapshot)) {
        result = state.last_result;
        result.active = true;
        result.snapshot_ok = false;
        result.input_attempted = false;
        result.input_accepted = false;
        result.step_x = result.step_y = 0.0f;
        if (!state.last_snapshot_log_ms ||
            now_ms - state.last_snapshot_log_ms >= 250) {
            emit(log, "[AIM2:SNAPSHOT] retry failed; retaining target=0x%llX and sending no input",
                (unsigned long long)state.target_addr);
            state.last_snapshot_log_ms = now_ms;
        }
        state.last_result = result;
        return;
    }
    state.last_camera_sequence = (uint64_t)snapshot.camera.sequence;
    result.snapshot_ok = true;

    const ActorStateTable &actors = snapshot.actors.actors;
    const uint32_t actor_count = std::min(actors.entity_count,
        (uint32_t)ESP_ACTOR_CAPACITY);
    result.actors = actor_count;

    const Study2CameraSnapshot &camera_source = snapshot.camera;
    const bool camera_fresh = camera_source.valid && camera_source.width &&
        camera_source.height && camera_source.sampled_ms &&
        now_ms >= camera_source.sampled_ms &&
        now_ms - camera_source.sampled_ms < kCameraFreshMs &&
        std::isfinite(camera_source.fov_y) && camera_source.fov_y >= 5.0f &&
        camera_source.fov_y <= 120.0f;
    const float radius = camera_fresh ? fov_radius_px(settings.fov_deg,
        camera_source.fov_y, camera_source.height) : 0.0f;
    result.fov_px = radius;
    if (!camera_fresh || radius <= 0.0f) {
        result.target_addr = state.target_addr;
        result.joint = state.target_joint;
        emit(log, "[AIM2:CAMERA] invalid or stale camera; target=0x%llX input=none",
            (unsigned long long)state.target_addr);
        log_frame(log, result, settings.smooth);
        state.last_result = result;
        return;
    }

    study2::Camera camera{};
    memcpy(camera.world_to_clip, camera_source.world_to_clip,
        sizeof(camera.world_to_clip));
    camera.width = camera_source.width;
    camera.height = camera_source.height;
    camera.sampled_ms = camera_source.sampled_ms;
    camera.is_held = camera_source.is_held != 0;
    camera.valid = true;

    const uint32_t pool_mask = effective_pool(settings);
    if (!pool_mask) {
        clear_target(state);
        log_frame(log, result, settings.smooth);
        state.last_result = result;
        return;
    }

    float center_x = (float)camera.width * 0.5f;
    float center_y = (float)camera.height * 0.5f;
    float best_score = INFINITY;
    float best_distance = INFINITY;
    float best_screen_score = INFINITY;
    uint64_t best_addr = 0;
    const LivePoseRecord *best_pose = nullptr;
    int eligible_joints[(int)kJointCount] = {};
    ImVec2 eligible_screens[(int)kJointCount] = {};
    uint32_t eligible_joint_count = 0;
    static uint64_t filter_log_ms[ESP_ACTOR_CAPACITY] = {};
    static uint64_t filter_log_addr[ESP_ACTOR_CAPACITY] = {};

    for (uint32_t i = 0; i < actor_count; ++i) {
        const auto &actor = actors.e[i];
        if (!actor.addr || actor.is_local || !finite3(actor.pos) ||
            !std::isfinite(actor.dist) || actor.dist < 0.0f)
            continue;

        /* typed_role: 1=cop, 2=robber, 3=citizen, 4=settler, 0=unknown */
        const int typed_role = (int)snapshot.actors.role[i];
        const bool party = snapshot.actors.same_party[i] != 0;
        const char *actor_clan = snapshot.actors.clan_tag[i];
        const char *local_clan = snapshot.actors.local_clan_tag;
        const bool clan = actor_clan[0] && local_clan[0] &&
            _stricmp(actor_clan, local_clan) == 0;
        const bool police = settings.ignore_police && typed_role == 1;
        const bool civilian = settings.ignore_civilian &&
            (typed_role == 3 || typed_role == 4);
        const bool ignore_party = settings.ignore_party && party;
        const bool ignore_clan = settings.ignore_clan && clan;
        const bool downed = settings.ignore_downed &&
            snapshot.actors.downed[i] == 2;
        const char *filter_reason = police ? "police" :
            civilian ? "civilian" : ignore_party ? "party" :
            ignore_clan ? "clan" : downed ? "downed" :
            snapshot.actors.downed[i] == 3 ? "dead" : "none";
        if (filter_log_addr[i] != actor.addr || !filter_log_ms[i] ||
            now_ms < filter_log_ms[i] || now_ms-filter_log_ms[i] >= 1000) {
            emit(log, "[AIM2:FILTER] actor=0x%llX typed_role=%d party=%d clan=%d excluded=%s",
                (unsigned long long)actor.addr, typed_role, party ? 1 : 0,
                clan ? 1 : 0, filter_reason);
            filter_log_addr[i] = actor.addr;
            filter_log_ms[i] = now_ms;
        }
        if (police || civilian || ignore_party || ignore_clan || downed ||
            snapshot.actors.downed[i] == 3)
            continue;

        const LivePoseRecord *pose = find_pose(snapshot, actors, i);
        if (!pose || !pose->valid || pose->rig.fallback ||
            pose->rig.count < 4 || !pose->updated_ms ||
            now_ms < pose->updated_ms || now_ms - pose->updated_ms >= kPoseFreshMs)
            continue;

        int actor_joints[(int)kJointCount] = {};
        ImVec2 actor_screens[(int)kJointCount] = {};
        uint32_t actor_joint_count = 0;
        float actor_best_score = INFINITY;

        for (uint32_t joint = 0; joint < kJointCount; ++joint) {
            if (!(pool_mask & (1u << joint)) ||
                !(pose->rig.valid_mask & (1u << joint)))
                continue;
            const Vec3 raw = pose->rig.position[joint];
            if (!finite3(raw)) continue;
            ImVec2 screen{};
            if (!study2::Project(camera,
                study2::Vec3{raw.x, raw.y, raw.z}, screen) ||
                !point_in_view(screen, camera.width, camera.height))
                continue;
            const float dx = screen.x - center_x;
            const float dy = screen.y - center_y;
            const float score = std::sqrt(dx * dx + dy * dy);
            if (!std::isfinite(score) || score > radius) continue;
            actor_joints[actor_joint_count] = (int)joint;
            actor_screens[actor_joint_count] = screen;
            ++actor_joint_count;
            if (score < actor_best_score) actor_best_score = score;
        }

        if (!actor_joint_count) continue;
        ++result.eligible;
        float actor_priority_score=actor_best_score;
        if(settings.priority==1) actor_priority_score=actor.dist;
        else if(settings.priority==2)
            actor_priority_score=0.5f*(actor_best_score/radius)+
                0.5f*(actor.dist/50.0f);
        const bool better = actor_priority_score < best_score ||
            (actor_priority_score == best_score &&
                (settings.priority==1?actor_best_score<best_screen_score:
                    actor.dist<best_distance));
        if (!better) continue;
        best_score = actor_priority_score;
        best_distance = actor.dist;
        best_screen_score = actor_best_score;
        best_addr = actor.addr;
        best_pose = pose;
        eligible_joint_count = actor_joint_count;
        memcpy(eligible_joints, actor_joints,
            actor_joint_count * sizeof(eligible_joints[0]));
        memcpy(eligible_screens, actor_screens,
            actor_joint_count * sizeof(eligible_screens[0]));
    }

    if (!best_addr || !best_pose || !eligible_joint_count) {
        clear_target(state);
        log_frame(log, result, settings.smooth);
        state.last_result = result;
        return;
    }

    emit(log, "[AIM2:PRIO] mode=%d actor=0x%llX score=%.4f",
        settings.priority, (unsigned long long)best_addr, best_score);

    const bool actor_changed = state.target_addr != best_addr;
    if (actor_changed) {
        const uint32_t chosen = random_index(state, eligible_joint_count);
        state.target_addr = best_addr;
        state.target_joint = eligible_joints[chosen];
        state.remainder_x = 0.0f;
        state.remainder_y = 0.0f;
        state.watchdog_target = 0;
        state.watchdog_joint = -1;
        state.watchdog_frames = 0;
        int pool[(int)kJointCount] = {};
        memcpy(pool, eligible_joints,
            eligible_joint_count * sizeof(pool[0]));
        log_pool(log, best_addr, state.target_joint, pool, eligible_joint_count);
    }

    int selected = -1;
    ImVec2 selected_screen{};
    for (uint32_t i = 0; i < eligible_joint_count; ++i) {
        if (eligible_joints[i] == state.target_joint) {
            selected = state.target_joint;
            selected_screen = eligible_screens[i];
            break;
        }
    }
    if (selected < 0) {
        result.target_addr = state.target_addr;
        result.joint = state.target_joint;
        log_frame(log, result, settings.smooth);
        state.last_result = result;
        return;
    }

    result.target_valid = true;
    result.target_addr = best_addr;
    result.joint = selected;
    result.target_screen = selected_screen;
    result.dx = selected_screen.x - center_x;
    result.dy = selected_screen.y - center_y;
    result.residual = std::sqrt(result.dx * result.dx + result.dy * result.dy);
    if (!std::isfinite(result.residual)) {
        result.target_valid = false;
        log_frame(log, result, settings.smooth);
        state.last_result = result;
        return;
    }

    /* sub-pixel dead zone: remainder accumulates toward 1px and fires, then
       corrects in the opposite direction, repeating — oscillation at low smooth.
       When within 1px, hold and clear remainder so it cannot build up. */
    if (result.residual < 1.0f) {
        state.remainder_x = 0.0f;
        state.remainder_y = 0.0f;
        result.step_x = result.step_y = 0.0f;
        log_frame(log, result, settings.smooth);
        state.last_result = result;
        return;
    }

    /* T11: inverse spread compensation — spread offsets are in radians; convert with fov_scale.
       fov_scale = radius / fov_half_tan ≈ radius (already in pixels at screen edge). */
    const float spread_px_x = std::isfinite(settings.spread_x) ? settings.spread_x * radius : 0.0f;
    const float spread_px_y = std::isfinite(settings.spread_y) ? settings.spread_y * radius : 0.0f;
    const float raw_step_x = result.dx / (float)std::max(1,
        std::min(20, settings.smooth)) + state.remainder_x - spread_px_x;
    const float raw_step_y = result.dy / (float)std::max(1,
        std::min(20, settings.smooth)) + state.remainder_y - spread_px_y;
    const float trunc_x = std::trunc(raw_step_x);
    const float trunc_y = std::trunc(raw_step_y);
    state.remainder_x = raw_step_x - trunc_x;
    state.remainder_y = raw_step_y - trunc_y;
    result.step_x = std::max(-64.0f, std::min(64.0f, trunc_x));
    result.step_y = std::max(-64.0f, std::min(64.0f, trunc_y));

    if (state.watchdog_target != best_addr || state.watchdog_joint != selected) {
        state.watchdog_target = best_addr;
        state.watchdog_joint = selected;
        state.watchdog_frames = 0;
        state.watchdog_anchor_residual = result.residual;
    } else if (++state.watchdog_frames >= 3) {
        if (result.residual > state.watchdog_anchor_residual * 0.8f) {
            state.stall_until_ms = now_ms + 2000;
            emit(log, "[AIM2:STALL] residual=%.3f prev=%.3f step=%.0f,%.0f fov_px=%.3f smooth=%d",
                result.residual, state.watchdog_anchor_residual,
                result.step_x, result.step_y, radius, settings.smooth);
        }
        state.watchdog_anchor_residual = result.residual;
        state.watchdog_frames = 0;
    }

    if (result.step_x != 0.0f || result.step_y != 0.0f) {
        result.input_attempted = true;
        result.input_accepted = MoveRelative((int32_t)result.step_x,
            (int32_t)result.step_y, log);
    }

    log_frame(log, result, settings.smooth);
    state.last_result = result;
}

void DrawOverlay(ImDrawList *draw_list, const Settings &settings,
    const Result &result, const State &state, const study2::Camera &camera,
    float camera_fov_y, uint64_t now_ms)
{
    if (!draw_list) return;
    const bool camera_fresh = camera.valid && camera.width && camera.height &&
        camera.sampled_ms && now_ms >= camera.sampled_ms &&
        now_ms - camera.sampled_ms < 1500 && std::isfinite(camera_fov_y) &&
        camera_fov_y >= 5.0f && camera_fov_y <= 120.0f;
    if (settings.enabled && settings.show_fov && camera_fresh) {
        const float radius = fov_radius_px(settings.fov_deg, camera_fov_y,
            camera.height);
        if (radius > 0.0f) {
            draw_list->AddCircle(ImVec2(camera.width * 0.5f,
                camera.height * 0.5f), radius, IM_COL32(198, 99, 218, 165),
                96, 1.0f);
        }
    }

    if (result.active && result.snapshot_ok && result.target_valid) {
        const ImVec2 point = result.target_screen;
        const ImU32 color = IM_COL32(255, 70, 85, 245);
        draw_list->AddCircle(point, 5.0f, color, 20, 1.5f);
        draw_list->AddLine(ImVec2(point.x - 8.0f, point.y),
            ImVec2(point.x + 8.0f, point.y), color, 1.5f);
        draw_list->AddLine(ImVec2(point.x, point.y - 8.0f),
            ImVec2(point.x, point.y + 8.0f), color, 1.5f);
    }

    if (state.stall_until_ms && now_ms < state.stall_until_ms) {
        const char *label = "AIM2 STALL";
        const ImVec2 size = ImGui::CalcTextSize(label);
        const ImVec2 at(camera.width * 0.5f - size.x * 0.5f, 22.0f);
        draw_list->AddText(at, IM_COL32(255, 85, 85, 255), label);
    }
}

} // namespace aimbot2
