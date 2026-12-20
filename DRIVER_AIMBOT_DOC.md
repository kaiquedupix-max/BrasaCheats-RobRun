# Driver & Aimbot — Technical Reference for Specialist

## 1. Architecture Overview

```
[ROB RUN.exe] ←── read-only memory read ───┐
                                            │
[brasamain.exe / overlay]  ←──────────────── rtcio kernel driver (nvvhci)
        │                                   │
        └── mouse move commands ────────────┘
              via MouClass injection (IOCTL)
```

The cheat is **fully external** - no DLL injection, no code inside the game process.
The driver does two things: (1) read game memory and (2) on builds that expose
the movement IOCTLs, inject mouse moves via MouClass. In the current overlay,
the aim tick queues movement to a dedicated worker and drains completions; the
configured `SendInput` fallback runs only after zero confirmed driver
consumption (or a refused queue), so an accepted driver move is not duplicated.

---

## 2. Kernel Driver (rtcio)

| Property | Value |
|----------|-------|
| Service name | `nvvhci` |
| Device path | `\Device\RtcIo` |
| Build ID in current handoff | unsigned RtcIo `4096`, ABI v3 (`tools/loader/nvvhci.sys`, loader gate `4096`); do not launch or install |
| Source build IDs | RtcIo ABI/overlay/loader agree on `4096` / ABI v3; legacy `shared/kdrv_shared.h` build `4093` is a separate protocol |
| Loader path | `nvvhci` demand-start service lifecycle; current unsigned candidate must not be launched or installed |

### 2.1 Memory Read IOCTLs

| IOCTL | Code | Purpose |
|-------|------|---------|
| `IOCTL_RTCIO_READ` | `0x841` | Copy N bytes from arbitrary kernel/user VA into overlay buffer |
| `IOCTL_RTCIO_BASE` | `0x842` | Get base address of a module by name |
| `IOCTL_RTCIO_MODULES` | `0x843` | Enumerate loaded modules |
| `IOCTL_RTCIO_REGISTER` | `0x844` | Register the target PID (game process) |
| `IOCTL_RTCIO_VERSION` | `0x845` | Query driver build ID |

Request/response struct: `KDRV_CMD` (4096 bytes, packed).  
Fields: `op`, `pid`, `src`, `dst`, `size`, `status`, `base`, `image_size`.

Memory reads are **read-only** — no writes to game memory at any point.

### 2.2 Mouse Injection IOCTLs

| IOCTL | Code | Purpose |
|-------|------|---------|
| `IOCTL_RTCIO_INJECT` | `0x847` | Inject via `MouseClassServiceCallback` (SERVICE path) |
| `IOCTL_RTCIO_INJECT_BUF` | `0x84B` | Inject via the class driver's input queue (BUFFERED path) |
| `IOCTL_RTCIO_QUEUE_CAP` | `0x84A` | Query whether the inject queue has capacity |
| `IOCTL_RTCIO_RESELECT` | `0x84D` | Tell the driver to re-scan for the MouClass hook |

Request struct: `RTCIO_INJECT` — contains up to 64 `MOUSE_INPUT_DATA` entries  
(`MOUSE_MOVE_RELATIVE`, `LastX`/`LastY` = dx/dy, no buttons).

---

## 3. Injection Path State Machine (overlay side)

```
state 0  = probing       (startup, or after an explicit path reset)
state 1  = INJECT_SERVICE confirmed working
state 2  = INJECT_BUFFERED confirmed working
state -1 = parked: ordinary transient failure retries after 300 ms;
           STATUS_NOT_FOUND waits for recovery; unsupported IOCTL uses 2 s
```

**Worker flow (`rr_mem.c: rr_drv_inject_moves_impl`):**

1. If parked, return refusal without IOCTL until the retry pause expires; then
   reset to probing.
2. If probing, try `IOCTL_RTCIO_INJECT` (SERVICE path).
   - `rc > 0` → state = 1, success.
   - `rc == NTSTATUS_NOT_SUPPORTED (0xC00000BB)` → state = -1 parked for 2 s; no doomed BUFFERED call is issued.
   - `STATUS_NOT_FOUND (0xC0000225)` → skip BUFFERED because it can block on the same stale MouClass target; hold movement only while worker-side `INVALIDATE` + ABI-v3/build-4096 `PROBE` recovery runs. Success resumes immediately; failed recovery uses a 300 ms retry.
   - Other SERVICE failures may fall through to BUFFERED in the same worker attempt.
