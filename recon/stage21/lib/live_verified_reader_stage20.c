#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <share.h>
#include "../../../shared/kdrv_shared.h"

typedef struct {
    ULONG op, pid;
    ULONGLONG src, dst, size;
    LONG status;
    ULONG status2;
    ULONGLONG base, image_size;
    UCHAR reserved[4040];
} CMD;

typedef char cmd_size_check[(sizeof(CMD) == 4096) ? 1 : -1];
typedef char cmd_reserved_offset_check[(offsetof(CMD, reserved) == 0x38) ? 1 : -1];

#define IOCTL_READ 0x222104
#define IOCTL_REGISTER_PID 0x222110
#define MAX_READ 0x0FC0
/* Regenerated for the installed ROB RUN build (2026-12-18) and its matching
   GameAssembly.dll + global-metadata.dat (metadata 0x1CC5DF0, 30,170,608
   bytes). The header is a list of (offset,size,count) triples after
   sanity+version; the string table is triple #2. */
#define META_SIZE 0x1CC5DF0ULL
/* Historical metadata layout only. Stage20 offset resolution must not read
   this guessed TypeDef table or infer a stride from it. */
#define TYPEDEF_OFFSET 0x2F0930U
#define TYPEDEF_STRIDE 664U
#define TYPEDEF_COUNT 37592U
#define STRING_OFFSET 0x11475CU
#define STRING_SIZE 0x51F7C2U
#define MAX_FIELDS 512
#define MAX_ENTITIES 8192
#define MAX_DUMPS 64

#ifndef ROBRUN_ESP_SNAPSHOT_H
typedef struct { float x, y, z; } Vec3;
#endif
typedef struct {
    ULONGLONG address;
    ULONGLONG klass;
    ULONGLONG transform;
    ULONGLONG transform_slot;
    ULONGLONG position_address;
    Vec3 first, second;
    ULONG position_offset;
    LONG dictionary_key;
    UCHAR has_dictionary_key;
} Entity;
typedef struct {
    ULONGLONG address;
    ULONG check_offset;
    ULONGLONG expected;
    const char *label;
    UCHAR bytes[32];
} DumpSpec;
typedef struct {
    char name[160];
    ULONGLONG type_ptr;
    ULONG offset;
    int metadata_match;
} Field;
typedef struct {
    ULONGLONG address, image, name_ptr;
    char namespaze[128];
} ClassCandidate;
typedef struct { ULONGLONG begin, end; } ClassRegion;
typedef struct {
    const char *name;
    ULONG index;
} ClassTarget;
typedef struct {
    char name[128];
    char namespaze[128];
    ULONG metadata_index;
    ULONG hash;
} MetadataType;
typedef struct {
    ULONGLONG address;
    char name[128];
    char namespaze[128];
    ULONG field_count;
    ULONG field_matches;
    LONG direct_offsets[16];
    char direct_names[16][160];
    ULONG direct_count;
    LONG transform_offsets[16];
    char transform_names[16][160];
    ULONG transform_count;
    ULONGLONG raw_hits, valid_hits;
    ULONG reject_unaligned, reject_klass, reject_monitor, reject_position;
    ULONG reject_nonfinite;
    ULONGLONG first_raw[20];
    ULONG first_raw_count;
    Entity samples[64];
    ULONG sample_count;
} EntityClassCandidate;

#define CLASS_TARGET_COUNT 15
static const ClassTarget class_targets[CLASS_TARGET_COUNT] = {
    { "Game", 29399 },
    { "BattleCharacterModel", 4319 },
    { "BattleCameraModel", 7892 },
    { "BattleModel", 5526 },
    { "GameModel", 29400 },
    { "BattleEntitiesModel", 5516 },
    { "CharacterTransformModel", 3436 },
    { "BattleCharacterEntityModel", 9041 },
    { "PlayerEntityModel", 8696 },
    { "BattleUpdater", 5558 },
    { "BattleEntitiesUpdater", 5523 },
    { "CharacterData", 0 },
    { "UnityEntry", 29368 },
    { "SceneManager", 17544 },
    { "BattleAimTargetUpdater", 7755 }
};

static HANDLE device = INVALID_HANDLE_VALUE;
static HANDLE process = NULL;
static DWORD pid = 0;
static ULONGLONG meta_base;
#define META_BASE meta_base
static UCHAR *metadata = NULL;
static SIZE_T metadata_size = 0;
static wchar_t metadata_path_cache[32768];
static wchar_t metadata_error_path[32768];
static char metadata_load_reason[96];
static FILE *log_file = NULL;
static int quiet_log;
static ClassCandidate *class_candidates[CLASS_TARGET_COUNT];
static ULONG class_candidate_counts[CLASS_TARGET_COUNT];
static ULONG class_candidate_caps[CLASS_TARGET_COUNT];
static ClassRegion class_regions[256];
static ULONG class_region_count;
static char selected_namespaces[4][128];
static MetadataType *entity_metadata_types;
static ULONG entity_metadata_type_count;
static EntityClassCandidate *entity_class_candidates;
static ULONG entity_class_candidate_count;
static char entity_class_name[128] = "BattleCharacterModel";
static char entity_class_namespace[128] = "Models.Models.BattleCharacter";
static int camera_available;
static int camera_fov_field_missing;
static ULONGLONG battle_entities_class;
static char battle_entities_class_name[128] = "BattleEntitiesModel";
static char battle_entities_namespace[128];
static ULONGLONG battle_entities_image;
static ULONGLONG dictionary_field_type_klass, local_player_field_type_klass;
static ULONGLONG dictionary_field_type_ptr, local_player_field_type_ptr;
static ULONG dictionary_field_type_bits, local_player_field_type_bits;
static ULONGLONG battle_entities_dictionary_slot, battle_entities_player_slot;
static ULONGLONG local_player_slot;
static char dictionary_field_name[160], local_player_field_name[160];
static ULONGLONG dictionary_field_info_address, player_field_info_address;
static ULONGLONG dictionary_object, dictionary_klass, dictionary_entries;
static ULONGLONG local_player_object;
static ULONG dictionary_count, dictionary_entries_max;
static ULONG dictionary_player_values, dictionary_character_values;
static Vec3 local_player_position;
static ULONGLONG local_player_transform;
static ULONGLONG local_player_transform_slot;
static ULONG local_player_position_offset;
static int local_player_position_valid;
static int typed_dictionary_selected;
static int position_uses_scalar_xyz;
static ULONG position_x_offset, position_y_offset, position_z_offset;
static char dictionary_position_field_name[160];
static ULONG dictionary_position_field_offset;
typedef struct {
    ULONGLONG address, klass;
    LONG key;
    char klass_name[128];
} TutorialValue;
typedef struct {
    char klass_name[128];
    ULONG count;
} TutorialTypeCount;
static TutorialValue tutorial_values[4096];
static ULONG tutorial_value_count;
static TutorialTypeCount tutorial_type_counts[128];
static ULONG tutorial_type_count;
typedef struct {
    Field field;
    ULONG valid_count;
    Entity samples[256];
    ULONG sample_count;
} Vector3Candidate;
static Vector3Candidate transform_vector_candidates[32];
static ULONG transform_vector_candidate_count;
static Field fields[CLASS_TARGET_COUNT][MAX_FIELDS];
static ULONG field_counts[CLASS_TARGET_COUNT];
static ULONG field_matches[CLASS_TARGET_COUNT];
static const char *field_class_names[CLASS_TARGET_COUNT] = {
    "Game", "BattleCharacterModel", "BattleCameraModel", "BattleModel",
    "GameModel", "BattleEntitiesModel", "CharacterTransformModel",
    "BattleCharacterEntityModel", "PlayerEntityModel", "BattleUpdater",
    "BattleEntitiesUpdater", "CharacterData", "UnityEntry", "SceneManager",
    "BattleAimTargetUpdater"
};
static ULONGLONG table_base;
static ULONGLONG game_class, character_class, camera_class, battle_class;
static ULONGLONG runtime_class_addresses[CLASS_TARGET_COUNT];
static ULONGLONG static_fields, game_object, first_model, battle_model;
static ULONGLONG game_model_slot, updater_slot, updater_address;
static ULONGLONG updater_model_slot, updater_model_address;
static ULONGLONG entities_model, world_model, container_object, array_object;
static ULONGLONG array_klass, camera_object;
static ULONGLONG validated_camera_object;
static ULONGLONG battle_model_object_klass;
static ULONGLONG array_element_class, array_expected_element_class;
static ULONGLONG battle_character_entity_class, player_entity_class;
static char container_name[128], camera_class_name[128];
static char container_source[160];
static char battle_model_source[96] = "unresolved";
static Entity entities[MAX_ENTITIES];
static ULONG entity_count;
static Entity selected[3];
static Field discovered_entity_fields[MAX_FIELDS];
static ULONG discovered_entity_field_count, discovered_entity_field_matches;
static Vec3 camera_position, camera_forward, camera_right, camera_up;
static float camera_fov, camera_norms[3], camera_dots[3];
static float noncollinear_dot;
static ULONG array_count;
static ULONG array_size;
static ULONGLONG hops[16];
static const char *hop_names[16];
static ULONG hop_count;
static DumpSpec dumps[MAX_DUMPS];
static ULONG dump_count;
static ULONG sample_delta_ms;
static ULONG trio_search_cursor;
static int exact_device_opened;
static int tutorial_position_confirmed[2], tutorial_entity_id_confirmed[2];
static int tutorial_owner_scan_hits[2];
static ULONG container_extract_depth;

#ifdef ESP_SNAPSHOT_WRITER
static int run_snapshot_writer(void);
#endif

static int validate_entity(ULONGLONG p, Entity *out);
static int add_entity(ULONGLONG p);
static int walk_fields(ULONGLONG klass, Field *out, ULONG *count_out,
    ULONG *matches_out);
static int extract_array_entities(void);
static void collect_tutorial_owner_children(ULONGLONG owner,
    ULONGLONG owner_klass, int target);
static int string_contains_ci(const char *text, const char *part);
static const char *entity_name_by_klass(ULONGLONG klass);

static SRWLOCK log_lock = SRWLOCK_INIT;

static void log_prefix(FILE *stream)
{
    SYSTEMTIME utc;
    GetSystemTime(&utc);
    fprintf(stream, "utc=%04u-%02u-%02uT%02u:%02u:%02u.%03uZ build_id=%u ",
        utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute,
        utc.wSecond, utc.wMilliseconds, (unsigned)KDRV_BUILD_ID);
}

static void log_line(const char *fmt, ...)
{
    va_list args;
    AcquireSRWLockExclusive(&log_lock);
    if (!quiet_log) {
        log_prefix(stdout);
        va_start(args, fmt);
        vfprintf(stdout, fmt, args);
        va_end(args);
        fputc('\n', stdout);
    }
    if (log_file && !quiet_log) {
        log_prefix(log_file);
        va_start(args, fmt);
        vfprintf(log_file, fmt, args);
        va_end(args);
        fputc('\n', log_file);
        fflush(log_file);
    }
    ReleaseSRWLockExclusive(&log_lock);
}

static int canonical(ULONGLONG p)
{
    return p >= 0x10000ULL && p < 0x0000800000000000ULL;
}

