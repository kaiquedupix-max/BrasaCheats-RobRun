/* Mock-only tests: Unix timestamps, wrapper hops and fail-closed reads. */
#include <stdio.h>
#include <string.h>
#include "rr_target_state.h"
static int failures, wrong_state, wrong_long, wrong_common, read_fail, end_wrapper;
static int common_wrapper_depth, common_wrapper_cycle;
static unsigned char dead_byte;
static int64_t end_ts, common_knockout_end_ts, common_knockdown_end_ts;
static uint64_t pointer(uint64_t a) {
    if (a == 0x10000 + 0x1E8) return 0x20000;
    if (a == 0x10000 + 0x40) return 0xA0000;
    if (a == 0xA0000 + 0x20) return 0xB0000;
    if (a == 0xB0000 + 0x158 && common_wrapper_depth) return 0xE0000;
    if (a == 0xB0000 + 0x158) return 0xC0000;
    if (a == 0xB0000 + 0x188) return 0xD0000;
    if (a == 0xE0000 + 0x10)
        return common_wrapper_cycle ? 0xE0000 :
            common_wrapper_depth == 1 ? 0xC0000 : 0xF0000;
    if (a == 0xF0000 + 0x10)
        return common_wrapper_depth == 2 ? 0xC0000 : 0x110000;
    if (a == 0x110000 + 0x10)
        return common_wrapper_depth == 3 ? 0xC0000 : 0x120000;
    if (a == 0x120000 + 0x10) return 0xC0000;
    if (a == 0x20000 + 0x10) return 0x30000;
    if (a == 0x30000 + 0x10) return 0x40000;
    if (a == 0x20000 + 0x30) return 0x50000;
    if (a == 0x10000 + 0x298) return 0x50000;
    if (a == 0x50000 + 0x10) return end_wrapper ? 0x61000 : 0x60000;
    if (a == 0x61000 + 0x10) return 0x60000;
    return 0;
}
static int is_type(uint64_t p, const char* wanted) {
    const char* actual = "";
    switch (p) {
        case 0x10000: actual = "BattleCharacterModel"; break;
        case 0x20000: actual = wrong_state ? "OtherState" : "BattleCharacterStateModel"; break;
        case 0xA0000: actual = "BattleCharacterData"; break;
        case 0xB0000: actual = wrong_common ? "OtherCommon" : "BattleCharacterCommonData"; break;
        case 0x30000: actual = "PrimitiveModel`1"; break;
        case 0x40000: actual = "BoolData"; break;
        case 0x50000: actual = "KnockoutModel"; break;
        case 0x60000: actual = wrong_long ? "FloatData" : "LongData"; break;
        case 0xC0000: case 0xD0000: actual = "LongData"; break;
        case 0x61000: actual = "PrimitiveModel`1"; break;
        case 0xE0000: case 0xF0000: case 0x110000: case 0x120000:
            actual = "PrimitiveModel`1"; break;
    }
    return !strcmp(actual, wanted);
}
static int read_data(uint64_t a, void* out, size_t n) {
    if (read_fail) return 0;
    if (a == 0x40000 + 0x18 && n == 1) { memcpy(out, &dead_byte, n); return 1; }
    if (a == 0x60000 + 0x18 && n == 8) { memcpy(out, &end_ts, n); return 1; }
    if (a == 0xC0000 + 0x18 && n == 8) { memcpy(out, &common_knockout_end_ts, n); return 1; }
    if (a == 0xD0000 + 0x18 && n == 8) { memcpy(out, &common_knockdown_end_ts, n); return 1; }
    return 0;
}
#define CHECK(c, label) do { if (!(c)) { ++failures; printf("FAIL: %s\n", label); } } while (0)
int main(void) {
    RR_TARGET_STATE_IO io = {pointer, is_type, read_data};
    const int64_t now = 1795260000000LL;
    RR_TARGET_STATE s;
    common_knockout_end_ts = common_knockdown_end_ts = 0;
    end_ts = now + 1001;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.dead_known && !s.dead && s.down_known && s.down,
           "living knocked character identified by Unix timestamp");
    CHECK(s.end_ts == end_ts &&
          s.end_ts_source == RR_DOWN_SOURCE_STATE_KNOCKOUT &&
          s.down_sources == (RR_DOWN_SOURCE_COMMON_KNOCKOUT |
                             RR_DOWN_SOURCE_COMMON_KNOCKDOWN |
                             RR_DOWN_SOURCE_STATE_KNOCKOUT),
           "state diagnostics retain timestamp source and successful read sources");
    CHECK((s.diag & (RR_DOWN_DIAG_DATA_PTR | RR_DOWN_DIAG_DATA_TYPE |
                     RR_DOWN_DIAG_COMMON_PTR | RR_DOWN_DIAG_COMMON_TYPE |
                     RR_DOWN_DIAG_KO_LONG | RR_DOWN_DIAG_KD_LONG |
                     RR_DOWN_DIAG_STATE_TYPE |
                     RR_DOWN_DIAG_STATE_KO_LONG)) ==
          (RR_DOWN_DIAG_DATA_PTR | RR_DOWN_DIAG_DATA_TYPE |
           RR_DOWN_DIAG_COMMON_PTR | RR_DOWN_DIAG_COMMON_TYPE |
           RR_DOWN_DIAG_KO_LONG | RR_DOWN_DIAG_KD_LONG |
           RR_DOWN_DIAG_STATE_TYPE | RR_DOWN_DIAG_STATE_KO_LONG),
          "diagnostics record successful common-data and legacy routes");
    end_ts = 0;
    common_knockdown_end_ts = now + 5000;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && s.down && s.end_ts == common_knockdown_end_ts &&
          s.end_ts_source == RR_DOWN_SOURCE_COMMON_KNOCKDOWN,
           "common-data KnockdownEndTs excludes a knocked-down target");
    common_knockdown_end_ts = 0;
    common_knockout_end_ts = now + 5000;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && s.down && s.end_ts == common_knockout_end_ts &&
          s.end_ts_source == RR_DOWN_SOURCE_COMMON_KNOCKOUT,
           "common-data KnockoutEndTs excludes a knocked-out target");
    common_knockout_end_ts = 0;
    common_knockout_end_ts = now + 3000;
    common_wrapper_depth = 3;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && s.down &&
          s.end_ts_source == RR_DOWN_SOURCE_COMMON_KNOCKOUT &&
          (s.diag & RR_DOWN_DIAG_KO_LONG),
          "common timestamp resolves through three bounded model wrappers");
    common_wrapper_depth = 4;
    wrong_state = 1;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && !s.down &&
          !(s.down_sources & RR_DOWN_SOURCE_COMMON_KNOCKOUT) &&
          (s.diag & RR_DOWN_DIAG_KO_FIELD_PTR) &&
          !(s.diag & RR_DOWN_DIAG_KO_LONG),
          "wrapper depth beyond the bound is reported instead of accepted");
    common_wrapper_depth = 2;
    common_wrapper_cycle = 1;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && !s.down &&
          !(s.down_sources & RR_DOWN_SOURCE_COMMON_KNOCKOUT) &&
          (s.diag & RR_DOWN_DIAG_KO_FIELD_PTR) &&
          !(s.diag & RR_DOWN_DIAG_KO_LONG),
          "cyclic model wrappers terminate and remain untrusted");
    common_wrapper_depth = 0;
    common_wrapper_cycle = 0;
    wrong_state = 0;
    common_knockout_end_ts = 0;
    end_ts = now + 1001;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && s.down, "future end timestamp remains authoritative");
    end_ts = 1795260005LL;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && s.down && s.end_ts == end_ts * 1000LL,
          "Unix-seconds end timestamp is normalized to milliseconds");
    end_wrapper = 1;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && s.down, "wrapped LongData also resolves");
    end_wrapper = 0;
    end_ts = now + 1000;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && !s.down, "strict one-second threshold");
    end_ts = 0;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && !s.down, "cleared knockout becomes targetable");
    common_knockout_end_ts = now + 1500;
    common_knockdown_end_ts = now + 5000;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down && s.end_ts == common_knockdown_end_ts &&
          s.end_ts_source == RR_DOWN_SOURCE_COMMON_KNOCKDOWN &&
          (s.down_sources & RR_DOWN_SOURCE_COMMON_KNOCKOUT) &&
          (s.down_sources & RR_DOWN_SOURCE_COMMON_KNOCKDOWN),
          "newest of both common timestamps determines state and source");
    common_knockout_end_ts = common_knockdown_end_ts = 0;
    end_ts = 1767225600000LL;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && !s.down, "stale timestamp is targetable");
    dead_byte = 1;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.dead_known && s.dead && !s.down, "death flag independent of knockout");
    dead_byte = 2; end_ts = -1;
    s = rr_target_state(0x10000, now, &io);
    CHECK(!s.dead_known && s.down_known && !s.down,
          "invalid legacy values fall back to validated common timestamps");
    dead_byte = 0; end_ts = INT64_MAX;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && !s.down && s.end_ts == INT64_MAX,
          "implausible positive timestamp is bounded without overflow");
    wrong_long = 1;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && !s.down && s.dead_known,
          "invalid legacy timestamp falls back to validated common timestamps");
    wrong_long = 0; read_fail = 1;
    s = rr_target_state(0x10000, now, &io);
    CHECK(!s.down_known && !s.dead_known, "failed reads never invent a state");
    read_fail = 0; wrong_state = 1;
    common_knockdown_end_ts = now + 5000;
    s = rr_target_state(0x10000, now, &io);
    CHECK(s.down_known && s.down && !s.dead_known,
          "common knockdown flag works when the state-model chain is unavailable");
    common_knockdown_end_ts = 0;
    end_ts = 0;
    wrong_state = 1; wrong_common = 1;
    s = rr_target_state(0x10000, now, &io);
    CHECK(!s.down_known && !s.dead_known,
          "foreign common-data objects are rejected");
    CHECK((s.diag & (RR_DOWN_DIAG_DATA_PTR | RR_DOWN_DIAG_DATA_TYPE |
                     RR_DOWN_DIAG_COMMON_PTR | RR_DOWN_DIAG_COMMON_TYPE |
                     RR_DOWN_DIAG_STATE_PTR | RR_DOWN_DIAG_STATE_TYPE)) ==
          (RR_DOWN_DIAG_DATA_PTR | RR_DOWN_DIAG_DATA_TYPE |
           RR_DOWN_DIAG_COMMON_PTR | RR_DOWN_DIAG_STATE_PTR),
          "diagnostics isolate a rejected common-data class");
    wrong_state = 0; wrong_common = 0;
    s = rr_target_state(0x10000, 0, &io);
    CHECK(!s.down_known, "missing Unix clock does not interpret an epoch timestamp");
    printf("TARGET STATE TEST %s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures != 0;
}
