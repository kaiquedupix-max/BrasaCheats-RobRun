/* ROB RUN / Unity IL2CPP (build 27263209) - live read-only memory dump.
   Language: C (MSVC x64). Reads game memory through the RtcIo driver READ
   ioctl (0x222104). It never writes to the game and never injects input.

   Build:
     call "%USERPROFILE%\Downloads\BrasaCheats-Tools\VS2022-BuildTools\VC\Auxiliary\Build\vcvars64.bat"
     cl /nologo /W3 /O2 /MT /Fe:live_dump.exe live_dump.c
   Run:
     live_dump.exe camera [writer_log]
     live_dump.exe names  [writer_log] [fields_map] [entity_count]
     live_dump.exe object <address> [fields_map]
     live_dump.exe raw <address> <size>
*/
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <share.h>

#define IOCTL_READ 0x222104u
#define MAX_READ 0x0FC0u

#pragma pack(push, 1)
typedef struct {
    ULONG op, pid;
    ULONGLONG src, dst, size;
    LONG status;
    ULONGLONG base, image_size;
    ULONG status2;
    UCHAR reserved[4096 - 56];
} CMD;
#pragma pack(pop)

static HANDLE device = INVALID_HANDLE_VALUE;
static DWORD pid = 0;

static int canonical(ULONGLONG p)
{
    return p >= 0x10000ULL && p < 0x0000800000000000ULL;
}

static int rd(ULONGLONG address, void *out, ULONG size)
{
    if (!out || !size || size > MAX_READ || !canonical(address)) return 0;
    CMD cmd;
    ZeroMemory(&cmd, sizeof(cmd));
    cmd.op = 1;
    cmd.pid = pid;
    cmd.src = address;
    cmd.size = size;
    DWORD returned = 0;
    if (!DeviceIoControl(device, IOCTL_READ, &cmd, sizeof(cmd), &cmd,
            sizeof(cmd), &returned, NULL) ||
        returned != sizeof(cmd) || cmd.status != 0 || cmd.status2 != 0)
        return 0;
    memcpy(out, cmd.reserved, size);
    return 1;
}

static int rd64(ULONGLONG address, ULONGLONG *value)
{
    return rd(address, value, 8);
}

static int rd_cstr(ULONGLONG address, char *out, size_t cap)
{
    if (!canonical(address) || cap < 2) return 0;
    size_t used = 0;
    while (used + 1 < cap) {
        UCHAR bytes[16];
        ULONG want = (ULONG)((cap - used - 1) > sizeof(bytes) ?
            sizeof(bytes) : (cap - used - 1));
        if (!rd(address + used, bytes, want)) {
            want = 1;
            if (!rd(address + used, bytes, want)) return 0;
        }
        for (ULONG i = 0; i < want; i++) {
            char c = (char)bytes[i];
            if (c == 0) { out[used] = 0; return used != 0; }
            if ((unsigned char)c < 32 || (unsigned char)c > 126) return 0;
            out[used++] = c;
        }
    }
    return 0;
}

static int object_class(ULONGLONG object, ULONGLONG *klass_out, char *name,
    size_t cap)
{
    ULONGLONG klass = 0, name_ptr = 0;
    if (!canonical(object) || (object & 7) || !rd64(object, &klass) ||
        !canonical(klass) || !rd64(klass + 0x10, &name_ptr) ||
        !rd_cstr(name_ptr, name, cap)) return 0;
    if (klass_out) *klass_out = klass;
    return 1;
}

static int read_managed_string(ULONGLONG object, char *out, size_t cap)
{
    LONG length = 0;
    WCHAR wide[160];
    if (!canonical(object) || cap < 2 || !rd(object + 0x10, &length, 4) ||
        length <= 0 || (size_t)length >= cap ||
        (size_t)length >= _countof(wide)) return 0;
    if (!rd(object + 0x14, wide, (ULONG)length * 2)) return 0;
    for (LONG i = 0; i < length; i++) {
        WCHAR c = wide[i];
        out[i] = (c >= 32 && c < 127) ? (char)c : '?';
    }
    out[length] = 0;
    return 1;
}

/* Returns 1 and the text when value points at a System.String. */
static int try_string(ULONGLONG value, char *out, size_t cap)
{
    ULONGLONG klass = 0;
    char name[64] = "?";
    if (!canonical(value) || (value & 7) ||
        !object_class(value, &klass, name, sizeof(name)) ||
        strcmp(name, "String") != 0) return 0;
    return read_managed_string(value, out, cap);
}