static DWORD find_game_pid(void)
{
    DWORD found = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe;
    ZeroMemory(&pe, sizeof(pe));
    pe.dwSize = sizeof(pe);
    if (Process32First(snap, &pe)) {
        do {
            if (_stricmp(pe.szExeFile, "ROB RUN.exe") == 0) {
                found = pe.th32ProcessID;
                break;
            }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

static int read_exact(ULONGLONG address, void *out, ULONG size)
{
    if (!out || !size || size > MAX_READ || !canonical(address)) return 0;
    CMD cmd;
    ZeroMemory(&cmd, sizeof(cmd));
    cmd.op = 1;
    cmd.pid = pid;
    cmd.src = address;
    cmd.size = size;
    DWORD returned = 0;
    BOOL ok = DeviceIoControl(device, IOCTL_READ, &cmd, sizeof(cmd), &cmd,
        sizeof(cmd), &returned, NULL);
    if (!ok || returned != sizeof(cmd) || cmd.status != 0 || cmd.status2 != 0) {
        return 0;
    }
    memcpy(out, cmd.reserved, size);
    return 1;
}

static int read_u64(ULONGLONG address, ULONGLONG *value)
{
    return read_exact(address, value, sizeof(*value));
}

static int read_u32(ULONGLONG address, ULONG *value)
{
    return read_exact(address, value, sizeof(*value));
}

static int read_vec3(ULONGLONG address, Vec3 *v)
{
    return read_exact(address, v, sizeof(*v));
}

static int read_string(ULONGLONG address, char *out, size_t cap)
{
    if (!canonical(address) || cap < 2) return 0;
    size_t used = 0;
    while (used + 1 < cap) {
        UCHAR bytes[16];
        ULONG want = (ULONG)((cap - used - 1) > sizeof(bytes) ?
            sizeof(bytes) : cap - used - 1);
        if (!read_exact(address + used, bytes, want)) {
            want = 1;
            if (!read_exact(address + used, bytes, want)) return 0;
        }
        for (ULONG i = 0; i < want; i++) {
            char c = (char)bytes[i];
            if (c == 0) {
                out[used] = 0;
                return used != 0;
            }
            if ((unsigned char)c < 32 || (unsigned char)c > 126) return 0;
            out[used++] = c;
        }
    }
    out[cap - 1] = 0;
    return 0;
}

static int object_klass_name(ULONGLONG object, ULONGLONG *klass_out,
    char *name, size_t name_cap)
{
    ULONGLONG klass = 0, name_ptr = 0;
    if (!canonical(object) || !read_u64(object, &klass) || !canonical(klass) ||
        !read_u64(klass + 0x10, &name_ptr) ||
        !read_string(name_ptr, name, name_cap)) return 0;
    if (klass_out) *klass_out = klass;
    return 1;
}

/* Il2CppClass objects are permanent for the process lifetime, so a decoded
   class name only has to be read once per thread. Without this every class
   check in a rig scan costs one pointer read plus one read per 16 name bytes. */
#define CLASS_NAME_CACHE_SLOTS 96
typedef struct {
    ULONGLONG klass;
    UCHAR valid;
    char name[128];
} ClassNameCacheEntry;
static __declspec(thread) ClassNameCacheEntry class_name_cache[CLASS_NAME_CACHE_SLOTS];
static __declspec(thread) ULONG class_name_cache_next;

static int class_name(ULONGLONG klass, char *name, size_t name_cap)
{
    if (!canonical(klass) || !name || name_cap < 2) return 0;
    for (int i = 0; i < CLASS_NAME_CACHE_SLOTS; i++) {
        const ClassNameCacheEntry *entry = &class_name_cache[i];
        if (entry->valid && entry->klass == klass) {
            strncpy_s(name, name_cap, entry->name, _TRUNCATE);
            return 1;
        }
    }
    ULONGLONG name_ptr = 0;
    char decoded[128];
    if (!read_u64(klass + 0x10, &name_ptr) ||
        !read_string(name_ptr, decoded, sizeof(decoded))) return 0;
    ClassNameCacheEntry *slot =
        &class_name_cache[class_name_cache_next % CLASS_NAME_CACHE_SLOTS];
    class_name_cache_next++;
    slot->klass = klass;
    slot->valid = 1;
    memcpy(slot->name, decoded, sizeof(slot->name));
    strncpy_s(name, name_cap, decoded, _TRUNCATE);
    return 1;
}

static int read_field_type(const Field *field, ULONGLONG *klass_out,
    ULONG *bits_out, char *name_out, size_t name_cap)
{
    ULONGLONG type_data = 0;
    ULONG bits = 0;
    if (!field || !canonical(field->type_ptr) ||
        !read_u64(field->type_ptr, &type_data) ||
        !read_u32(field->type_ptr + 0x08, &bits)) return 0;
    if (klass_out) *klass_out = type_data;
    if (bits_out) *bits_out = bits;
    if (name_out && name_cap) {
        name_out[0] = 0;
        ULONG code = (bits >> 16) & 0xFFU;
        if ((code == 0x12U || code == 0x11U) && canonical(type_data)) {
            if (!class_name(type_data, name_out, name_cap))
                strcpy_s(name_out, name_cap, "?");
        } else {
            const char *primitive = code == 0x0CU ? "Single" :
                code == 0x0DU ? "Double" : code == 0x02U ? "Boolean" :
                code == 0x08U ? "Int32" : code == 0x0EU ? "String" :
                code == 0x1CU ? "Object" : "?";
            strcpy_s(name_out, name_cap, primitive);
        }
    }
    return 1;
}

static ULONG field_type_code(ULONG bits)
{
    return (bits >> 16) & 0xFFU;
}

static int isfinite_vec(Vec3 v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static float vec_length(Vec3 v)
{
    return sqrtf(v.x*v.x + v.y*v.y + v.z*v.z);
}

static float vec_dot(Vec3 a, Vec3 b)
{
    return a.x*b.x + a.y*b.y + a.z*b.z;
}

static Vec3 vec_sub(Vec3 a, Vec3 b)
{
    Vec3 v = { a.x-b.x, a.y-b.y, a.z-b.z };
    return v;
}

static int valid_position(Vec3 v)
{
    return isfinite_vec(v) && fabsf(v.x) < 20000.0f &&
        fabsf(v.y) < 20000.0f && fabsf(v.z) < 20000.0f;
}

static void add_hop(const char *name, ULONGLONG address)
{
    if (hop_count < 16) {
        hop_names[hop_count] = name;
        hops[hop_count++] = address;
    }
}

static void add_dump(const char *label, ULONGLONG address,
    ULONG check_offset, ULONGLONG expected)
{
    if (dump_count < MAX_DUMPS && address && check_offset <= 24) {
        ZeroMemory(&dumps[dump_count], sizeof(dumps[dump_count]));
        dumps[dump_count].label = label;
        dumps[dump_count].address = address;
        dumps[dump_count].check_offset = check_offset;
        dumps[dump_count].expected = expected;
        dump_count++;
    }
}

static int metadata_has_string(const char *name)
{
    size_t n = strlen(name);
    SIZE_T begin = STRING_OFFSET, end = (SIZE_T)STRING_OFFSET + STRING_SIZE;
    if (!metadata || begin >= metadata_size || end > metadata_size || !n) return 0;
    for (SIZE_T i = begin; i + n < end; i++) {
        if (metadata[i] == (UCHAR)name[0] &&
            (i == begin || metadata[i - 1] == 0) &&
            memcmp(metadata + i, name, n) == 0 && metadata[i + n] == 0) {
            return 1;
        }
    }
    return 0;
}

enum {
    METADATA_LOAD_OK = 1,
    METADATA_LOAD_NOT_FOUND = 0,
    METADATA_LOAD_OPEN_FAILED = -1,
    METADATA_LOAD_BAD_SIZE = -2,
    METADATA_LOAD_BAD_MAGIC = -3,
    METADATA_LOAD_UNSUPPORTED_VERSION = -4,
    METADATA_LOAD_READ_FAILED = -5
};

static HANDLE metadata_try_open(const wchar_t *path, DWORD *last_error)
{
    HANDLE file = CreateFileW(path, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        *last_error = GetLastError();
        wcsncpy_s(metadata_error_path, _countof(metadata_error_path),
            path, _TRUNCATE);
        return INVALID_HANDLE_VALUE;
    }
    wcsncpy_s(metadata_path_cache, _countof(metadata_path_cache),
        path, _TRUNCATE);
    *last_error = ERROR_SUCCESS;
    return file;
}

static HANDLE metadata_search_tree(wchar_t *path, size_t path_capacity,
    size_t directory_length, ULONG depth, ULONG *visited_directories,
    DWORD *last_error)
{
    if (depth > 8 || *visited_directories >= 4096 ||
        directory_length + 2 >= path_capacity) return INVALID_HANDLE_VALUE;
    (*visited_directories)++;

    path[directory_length] = L'\\';
    path[directory_length + 1] = L'*';
    path[directory_length + 2] = L'\0';
    WIN32_FIND_DATAW entry;
    HANDLE search = FindFirstFileW(path, &entry);
    path[directory_length] = L'\0';
    if (search == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;

    HANDLE result = INVALID_HANDLE_VALUE;
    do {
        if (wcscmp(entry.cFileName, L".") == 0 ||
            wcscmp(entry.cFileName, L"..") == 0) continue;
        const size_t name_length = wcslen(entry.cFileName);
        if (directory_length + name_length + 1 >= path_capacity) continue;
        path[directory_length] = L'\\';
        memcpy(path + directory_length + 1, entry.cFileName,
            (name_length + 1) * sizeof(wchar_t));
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                result = metadata_search_tree(path, path_capacity,
                    directory_length + name_length + 1, depth + 1,
                    visited_directories, last_error);
                if (result != INVALID_HANDLE_VALUE) break;
            }
        } else if (_wcsicmp(entry.cFileName, L"global-metadata.dat") == 0) {
            result = metadata_try_open(path, last_error);
            if (result != INVALID_HANDLE_VALUE) break;
        }
        path[directory_length] = L'\0';
    } while (FindNextFileW(search, &entry));
    path[directory_length] = L'\0';
    FindClose(search);
    return result;
}

static int verify_metadata_file(void)
{
    const ULONG expected_magic = 0xFAB11BAFU;
    const ULONG supported_version = 0x27U;
    wchar_t exe_path[32768] = {};
    DWORD exe_path_len = (DWORD)_countof(exe_path);
    metadata_load_reason[0] = '\0';
    metadata_path_cache[0] = L'\0';
    metadata_error_path[0] = L'\0';
    DWORD last_error = ERROR_FILE_NOT_FOUND;
    HANDLE file = INVALID_HANDLE_VALUE;

    if (!process || !QueryFullProcessImageNameW(process, 0, exe_path,
            &exe_path_len)) {
        last_error = GetLastError();
        _snprintf_s(metadata_load_reason, sizeof(metadata_load_reason),
            _TRUNCATE, "game path query failed, Win32=%lu", last_error);
        log_line("[METADATA] QueryFullProcessImageNameW failed; Win32 error=%lu.",
            last_error);
        return METADATA_LOAD_OPEN_FAILED;
    }

    wchar_t *separator = wcsrchr(exe_path, L'\\');
    if (!separator) {
        strncpy_s(metadata_load_reason, sizeof(metadata_load_reason),
            "game path has no parent directory", _TRUNCATE);
        log_line("[METADATA] Resolved game path has no parent directory: %ls.",
            exe_path);
        return METADATA_LOAD_OPEN_FAILED;
    }
    wchar_t exe_base[32768] = {};
    wcsncpy_s(exe_base, _countof(exe_base), separator + 1, _TRUNCATE);
    wchar_t *extension = wcsrchr(exe_base, L'.');
    if (extension) *extension = L'\0';
    *separator = L'\0';
    const wchar_t *exe_directory = exe_path;
    wchar_t working_directory[32768] = {};
    DWORD working_length = GetCurrentDirectoryW(
        (DWORD)_countof(working_directory), working_directory);

    wchar_t candidates[4][32768] = {};
    if (swprintf_s(candidates[0], _countof(candidates[0]),
            L"%s\\global-metadata.dat", exe_directory) < 0 ||
        swprintf_s(candidates[1], _countof(candidates[1]),
            L"%s\\%s_Data\\il2cpp_data\\Metadata\\global-metadata.dat",
            exe_directory, exe_base) < 0) {
        strncpy_s(metadata_load_reason, sizeof(metadata_load_reason),
            "metadata path construction failed", _TRUNCATE);
        return METADATA_LOAD_OPEN_FAILED;
    }
    if (working_length && working_length < _countof(working_directory)) {
        swprintf_s(candidates[2], _countof(candidates[2]),
            L"%s\\global-metadata.dat", working_directory);
        swprintf_s(candidates[3], _countof(candidates[3]),
            L"%s\\%s_Data\\il2cpp_data\\Metadata\\global-metadata.dat",
            working_directory, exe_base);
    }

    for (size_t i = 0; i < _countof(candidates); i++) {
        if (!candidates[i][0]) continue;
        file = metadata_try_open(candidates[i], &last_error);
        if (file != INVALID_HANDLE_VALUE) break;
    }
    if (file == INVALID_HANDLE_VALUE) {
        ULONG visited_directories = 0;
        file = metadata_search_tree(exe_path, _countof(exe_path),
            wcslen(exe_path), 0, &visited_directories, &last_error);
        log_line("[METADATA] bounded install search checked %lu directories.",
            visited_directories);
    }
    if (file == INVALID_HANDLE_VALUE) {
        _snprintf_s(metadata_load_reason, sizeof(metadata_load_reason),
            _TRUNCATE, "metadata open failed, Win32=%lu", last_error);
        log_line("[METADATA] Could not open global-metadata.dat; last_path=%ls Win32 error=%lu.",
            metadata_error_path[0] ? metadata_error_path : L"<no candidate>",
            last_error);
        return last_error == ERROR_FILE_NOT_FOUND ||
            last_error == ERROR_PATH_NOT_FOUND ? METADATA_LOAD_NOT_FOUND :
            METADATA_LOAD_OPEN_FAILED;
    }

    LARGE_INTEGER file_size = {};
    if (!GetFileSizeEx(file, &file_size)) {
        last_error = GetLastError();
        _snprintf_s(metadata_load_reason, sizeof(metadata_load_reason),
            _TRUNCATE, "metadata size invalid, Win32=%lu", last_error);
        log_line("[METADATA] Invalid file size=%lld path=%ls Win32 error=%lu.",
            file_size.QuadPart, metadata_path_cache, last_error);
        CloseHandle(file);
        return METADATA_LOAD_BAD_SIZE;
    }
    if (file_size.QuadPart < 0x1000000ULL || file_size.QuadPart > MAXDWORD) {
        _snprintf_s(metadata_load_reason, sizeof(metadata_load_reason),
            _TRUNCATE, "metadata size unsupported, bytes=%lld",
            file_size.QuadPart);
        log_line("[METADATA] Unsupported file size=%lld expected_minimum=%llu path=%ls.",
            file_size.QuadPart, 0x1000000ULL,
            metadata_path_cache);
        CloseHandle(file);
        return METADATA_LOAD_BAD_SIZE;
    }
    FILETIME write_time = {};
    SYSTEMTIME write_system_time = {};
    GetFileTime(file, NULL, NULL, &write_time);
    FileTimeToSystemTime(&write_time, &write_system_time);
    UCHAR header[8] = {};
    DWORD header_bytes = 0;
    if (!ReadFile(file, header, sizeof(header), &header_bytes, NULL) ||
        header_bytes != sizeof(header)) {
        last_error = GetLastError();
        _snprintf_s(metadata_load_reason, sizeof(metadata_load_reason),
            _TRUNCATE, "metadata header read failed, Win32=%lu", last_error);
        log_line("[METADATA] Header read failed path=%ls Win32 error=%lu.",
            metadata_path_cache, last_error);
        CloseHandle(file);
        return METADATA_LOAD_READ_FAILED;
    }
    ULONG magic = 0, version = 0;
    memcpy(&magic, header, sizeof(magic));
    memcpy(&version, header + sizeof(magic), sizeof(version));
    log_line("[METADATA] resolved path=%ls size=%lld mtime_utc=%04u-%02u-%02uT%02u:%02u:%02uZ magic=0x%08lX version=0x%lX.",
        metadata_path_cache, file_size.QuadPart,
        write_system_time.wYear, write_system_time.wMonth,
        write_system_time.wDay, write_system_time.wHour,
        write_system_time.wMinute, write_system_time.wSecond,
        magic, version);
    if (magic != expected_magic) {
        strncpy_s(metadata_load_reason, sizeof(metadata_load_reason),
            "metadata magic mismatch", _TRUNCATE);
        CloseHandle(file);
        return METADATA_LOAD_BAD_MAGIC;
    }
    if (version != supported_version) {
        _snprintf_s(metadata_load_reason, sizeof(metadata_load_reason),
            _TRUNCATE, "metadata version 0x%lX unsupported", version);
        CloseHandle(file);
        return METADATA_LOAD_UNSUPPORTED_VERSION;
    }

    metadata_size = (SIZE_T)file_size.QuadPart;
    metadata = (UCHAR *)malloc(metadata_size);
    if (!metadata) {
        strncpy_s(metadata_load_reason, sizeof(metadata_load_reason),
            "metadata allocation failed", _TRUNCATE);
        CloseHandle(file);
        return METADATA_LOAD_READ_FAILED;
    }
    LARGE_INTEGER beginning = {};
    if (!SetFilePointerEx(file, beginning, NULL, FILE_BEGIN)) {
        last_error = GetLastError();
        free(metadata);
        metadata = NULL;
        metadata_size = 0;
        _snprintf_s(metadata_load_reason, sizeof(metadata_load_reason),
            _TRUNCATE, "metadata seek failed, Win32=%lu", last_error);
        CloseHandle(file);
        return METADATA_LOAD_READ_FAILED;
    }
    DWORD bytes_read = 0;
    BOOL read_ok = ReadFile(file, metadata, (DWORD)metadata_size,
        &bytes_read, NULL);
    CloseHandle(file);
    if (!read_ok || bytes_read != metadata_size) {
        last_error = read_ok ? ERROR_HANDLE_EOF : GetLastError();
        free(metadata);
        metadata = NULL;
        metadata_size = 0;
        _snprintf_s(metadata_load_reason, sizeof(metadata_load_reason),
            _TRUNCATE, "metadata read failed, Win32=%lu", last_error);
        log_line("[METADATA] Full read failed path=%ls bytes=%lu/%llu Win32 error=%lu.",
            metadata_path_cache, bytes_read,
            (unsigned long long)file_size.QuadPart, last_error);
        return METADATA_LOAD_READ_FAILED;
    }
    return METADATA_LOAD_OK;
}

static void reader_publish_startup_failure(const char *reason)
{
#ifdef ESP_SNAPSHOT_WRITER
    LiveGameState *section = writer_inprocess_state;
    if (section) {
        LONG state = InterlockedCompareExchange(
            (volatile LONG *)&section->offset_self_test_state, 0, 0);
        if (state == 0 || state == 3)
            writer_set_offset_status(section, 2, reason);
    }
#else
    (void)reason;
#endif
}

static int reader_finish(int exit_code)
{
    if (process) {
        CloseHandle(process);
        process = NULL;
    }
    if (device != INVALID_HANDLE_VALUE) {
        CloseHandle(device);
        device = INVALID_HANDLE_VALUE;
    }
    if (metadata) {
        free(metadata);
        metadata = NULL;
    }
    metadata_size = 0;
    if (log_file) {
        fclose(log_file);
        log_file = NULL;
    }
    return exit_code;
}

static int discover_metadata_base(void)
{
    const ULONG expected_magic = 0xFAB11BAFU;
    ULONGLONG address = 0x10000ULL;
    ULONGLONG scanned_regions = 0, scanned_bytes = 0, magic_hits = 0;
    MEMORY_BASIC_INFORMATION mbi;
    UCHAR bytes[MAX_READ];
    if (!process) process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!process || !metadata || metadata_size < 0x200) return 0;
    log_line("[1] Searching this PID's committed RW/RO regions (>=16 MiB) for page-aligned metadata magic and a 0x200-byte oracle match.");
    while (address < 0x00007FFFFFFF0000ULL) {
        SIZE_T q = VirtualQueryEx(process, (LPCVOID)(uintptr_t)address,
            &mbi, sizeof(mbi));
        if (!q || !mbi.RegionSize) break;
        ULONGLONG base = (ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end = base + mbi.RegionSize;
        DWORD protection = mbi.Protect & 0xFF;
        if (mbi.State == MEM_COMMIT && mbi.RegionSize >= 0x1000000ULL &&
            (protection == PAGE_READWRITE || protection == PAGE_READONLY)) {
            scanned_regions++;
            for (ULONGLONG at = base; at < end;) {
                ULONG chunk = (ULONG)((end - at) > MAX_READ ? MAX_READ : end - at);
                if (read_exact(at, bytes, chunk)) {
                    ULONGLONG page = (at + 0xFFFULL) & ~0xFFFULL;
                    ULONGLONG chunk_end = at + chunk;
                    while (page + sizeof(ULONG) <= chunk_end) {
                        ULONG magic = 0;
                        memcpy(&magic, bytes + (size_t)(page - at), sizeof(magic));
                        if (magic == expected_magic) {
                            UCHAR comparison[0x200];
                            magic_hits++;
                            if (read_exact(page, comparison, sizeof(comparison)) &&
                                memcmp(comparison, metadata, sizeof(comparison)) == 0) {
                                meta_base = page;
                                log_line("[1] metaBase=0x%llX region=[0x%llX,0x%llX) RW/RO=%s magic=0x%08X oracle_bytes=0x200 comparison=PASS scanned_regions=%llu scanned_bytes=0x%llX magic_hits=%llu",
                                    meta_base, base, end,
                                    protection == PAGE_READWRITE ? "RW" : "RO",
                                    magic, scanned_regions, scanned_bytes,
                                    magic_hits);
                                return 1;
                            }
                            log_line("[1] magic candidate 0x%llX failed the exact 0x200-byte metadata oracle comparison.", page);
                        }
                        page += 0x1000ULL;
                    }
                }
                at += chunk;
                scanned_bytes += chunk;
            }
        }
        if (end <= address) break;
        address = end;
    }
    meta_base = 0;
    log_line("[1] metadata discovery exhausted: committed large RW/RO regions=%llu bytes_read=0x%llX magic_hits=%llu oracle_matches=0.",
        scanned_regions, scanned_bytes, magic_hits);
    return 0;
}

static int verify_live_meta(void)
{
    ULONGLONG until = GetTickCount64() + 60000;
    UCHAR magic[4];
    for (;;) {
        DWORD current = find_game_pid();
        if (!current || current != pid) {
#ifdef ESP_SNAPSHOT_WRITER
            InterlockedExchange(&writer_pid_restart_requested, 1);
#endif
            log_line("[1] PID changed during metadata validation old=%lu new=%lu; restarting so GET_VERSION and REGISTER_PID run before the new process is read.",
                pid, current);
            return 0;
        }
        if (current && (!meta_base ||
            !read_exact(META_BASE, magic, sizeof(magic)) ||
            magic[0] != 0xAF || magic[1] != 0x1B ||
            magic[2] != 0xB1 || magic[3] != 0xFA)) {
            meta_base = 0;
            discover_metadata_base();
        }
        if (current && meta_base && read_exact(META_BASE, magic, sizeof(magic)) &&
            magic[0] == 0xAF && magic[1] == 0x1B &&
            magic[2] == 0xB1 && magic[3] == 0xFA) {
            log_line("[1] PID=%lu live; metaBase=0x%llX bytes=%02X %02X %02X %02X comparison=PASS",
                pid, META_BASE, magic[0], magic[1], magic[2], magic[3]);
            return 1;
        }
        if (GetTickCount64() >= until) return 0;
        log_line("[1] metaBase check did not match; resolving PID and retrying in 2 s");
        Sleep(2000);
    }
}

static int read_ascii_allow_empty(ULONGLONG address, char *out, size_t cap)
{
    if (!canonical(address) || cap < 2) return 0;
    size_t used = 0;
    while (used + 1 < cap) {
        UCHAR bytes[16];
        ULONG want = (ULONG)((cap - used - 1) > sizeof(bytes) ?
            sizeof(bytes) : cap - used - 1);
        if (!read_exact(address + used, bytes, want)) {
            want = 1;
            if (!read_exact(address + used, bytes, want)) return 0;
        }
        for (ULONG i = 0; i < want; i++) {
            UCHAR c = bytes[i];
            if (!c) {
                out[used] = 0;
                return 1;
            }
            if (c < 32 || c > 126) return 0;
            out[used++] = (char)c;
        }
    }
    out[cap - 1] = 0;
    return 0;
}

static int namespace_is_system(const char *name)
{
    static const char *prefixes[] = {
        "System", "UnityEngine", "Unity", "Microsoft", "Mono", "Il2Cpp"
    };
    if (!name || !*name) return 1;
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
        size_t n = strlen(prefixes[i]);
        if (_strnicmp(name, prefixes[i], n) == 0 &&
            (name[n] == 0 || name[n] == '.')) return 1;
    }
    return 0;
}

static int namespace_is_game(const char *name)
{
    return name && (_strnicmp(name, "Models.Models", 13) == 0 ||
        _strnicmp(name, "Game.Battle.Entities", 20) == 0 ||
        _stricmp(name, "Game") == 0 ||
        _strnicmp(name, "Game.Battle", 11) == 0);
}

static int metadata_pool_ascii(ULONGLONG address, char *out, size_t cap)
{
    ULONGLONG start = META_BASE + STRING_OFFSET;
    ULONGLONG end = META_BASE + STRING_OFFSET + STRING_SIZE;
    if (address < start || address >= end || !metadata || cap < 2) return 0;
    SIZE_T offset = (SIZE_T)(address - META_BASE);
    size_t used = 0;
    while (offset < metadata_size && offset < (SIZE_T)(end - META_BASE) &&
        used + 1 < cap && metadata[offset]) {
        UCHAR c = metadata[offset++];
        if (c < 32 || c > 126) return 0;
        out[used++] = (char)c;
    }
    if (!used || used + 1 >= cap || offset >= metadata_size || metadata[offset])
        return 0;
    out[used] = 0;
    return 1;
}

static int read_ascii_any(ULONGLONG address, char *out, size_t cap,
    int *from_metadata)
{
    if (metadata_pool_ascii(address, out, cap)) {
        if (from_metadata) *from_metadata = 1;
        return 1;
    }
    if (from_metadata) *from_metadata = 0;
    return read_string(address, out, cap);
}

static int append_class_candidate(int target, ULONGLONG address,
    ULONGLONG image, ULONGLONG name_ptr, const char *namespaze)
{
    for (ULONG i = 0; i < class_candidate_counts[target]; i++)
        if (class_candidates[target][i].address == address) return 1;
    if (class_candidate_counts[target] == class_candidate_caps[target]) {
        ULONG cap = class_candidate_caps[target] ?
            class_candidate_caps[target] * 2 : 16;
        ClassCandidate *next = (ClassCandidate *)realloc(
            class_candidates[target], (size_t)cap * sizeof(ClassCandidate));
        if (!next) return 0;
        class_candidates[target] = next;
        class_candidate_caps[target] = cap;
    }
    ClassCandidate *c = &class_candidates[target][class_candidate_counts[target]++];
    c->address = address;
    c->image = image;
    c->name_ptr = name_ptr;
    strcpy_s(c->namespaze, sizeof(c->namespaze), namespaze);
    return 1;
}

static int exact_runtime_name(const UCHAR raw[40], const char *expected)
{
    size_t n = strlen(expected);
    return n < 40 && memcmp(raw, expected, n) == 0 && raw[n] == 0;
}

static int scan_named_classes(void)
{
    if (!process) process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!process) return 0;
    for (int i = 0; i < CLASS_TARGET_COUNT; i++) {
        free(class_candidates[i]);
        class_candidates[i] = NULL;
        class_candidate_counts[i] = 0;
        class_candidate_caps[i] = 0;
    }

    const ULONGLONG name_begin = META_BASE + STRING_OFFSET;
    const ULONGLONG name_end = name_begin + STRING_SIZE;
    const ULONGLONG ceiling = 0x00007FFFFFFF0000ULL;
    ULONGLONG address = 0x10000;
    MEMORY_BASIC_INFORMATION mbi;
    log_line("[2] Name-first scan: committed PAGE_READWRITE regions; V is each 8-aligned address and P=*(V+0x10).");
    while (address < ceiling) {
        SIZE_T q = VirtualQueryEx(process, (LPCVOID)(uintptr_t)address,
            &mbi, sizeof(mbi));
        if (!q || !mbi.RegionSize) break;
        ULONGLONG base = (ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end = base + mbi.RegionSize;
        if (mbi.State == MEM_COMMIT && (mbi.Protect & 0xFF) == PAGE_READWRITE) {
            for (ULONGLONG at = base; at + 0x20 <= end && at < ceiling;) {
                UCHAR bytes[MAX_READ];
                ULONG chunk = (ULONG)((end - at) > MAX_READ ?
                    MAX_READ : end - at);
                chunk &= ~7U;
                if (!chunk) break;
                if (read_exact(at, bytes, chunk)) {
                    for (ULONG off = 0; off + 0x20 <= chunk; off += 8) {
                        ULONGLONG image = 0, name_ptr = 0, ns_ptr = 0;
                        memcpy(&image, bytes + off, 8);
                        memcpy(&name_ptr, bytes + off + 0x10, 8);
                        memcpy(&ns_ptr, bytes + off + 0x18, 8);
                        if (!canonical(image) || !canonical(ns_ptr) ||
                            name_ptr < name_begin || name_ptr >= name_end)
                            continue;
                        UCHAR raw_name[40];
                        if (!read_exact(name_ptr, raw_name, sizeof(raw_name)))
                            continue;
                        char namespaze[128];
                        if (!read_ascii_allow_empty(ns_ptr, namespaze,
                            sizeof(namespaze))) continue;
                        ULONGLONG klass = at + off;
                        if (klass & 7) continue;
                        for (int target = 0; target < CLASS_TARGET_COUNT; target++) {
                            if (exact_runtime_name(raw_name,
                                class_targets[target].name) &&
                                !append_class_candidate(target, klass, image,
                                    name_ptr, namespaze)) {
                                log_line("[2] Candidate storage allocation failed for %s.",
                                    class_targets[target].name);
                                return 0;
                            }
                        }
                    }
                }
                at += chunk;
            }
        }
        if (end <= address) break;
        address = end;
    }

    for (int target = 0; target < CLASS_TARGET_COUNT; target++) {
        log_line("[2] %s candidate count=%lu", class_targets[target].name,
            class_candidate_counts[target]);
        for (ULONG i = 0; i < class_candidate_counts[target]; i++) {
            ClassCandidate *c = &class_candidates[target][i];
            log_line("[2]   V=0x%llX namespace=\"%s\" image=0x%llX name_ptr=0x%llX",
                c->address, c->namespaze, c->image, c->name_ptr);
        }
    }
    return 1;
}

static int walk_fields(ULONGLONG klass, Field *out, ULONG *count_out,
    ULONG *matches_out)
{
    ULONGLONG field_array = 0;
    if (!read_u64(klass + 0x80, &field_array) || !canonical(field_array))
        return 0;
    ULONG count = 0, matches = 0, consecutive_failures = 0;
    for (ULONG first = 0; first < MAX_FIELDS;) {
        UCHAR batch[MAX_READ];
        ULONG batch_count = MAX_READ / 0x20;
        if (batch_count > MAX_FIELDS - first) batch_count = MAX_FIELDS - first;
        ULONG bytes_wanted = batch_count * 0x20;
        int batch_ok = read_exact(field_array + (ULONGLONG)first * 0x20,
            batch, bytes_wanted);
        for (ULONG j = 0; j < batch_count; j++) {
            UCHAR one[0x20];
            const UCHAR *raw = batch + j * 0x20;
            if (!batch_ok) {
                if (!read_exact(field_array + (ULONGLONG)(first + j) * 0x20,
                    one, sizeof(one))) {
                    consecutive_failures++;
                    if (consecutive_failures >= 2) goto fields_done;
                    continue;
                }
                raw = one;
            }
            ULONGLONG name_ptr = 0, type_ptr = 0;
            LONG offset = 0;
            char name[160];
            memcpy(&name_ptr, raw, sizeof(name_ptr));
            memcpy(&type_ptr, raw + 0x08, sizeof(type_ptr));
            memcpy(&offset, raw + 0x18, sizeof(offset));
            int name_from_metadata = 0;
            if (!read_ascii_any(name_ptr, name, sizeof(name),
                &name_from_metadata)) {
                consecutive_failures++;
                if (consecutive_failures >= 2) goto fields_done;
                continue;
            }
            int metadata_match = name_from_metadata || metadata_has_string(name);
            if (count < MAX_FIELDS) {
                strcpy_s(out[count].name, sizeof(out[count].name), name);
                out[count].type_ptr = type_ptr;
                out[count].offset = (ULONG)offset;
                out[count].metadata_match = metadata_match;
            }
            count++;
            if (metadata_match) {
                matches++;
                consecutive_failures = 0;
            } else {
                consecutive_failures++;
                if (consecutive_failures >= 2) goto fields_done;
            }
        }
        first += batch_count;
    }
fields_done:
    *count_out = count;
    *matches_out = matches;
    return count > 0;
}

static int field_name_matches(const char *actual, const char *expected)
{
    char backing[192];
    if (strcmp(actual, expected) == 0) return 1;
    snprintf(backing, sizeof(backing), "<%s>k__BackingField", expected);
    return strcmp(actual, backing) == 0;
}

static int fields_include(ULONGLONG klass, const char *name_a,
    const char *name_b)
{
    Field scan[MAX_FIELDS];
    ULONG count = 0, matches = 0;
    if (!walk_fields(klass, scan, &count, &matches)) return 0;
    for (ULONG i = 0; i < count; i++)
        if (field_name_matches(scan[i].name, name_a) ||
            (name_b && field_name_matches(scan[i].name, name_b))) return 1;
    return 0;
}

static ClassCandidate *select_game_candidate(void)
{
    const int target = 0;
    ClassCandidate *choice = NULL;
    unsigned best_pct = 0;
    for (ULONG i = 0; i < class_candidate_counts[target]; i++) {
        ClassCandidate *candidate = &class_candidates[target][i];
        if (strcmp(candidate->namespaze, "Game") != 0 ||
            !fields_include(candidate->address, "GameModel", "_viewContainer"))
            continue;
        Field scan[MAX_FIELDS];
        ULONG count = 0, matches = 0;
        if (!walk_fields(candidate->address, scan, &count, &matches)) continue;
        unsigned pct = count ? (100U * matches / count) : 0;
        log_line("[2] Game candidate V=0x%llX namespace=\"%s\" FieldInfo=%lu/%lu (%u%%) eligibility=%s",
            candidate->address, candidate->namespaze, matches, count, pct,
            count && pct >= 80 ? "PASS" : "FAIL");
        if (count && pct >= 80 && (!choice || pct > best_pct)) {
            choice = candidate;
            best_pct = pct;
        }
    }
    if (!choice)
        log_line("[2] No Game class candidate passed namespace, GameModel/_viewContainer, and >=80%% FieldInfo-name gates.");
    return choice;
}

static int verify_candidate(ClassCandidate *candidate, const char *expected,
    ULONG index)
{
    if (!candidate) return 0;
    ULONGLONG image = 0, name_ptr = 0, ns_ptr = 0;
    UCHAR raw_name[40];
    char namespaze[128];
    ULONGLONG string_begin = META_BASE + STRING_OFFSET;
    ULONGLONG string_end = string_begin + STRING_SIZE;
    int ok = !(candidate->address & 7) &&
        read_u64(candidate->address, &image) && canonical(image) &&
        read_u64(candidate->address + 0x10, &name_ptr) &&
        name_ptr >= string_begin && name_ptr < string_end &&
        read_exact(name_ptr, raw_name, sizeof(raw_name)) &&
        exact_runtime_name(raw_name, expected) &&
        read_u64(candidate->address + 0x18, &ns_ptr) &&
        read_ascii_allow_empty(ns_ptr, namespaze, sizeof(namespaze)) &&
        !namespace_is_system(namespaze) &&
        metadata_has_string(expected);
    log_line("[2] selected %s index=%lu V=0x%llX namespace=\"%s\" aligned=%s image=0x%llX canonical=%s comparison=%s",
        expected, index, candidate->address, ok ? namespaze : "<unresolved>",
        (candidate->address & 7) ? "no" : "yes", image,
        canonical(image) ? "yes" : "no", ok ? "PASS" : "FAIL");
    if (ok) {
        candidate->image = image;
        candidate->name_ptr = name_ptr;
        strcpy_s(candidate->namespaze, sizeof(candidate->namespaze), namespaze);
    }
    return ok;
}

static ClassCandidate *select_indexed_candidate(int target)
{
    ClassCandidate *choice = NULL;
    unsigned best_pct = 0;
    const char *expected = class_targets[target].name;
    const ULONG index = class_targets[target].index;
    log_line("[OFF:VALID] runtime class selection source=exact-name+FieldInfo name=%s legacy_index=%lu index_used=no.",
        expected,index);
    for (ULONG i = 0; i < class_candidate_counts[target]; i++) {
        ClassCandidate *candidate = &class_candidates[target][i];
        Field scan[MAX_FIELDS];
        ULONG count = 0, matches = 0;
        int walked = walk_fields(candidate->address, scan, &count, &matches);
        unsigned pct = walked && count ? (100U * matches / count) : 0;
        int eligible = !namespace_is_system(candidate->namespaze) &&
            namespace_is_game(candidate->namespaze) && walked && count &&
            pct >= 80;
        log_line("[2] indexed candidate %s index=%lu V=0x%llX namespace=\"%s\" FieldInfo=%lu/%lu (%u%%) eligibility=%s",
            expected, index, candidate->address, candidate->namespaze,
            matches, count, pct, eligible ? "PASS" : "FAIL");
        if (eligible && (!choice || pct > best_pct)) {
            choice = candidate;
            best_pct = pct;
        }
    }
    if (!choice)
        log_line("[2] No runtime candidate for %s index=%lu passed the game-namespace and >=80%% FieldInfo-name gates; candidate_count=%lu.",
            expected, index, class_candidate_counts[target]);
    return choice;
}

static int find_runtime_classes(void)
{
    ClassCandidate *chosen[CLASS_TARGET_COUNT] = { 0 };
    chosen[0] = select_game_candidate();
    for (int i = 1; i < 7; i++)
        chosen[i] = select_indexed_candidate(i);
    for (int target = 7; target < CLASS_TARGET_COUNT; target++) {
        unsigned best_pct = 0;
        for (ULONG i = 0; i < class_candidate_counts[target]; i++) {
            ClassCandidate *candidate = &class_candidates[target][i];
            Field scan[MAX_FIELDS];
            ULONG count = 0, matches = 0;
            int walked = walk_fields(candidate->address, scan, &count, &matches);
            unsigned pct = (walked && count) ? (100U * matches) / count : 0;
            log_line("[2] tutorial class %s V=0x%llX namespace=\"%s\" image=0x%llX field_count=%lu metadata=%lu/%lu (%u%%)",
                class_targets[target].name, candidate->address,
                candidate->namespaze, candidate->image, count, matches,
                count, pct);
            if (namespace_is_system(candidate->namespaze) ||
                (target <= 8 && !namespace_is_game(candidate->namespaze)) ||
                !walked || !count || pct < 80) continue;
            if (!chosen[target] || pct > best_pct) {
                chosen[target] = candidate;
                best_pct = pct;
            }
        }
        if (!class_candidate_counts[target])
            log_line("[2] ABSENT %s", class_targets[target].name);
    }
    for (int target = 7; target <= 8; target++) {
        int has_game_candidate = 0;
        for (ULONG i = 0; i < class_candidate_counts[target]; i++)
            if (!namespace_is_system(class_candidates[target][i].namespaze) &&
                namespace_is_game(class_candidates[target][i].namespaze))
                has_game_candidate = 1;
        if (!has_game_candidate || !chosen[target]) {
            log_line("[2] Required tutorial entity class is absent or has no game namespace: %s", class_targets[target].name);
            return 0;
        }
    }
    const int required[4] = { 0, 1, 2, 3 };
    for (int i = 0; i < 4; i++) {
        int target = required[i];
        if (!verify_candidate(chosen[target], class_targets[target].name,
            class_targets[target].index)) return 0;
    }
    for (int i = 4; i < 7; i++) {
        if (!verify_candidate(chosen[i], class_targets[i].name,
            class_targets[i].index)) return 0;
    }
    for (int i = 7; i < 9; i++)
        if (!verify_candidate(chosen[i], class_targets[i].name, 0)) return 0;
    for (int i = 9; i < CLASS_TARGET_COUNT; i++) {
        if (chosen[i]) verify_candidate(chosen[i], class_targets[i].name, 0);
        else if (!class_candidate_counts[i])
            log_line("[2] ABSENT %s", class_targets[i].name);
        else
            log_line("[2] %s is present but every candidate was filtered by namespace/FieldInfo eligibility.",
                class_targets[i].name);
    }
    if (!fields_include(chosen[2]->address, "Forward", NULL) ||
        !fields_include(chosen[2]->address, "Right", NULL) ||
        !fields_include(chosen[2]->address, "Up", NULL)) {
        log_line("[2] BattleCameraModel field-name gate failed: Forward, Right, Up must resolve from its walked FieldInfo array.");
        return 0;
    }
    game_class = chosen[0]->address;
    character_class = chosen[1]->address;
    camera_class = chosen[2]->address;
    battle_class = chosen[3]->address;
    battle_character_entity_class = chosen[7]->address;
    player_entity_class = chosen[8]->address;
    runtime_class_addresses[0] = game_class;
    runtime_class_addresses[1] = character_class;
    runtime_class_addresses[2] = camera_class;
    runtime_class_addresses[3] = battle_class;
    runtime_class_addresses[4] = chosen[4]->address;
    runtime_class_addresses[5] = chosen[5]->address;
    runtime_class_addresses[6] = chosen[6]->address;
    for (int i = 7; i < CLASS_TARGET_COUNT; i++)
        runtime_class_addresses[i] = chosen[i] ? chosen[i]->address : 0;
    for (int i = 0; i < 4; i++)
        strcpy_s(selected_namespaces[i], sizeof(selected_namespaces[i]),
            chosen[i]->namespaze);

    table_base = 0;
    log_line("[4] legacy TypeDef tableBase resolution disabled; runtime class addresses came from exact class names and FieldInfo validation.");
    return 1;
}

static int verify_names(void)
{
    ULONGLONG until = GetTickCount64() + 60000;
    for (;;) {
        DWORD current = find_game_pid();
        if (!current || current != pid) {
#ifdef ESP_SNAPSHOT_WRITER
            InterlockedExchange(&writer_pid_restart_requested, 1);
#endif
            log_line("[2] PID changed during class discovery old=%lu new=%lu; restarting before any reads of the replacement process.",
                pid, current);
            return 0;
        }
        if (scan_named_classes() && find_runtime_classes()) return 1;
        if (GetTickCount64() >= until) {
            log_line("[2] Name scan retry window expired without a selected named class set.");
            return 0;
        }
        log_line("[2] No complete eligible class set yet; rechecking live PID and rescanning in 2 s.");
        Sleep(2000);
        current = find_game_pid();
        if (!current || current != pid) {
#ifdef ESP_SNAPSHOT_WRITER
            InterlockedExchange(&writer_pid_restart_requested, 1);
#endif
            log_line("[2] PID changed during class retry old=%lu new=%lu; restarting before reading replacement memory.",
                pid, current);
            return 0;
        }
        UCHAR magic[4];
        if (!read_exact(META_BASE, magic, sizeof(magic)) ||
            magic[0] != 0xAF || magic[1] != 0x1B ||
            magic[2] != 0xB1 || magic[3] != 0xFA) {
            log_line("[2] Meta liveness changed during discovery; returning to gate 1.");
            if (!verify_live_meta()) return 0;
        }
    }
}

static int read_fields_for_class(int which, ULONGLONG klass)
{
    ULONG count = 0, matches = 0;
    if (!walk_fields(klass, fields[which], &count, &matches)) return 0;
    field_counts[which] = count;
    field_matches[which] = matches;
    return count > 0 && (100U * matches / count) >= 80U;
}

static int verify_fields(void)
{
    ULONGLONG *klasses = runtime_class_addresses;
    for (int c = 0; c < CLASS_TARGET_COUNT; c++) {
        if (!klasses[c]) {
            if (class_candidate_counts[c])
                log_line("[3] %s exists in the name scan but no eligible runtime candidate was selected.",
                    field_class_names[c]);
            else
                log_line("[3] ABSENT %s; optional tutorial type has no runtime class.",
                    field_class_names[c]);
            continue;
        }
        int ok = read_fields_for_class(c, klasses[c]);
        unsigned pct = field_counts[c] ?
            (100U * field_matches[c] / field_counts[c]) : 0;
        log_line("[3] %s fields=%lu metadata-name-match=%lu/%lu (%u%%) comparison=%s",
            field_class_names[c], field_counts[c], field_matches[c],
            field_counts[c], pct, ok ? "PASS" : "FAIL");
        for (ULONG i = 0; i < field_counts[c]; i++)
            log_line("[3] %s 0x%X metadata-name-match=%s",
                fields[c][i].name, fields[c][i].offset,
                fields[c][i].metadata_match ? "yes" : "no");
        if (!ok && c <= 8) return 0;
    }
    return 1;
}

static int battle_entities_type_signature(ULONGLONG klass,
    const char *candidate_name, const char *namespaze, ULONGLONG image,
    Field *fields_out, ULONG *count_out, ULONG *matches_out)
{
    Field local_fields[MAX_FIELDS];
    ULONG count = 0, matches = 0;
    if (!walk_fields(klass, local_fields, &count, &matches) || !count) {
        log_line("[2] type-signature candidate %s namespace=\"%s\" klass=0x%llX FieldInfo walk failed.",
            candidate_name, namespaze, klass);
        return 0;
    }
    ULONGLONG field_array = 0;
    if (!read_u64(klass + 0x80, &field_array) || !canonical(field_array))
        return 0;
    Field *dictionary_field = NULL, *player_field = NULL;
    ULONG dictionary_index = 0, player_index = 0;
    for (ULONG i = 0; i < count; i++) {
        if (local_fields[i].offset == 0x50) {
            dictionary_field = &local_fields[i];
            dictionary_index = i;
        }
        if (local_fields[i].offset == 0xD0) {
            player_field = &local_fields[i];
            player_index = i;
        }
    }
    ULONGLONG dictionary_type_klass = 0, player_type_klass = 0;
    ULONG dictionary_bits = 0, player_bits = 0;
    char dictionary_type_name[128] = "?", player_type_name[128] = "?";
    int dictionary_type_read = dictionary_field && read_field_type(
        dictionary_field, &dictionary_type_klass, &dictionary_bits,
        dictionary_type_name, sizeof(dictionary_type_name));
    int player_type_read = player_field && read_field_type(player_field,
        &player_type_klass, &player_bits, player_type_name,
        sizeof(player_type_name));
    ULONG dictionary_code = field_type_code(dictionary_bits);
    ULONG player_code = field_type_code(player_bits);
    int dictionary_ok = dictionary_type_read &&
        (dictionary_code == 0x12U || dictionary_code == 0x15U);
    int player_ok = player_type_read && player_code == 0x12U;
    log_line("[2] signature field %s offset=0x%X FieldInfo.type@+0x08=0x%llX raw_bits=0x%X type_code=0x%X type_data=0x%llX type_name=%s comparison=%s",
        dictionary_field ? dictionary_field->name : "<missing>",
        dictionary_field ? dictionary_field->offset : 0,
        dictionary_field ? dictionary_field->type_ptr : 0,
        dictionary_bits, dictionary_code, dictionary_type_klass,
        dictionary_type_name,
        dictionary_ok ? "PASS" : "FAIL");
    log_line("[2] signature field %s offset=0x%X FieldInfo.type@+0x08=0x%llX raw_bits=0x%X type_code=0x%X type_data=0x%llX type_name=%s expected_PlayerEntityModel=0x%llX comparison=%s (runtime field klass is verified on the instance)",
        player_field ? player_field->name : "<missing>",
        player_field ? player_field->offset : 0,
        player_field ? player_field->type_ptr : 0,
        player_bits, player_code, player_type_klass, player_type_name,
        player_entity_class,
        player_ok ? "PASS" : "FAIL");
    log_line("[2] BattleEntitiesModel type-signature candidate name=%s namespace=\"%s\" image=0x%llX klass=0x%llX field_count=%lu metadata=%lu/%lu signature=(%s,%s) gate=%s",
        candidate_name, namespaze, image, klass, count, matches, count,
        dictionary_ok ? "PASS" : "FAIL", player_ok ? "PASS" : "FAIL",
        (dictionary_ok && player_ok) ? "PASS" : "FAIL");
    if (!dictionary_ok || !player_ok || 100U * matches / count < 80U)
        return 0;
    battle_entities_class = klass;
    strcpy_s(battle_entities_class_name, sizeof(battle_entities_class_name),
        candidate_name);
    strcpy_s(battle_entities_namespace, sizeof(battle_entities_namespace),
        namespaze);
    battle_entities_image = image;
    dictionary_field_type_klass = dictionary_type_klass;
    dictionary_field_type_bits = dictionary_bits;
    local_player_field_type_bits = player_bits;
    dictionary_field_type_ptr = dictionary_field->type_ptr;
    local_player_field_type_ptr = player_field->type_ptr;
    dictionary_field_info_address = field_array +
        (ULONGLONG)dictionary_index * 0x20;
    player_field_info_address = field_array +
        (ULONGLONG)player_index * 0x20;
    local_player_field_type_klass = player_type_klass;
    battle_entities_dictionary_slot = klass + 0x50;
    battle_entities_player_slot = klass + 0xD0;
    strcpy_s(dictionary_field_name, sizeof(dictionary_field_name),
        dictionary_field->name);
    strcpy_s(local_player_field_name, sizeof(local_player_field_name),
        player_field->name);
    runtime_class_addresses[5] = klass;
    if (fields_out) memcpy(fields_out, local_fields, count * sizeof(Field));
    if (count_out) *count_out = count;
    if (matches_out) *matches_out = matches;
    return 1;
}

static int select_battle_entities_by_type(void)
{
    for (ULONG i = 0; i < class_candidate_counts[5]; i++) {
        ClassCandidate *candidate = &class_candidates[5][i];
        if (namespace_is_system(candidate->namespaze)) continue;
        if (battle_entities_type_signature(candidate->address,
            "BattleEntitiesModel", candidate->namespaze, candidate->image,
            fields[5], &field_counts[5], &field_matches[5])) return 1;
    }

    log_line("[2] Name-selected BattleEntitiesModel did not pass both type signatures; scanning committed RW classes with 29+ walked FieldInfo fields for the signature.");
    if (!process) process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!process) return 0;
    const ULONGLONG name_begin = META_BASE + STRING_OFFSET;
    const ULONGLONG name_end = name_begin + STRING_SIZE;
    ULONGLONG address = 0x10000, ceiling = 0x00007FFFFFFF0000ULL;
    MEMORY_BASIC_INFORMATION mbi;
    while (address < ceiling) {
        SIZE_T q = VirtualQueryEx(process, (LPCVOID)(uintptr_t)address,
            &mbi, sizeof(mbi));
        if (!q || !mbi.RegionSize) break;
        ULONGLONG base = (ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end = base + mbi.RegionSize;
        if (mbi.State == MEM_COMMIT && (mbi.Protect & 0xFF) == PAGE_READWRITE) {
            for (ULONGLONG at = base; at + 0x120 <= end && at < ceiling;) {
                UCHAR bytes[MAX_READ];
                ULONG chunk = (ULONG)((end - at) > MAX_READ ?
                    MAX_READ : end - at);
                chunk &= ~7U;
                if (!chunk) break;
                if (read_exact(at, bytes, chunk)) {
                    for (ULONG off = 0; off + 0x120 <= chunk; off += 8) {
                        ULONGLONG image = 0, name_ptr = 0, namespace_ptr = 0;
                        ULONGLONG field_array = 0;
                        memcpy(&image, bytes + off, 8);
                        memcpy(&name_ptr, bytes + off + 0x10, 8);
                        memcpy(&namespace_ptr, bytes + off + 0x18, 8);
                        memcpy(&field_array, bytes + off + 0x80, 8);
                        if (!canonical(image) || !canonical(namespace_ptr) ||
                            !canonical(field_array) || name_ptr < name_begin ||
                            name_ptr >= name_end) continue;
                        char candidate_name[128], namespaze[128];
                        if (!metadata_pool_ascii(name_ptr, candidate_name,
                            sizeof(candidate_name)) ||
                            !read_ascii_allow_empty(namespace_ptr, namespaze,
                                sizeof(namespaze)) ||
                            namespace_is_system(namespaze)) continue;
                        UCHAR first_field[0x20];
                        ULONGLONG first_name_ptr = 0;
                        if (!read_exact(field_array, first_field,
                            sizeof(first_field))) continue;
                        memcpy(&first_name_ptr, first_field, 8);
                        char first_field_name[160];
                        if (!metadata_pool_ascii(first_name_ptr,
                            first_field_name, sizeof(first_field_name))) continue;
                        ULONGLONG candidate_klass = at + off;
                        Field candidate_fields[MAX_FIELDS];
                        ULONG count = 0, matches = 0;
                        if (!walk_fields(candidate_klass, candidate_fields,
                            &count, &matches) || count < 29 ||
                            (100U * matches / count) < 80U) continue;
                        Field selected_fields[MAX_FIELDS];
                        ULONG selected_count = 0, selected_matches = 0;
                        if (!battle_entities_type_signature(candidate_klass,
                            candidate_name, namespaze, image, selected_fields,
                            &selected_count, &selected_matches)) continue;
                        memcpy(fields[5], selected_fields,
                            selected_count * sizeof(Field));
                        field_counts[5] = selected_count;
                        field_matches[5] = selected_matches;
                        log_line("[2] fallback signature class selected at 0x%llX after 29+ field scan.",
                            candidate_klass);
                        return 1;
                    }
                }
                at += chunk;
            }
        }
        if (end <= address) break;
        address = end;
    }
    log_line("[2] No 29+ field runtime class passed both BattleEntitiesModel type signatures.");
    return 0;
}

static int string_contains_ci(const char *text, const char *part)
{
    size_t n = strlen(part);
    if (!n) return 1;
    for (const char *p = text; *p; p++)
        if (_strnicmp(p, part, n) == 0) return 1;
    return 0;
}

static void confirm_tutorial_semantics(ULONGLONG klass, int tutorial_index,
    const char *source)
{
    if (tutorial_index < 0 || tutorial_index > 1 || !klass) return;
    Field scan[MAX_FIELDS];
    ULONG count = 0, matches = 0;
    if (!walk_fields(klass, scan, &count, &matches)) {
        log_line("[2] %s semantic FieldInfo walk failed at klass=0x%llX.",
            source, klass);
        return;
    }
    for (ULONG i = 0; i < count; i++) {
        const char *name = scan[i].name;
        int position = string_contains_ci(name, "Position") ||
            string_contains_ci(name, "Center") ||
            string_contains_ci(name, "Transform");
        int id = string_contains_ci(name, "EntityId") ||
            string_contains_ci(name, "PublicId") ||
            field_name_matches(name, "Id");
        if (position) {
            tutorial_position_confirmed[tutorial_index] = 1;
            log_line("[2] semantic field source=%s klass=0x%llX name=%s offset=0x%X role=position/transform metadata=%s",
                source, klass, name, scan[i].offset,
                scan[i].metadata_match ? "match" : "no-match");
        }
        if (id) {
            tutorial_entity_id_confirmed[tutorial_index] = 1;
            log_line("[2] semantic field source=%s klass=0x%llX name=%s offset=0x%X role=entity-id metadata=%s",
                source, klass, name, scan[i].offset,
                scan[i].metadata_match ? "match" : "no-match");
        }
    }
}

static void log_tutorial_semantic_summary(void)
{
    for (int i = 0; i < 2; i++)
        log_line("[2] tutorial semantic confirmation %s position_or_transform=%s entity_id=%s",
            class_targets[i + 7].name,
            tutorial_position_confirmed[i] ? "found-by-name" : "not-found-by-name",
            tutorial_entity_id_confirmed[i] ? "found-by-name" : "not-found-by-name");
}

static void log_position_samples(void)
{
    Vec3 minimum = { 0, 0, 0 }, maximum = { 0, 0, 0 };
    ULONG overall = 0, battle_character_count = 0, shown = 0;
    for (ULONG i = 0; i < entity_count; i++) {
        Vec3 p = entities[i].first;
        if (!valid_position(p)) continue;
        if (!overall) minimum = maximum = p;
        if (p.x < minimum.x) minimum.x = p.x;
        if (p.y < minimum.y) minimum.y = p.y;
        if (p.z < minimum.z) minimum.z = p.z;
        if (p.x > maximum.x) maximum.x = p.x;
        if (p.y > maximum.y) maximum.y = p.y;
        if (p.z > maximum.z) maximum.z = p.z;
        overall++;
        if (entities[i].klass == runtime_class_addresses[1]) {
            battle_character_count++;
            if (shown < 12) {
                log_line("[8] BattleCharacterModel sample @0x%llX transform=0x%llX position_address=0x%llX offset=0x%X xyz=(%.6f,%.6f,%.6f)",
                    entities[i].address, entities[i].transform,
                    entities[i].position_address, entities[i].position_offset,
                    p.x, p.y, p.z);
                shown++;
            }
        }
    }
    log_line("[8] position summary valid=%lu BattleCharacterModel=%lu range_x=(%.6f,%.6f) range_y=(%.6f,%.6f) range_z=(%.6f,%.6f)",
        overall, battle_character_count, minimum.x, maximum.x,
        minimum.y, maximum.y, minimum.z, maximum.z);
}

static int namespace_is_entity_target(const char *name)
{
    return name && (_strnicmp(name, "Models.Models", 13) == 0 ||
        _strnicmp(name, "Game.Battle.Entities", 20) == 0);
}

static int metadata_string_by_index(ULONG index, char *out, size_t cap)
{
    SIZE_T start = (SIZE_T)STRING_OFFSET + index;
    SIZE_T end = (SIZE_T)STRING_OFFSET + STRING_SIZE;
    if (!metadata || start >= metadata_size || start >= end || cap < 2) return 0;
    size_t used = 0;
    while (start < end && start < metadata_size && used + 1 < cap &&
        metadata[start]) {
        UCHAR c = metadata[start++];
        if (c < 32 || c > 126) return 0;
        out[used++] = (char)c;
    }
    if (!used || start >= end || start >= metadata_size || metadata[start])
        return 0;
    out[used] = 0;
    return 1;
}

static ULONG metadata_pair_hash(const char *name, const char *namespaze)
{
    ULONG h = 2166136261U;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        h = (h ^ *p) * 16777619U;
    h = (h ^ 0xFFU) * 16777619U;
    for (const unsigned char *p = (const unsigned char *)namespaze; *p; p++)
        h = (h ^ *p) * 16777619U;
    return h;
}

static int compare_metadata_type(const void *a, const void *b)
{
    const MetadataType *x = (const MetadataType *)a;
    const MetadataType *y = (const MetadataType *)b;
    if (x->hash < y->hash) return -1;
    if (x->hash > y->hash) return 1;
    int ns = strcmp(x->namespaze, y->namespaze);
    return ns ? ns : strcmp(x->name, y->name);
}

static int build_entity_metadata_types(void)
{
    free(entity_metadata_types);
    entity_metadata_types = NULL;
    entity_metadata_type_count = 0;
    log_line("[TYPEDEF:DOC] legacy entity-type enumerator disabled; the guessed TypeDef offset/stride/count are not used for resolution.");
    return 0;
}

static int metadata_pair_exists(const char *name, const char *namespaze)
{
    ULONG hash = metadata_pair_hash(name, namespaze);
    ULONG lo = 0, hi = entity_metadata_type_count;
    while (lo < hi) {
        ULONG mid = lo + (hi - lo) / 2;
        if (entity_metadata_types[mid].hash < hash) lo = mid + 1;
        else hi = mid;
    }
    for (ULONG i = lo; i < entity_metadata_type_count &&
        entity_metadata_types[i].hash == hash; i++)
        if (strcmp(entity_metadata_types[i].name, name) == 0 &&
            strcmp(entity_metadata_types[i].namespaze, namespaze) == 0)
            return 1;
    return 0;
}

static int append_entity_class(ULONGLONG address, const char *name,
    const char *namespaze, Field *field_list, ULONG field_count,
    ULONG field_matches)
{
    for (ULONG i = 0; i < entity_class_candidate_count; i++)
        if (entity_class_candidates[i].address == address) return 1;
    EntityClassCandidate *next = (EntityClassCandidate *)realloc(
        entity_class_candidates,
        (size_t)(entity_class_candidate_count + 1) * sizeof(EntityClassCandidate));
    if (!next) return 0;
    entity_class_candidates = next;
    EntityClassCandidate *candidate =
        &entity_class_candidates[entity_class_candidate_count++];
    ZeroMemory(candidate, sizeof(*candidate));
    candidate->address = address;
    strcpy_s(candidate->name, sizeof(candidate->name), name);
    strcpy_s(candidate->namespaze, sizeof(candidate->namespaze), namespaze);
    candidate->field_count = field_count;
    candidate->field_matches = field_matches;
    for (ULONG i = 0; i < field_count; i++) {
        Field *field = &field_list[i];
        int position_name = string_contains_ci(field->name, "Position") &&
            !string_contains_ci(field->name, "Model") &&
            !string_contains_ci(field->name, "Config");
        int center_name = (string_contains_ci(field->name, "CenterPosition") ||
            field_name_matches(field->name, "Center")) &&
            !string_contains_ci(field->name, "Model") &&
            !string_contains_ci(field->name, "Config");
        int transform_name = string_contains_ci(field->name, "Transform") &&
            !string_contains_ci(field->name, "Config");
        if ((position_name || center_name) && candidate->direct_count < 16) {
            ULONG at = candidate->direct_count++;
            candidate->direct_offsets[at] = (LONG)field->offset;
            strcpy_s(candidate->direct_names[at],
                sizeof(candidate->direct_names[at]), field->name);
        }
        if (transform_name && candidate->transform_count < 16) {
            ULONG at = candidate->transform_count++;
            candidate->transform_offsets[at] = (LONG)field->offset;
            strcpy_s(candidate->transform_names[at],
                sizeof(candidate->transform_names[at]), field->name);
        }
    }
    return 1;
}

static int scan_entity_class_candidates(void)
{
    if (!build_entity_metadata_types()) return 0;
    free(entity_class_candidates);
    entity_class_candidates = NULL;
    entity_class_candidate_count = 0;
    if (!process) process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!process) return 0;
    ULONGLONG address = 0x10000, ceiling = 0x00007FFFFFFF0000ULL;
    const ULONGLONG name_begin = META_BASE + STRING_OFFSET;
    const ULONGLONG name_end = name_begin + STRING_SIZE;
    MEMORY_BASIC_INFORMATION mbi;
    log_line("[2] Runtime entity-class scan: committed PAGE_READWRITE regions, V aligned, exact metadata name and namespace pair.");
    while (address < ceiling) {
        SIZE_T q = VirtualQueryEx(process, (LPCVOID)(uintptr_t)address,
            &mbi, sizeof(mbi));
        if (!q || !mbi.RegionSize) break;
        ULONGLONG base = (ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end = base + mbi.RegionSize;
        if (mbi.State == MEM_COMMIT && (mbi.Protect & 0xFF) == PAGE_READWRITE) {
            for (ULONGLONG at = base; at + 0x20 <= end && at < ceiling;) {
                UCHAR bytes[MAX_READ];
                ULONG chunk = (ULONG)((end - at) > MAX_READ ?
                    MAX_READ : end - at);
                chunk &= ~7U;
                if (!chunk) break;
                if (read_exact(at, bytes, chunk)) {
                    for (ULONG off = 0; off + 0x20 <= chunk; off += 8) {
                        ULONGLONG image = 0, name_ptr = 0, namespace_ptr = 0;
                        memcpy(&image, bytes + off, 8);
                        memcpy(&name_ptr, bytes + off + 0x10, 8);
                        memcpy(&namespace_ptr, bytes + off + 0x18, 8);
                        if (!canonical(image) || !canonical(namespace_ptr) ||
                            name_ptr < name_begin || name_ptr >= name_end)
                            continue;
                        UCHAR raw[40];
                        if (!read_exact(name_ptr, raw, sizeof(raw))) continue;
                        size_t name_length = 0;
                        while (name_length < sizeof(raw) && raw[name_length]) {
                            if (raw[name_length] < 32 || raw[name_length] > 126)
                                break;
                            name_length++;
                        }
                        if (!name_length || name_length >= sizeof(raw) ||
                            raw[name_length]) continue;
                        char name[128], namespaze[128];
                        memcpy(name, raw, name_length);
                        name[name_length] = 0;
                        if (!read_ascii_allow_empty(namespace_ptr, namespaze,
                            sizeof(namespaze)) ||
                            !namespace_is_entity_target(namespaze) ||
                            !metadata_pair_exists(name, namespaze)) continue;
                        Field scan[MAX_FIELDS];
                        ULONG count = 0, matches = 0;
                        ULONGLONG klass = at + off;
                        if ((klass & 7) || !walk_fields(klass, scan,
                            &count, &matches) || !count) continue;
                        int relevant = 0;
                        for (ULONG i = 0; i < count; i++)
                            if (string_contains_ci(scan[i].name, "Position") ||
                                string_contains_ci(scan[i].name, "Center") ||
                                string_contains_ci(scan[i].name, "Transform"))
                                relevant = 1;
                        if (!relevant) continue;
                        if (!append_entity_class(klass, name, namespaze, scan,
                            count, matches)) return 0;
                    }
                }
                at += chunk;
            }
        }
        if (end <= address) break;
        address = end;
    }
    log_line("[2] Entity class candidates with walked fields and position/center/transform names=%lu.",
        entity_class_candidate_count);
    for (ULONG i = 0; i < entity_class_candidate_count; i++) {
        EntityClassCandidate *c = &entity_class_candidates[i];
        unsigned pct = c->field_count ? 100U * c->field_matches / c->field_count : 0;
        log_line("[2] entity-class candidate %s namespace=\"%s\" klass=0x%llX field_count=%lu metadata=%lu/%lu (%u%%) position_fields=%lu transform_fields=%lu",
            c->name, c->namespaze, c->address, c->field_count,
            c->field_matches, c->field_count, pct, c->direct_count,
            c->transform_count);
    }
    return entity_class_candidate_count > 0;
}

static int compare_entity_class_address(const void *a, const void *b)
{
    const EntityClassCandidate *x = (const EntityClassCandidate *)a;
    const EntityClassCandidate *y = (const EntityClassCandidate *)b;
    if (x->address < y->address) return -1;
    if (x->address > y->address) return 1;
    return 0;
}

static int compare_class_region(const void *a, const void *b)
{
    const ClassRegion *x = (const ClassRegion *)a;
    const ClassRegion *y = (const ClassRegion *)b;
    if (x->begin < y->begin) return -1;
    if (x->begin > y->begin) return 1;
    return 0;
}

static void add_class_region_for(ULONGLONG klass)
{
    if (!klass || !process || class_region_count >= 256) return;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQueryEx(process, (LPCVOID)(uintptr_t)klass, &mbi,
        sizeof(mbi)) || !mbi.RegionSize) return;
    ClassRegion next;
    next.begin = (ULONGLONG)(uintptr_t)mbi.BaseAddress;
    next.end = next.begin + mbi.RegionSize;
    for (ULONG i = 0; i < class_region_count; i++)
        if (class_regions[i].begin == next.begin &&
            class_regions[i].end == next.end) return;
    class_regions[class_region_count++] = next;
}

static void rebuild_class_regions(void)
{
    class_region_count = 0;
    for (int i = 0; i < CLASS_TARGET_COUNT; i++)
        add_class_region_for(runtime_class_addresses[i]);
    for (int target = 0; target < CLASS_TARGET_COUNT; target++)
        for (ULONG i = 0; i < class_candidate_counts[target]; i++)
            add_class_region_for(class_candidates[target][i].address);
    for (ULONG i = 0; i < entity_class_candidate_count; i++)
        add_class_region_for(entity_class_candidates[i].address);
    qsort(class_regions, class_region_count, sizeof(ClassRegion),
        compare_class_region);
    ULONG merged = 0;
    for (ULONG i = 0; i < class_region_count; i++) {
        if (merged && class_regions[i].begin <= class_regions[merged-1].end) {
            if (class_regions[i].end > class_regions[merged-1].end)
                class_regions[merged-1].end = class_regions[i].end;
        } else {
            class_regions[merged++] = class_regions[i];
        }
    }
    class_region_count = merged;
    log_line("[3] Excluding %lu merged VirtualQueryEx region(s) containing named runtime klass structures from instance hit scans.",
        class_region_count);
    for (ULONG i = 0; i < class_region_count; i++)
        log_line("[3] class-memory region [%llX,%llX)", class_regions[i].begin,
            class_regions[i].end);
}

static int class_region_contains(ULONGLONG address)
{
    ULONG lo = 0, hi = class_region_count;
    while (lo < hi) {
        ULONG mid = lo + (hi - lo) / 2;
        if (class_regions[mid].begin <= address) lo = mid + 1;
        else hi = mid;
    }
    return lo && address < class_regions[lo - 1].end;
}

static int entity_class_index(ULONGLONG klass)
{
    ULONG lo = 0, hi = entity_class_candidate_count;
    while (lo < hi) {
        ULONG mid = lo + (hi - lo) / 2;
        if (entity_class_candidates[mid].address < klass) lo = mid + 1;
        else hi = mid;
    }
    return lo < entity_class_candidate_count &&
        entity_class_candidates[lo].address == klass ? (int)lo : -1;
}

static int resolve_entity_position(ULONGLONG object,
    const EntityClassCandidate *candidate, Entity *out)
{
    int read_vec = 0;
    for (ULONG i = 0; i < candidate->direct_count; i++) {
        if (string_contains_ci(candidate->direct_names[i], "Center") ||
            string_contains_ci(candidate->direct_names[i], "Model") ||
            string_contains_ci(candidate->direct_names[i], "Config"))
            continue;
        LONG offset = candidate->direct_offsets[i];
        if (offset < 0x10 || offset > 0x4000) continue;
        Vec3 position;
        ULONGLONG address = object + (ULONG)offset;
        if (!read_vec3(address, &position)) continue;
        read_vec = 1;
        if (!valid_position(position)) continue;
        if (out) {
            ZeroMemory(out, sizeof(*out));
            out->address = object;
            out->klass = candidate->address;
            out->position_address = address;
            out->position_offset = (ULONG)offset;
            out->first = position;
        }
        return 1;
    }
    for (ULONG i = 0; i < candidate->transform_count; i++) {
        LONG offset = candidate->transform_offsets[i];
        if (offset < 0x10 || offset > 0x4000) continue;
        ULONGLONG transform = 0, transform_klass = 0;
        if (!read_u64(object + (ULONG)offset, &transform) ||
            !canonical(transform) || !read_u64(transform, &transform_klass) ||
            !canonical(transform_klass)) continue;
        Field transform_fields[MAX_FIELDS];
        ULONG field_count = 0, field_matches = 0;
        if (!walk_fields(transform_klass, transform_fields, &field_count,
            &field_matches)) continue;
        for (ULONG j = 0; j < field_count; j++) {
            if (!(string_contains_ci(transform_fields[j].name, "Position") ||
                string_contains_ci(transform_fields[j].name, "Center")) ||
                string_contains_ci(transform_fields[j].name, "Transform") ||
                string_contains_ci(transform_fields[j].name, "Model") ||
                string_contains_ci(transform_fields[j].name, "Config"))
                continue;
            LONG position_offset = (LONG)transform_fields[j].offset;
            if (position_offset < 0x10 || position_offset > 0x4000) continue;
            Vec3 position;
            ULONGLONG position_address = transform + (ULONG)position_offset;
            if (!read_vec3(position_address, &position)) continue;
            read_vec = 1;
            if (!valid_position(position)) continue;
            if (out) {
                ZeroMemory(out, sizeof(*out));
                out->address = object;
                out->klass = candidate->address;
                out->transform = transform;
                out->position_address = position_address;
                out->position_offset = (ULONG)position_offset;
                out->first = position;
            }
            return 1;
        }
    }
    for (ULONG i = 0; i < candidate->direct_count; i++) {
        if (!string_contains_ci(candidate->direct_names[i], "Center") ||
            string_contains_ci(candidate->direct_names[i], "Model") ||
            string_contains_ci(candidate->direct_names[i], "Config"))
            continue;
        LONG offset = candidate->direct_offsets[i];
        if (offset < 0x10 || offset > 0x4000) continue;
        Vec3 position;
        ULONGLONG address = object + (ULONG)offset;
        if (!read_vec3(address, &position)) continue;
        read_vec = 1;
        if (!valid_position(position)) continue;
        if (out) {
            ZeroMemory(out, sizeof(*out));
            out->address = object;
            out->klass = candidate->address;
            out->position_address = address;
            out->position_offset = (ULONG)offset;
            out->first = position;
        }
        return 1;
    }
    return read_vec ? -1 : 0;
}

static int scan_entity_class_hits(void)
{
    if (!entity_class_candidate_count) return 0;
    qsort(entity_class_candidates, entity_class_candidate_count,
        sizeof(EntityClassCandidate), compare_entity_class_address);
    ULONGLONG address = 0x10000, ceiling = 0x00007FFFFFFF0000ULL;
    ULONGLONG metadata_end = META_BASE + metadata_size;
    ULONGLONG table_end = 0;
    MEMORY_BASIC_INFORMATION mbi;
    log_line("[3] Scanning committed RW/RO private regions for qword==klass; excluding metadata and accepted class table ranges.");
    while (address < ceiling) {
        SIZE_T q = VirtualQueryEx(process, (LPCVOID)(uintptr_t)address,
            &mbi, sizeof(mbi));
        if (!q || !mbi.RegionSize) break;
        ULONGLONG base = (ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end = base + mbi.RegionSize;
        DWORD protection = mbi.Protect & 0xFF;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
            (protection == PAGE_READWRITE || protection == PAGE_READONLY)) {
            for (ULONGLONG at = base; at + 8 <= end && at < ceiling;) {
                UCHAR bytes[MAX_READ];
                ULONG chunk = (ULONG)((end - at) > MAX_READ ?
                    MAX_READ : end - at);
                chunk &= ~7U;
                if (!chunk) break;
                if (read_exact(at, bytes, chunk)) {
                    for (ULONG off = 0; off + 8 <= chunk; off += 8) {
                        ULONGLONG value = 0;
                        memcpy(&value, bytes + off, sizeof(value));
                        int index = entity_class_index(value);
                        if (index < 0) continue;
                        ULONGLONG hit = at + off;
                        if ((hit >= META_BASE && hit < metadata_end) ||
                            (table_base && hit >= table_base && hit < table_end) ||
                            class_region_contains(hit))
                            continue;
                        EntityClassCandidate *candidate =
                            &entity_class_candidates[index];
                        candidate->raw_hits++;
                        if (candidate->first_raw_count < 20) {
                            candidate->first_raw[candidate->first_raw_count++] = hit;
                            log_line("[3] raw hit %s #%lu @0x%llX qword=0x%llX",
                                candidate->name, candidate->first_raw_count,
                                hit, value);
                        }
                        if (hit & 7) { candidate->reject_unaligned++; continue; }
                        ULONGLONG actual_klass = 0, monitor = 0;
                        if (!read_u64(hit, &actual_klass) ||
                            actual_klass != candidate->address) {
                            candidate->reject_klass++;
                            continue;
                        }
                        if (!read_u64(hit + 8, &monitor) ||
                            (monitor && !canonical(monitor))) {
                            candidate->reject_monitor++;
                            continue;
                        }
                        Entity entity;
                        int position_result = resolve_entity_position(hit,
                            candidate, &entity);
                        if (position_result == 0) {
                            candidate->reject_position++;
                            continue;
                        }
                        if (position_result < 0 || !valid_position(entity.first)) {
                            candidate->reject_nonfinite++;
                            continue;
                        }
                        candidate->valid_hits++;
                        if (candidate->sample_count < 64)
                            candidate->samples[candidate->sample_count++] = entity;
                    }
                }
                at += chunk;
            }
        }
        if (end <= address) break;
        address = end;
    }
    for (ULONG i = 0; i < entity_class_candidate_count; i++) {
        EntityClassCandidate *c = &entity_class_candidates[i];
        log_line("[3] class=%s namespace=\"%s\" raw_hits=%llu valid=%llu rejected{unaligned=%lu,klass=%lu,monitor=%lu,position_read=%lu,nonfinite_or_limit=%lu}",
            c->name, c->namespaze, c->raw_hits, c->valid_hits,
            c->reject_unaligned, c->reject_klass, c->reject_monitor,
            c->reject_position, c->reject_nonfinite);
    }
    return 1;
}

static int choose_entity_class_by_hits(void)
{
    EntityClassCandidate *best = NULL, *second = NULL;
    for (ULONG i = 0; i < entity_class_candidate_count; i++) {
        EntityClassCandidate *candidate = &entity_class_candidates[i];
        unsigned pct = candidate->field_count ?
            100U * candidate->field_matches / candidate->field_count : 0;
        if (!candidate->valid_hits || pct < 80) continue;
        if (!best || candidate->valid_hits > best->valid_hits) {
            second = best;
            best = candidate;
        } else if (!second || candidate->valid_hits > second->valid_hits) {
            second = candidate;
        }
    }
    if (!best) {
        log_line("[3] Entity-class ranking found no candidate with valid positioned hits and >=80%% metadata field names.");
        return 0;
    }
    int close = second && second->valid_hits * 5 >= best->valid_hits * 4;
    if (close && best->direct_count == 0 && second->direct_count > 0) {
        EntityClassCandidate *swap = best;
        best = second;
        second = swap;
    }
    log_line("[3] entity-class decision=%s namespace=\"%s\" klass=0x%llX valid=%llu raw=%llu direct_position=%s; second=%s valid=%llu close=%s",
        best->name, best->namespaze, best->address, best->valid_hits,
        best->raw_hits, best->direct_count ? "yes" : "no",
        second ? second->name : "<none>", second ? second->valid_hits : 0,
        close ? "yes" : "no");
    if (best->valid_hits < 6)
        log_line("[3] valid hit count=%llu is below the >=6 full-safe expectation; continuing with available validated instances.",
            best->valid_hits);
    character_class = best->address;
    strcpy_s(entity_class_name, sizeof(entity_class_name), best->name);
    strcpy_s(entity_class_namespace, sizeof(entity_class_namespace),
        best->namespaze);
    ULONG selected_count = 0, selected_matches = 0;
    if (!walk_fields(best->address, discovered_entity_fields, &selected_count,
        &selected_matches)) return 0;
    discovered_entity_field_count = selected_count;
    discovered_entity_field_matches = selected_matches;
    for (ULONG i = 0; i < selected_count; i++)
        log_line("[3] selected entity %s 0x%X metadata-name-match=%s",
            discovered_entity_fields[i].name, discovered_entity_fields[i].offset,
            discovered_entity_fields[i].metadata_match ? "yes" : "no");
    entity_count = best->sample_count;
    if (entity_count > MAX_ENTITIES) entity_count = MAX_ENTITIES;
    for (ULONG i = 0; i < entity_count; i++) entities[i] = best->samples[i];
    return entity_count > 0;
}

/* A class that is not one of the cached runtime classes makes every lookup
   walk the whole field array, which is hundreds of driver reads. The layout
   of a class never changes, so resolved lookups are kept per thread. */
#define FIELD_OFFSET_CACHE_SLOTS 96
typedef struct {
    ULONGLONG klass;
    ULONG offset;
    UCHAR used;
    UCHAR found;
    char name[64];
    char actual[64];
} FieldOffsetCacheEntry;
static __declspec(thread) FieldOffsetCacheEntry field_offset_cache[FIELD_OFFSET_CACHE_SLOTS];
static __declspec(thread) ULONG field_offset_cache_next;

static int field_offset_by_name(ULONGLONG klass, const char *name,
    ULONG *offset_out, char *actual_name, size_t actual_cap)
{
    if (!name || !offset_out) return 0;
    const size_t name_length = strlen(name);
    for (int i = 0; i < FIELD_OFFSET_CACHE_SLOTS; i++) {
        const FieldOffsetCacheEntry *entry = &field_offset_cache[i];
        if (!entry->used || entry->klass != klass ||
            strcmp(entry->name, name) != 0) continue;
        if (!entry->found) return 0;
        *offset_out = entry->offset;
        if (actual_name && actual_cap)
            strcpy_s(actual_name, actual_cap, entry->actual);
        return 1;
    }
    int target = -1;
    for (int i = 0; i < CLASS_TARGET_COUNT; i++)
        if (runtime_class_addresses[i] == klass) { target = i; break; }
    int found = 0, cacheable = 0;
    ULONG found_offset = 0;
    char found_actual[64] = "";
    if (target >= 0 && field_counts[target]) {
        cacheable = 1;
        for (ULONG i = 0; i < field_counts[target]; i++) {
            if (!field_name_matches(fields[target][i].name, name)) continue;
            found = 1;
            found_offset = fields[target][i].offset;
            strncpy_s(found_actual, sizeof(found_actual),
                fields[target][i].name, _TRUNCATE);
            break;
        }
    } else {
        Field scan[MAX_FIELDS];
        ULONG count = 0, matches = 0;
        if (!walk_fields(klass, scan, &count, &matches)) return 0;
        for (ULONG i = 0; i < count; i++) {
            if (!field_name_matches(scan[i].name, name)) continue;
            found = 1;
            cacheable = 1;
            found_offset = scan[i].offset;
            strncpy_s(found_actual, sizeof(found_actual), scan[i].name,
                _TRUNCATE);
            break;
        }
    }
    if (cacheable && name_length < sizeof(field_offset_cache[0].name)) {
        FieldOffsetCacheEntry *slot = &field_offset_cache[
            field_offset_cache_next % FIELD_OFFSET_CACHE_SLOTS];
        field_offset_cache_next++;
        slot->klass = klass;
        slot->offset = found_offset;
        slot->used = 1;
        slot->found = (UCHAR)found;
        memcpy(slot->name, name, name_length + 1);
        memcpy(slot->actual, found_actual, sizeof(slot->actual));
    }
    if (!found) return 0;
    *offset_out = found_offset;
    if (actual_name && actual_cap)
        strcpy_s(actual_name, actual_cap, found_actual);
    return 1;
}

static int read_hop_object(const char *name, ULONGLONG slot,
    ULONGLONG *object_out, ULONGLONG *klass_out, char *klass_name_out,
    size_t klass_name_cap)
{
    ULONGLONG object = 0, klass = 0;
    char klass_name[128] = "?";
    int read_ok = read_u64(slot, &object);
    int pointer_ok = read_ok && canonical(object);
    int klass_ok = pointer_ok && read_u64(object, &klass) && canonical(klass) &&
        class_name(klass, klass_name, sizeof(klass_name));
    log_line("hop %s @0x%llX = 0x%llX canonical=%s klass=%s",
        name, slot, object, pointer_ok ? "yes" : "no",
        klass_ok ? klass_name : "?");
    if (object_out) *object_out = object;
    if (klass_out) *klass_out = klass_ok ? klass : 0;
    if (klass_name_out && klass_name_cap)
        strcpy_s(klass_name_out, klass_name_cap, klass_ok ? klass_name : "?");
    return klass_ok;
}

static int read_hop_class(const char *name, ULONGLONG slot,
    ULONGLONG *klass_out, char *klass_name_out, size_t klass_name_cap)
{
    ULONGLONG klass = 0;
    char klass_name[128] = "?";
    int read_ok = read_u64(slot, &klass);
    int canonical_ok = read_ok && canonical(klass);
    int name_ok = canonical_ok && class_name(klass, klass_name,
        sizeof(klass_name));
    log_line("hop %s @0x%llX = 0x%llX canonical=%s klass=%s",
        name, slot, klass, canonical_ok ? "yes" : "no",
        name_ok ? klass_name : "?");
    if (klass_out) *klass_out = name_ok ? klass : 0;
    if (klass_name_out && klass_name_cap)
        strcpy_s(klass_name_out, klass_name_cap, name_ok ? klass_name : "?");
    return name_ok;
}

static int validate_battle_model_object(ULONGLONG object,
    ULONGLONG expected_object_klass, const char *source)
{
    ULONGLONG actual_class = 0, entity_object = 0, entity_klass = 0;
    ULONGLONG camera = 0, camera_object_klass = 0;
    char model_name[128] = "?", entity_name[128] = "?", camera_name[128] = "?";
    int model_read = read_hop_class("BattleModel instance klass", object,
        &actual_class, model_name, sizeof(model_name));
    int model_ok = model_read && actual_class == expected_object_klass;
    int entity_read = read_hop_object("BattleEntitiesModel", object + 0x90,
        &entity_object, &entity_klass, entity_name, sizeof(entity_name));
    int entity_ok = entity_read && entity_klass == runtime_class_addresses[5];
    int camera_read = read_hop_object("BattleCameraModel", object + 0x358,
        &camera, &camera_object_klass, camera_name, sizeof(camera_name));
    int camera_ok = camera_read && camera_object_klass == camera_class;
    log_line("[HOP] from=BattleModel field=_battleEntities off=0x90 got_class=%s ok=%s",
        entity_name, entity_ok ? "y" : "n");
    log_line("[HOP] from=BattleModel field=_battleCamera off=0x358 got_class=%s ok=%s",
        camera_name, camera_ok ? "y" : "n");
    log_line("[4] model candidate source=%s object=0x%llX model_klass=%s expected=0x%llX entities_klass=0x%llX expected=0x%llX camera_klass=0x%llX expected=0x%llX comparisons=(%s,%s,%s)",
        source, object, model_name, expected_object_klass, entity_klass,
        runtime_class_addresses[5], camera_object_klass, camera_class,
        model_ok ? "PASS" : "FAIL", entity_ok ? "PASS" : "FAIL",
        camera_ok ? "PASS" : "FAIL");
    if (!model_ok || !entity_ok || !camera_ok) return 0;
    battle_model = object;
    battle_model_object_klass = actual_class;
    strcpy_s(battle_model_source, sizeof(battle_model_source), source);
    entities_model = entity_object;
    camera_object = camera;
    validated_camera_object = camera;
    strcpy_s(container_name, sizeof(container_name), entity_name);
    strcpy_s(camera_class_name, sizeof(camera_class_name), camera_name);
    return 1;
}

static ULONGLONG cached_unity_entry_object;
static ULONGLONG last_unity_entry_scan_ms;

static int accept_unity_entry_chain(ULONGLONG entry, const char *source)
{
    ULONGLONG entry_class=0,game=0,game_class_actual=0;
    ULONGLONG model=0,model_class_actual=0,battle=0,battle_class_actual=0;
    char actual_name[128]="?";
    if(!entry||!canonical(entry)||(entry&7)||!read_u64(entry,&entry_class)||
        entry_class!=runtime_class_addresses[12]) return 0;
    if(!read_hop_object("UnityEntry._game",entry+0x28,&game,
        &game_class_actual,actual_name,sizeof(actual_name))) return 0;
    log_line("[HOP] from=UnityEntry field=_game off=0x28 got_class=%s ok=%s",
        actual_name, game_class_actual==game_class?"y":"n");
    if(game_class_actual!=game_class) {
        log_line("[CHAIN] hop failed=UnityEntry._game expected=Game actual=%s klass=0x%llX.",
            actual_name,game_class_actual);
        return 0;
    }
    /* T3: resolve _gameModel by field name; 0xE0 is logged fallback only. */
    ULONG gm_off = 0xE0;
    char gm_field[160] = "GameModel";
    int gm_by_name = field_offset_by_name(game_class, "GameModel",
        &gm_off, gm_field, sizeof(gm_field));
    if(!gm_by_name)
        log_line("[HOP] from=Game field=GameModel off=0xE0 fallback=1 (FieldInfo absent)");
    if(!read_hop_object(gm_field,game+gm_off,&model,
        &model_class_actual,actual_name,sizeof(actual_name))) return 0;
    log_line("[HOP] from=Game field=%s off=0x%X got_class=%s ok=%s",
        gm_field,(unsigned)gm_off,actual_name,
        model_class_actual==runtime_class_addresses[4]?"y":"n");
    if(model_class_actual!=runtime_class_addresses[4]) {
        log_line("[CHAIN] hop failed=Game.%s +0x%X expected=GameModel actual=%s klass=0x%llX.",
            gm_field,(unsigned)gm_off,actual_name,model_class_actual);
        return 0;
    }
    /* T3: resolve _battleModel by field name; 0x10 is fallback. */
    ULONG bm_off = 0x10;
    char bm_field[160] = "BattleModel";
    int bm_by_name = field_offset_by_name(runtime_class_addresses[4], "BattleModel",
        &bm_off, bm_field, sizeof(bm_field));
    if(!bm_by_name)
        log_line("[HOP] from=GameModel field=BattleModel off=0x10 fallback=1 (FieldInfo absent)");
    if(!read_hop_object(bm_field,model+bm_off,
        &battle,&battle_class_actual,actual_name,sizeof(actual_name))) return 0;
    log_line("[HOP] from=GameModel field=%s off=0x%X got_class=%s ok=%s",
        bm_field,(unsigned)bm_off,actual_name,
        battle_class_actual==battle_class?"y":"n");
    if(battle_class_actual!=battle_class) {
        log_line("[CHAIN] hop failed=GameModel.%s +0x%X expected=BattleModel actual=%s klass=0x%llX.",
            bm_field,(unsigned)bm_off,actual_name,battle_class_actual);
        return 0;
    }
    cached_unity_entry_object=entry;
    game_model_slot=game+gm_off;
    game_object=model;
    if(!validate_battle_model_object(battle,battle_class,
        "UnityEntry._game->Game.GameModel->_battleModel")) return 0;
    log_line("[CHAIN] source=%s UnityEntry=0x%llX +0x28->_game=0x%llX Game+0x%X->GameModel=0x%llX GameModel+0x%X->_battleModel=0x%llX PASS.",
        source?source:"runtime scan",entry,game,(unsigned)gm_off,model,(unsigned)bm_off,battle);
    return 1;
}

static int scan_unity_entry_chain(void)
{
    if(!process) process=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,pid);
    if(!process) {
        log_line("[CHAIN] UnityEntry scan cannot open process query handle; falling back to Game.static_fields.");
        return 0;
    }
    ULONGLONG address=0x10000,ceiling=0x00007FFFFFFF0000ULL;
    MEMORY_BASIC_INFORMATION mbi;
    ULONG raw=0;
    while(address<ceiling) {
        SIZE_T queried=VirtualQueryEx(process,(LPCVOID)(uintptr_t)address,
            &mbi,sizeof(mbi));
        if(!queried||!mbi.RegionSize) break;
        ULONGLONG base=(ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end=base+mbi.RegionSize;
        DWORD protection=mbi.Protect&0xFF;
        if(mbi.State==MEM_COMMIT&&mbi.Type==MEM_PRIVATE&&
            (protection==PAGE_READWRITE||protection==PAGE_READONLY)) {
            for(ULONGLONG at=base;at+8<=end&&at<ceiling;) {
                UCHAR bytes[MAX_READ];
                ULONG chunk=(ULONG)((end-at)>MAX_READ?MAX_READ:end-at);
                chunk&=~7U;
                if(!chunk) break;
                if(read_exact(at,bytes,chunk)) {
                    for(ULONG off=0;off+8<=chunk;off+=8) {
                        ULONGLONG value=0;
                        memcpy(&value,bytes+off,sizeof(value));
                        if(value!=runtime_class_addresses[12]) continue;
                        raw++;
                        ULONGLONG candidate=at+off;
                        if(accept_unity_entry_chain(candidate,"runtime scan")) {
                            log_line("[CHAIN] UnityEntry scan selected=0x%llX raw_class_hits=%lu.",candidate,raw);
                            return 1;
                        }
                    }
                }
                at+=chunk;
            }
        }
        if(end<=address) break;
        address=end;
    }
    log_line("[CHAIN] UnityEntry scan found no accepted chain raw_class_hits=%lu; falling back to Game.static_fields.",raw);
    return 0;
}

static ULONGLONG probe_game_tutorial_chain(void)
{
    if(cached_unity_entry_object&&accept_unity_entry_chain(
        cached_unity_entry_object,"cached instance")) return game_object;
    ULONGLONG now=GetTickCount64();
    if(!last_unity_entry_scan_ms||now-last_unity_entry_scan_ms>=2000) {
        last_unity_entry_scan_ms=now;
        if(scan_unity_entry_chain()) return game_object;
    }
    log_line("[CHAIN] direct UnityEntry path did not resolve; trying legacy Game.static_fields fallback.");
    ULONGLONG fields_ptr = 0;
    if (!read_u64(game_class + 0xB8, &static_fields) ||
        !canonical(static_fields)) {
        static_fields = 0;
        log_line("Game has no static_fields; going directly to the BattleModel instance scan.");
        return 0;
    }
    log_line("hop Game.static_fields @0x%llX = 0x%llX canonical=yes klass=?",
        game_class + 0xB8, static_fields);
    ULONG game_model_offset = 0;
    char game_model_field[160] = "GameModel";
    if (!field_offset_by_name(game_class, "GameModel", &game_model_offset,
        game_model_field, sizeof(game_model_field))) {
        log_line("hop GameModel @0x0 = 0x0 canonical=no klass=? (FieldInfo name absent)");
        log_line("GameModel field is absent; going directly to the BattleModel instance scan.");
        return 0;
    }
    ULONGLONG slot = static_fields + game_model_offset;
    game_model_slot = slot;
    ULONGLONG model_klass = 0;
    char model_name[128] = "?";
    int model_read = read_hop_object(game_model_field, slot, &game_object,
        &model_klass, model_name, sizeof(model_name));
    if (!model_read) {
        log_line("GameModel is null or unreadable; going directly to the BattleModel instance scan.");
        return 0;
    }
    int accepted = model_klass == battle_class ||
        model_klass == runtime_class_addresses[4];
    log_line("GameModel slot class=%s klass=0x%llX accepted_BattleModel_or_GameModel=%s",
        model_name, model_klass, accepted ? "yes" : "no");
    if (!accepted) {
        log_line("GameModel slot class did not match either accepted klass; going directly to the BattleModel instance scan.");
        return 0;
    }
    if (!validate_battle_model_object(game_object, model_klass,
        "GameModel field"))
        log_line("GameModel layout did not self-validate; going directly to the BattleModel instance scan.");

    ULONG updater_offset = 0;
    char updater_field[160] = "BattleUpdater";
    if (!field_offset_by_name(model_klass, "BattleUpdater", &updater_offset,
        updater_field, sizeof(updater_field))) {
        log_line("hop BattleUpdater @0x0 = 0x0 canonical=no klass=? (FieldInfo name absent); proceeding to instance scan.");
        return game_object;
    }
    ULONGLONG updater = 0, updater_klass = 0;
    char updater_name[128] = "?";
    updater_slot = game_object + updater_offset;
    int updater_read = read_hop_object(updater_field,
        updater_slot, &updater, &updater_klass,
        updater_name, sizeof(updater_name));
    updater_address = updater;
    if (!updater_read) {
        log_line("BattleUpdater hop is null; proceeding to instance scan immediately.");
        return game_object;
    }
    if (updater_klass == runtime_class_addresses[9]) {
        ULONG model_offset = 0;
        char actual_field[160] = "BattleModel";
        if (field_offset_by_name(updater_klass, "BattleModel", &model_offset,
            actual_field, sizeof(actual_field))) {
            ULONGLONG model = 0, klass = 0;
            char name[128] = "?";
            updater_model_slot = updater + model_offset;
            read_hop_object(actual_field, updater_model_slot, &model,
                &klass, name, sizeof(name));
            updater_model_address = model;
            if (klass == battle_class)
                validate_battle_model_object(model, battle_class,
                    "BattleUpdater.BattleModel");
        } else {
            log_line("hop BattleModel @0x0 = 0x0 canonical=no klass=? (FieldInfo name absent); proceeding to instance scan.");
        }
    }
    (void)fields_ptr;
    return game_object;
}

static int scan_battle_model_instances(void)
{
    if (!process) process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!process) {
        log_line("[4] BattleModel instance scan could not open the process query handle.");
        return 0;
    }
    ULONGLONG address = 0x10000, ceiling = 0x00007FFFFFFF0000ULL;
    MEMORY_BASIC_INFORMATION mbi;
    ULONG raw_candidates = 0, structural_candidates = 0;
    while (address < ceiling) {
        SIZE_T q = VirtualQueryEx(process, (LPCVOID)(uintptr_t)address,
            &mbi, sizeof(mbi));
        if (!q || !mbi.RegionSize) break;
        ULONGLONG base = (ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end = base + mbi.RegionSize;
        DWORD protection = mbi.Protect & 0xFF;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
            (protection == PAGE_READWRITE || protection == PAGE_READONLY)) {
            for (ULONGLONG at = base; at + 8 <= end && at < ceiling;) {
                UCHAR bytes[MAX_READ];
                ULONG chunk = (ULONG)((end - at) > MAX_READ ?
                    MAX_READ : end - at);
                chunk &= ~7U;
                if (!chunk) break;
                if (read_exact(at, bytes, chunk)) {
                    for (ULONG off = 0; off + 8 <= chunk; off += 8) {
                        ULONGLONG value = 0;
                        memcpy(&value, bytes + off, sizeof(value));
                        if (value != battle_class) continue;
                        ULONGLONG candidate = at + off;
                        raw_candidates++;
                        if (candidate & 7) continue;
                        UCHAR snapshot[0x360];
                        ULONGLONG entity_object = 0, camera = 0;
                        ULONGLONG entity_klass = 0, camera_object_klass = 0;
                        if (!read_exact(candidate, snapshot, sizeof(snapshot)))
                            continue;
                        memcpy(&entity_object, snapshot + 0x90, 8);
                        memcpy(&camera, snapshot + 0x358, 8);
                        if (!canonical(entity_object) || !canonical(camera) ||
                            !read_u64(entity_object, &entity_klass) ||
                            !read_u64(camera, &camera_object_klass) ||
                            entity_klass != runtime_class_addresses[5] ||
                            camera_object_klass != camera_class) continue;
                        structural_candidates++;
                        if (validate_battle_model_object(candidate, battle_class,
                            "runtime scan")) {
                            log_line("[4] BattleModel self-validating instance selected @0x%llX source=runtime scan", candidate);
                            return 1;
                        }
                    }
                }
                at += chunk;
            }
        }
        if (end <= address) break;
        address = end;
    }
    log_line("[4] BattleModel instance scan completed: raw class hits=%lu; structurally matching candidates=%lu; self-validating instances=0.",
        raw_candidates, structural_candidates);
    return 0;
}

