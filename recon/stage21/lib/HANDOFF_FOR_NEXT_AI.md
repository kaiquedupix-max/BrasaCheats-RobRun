# Stage20 Handoff for the Next AI

**Updated:** 2026-12-02 (latest session — supersedes all prior entries)
**Workspace:** `C:\Users\maciotahook\Desktop\kdrv`
**Target:** `recon\stage20`
**Project:** Rob Run Stage20 reader/overlay, Unity IL2CPP metadata version 39
**Standing instruction (never cancelled):** "resolva tudo voce mesmo build execute e teste so pare quando tiver esp sendo exibido no jogo"

---

## HARD CONSTRAINTS — NEVER VIOLATE

- **NO `IOCTL_KDRV_WRITE` anywhere.** Every feature is read + SendInput only. Counter `[WRITES] n=<n>` must stay at **0**.
- Do not change step math, hitbox roll policy, or smoothing.
- Keep the seqlock, double buffer, and camera generation counter.
- Do not modify the offset self-test state machine logic (states 0/1/2/3).
- **PONYTAIL MODE — full:** minimum correct change. No cleanup beyond the task.

---

## Current runtime status (last session 2026-12-02)

### What works
- Chain validation reaches `offset_self_test_state = 1` (chain=VALID) consistently.
- `writer_scene_ready = 1` with Study2 as primary camera source.
- 20–28 entities found and published every cycle.
- G1=PASS, G2=PASS, G4=PASS, G5=PASS.
- Binary builds and launches without errors.
- `[WRITES] n=0` confirmed.

### What is broken (the one remaining blocker)

**G3=FAIL: all entity boxes project off-screen. `boxes 0/0` always.**

Root cause: **the camera being used is not the player's first-person rendering camera.**

Evidence from last run log:
```
camera_addr=0x221C241F540  pos=(110.0000, 20.0000, 0.2000)
local player world=(1.884, 37.311, 29.245)
local player screen=(-3103.9, -101.2)   ← far off-screen
```

The camera at address `0x221C241F540` has position `(110, 20, 0.2)`. The player is at `(1.9, 37.3, 29.2)` — over 108 units away in X. A first-person camera should be at the player's eye position, not 108 units away. This is **a different camera** (possibly an overview, lobby, or spectator camera).

### Secondary symptom (caused by the same root cause)

Actor frame update cycle is ~2 minutes instead of continuous. After Fix C (save/restore pre_bm/pre_em on transient probe failure), the cycle is still slow. This is acceptable to fix AFTER the camera problem, since entity drawing is blocked by camera anyway.

---

## Diagnosed camera path

The camera data flows through two paths:

### Path A — CinemachineBrain → CameraState (§2 path)
Code: `writer_camera_state_values()` at `snapshot_writer.c:1685`

1. Reads `writer_brain_address` → `brain_class`
2. Finds `CurrentCameraState` field (or fallback `+0xB0`)
3. Reads `RawPosition + PositionCorrection` → position `(110, 20, 0.2)` ← **WRONG**
4. Reads `RawOrientation * OrientationCorrection` → valid basis vectors (norms=1, dots=0)
5. `fov_source=WRITER_FOV_CAMERA_STATE=1` → G2=PASS ✓

**Conclusion:** The CinemachineBrain that was found passes FOV stability checks but its `CurrentCameraState.RawPosition` is `(110, 20, 0.2)` — not the player's eye. There are likely multiple CinemachineBrains in the scene; the wrong one was selected.

### Path B — Native Camera matrices (writer_output_camera_address)
Code: `writer_read_native_camera_matrices()` at `snapshot_writer.c:8915`

- `writer_output_camera_address` = value read from `brain+0x50` (CinemachineBrain.OutputCamera)
- If `brain+0x50` is null/invalid, `writer_output_camera_address=0` → `native_matrix_ok=0`
- When `native_matrix_ok=0`, the camera worker falls back to computing the matrix from path A's wrong position → wrong `world_to_clip` → all projections off-screen

**Most likely state:** `native_matrix_ok=0` because brain+0x50 is null or not a valid Camera Component for this brain instance.

---

## What needs to be done (single task)

**Find and use the correct Unity Camera (the actual first-person rendering camera).**

### Option 1 — Extract position from the native view matrix (preferred if native_matrix_ok can be made to work)

If `writer_output_camera_address` can be made non-null and points to the REAL Unity Camera:

In `writer_camera_snapshot_worker` (around line 9037–9038), after `native_matrix_ok=1` is confirmed, read the view matrix from `writer_output_camera_address+0xF0` and extract position/basis from it:

```c
/* T: when native camera has a valid view matrix, extract position/basis
   from it rather than from the potentially-wrong brain CameraState. */
if(native_matrix_ok) {
    float view[16]={0};
    if(read_exact(writer_output_camera_address+0xF0,view,sizeof(view))) {
        float tx=view[3],ty=view[7],tz=view[11];
        Vec3 nr={view[0],view[1],view[2]};
        Vec3 nu={view[4],view[5],view[6]};
        Vec3 nf={-view[8],-view[9],-view[10]};
        Vec3 np={-(view[0]*tx+view[4]*ty+view[8]*tz),
                 -(view[1]*tx+view[5]*ty+view[9]*tz),
                 -(view[2]*tx+view[6]*ty+view[10]*tz)};
        if(valid_position(np)&&writer_normalize_basis(&nf,&nr,&nu)) {
            position=np; forward=nf; right=nr; up=nu; cam_ok=1;
        }
    }
}
```