/* One-level description of a pointer field. */
static void describe_pointer(ULONGLONG value, char *out, size_t cap)
{
    out[0] = 0;
    if (!canonical(value) || (value & 7)) return;
    ULONGLONG klass = 0;
    char name[96] = "?", text[160];
    if (!object_class(value, &klass, name, sizeof(name))) return;
    if (try_string(value, text, sizeof(text))) {
        _snprintf_s(out, cap, _TRUNCATE, "%s \"%s\"", name, text);
        return;
    }
    UCHAR bytes[0x100];
    if (rd(value + 0x10, bytes, sizeof(bytes))) {
        for (size_t off = 0; off + 8 <= sizeof(bytes); off += 8) {
            ULONGLONG child;
            memcpy(&child, bytes + off, 8);
            if (try_string(child, text, sizeof(text))) {
                _snprintf_s(out, cap, _TRUNCATE,
                    "%s +0x%zX -> String \"%s\"", name, off + 0x10, text);
                return;
            }
        }
    }
    _snprintf_s(out, cap, _TRUNCATE, "%s", name);
}

/* ---------------------------------------------------------------- fields */

typedef struct {
    char cls[96];
    char field[96];
    ULONG offset;
} MapField;

static MapField *map_fields = NULL;
static size_t map_count = 0;

static void load_map(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("[map] cannot open %s\n", path);
        return;
    }
    size_t cap = 1 << 17;
    map_fields = (MapField *)malloc(cap * sizeof(MapField));
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *a = strchr(line, '|');
        if (!a) continue;
        char *b = strchr(a + 1, '|');
        if (!b) continue;
        *a = 0; *b = 0;
        char *end = NULL;
        ULONG offset = (ULONG)strtoul(b + 1, &end, 16);
        if (!end || end == b + 1) continue;
        if (map_count == cap) {
            cap *= 2;
            map_fields = (MapField *)realloc(map_fields, cap * sizeof(MapField));
        }
        MapField *entry = &map_fields[map_count++];
        strncpy_s(entry->cls, sizeof(entry->cls), line, _TRUNCATE);
        strncpy_s(entry->field, sizeof(entry->field), a + 1, _TRUNCATE);
        entry->offset = offset;
    }
    fclose(f);
    printf("[map] %s entries=%zu\n", path, map_count);
}

static void dump_object(const char *label, ULONGLONG obj, int max_fields)
{
    ULONGLONG klass = 0;
    char name[96] = "?";
    if (!object_class(obj, &klass, name, sizeof(name))) {
        printf("== %s 0x%llX: not a readable object\n", label, obj);
        return;
    }
    printf("== %s 0x%llX class=%s klass=0x%llX\n", label, obj, name, klass);
    int shown = 0;
    for (size_t i = 0; i < map_count && shown < max_fields; i++) {
        const MapField *entry = &map_fields[i];
        if (strcmp(entry->cls, name) != 0 || entry->offset < 0x10) continue;
        UCHAR raw[16];
        if (!rd(obj + entry->offset, raw, sizeof(raw))) {
            printf("  +0x%-4X %-44s <unreadable>\n", entry->offset,
                entry->field);
            shown++;
            continue;
        }
        ULONGLONG v[2];
        float f[4];
        memcpy(v, raw, sizeof(v));
        memcpy(f, raw, sizeof(f));
        printf("  +0x%-4X %-44s raw=%016llX %016llX f=(%.3f,%.3f,%.3f,%.3f)",
            entry->offset, entry->field, v[0], v[1], f[0], f[1], f[2], f[3]);
        char desc[256];
        describe_pointer(v[0], desc, sizeof(desc));
        if (desc[0]) printf(" ptr=%s", desc);
        printf("\n");
        shown++;
    }
    UCHAR bytes[0x300];
    if (rd(obj + 0x10, bytes, sizeof(bytes))) {
        for (size_t off = 0; off + 8 <= sizeof(bytes); off += 8) {
            ULONGLONG child;
            char text[160];
            memcpy(&child, bytes + off, 8);
            if (try_string(child, text, sizeof(text)))
                printf("  string@+0x%zX \"%s\"\n", off + 0x10, text);
        }
    }
}