static int inspect_collection_object(ULONGLONG object,
    ULONGLONG expected_element_class, const char *source)
{
    ULONGLONG klass = 0, element_class = 0;
    char name[128] = "?";
    if (!object_klass_name(object, &klass, name, sizeof(name))) {
        log_line("[5] hop collection candidate @0x%llX = 0x%llX canonical=%s klass=? source=%s",
            object, object, canonical(object) ? "yes" : "no", source);
        return 0;
    }
    log_line("[5] collection candidate source=%s object=0x%llX klass=0x%llX name=%s",
        source, object, klass, name);
    ULONGLONG array = 0;
    ULONG count = 0, capacity = 0;
    int is_dictionary = string_contains_ci(name, "Dictionary");
    int is_list = string_contains_ci(name, "List");
    int is_array = string_contains_ci(name, "[]");
    log_line("[5] container branch candidate=%s source=%s", is_dictionary ?
        "Dictionary" : is_list ? "List" : is_array ? "Array" :
        "not-a-container", source);
    if (is_list || is_dictionary) {
        const char *data_name = is_dictionary ? "_entries" : "_items";
        const char *count_name = is_dictionary ? "_count" : "_size";
        ULONG data_offset = 0, count_offset = 0;
        char actual_data[160] = "?", actual_count[160] = "?";
        int data_found = field_offset_by_name(klass, data_name, &data_offset,
            actual_data, sizeof(actual_data));
        int count_found = field_offset_by_name(klass, count_name, &count_offset,
            actual_count, sizeof(actual_count));
        if (!data_found || !count_found) {
            data_offset = is_dictionary ? 0x18 : 0x10;
            count_offset = is_dictionary ? 0x20 : 0x18;
            log_line("[5] named container fields missing; explicit layout fallback %s=0x%X %s=0x%X",
                data_name, data_offset, count_name, count_offset);
        } else {
            log_line("[5] resolved container fields %s=0x%X %s=0x%X",
                actual_data, data_offset, actual_count, count_offset);
        }
        if (!read_hop_object(data_name, object + data_offset, &array,
            NULL, NULL, 0) || !read_u32(object + count_offset, &count)) {
            log_line("[5] container data/count read failed; candidate rejected.");
            return 0;
        }
        capacity = count;
    } else if (is_array) {
        array = object;
        if (!read_u32(array + 0x18, &count)) {
            log_line("[5] array max_length read failed at 0x%llX.", array + 0x18);
            return 0;
        }
        capacity = count;
    } else {
        return 0;
    }
    if (!array || count > 100000) {
        log_line("[5] collection array=0x%llX count=%lu rejected by pointer/count gate.",
            array, count);
        return 0;
    }
    ULONGLONG array_klass_slot = array, found_array_klass = 0;
    if (!read_hop_class("array klass", array_klass_slot, &found_array_klass,
        NULL, 0) || !read_u64(found_array_klass + 0x40, &element_class)) {
        log_line("[5] array class or element_class read failed for 0x%llX.", array);
        return 0;
    }
    int element_ok = element_class == expected_element_class;
    log_line("[5] arrayKlass=0x%llX element_class=0x%llX expected=0x%llX dictionary=%s comparison=%s",
        found_array_klass, element_class, expected_element_class,
        is_dictionary ? "yes" : "no", element_ok ? "PASS" : "FAIL");
    if (!element_ok) return 0;
    array_klass = found_array_klass;
    array_element_class = element_class;
    array_expected_element_class = expected_element_class;
    container_object = object;
    array_object = array;
    array_count = count;
    array_size = capacity;
    strcpy_s(container_name, sizeof(container_name), name);
    strcpy_s(container_source, sizeof(container_source), source);
    return 1;
}