3. While BUFFERED is active, SERVICE is re-probed every 2 s. A successful probe switches back to state 1 and returns; a failed probe is ignored and the call proceeds to BUFFERED.
4. BUFFERED: try `IOCTL_RTCIO_INJECT_BUF`.
   - `rc > 0` → state = 2, success.
   - `rc == 0` → queue momentarily consumed nothing; refusal without parking.
   - `rc == NTSTATUS_NOT_SUPPORTED` → park for 2 s.
   - Other transient NTSTATUS → park for 300 ms.
5. `aa_tick` queues RESELECT only on focus gain. Manual reopen is also dispatched to the worker.
6. The aim tick uses `rr_drv_queue_move()` and polls worker completions; it never issues an injection IOCTL synchronously. Only `consumed == 1` counts as driver delivery. Configured `SendInput` fallback occurs only after zero confirmed driver consumption. The synchronous API remains for diagnostics, recoil playback, and offline tests.

---

## 4. Aimbot Logic (rr_aim.c / rr_esp.c)

### 4.1 Configuration (from BR_Config)

| Field | Current value | Meaning |
|-------|---------------|---------|
| `aa_on` | toggle | aimbot enabled |
| `aa_key` | `0x02` (RMB) | hold key to activate |
| `aa_aim_cal` | `376` | 67.63 counts/degree (calibration) |
| `aa_smooth` | `4` | smoothing level 1–10 |
| `aa_fov_px` | `200` | FOV circle radius in pixels |
| `aa_bone` | enum 0–9 | target body group (head, chest, etc.) |
| `aa_dist` | int | max target distance |
| `aa_los_on` | bool | require line-of-sight before aiming |

### 4.2 Target Picking (`rr_aim_pick`)

Each game snapshot contains up to N `RR_PLAYER` entries.  
Pick scans all players and selects the one with the smallest screen-space distance² to crosshair that is:
- alive, valid, not local, not hidden
- within FOV circle (`dist² < fov_px²` or `< limit` when locked)
- within `aa_dist` metres
- passes relationship filter (civil/police/clan)
- optionally passes LOS check (`rr_los_check`)

Returns `RR_AIM_PICK { player, point (world), dx, dy (screen error) }`.

### 4.3 Servo (`rr_aim_step`)

**Response time formula:** `response_ms = 12 + 8 * smooth` → smooth=4 → 44 ms.

**Gain per tick:** `gain = 1 - exp(-dt / response_ms)`

**Scale (screen px → mouse counts):**
```
scale = (1080 / vh) * tan(fov * π/360) / tan(60° * π/360) * (cal / 100)
```
where `vh` = viewport height, `fov` = camera FOV in degrees, `cal = 376`.

**Per-axis limit:** `max(8, 32 * cal/100)` counts per tick (~120 counts at cal=376).

**Output:**
```
mx = aim_axis(dx * scale, gain, limit, &carry_x)
my = aim_axis(dy * scale, vertical_gain, limit, &carry_y)
```
`aim_axis` applies a 0.35-count dead zone, then rounds the filtered value to an integer, leaving the fraction in `carry` for the next tick.

### 4.4 Motion Prediction (`rr_aim_motion_point`)

If the target has been locked for ≥1 snapshot, the overlay estimates target velocity from the position change between snapshots and leads the aim point forward by `smoothing_lag + snapshot_age`. Speed is clamped to 0.2–20 m/s and lead is capped at 200 ms.

### 4.5 Injection (`aa_move_mouse`)

`aa_move_mouse()` delegates to `aa_move_mouse_counted()`, which drains worker
completions, preserves residual and displaced deltas as bounded carry, and queues
one proportional packet. The aim tick does not call the synchronous IOCTL API.

---

## 5. Historical Problem and 2026-12-15 Source Fix

> **Status:** this section preserves the earlier field diagnosis and is not the
> current behavior. The overlay source queues normal aim work to a dedicated
> worker, skips BUFFERED after SERVICE `STATUS_NOT_FOUND`, uses bounded
> backoff, queues `INVALIDATE` + ABI/build-checked `PROBE` after
> `STATUS_NOT_FOUND`, and credits delivery only from exact worker completions.
> `check_offsets.bat` covers the state machine with `inject_state_test.c`.
> This is offline verification only; the unsigned build-4096 candidate has not
> been launched or live-tested. Earlier signed build-4090/4091 crash findings
> remain unresolved, and this handoff must not be run.