/* ---------------------------------------------------------------- camera */

typedef struct { float x, y, z, w; } Quat;

static Quat qmul(Quat a, Quat b)
{
    Quat q;
    q.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
    q.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
    q.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
    q.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
    return q;
}

static void basis_from_quat(Quat q, float fwd[3], float right[3], float up[3])
{
    fwd[0] = 2 * (q.x * q.z + q.w * q.y);
    fwd[1] = 2 * (q.y * q.z - q.w * q.x);
    fwd[2] = 1 - 2 * (q.x * q.x + q.y * q.y);
    right[0] = 1 - 2 * (q.y * q.y + q.z * q.z);
    right[1] = 2 * (q.x * q.y + q.w * q.z);
    right[2] = 2 * (q.x * q.z - q.w * q.y);
    up[0] = 2 * (q.x * q.y - q.w * q.z);
    up[1] = 1 - 2 * (q.x * q.x + q.z * q.z);
    up[2] = 2 * (q.y * q.z + q.w * q.x);
}

static float dot3(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static float dist3(const float a[3], const float b[3])
{
    float d[3] = { a[0] - b[0], a[1] - b[1], a[2] - b[2] };
    return sqrtf(dot3(d, d));
}

static int looks_like_view(const float *m)
{
    if (fabsf(m[12]) > 1e-3f || fabsf(m[13]) > 1e-3f ||
        fabsf(m[14]) > 1e-3f || fabsf(m[15] - 1.0f) > 1e-3f) return 0;
    const float *c0 = m, *c1 = m + 4, *c2 = m + 8;
    const float l0 = sqrtf(dot3(c0, c0)), l1 = sqrtf(dot3(c1, c1)),
        l2 = sqrtf(dot3(c2, c2));
    if (fabsf(l0 - 1.0f) > 0.02f || fabsf(l1 - 1.0f) > 0.02f ||
        fabsf(l2 - 1.0f) > 0.02f) return 0;
    if (fabsf(dot3(c0, c1)) > 0.02f || fabsf(dot3(c0, c2)) > 0.02f ||
        fabsf(dot3(c1, c2)) > 0.02f) return 0;
    const float t[3] = { m[12], m[13], m[14] };
    (void)t;
    return 1;
}

static int looks_like_projection(const float *m)
{
    return fabsf(m[11] + 1.0f) < 1e-3f && fabsf(m[15]) < 1e-3f &&
        m[0] > 0.05f && m[0] < 100.0f && m[5] > 0.05f && m[5] < 100.0f &&
        fabsf(m[1]) < 1e-4f && fabsf(m[4]) < 1e-4f && fabsf(m[8]) < 1e-3f &&
        fabsf(m[9]) < 1e-3f && fabsf(m[10]) < 2.0f && fabsf(m[14]) > 0.01f;
}

static void view_position(const float *m, float out[3])
{
    out[0] = -(m[0] * m[12] + m[1] * m[13] + m[2] * m[14]);
    out[1] = -(m[4] * m[12] + m[5] * m[13] + m[6] * m[14]);
    out[2] = -(m[8] * m[12] + m[9] * m[13] + m[10] * m[14]);
}

static void print_matrix(const char *label, const float *m)
{
    printf("%s\n", label);
    for (int r = 0; r < 4; r++)
        printf("    [%9.4f %9.4f %9.4f %9.4f]\n", m[r * 4], m[r * 4 + 1],
            m[r * 4 + 2], m[r * 4 + 3]);
}

static void hex_dump(const char *label, ULONGLONG address, const UCHAR *bytes,
    size_t size)
{
    printf("%s 0x%llX (%zu bytes)\n", label, address, size);
    for (size_t i = 0; i < size; i += 16) {
        printf("  +0x%03zX ", i);
        for (size_t j = 0; j < 16 && i + j < size; j++)
            printf("%02X ", bytes[i + j]);
        printf("\n");
    }
}

static void scan_matrices(ULONGLONG base, const UCHAR *bytes, size_t size)
{
    for (size_t off = 0; off + 64 <= size; off += 4) {
        float m[16];
        memcpy(m, bytes + off, sizeof(m));
        int finite = 1;
        for (int i = 0; i < 16; i++)
            if (!isfinite(m[i]) || fabsf(m[i]) > 1e7f) finite = 0;
        if (!finite) continue;
        if (looks_like_view(m)) {
            float pos[3];
            view_position(m, pos);
            char label[128];
            _snprintf_s(label, sizeof(label), _TRUNCATE,
                "[native] view matrix candidate at +0x%zX camera_pos=(%.3f,%.3f,%.3f)",
                off, pos[0], pos[1], pos[2]);
            print_matrix(label, m);
        }
        if (looks_like_projection(m)) {
            char label[128];
            _snprintf_s(label, sizeof(label), _TRUNCATE,
                "[native] projection candidate at +0x%zX fov_y=%.3f aspect=%.4f",
                off, 2.0f * atanf(1.0f / m[5]) * 57.29578f, m[5] / m[0]);
            print_matrix(label, m);
        }
    }
    (void)base;
}

typedef struct {
    ULONGLONG brain, state, output_camera, model_camera, vcam;
} CameraPointers;

static int load_camera_pointers(const char *log_path, CameraPointers *out)
{
    FILE *f = _fsopen(log_path, "rb", _SH_DENYNO);
    if (!f) {
        printf("[log] cannot open %s\n", log_path);
        return 0;
    }
    char line[2048];
    char last[2048] = {0};
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "[CAM][POINTERS]")) strncpy_s(last, sizeof(last), line, _TRUNCATE);
    }
    fclose(f);
    const char *p = strstr(last, "[CAM][POINTERS]");
    if (!p) {
        printf("[log] no [CAM][POINTERS] line\n");
        return 0;
    }
    DWORD logged_pid = 0;
    int camera_valid = 0;
    ULONGLONG updater = 0;
    ZeroMemory(out, sizeof(*out));
    if (sscanf_s(p, "[CAM][POINTERS] pid=%lu camera_valid=%d camera_valid_source=%*s camera=0x%llX updater=0x%llX brain_candidate=0x%llX CurrentCameraState=0x%llX OutputCamera=0x%llX previous_frame_vcam=0x%llX",
            &logged_pid, &camera_valid, &out->model_camera, &updater,
            &out->brain, &out->state, &out->output_camera, &out->vcam) != 8) {
        printf("[log] cannot parse: %s\n", p);
        return 0;
    }
    printf("[log] pid=%lu camera_valid=%d camera=0x%llX brain=0x%llX state=0x%llX output=0x%llX vcam=0x%llX\n",
        logged_pid, camera_valid, out->model_camera, out->brain, out->state,
        out->output_camera, out->vcam);
    return 1;
}