Formula derivation: Unity worldToCameraMatrix is row-major (IL2CPP `Matrix4x4` layout), where rows 0–2 are `right`, `up`, `-forward`, and translation column = `-R * camPos`. Therefore `camPos = -R^T * t`.

### Option 2 — Scan for the correct Camera Component directly

If `writer_output_camera_address` stays null (brain+0x50 is always null for this brain), scan for Unity Camera class objects whose worldToCameraMatrix gives a position near the local player position:

1. After `writer_camera_state_values` returns with position `P_cam`:
2. After `writer_read_local_position` returns player position `P_player`:
3. If `|P_cam - P_player| > threshold` (e.g., 30 units), the brain is wrong — scan for another brain or Camera directly.

### Diagnostic to add first (before writing the fix)

Add ONE log line in the camera worker that fires once when values change, showing:
```
[CAM:DIAG] output_cam=0x%llX native_ok=%d cam_via_state=%d pos=(%.3f,%.3f,%.3f) player=(%.3f,%.3f,%.3f)
```

This confirms:
- Whether `writer_output_camera_address` is null or valid
- Whether `cam_via_state` is 0 or 1
- The wrong camera position vs player position

### Brain selection fix (if output_camera is confirmed null)

In `writer_scan_brain_hit` (`snapshot_writer.c:2688`), after accepting the brain by FOV stability, add a position plausibility check:

```c
/* reject brain if its CameraState position is far from the local player */
Vec3 cam_pos={0}; Vec3 cam_fwd={0},cam_right={0},cam_up={0};
float cam_fov=0.0f;
if(writer_camera_state_values(&cam_pos,&cam_fwd,&cam_right,&cam_up,&cam_fov)) {
    if(local_player_position_valid) {
        float dx=cam_pos.x-local_player_position.x;
        float dy=cam_pos.y-local_player_position.y;
        float dz=cam_pos.z-local_player_position.z;
        float dist2=dx*dx+dy*dy+dz*dz;
        if(dist2>50.0f*50.0f) {
            /* wrong brain — too far from player */
            writer_brain_address=previous==brain?0:previous;
            return 0;
        }
    }
}
```

**Risk:** `local_player_position_valid` may be 0 at scan time (player not yet located). Handle gracefully — allow the brain if player position is unknown (don't reject prematurely).

---

## Key source locations

| What | File | Line |
|---|---|---|
| Camera snapshot worker (main fix location) | `snapshot_writer.c` | ~9031–9070 |
| `writer_camera_state_values` (brain→CameraState) | `snapshot_writer.c` | 1685 |
| `writer_read_native_camera_matrices` (view/proj matrix read) | `snapshot_writer.c` | 8915 |
| `writer_scan_brain_hit` (brain validation callback) | `snapshot_writer.c` | 2688 |
| `writer_output_camera_address` set from brain+0x50 | `snapshot_writer.c` | 2006 |
| `prepare_draw_camera` (overlay camera assembly) | `overlay.cpp` | ~1235 |
| `study2::Project` (uses `world_to_clip` ONLY, not position) | `study2_esp.cpp` | 449 |
| Fix B (camera refresh before publish) | `snapshot_writer.c` | ~10029 |
| Fix C (save/restore pre_bm/pre_em) | `snapshot_writer.c` | ~9924 |

---

## Build instructions

```bat
cd C:\Users\maciotahook\Desktop\kdrv
recon\stage20\build.bat recon\stage20\BrasaCheats_RobRun_Stage20_fix4.exe
```

Kill old process before launch:
```
wmic process where "name='aim2.exe'" call terminate
```
Then copy to `aim2.exe` and launch.

The process runs as administrator. Use WMIC to kill it, not taskkill (access denied on elevated processes).

---

## Acceptance condition

T21: Full run — 3 map transitions, gates pass, `[WRITES] n=0`:
- G3=PASS: local player projects to screen center (0.3–0.7 range)
- `boxes N/N` with N > 0 (entity boxes drawn on screen)
- `camera Study2 | FOV <actual value, not stuck at 60>`
- Entity count updates continuously (not every 2 minutes)

---

## Game and binary identity

- GameAssembly timestamp: `0x6B104BA5`
- GameAssembly SizeOfImage: `0x905F000`
- Metadata version: 39
- Last known working binary SHA: `242BD3C0` (fix3 build, has wrong camera)
- Platform: Windows, x64, Unity IL2CPP v39, in-process overlay

---

## Files that must not be touched

- `live_state.h` struct layout (unless a field is added with matching size assert)
- Seqlock and double-buffer logic in `snapshot_writer.c`
- State machine (offset_self_test_state 0/1/2/3)
- Aimbot smoothing and step math in `aimbot2.cpp`