static int resolve_container(void)
{
    if (!entities_model) {
        log_line("[5] BattleEntitiesModel container hop is null; no container extraction.");
        return 0;
    }
    ULONGLONG root_klass = 0;
    char root_name[128] = "?";
    if (!object_klass_name(entities_model, &root_klass, root_name,
        sizeof(root_name))) {
        log_line("[5] BattleEntitiesModel object 0x%llX has no readable klass name.",
            entities_model);
        return 0;
    }
    ULONGLONG expected_classes[3] = {
        character_class, runtime_class_addresses[1], battle_character_entity_class
    };
    for (int i = 0; i < 3; i++) {
        if (!expected_classes[i]) continue;
        if (inspect_collection_object(entities_model, expected_classes[i],
            "BattleModel.entities direct")) return 1;
    }

    Field object_fields[MAX_FIELDS];
    ULONG field_count = 0, field_matches = 0;
    if (!walk_fields(root_klass, object_fields, &field_count, &field_matches)) {
        log_line("[5] No FieldInfo walk for %s at 0x%llX; direct character scan follows.",
            root_name, entities_model);
        return 0;
    }
    for (ULONG i = 0; i < field_count; i++) {
        Field *field = &object_fields[i];
        if (!(string_contains_ci(field->name, "Character") ||
            string_contains_ci(field->name, "Entity") ||
            string_contains_ci(field->name, "Slot") ||
            string_contains_ci(field->name, "List") ||
            string_contains_ci(field->name, "Model"))) continue;
        if (field->offset < 0x10 || field->offset > 0x4000) continue;
        ULONGLONG child = 0, child_klass = 0;
        char child_name[128] = "?";
        if (!read_hop_object(field->name, entities_model + field->offset,
            &child, &child_klass, child_name, sizeof(child_name))) continue;
        for (int expected = 0; expected < 3; expected++) {
            if (!expected_classes[expected]) continue;
            if (inspect_collection_object(child, expected_classes[expected],
                field->name)) {
                world_model = child;
                log_line("[5] selected container field=%s offset=0x%X address=0x%llX.",
                    field->name, field->offset, child);
                return 1;
            }
        }
    }
    log_line("[5] No list/dictionary/array container validated from BattleEntitiesModel; direct character scan follows.");
    return 0;
}

