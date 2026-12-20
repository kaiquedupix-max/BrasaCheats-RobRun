/* Read-only target-state flags. The state-model chain is kept as a fallback;
 * the common-data timestamps are the primary route because they cover both
 * knockout and knockdown. Offsets were verified against the local metadata-v39
 * dump. Timestamps are Unix milliseconds or Unix seconds (normalized to ms),
 * never GetTickCount(). */
#ifndef RR_TARGET_STATE_H
#define RR_TARGET_STATE_H
#include "rr_build_offsets.h"
#include <stdint.h>
#include <stddef.h>

enum {
    RR_DOWN_SOURCE_COMMON_KNOCKOUT = 1u << 0,
    RR_DOWN_SOURCE_COMMON_KNOCKDOWN = 1u << 1,
    RR_DOWN_SOURCE_STATE_KNOCKOUT = 1u << 2,
    RR_DOWN_SOURCE_OVERLAY_STATUS = 1u << 3
};

enum {
    RR_DOWN_DIAG_DATA_PTR = 1u << 0,
    RR_DOWN_DIAG_DATA_TYPE = 1u << 1,
    RR_DOWN_DIAG_COMMON_PTR = 1u << 2,
    RR_DOWN_DIAG_COMMON_TYPE = 1u << 3,
    RR_DOWN_DIAG_KO_FIELD_PTR = 1u << 4,
    RR_DOWN_DIAG_KO_LONG = 1u << 5,
    RR_DOWN_DIAG_KD_FIELD_PTR = 1u << 6,
    RR_DOWN_DIAG_KD_LONG = 1u << 7,
    RR_DOWN_DIAG_STATE_PTR = 1u << 8,
    RR_DOWN_DIAG_STATE_TYPE = 1u << 9,
    RR_DOWN_DIAG_KO_MODEL_PTR = 1u << 10,
    RR_DOWN_DIAG_KO_MODEL_TYPE = 1u << 11,
    RR_DOWN_DIAG_STATE_KO_FIELD_PTR = 1u << 12,
    RR_DOWN_DIAG_STATE_KO_LONG = 1u << 13,
    RR_DOWN_DIAG_DEAD_READ = 1u << 14,
    RR_DOWN_DIAG_OVERLAY_STATUS = 1u << 15
};

typedef struct {
    int dead_known, dead, down_known, down;
    uint32_t down_sources;
    uint32_t diag;
    uint32_t end_ts_source;
    int64_t end_ts;
} RR_TARGET_STATE;
typedef struct {
    uint64_t (*pointer)(uint64_t);
    int (*is_type)(uint64_t, const char*);
    int (*read)(uint64_t, void*, size_t);
} RR_TARGET_STATE_IO;

static uint64_t rr_state_data(uint64_t object, const char* data_type,
                              const RR_TARGET_STATE_IO* io) {
    /* Match the other game-data readers: tolerate at most three nested
     * PrimitiveModel references, while refusing cycles and arbitrary chains.
     */
    uint64_t seen[3] = {0};
    for (unsigned depth = 0; object && depth <= 3; ++depth) {
        if (io->is_type(object, data_type)) return object;
        if (depth == 3 || !io->is_type(object, "PrimitiveModel`1")) return 0;
        for (unsigned i = 0; i < depth; ++i)
            if (seen[i] == object) return 0;
        seen[depth] = object;
        object = io->pointer(object + 0x10);
    }
    return 0;
}

static int rr_target_read_long(uint64_t field, const RR_TARGET_STATE_IO* io,
                               int64_t* value) {
    uint64_t data = rr_state_data(field, "LongData", io);
    int64_t candidate = -1;
    if (!data || !io->read(data + 0x18, &candidate, sizeof(candidate)) ||
        candidate < 0)
        return 0;
    *value = candidate;
    return 1;
}

/* The same asset family stores timestamps either as Unix milliseconds or as
 * Unix seconds; a seconds value is always below the millisecond wall clock and
 * used to make every down target look "already recovered". Normalize the
 * unambiguous Unix-seconds range to milliseconds before comparing. */
static int64_t rr_target_normalize_end_ts(int64_t end_ts) {
    if (end_ts >= 1000000000LL && end_ts < 1000000000000LL)
        return end_ts * 1000LL;
    return end_ts;
}