static void camera_report(const CameraPointers *ptr)
{
    ULONGLONG klass = 0;
    char name[96] = "?";
    if (!object_class(ptr->brain, &klass, name, sizeof(name))) {
        printf("[brain] 0x%llX unreadable\n", ptr->brain);
        return;
    }
    printf("[brain] 0x%llX class=%s\n", ptr->brain, name);
    if (ptr->vcam && object_class(ptr->vcam, &klass, name, sizeof(name)))
        printf("[vcam] previous-frame 0x%llX class=%s\n", ptr->vcam, name);

    UCHAR state[0xE8];
    if (!rd(ptr->state, state, sizeof(state))) {
        printf("[state] 0x%llX unreadable\n", ptr->state);
    } else {
        static const struct { ULONG offset; const char *label; } labels[] = {
            { 0x00, "Lens.FieldOfView" }, { 0x04, "Lens.OrthographicSize" },
            { 0x08, "Lens.NearClipPlane" }, { 0x0C, "Lens.FarClipPlane" },
            { 0x10, "Lens.Dutch" }, { 0x14, "Lens.ModeOverride" },
            { 0x18, "Lens.LensShift" }, { 0x20, "Lens.GateFit" },
            { 0x24, "Lens.FocusDistance" }, { 0x28, "Lens.SensorSize" },
            { 0x34, "ReferenceUp" }, { 0x40, "ReferenceLookAt" },
            { 0x4C, "RawPosition" }, { 0x58, "RawOrientation" },
            { 0x68, "PositionDampingBypass" }, { 0x74, "ShotQuality" },
            { 0x78, "PositionCorrection" }, { 0x84, "OrientationCorrection" },
            { 0x94, "BlendHint" },
        };
        printf("[state] 0x%llX\n", ptr->state);
        for (size_t i = 0; i < _countof(labels); i++) {
            float v[4];
            memcpy(v, state + labels[i].offset, sizeof(v));
            printf("  +0x%02X %-26s (%10.4f,%10.4f,%10.4f,%10.4f)\n",
                labels[i].offset, labels[i].label, v[0], v[1], v[2], v[3]);
        }
        for (int sample = 0; sample < 3; sample++) {
            UCHAR s[0xE8];
            if (!rd(ptr->state, s, sizeof(s))) break;
            float raw[3], corr[3], fov, dutch;
            Quat rq, cq;
            memcpy(raw, s + 0x4C, sizeof(raw));
            memcpy(corr, s + 0x78, sizeof(corr));
            memcpy(&rq, s + 0x58, sizeof(rq));
            memcpy(&cq, s + 0x84, sizeof(cq));
            memcpy(&fov, s + 0x00, sizeof(fov));
            memcpy(&dutch, s + 0x10, sizeof(dutch));
            Quat q = qmul(rq, cq);
            float pos[3] = { raw[0] + corr[0], raw[1] + corr[1], raw[2] + corr[2] };
            float fwd[3], right[3], up[3];
            basis_from_quat(q, fwd, right, up);
            printf("[state sample %d] pos=(%.3f,%.3f,%.3f) fwd=(%.4f,%.4f,%.4f) right=(%.4f,%.4f,%.4f) up=(%.4f,%.4f,%.4f) fov=%.3f dutch=%.3f |q|=%.4f\n",
                sample, pos[0], pos[1], pos[2], fwd[0], fwd[1], fwd[2],
                right[0], right[1], right[2], up[0], up[1], up[2], fov, dutch,
                sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w));
            if (sample != 2) Sleep(60);
        }
    }

    float model_pos[3] = {0}, model_fwd[3] = {0}, model_right[3] = {0},
        model_up[3] = {0}, model_dist = 0;
    if (rd(ptr->model_camera + 0x10, model_pos, sizeof(model_pos)) &&
        rd(ptr->model_camera + 0x3C, model_fwd, sizeof(model_fwd)) &&
        rd(ptr->model_camera + 0x48, model_right, sizeof(model_right)) &&
        rd(ptr->model_camera + 0x54, model_up, sizeof(model_up)) &&
        rd(ptr->model_camera + 0x60, &model_dist, sizeof(model_dist))) {
        printf("[model] 0x%llX pos=(%.3f,%.3f,%.3f) fwd=(%.4f,%.4f,%.4f) right=(%.4f,%.4f,%.4f) up=(%.4f,%.4f,%.4f) distance_to_follow_target=%.3f\n",
            ptr->model_camera, model_pos[0], model_pos[1], model_pos[2],
            model_fwd[0], model_fwd[1], model_fwd[2], model_right[0],
            model_right[1], model_right[2], model_up[0], model_up[1],
            model_up[2], model_dist);
    } else {
        printf("[model] 0x%llX unreadable\n", ptr->model_camera);
    }

    if (!object_class(ptr->output_camera, &klass, name, sizeof(name))) {
        printf("[output] 0x%llX unreadable\n", ptr->output_camera);
        return;
    }
    printf("[output] 0x%llX class=%s\n", ptr->output_camera, name);
    ULONGLONG native = 0;
    if (!rd64(ptr->output_camera + 0x10, &native) || !canonical(native)) {
        printf("[output] native pointer unreadable\n");
        return;
    }
    printf("[output] native=0x%llX\n", native);
    UCHAR bytes[0x200];
    if (!rd(native, bytes, sizeof(bytes))) {
        printf("[native] unreadable\n");
        return;
    }
    hex_dump("[native] dump", native, bytes, sizeof(bytes));
    scan_matrices(native, bytes, sizeof(bytes));

    UCHAR second[0x200];
    if (rd(native, second, sizeof(second))) {
        printf("[native] changed qwords after 60 ms:");
        int changed = 0;
        for (size_t off = 0; off + 8 <= sizeof(bytes); off += 8) {
            if (memcmp(bytes + off, second + off, 8) != 0) {
                printf(" +0x%zX", off);
                changed++;
            }
        }
        printf(" (%d)\n", changed);
    }
}