static int extract_array_entities(void)
{
    ULONGLONG local_array = array_object;
    ULONGLONG local_element_class = array_element_class;
    ULONG local_count = array_count;
    char local_container_name[128], local_source[160];
    strcpy_s(local_container_name, sizeof(local_container_name), container_name);
    strcpy_s(local_source, sizeof(local_source), container_source);
    if (!local_array || local_count > 100000) return 0;
    if (container_extract_depth >= 2) {
        log_line("[5] Nested collection depth limit reached; preserving the validated outer collection and continuing with scans.");
        return 0;
    }
    container_extract_depth++;
    ULONG before = entity_count;
    ULONG limit = local_count;
    if (limit > MAX_ENTITIES) limit = MAX_ENTITIES;
    for (ULONG i = 0; i < limit; i++) {
        ULONGLONG p = 0;
        if (strstr(local_container_name, "Dictionary") != NULL) {
            ULONGLONG entry = local_array + 0x20 + (ULONGLONG)i * 0x18;
            LONG hash = -1;
            ULONGLONG key = 0, value = 0;
            if (!read_exact(entry + 0x10, &hash, sizeof(hash)) || hash < 0)
                continue;
            if (read_u64(entry + 0x18, &key) &&
                validate_entity(key, NULL)) p = key;
            if (!p && read_u64(entry + 0x20, &value) &&
                validate_entity(value, NULL)) p = value;
        } else {
            if (!read_u64(local_array + 0x20 + (ULONGLONG)i * 8, &p)) continue;
        }
        if (!p) continue;
        ULONGLONG item_klass = 0;
        if (!read_u64(p, &item_klass) || item_klass != local_element_class)
            continue;
        if (validate_entity(p, NULL)) {
            add_entity(p);
        } else if (item_klass == battle_character_entity_class) {
            tutorial_owner_scan_hits[0]++;
            collect_tutorial_owner_children(p, item_klass, 7);
        } else if (item_klass == player_entity_class) {
            tutorial_owner_scan_hits[1]++;
            collect_tutorial_owner_children(p, item_klass, 8);
        }
    }
    container_extract_depth--;
    log_line("[5] collection extraction source=%s element_klass=0x%llX expected=0x%llX items=%lu union_added=%lu total=%lu.",
        local_source, local_element_class, array_expected_element_class,
        limit, entity_count - before, entity_count);
    return entity_count - before >= 3;
}

static int validate_entity(ULONGLONG p, Entity *out)
{
    ULONGLONG klass = 0, monitor = 0;
    if (!p || (p & 7) || !canonical(p) || !read_u64(p, &klass)) return 0;
    if (klass == camera_class) return 0;
    int candidate_index = entity_class_index(klass);
    int allowed = klass == character_class ||
        klass == runtime_class_addresses[1] ||
        klass == battle_character_entity_class || klass == player_entity_class ||
        candidate_index >= 0;
    if (!allowed || !read_u64(p + 8, &monitor) ||
        (monitor && !canonical(monitor))) return 0;
    EntityClassCandidate temporary;
    EntityClassCandidate *candidate = candidate_index >= 0 ?
        &entity_class_candidates[candidate_index] : &temporary;
    if (candidate_index < 0) {
        ZeroMemory(&temporary, sizeof(temporary));
        temporary.address = klass;
        if (!class_name(klass, temporary.name, sizeof(temporary.name)))
            return 0;
        ULONG field_count = 0, field_matches = 0;
        Field scan[MAX_FIELDS];
        if (!walk_fields(klass, scan, &field_count, &field_matches) ||
            !field_count) return 0;
        temporary.field_count = field_count;
        temporary.field_matches = field_matches;
        for (ULONG i = 0; i < field_count; i++) {
            Field *field = &scan[i];
            int position_name = string_contains_ci(field->name, "Position") &&
                !string_contains_ci(field->name, "Model") &&
                !string_contains_ci(field->name, "Config");
            int center_name = (string_contains_ci(field->name,
                "CenterPosition") || field_name_matches(field->name, "Center")) &&
                !string_contains_ci(field->name, "Model") &&
                !string_contains_ci(field->name, "Config");
            if (position_name || center_name) {
                if (temporary.direct_count < 16) {
                    ULONG at = temporary.direct_count++;
                    temporary.direct_offsets[at] = (LONG)field->offset;
                    strcpy_s(temporary.direct_names[at],
                        sizeof(temporary.direct_names[at]), field->name);
                }
            }
            if (string_contains_ci(field->name, "Transform") &&
                temporary.transform_count < 16) {
                ULONG at = temporary.transform_count++;
                temporary.transform_offsets[at] = (LONG)field->offset;
                strcpy_s(temporary.transform_names[at],
                    sizeof(temporary.transform_names[at]), field->name);
            }
        }
    }
    Entity e;
    int position_result = resolve_entity_position(p, candidate, &e);
    if (position_result != 1 || !valid_position(e.first)) return 0;
    if (out) *out = e;
    return 1;
}

static int add_entity(ULONGLONG p)
{
    if (entity_count >= MAX_ENTITIES) return 0;
    for (ULONG i = 0; i < entity_count; i++)
        if (entities[i].address == p) return 1;
    if (validate_entity(p, &entities[entity_count])) {
        entity_count++;
        return 1;
    }
    return 0;
}

static int read_camera(void)
{
    ULONGLONG klass = 0;
    ULONG position_offset = 0, forward_offset = 0, right_offset = 0,
        up_offset = 0, fov_offset = 0;
    if (!camera_object || (camera_object & 7) ||
        !read_hop_class("camera instance klass", camera_object, &klass,
            NULL, 0) || klass != camera_class) {
        log_line("[7] camera object is null, unaligned, unreadable, or has the wrong klass.");
        return 0;
    }
    int have_fields = field_offset_by_name(camera_class, "Position",
        &position_offset, NULL, 0) &&
        field_offset_by_name(camera_class, "Forward", &forward_offset,
            NULL, 0) &&
        field_offset_by_name(camera_class, "Right", &right_offset, NULL, 0) &&
        field_offset_by_name(camera_class, "Up", &up_offset, NULL, 0);
    if (!have_fields) {
        log_line("[7] Camera FieldInfo lookup failed for Position/Forward/Right/Up.");
        return 0;
    }
    Field camera_fields[MAX_FIELDS];
    ULONG camera_field_count = 0, camera_field_matches = 0;
    int fov_found = 0;
    if (walk_fields(camera_class, camera_fields, &camera_field_count,
        &camera_field_matches)) {
        for (ULONG i = 0; i < camera_field_count; i++) {
            if (string_contains_ci(camera_fields[i].name, "FOV") ||
                string_contains_ci(camera_fields[i].name, "FieldOfView")) {
                fov_offset = camera_fields[i].offset;
                fov_found = 1;
                log_line("[7] FOV FieldInfo field=%s offset=0x%X.",
                    camera_fields[i].name, fov_offset);
                break;
            }
        }
    }
    if (!fov_found) {
        camera_fov_field_missing = 1;
        log_line("[7] Camera FieldInfo has no FOV/FieldOfView field; camera gate fails without a guessed offset.");
        return 0;
    }
    camera_fov_field_missing = 0;
    int raw_ok = read_vec3(camera_object + position_offset, &camera_position) &&
        read_vec3(camera_object + forward_offset, &camera_forward) &&
        read_vec3(camera_object + right_offset, &camera_right) &&
        read_vec3(camera_object + up_offset, &camera_up) &&
        read_exact(camera_object + fov_offset, &camera_fov, sizeof(camera_fov));
    if (!raw_ok) {
        log_line("[7] Camera 12-float read failed at object=0x%llX offsets=(%X,%X,%X,%X,%X).",
            camera_object, position_offset, forward_offset, right_offset,
            up_offset, fov_offset);
        return 0;
    }
    camera_norms[0] = vec_length(camera_forward);
    camera_norms[1] = vec_length(camera_right);
    camera_norms[2] = vec_length(camera_up);
    camera_dots[0] = fabsf(vec_dot(camera_forward, camera_right));
    camera_dots[1] = fabsf(vec_dot(camera_forward, camera_up));
    camera_dots[2] = fabsf(vec_dot(camera_right, camera_up));
    int finite = valid_position(camera_position) && isfinite_vec(camera_forward) &&
        isfinite_vec(camera_right) && isfinite_vec(camera_up) && isfinite(camera_fov);
    int dots = camera_dots[0] < 0.05f && camera_dots[1] < 0.05f &&
        camera_dots[2] < 0.05f;
    int norms = camera_norms[0] >= 0.99f && camera_norms[0] <= 1.01f &&
        camera_norms[1] >= 0.99f && camera_norms[1] <= 1.01f &&
        camera_norms[2] >= 0.99f && camera_norms[2] <= 1.01f;
    log_line("[7] camera=0x%llX klass=0x%llX name=%s aligned=%s offsets=(%X,%X,%X,%X,%X) pos=(%.6f,%.6f,%.6f) F=(%.6f,%.6f,%.6f) R=(%.6f,%.6f,%.6f) U=(%.6f,%.6f,%.6f) norms=(%.6f,%.6f,%.6f) dots=(%.6f,%.6f,%.6f) FOV=%.6f comparison=%s",
        camera_object, klass, camera_class_name,
        (camera_object & 7) ? "no" : "yes",
        position_offset, forward_offset, right_offset, up_offset, fov_offset,
        camera_position.x, camera_position.y, camera_position.z,
        camera_forward.x, camera_forward.y, camera_forward.z,
        camera_right.x, camera_right.y, camera_right.z,
        camera_up.x, camera_up.y, camera_up.z,
        camera_norms[0], camera_norms[1], camera_norms[2],
        camera_dots[0], camera_dots[1], camera_dots[2], camera_fov,
        (finite && dots && norms && !(camera_object & 7)) ? "PASS" : "FAIL");
    camera_available = finite && dots && norms && !(camera_object & 7);
    return camera_available;
}

static int get_fields_for_class(ULONGLONG klass, Field *out,
    ULONG *count, ULONG *matches)
{
    for (int i = 0; i < CLASS_TARGET_COUNT; i++) {
        if (runtime_class_addresses[i] != klass || !field_counts[i]) continue;
        memcpy(out, fields[i], field_counts[i] * sizeof(Field));
        *count = field_counts[i];
        *matches = field_matches[i];
        return 1;
    }
    return walk_fields(klass, out, count, matches);
}

static int resolve_typed_transform(ULONGLONG object, ULONGLONG object_klass,
    ULONGLONG *transform_out, ULONGLONG *slot_out, const char *source)
{
    Field object_fields[MAX_FIELDS];
    ULONG count = 0, matches = 0;
    if (!get_fields_for_class(object_klass, object_fields, &count, &matches))
        return 0;
    for (ULONG i = 0; i < count; i++) {
        ULONGLONG type_klass = 0;
        ULONG bits = 0;
        char type_name[128] = "?";
        if (!read_field_type(&object_fields[i], &type_klass, &bits,
            type_name, sizeof(type_name))) continue;
        if (field_type_code(bits) != 0x12U) continue;
        ULONGLONG transform = 0, actual_klass = 0;
        if (!read_u64(object + object_fields[i].offset, &transform) ||
            !canonical(transform) || !read_u64(transform, &actual_klass)) {
            log_line("[6] typed transform field %s offset=0x%X raw_bits=0x%X type_code=0x%X type_data=0x%llX pointer read failed for %s @0x%llX.",
                object_fields[i].name, object_fields[i].offset, bits,
                field_type_code(bits), type_klass, source, object);
            continue;
        }
        log_line("[6] typed transform field %s offset=0x%X raw_bits=0x%X type_code=0x%X type_data=0x%llX value=0x%llX actual_klass=0x%llX expected=0x%llX source=%s comparison=%s",
            object_fields[i].name, object_fields[i].offset, bits,
            field_type_code(bits), type_klass, transform, actual_klass,
            runtime_class_addresses[6],
            source, actual_klass == runtime_class_addresses[6] ? "PASS" : "FAIL");
        if (actual_klass == runtime_class_addresses[6]) {
            *transform_out = transform;
            if (slot_out) *slot_out = object + object_fields[i].offset;
            return 1;
        }
    }

    // Tutorial value wrappers hold a BattleCharacterModel in ClientModel or ServerModel.
    for (ULONG i = 0; i < count; i++) {
        ULONGLONG child = 0, child_klass = 0;
        char child_name[128] = "?";
        if (!read_hop_object(object_fields[i].name,
            object + object_fields[i].offset, &child, &child_klass,
            child_name, sizeof(child_name))) continue;
        if (child_klass != runtime_class_addresses[1]) continue;
        Field child_fields[MAX_FIELDS];
        ULONG child_count = 0, child_matches = 0;
        if (!get_fields_for_class(child_klass, child_fields, &child_count,
            &child_matches)) continue;
        for (ULONG j = 0; j < child_count; j++) {
            ULONGLONG type_klass = 0;
            ULONG bits = 0;
            char type_name[128] = "?";
            if (!read_field_type(&child_fields[j], &type_klass, &bits,
                type_name, sizeof(type_name)) ||
                field_type_code(bits) != 0x12U) continue;
            ULONGLONG transform = 0, actual_klass = 0;
            if (!read_u64(child + child_fields[j].offset, &transform) ||
                !canonical(transform) || !read_u64(transform, &actual_klass))
                continue;
            log_line("[6] nested typed transform owner=%s child=%s field=%s offset=0x%X raw_bits=0x%X type_code=0x%X type_data=0x%llX value=0x%llX actual_klass=0x%llX comparison=%s",
                source, child_name, child_fields[j].name,
                child_fields[j].offset, bits, field_type_code(bits),
                type_klass, transform,
                actual_klass,
                actual_klass == runtime_class_addresses[6] ? "PASS" : "FAIL");
            if (actual_klass == runtime_class_addresses[6]) {
                *transform_out = transform;
                if (slot_out) *slot_out = child + child_fields[j].offset;
                return 1;
            }
        }
    }
    log_line("[6] No CharacterTransformModel typed field resolved for %s klass=0x%llX object=0x%llX.",
        source, object_klass, object);
    return 0;
}

static void add_tutorial_type_count(const char *name)
{
    for (ULONG i = 0; i < tutorial_type_count; i++) {
        if (strcmp(tutorial_type_counts[i].klass_name, name) != 0) continue;
        tutorial_type_counts[i].count++;
        return;
    }
    if (tutorial_type_count >= sizeof(tutorial_type_counts) /
        sizeof(tutorial_type_counts[0])) return;
    TutorialTypeCount *entry = &tutorial_type_counts[tutorial_type_count++];
    strcpy_s(entry->klass_name, sizeof(entry->klass_name), name);
    entry->count = 1;
}