### Symptom
Aimbot computes correct `mx` / `my` values (confirmed in `aimbot.log`) but **no mouse movement reaches the game**. The inject always fails.

### Evidence from logs

```
05:09:18.062 move id=636 mx=+5 my=+3 err=(5.4,2.6) path=0 firing=0
05:09:18.452 inject-fail dx=+5 dy=+4 path=0 total_fail=2274
05:12:37.334 reselect path=0 ok=0 reason=stuck
05:12:39.336 reselect path=0 ok=0 reason=stuck
```

- `move` lines appear at ~60 Hz — the aimbot is running and computing valid corrections.
- `inject-fail` rate matches move rate — every inject call fails.
- `path=0` permanently — inject path never advances past "probing".
- `reselect ok=0` — `IOCTL_RTCIO_RESELECT` itself returns failure.

### Root cause chain

1. `IOCTL_RTCIO_INJECT` → `NTSTATUS_NOT_FOUND (0xC0000225)`:  
   The driver responds that `MouseClassServiceCallback` (or the class device) is **not found**.  
   This means the driver has not successfully hooked into the mouse class stack.

2. `IOCTL_RTCIO_RESELECT` → fails (returns NTSTATUS error):  
   The overlay calls this IOCTL to tell the driver to re-scan for the MouClass hook.  
   The driver is either not implementing this correctly or the scan itself fails.

3. Result: inject path stays at 0 forever. No mouse moves are delivered.

### What is NOT broken

- Memory read: working (game data visible, 14–16 players, camera valid, ESP renders).
- Aimbot logic: working (target picked, servo computes correct counts, `move` lines in log).
- Focus detection: working (game recognized as foreground when active).
- Driver connection: working (overlay opens device, all read IOCTLs succeed).

### Question for the specialist

**Why does `IOCTL_RTCIO_INJECT` return `NTSTATUS_NOT_FOUND` and `IOCTL_RTCIO_RESELECT` fail?**

Expected driver behavior:
- `IOCTL_RTCIO_RESELECT`: scan the mouse object stack (`\Device\PointerClass0` or similar), locate `MouseClassServiceCallback`, store the pointer, return `STATUS_SUCCESS`.
- `IOCTL_RTCIO_INJECT`: call that stored callback with a `MOUSE_INPUT_DATA` packet, return consumed count > 0.

What we see: RESELECT fails → callback pointer never stored → INJECT returns NOT_FOUND.

Possible driver-side causes:
- The MouClass scan routine finds no `\Device\PointerClass*` objects (enumeration fails).
- The callback pointer is found but stored in a location that another driver unload/reload cleared.
- The signed driver build (4093/4094) has a regression in the RESELECT handler.
- The driver requires a specific initialization sequence before RESELECT can succeed (e.g., must be called from within a certain IRQL or after the mouse stack is fully enumerated by PnP).

---

## 6. File Map

| File | Role |
|------|------|
| `overlay-source/rr_mem.c` | All driver IOCTL calls (read + inject) |
| `overlay-source/rr_mem.h` | Public API: `rr_drv_inject_move`, `rr_drv_reselect`, etc. |
| `overlay-source/rr_esp.c` | `aa_tick` — aimbot loop, calls `rr_aim_pick` → `rr_aim_step` → `aa_move_mouse` |
| `overlay-source/rr_aim.c` | Pick + servo logic |
| `overlay-source/rr_aim.h` | Types: `RR_AIM_PICK`, `RR_AIM_STEER`, joint enums |
| `overlay-source/rr_aimlog.c` | Writes `%LOCALAPPDATA%\BrasaCheats\RobRun\aimbot.log` |
| `shared/kdrv_shared.h` | Shared IOCTL codes + `KDRV_CMD` struct (overlay ↔ driver) |

---

## 7. Log Locations

| Log | Path | Content |
|-----|------|---------|
| Aimbot | `%LOCALAPPDATA%\BrasaCheats\RobRun\aimbot.log` | gate / pick / move / inject / reselect |
| Hotkeys | `<deploy_dir>\hotkeys.log` | gate summary every 500ms |
| Status | `<deploy_dir>\status.log` | overlay PID, player count, camera state, snap rate |
| Weapon | `<deploy_dir>\weapon-diagnostic.log` | weapon feature state |

Deploy dir: `C:\Users\hook.sys\AppData\Local\Temp\BCS8855.tmp\recon\stage21\`