/* ----------------------------------------------------------------- names */

typedef struct {
    ULONGLONG entity, model, slot, data, public_data;
    ULONGLONG model_nickname, slot_nickname, public_nickname;
    ULONG model_nickname_offset, slot_nickname_offset, public_nickname_offset;
    char entity_class[64], model_class[64], slot_class[64], data_class[64],
        public_class[64], model_nickname_class[64], slot_nickname_class[64],
        public_nickname_class[64];
} NameMiss;

static int load_name_misses(const char *log_path, NameMiss *out, int capacity)
{
    FILE *f = _fsopen(log_path, "rb", _SH_DENYNO);
    if (!f) {
        printf("[log] cannot open %s\n", log_path);
        return 0;
    }
    char line[2048];
    int count = 0;
    while (fgets(line, sizeof(line), f)) {
        const char *p = strstr(line, "[NAME:MISS]");
        if (!p) continue;
        NameMiss m;
        int model_ok = 0, slot_ok = 0;
        ZeroMemory(&m, sizeof(m));
        if (sscanf_s(p, "[NAME:MISS] entity=0x%llX class=%63s model_ok=%d model=0x%llX model_class=%63s model_nick_off=0x%X model_nick=0x%llX model_nick_class=%63s slot_ok=%d slot=0x%llX slot_class=%63s slot_nick_off=0x%X slot_nick=0x%llX slot_nick_class=%63s data=0x%llX data_class=%63s public=0x%llX public_class=%63s public_nick_off=0x%X public_nick=0x%llX public_nick_class=%63s",
                &m.entity, m.entity_class, (unsigned)sizeof(m.entity_class),
                &model_ok, &m.model, m.model_class,
                (unsigned)sizeof(m.model_class), &m.model_nickname_offset,
                &m.model_nickname, m.model_nickname_class,
                (unsigned)sizeof(m.model_nickname_class), &slot_ok, &m.slot,
                m.slot_class, (unsigned)sizeof(m.slot_class),
                &m.slot_nickname_offset, &m.slot_nickname, m.slot_nickname_class,
                (unsigned)sizeof(m.slot_nickname_class), &m.data,
                m.data_class, (unsigned)sizeof(m.data_class), &m.public_data,
                m.public_class, (unsigned)sizeof(m.public_class),
                &m.public_nickname_offset, &m.public_nickname,
                m.public_nickname_class,
                (unsigned)sizeof(m.public_nickname_class)) != 21)
            continue;
        int seen = 0;
        for (int i = 0; i < count; i++)
            if (out[i].entity == m.entity) seen = 1;
        if (seen) continue;
        if (count == capacity) {
            for (int i = 1; i < capacity; i++) out[i - 1] = out[i];
            count--;
        }
        out[count++] = m;
    }
    fclose(f);
    return count;
}

