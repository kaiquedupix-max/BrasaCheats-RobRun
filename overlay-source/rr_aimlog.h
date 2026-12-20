/* rr_aimlog.h - Aim-assist diagnostic log.
 *
 * The loader copies the overlay into a per-run TEMP directory and deletes it on
 * exit, so a log written next to the module disappears before anyone can read
 * it. This one lives in LocalAppData and survives:
 *
 *   %LOCALAPPDATA%\BrasaCheats\RobRun\aimbot.log
 *   %LOCALAPPDATA%\BrasaCheats\RobRun\aimbot.1.log   (previous run, rotated)
 *
 * Every line is timestamped and flushed immediately so a crash or a kill still
 * leaves a usable tail. ASCII only: the file is read back on machines with a
 * different code page, and the overlay is built with /utf-8, which would
 * otherwise write multi-byte sequences that break plain editors.
 */
#ifndef RR_AIMLOG_H
#define RR_AIMLOG_H

#ifdef __cplusplus
extern "C" {
#endif

/* Open the log and write the session header. Safe to call twice; failures are
 * silent because a missing log must never stop the overlay. */
void aimlog_init(void);
void aimlog_shutdown(void);

/* 1 when lines are being written. */
int aimlog_enabled(void);

/* Full path as UTF-16 and as UTF-8, or NULL when unavailable. */
const wchar_t* aimlog_path_w(void);
const char* aimlog_path_a(void);

/* Timestamped line. Ignored when the log is not open, so callers do not need
 * to guard every call site. */
void aimlogf(const char* fmt, ...);

#ifdef __cplusplus
}
#endif
#endif /* RR_AIMLOG_H */