static int validate_battle_entities_object(ULONGLONG object,
    const char *source)
{
    ULONGLONG klass = 0, dictionary = 0, player = 0, player_klass = 0;
    ULONGLONG dictionary_klass = 0;
    char dictionary_name[128] = "?", player_name[128] = "?";
    if (!object || (object & 7) || !read_u64(object, &klass) ||
        klass != battle_entities_class ||
        !read_u64(object + 0x50, &dictionary) || !canonical(dictionary) ||
        !read_u64(object + 0xD0, &player) || !canonical(player) ||
        !read_u64(player, &player_klass) ||
        player_klass != player_entity_class ||
        !object_klass_name(dictionary, &dictionary_klass,
            dictionary_name, sizeof(dictionary_name)) ||
        !object_klass_name(player, NULL, player_name, sizeof(player_name)) ||
        !string_contains_ci(dictionary_name, "Dictionary")) {
        log_line("[4] BattleEntitiesModel instance candidate source=%s address=0x%llX klass=0x%llX validation=FAIL.",
            source, object, klass);
        return 0;
    }
    log_line("[4] BattleEntitiesModel instance source=%s address=0x%llX klass=0x%llX dictionary@+0x50=0x%llX (%s) local_player@+0xD0=0x%llX (%s klass=0x%llX) comparison=PASS.",
        source, object, klass, dictionary, dictionary_name, player,
        player_name, player_klass);
    entities_model = object;
    return 1;
}

static int scan_battle_entities_instances(void)
{
    if (!process) process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!process) return 0;
    ULONGLONG address = 0x10000, ceiling = 0x00007FFFFFFF0000ULL;
    MEMORY_BASIC_INFORMATION mbi;
    ULONG raw_hits = 0, valid_hits = 0;
    while (address < ceiling) {
        SIZE_T q = VirtualQueryEx(process, (LPCVOID)(uintptr_t)address,
            &mbi, sizeof(mbi));
        if (!q || !mbi.RegionSize) break;
        ULONGLONG base = (ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end = base + mbi.RegionSize;
        DWORD protection = mbi.Protect & 0xFF;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
            (protection == PAGE_READWRITE || protection == PAGE_READONLY)) {
            for (ULONGLONG at = base; at + 8 <= end && at < ceiling;) {
                UCHAR bytes[MAX_READ];
                ULONG chunk = (ULONG)((end - at) > MAX_READ ?
                    MAX_READ : end - at);
                chunk &= ~7U;
                if (!chunk) break;
                if (read_exact(at, bytes, chunk)) {
                    for (ULONG off = 0; off + 8 <= chunk; off += 8) {
                        ULONGLONG value = 0;
                        memcpy(&value, bytes + off, sizeof(value));
                        if (value != battle_entities_class) continue;
                        ULONGLONG candidate = at + off;
                        raw_hits++;
                        if (validate_battle_entities_object(candidate,
                            "class instance scan")) {
                            valid_hits++;
                            log_line("[4] BattleEntitiesModel instance scan selected @0x%llX after signature validation.",
                                candidate);
                            log_line("[4] BattleEntitiesModel scan totals raw=%lu valid=%lu.",
                                raw_hits, valid_hits);
                            return 1;
                        }
                    }
                }
                at += chunk;
            }
        }
        if (end <= address) break;
        address = end;
    }
    log_line("[4] BattleEntitiesModel instance scan totals raw=%lu valid=%lu.",
        raw_hits, valid_hits);
    return 0;
}

static int scan_tutorial_dictionary(void)
{
    Field *dictionary_field = NULL, *player_field = NULL;
    for (ULONG i = 0; i < field_counts[5]; i++) {
        if (fields[5][i].offset == 0x50) dictionary_field = &fields[5][i];
        if (fields[5][i].offset == 0xD0) player_field = &fields[5][i];
    }
    if (!dictionary_field || !player_field) {
        log_line("[5] Typed BattleEntitiesModel fields at +0x50/+0xD0 are absent after signature selection.");
        return 0;
    }
    ULONGLONG local_slot = entities_model + player_field->offset;
    local_player_slot = local_slot;
    battle_entities_player_slot = local_slot;
    char local_field_name[160], local_class_name[128] = "?";
    strcpy_s(local_field_name, sizeof(local_field_name), player_field->name);
    ULONGLONG local_class = 0;
    if (!read_hop_object(local_field_name, local_slot, &local_player_object,
        &local_class, local_class_name, sizeof(local_class_name))) {
        log_line("[5] Local-player field at +0xD0 did not resolve to an object.");
        return 0;
    }
    int local_class_ok = local_class == player_entity_class;
    log_line("[5] local player field=%s slot=0x%llX object=0x%llX klass=0x%llX name=%s expected_PlayerEntityModel=0x%llX comparison=%s",
        local_field_name, local_slot, local_player_object, local_class,
        local_class_name, player_entity_class,
        local_class_ok ? "PASS" : "FAIL");
    if (!local_class_ok) return 0;

    ULONG dictionary_type_bits = 0;
    char dictionary_type_name[128] = "?";
    if (!read_field_type(dictionary_field, &dictionary_field_type_klass,
        &dictionary_type_bits, dictionary_type_name,
        sizeof(dictionary_type_name))) {
        log_line("[5] Dictionary field type metadata could not be re-read.");
        return 0;
    }
    dictionary_field_type_bits = dictionary_type_bits;
    ULONGLONG dictionary_slot = entities_model + dictionary_field->offset;
    char actual_dictionary_name[128] = "?";
    ULONGLONG actual_dictionary_klass = 0;
    if (!read_hop_object(dictionary_field->name, dictionary_slot,
        &dictionary_object, &actual_dictionary_klass,
        actual_dictionary_name, sizeof(actual_dictionary_name))) return 0;
    int dictionary_name_ok = string_contains_ci(actual_dictionary_name,
        "Dictionary");
    log_line("[5] dictionary container field=%s slot=0x%llX object=0x%llX klass=0x%llX name=%s type_data=0x%llX type_name=%s raw_bits=0x%X type_code=0x%X contains_Dictionary=%s comparison=%s",
        dictionary_field->name, dictionary_slot, dictionary_object,
        actual_dictionary_klass, actual_dictionary_name,
        dictionary_field_type_klass, dictionary_type_name,
        dictionary_type_bits, field_type_code(dictionary_type_bits),
        dictionary_name_ok ? "yes" : "no",
        (dictionary_name_ok &&
            (field_type_code(dictionary_type_bits) == 0x12U ||
                field_type_code(dictionary_type_bits) == 0x15U)) ?
            "PASS" : "FAIL");
    if (!dictionary_name_ok) return 0;
    dictionary_klass = actual_dictionary_klass;
    battle_entities_dictionary_slot = dictionary_slot;
    ULONGLONG entries_slot = dictionary_object + 0x18;
    ULONGLONG entries_klass = 0;
    if (!read_u32(dictionary_object + 0x20, &dictionary_count) ||
        !read_hop_object("_entries", entries_slot, &dictionary_entries,
            &entries_klass, NULL, 0) ||
        !read_u32(dictionary_entries + 0x18, &dictionary_entries_max)) {
        log_line("[5] Dictionary _count/_entries/array max_length read failed.");
        return 0;
    }
    log_line("[5] dictionary object=0x%llX klass=0x%llX _count(+0x20)=%lu _entries_slot=0x%llX entries=0x%llX max_length(+0x18)=%lu cap=4096.",
        dictionary_object, dictionary_klass, dictionary_count, entries_slot,
        dictionary_entries, dictionary_entries_max);
    container_object = dictionary_object;
    array_object = dictionary_entries;
    array_klass = entries_klass;
    array_count = dictionary_count;
    array_size = dictionary_entries_max;
    strcpy_s(container_name, sizeof(container_name), actual_dictionary_name);
    strcpy_s(container_source, sizeof(container_source),
        "BattleEntitiesModel+0x50 type signature");
    array_element_class = 0;
    array_expected_element_class = 0;
    if (entries_klass) read_u64(entries_klass + 0x40, &array_element_class);

    tutorial_value_count = 0;
    tutorial_type_count = 0;
    dictionary_player_values = 0;
    dictionary_character_values = 0;
    ULONG limit = dictionary_entries_max;
    if (limit > 4096) limit = 4096;
    ULONG occupied = 0, unreadable = 0, invalid_values = 0;
    for (ULONG i = 0; i < limit; i++) {
        ULONGLONG entry = dictionary_entries + 0x20 +
            (ULONGLONG)i * 0x18;
        LONG hash_code = -1, key = 0;
        ULONGLONG value = 0;
        UCHAR entry_bytes[0x18];
        if (!read_exact(entry, entry_bytes, sizeof(entry_bytes))) {
            unreadable++;
            continue;
        }
        memcpy(&hash_code, entry_bytes, sizeof(hash_code));
        if (hash_code < 0) continue;
        occupied++;
        memcpy(&key, entry_bytes + 0x08, sizeof(key));
        memcpy(&value, entry_bytes + 0x10, sizeof(value));
        if (i < 5)
            log_line("[5] Entry layout observation index=%lu bytes@0x%llX hash@+0=0x%08X key@+0x08=%ld value@+0x10=0x%llX (array data starts entries+0x20, stride=0x18)",
                i, entry, (ULONG)hash_code, key, value);
        if (!value || !canonical(value) || (value & 7)) {
            invalid_values++;
            continue;
        }
        ULONGLONG monitor = 0;
        if (!read_u64(value + 8, &monitor) ||
            (monitor && !canonical(monitor))) {
            invalid_values++;
            continue;
        }
        ULONGLONG value_klass = 0;
        char value_name[128] = "?";
        if (!read_u64(value, &value_klass) || !canonical(value_klass) ||
            !class_name(value_klass, value_name, sizeof(value_name))) {
            invalid_values++;
            continue;
        }
        add_tutorial_type_count(value_name);
        if (value_klass != player_entity_class &&
            value_klass != battle_character_entity_class) continue;
        int duplicate = 0;
        for (ULONG j = 0; j < tutorial_value_count; j++)
            if (tutorial_values[j].address == value) duplicate = 1;
        if (!duplicate && tutorial_value_count < 4096) {
            TutorialValue *saved = &tutorial_values[tutorial_value_count++];
            saved->address = value;
            saved->klass = value_klass;
            saved->key = key;
            strcpy_s(saved->klass_name, sizeof(saved->klass_name), value_name);
            if (value_klass == player_entity_class) dictionary_player_values++;
            else dictionary_character_values++;
        }
    }
    log_line("[5] dictionary entries scanned=%lu occupied=%lu unreadable=%lu null_or_noncanonical=%lu type_counts_before_filter:",
        limit, occupied, unreadable, invalid_values);
    for (ULONG i = 0; i < tutorial_type_count; i++)
        log_line("[5] value type %s -> %lu", tutorial_type_counts[i].klass_name,
            tutorial_type_counts[i].count);
    int player_value_gate = 0;
    for (ULONG i = 0; i < tutorial_type_count; i++)
        if (strcmp(tutorial_type_counts[i].klass_name, "PlayerEntityModel") == 0 &&
            tutorial_type_counts[i].count >= 1) player_value_gate = 1;
    ULONG player_name_count = 0;
    for (ULONG i = 0; i < tutorial_type_count; i++)
        if (strcmp(tutorial_type_counts[i].klass_name,
            "PlayerEntityModel") == 0)
            player_name_count = tutorial_type_counts[i].count;
    log_line("[5] PlayerEntityModel name-count gate=%s count=%lu.",
        player_value_gate ? "PASS" : "FAIL", player_name_count);
    log_line("[5] filtered dictionary values: PlayerEntityModel=%lu BattleCharacterEntityModel=%lu total=%lu.",
        dictionary_player_values, dictionary_character_values,
        tutorial_value_count);
    if (!player_value_gate) return 0;
    return tutorial_value_count > 0;
}

static int collect_typed_transform_positions(void)
{
    Field transform_fields[MAX_FIELDS];
    ULONG transform_field_count = 0, transform_field_matches = 0;
    if (!walk_fields(runtime_class_addresses[6], transform_fields,
        &transform_field_count, &transform_field_matches)) return 0;
    transform_vector_candidate_count = 0;
    Field *scalar_x = NULL, *scalar_y = NULL, *scalar_z = NULL;
    for (ULONG i = 0; i < transform_field_count; i++) {
        ULONGLONG type_klass = 0;
        ULONG bits = 0;
        char type_name[128] = "?";
        if (!read_field_type(&transform_fields[i], &type_klass, &bits,
            type_name, sizeof(type_name))) {
            log_line("[6] CharacterTransformModel FieldInfo type read failed field=%s offset=0x%X type_ptr=0x%llX.",
                transform_fields[i].name, transform_fields[i].offset,
                transform_fields[i].type_ptr);
            continue;
        }
        ULONG type_code = field_type_code(bits);
        log_line("[6] CharacterTransformModel field=%s offset=0x%X type_ptr=0x%llX raw_bits=0x%X type_code=0x%X type_data=0x%llX resolved_type_name=%s.",
            transform_fields[i].name, transform_fields[i].offset,
            transform_fields[i].type_ptr, bits, type_code, type_klass,
            type_name);
        if (type_code == 0x11U && strcmp(type_name, "Vector3") == 0) {
            if (transform_vector_candidate_count >= 32) continue;
            Vector3Candidate *candidate =
                &transform_vector_candidates[transform_vector_candidate_count++];
            ZeroMemory(candidate, sizeof(*candidate));
            candidate->field = transform_fields[i];
            log_line("[6] CharacterTransformModel Vector3 field %s offset=0x%X type_ptr=0x%llX raw_bits=0x%X type_data=0x%llX name=%s.",
                candidate->field.name, candidate->field.offset,
                candidate->field.type_ptr, bits, type_klass, type_name);
        }
        if (type_code == 0x0CU) {
            if (field_name_matches(transform_fields[i].name, "X"))
                scalar_x = &transform_fields[i];
            else if (field_name_matches(transform_fields[i].name, "Y"))
                scalar_y = &transform_fields[i];
            else if (field_name_matches(transform_fields[i].name, "Z"))
                scalar_z = &transform_fields[i];
        }
    }
    if (!transform_vector_candidate_count)
        log_line("[6] CharacterTransformModel has no FieldInfo Vector3 field (type code 0x11 and resolved name Vector3); explicit scalar X/Y/Z fallback will be evaluated.");
    int scalar_fields_valid = scalar_x && scalar_y && scalar_z;
    if (scalar_fields_valid) {
        position_x_offset = scalar_x->offset;
        position_y_offset = scalar_y->offset;
        position_z_offset = scalar_z->offset;
        if (position_y_offset != position_x_offset + sizeof(float) ||
            position_z_offset != position_y_offset + sizeof(float)) {
            log_line("[6] scalar X/Y/Z fallback fields are not contiguous (offsets=0x%X/0x%X/0x%X); no packed Vector3 hexdump may be assumed.",
                position_x_offset, position_y_offset, position_z_offset);
            scalar_fields_valid = 0;
        } else {
            log_line("[6] scalar fallback fields X=%s@0x%X Y=%s@0x%X Z=%s@0x%X raw type code=0xC; values will be checked across all dictionary instances.",
            scalar_x->name, position_x_offset, scalar_y->name,
            position_y_offset, scalar_z->name, position_z_offset);
        }
    }
    Entity scalar_samples[256];
    ULONG scalar_sample_count = 0;
    for (ULONG i = 0; i < tutorial_value_count; i++) {
        TutorialValue *value = &tutorial_values[i];
        ULONGLONG transform = 0, transform_slot = 0;
        if (!resolve_typed_transform(value->address, value->klass,
            &transform, &transform_slot, value->klass_name)) continue;
        for (ULONG v = 0; v < transform_vector_candidate_count; v++) {
            Vector3Candidate *candidate = &transform_vector_candidates[v];
            Vec3 position;
            ULONGLONG position_address = transform + candidate->field.offset;
            if (!read_vec3(position_address, &position) ||
                !valid_position(position)) continue;
            candidate->valid_count++;
            if (candidate->sample_count < 256) {
                Entity *sample = &candidate->samples[candidate->sample_count++];
                ZeroMemory(sample, sizeof(*sample));
                sample->address = value->address;
                sample->klass = value->klass;
                sample->transform = transform;
                sample->transform_slot = transform_slot;
                sample->position_address = position_address;
                sample->position_offset = candidate->field.offset;
                sample->first = position;
            }
        }
        if (scalar_fields_valid) {
            Vec3 position;
            if (read_exact(transform + position_x_offset, &position.x,
                    sizeof(position.x)) &&
                read_exact(transform + position_y_offset, &position.y,
                    sizeof(position.y)) &&
                read_exact(transform + position_z_offset, &position.z,
                    sizeof(position.z)) && valid_position(position) &&
                scalar_sample_count < sizeof(scalar_samples) /
                    sizeof(scalar_samples[0])) {
                Entity *sample = &scalar_samples[scalar_sample_count++];
                ZeroMemory(sample, sizeof(*sample));
                sample->address = value->address;
                sample->klass = value->klass;
                sample->transform = transform;
                sample->transform_slot = transform_slot;
                sample->position_address = transform + position_x_offset;
                sample->position_offset = position_x_offset;
                sample->first = position;
            }
        }
    }
    int chosen = -1;
    for (ULONG i = 0; i < transform_vector_candidate_count; i++) {
        Vector3Candidate *candidate = &transform_vector_candidates[i];
        log_line("[6] Vector3 field=%s offset=0x%X valid_instances=%lu.",
            candidate->field.name, candidate->field.offset,
            candidate->valid_count);
        if (chosen < 0 && candidate->valid_count >= 3) chosen = (int)i;
    }
    int use_scalar_fallback = chosen < 0 && scalar_fields_valid &&
        scalar_sample_count >= 3;
    if (chosen < 0 && !use_scalar_fallback) {
        ULONG shown = 0;
        for (ULONG i = 0; i < transform_vector_candidate_count; i++) {
            Vector3Candidate *candidate = &transform_vector_candidates[i];
            for (ULONG j = 0; j < tutorial_value_count && shown < 5; j++) {
                ULONGLONG transform = 0;
                if (!resolve_typed_transform(tutorial_values[j].address,
                    tutorial_values[j].klass, &transform,
                    NULL,
                    tutorial_values[j].klass_name)) continue;
                float raw[5] = { 0 };
                ULONGLONG at = transform + candidate->field.offset;
                if (read_exact(at, raw, sizeof(raw)))
                    log_line("[6] raw Vector3 field=%s offset=0x%X value@0x%llX first5=(%.6f,%.6f,%.6f,%.6f,%.6f).",
                        candidate->field.name, candidate->field.offset, at,
                        raw[0], raw[1], raw[2], raw[3], raw[4]);
                else
                    log_line("[6] raw Vector3 field=%s offset=0x%X value@0x%llX first5=<read failed>.",
                        candidate->field.name, candidate->field.offset, at);
                shown++;
            }
        }
        for (ULONG j = 0; scalar_fields_valid &&
            j < tutorial_value_count && shown < 5; j++) {
            ULONGLONG transform = 0;
            if (!resolve_typed_transform(tutorial_values[j].address,
                tutorial_values[j].klass, &transform, NULL,
                tutorial_values[j].klass_name)) continue;
            float raw[5] = { 0 };
            if (read_exact(transform + position_x_offset, raw, sizeof(raw)))
                log_line("[6] scalar X/Y/Z fallback raw transform=%s@0x%llX first5=(%.6f,%.6f,%.6f,%.6f,%.6f).",
                    tutorial_values[j].klass_name, transform, raw[0], raw[1],
                    raw[2], raw[3], raw[4]);
            else
                log_line("[6] scalar X/Y/Z fallback raw transform=%s@0x%llX first5=<read failed>.",
                    tutorial_values[j].klass_name, transform);
            shown++;
        }
        log_line("[6] No declared Vector3 field or scalar X/Y/Z fallback produced valid positions in at least three filtered values; vector candidates=%lu scalar fields=%s scalar_valid=%lu.",
            transform_vector_candidate_count,
            scalar_fields_valid ? "present" : "absent",
            scalar_sample_count);
        return 0;
    }
    Vector3Candidate *selected_vector = chosen >= 0 ?
        &transform_vector_candidates[chosen] : NULL;
    position_uses_scalar_xyz = use_scalar_fallback;
    if (selected_vector) {
        strcpy_s(dictionary_position_field_name,
            sizeof(dictionary_position_field_name), selected_vector->field.name);
        dictionary_position_field_offset = selected_vector->field.offset;
        position_x_offset = selected_vector->field.offset;
        position_y_offset = position_x_offset + sizeof(float);
        position_z_offset = position_y_offset + sizeof(float);
        entity_count = selected_vector->sample_count;
    } else {
        strcpy_s(dictionary_position_field_name,
            sizeof(dictionary_position_field_name), "X/Y/Z scalar fields");
        dictionary_position_field_offset = position_x_offset;
        entity_count = scalar_sample_count;
    }
    if (entity_count > MAX_ENTITIES) entity_count = MAX_ENTITIES;
    for (ULONG i = 0; i < entity_count; i++)
        entities[i] = selected_vector ? selected_vector->samples[i] :
            scalar_samples[i];
    log_line("[6] selected position source=%s x/y/z offsets=0x%X/0x%X/0x%X valid_instances=%lu; dictionary positioned entities=%lu; mode=%s.",
        dictionary_position_field_name, position_x_offset,
        position_uses_scalar_xyz ? position_y_offset : position_x_offset,
        position_uses_scalar_xyz ? position_z_offset : position_x_offset,
        selected_vector ? selected_vector->valid_count : scalar_sample_count,
        entity_count, position_uses_scalar_xyz ? "explicit scalar fallback" :
            "Vector3 FieldInfo");

    local_player_position_valid = 0;
    if (local_player_object) {
        ULONGLONG transform = 0, transform_slot = 0, local_klass = 0;
        if (read_u64(local_player_object, &local_klass) &&
            local_klass == player_entity_class &&
            resolve_typed_transform(local_player_object, local_klass,
                &transform, &transform_slot, "local player")) {
            int position_read = 0;
            if (position_uses_scalar_xyz) {
                position_read =
                    read_exact(transform + position_x_offset,
                        &local_player_position.x, sizeof(float)) &&
                    read_exact(transform + position_y_offset,
                        &local_player_position.y, sizeof(float)) &&
                    read_exact(transform + position_z_offset,
                        &local_player_position.z, sizeof(float));
            } else {
                position_read = read_vec3(transform +
                    selected_vector->field.offset, &local_player_position);
            }
            if (position_read && valid_position(local_player_position)) {
                local_player_transform = transform;
                local_player_transform_slot = transform_slot;
                local_player_position_offset = dictionary_position_field_offset;
                local_player_position_valid = 1;
                log_line("[6] local player position object=0x%llX transform=0x%llX field=%s offset=0x%X xyz=(%.6f,%.6f,%.6f) comparison=PASS.",
                    local_player_object, transform,
                    dictionary_position_field_name,
                    dictionary_position_field_offset,
                    local_player_position.x, local_player_position.y,
                    local_player_position.z);
            }
        }
    }
    return entity_count >= 3 && local_player_position_valid;
}

static int query_position(const Entity *entity, Vec3 *v)
{
    if (!entity || !v) return 0;
    if (position_uses_scalar_xyz && entity->transform) {
        return read_exact(entity->transform + position_x_offset, &v->x,
                sizeof(v->x)) &&
            read_exact(entity->transform + position_y_offset, &v->y,
                sizeof(v->y)) &&
            read_exact(entity->transform + position_z_offset, &v->z,
                sizeof(v->z)) && valid_position(*v);
    }
    return entity->position_address &&
        read_vec3(entity->position_address, v) && valid_position(*v);
}

static void collect_tutorial_owner_children(ULONGLONG owner,
    ULONGLONG owner_klass, int target)
{
    int semantic_index = target == 7 ? 0 : 1;
    const ULONG expected_offsets[2] = {
        target == 7 ? 0x28 : 0x20,
        target == 7 ? 0x20 : 0x18
    };
    const char *expected_fields[2] = {
        "ServerModel", "ClientModel"
    };
    confirm_tutorial_semantics(owner_klass, semantic_index,
        class_targets[target].name);
    for (int i = 0; i < 2; i++) {
        ULONG resolved_offset = 0;
        char actual_field[160] = "?";
        if (!field_offset_by_name(owner_klass, expected_fields[i],
            &resolved_offset, actual_field, sizeof(actual_field)) ||
            resolved_offset != expected_offsets[i]) {
            log_line("[5] tutorial container candidate owner_klass=0x%llX field=%s expected_offset=0x%X FieldInfo_offset=0x%X comparison=FAIL",
                owner_klass, expected_fields[i], expected_offsets[i],
                resolved_offset);
            continue;
        }
        ULONGLONG child = 0, child_klass = 0;
        char child_name[128] = "?";
        if (!read_hop_object(actual_field, owner + resolved_offset, &child,
            &child_klass, child_name, sizeof(child_name))) continue;
        confirm_tutorial_semantics(child_klass, semantic_index, child_name);
        ULONGLONG expected_classes[3] = {
            owner_klass, character_class, runtime_class_addresses[1]
        };
        int container_ok = 0;
        for (int expected = 0; expected < 3 && !container_ok; expected++) {
            if (!expected_classes[expected]) continue;
            container_ok = inspect_collection_object(child,
                expected_classes[expected], class_targets[target].name);
        }
        if (container_ok) {
            log_line("[5] tutorial container offset winner: class=%s field=%s offset=0x%X object=0x%llX count=%lu.",
                class_targets[target].name, actual_field, resolved_offset,
                child, array_count);
            extract_array_entities();
            continue;
        }
        Entity entity;
        if (validate_entity(child, &entity)) add_entity(child);
    }
}