static void dump_child(const char *label, ULONGLONG parent, ULONG offset)
{
    ULONGLONG child = 0;
    if (!rd64(parent + offset, &child) || !canonical(child)) return;
    dump_object(label, child, 80);
}

static void dump_nickname(const char *label, ULONG offset, ULONGLONG value,
    const char *logged_class)
{
    char description[192] = "unresolved";
    describe_pointer(value, description, sizeof(description));
    printf("== %s field=+0x%X ptr=0x%llX logged_class=%s decoded=%s\n",
        label, offset, value, logged_class, description);
    if (canonical(value)) dump_object(label, value, 24);
}

static void names_report(const NameMiss *m)
{
    printf("\n######## entity 0x%llX class=%s\n", m->entity, m->entity_class);
    dump_nickname("model.Nickname", m->model_nickname_offset,
        m->model_nickname, m->model_nickname_class);
    dump_nickname("slot.Nickname", m->slot_nickname_offset,
        m->slot_nickname, m->slot_nickname_class);
    dump_nickname("public.Nickname", m->public_nickname_offset,
        m->public_nickname, m->public_nickname_class);
    dump_object("entity", m->entity, 120);
    dump_object("model", m->model, 120);
    dump_object("slot", m->slot, 40);
    dump_child("slot._data", m->slot, 0x10);
    dump_object("data", m->data, 40);
    dump_child("data.CommonData", m->data, 0x20);
    dump_child("data.PrivateData", m->data, 0x28);
    dump_child("data.PublicData", m->data, 0x30);
    dump_object("public", m->public_data, 40);
}

/* ------------------------------------------------------------------ main */

