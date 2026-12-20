# BrasaCheats RobRun — Aimbot & Driver Internals
**Version 1.0.153 | Build 4094**

---

## Table of Contents

1. [Architecture Overview](#1-architecture-overview)
2. [Kernel Driver — nvvhci.sys (RtcIo)](#2-kernel-driver--nvvhcisys-rtcio)
3. [Overlay Driver Transport — rr_mem.c](#3-overlay-driver-transport--rr_memc)
4. [Injection State Machine](#4-injection-state-machine)
5. [Mouse Injection Paths](#5-mouse-injection-paths)
6. [Aimbot Logic — rr_aim.c / rr_esp.c](#6-aimbot-logic--rr_aimc--rr_espc)
7. [Adaptive Calibration (aa_adapt_cal)](#7-adaptive-calibration-aa_adapt_cal)
8. [Configuration Fields](#8-configuration-fields)
9. [Log Format](#9-log-format)
10. [Known Failure Modes & Root Causes](#10-known-failure-modes--root-causes)
11. [Version History](#11-version-history)

---

## 1. Architecture Overview

```
┌─────────────────────────────────────────────────────────────┐
│  User mode (overlay process — rr_esp.c)                     │
│                                                             │
│   WM_INPUT ──► rr_drv_note_physical_input()                 │
│   hotkey   ──► toggle aimbot                                │
│   game read ──► rr_read() / rr_read_batch()                 │
│   aim tick  ──► rr_aim_pick() ──► rr_aim_step()             │
│                     │                                        │
│            rr_drv_queue_move()   ◄── aa_move_mouse()         │
│                     │                                        │
│            bounded latest-wins slot                          │
└─────────────────────┬───────────────────────────────────────┘
                      │
┌─────────────────────▼───────────────────────────────────────┐
│  Injection worker — serializes state and blocking IOCTLs     │
│            NtDeviceIoControlFile (METHOD_BUFFERED)            │
└─────────────────────────────────────────────────────────────┘
                        │  IOCTL_RTCIO_INJECT / INJECT_BUF
┌─────────────────────────────────────────────────────────────┐
│  Kernel candidate (nvvhci.sys / RtcIo build 4096, ABI v3)    │
│  Unsigned handoff artifact; not loaded or runtime-tested      │
│                                                             │
│   EvtIoDeviceControl                                        │
│     READ       ──► KeStackAttachProcess + MmCopyVirtualMemory│
│     MODULES    ──► walk PEB LDR list in target process      │
│     REGISTER   ──► add PID to 16-slot allowlist             │
│     INJECT     ──► MouseClassServiceCallback (synchronous)  │
│     INJECT_BUF ──► write MOUSE_INPUT_DATA to MouClass queue │
│     QUEUE_CAP  ──► return MouClass ring capacity            │
│     RESELECT   ──► re-probe MouClass device pointer         │
└─────────────────────────────────────────────────────────────┘
                       │  MouClass ring / service callback
┌─────────────────────────────────────────────────────────────┐
│  Windows kernel — mouhid.sys / kbdclass.sys / win32k.sys    │
│  Game: ROB RUN.exe (DirectInput / RawInput)                 │
└─────────────────────────────────────────────────────────────┘
```

**Tick invariant:** `aa_move_mouse()` only queues work and polls completions; it does not issue a synchronous MouClass IOCTL. A pending move may be displaced by a newer one, and the displaced delta is returned to carry. Driver delivery is credited only when the worker reports `consumed == 1`; configured `SendInput` fallback is attempted only after zero driver consumption.

---

## 2. Kernel Driver — nvvhci.sys (RtcIo)

### 2.1 Identity & Build

| Field | Value |
|-------|-------|
| Filename | `nvvhci.sys` |
| Device name | `\Device\RtcIo` |
| DOS alias | `\DosDevices\RtcIo` → `\\.\RtcIo` |
| Build ID | `4096` (checked via `IOCTL_RTCIO_VERSION` and ABI-v3 PROBE) |
| ABI | v3; `RTCIO_MOVE_IN` includes the caller build ID and is 40 bytes |
| Signing | Current handoff is unsigned; do not launch or install |

The build ID is exchanged on first open via `IOCTL_RTCIO_VERSION`:

```c
typedef struct {
    ULONG struct_size;
    ULONG build_id;      // must equal RTCIO_BUILD_ID (4096)
    char  text_sha256[65];
} RTCIO_VERSION_INFO;
```

The loader refuses to start the overlay unless the reported build ID matches
4096 and the ABI-v3 PROBE returns the expected ABI/build and a nonzero
generation. The driver also rejects a MOVE packet with the wrong `build_id`
before acquiring the cache resource.

### 2.2 IOCTL Set

All codes are `METHOD_BUFFERED / FILE_ANY_ACCESS`. The base device type is `FILE_DEVICE_UNKNOWN`. The control code formula is:

```c
CTL_CODE(FILE_DEVICE_UNKNOWN, function, METHOD_BUFFERED, FILE_ANY_ACCESS)
```

| Constant | Function | Purpose |
|----------|----------|---------|
| `IOCTL_RTCIO_READ`       | 0x841 | Read virtual memory from registered PID |
| `IOCTL_RTCIO_BASE`       | 0x842 | Get main module base address of registered PID |
| `IOCTL_RTCIO_MODULES`    | 0x843 | Enumerate up to 53 loaded modules of registered PID |
| `IOCTL_RTCIO_REGISTER`   | 0x844 | Add PID to 16-slot allowlist |
| `IOCTL_RTCIO_VERSION`    | 0x845 | Return `RTCIO_VERSION_INFO` |
| `IOCTL_RTCIO_INJECT`     | 0x847 | Synchronous MouClass service-callback inject |
| `IOCTL_RTCIO_QUEUE_CAP`  | 0x84A | Return MouClass ring capacity |
| `IOCTL_RTCIO_INJECT_BUF` | 0x84B | Write to MouClass input queue (async ring) |
| `IOCTL_RTCIO_RESELECT`   | 0x84D | Re-probe MouClass device pointer |

### 2.3 Packet Layout (RTCIO_CMD)

```c
#pragma pack(push, 1)
typedef struct {
    ULONG      op;           // operation code (echoes the IOCTL function)
    ULONG      pid;          // target PID for READ/MODULES/BASE/REGISTER
    ULONGLONG  src;          // source address for READ
    ULONGLONG  dst;          // destination (unused in METHOD_BUFFERED)
    ULONGLONG  size;         // byte count for READ
    LONG       status;       // NTSTATUS result from driver (not the IRP status)
    ULONGLONG  base;         // module base returned by IOCTL_RTCIO_BASE
    ULONGLONG  image_size;   // image size returned by IOCTL_RTCIO_BASE
    ULONG      status2;      // secondary result (module count for MODULES)
    unsigned char reserved[4040]; // READ data / module list / inject payload
} RTCIO_CMD;
#pragma pack(pop)
```

Total size is exactly 4096 bytes (one kernel page). The `reserved` field holds:
- For READ: up to 4040 bytes of copied virtual memory
- For MODULES: up to 53 × `RTCIO_MOD_ENTRY` structs
- For INJECT/INJECT_BUF: an `RTCIO_INJECT` payload (see §5)

### 2.4 MouClass Architecture

Windows mouse input flows: hardware interrupt → `mouhid.sys` / `i8042prt.sys` → **MouClass** (`mouclass.sys`) → `win32k.sys` → Raw Input.

The MouClass driver maintains:
- A **service callback** (`MouseClassServiceCallback`): synchronous, called by port drivers, copies `MOUSE_INPUT_DATA` into the class queue and completes any pending read IRP.
- An **input queue** (ring buffer): fixed-depth ring of `MOUSE_INPUT_DATA` structs. Depth reported via `IOCTL_RTCIO_QUEUE_CAP` as `MaxEntries - 1` (the write-pointer slot is excluded).

**During DriverEntry**, `nvvhci.sys` locates the MouClass device object and stores a pointer to it. This pointer is what both inject IOCTLs use.

**MouClass pointer staleness** is a core failure mode. If the pointer becomes
invalid (USB mouse reconnect, device-stack churn, or power management), inject
IOCTLs can return `STATUS_NOT_FOUND (0xC0000225)`. The async client now queues
`INVALIDATE` + `PROBE` on the injection worker; closing and reopening the
user-mode handle is not part of that recovery. If the driver cannot re-resolve
MouClass, the probe reports failure rather than claiming recovery.

### 2.5 Signing Certificates

| Role | Thumbprint |
|------|-----------|
| Signer (leaf) | `1F33285626...` |
| Intermediate CA | `57534CCC...` |
| TSA root | `2C5D476F...` |
| Local TSA | `B5EC335F...` |

Stored in LocalMachine `Root`, `TrustedPublisher`, `CA` and CurrentUser `My` stores. Cleaning all four returns the machine to a "never ran this driver" state.

### 2.6 Loader Service Management

The loader (`loader.cpp`) manages the driver service (`nvvhci` → service name bound to the .sys image) via the Windows Service Control Manager:

1. `OpenSCManager` → `CreateService` or `OpenService`
2. `StartService` to load the driver
3. `ControlService(SERVICE_CONTROL_STOP)` to unload

**Error 4551 (`ERROR_DRIVER_FAILED_SLEEP`)**: After a stop, the old image may remain loaded in kernel memory (reference count > 0). `StartService` on the new image sees the name already resident and returns win32=4551. The loader handles this with a 5-second retry loop:

```cpp
if (start_error == ERROR_DRIVER_FAILED_SLEEP) {
    const DWORD deadline = GetTickCount() + 5000;
    do {
        Sleep(500);
        clear_stale_device_symlink();
        if (StartServiceW(service, 0, nullptr)) { start_error = 0; break; }
        start_error = GetLastError();
    } while (start_error == ERROR_DRIVER_FAILED_SLEEP && GetTickCount() < deadline);
}
```

---

## 3. Overlay Driver Transport — rr_mem.c

### 3.1 Device Open

```c
int rr_drv_open(void);    // opens \Device\RtcIo via NtCreateFile
void rr_drv_close(void);  // closes handle, resets all state
int rr_drv_ready(void);   // returns 1 if handle + NtDeviceIoControlFile are valid
```

Three open paths are tried in order:
1. `NtCreateFile(L"\\Device\\RtcIo")`
2. `NtCreateFile(L"\\??\\RtcIo")`
3. `CreateFileA("\\\\.\\RtcIo")` (Win32 alias, present while driver keeps `\DosDevices\RtcIo`)

`NtDeviceIoControlFile` is resolved from `ntdll.dll` at open time and cached in `g_pdioc`. All subsequent IOCTLs call it directly (not `DeviceIoControl`) to avoid the Win32 layer overhead.

**`rr_drv_close()`** resets all state: device handle, NtDIOC pointer, PID registration, inject path, all SM fields (via `sm_reset()`).

**`rr_drv_reopen()`** (manual button): calls `rr_drv_close()` then `rr_drv_open()`. Clears `g_not_found_streak`. Used by the "Rearmar driver" button in the menu. This does **not** restart the kernel service — it only reopens the user-mode file handle, which does not cause the driver to re-probe MouClass. It is useful after a service restart performed externally (e.g., by the loader).

### 3.2 Low-Level IOCTL Wrapper

```c
static long drv_cmd(ULONG code, RTCIO_CMD* cmd);
```

Sends `cmd` as both input and output buffer (METHOD_BUFFERED: kernel copies in, processes, copies out). Returns the operation status as a signed NTSTATUS:
- If the IRP status is negative: returns that
- Else if `ios.Status` is negative: returns that
- Else: returns `cmd->status` (the driver's own result field)

Negative values are stored in `g_last_error` (accessible via `rr_drv_last_error()`).

### 3.3 Read Operations

```c
int rr_read(uint64_t addr, void* out, size_t n);
int rr_read_batch(RR_RD_REQ* items, int n);
```

**`rr_read`**: validates address range (`0x10000 .. 0x7FFFFFFF0000`), then calls `read_range` which chunks at 4040 bytes per IOCTL. The PID must be registered first (see `ensure_registered`).

**`rr_read_batch`**: merges contiguous items into one range read (scratch buffer), then splits back into caller destinations. Minimum IOCTL count for page runs. Up to 64 items per batch, 4 MiB scratch cap.

**Thread safety**: `g_ok` is `__declspec(thread)` — per-thread status, not shared. The lock (`g_lock`) protects the process handle and probe-miss cache. Multiple threads can read concurrently.

### 3.4 Module Enumeration

**Primary path**: `IOCTL_RTCIO_MODULES` — driver walks the PEB LDR list under `KeStackAttachProcess`, returns up to 53 `RTCIO_MOD_ENTRY` structs.

**Fallback (> 53 modules)**: `peb_module()` walks the LDR list from user mode via `rr_read()`, using fixed PEB/LDR/entry offsets for x64 Windows:
- PEB+0x18: `Ldr`
- LDR+0x10: `InLoadOrderModuleList` head
- Entry+0x30: `DllBase`, Entry+0x40: `SizeOfImage`
- Entry+0x58: `BaseDllName` (UNICODE_STRING), Entry+0x60: buffer pointer

### 3.5 Region Query

The driver has no region operation. `rr_query_region()` tries `VirtualQueryEx` on a `PROCESS_QUERY_LIMITED_INFORMATION` handle first. If that fails (anticheat stripping rights), it falls back to a page-granular readability probe via `rr_read()`, skipping 1 MiB ahead on a miss to avoid IOCTL-per-page cost.

---

## 4. Injection State Machine

The state machine (`INJ_SM`) tracks driver health and controls retry timing. It is the **primary mechanism** that allows the aimbot to recover after a MouClass pointer failure.

### 4.1 States

```
UNPROBED → VERIFIED ←→ DEGRADED → DEAD → REARMING → VERIFIED
                                              ↑
                                   (backoff timer expires)
NO_DRIVER  (terminal for NOT_SUPPORTED; re-arms on refocus)
```

| State | Meaning | What happens |
|-------|---------|--------------|
| `INJ_UNPROBED` (0) | No inject attempt yet | Transitions to VERIFIED after 3 consecutive successes |
| `INJ_VERIFIED` (1) | Driver healthy | Normal operation |
| `INJ_DEGRADED` (2) | 3+ consecutive failures | Still attempts; next 5 failures → DEAD |
| `INJ_DEAD` (3) | 5+ failures from DEGRADED/REARMING | Inject suspended; waits for backoff timer |
| `INJ_REARMING` (4) | Backoff elapsed or refocus event | Trying to recover; 3 successes → VERIFIED |
| `INJ_NO_DRIVER` (5) | NOT_SUPPORTED (IOCTL unknown to driver) | Quiet refuse; re-arms on refocus (not on NOT_FOUND) |

**NO_DRIVER is NOT triggered by STATUS_NOT_FOUND.** NOT_FOUND uses `sm_note_failure()` → DEGRADED → DEAD → REARMING cycle, which is recoverable.

### 4.2 Transition Thresholds

```c
#define BACKOFF_BASE_MS  250u   // initial DEAD→REARMING wait; doubles each DEAD entry, capped at 8000ms
```

- `VERIFIED` → `DEGRADED`: `fail_streak >= 3`
- `DEGRADED/REARMING` → `DEAD`: `fail_streak >= 5` (after streak reset at DEAD entry)
- `DEAD` → `REARMING`: `(now - dead_at) >= backoff_ms` and not paused
- Any → `VERIFIED`: `ok_streak >= 3` **or** `state == REARMING && ok_streak >= 1`

### 4.3 sm_note_failure()

```c
static void sm_note_failure(void) {
    if (g_inj_dev.paused) return;        // frozen while unfocused
    if ((DWORD)(now - g_drv_phys_at) < 100u) return; // physical input collision guard
    // fail_streak decay: if >1s since last failure, reset streak
    if (g_sm_fail_streak > 0 && (now - g_sm_last_fail_ms) > 1000u) {
        g_sm_fail_streak = 0;
    }
    g_sm_fail_streak++;
    // apply thresholds ...
}
```

**Fail-streak decay** prevents physical mouse movement from killing the state machine. If the previous failure was more than 1 second ago, the streak resets before counting the new failure. This is critical because concurrent physical input causes transient IOCTL errors that resolve in milliseconds.

**Physical input guard** (`g_drv_phys_at`): `rr_drv_note_physical_input()` is called from `WM_INPUT` on `MOUSE_MOVE_RELATIVE` events. `sm_note_failure()` skips the penalty entirely within 100ms of physical input.

### 4.4 Pause/Unfocus Behavior

```c
void rr_drv_set_inject_focused(int focused);
```

**On unfocus** (`focused=0`):
- `g_inj_dev.paused = 1` — freeze fail streak and backoff timer
- `g_sm_fail_streak = 0` — clear accumulated failures

**On refocus** (`focused=1`):
- `g_inj_dev.paused = 0`
- `g_inj_dev.local_pending = 0` — discard stale queue occupancy
- If state is DEAD, REARMING, DEGRADED, or NO_DRIVER → force `INJ_REARMING` with fresh `BACKOFF_BASE_MS`
- For NO_DRIVER specifically: also closes and reopens the device handle (picks up a reinstalled driver)

This means the aimbot automatically attempts recovery every time the player alt-tabs back in.

---

## 5. Mouse Injection Paths

### 5.1 Packet Structures

```c
typedef struct {
    INT32 dx;        // relative X movement (counts)
    INT32 dy;        // relative Y movement (counts)
    ULONG reserved;
} RTCIO_MOVE;

typedef struct {
    ULONG       requested_count;  // how many moves the caller wants delivered
    ULONG       consumed;         // how many the driver actually delivered (output)
    ULONG       free_capacity;    // remaining ring slots after delivery (output)
    RTCIO_MOVE  moves[64];        // up to 64 moves per IOCTL
} RTCIO_INJECT;
```

The driver copies `dx/dy` into `MOUSE_INPUT_DATA.LastX/LastY` with `MOUSE_MOVE_RELATIVE` flag set.

### 5.2 Path Selection

`g_inject_path` values:
- `-1`: **parked** — transient failure waits `g_inject_retry_pause` ms;
  NOT_FOUND waits only while INVALIDATE + PROBE recovery is in flight
- `0`: **unset** → immediately set to `INJECT_SERVICE (1)` on first attempt
- `1`: **INJECT_SERVICE** — synchronous service callback (preferred)
- `2`: **INJECT_BUFFERED** — async ring queue

The normal aim tick calls `rr_drv_queue_move()` and drains worker completions
with `rr_drv_drain_results()`; it never waits for either
injection IOCTL. One worker serializes the existing path state machine; its
pending slot holds at most one unstarted move and returns any displaced move
for carry accounting. The synchronous injection API remains for explicit
diagnostics, the separate recoil worker, and offline tests. Focus-gain RESELECT
is queued on the same worker. A move returning `STATUS_NOT_FOUND` also queues a
recovery job; that worker sends `IOCTL_RTCIO_INVALIDATE` then
`IOCTL_RTCIO_PROBE`, and accepts recovery only when ABI 3, build 4096, and a
nonzero generation are returned.

**Preference order**: SERVICE is tried first on an unset path. If SERVICE
returns NOT_SUPPORTED, the reliability state enters NO_DRIVER. If on BUFFERED,
SERVICE is re-tried every 2 seconds.

### 5.3 INJECT_SERVICE (Path 1)

Calls `IOCTL_RTCIO_INJECT`. The driver calls `MouseClassServiceCallback` synchronously:
- Returns consumed count (> 0) on success
- Returns `NTSTATUS_NOT_SUPPORTED (0xC00000BB)` if the driver build doesn't support it → `sm_note_no_driver()` → NO_DRIVER state
- Returns `NTSTATUS_NOT_FOUND (0xC0000225)` if MouClass pointer is stale → **go to `handle_not_found`** (skip BUFFERED call to save 600ms freeze)

**Critical optimization**: When SERVICE returns NOT_FOUND, the code jumps directly to `handle_not_found` **without attempting BUFFERED**. BUFFERED would also block ~600ms and return the same error. Skipping it halves the freeze duration per event.

### 5.4 INJECT_BUFFERED (Path 2)

Calls `IOCTL_RTCIO_INJECT_BUF`. The driver writes packets into the MouClass ring:
- Returns consumed count on success; also returns `free_capacity` (used for queue occupancy)
- Returns `0` if driver responded but delivered nothing (ring full) — treated as backpressure, NOT a transport failure. Does **not** penalize the state machine.
- Returns `NTSTATUS_DEVICE_BUSY (0x80000011)` if spinlock contended — carry accumulates in caller, no SM penalty

### 5.5 Queue Occupancy (Backpressure)

```c
#define QUEUE_WINDOW 8  // max acceptable pending items
```

After each successful BUFFERED inject, occupancy is computed:

```c
ULONG occupancy = total_cap - free_cap;
g_inj_dev.local_pending = (int)occupancy;
```

`g_inj_total_cap` is populated by `rr_drv_inject_probe()` via `IOCTL_RTCIO_QUEUE_CAP`. The initial value is 64 (conservative floor). If `local_pending >= QUEUE_WINDOW (8)`, the inject is skipped (coalesced into carry for next frame).

### 5.6 handle_not_found (STATUS_NOT_FOUND)

```c
handle_not_found:
    g_not_found_streak++;
    inject_park(now, 0);
    InterlockedExchange(&g_inject_wait_recovery, 1);
    sm_note_failure();
    // Worker queues INVALIDATE, then ABI/build-checked PROBE.
```

- **No timed NOT_FOUND backoff**: movement is refused while recovery is pending.
- **Worker recovery**: async aim transport queues `INVALIDATE` + `PROBE` after
  the failed move; the probe checks ABI 3/build 4096 before considering recovery.
- **Successful recovery**: clears the hold and resets the path immediately so
  the next move can retry without waiting 2 seconds.
- **Failed/unqueueable recovery**: uses the bounded 300 ms transient retry.
- **sm_note_failure**: advances state toward DEAD, then REARMING recovers automatically
- **NO_DRIVER is NOT triggered**: `g_not_found_streak` is diagnostic only; it does not permanently kill injection

**Recovery path**: After enough NOT_FOUND hits, fail_streak reaches DEGRADED → DEAD. Backoff timer (250ms, doubling to 8s max) elapses → REARMING → attempts inject → if MouClass reconnected (USB reconnect, driver reload) the inject succeeds → VERIFIED.

### 5.7 inject_park()

```c
static void inject_park(DWORD now, DWORD pause_ms) {
    inject_note_path(-1);       // set g_inject_path = -1
    g_inject_capable = 0;
    g_inject_retry_at = now;
    g_inject_retry_pause = pause_ms;
}
```

While parked, `rr_drv_inject_moves()` returns 0 immediately without calling any IOCTL. Unparks when `(now - retry_at) >= retry_pause`.

### 5.8 Telemetry & Statistics

`rr_drv_inject_stat(RR_INJECT_STAT* out)` returns:

| Field | Meaning |
|-------|---------|
| `path` | Current inject path (-1/0/1/2) |
| `capable` | -1 unknown, 0 unavailable, 1 queue ready |
| `service_rc` | Last NTSTATUS from SERVICE path |
| `buffered_rc` | Last NTSTATUS from BUFFERED path |
| `attempts` | Total inject call count |
| `delivered` | Total moves successfully delivered |
| `refused` | Total refused (parked, backpressure, SM dead) |
| `refused_busy` | Subset refused due to DEVICE_BUSY specifically |
| `switches` | Number of times path changed |
| `inj_state` | Current INJ_SM state (0-5) |
| `fail_streak` | Current fail streak count |
| `backoff_ms` | Current DEAD backoff duration |
| `coalesced` | Frames skipped by backpressure |

---

## 6. Aimbot Logic — rr_aim.c / rr_esp.c

### 6.1 High-Level Flow Per Frame

```
rr_esp.c (aim tick, ~60 Hz):
  1. Snapshot: g_buf[front] contains current player list + camera
  2. rr_aim_pick()      — select best target + bone point
  3. rr_aim_step()      — convert pixel error → mouse counts
  4. aa_move_mouse()    — apply carry, split into packets, call rr_drv_inject_moves()
  5. aimlogf()          — periodic telemetry line to aim log
```

### 6.2 Target Selection — rr_aim_pick()

```c
RR_AIM_PICK rr_aim_pick(
    const RR_PLAYER* players, int count,
    const RR_CAMERA* camera,
    int width, int height,
    const BR_Config* config,
    uint64_t locked_addr, int32_t locked_id,
    int (*clear)(RR_V3, RR_V3));
```

**Returns** `RR_AIM_PICK { player, point (world), dx, dy (pixel offset from centre) }`.

**Selection pipeline** (per player):

1. **Lock filter**: if `locked_addr != 0`, skip all players except the locked one
2. **Validity checks**: skip invalid, vehicle, loot, local, hidden
3. **Dead/down checks**: skip dead or zero-health; optionally skip knocked
4. **Role filter**: optionally skip civilian/hubber/cop
5. **Friend exclusion**: skip players in the friend list
6. **Relationship filter**: `rr_relationship_allowed()` — clan/police flags
7. **Distance filter**: `config->aa_dist` in units × 100
8. **Bone point acquisition** (`aim_pick_point_for_player`):
   - Iterates over enabled hitbox joints (`config->aa_hitboxes` bitmask)
   - For each joint: `rr_aim_joint_point()` → world position → `game_w2s()` → screen position
   - **FOV test (pixel mode)**: `dist² <= radius²` where `radius = aa_fov_px` (default 80px)
   - **FOV test (angle mode)**: `aim_angle_from_fwd()` returns angle in degrees; must be `<= aa_fov_deg` (default 32°). On locked target: `<= aa_fov_deg × 1.5` (looser)
   - **LOS check** (optional): `clear(camera.pos, point)` via `rr_los`
   - Random joint selection from valid candidates; prefer remembered joint for stability
9. **Priority**: `config->aa_closest_first ? player.dist : screen_dist²`

**`aim_angle_from_fwd()`** (Item 7):
```
angle = acos(dot(to_target_normalized, camera_forward_normalized)) * (180/π)
```
Returns 180° when camera forward magnitude < 0.1 (degenerate).

### 6.3 Bone/Joint System

**19 joints** (`RR_AIM_JOINT_COUNT = 19`):

| Index | Joint Name | Rig Bone | Group |
|-------|-----------|----------|-------|
| 0 | Hips | M_SPINE_1_JNT | PELVIS |
| 1 | Left Shoulder | L_ARM_0_JNT | — |
| 2 | Chest | M_SPINE_3_JNT | CHEST |
| 3 | Neck | M_NECK_JNT | NECK |
| 4 | Head | M_HEAD_1_JNT | HEAD |
| 5 | Spine | M_SPINE_2_JNT | CHEST |
| 6 | Left Elbow | L_ARM_1_JNT | — |
| 7 | Left Hand | L_ARM_3_JNT | — |
| 8 | Right Elbow | R_ARM_1_JNT | — |
| 9 | Right Hand | R_ARM_3_JNT | — |
| 10 | Right Shoulder | R_ARM_0_JNT | — |
| 11 | Left Hip | L_LEG_1_JNT | — |
| 12 | Left Knee | L_LEG_2_JNT | — |
| 13 | Left Ankle | L_LEG_3_JNT | — |
| 14 | Left Foot | L_FOOT_1_JNT | — |
| 15 | Right Hip | R_LEG_1_JNT | — |
| 16 | Right Knee | R_LEG_2_JNT | — |
| 17 | Right Ankle | R_LEG_3_JNT | — |
| 18 | Right Foot | R_FOOT_1_JNT | — |

For `full_rig` players: bone positions come directly from `p->bone[rig_bone][0..2]` (world coordinates). For non-full-rig: falls back to group_point using mesh anchor or height estimate.

**`rr_aim_joint_point()`** validation: requires `point - player.pos` magnitude < 6m. Points further away than 6 metres from the player's root are rejected (NaN/garbage detector).

### 6.4 Servo — rr_aim_step()

```c
void rr_aim_step(RR_AIM_STEER* state, float dx, float dy,
                 float fov, int height, int smooth, int cal,
                 unsigned elapsed_ms, int firing,
                 int* mx, int* my);
```

**Inputs**:
- `dx, dy`: pixel offset from screen centre to target bone point
- `fov`: current vertical FOV in degrees
- `height`: screen height in pixels
- `smooth`: 0..100 smoothing level
- `cal`: calibration in counts-per-reference-pixel × 500
- `elapsed_ms`: time since last call
- `firing`: 1 if shooting (tightens vertical gain)

**Step 1 — Error normalization to reference view**:
```
scale = (1080 / height) × (tan(fov × π/360) / tan(30°))
      × (cal / 500)
```
This maps pixel error to counts on a hypothetical 1080p / 60° reference screen. The `tan` ratio converts between different FOVs. The `cal/500` factor converts from the internal unit (500 = 1 count per reference pixel) to actual counts.

`tan(30°) = 0.57735027` is the half-tangent of a 60° reference FOV.

**Step 2 — Response time constant**:
```c
float aim_response_ms(int smooth) {
    if (smooth <= 0) return 0.0f;
    return 4.0f + 0.4f * min(smooth, 100);
}
// smooth=0 → direct (no smoothing)
// smooth=10 → 8ms time constant
// smooth=100 → 44ms time constant
```

**Step 3 — Exponential gain**:
```
dt = min(elapsed_ms, 24)   // cap at 24ms to prevent large jumps on lag spikes
gain = 1 - exp(-dt / response_ms)
// smooth=0 → gain=1.0 (full correction each frame)
// smooth=10, dt=16ms → gain = 1 - exp(-16/8) ≈ 0.865
```

Vertical gain is tighter when firing:
```
vertical_gain = 1 - exp(-dt / (response_ms × 0.8))
```

**Step 4 — Per-axis step** (`aim_axis`):
```c
static int aim_axis(float error, float gain, float limit, float* carry) {
    if (fabsf(error) < 0.75f) { *carry = 0; return 0; }  // deadzone
    if (error * *carry < 0.0f) *carry = 0;               // carry sign mismatch reset
    float step = clamp(error * gain + *carry, -limit, limit);
    int counts = (int)step;      // truncate toward zero
    *carry = step - counts;      // fractional remainder for next frame
    return counts;
}
```

Deadzone: errors < 0.75 normalized pixel → no output, carry reset.
Carry: fractional counts accumulate across frames so sub-count errors are not lost.
Limit: `max(8, (smooth<=0 ? 512 : 128) × calib)`, capped at 900 counts. This prevents overshooting.

**Step 5 — Output**: `*mx = aim_axis(dx × scale, gain, limit, &carry_x)`, same for y.

### 6.5 Motion Prediction — rr_aim_motion_point()

```c
int rr_aim_motion_point(RR_V3 point, RR_V3 position, RR_V3 previous,
                        unsigned sample_ms, unsigned age_ms, int smooth,
                        float dist_m, RR_V3* out);
```

Estimates where the target bone will be when the shot arrives. Uses current-frame and previous-frame root positions to compute velocity, then leads by `smoothing_delay + snapshot_age` seconds:

```
velocity = (position_now - position_prev) / sample_ms × 1000  (m/s)
lead_time = min(0.065s, (aim_response_ms(smooth) + age_ms) × 0.001s)
lead_time = min(lead_time, 0.55 / speed)  // prevent fling on direction change
out = point + velocity × lead_time
```

Validity gates: `sample_ms` in [4, 80], `age_ms` ≤ 50, speed in [0.35, 12.0] m/s. Outside these → no prediction (use raw point).

### 6.6 Physical Input Suppression (PHYS_CONSEC_MAX)

```c
#define PHYS_CONSEC_MAX 2   // was 8 before fix in 1.0.153
```

When a physical `WM_INPUT MOUSE_MOVE_RELATIVE` arrives, the overlay suppresses aimbot output for up to `PHYS_CONSEC_MAX` consecutive frames. This prevents fighting with the user's own mouse movement. At PHYS_CONSEC_MAX=2 (the current value), aimbot resumes after ~2 frames (~33ms at 60Hz), so throttling is minimal.

At the old value of 8, aimbot was throttled to ~7 fps during any mouse movement. This was the cause of the "aimbot pulls then freezes" symptom.

---

## 7. Adaptive Calibration (aa_adapt_cal)

The overlay measures the actual camera-pixels-per-count ratio to stay accurate across different mouse DPI settings and in-game sensitivity values.

### 7.1 Calibration Unit

`cal` is stored in **counts-per-reference-pixel × 500**. At cal=500: 1 mouse count produces 1 pixel of aim movement at 1080p / 60° FOV. At cal=750: 1 count produces 1.5 pixels (lower DPI or sensitivity).

Initial value: `500 × 800 / aa_dpi` where `aa_dpi` is the user's configured mouse DPI (default 800). So at 800 DPI: cal=500. At 400 DPI: cal=1000. At 1600 DPI: cal=250.

### 7.2 Closed-Loop Measurement

The overlay sends a known dx/dy to the driver and observes the resulting camera angle change. The ratio of observed angle change to expected angle gives a correction factor applied to `cal`. This runs periodically (not every frame) and converges over several measurements.

---

## 8. Configuration Fields

Stored in `BR_Config` (from `menu_bridge.h`), persisted to disk. Key aimbot fields:

| Field | Type | Description |
|-------|------|-------------|
| `aa_enabled` | int | Master aimbot enable (hotkey toggle) |
| `aa_hitboxes` | uint32_t | Bitmask of enabled joints (19 bits, `RR_AIM_JOINT_ALL_MASK`) |
| `aa_fov_px` | int | Pixel-radius FOV for new-target acquisition (default 80) |
| `aa_fov_deg` | int | Angular FOV in degrees (default 32) |
| `aa_smooth` | int | Smoothing 0..100 (0=instant, higher=slower) |
| `aa_dpi` | int | Mouse DPI for initial calibration (default 800) |
| `aa_adapt_cal` | int | Live calibration value (counts × 500) |
| `aa_closest_first` | int | 0=sort by screen distance; 1=sort by world distance |
| `aa_ignore_party` | int | Skip same-party players |
| `aa_ignore_knocked` | int | Skip downed/knocked players |
| `aa_ignore_civilian` | int | Skip civilian/hubber/citizen roles |
| `aa_target_police` | int | Include cop role in targeting |
| `aa_target_clan` | int | Include same-clan members |
| `aa_dist` | int | Max targeting distance (units × 100; 0=unlimited) |
| `aa_los` | int | Enable line-of-sight check before locking |

---

## 9. Log Format

### 9.1 Aim Log

Written to `%APPDATA%\BrasaCheats\RobRun\aim.log` (or same directory as the overlay exe). Each line:

```
[timestamp_ms] <message>
```

Key log lines:

```
inject-fail ntstatus=0xC0000225(NOT_FOUND) path=1 streak=1 state=VERIFIED
```
MouClass pointer went stale. Injector parked for 2s, fail streak started.

```
sm-transition VERIFIED->DEGRADED streak=3
```
3 consecutive failures → DEGRADED.

```
sm-transition DEGRADED->DEAD backoff=500ms
```
5 more failures → DEAD. Backoff is 500ms (doubled from 250 base).

```
sm-decay streak-was=2 ms-since-last=1200 state=DEGRADED
```
Fail streak decayed because >1s since last failure.

```
inject-fail ntstatus=0xC00000BB(NOT_SUPPORTED) path=1 state=UNPROBED -> NO_DRIVER
```
Driver build doesn't support this IOCTL. Goes to NO_DRIVER (quiet mode).

```
manual-reopen: closing and reopening RtcIo device
manual-reopen: ok, state reset to UNPROBED
```
User pressed "Rearmar driver" button.

### 9.2 Writer Log (Overlay)

Written by the overlay's logging thread. Contains ESP, snapshot and frame-pacing telemetry. Location: `%APPDATA%\BrasaCheats\RobRun\overlay.log`.

---

## 10. Known Failure Modes & Root Causes

### 10.1 STATUS_NOT_FOUND (0xC0000225) — MouClass Pointer Stale

**Symptom**: Aimbot detects target (ESP visible) but mouse does not move. `aim.log` shows `inject-fail ntstatus=0xC0000225`.

**Root cause**: The MouClass device pointer stored in the driver during DriverEntry is no longer valid. Causes:
- USB mouse disconnected/reconnected (Windows enumerates a new device object)
- Game anticheat evicts mouse device stack
- Power management suspend/resume cycle

**What DOES NOT fix it**: Closing and reopening the user-mode handle. EvtFileCreate does not re-probe MouClass.

**Recovery attempt**: The async client queues `INVALIDATE` then `PROBE` on the
injection worker. If the MouClass context has reappeared, the probe re-resolves
and validates it without blocking the aim tick. The user-mode handle is not
closed as part of this recovery.

**How the system handles it**:
1. Inject returns NOT_FOUND → skip BUFFERED, park movement retries for 2s, and
   queue worker-side INVALIDATE + PROBE
2. A successful identity-checked PROBE refreshes the driver cache; subsequent
   moves retry after the park
3. Repeated failures still advance DEGRADED → DEAD → REARMING; NO_DRIVER is not
   triggered by NOT_FOUND

### 10.2 Mouse Freeze (600ms Stutter)

**Symptom**: Mouse freezes for ~600ms when aimbot engages. Worse during REARMING state.

**Root cause**: `NtDeviceIoControlFile` with METHOD_BUFFERED on a stale MouClass pointer blocks in the driver for ~600ms per call before returning NOT_FOUND. In REARMING, two inject calls per retry (SERVICE + BUFFERED) × every 300ms = continuous freeze.

**Fixes applied**:
1. 2000ms park between NOT_FOUND move retries (reduces call frequency)
2. SERVICE early-exit: when SERVICE returns NOT_FOUND, skip the BUFFERED call entirely (saves one 600ms call per event)
3. Async recovery queues INVALIDATE + ABI/build-checked PROBE on the injection worker

### 10.3 Aimbot Permanently Dead (Pre-1.0.153 Regression)

**Symptom**: Aimbot never works at all. No movement even on fresh game start. `aim.log` shows immediate NO_DRIVER after first inject attempt.

**Root cause (1.0.150-1.0.151)**: Auto-reopen on first NOT_FOUND (streak==1) was added. After reopen, state reset to UNPROBED. Next inject → NOT_FOUND again. `g_drv_reopens=1` → no more auto-reopen. After 3 total NOT_FOUND hits → permanent NO_DRIVER. SendInput fallback doesn't work (game uses DirectInput). Aimbot permanently dead.

**Historical fix (1.0.153, superseded by the current source handoff)**: Removed
auto-reopen on NOT_FOUND and permanent NO_DRIVER on repeated failures. The
current handoff retains that state-machine behavior and additionally queues
worker-side INVALIDATE + ABI/build-checked PROBE after NOT_FOUND.

### 10.4 Loader Error 4551 (ERROR_DRIVER_FAILED_SLEEP)

**Symptom**: Loader fails to start driver with win32=4551. Log shows `expected_build=4093, StartService failed win32=4551`.

**Root cause**: After `ControlService(STOP)`, the old driver image may remain in kernel memory (reference count > 0 from other handles). `StartService` on the same service name returns 4551 (`ERROR_DRIVER_FAILED_SLEEP` = "image still loaded").

**Fix**: 5-second retry loop with 500ms sleep between attempts. Each retry also calls `clear_stale_device_symlink()` to remove any dangling device symlink.

### 10.5 ESP Flickers When Aimbot Key Pressed

**Symptom**: ESP blinks on/off when the aimbot toggle hotkey is pressed.

**Root cause**: The aimbot toggle causes a window repaint. The ESP render loop temporarily shows a blank frame. Not a functional bug — cosmetic flicker only.

### 10.6 Aimbot Throttled During Mouse Movement (Pre-1.0.153)

**Symptom**: Aimbot fires at ~7fps during any mouse movement; misses fast-moving targets.

**Root cause**: `PHYS_CONSEC_MAX=8` was suppressing aimbot for 8 frames after every physical mouse input. At 60Hz this is ~133ms of suppression per WM_INPUT event.

**Fix**: `PHYS_CONSEC_MAX=2` → aimbot resumes after ~33ms (~2 frames). Physical mouse still takes priority, but aimbot rejoins almost immediately.

### 10.7 PID Allowlist Full (ACCESS_DENIED)

**Symptom**: After many game restarts, driver returns `0xC0000022 (ACCESS_DENIED)` on every read. All ESP data disappears.

**Root cause**: The driver's PID allowlist holds 16 entries per service lifetime. The game is restarted (new PID each time). The old PIDs are never removed. After 16 unique PIDs, all subsequent `REGISTER` calls fail. The allowlist has no removal operation.

**Fix**: Restart the driver service. This resets the allowlist.

---

## 11. Version History

| Version | Key Changes |
|---------|-------------|
| Current source handoff (v1.0.158) | RTCIO build 4096 / ABI 3; `MOVE_IN.build_id` gate; aim uses queue + completion drain. NOT_FOUND skips BUFFERED, queues INVALIDATE + PROBE, and has no timed 2 s movement backoff. Successful recovery resumes immediately; failure retries after 300 ms. |
| 1.0.151 | (Regression) Added auto close+reopen on first NOT_FOUND. Caused aimbot to permanently die on first NOT_FOUND during REARMING. |
| 1.0.150 | Added `g_drv_reopens` counter to limit auto-reopen attempts. Combined with 1.0.151 logic → permanent NO_DRIVER after 3 hits. |
| 1.0.149 | Added "Rearmar driver" button in Configurações tab. Driver state indicator (VERIFIED/DEGRADED/DEAD/REARMING/NO_DRIVER) in menu header. Added `rr_drv_reopen()` / `rr_drv_note_physical_input()` declarations to rr_mem.h. |
| ~1.0.146 | Fail-streak decay (1s window) introduced to prevent physical mouse input from tripping DEAD. Backpressure fix: ring-full (rc=0) no longer penalizes state machine. |
| ~1.0.140 | SERVICE early-exit on NOT_FOUND (skip BUFFERED to save 600ms freeze). inject_park duration increased from 300ms to 2000ms on NOT_FOUND. |
| ~1.0.130 | INJECT_BUFFERED path added alongside INJECT_SERVICE. QUEUE_CAP probe for occupancy-based backpressure. |
| ~1.0.120 | Reliability state machine (UNPROBED/VERIFIED/DEGRADED/DEAD/REARMING/NO_DRIVER) introduced. Replaced simple "fail 3 times → stop trying" logic. |
| ~1.0.100 | Adaptive calibration (aa_adapt_cal) closed-loop measurement. Motion prediction (rr_aim_motion_point). |
| ~1.0.001 | Initial release. Single inject path (SERVICE only). No SM. No carry. Direct pixel-to-counts with fixed scale. |

---

*Document reviewed against source: rr_mem.c, rr_aim.c, rr_aim.h, rr_esp.c, loader/loader.cpp, overlay-source/version.h (RTCIO build 4096 / ABI 3, overlay v1.0.158; offline-only)*