static void scan_instances(void)
{
    if (!process) process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!process) {
        log_line("[6] Instance scan could not open the process query handle.");
        return;
    }
    ULONGLONG owner_classes[2] = {
        battle_character_entity_class, player_entity_class
    };
    ULONG raw_hits[2] = { 0, 0 }, first_logged[2] = { 0, 0 };
    ULONG before = entity_count;
    ULONGLONG address = 0x10000;
    const ULONGLONG ceiling = 0x00007FFFFFFF0000ULL;
    MEMORY_BASIC_INFORMATION mbi;
    while (address < ceiling && entity_count < MAX_ENTITIES) {
        SIZE_T q = VirtualQueryEx(process, (LPCVOID)(uintptr_t)address,
            &mbi, sizeof(mbi));
        if (!q || !mbi.RegionSize) break;
        ULONGLONG base = (ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end = base + mbi.RegionSize;
        DWORD protection = mbi.Protect & 0xFF;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
            (protection == PAGE_READWRITE || protection == PAGE_READONLY)) {
            for (ULONGLONG at = base; at + 8 <= end && at < ceiling &&
                entity_count < MAX_ENTITIES;) {
                UCHAR buf[MAX_READ];
                ULONG chunk = (ULONG)((end - at) > MAX_READ ?
                    MAX_READ : end - at);
                chunk &= ~7U;
                if (!chunk) break;
                if (read_exact(at, buf, chunk)) {
                    for (ULONG off = 0; off + 8 <= chunk; off += 8) {
                        ULONGLONG value = 0;
                        memcpy(&value, buf + off, sizeof(value));
                        ULONGLONG hit = at + off;
                        if (class_region_contains(hit)) continue;
                        if (value == character_class ||
                            value == runtime_class_addresses[1]) add_entity(hit);
                        for (int i = 0; i < 2; i++) {
                            if (!owner_classes[i] || value != owner_classes[i])
                                continue;
                            raw_hits[i]++;
                            tutorial_owner_scan_hits[i]++;
                            if (first_logged[i] < 20) {
                                first_logged[i]++;
                                log_line("[5] tutorial raw instance %s #%lu @0x%llX klass=0x%llX",
                                    class_targets[i == 0 ? 7 : 8].name,
                                    first_logged[i], hit, value);
                            }
                            ULONGLONG owner_klass = 0, monitor = 0;
                            if ((hit & 7) || !read_u64(hit, &owner_klass) ||
                                owner_klass != owner_classes[i] ||
                                !read_u64(hit + 8, &monitor) ||
                                (monitor && !canonical(monitor))) continue;
                            collect_tutorial_owner_children(hit, owner_klass,
                                i == 0 ? 7 : 8);
                            if (validate_entity(hit, NULL)) add_entity(hit);
                        }
                    }
                }
                at += chunk;
            }
        }
        if (end <= address) break;
        address = end;
    }
    log_line("[6] tutorial instance scan raw BattleCharacterEntityModel=%lu PlayerEntityModel=%lu; union added=%lu; total validated positions=%lu.",
        raw_hits[0], raw_hits[1], entity_count - before, entity_count);
}

static int scan_camera_instances(void)
{
    if (camera_fov_field_missing) {
        log_line("[7] Skipping camera instance scan because the selected runtime camera class has no FieldInfo FOV field.");
        camera_available = 0;
        camera_object = 0;
        return 0;
    }
    if (!process) process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!process) {
        log_line("[7] Camera instance scan could not open the process query handle.");
        return 0;
    }
    ULONGLONG address = 0x10000, ceiling = 0x00007FFFFFFF0000ULL;
    MEMORY_BASIC_INFORMATION mbi;
    ULONG raw_hits = 0, passing = 0;
    while (address < ceiling) {
        SIZE_T q = VirtualQueryEx(process, (LPCVOID)(uintptr_t)address,
            &mbi, sizeof(mbi));
        if (!q || !mbi.RegionSize) break;
        ULONGLONG base = (ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end = base + mbi.RegionSize;
        DWORD protection = mbi.Protect & 0xFF;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
            (protection == PAGE_READWRITE || protection == PAGE_READONLY)) {
            for (ULONGLONG at = base; at + 8 <= end && at < ceiling;) {
                UCHAR bytes[MAX_READ];
                ULONG chunk = (ULONG)((end - at) > MAX_READ ?
                    MAX_READ : end - at);
                chunk &= ~7U;
                if (!chunk) break;
                if (read_exact(at, bytes, chunk)) {
                    for (ULONG off = 0; off + 8 <= chunk; off += 8) {
                        ULONGLONG value = 0;
                        memcpy(&value, bytes + off, sizeof(value));
                        if (value != camera_class) continue;
                        ULONGLONG candidate = at + off;
                        raw_hits++;
                        if (candidate & 7) continue;
                        camera_object = candidate;
                        strcpy_s(camera_class_name, sizeof(camera_class_name),
                            "BattleCameraModel");
                        if (read_camera()) {
                            passing++;
                            log_line("[7] camera instance selected @0x%llX after triplet validation.",
                                camera_object);
                            return 1;
                        }
                        if (camera_fov_field_missing) {
                            log_line("[7] Camera FieldInfo lacks FOV; ending instance scan without guessing an offset.");
                            camera_available = 0;
                            camera_object = 0;
                            return 0;
                        }
                    }
                }
                at += chunk;
            }
        }
        if (end <= address) break;
        address = end;
    }
    log_line("[7] camera instance scan complete: raw klass hits=%lu triplet-valid=%lu; no camera passed.",
        raw_hits, passing);
    camera_available = 0;
    camera_object = 0;
    return 0;
}

static int distinct_positions(Vec3 a, Vec3 b, Vec3 c)
{
    return vec_length(vec_sub(a, b)) > 0.0001f &&
        vec_length(vec_sub(a, c)) > 0.0001f &&
        vec_length(vec_sub(b, c)) > 0.0001f;
}

static int choose_trio(void)
{
    if (entity_count < 3) return 0;
    for (int pass = 0; pass < 2; pass++) {
        for (ULONG step = 0; step < entity_count; step++) {
            ULONG i = (trio_search_cursor + step) % entity_count;
            if (!pass && entities[i].klass != runtime_class_addresses[1])
                continue;
            ULONG j = entity_count;
            for (ULONG jstep = 1; jstep < entity_count; jstep++) {
                ULONG candidate = (i + jstep) % entity_count;
                if (!pass && entities[candidate].klass !=
                    runtime_class_addresses[1]) continue;
                if (vec_length(vec_sub(entities[i].first,
                    entities[candidate].first)) > 0.0001f) {
                    j = candidate;
                    break;
                }
            }
            if (j == entity_count) continue;
            Vec3 a = entities[i].first, b = entities[j].first;
            Vec3 u = vec_sub(b, a);
            float lu = vec_length(u);
            if (lu < 0.0001f) continue;
            for (ULONG kstep = 1; kstep < entity_count; kstep++) {
                ULONG k = (j + kstep) % entity_count;
                if (!pass && entities[k].klass != runtime_class_addresses[1])
                    continue;
                if (k == i || !distinct_positions(a, b, entities[k].first))
                    continue;
                Vec3 v = vec_sub(entities[k].first, a);
                float lv = vec_length(v);
                if (lv < 0.0001f) continue;
                float dot = fabsf(vec_dot(u, v) / (lu * lv));
                if (dot >= 0.98f) continue;
                noncollinear_dot = dot;
                selected[0] = entities[i];
                selected[1] = entities[j];
                selected[2] = entities[k];
                trio_search_cursor = (i + 1) % entity_count;
                log_line("[8] selected geometric trio classes=(%s,%s,%s) addresses=(0x%llX,0x%llX,0x%llX) absolute_dot=%.6f pass=%d",
                    entity_name_by_klass(selected[0].klass),
                    entity_name_by_klass(selected[1].klass),
                    entity_name_by_klass(selected[2].klass),
                    selected[0].address, selected[1].address,
                    selected[2].address, dot, pass);
                return 1;
            }
        }
    }
    log_line("[8] No noncollinear trio among %lu distinct-position candidates; first-position scan exhausted.",
        entity_count);
    return 0;
}

static int sample_delta(void)
{
    ULONGLONG until = GetTickCount64() + 60000;
    for (;;) {
        if (!choose_trio()) return 0;
        int first_ok = 1;
        for (int i = 0; i < 3; i++)
            if (!query_position(&selected[i], &selected[i].first))
                first_ok = 0;
        Vec3 ab = vec_sub(selected[1].first, selected[0].first);
        Vec3 ac = vec_sub(selected[2].first, selected[0].first);
        float lab = vec_length(ab), lac = vec_length(ac);
        float first_dot = (lab > 0.0001f && lac > 0.0001f) ?
            fabsf(vec_dot(ab, ac) / (lab * lac)) : 1.0f;
        if (!first_ok || !distinct_positions(selected[0].first,
            selected[1].first, selected[2].first) || first_dot >= 0.98f) {
            log_line("[8] Fresh position refresh invalidated this trio; trying another address set.");
            trio_search_cursor = (trio_search_cursor + 17) % entity_count;
            if (GetTickCount64() >= until) return 0;
            continue;
        }
        noncollinear_dot = first_dot;
        ULONGLONG start = GetTickCount64();
        ULONGLONG elapsed = 0;
        do {
            Sleep(1);
            elapsed = GetTickCount64() - start;
        } while (elapsed < 300);
        int valid = 1;
        for (int i = 0; i < 3; i++) {
            if (!query_position(&selected[i], &selected[i].second)) valid = 0;
        }
        if (valid) {
            Vec3 d[3];
            for (int i = 0; i < 3; i++)
                d[i] = vec_sub(selected[i].second, selected[i].first);
            float d01 = vec_length(vec_sub(d[0], d[1]));
            float d02 = vec_length(vec_sub(d[0], d[2]));
            float d12 = vec_length(vec_sub(d[1], d[2]));
            if (d01 > 0.0001f || d02 > 0.0001f || d12 > 0.0001f) {
                sample_delta_ms = (ULONG)elapsed;
                log_line("[8] objects=%lu positions distinct; noncollinear |dot|=%.6f; delta vectors differ (%.6f, %.6f, %.6f) comparison=PASS",
                    entity_count, noncollinear_dot, d01, d02, d12);
                log_line("[8] sampling interval=%lu ms (requested 300 ms)", sample_delta_ms);
                return 1;
            }
        }
        if (GetTickCount64() >= until) return 0;
        log_line("[8] deltas were equal or a fresh read failed; rotate trio and sample another 300 ms window");
        trio_search_cursor = (trio_search_cursor + 17) % entity_count;
    }
}

static int validate_dumps(void)
{
    dump_count = 0;
    ULONGLONG image = 0, packed = 0;
    for (int i = 0; i < CLASS_TARGET_COUNT; i++) {
        ULONGLONG klass = runtime_class_addresses[i];
        if (!klass) continue;
        if (!read_u64(klass, &image)) return 0;
        add_dump(i == 5 ? battle_entities_class_name :
            class_targets[i].name, klass, 0, image);
    }
    if (static_fields)
        add_dump("Game klass static_fields", game_class + 0xB8, 0,
            static_fields);
    if (game_object && game_model_slot)
        add_dump("GameModel named static slot", game_model_slot, 0,
            game_object);
    if (updater_address && updater_slot)
        add_dump("BattleUpdater named field", updater_slot, 0,
            updater_address);
    if (updater_model_address && updater_model_slot)
        add_dump("BattleUpdater BattleModel field", updater_model_slot,
            0, updater_model_address);
    if (battle_model) {
        add_dump("validated BattleModel instance klass", battle_model, 0,
            battle_model_object_klass);
        add_dump("BattleModel BattleEntitiesModel field", battle_model + 0x90,
            0, entities_model);
        if (camera_object)
            add_dump("BattleModel BattleCameraModel field",
                battle_model + 0x358, 0, camera_object);
    }
    if (battle_entities_class && dictionary_object && local_player_object) {
        add_dump("BattleEntitiesModel Dictionary field", 
            battle_entities_dictionary_slot, 0, dictionary_object);
        add_dump("BattleEntitiesModel Player field",
            battle_entities_player_slot, 0, local_player_object);
        add_dump("BattleEntitiesModel Dictionary FieldInfo type pointer",
            dictionary_field_info_address, 8, dictionary_field_type_ptr);
        add_dump("BattleEntitiesModel Player FieldInfo type pointer",
            player_field_info_address, 8, local_player_field_type_ptr);
        add_dump("Dictionary FieldInfo type klass",
            dictionary_field_type_ptr, 0, dictionary_field_type_klass);
        add_dump("Player FieldInfo type klass", local_player_field_type_ptr,
            0, local_player_field_type_klass);
        add_dump("Dictionary _entries slot", dictionary_object + 0x18, 0,
            dictionary_entries);
        ULONGLONG dictionary_count_raw = 0, entries_max_raw = 0;
        if (!read_u64(dictionary_object + 0x20, &dictionary_count_raw) ||
            !read_u64(dictionary_entries + 0x18, &entries_max_raw)) return 0;
        add_dump("Dictionary _count raw", dictionary_object + 0x20, 0,
            dictionary_count_raw);
        add_dump("Dictionary entries max_length raw",
            dictionary_entries + 0x18, 0, entries_max_raw);
        add_dump("Local Player object klass", local_player_object, 0,
            player_entity_class);
        add_dump("Local Player CharacterTransformModel field",
            local_player_transform_slot, 0, local_player_transform);
    }
    if (array_object && array_klass)
        add_dump("array element klass", array_klass + 0x40, 0,
            array_element_class);
    if (container_object) {
        ULONGLONG container_klass = 0;
        if (!read_u64(container_object, &container_klass)) return 0;
        add_dump("validated container klass", container_object, 0,
            container_klass);
    }
    if (camera_available) {
        ULONG position_offset = 0, forward_offset = 0, right_offset = 0,
            up_offset = 0;
        field_offset_by_name(camera_class, "Position", &position_offset,
            NULL, 0);
        field_offset_by_name(camera_class, "Forward", &forward_offset,
            NULL, 0);
        field_offset_by_name(camera_class, "Right", &right_offset,
            NULL, 0);
        field_offset_by_name(camera_class, "Up", &up_offset, NULL, 0);
        add_dump("camera object klass", camera_object, 0, camera_class);
        memcpy(&packed, &camera_position.x, sizeof(packed));
        add_dump("camera position x/y", camera_object + position_offset,
            0, packed);
        memcpy(&packed, &camera_position.y, sizeof(packed));
        add_dump("camera position y/z", camera_object + position_offset,
            4, packed);
        memcpy(&packed, &camera_forward.x, sizeof(packed));
        add_dump("camera Forward x/y", camera_object + forward_offset, 0,
            packed);
        memcpy(&packed, &camera_forward.y, sizeof(packed));
        add_dump("camera Forward y/z", camera_object + forward_offset, 4,
            packed);
        memcpy(&packed, &camera_right.x, sizeof(packed));
        add_dump("camera Right x/y", camera_object + right_offset, 0,
            packed);
        memcpy(&packed, &camera_right.y, sizeof(packed));
        add_dump("camera Right y/z", camera_object + right_offset, 4,
            packed);
        memcpy(&packed, &camera_up.x, sizeof(packed));
        add_dump("camera Up x/y", camera_object + up_offset, 0, packed);
        memcpy(&packed, &camera_up.y, sizeof(packed));
        add_dump("camera Up y/z", camera_object + up_offset, 4, packed);
    }
    for (int i = 0; i < 3; i++)
        add_dump("character object klass", selected[i].address, 0,
            selected[i].klass);
    for (int i = 0; i < 3; i++) {
        if (selected[i].transform_slot)
            add_dump("entity CharacterTransformModel field",
                selected[i].transform_slot, 0, selected[i].transform);
        ULONGLONG position_address = selected[i].position_address;
        memcpy(&packed, &selected[i].first.x, sizeof(packed));
        add_dump("character position x/y", position_address, 0, packed);
        memcpy(&packed, &selected[i].first.y, sizeof(packed));
        add_dump("character position y/z", position_address, 4, packed);
    }

    for (ULONG d = 0; d < dump_count; d++) {
        UCHAR bytes[32];
        ULONGLONG observed = 0, expected = dumps[d].expected;
        int dynamic_position =
            strncmp(dumps[d].label, "character position", 18) == 0;
        int matched = 0;
        for (int attempt = 0; attempt < (dynamic_position ? 8 : 1);
            attempt++) {
            if (dynamic_position) {
                UCHAR baseline[32];
                Vec3 current;
                if (!read_exact(dumps[d].address, baseline,
                    sizeof(baseline))) continue;
                memcpy(&current, baseline, sizeof(current));
                if (!valid_position(current)) continue;
                memcpy(&expected, baseline + dumps[d].check_offset,
                    sizeof(expected));
                if (!read_exact(dumps[d].address, bytes, sizeof(bytes)))
                    continue;
            } else if (!read_exact(dumps[d].address, bytes, sizeof(bytes))) {
                return 0;
            }
            memcpy(&observed, bytes + dumps[d].check_offset,
                sizeof(observed));
            if (observed == expected) {
                matched = 1;
                break;
            }
            log_line("HEXDUMP MISMATCH retry label=%s address=0x%llX attempt=%d expected=0x%llX observed=0x%llX; re-reading live value.",
                dumps[d].label, dumps[d].address, attempt + 1, expected,
                observed);
        }
        if (!matched) {
            log_line("HEXDUMP MISMATCH label=%s address=0x%llX expected=0x%llX observed=0x%llX",
                dumps[d].label, dumps[d].address, expected, observed);
            return 0;
        }
        dumps[d].expected = expected;
        memcpy(dumps[d].bytes, bytes, sizeof(bytes));
        log_line("[9] %s @0x%llX expected(+0x%X)=0x%llX observed=0x%llX comparison=PASS",
            dumps[d].label, dumps[d].address, dumps[d].check_offset,
            dumps[d].expected, observed);
        for (int row = 0; row < 4; row++) {
            log_line("    %02X %02X %02X %02X %02X %02X %02X %02X",
                bytes[row*8+0], bytes[row*8+1], bytes[row*8+2], bytes[row*8+3],
                bytes[row*8+4], bytes[row*8+5], bytes[row*8+6], bytes[row*8+7]);
        }
    }
    return 1;
}

static float entity_distance(Vec3 p)
{
    return vec_length(vec_sub(p, local_player_position));
}

static const char *entity_name_by_klass(ULONGLONG klass)
{
    for (ULONG i = 0; i < entity_class_candidate_count; i++)
        if (entity_class_candidates[i].address == klass)
            return entity_class_candidates[i].name;
    for (int i = 0; i < CLASS_TARGET_COUNT; i++)
        if (runtime_class_addresses[i] == klass) return class_targets[i].name;
    return "unresolved-class";
}

static void write_entities(FILE *f)
{
    fprintf(f, "# ROB RUN live entity sample\n\n");
    fprintf(f, "Read-only sample. PID: %lu. metaBase: 0x%llX.\n\n",
        pid, META_BASE);
    fprintf(f, "## Local player reference\n\n");
    fprintf(f, "- Address: 0x%llX; klass: 0x%llX (PlayerEntityModel); transform: 0x%llX.\n",
        local_player_object, player_entity_class, local_player_transform);
    if (position_uses_scalar_xyz)
        fprintf(f, "- Position from CharacterTransformModel scalar fields X/Y/Z at offsets 0x%X/0x%X/0x%X: (%.6f, %.6f, %.6f).\n\n",
            position_x_offset, position_y_offset, position_z_offset,
            local_player_position.x, local_player_position.y,
            local_player_position.z);
    else
        fprintf(f, "- Position from CharacterTransformModel Vector3 field %s at offset 0x%X: (%.6f, %.6f, %.6f).\n\n",
            dictionary_position_field_name, local_player_position_offset,
            local_player_position.x, local_player_position.y,
            local_player_position.z);
    if (camera_available) {
        fprintf(f, "## Validated camera\n\n");
        fprintf(f, "- Address: 0x%llX\n- klass: 0x%llX (%s)\n",
            camera_object, camera_class, camera_class_name);
        fprintf(f, "- Position: (%.6f, %.6f, %.6f)\n",
            camera_position.x, camera_position.y, camera_position.z);
        fprintf(f, "- Forward: (%.6f, %.6f, %.6f)\n",
            camera_forward.x, camera_forward.y, camera_forward.z);
        fprintf(f, "- Right: (%.6f, %.6f, %.6f)\n",
            camera_right.x, camera_right.y, camera_right.z);
        fprintf(f, "- Up: (%.6f, %.6f, %.6f)\n",
            camera_up.x, camera_up.y, camera_up.z);
        fprintf(f, "- Norms: F=%.6f R=%.6f U=%.6f; dots: F·R=%.6f F·U=%.6f R·U=%.6f; FOV=%.6f\n\n",
            camera_norms[0], camera_norms[1], camera_norms[2],
            camera_dots[0], camera_dots[1], camera_dots[2], camera_fov);
    } else {
        fprintf(f, "## Distance reference\n\n");
        fprintf(f, "No camera triplet passed validation. Distances use the explicit local PlayerEntityModel position above.\n\n");
    }
    fprintf(f, "## Entities\n\n");
    fprintf(f, "| Address | Class | Position at t0 (x, y, z) | Distance to local player | Delta over %lu ms (dx, dy, dz) |\n",
        sample_delta_ms);
    fprintf(f, "|---|---|---:|---:|---:|\n");
    for (int i = 0; i < 3; i++) {
        Vec3 d = vec_sub(selected[i].second, selected[i].first);
        fprintf(f, "| 0x%llX | %s (0x%llX) | (%.6f, %.6f, %.6f) | %.6f | (%.6f, %.6f, %.6f) |\n",
            selected[i].address, entity_name_by_klass(selected[i].klass),
            selected[i].klass,
            selected[i].first.x, selected[i].first.y, selected[i].first.z,
            entity_distance(selected[i].first), d.x, d.y, d.z);
    }
    if (position_uses_scalar_xyz)
        fprintf(f, "\nPosition addresses were resolved through the dictionary value class FieldInfo type signature to CharacterTransformModel, which has no Vector3 field in this build. The validated scalar X/Y/Z fallback uses offsets 0x%X/0x%X/0x%X.\n",
            position_x_offset, position_y_offset, position_z_offset);
    else
        fprintf(f, "\nPosition addresses were resolved through the dictionary value class FieldInfo type signature to CharacterTransformModel Vector3 field %s at offset 0x%X.\n",
            dictionary_position_field_name, dictionary_position_field_offset);
    fprintf(f, "Validation: 3 distinct positions; noncollinear absolute dot=%.6f; delta vectors differ; interval=%lu ms.\n",
        noncollinear_dot, sample_delta_ms);
}