static void default_path(char *out, size_t cap, const char *format,
    const char *suffix)
{
    char base[MAX_PATH] = {0};
    DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", base, MAX_PATH);
    if (n && n < MAX_PATH - 64)
        _snprintf_s(out, cap, _TRUNCATE, format, base, suffix);
    else
        out[0] = 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: live_dump camera|names|object|raw ...\n");
        return 2;
    }
    const char *mode = argv[1];
    char log_path[MAX_PATH] = {0};
    default_path(log_path, sizeof(log_path), "%s\\%s",
        "BrasaCheats\\RobRunWriter.log");
    char map_path[MAX_PATH] = {0};
    _snprintf_s(map_path, sizeof(map_path), _TRUNCATE,
        "%s", "..\\lib\\fields_map_v39_2026-12-10.txt");

    device = CreateFileA("\\\\.\\RtcIo", GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (device == INVALID_HANDLE_VALUE) {
        printf("open \\\\.\\RtcIo failed win32=%lu\n", GetLastError());
        return 1;
    }
    /* The PID is taken from the writer log so the dump targets the same
       process the cheat registered with the driver. */
    CameraPointers pointers;
    if (strcmp(mode, "raw") == 0 || strcmp(mode, "object") == 0) {
        FILE *f = _fsopen(log_path, "rb", _SH_DENYNO);
        if (f) {
            char line[2048];
            while (fgets(line, sizeof(line), f)) {
                const char *p = strstr(line, "[CAM][POINTERS]");
                if (p) sscanf_s(p, "[CAM][POINTERS] pid=%lu", &pid);
            }
            fclose(f);
        }
    }
    if (!pid && !load_camera_pointers(log_path, &pointers)) {
        printf("no pid available\n");
        return 1;
    }
    if (!pid) {
        FILE *f = _fsopen(log_path, "rb", _SH_DENYNO);
        if (f) {
            char line[2048];
            while (fgets(line, sizeof(line), f)) {
                const char *p = strstr(line, "[CAM][POINTERS]");
                if (p) sscanf_s(p, "[CAM][POINTERS] pid=%lu", &pid);
            }
            fclose(f);
        }
    }
    printf("pid=%lu mode=%s\n", pid, mode);

    if (strcmp(mode, "camera") == 0) {
        if (argc > 2) strncpy_s(log_path, sizeof(log_path), argv[2], _TRUNCATE);
        if (!load_camera_pointers(log_path, &pointers)) return 1;
        camera_report(&pointers);
    } else if (strcmp(mode, "names") == 0) {
        if (argc > 2) strncpy_s(log_path, sizeof(log_path), argv[2], _TRUNCATE);
        if (argc > 3) strncpy_s(map_path, sizeof(map_path), argv[3], _TRUNCATE);
        int wanted = argc > 4 ? atoi(argv[4]) : 2;
        if (wanted < 1) wanted = 1;
        if (wanted > 8) wanted = 8;
        load_map(map_path);
        NameMiss misses[8];
        const int count = load_name_misses(log_path, misses, wanted);
        printf("[log] %d distinct recent NAME:MISS entities\n", count);
        for (int i = count - 1; i >= 0; i--) names_report(&misses[i]);
    } else if (strcmp(mode, "object") == 0) {
        if (argc < 3) {
            printf("object needs an address\n");
            return 2;
        }
        if (argc > 3) strncpy_s(map_path, sizeof(map_path), argv[3], _TRUNCATE);
        load_map(map_path);
        dump_object("object", strtoull(argv[2], NULL, 0), 400);
    } else if (strcmp(mode, "raw") == 0) {
        if (argc < 4) {
            printf("raw needs an address and a size\n");
            return 2;
        }
        ULONGLONG address = strtoull(argv[2], NULL, 0);
        ULONG size = (ULONG)strtoul(argv[3], NULL, 0);
        if (size > 0x4000) size = 0x4000;
        UCHAR *bytes = (UCHAR *)malloc(size);
        if (!bytes || !rd(address, bytes, size)) {
            printf("read failed\n");
            free(bytes);
            return 1;
        }
        hex_dump("[raw]", address, bytes, size);
        scan_matrices(address, bytes, size);
        free(bytes);
    } else {
        printf("unknown mode\n");
        return 2;
    }
    CloseHandle(device);
    return 0;
}