static void rr_target_consider_end_ts(RR_TARGET_STATE* result, int64_t end_ts,
                                      int64_t unix_ms, uint32_t source) {
    end_ts = rr_target_normalize_end_ts(end_ts);
    if (!result->down_known || end_ts > result->end_ts) {
        result->end_ts = end_ts;
        result->end_ts_source = source;
    }
    result->down_known = 1;
    result->down_sources |= source;
    if (end_ts > unix_ms &&
        (uint64_t)end_ts - (uint64_t)unix_ms > 1000u &&
        (uint64_t)end_ts - (uint64_t)unix_ms < 600000u)
        result->down = 1;
}

static RR_TARGET_STATE rr_target_state(uint64_t character, int64_t unix_ms,
                                        const RR_TARGET_STATE_IO* io) {
    RR_TARGET_STATE result = {0};
    if (!character || !io || !io->pointer || !io->is_type || !io->read ||
        !io->is_type(character, "BattleCharacterModel")) return result;
    if (unix_ms <= 0) return result;

    /* BattleCharacterData.CommonData has independent KnockoutEndTs and
     * KnockdownEndTs fields. Reading only StateModel._knockoutModel misses
     * ordinary knockdowns, which is why the menu checkbox previously appeared
     * to do nothing for those targets. */
    {
        uint64_t data = io->pointer(character + RR_BUILD_CHAR_DATA);
        if (data) {
            result.diag |= RR_DOWN_DIAG_DATA_PTR;
        }
        if (data && io->is_type(data, "BattleCharacterData")) {
            result.diag |= RR_DOWN_DIAG_DATA_TYPE;
            uint64_t common = io->pointer(data + RR_BUILD_DATA_COMMON);
            if (common) result.diag |= RR_DOWN_DIAG_COMMON_PTR;
            if (common && io->is_type(common, "BattleCharacterCommonData")) {
                result.diag |= RR_DOWN_DIAG_COMMON_TYPE;
                int64_t end_ts;
                uint64_t field = io->pointer(
                    common + RR_BUILD_COMMON_KNOCKOUT_END_TS);
                if (field) result.diag |= RR_DOWN_DIAG_KO_FIELD_PTR;
                if (rr_target_read_long(field, io, &end_ts)) {
                    result.diag |= RR_DOWN_DIAG_KO_LONG;
                    rr_target_consider_end_ts(&result, end_ts, unix_ms,
                        RR_DOWN_SOURCE_COMMON_KNOCKOUT);
                }
                field = io->pointer(
                    common + RR_BUILD_COMMON_KNOCKDOWN_END_TS);
                if (field) result.diag |= RR_DOWN_DIAG_KD_FIELD_PTR;
                if (rr_target_read_long(field, io, &end_ts)) {
                    result.diag |= RR_DOWN_DIAG_KD_LONG;
                    rr_target_consider_end_ts(&result, end_ts, unix_ms,
                        RR_DOWN_SOURCE_COMMON_KNOCKDOWN);
                }
            }
        }
    }

    /* StateModel can still report death and supplies a legacy knockout
     * timestamp when the common-data fields are unavailable. */
    {
        uint64_t state = io->pointer(character + RR_BUILD_CHAR_STATE);
        if (state) result.diag |= RR_DOWN_DIAG_STATE_PTR;
        if (state && io->is_type(state, "BattleCharacterStateModel")) {
            result.diag |= RR_DOWN_DIAG_STATE_TYPE;
            uint64_t model = io->pointer(state + 0x10);
            if (model && io->is_type(model, "PrimitiveModel`1")) {
                uint64_t data = io->pointer(model + 0x10);
                unsigned char value;
                if (data && io->is_type(data, "BoolData") &&
                    io->read(data + 0x18, &value, 1) && value <= 1) {
                    result.diag |= RR_DOWN_DIAG_DEAD_READ;
                    result.dead_known = 1;
                    result.dead = value;
                }
            }
            uint64_t knockout = io->pointer(state + 0x30);
            if (knockout) result.diag |= RR_DOWN_DIAG_KO_MODEL_PTR;
            if (knockout && io->is_type(knockout, "KnockoutModel")) {
                result.diag |= RR_DOWN_DIAG_KO_MODEL_TYPE;
                int64_t end_ts;
                uint64_t field = io->pointer(knockout + 0x10);
                if (field) result.diag |= RR_DOWN_DIAG_STATE_KO_FIELD_PTR;
                if (rr_target_read_long(field, io, &end_ts)) {
                    result.diag |= RR_DOWN_DIAG_STATE_KO_LONG;
                    rr_target_consider_end_ts(&result, end_ts, unix_ms,
                        RR_DOWN_SOURCE_STATE_KNOCKOUT);
                }
            }
        }
    }
    return result;
}
#endif