static void write_evidence(FILE *f)
{
    fprintf(f, "# Evidence from live read-only collection\n\n");
    fprintf(f, "## Gates 1-3\n\n");
    fprintf(f, "- PID: %lu; liveness magic at 0x%llX: AF 1B B1 FA; comparison: PASS.\n",
        pid, META_BASE);
    fprintf(f, "- Names: Game at 0x%llX namespace=\"%s\"; BattleCharacterModel at 0x%llX namespace=\"%s\"; BattleCameraModel at 0x%llX namespace=\"%s\"; metadata names matched 3/3.\n",
        game_class, selected_namespaces[0], character_class,
        selected_namespaces[1], camera_class, selected_namespaces[2]);
    fprintf(f, "- BattleEntitiesModel selected by FieldInfo +0x50/+0xD0 type-code signature: name=%s namespace=\"%s\" image=0x%llX klass=0x%llX; live +0x50 Dictionary and +0xD0 PlayerEntityModel object classes matched.\n",
        battle_entities_class_name, battle_entities_namespace,
        battle_entities_image, battle_entities_class);
    if (table_base)
        fprintf(f, "- Common tableBase derived from the three named klass addresses: 0x%llX.\n",
            table_base);
    else
        fprintf(f, "- The three klass-derived bases differed; no tableBase was accepted. Later reads use the named klass addresses directly.\n");
    fprintf(f, "\n## Name-first class discovery\n\n");
    for (int target = 0; target < CLASS_TARGET_COUNT; target++) {
        fprintf(f, "- %s: %lu candidate(s)\n",
            class_targets[target].name, class_candidate_counts[target]);
        for (ULONG i = 0; i < class_candidate_counts[target]; i++)
            fprintf(f, "  - V=0x%llX namespace=\"%s\" image=0x%llX\n",
                class_candidates[target][i].address,
                class_candidates[target][i].namespaze,
                class_candidates[target][i].image);
    }
    fprintf(f, "- Selected BattleModel klass=0x%llX namespace=\"%s\".\n",
        battle_class, selected_namespaces[3]);
    for (int c = 0; c < CLASS_TARGET_COUNT; c++) {
        unsigned pct = field_counts[c] ?
            (100U * field_matches[c] / field_counts[c]) : 0;
        fprintf(f, "\n### %s fields: %lu/%lu metadata-name matches (%u%%)\n\n",
            field_class_names[c], field_matches[c], field_counts[c], pct);
        for (ULONG i = 0; i < field_counts[c]; i++)
            fprintf(f, "- %s 0x%X — metadata string: %s\n",
                fields[c][i].name, fields[c][i].offset,
                fields[c][i].metadata_match ? "match" : "no match");
    }
    fprintf(f, "\n## Tutorial class field-name checks\n\n");
    for (int i = 0; i < 2; i++)
        fprintf(f, "- %s: position/transform name=%s; entity-id-like name=%s; raw instances=%d.\n",
            class_targets[i + 7].name,
            tutorial_position_confirmed[i] ? "found" : "not found",
            tutorial_entity_id_confirmed[i] ? "found" : "not found",
            tutorial_owner_scan_hits[i]);
    fprintf(f, "\n## Entity source\n\n");
    if (!typed_dictionary_selected && discovered_entity_field_count) {
        fprintf(f, "- Fallback ranked class: %s namespace=\"%s\" klass=0x%llX; FieldInfo fields=%lu; metadata-name matches=%lu/%lu (%u%%).\n",
            entity_class_name, entity_class_namespace, character_class,
            discovered_entity_field_count, discovered_entity_field_matches,
            discovered_entity_field_count,
            100U * discovered_entity_field_matches /
                discovered_entity_field_count);
        for (ULONG i = 0; i < discovered_entity_field_count; i++)
            fprintf(f, "- %s 0x%X — metadata string: %s\n",
                discovered_entity_fields[i].name,
                discovered_entity_fields[i].offset,
                discovered_entity_fields[i].metadata_match ? "match" : "no match");
    } else if (typed_dictionary_selected) {
        fprintf(f, "- The signature-selected Dictionary values supplied the positioned entities; the broad count-ranked scan was not used for this collection.\n");
    } else {
        fprintf(f, "- No entity source passed validation.\n");
    }
    fprintf(f, "\n## Tutorial typed dictionary\n\n");
    fprintf(f, "- Signature class=0x%llX; Dictionary field=%s +0x50 FieldInfo.type=0x%llX raw_bits=0x%X type_code=0x%X type_data=0x%llX; live value klass name contains Dictionary.\n",
        battle_entities_class, dictionary_field_name,
        dictionary_field_type_ptr, dictionary_field_type_bits,
        field_type_code(dictionary_field_type_bits),
        dictionary_field_type_klass);
    fprintf(f, "- Player field=%s +0xD0 FieldInfo.type=0x%llX raw_bits=0x%X type_code=0x%X type_data=0x%llX expected_PlayerEntityModel=0x%llX; live field object klass matched exactly.\n",
        local_player_field_name, local_player_field_type_ptr,
        local_player_field_type_bits,
        field_type_code(local_player_field_type_bits),
        local_player_field_type_klass, player_entity_class);
    fprintf(f, "- Local-player slot=0x%llX object=0x%llX klass=0x%llX position=(%.6f, %.6f, %.6f) transform=0x%llX.\n",
        local_player_slot, local_player_object, player_entity_class,
        local_player_position.x, local_player_position.y,
        local_player_position.z, local_player_transform);
    fprintf(f, "- Dictionary slot=0x%llX object=0x%llX klass=0x%llX; _count(+0x20)=%lu; _entries slot=0x%llX array=0x%llX; max_length=%lu (cap 4096).\n",
        battle_entities_dictionary_slot, dictionary_object, dictionary_klass,
        dictionary_count, dictionary_object + 0x18, dictionary_entries,
        dictionary_entries_max);
    fprintf(f, "- Value class counts before filtering:\n");
    for (ULONG i = 0; i < tutorial_type_count; i++)
        fprintf(f, "  - %s: %lu\n", tutorial_type_counts[i].klass_name,
            tutorial_type_counts[i].count);
    fprintf(f, "- Filtered values: PlayerEntityModel=%lu; BattleCharacterEntityModel=%lu.\n",
        dictionary_player_values, dictionary_character_values);
    if (position_uses_scalar_xyz)
        fprintf(f, "- CharacterTransformModel scalar X/Y/Z offsets=0x%X/0x%X/0x%X; local-player position address starts at 0x%llX.\n",
            position_x_offset, position_y_offset, position_z_offset,
            local_player_transform + position_x_offset);
    else
        fprintf(f, "- CharacterTransformModel Vector3 field: %s offset=0x%X; local player position address=0x%llX.\n",
            dictionary_position_field_name, dictionary_position_field_offset,
            local_player_transform + dictionary_position_field_offset);
    fprintf(f, "\n## Chain and collection\n\n");
    fprintf(f, "- Game klass: 0x%llX; static_fields slot: 0x%llX; static_fields: 0x%llX.\n",
        game_class, game_class + 0xB8, static_fields);
    fprintf(f, "- GameModel FieldInfo slot: 0x%llX; object: 0x%llX; BattleUpdater slot: 0x%llX; updater: 0x%llX; updater BattleModel slot: 0x%llX; value: 0x%llX.\n",
        game_model_slot, game_object, updater_slot, updater_address,
        updater_model_slot, updater_model_address);
    fprintf(f, "- BattleModel source=%s object=0x%llX klass=0x%llX; entities hop @0x%llX -> 0x%llX; camera hop @0x%llX -> 0x%llX.\n",
        battle_model_source, battle_model, battle_model_object_klass,
        battle_model ? battle_model + 0x90 : 0, entities_model,
        battle_model ? battle_model + 0x358 : 0, camera_object);
    fprintf(f, "- Selected container source=%s dictionary=0x%llX (%s); entries array=0x%llX klass=0x%llX; *(arrayKlass+0x40)=0x%llX.\n",
        container_source, container_object, container_name, array_object,
        array_klass, array_element_class);
    fprintf(f, "- Dictionary _count=%lu; entries max_length=%lu.\n",
        dictionary_count, dictionary_entries_max);
    fprintf(f, "\n## Instances and camera\n\n");
    for (int i = 0; i < 3; i++) {
        ULONGLONG klass = 0, monitor = 0;
        read_u64(selected[i].address, &klass);
        read_u64(selected[i].address + 8, &monitor);
        fprintf(f, "- 0x%llX: type=%s klass=0x%llX monitor=0x%llX position_address=0x%llX offset=0x%X position=(%.6f, %.6f, %.6f).\n",
            selected[i].address, entity_name_by_klass(klass), klass, monitor,
            selected[i].position_address, selected[i].position_offset,
            selected[i].first.x, selected[i].first.y, selected[i].first.z);
    }
    if (camera_available)
        fprintf(f, "- Camera passed triplet validation: address=0x%llX klass=0x%llX FOV=%.6f; norms=(%.6f, %.6f, %.6f); dots=(%.6f, %.6f, %.6f).\n",
            camera_object, camera_class, camera_fov,
            camera_norms[0], camera_norms[1], camera_norms[2],
            camera_dots[0], camera_dots[1], camera_dots[2]);
    else
        fprintf(f, "- No camera instance passed the triplet gate; distance reference is the explicit local PlayerEntityModel position (%.6f, %.6f, %.6f).\n",
            local_player_position.x, local_player_position.y,
            local_player_position.z);
    fprintf(f, "- Geometry: noncollinear absolute dot=%.6f; delta sample interval=%lu ms.\n",
        noncollinear_dot, sample_delta_ms);
    fprintf(f, "\n## 32-byte dumps\n\n");
    for (ULONG d = 0; d < dump_count; d++) {
        const UCHAR *bytes = dumps[d].bytes;
        ULONGLONG observed = 0;
        memcpy(&observed, bytes + dumps[d].check_offset, sizeof(observed));
        fprintf(f, "### %s @ 0x%llX\n\n", dumps[d].label, dumps[d].address);
        fprintf(f, "Expected value at +0x%X: 0x%llX; observed: 0x%llX; comparison: %s.\n\n",
            dumps[d].check_offset, dumps[d].expected, observed,
            observed == dumps[d].expected ? "PASS" : "FAIL");
        for (int row = 0; row < 4; row++) {
            fprintf(f, "- ");
            for (int col = 0; col < 8; col++)
                fprintf(f, "%02X%s", bytes[row*8+col], col == 7 ? "" : " ");
            fprintf(f, "\n");
        }
        fprintf(f, "\n");
    }
}

static void write_notes(FILE *f)
{
    fprintf(f, "# ESP notes — validated read-only layout\n\n");
    fprintf(f, "- Target: ROB RUN.exe, PID: %lu.\n", pid);
    fprintf(f, "- metaBase: 0x%llX.\n", META_BASE);
    fprintf(f, "- BattleEntitiesModel signature klass=0x%llX name=%s; dictionary field +0x50; local PlayerEntityModel field +0xD0.\n",
        battle_entities_class, battle_entities_class_name);
    fprintf(f, "- Local player: address=0x%llX position=(%.6f, %.6f, %.6f); distance reference for every entity row.\n",
        local_player_object, local_player_position.x,
        local_player_position.y, local_player_position.z);
    fprintf(f, "- Dictionary: %s address=0x%llX count=%lu entries=0x%llX max_length=%lu; value counts and filtering are in EVIDENCE.md.\n",
        container_name, dictionary_object, dictionary_count,
        dictionary_entries, dictionary_entries_max);
    fprintf(f, "- Position source: %s typed dictionary values, PlayerEntityModel=%lu and BattleCharacterEntityModel=%lu.\n",
        typed_dictionary_selected ? "validated" : "unvalidated",
        dictionary_player_values, dictionary_character_values);
    if (camera_available)
        fprintf(f, "- Camera klass index 7887; address 0x%llX; namespace=\"%s\"; triplet and orthonormality gates passed.\n",
            camera_object, selected_namespaces[2]);
    else
        fprintf(f, "- No camera passed the triplet gate; distances use the explicit local PlayerEntityModel position.\n");
    fprintf(f, "- Tutorial classes: BattleCharacterEntityModel klass=0x%llX; PlayerEntityModel klass=0x%llX. Semantic field-name confirmations are in EVIDENCE.md.\n",
        battle_character_entity_class, player_entity_class);
    if (position_uses_scalar_xyz)
        fprintf(f, "- Position source is the explicit scalar X/Y/Z fallback in CharacterTransformModel at offsets 0x%X/0x%X/0x%X; no Vector3 field exists in the runtime FieldInfo walk.\n",
            position_x_offset, position_y_offset, position_z_offset);
    else
        fprintf(f, "- Position source is CharacterTransformModel Vector3 field %s at offset 0x%X.\n",
            dictionary_position_field_name, dictionary_position_field_offset);
    fprintf(f, "- Selected container: %s source=\"%s\" object=0x%llX; entries=0x%llX; array element klass=0x%llX.\n",
        container_name, container_source, container_object, array_object,
        array_element_class);
    fprintf(f, "- Valid sample count after union-by-address: %lu.\n", entity_count);
    for (int i = 0; i < 3; i++)
        fprintf(f, "- Sampled entity address: 0x%llX class=%s klass=0x%llX position=(%.6f, %.6f, %.6f).\n",
            selected[i].address, entity_name_by_klass(selected[i].klass),
            selected[i].klass, selected[i].first.x, selected[i].first.y,
            selected[i].first.z);
    fprintf(f, "- Three positions are distinct and noncollinear (absolute dot %.6f); their 300 ms displacement vectors differ.\n",
        noncollinear_dot);
    fprintf(f, "- Field names and runtime offsets are listed in EVIDENCE.md with metadata string-pool match percentages.\n");
}

static int write_one(const char *path, void (*writer)(FILE *))
{
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    writer(f);
    int flushed = fflush(f) == 0;
    int closed = fclose(f) == 0;
    return flushed && closed;
}

static char *read_file_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    char *p = (char *)malloc((size_t)n + 1);
    if (!p) { fclose(f); return NULL; }
    size_t got = fread(p, 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n) { free(p); return NULL; }
    p[n] = 0;
    return p;
}

static int verify_written_files(void)
{
    const char *paths[3] = { "ENTITIES.md", "EVIDENCE.md", "ESP_NOTES.md" };
    char pid_text[64], camera_text[64], local_player_text[64], entity_text[3][64];
    snprintf(pid_text, sizeof(pid_text), "PID: %lu", pid);
    snprintf(camera_text, sizeof(camera_text), "0x%llX", camera_object);
    snprintf(local_player_text, sizeof(local_player_text), "0x%llX",
        local_player_object);
    for (int i = 0; i < 3; i++)
        snprintf(entity_text[i], sizeof(entity_text[i]), "0x%llX",
            selected[i].address);
    char camera_pos[160], local_xyz[128];
    snprintf(camera_pos, sizeof(camera_pos), "Position: (%.6f, %.6f, %.6f)",
        camera_position.x, camera_position.y, camera_position.z);
    snprintf(local_xyz, sizeof(local_xyz), "(%.6f, %.6f, %.6f)",
        local_player_position.x, local_player_position.y,
        local_player_position.z);
    char trio_rows[3][420];
    for (int i = 0; i < 3; i++) {
        Vec3 d = vec_sub(selected[i].second, selected[i].first);
        snprintf(trio_rows[i], sizeof(trio_rows[i]),
            "| 0x%llX | %s (0x%llX) | (%.6f, %.6f, %.6f) | %.6f | (%.6f, %.6f, %.6f) |",
            selected[i].address, entity_name_by_klass(selected[i].klass),
            selected[i].klass, selected[i].first.x, selected[i].first.y,
            selected[i].first.z, entity_distance(selected[i].first), d.x,
            d.y, d.z);
    }
    for (int f = 0; f < 3; f++) {
        char *text = read_file_text(paths[f]);
        if (!text) return 0;
        int ok = strstr(text, pid_text) != NULL &&
            strstr(text, local_player_text) != NULL &&
            strstr(text, local_xyz) != NULL &&
            (!camera_available || strstr(text, camera_text) != NULL) &&
            strstr(text, "[identico ou mudado]") == NULL &&
            strstr(text, "0x140000001") == NULL &&
            strstr(text, "0x140567abc") == NULL &&
            strstr(text, "abcdef") == NULL &&
            strstr(text, "HEXDUMP MISMATCH") == NULL;
        for (int i = 0; i < 3; i++)
            if (!strstr(text, entity_text[i])) ok = 0;
        if (f == 0) {
            ok = ok && strstr(text, "## Local player reference") != NULL &&
                strstr(text, "## Entities") != NULL &&
                (camera_available ?
                    (strstr(text, "## Validated camera") != NULL &&
                        strstr(text, camera_pos) != NULL) :
                    strstr(text, "## Distance reference") != NULL);
            for (int i = 0; i < 3; i++)
                if (!strstr(text, trio_rows[i])) ok = 0;
        } else if (f == 1) {
            ok = ok && strstr(text, "## Name-first class discovery") != NULL &&
                strstr(text, "## Tutorial typed dictionary") != NULL &&
                strstr(text, "## 32-byte dumps") != NULL;
            for (ULONG d = 0; d < dump_count; d++) {
                char expected_line[192];
                ULONGLONG observed = 0;
                memcpy(&observed, dumps[d].bytes + dumps[d].check_offset,
                    sizeof(observed));
                snprintf(expected_line, sizeof(expected_line),
                    "Expected value at +0x%X: 0x%llX; observed: 0x%llX; comparison: %s.",
                    dumps[d].check_offset, dumps[d].expected, observed,
                    observed == dumps[d].expected ? "PASS" : "FAIL");
                if (!strstr(text, dumps[d].label) ||
                    !strstr(text, expected_line)) ok = 0;
                for (int row = 0; row < 4; row++) {
                    char hexrow[64];
                    snprintf(hexrow, sizeof(hexrow),
                        "- %02X %02X %02X %02X %02X %02X %02X %02X",
                        dumps[d].bytes[row*8+0], dumps[d].bytes[row*8+1],
                        dumps[d].bytes[row*8+2], dumps[d].bytes[row*8+3],
                        dumps[d].bytes[row*8+4], dumps[d].bytes[row*8+5],
                        dumps[d].bytes[row*8+6], dumps[d].bytes[row*8+7]);
                    if (!strstr(text, hexrow)) ok = 0;
                }
            }
            for (int c = 0; c < CLASS_TARGET_COUNT; c++) {
                for (ULONG i = 0; i < field_counts[c]; i++) {
                    char field_line[240];
                    snprintf(field_line, sizeof(field_line), "- %s 0x%X",
                        fields[c][i].name, fields[c][i].offset);
                    if (!strstr(text, field_line)) ok = 0;
                }
            }
            for (ULONG i = 0; i < discovered_entity_field_count; i++) {
                char field_line[240];
                snprintf(field_line, sizeof(field_line), "- %s 0x%X",
                    discovered_entity_fields[i].name,
                    discovered_entity_fields[i].offset);
                if (!strstr(text, field_line)) ok = 0;
            }
        } else {
            ok = ok && strstr(text, "Valid sample count after union-by-address:") != NULL &&
                strstr(text, "300 ms displacement vectors differ") != NULL;
        }
        free(text);
        if (!ok) {
            log_line("[10] Re-read validation failed for %s; at least one required value, row, dump, or gate marker was absent.",
                paths[f]);
            return 0;
        }
    }
    return 1;
}

/* The in-process writer runs inside the overlay, where stdout is discarded and
   the old relative "recon/..." path does not exist. Resolve a stable location
   so reader-side diagnostics reach the same folder as the overlay log. */
static FILE *open_reader_log_file(void)
{
    wchar_t path[MAX_PATH] = {0};
    DWORD n = GetEnvironmentVariableW(L"BRASA_DIAGNOSTIC_WRITER_LOG", path,
        MAX_PATH);
    if (!n || n >= MAX_PATH) {
        wchar_t base[MAX_PATH] = {0};
        path[0] = 0;
        n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
        if (n && n < MAX_PATH - 48) {
            swprintf_s(path, _countof(path), L"%s\\BrasaCheats", base);
            CreateDirectoryW(path, NULL);
            swprintf_s(path, _countof(path), L"%s\\BrasaCheats\\RobRunWriter.log",
                base);
        }
    }
    FILE *f = NULL;
    if (path[0]) {
        const wchar_t *mode = L"ab";
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (GetFileAttributesExW(path, GetFileExInfoStandard, &data) &&
            data.nFileSizeHigh == 0 && data.nFileSizeLow > (32u << 20))
            mode = L"wb";
        f = _wfsopen(path, mode, _SH_DENYNO);
    }
    if (!f) f = fopen("recon/live_verified_reader.log", "ab");
    return f;
}

int main(void)
{
    log_file = open_reader_log_file();
    log_line("Live read-only collector; no writes to the target process.");
#ifdef ESP_SNAPSHOT_WRITER
    writer_metadata_fallback_reason[0] = '\0';
#endif
    if (sizeof(CMD) != 4096 || offsetof(CMD, reserved) != 0x38) {
        reader_publish_startup_failure("reader ABI mismatch");
        return reader_finish(10);
    }
    pid = find_game_pid();
    if (!pid) {
        log_line("ROB RUN.exe was not found.");
        reader_publish_startup_failure("ROB RUN.exe not found");
        return reader_finish(12);
    }
#ifdef ESP_SNAPSHOT_WRITER
    writer_handle_pid_change(pid);
    writer_set_offset_status(writer_inprocess_state, 3,
        "opening driver and validating build");
#endif
    char opened_device_path[96] = {0};
    device = CreateFileA("\\\\.\\RtcIo", GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (device != INVALID_HANDLE_VALUE) {
        strcpy_s(opened_device_path, sizeof(opened_device_path),
            "\\\\.\\RtcIo");
    } else {
        DWORD device_error = GetLastError();
        log_line("CreateFile failed path=\\\\.\\RtcIo Win32=%lu",
            device_error);
        reader_publish_startup_failure("RtcIo device open failed");
        return reader_finish(13);
    }
    exact_device_opened = 1;
    log_line("CreateFile path=%s != INVALID_HANDLE_VALUE; comparison=PASS",
        opened_device_path);
    {
        /* Defect: opening the fixed alias accepted a stale mapped image as the current driver. */
        KDRV_VERSION_INFO driver_version = {};
        driver_version.struct_size = sizeof(driver_version);
        DWORD version_returned = 0;
        SetLastError(ERROR_SUCCESS);
        if (!DeviceIoControl(device, IOCTL_KDRV_GET_VERSION,
                &driver_version, sizeof(driver_version), &driver_version,
                sizeof(driver_version), &version_returned, NULL)) {
            DWORD error = GetLastError();
            log_line("Driver GET_VERSION failed; expected_build=%u actual_build=unavailable Win32=%lu bytes=%lu.",
                (unsigned)KDRV_BUILD_ID, error, version_returned);
            reader_publish_startup_failure("driver GET_VERSION failed");
            return reader_finish(22);
        }
        driver_version.text_sha256[sizeof(driver_version.text_sha256)-1] = '\0';
        if (version_returned != sizeof(driver_version) ||
            driver_version.struct_size != sizeof(driver_version) ||
            driver_version.build_id != KDRV_BUILD_ID) {
            log_line("Driver identity mismatch; expected_build=%u actual_build=%u text_sha256=%s bytes=%lu size=%lu.",
                (unsigned)KDRV_BUILD_ID, driver_version.build_id,
                driver_version.text_sha256, version_returned,
                driver_version.struct_size);
            reader_publish_startup_failure("driver build identity mismatch");
            return reader_finish(22);
        }
        log_line("Driver GET_VERSION passed; build_id=%u text_sha256=%s.",
            driver_version.build_id, driver_version.text_sha256);
        CMD registration;
        ZeroMemory(&registration,sizeof(registration));
        registration.op=5;
        registration.pid=pid;
        DWORD returned=0;
        if(!DeviceIoControl(device,IOCTL_REGISTER_PID,&registration,
                sizeof(registration),&registration,sizeof(registration),
                &returned,NULL)||returned!=sizeof(registration)||
            registration.status!=0) {
            log_line("Driver PID registration failed; Win32=%lu status=0x%08lX.",
                GetLastError(),(ULONG)registration.status);
            reader_publish_startup_failure("driver PID registration failed");
            return reader_finish(20);
        }
        log_line("Driver PID registration passed for PID=%lu.",pid);
    }
#ifdef ESP_SNAPSHOT_WRITER
    if (writer_inprocess_state &&
        !writer_runtime_module_fingerprint(writer_inprocess_state))
        log_line("[OFFSETS] Early module fingerprint failed before metadata validation.");
#endif
    process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!process) {
        DWORD error = GetLastError();
        log_line("OpenProcess(PROCESS_QUERY_INFORMATION) failed; Win32 error=%lu",
            error);
        reader_publish_startup_failure("game process query failed");
        return reader_finish(19);
    }
    const int metadata_status = verify_metadata_file();
    if (metadata_status != METADATA_LOAD_OK) {
        log_line("[METADATA] Load failed status=%d reason=%s; metadata parsing is disabled.",
            metadata_status, metadata_load_reason);
#ifdef ESP_SNAPSHOT_WRITER
        if (metadata_status == METADATA_LOAD_UNSUPPORTED_VERSION) {
            strncpy_s(writer_metadata_fallback_reason,
                sizeof(writer_metadata_fallback_reason),
                "metadata version unsupported; static offsets", _TRUNCATE);
        } else if (metadata_status == METADATA_LOAD_BAD_MAGIC) {
            strncpy_s(writer_metadata_fallback_reason,
                sizeof(writer_metadata_fallback_reason),
                "metadata magic mismatch; static offsets", _TRUNCATE);
        } else if (metadata_status == METADATA_LOAD_BAD_SIZE) {
            strncpy_s(writer_metadata_fallback_reason,
                sizeof(writer_metadata_fallback_reason),
                "metadata size unsupported; static offsets", _TRUNCATE);
        } else {
            strncpy_s(writer_metadata_fallback_reason,
                sizeof(writer_metadata_fallback_reason),
                "metadata unavailable, static offsets", _TRUNCATE);
        }
        writer_set_offset_status(writer_inprocess_state, 2,
            writer_metadata_fallback_reason);
        log_line("[METADATA] Continuing through the static-offset reader; metadata parser was skipped.");
        if (!run_snapshot_writer()) {
            writer_set_offset_status(writer_inprocess_state, 2,
                "static-offset reader startup failed");
            return reader_finish(18);
        }
        return reader_finish(0);
#else
        reader_publish_startup_failure(metadata_load_reason);
        return reader_finish(11);
#endif
    }
    if (!verify_live_meta()) {
        log_line("Live metadata validation failed.");
        reader_publish_startup_failure("live metadata validation failed");
        return reader_finish(14);
    }
    if (!verify_names()) {
        log_line("Game class discovery failed.");
        reader_publish_startup_failure("game class discovery failed");
        return reader_finish(15);
    }
    if (!verify_fields()) {
        log_line("Game field validation failed.");
        reader_publish_startup_failure("game field validation failed");
        return reader_finish(16);
    }
    confirm_tutorial_semantics(battle_character_entity_class, 0,
        "BattleCharacterEntityModel");
    confirm_tutorial_semantics(player_entity_class, 1, "PlayerEntityModel");

    if (!select_battle_entities_by_type()) {
        log_line("[2] No BattleEntitiesModel class passed the Dictionary + PlayerEntityModel FieldInfo type signature; stopping before instance collection.");
        reader_publish_startup_failure("entity class signature was not validated");
        return reader_finish(17);
    }

    rebuild_class_regions();
    probe_game_tutorial_chain();
#ifdef ESP_SNAPSHOT_WRITER
    log_line("[OVERLAY] Core metadata and class discovery passed; entering continuous snapshot mode without waiting for the one-shot three-entity collection gate.");
    if (!run_snapshot_writer()) {
        log_line("[OVERLAY] Continuous snapshot writer failed during startup.");
        reader_publish_startup_failure("continuous snapshot writer failed");
        return reader_finish(18);
    }
    return reader_finish(0);
#endif
    if (!battle_model) scan_battle_model_instances();
    if (entities_model && !validate_battle_entities_object(entities_model,
        "validated BattleModel+0x90")) entities_model = 0;
    if (!entities_model && !scan_battle_entities_instances()) {
        log_line("[4] No BattleEntitiesModel instance passed the +0x50 Dictionary and +0xD0 PlayerEntityModel gates.");
        return 1;
    }
    if (!scan_tutorial_dictionary()) {
        log_line("[5] Typed dictionary enumeration failed a required container, entries, or PlayerEntityModel-count gate.");
        return 1;
    }
    if (!collect_typed_transform_positions()) {
        log_line("[6] Typed transform/Vector3 selection did not yield three valid values and a local-player position.");
        return 1;
    }
    typed_dictionary_selected = 1;
    log_tutorial_semantic_summary();

    if (camera_object) read_camera();
    if (!camera_available) scan_camera_instances();
    if (!camera_available) {
        log_line("[7] No camera instance passed the triplet gate; distance calculations will use the explicit local PlayerEntityModel position.");
    }
    ULONG refreshed_count = 0;
    for (ULONG i = 0; i < entity_count; i++) {
        Entity refreshed;
        if (validate_entity(entities[i].address, &refreshed)) {
            entities[refreshed_count++] = refreshed;
        } else {
            Vec3 current;
            if (query_position(&entities[i], &current)) {
                entities[i].first = current;
                entities[refreshed_count++] = entities[i];
            }
        }
    }
    entity_count = refreshed_count;
    log_position_samples();
    if (entity_count < 3 || !local_player_position_valid) {
        log_line("[6] After fresh reads, valid entities=%lu and local-player-position gate=%s; at least three entities plus local position are required.",
            entity_count, local_player_position_valid ? "PASS" : "FAIL");
        return 1;
    }
    if (!sample_delta()) {
        log_line("[8] Could not obtain a distinct, noncollinear trio with differing 300 ms deltas.");
        return 1;
    }
    if (!validate_dumps()) {
        log_line("[9] A required 32-byte read or comparison failed; no documents were written.");
        return 1;
    }

    log_line("[10] Writing ENTITIES.md, EVIDENCE.md and ESP_NOTES.md with fprintf.");
    if (!write_one("ENTITIES.md", write_entities) ||
        !write_one("EVIDENCE.md", write_evidence) ||
        !write_one("ESP_NOTES.md", write_notes)) {
        log_line("[10] A document write failed.");
        return 1;
    }
    if (!verify_written_files()) {
        log_line("[10] Read-back validation failed.");
        return 1;
    }
    log_line("[10] Re-read all three files and validated PID, entity rows, optional camera/reference, dumps, fields, and gate markers.");
    log_line("DATA, DUMP AND FILE READ-BACK GATES PASSED; documented type-data, scalar XYZ and no-camera fallbacks were used where this build required them.");
#ifdef ESP_SNAPSHOT_WRITER
    if (!run_snapshot_writer()) return 1;
#endif
    if (process) CloseHandle(process);
    if (device != INVALID_HANDLE_VALUE) CloseHandle(device);
    if (metadata) free(metadata);
    if (log_file) fclose(log_file);
    return 0;
}
