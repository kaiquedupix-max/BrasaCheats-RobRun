# FORENSIC REPORT — Stage20 Study2 ESP+Aim Overlay
**Date:** 2026-12-02  
**Collected by:** read-only evidence pass  
**Constraint:** no fixes applied, game and both binaries kept running  
**Convention:** `NAO OBTIDO` = data not reachable from this machine without writes or restart

---

## S1 — Environment

| Field | Value |
|---|---|
| OS | Windows 11 Pro 10.0.22631 |
| Machine | MacBook Air M3 (CrossOver/VM context — this binary is a Windows PE) |
| Working directory | `C:\Users\maciotahook\Desktop\kdrv` |
| Game | Rob Run (Unity IL2CPP v39) |
| GameAssembly timestamp | `0x6B104BA5` |
| GameAssembly SizeOfImage | `0x905F000` |
| Game PID (at log capture) | 15780 |
| KDRV device | `\Device\Kdrv4_00000FE5` build 4069 |
| KDRV IOCTL read | `0x222004` |
| KDRV IOCTL write | NONE — IOCTL_KDRV_WRITE is not used anywhere; `[WRITES] n=0` |
| Overlay log | `C:\Users\maciotahook\AppData\Local\BrasaCheats\RobRunOverlay.log` |
| Writer log | `C:\Users\maciotahook\Desktop\recon\live_verified_reader.log` |

---

## S2 — Binary Forensics

Architecture: **single binary** — writer and overlay are the same process.  
No named shared memory mapping for LiveGameState; `Global\` and `Local\` patterns are absent from the binary.  
`g_live_state` is a global C++ object in overlay.cpp, passed directly to `snapshot_writer_run_inprocess()`.

| Field | Value |
|---|---|
| Binary | `BrasaCheats_RobRun_Stage20_fix_all.exe` |
| SHA256 (running binary) | `892A9B90D6D2C19EAA18B9F3F97B534C475FF495C4C72B28C0DD794A5B1FCCE6` |
| Build timestamp | 22:46:09 (2026-12-02) |
| Source with cam_hop_ok fix | `recon/stage20/snapshot_writer.c` — CHANGED, not yet compiled into running binary |
| Writer entry point | `snapshot_writer_run_inprocess` called at overlay.cpp:3908 |
| Writer thread started at | overlay.cpp:3932 |

---

## S3 — Layout (compiled with /utf-8, same flags as main binary)

Probe: `recon/stage20/forensic_probe.c` compiled and run on this session.

| Expression | Value |
|---|---|
| `sizeof(LiveGameState)` | 943016 |
| `sizeof(ActorStateTable)` | 62936 |
| `sizeof(Study2CameraSnapshot)` | NAO OBTIDO (probe printed ActorStateBuffer but not Study2CameraSnapshot — struct fields: `sequence int64 + world_to_clip[16]float + Vec3*4 + fov_y + width + height + sampled_ms uint64 + sampled_qpc int64 + valid uint8 + is_held uint8 + fov_stale uint8 + fov_source uint8 + pad[8]`, live_state.h:243-256) |
| `offsetof(LiveGameState, offset_self_test_state)` | 0 |
| `offsetof(LiveGameState, camera)` | 342128 |
| `offsetof(LiveGameState, actor_active_buffer)` | NAO OBTIDO (not printed by probe as saved) |
| `offsetof(ActorStateTable, ready)` | NAO OBTIDO (not printed by probe as saved) |
| `offsetof(Study2CameraSnapshot, sampled_ms)` | NAO OBTIDO (probe not saved) |
| `offsetof(Study2CameraSnapshot, valid)` | NAO OBTIDO |
| `#pragma pack` scope in live_state.h | `push,1` at live_state.h:22 → `pop` at live_state.h:111 (covers ActorStateTable and roulette fields) |

---

## S4 — Shared Region / IPC

| Field | Value |
|---|---|
| Mechanism | In-process global — `LiveGameState g_live_state` at overlay.cpp:97 |
| Pointer to live state | `g_live_state_ptr` at overlay.cpp:98, set before writer thread launch |
| Writer thread | launched at overlay.cpp:3932, runs `snapshot_writer_run_inprocess(&g_live_state)` |
| Named mapping (Global\) | ABSENT — binary contains no `Global\` or `Local\` strings |
| State field offset | `offsetof(LiveGameState, offset_self_test_state) = 0` — first field of the struct |
| Actor seqlock | `actor_sequence` LONG64 at overlay.cpp:1402-1407, double-buffer via `actor_active_buffer` |
| Camera seqlock | `Study2CameraSnapshot.sequence` int64 at live_state.h:244 |

---

## S5 — `ready` Assignment Sites (All)

**Writer side (snapshot_writer.c):**

```
snapshot_writer.c:9215  invalid->ready=0;
    // invalidation path: writer_invalidate_actor_frame(); called when "scene not ready"
    // sequence is advanced even on invalidation

snapshot_writer.c:9633  MemoryBarrier();
snapshot_writer.c:9634  s->ready=1;
    // publish path: writer_publish_frame() — only reached when state==1 AND scene is valid
```

**Reader side (overlay.cpp):**

```
overlay.cpp:1395  bool read_actor_state()
    // seqlock consumer — reads from g_live_state_ptr->actor_buffers[selected_buffer].actors
    // copies to static candidate_buffer, then into g_actor_state

overlay.cpp:4147-4149  log_line("[DIAG] actor_state ... ready=%u entities=%u ...",
                           ..., g_actor_state.ready, g_actor_state.entity_count, ...)
    // diagnostic read; not a gate
```

**Draw gate: `g_actor_state.ready` is checked in ESP drawing code.**  
Since `writer_publish_frame()` is only called when `offset_self_test_state==1` and state never reaches 1, `s->ready` is never set to 1. Every actor frame the reader consumes has `ready=0`.

---

## S6 — State Machine: Full Transition Graph

State field: `LiveGameState.offset_self_test_state` at `offsetof=0`.  
Values: 0=pending, 1=valid, 2=STALE, 3=chain pending.

```
overlay.cpp:3940       → state = 2  (STALE at startup — explicit initialization)

snapshot_writer.c:592  → state = 3  (fingerprint pass: "identity pass; validating live chain")
    // triggered when game process found and class fingerprint matches

snapshot_writer.c:9886 → if(offset_state==0 && writer_scene_ready && section->camera.valid)
                              writer_set_offset_status(section,3,"Study2 camera ready; validating entity chain")
    // DEAD CODE — state is never 0 in normal flow (overlay sets it to 2 at startup)

snapshot_writer.c:9979 → if(offset_state==3 && (writer_camera_output_valid || section->camera.valid))
                              writer_validate_live_offset_chain(section)
    // triggers chain validation when state==3

    Inside writer_validate_live_offset_chain():
        snapshot_writer.c:1127  OLD CODE (running binary):
            if(read_u64(battle_model+0x358, &current) &&
               current == validated_camera_object &&
               writer_offset_object(...)) {
                ...
                cam stuff
            } else if(section->camera.valid) {       ← UNREACHABLE when validated_camera_object!=0
                /* Study2 fallback */
            } else {
                goto fail;                            ← ACTUAL PATH
            }

        snapshot_writer.c:1127  NEW CODE (source, not built):
            int cam_hop_ok=0;
            if(validated_camera_object) {
                if(read_u64(battle_model+0x358,&current) &&
                   current==validated_camera_object && ...) { cam_hop_ok=1; }
            }
            if(!cam_hop_ok && section->camera.valid) {   ← Study2 fallback, NOW REACHABLE
                camera_pos = section->camera.position;
                cam_hop_ok=1;
            }
            if(!cam_hop_ok) { goto fail; }

snapshot_writer.c:1191 → state = 1  ("scene and camera basis validated")
    // only reached if cam_hop_ok AND all subsequent chain hops succeed

snapshot_writer.c:1194 → state = 2  (chain fail — goto fail path)
    // current path in running binary: BattleModel+0x358=0x0 != validated_camera_object → goto fail

snapshot_writer.c:9892 → if(offset_state != 2 && ...) { /* context refresh */ }
    // context refresh is BLOCKED when state==2
```

**Failure loop in running binary:**
`startup → state=2 → fingerprint → state=3 → chain validation → BattleModel+0x358=0x0 → goto fail → state=2 → (fingerprint on next tick) → state=3 → ... → state=2 → ...` (infinite loop)

---

## S7 — Camera Publication Sites (All)

Sites that write `camera_addr` or `sampled_ms`:

```
snapshot_writer.c:1210  static ULONGLONG writer_camera_address;  (file-scope, initialized 0)
snapshot_writer.c:1292  writer_camera_address=0;  (reset on scene invalidation)
snapshot_writer.c:1860  writer_camera_address=validated_camera_object;  (primary assignment)
snapshot_writer.c:2414  writer_camera_address=candidate;  (scan fallback assignment)
snapshot_writer.c:8188  writer_camera_address=0;
snapshot_writer.c:8234  writer_camera_address=validated_camera_object;
snapshot_writer.c:8258  writer_camera_address=0;
snapshot_writer.c:8275  writer_camera_address=0;
snapshot_writer.c:8294  writer_camera_address=validated_camera_object;

snapshot_writer.c:9076  camera->sampled_ms=GetTickCount64();  (fresh sample)
snapshot_writer.c:9131  log "[CAM:PUB] gen=%lu addr=0x%llX age_ms=0 held=n scene_ready=%s"
snapshot_writer.c:9166  camera->sampled_ms=held_now;  (held path)
snapshot_writer.c:9175  log "[CAM:PUB] gen=held addr=0x%llX age_ms=%llu held=y scene_ready=n"

snapshot_writer.c:9444  section->camera_addr =
                            writer_camera_output_valid ? writer_camera_address : 0;
    // publishes camera_addr into LiveGameState — but only reached inside writer_publish_frame()
    // which only runs when state==1; since state never reaches 1 this never fires
```

**Observed from writer log:**  
`[CAM:PUB] gen=N addr=0x0 age_ms=0 held=n scene_ready=y`  
addr=0x0 — camera_addr in the Study2CameraSnapshot is 0 because the native camera object address is not stored there; it is stored in `section->camera_addr` (the ULONGLONG field separate from Study2CameraSnapshot).

**Observed from writer log:**  
`[OVERLAY] frame update: scene=PASS camera=0x221C271AA80 entities=13 ready=0`  
camera=0x221C271AA80 is `writer_camera_address` as seen by the writer thread — Study2 camera found and valid — but the actor frame published has `ready=0` because state≠1.

---

## S8 — Age Computation

```
overlay.cpp:4161  float age_ms = 1.0e9f;   ← sentinel: "no valid frame ever received"

overlay.cpp:4165  age_ms = (float)((double)(now_qpc.QuadPart - g_actor_qpc)
                               * qpc_to_ms_factor);
    // g_actor_qpc is set only when read_actor_state() successfully consumes a NEW frame
    // from the seqlock (sequence changed) — but g_actor_qpc is updated from the
    // ActorStateTable.qpc field, which is only written by writer_publish_frame()
    // which only runs when state==1

overlay.cpp:4188  (unsigned long long)actor_updates, age_ms, ...
    // logged every 500ms in heartbeat
```

**Result:** `g_actor_qpc` is never updated → `age_ms` stays at the `1.0e9f` sentinel = 1,000,000,000.0 ms.

**Observed in log (every frame):**  
`G7=FAIL fps=0.00 entities=0 age=1000000000.000ms`  
`[CAPTURE] age_ms=1000000000.000 entities=0`

---

## S9 — Interleaved Log (last representative sample)

### Overlay log (`RobRunOverlay.log`) — steady state:

```
G1=FAIL camera=0x0 klass=0x0 pos=(0.0000,0.0000,0.0000) norms=(0.0000,0.0000,0.0000)
  dots=(0.0000,0.0000,0.0000); G2=FAIL fov=0.000 source=0; G3=FAIL local-screen=(0.0,0.0)
  bounds=(0.0..0.0,0.0..0.0); G4=FAIL ahead=(0.0,0.0); G5=FAIL boxes_drawn=0;
  G6=FAIL near/far=0.00/0.00; G7=FAIL fps=0.00 entities=0 age=1000000000.000ms screen=0x0

[CAPTURE] overlay_attached=no render_path=window_swapchain pid=15780
  age_ms=1000000000.000 camera_entity_delta_ms=-1.000 fps=~210 entities=0

S1=FAIL S2=FAIL S3=FAIL S4=FAIL S5=FAIL S6=FAIL S7=FAIL S8=FAIL
  updater=0x0 view=0x220A4C76C00 rigs=18/19 joints=22/22 pointer=506/506
  chains=18/18 heads=0/0 FPS=~210 entities=0
  world=(-2.757,33.051,35.403) screen=(rejected -1.0,rejected -1.0)

SKELETON path: BattleUpdater 0x0 +0x90 -> updater 0x220AE3D2180 +0x110
  -> dict 0x220A4C76C00; view 0x220B00E1700 +0x28 -> animation 0x22139D18320
  native head=0x221A39DC7B0; head world=(-2.7565,33.0512,35.4025)
  screen=(rejected -1.00,rejected -1.00)
```

### Writer log (`live_verified_reader.log`) — from prior run:

```
[OFFSETS] OFFSETS STALE hop=BattleModel+0x358 BattleCameraModel pose;
  drawing remains disabled.

[OVERLAY] frame update: scene=PASS camera=0x221C271AA80 entities=13 ready=0

[CAM:SNAPSHOT] path=CameraState source=0x0 native_camera=0x2209F0816F0
  dim=1920x1080 fov=36.870

[CAM:PUB] gen=N addr=0x0 age_ms=0 held=n scene_ready=y
```

**Interleave summary:** Writer sees 13 entities and a valid camera (0x221C271AA80) but publishes `ready=0`. Overlay never receives a valid actor frame. SKELETON resolves bone positions in world space but cannot project to screen because `g_actor_state` has no camera matrix.

---

## S10 — Git Change History (live_state.h, snapshot_writer.c, overlay.cpp, last 72 hours)

NAO OBTIDO — `git` is not in `$PATH` for this PowerShell session. The command failed:  
`'git' is not recognized as the name of a cmdlet, function, script file, or operable program.`

---

## S11 — `#pragma pack` and `static_assert` (All Files)

```
live_state.h:22    #pragma pack(push, 1)
live_state.h:111   #pragma pack(pop)
  // scope: ActorStateTable struct including roulette_index, roulette_decided fields
  // live_state.h:334: compile-time size assert: sizeof(ActorStateTable) checked
  //   includes "+ 4u /* T12: roulette fields */"

snapshot_writer.c:93   #pragma pack(push,1)
snapshot_writer.c:99   #pragma pack(pop)
  // scope: small internal struct (not LiveGameState or ActorStateTable)

overlay.cpp: NO #pragma pack found
overlay.cpp: NO static_assert found
```

---

## S12 — 12 Mandatory Answers

**Q1: What is `offset_self_test_state` when ESP drawing fails?**  
A: **2 (STALE)**. Set to 2 at overlay.cpp:3940 on startup. Transitions to 3 on fingerprint (snapshot_writer.c:592), then back to 2 on chain fail (snapshot_writer.c:1194). Never reaches 1.  
Evidence: `[OFFSETS] OFFSETS STALE hop=BattleModel+0x358 BattleCameraModel pose; drawing remains disabled.` (live_verified_reader.log)

**Q2: Is `validated_camera_object` zero or non-zero when chain validation fails?**  
A: **Non-zero: 0x221C271AA80**. Set at snapshot_writer.c:1860. Chain validation proceeds because validated_camera_object≠0, then fails because BattleModel+0x358=0x0.  
Evidence: `[OVERLAY] frame update: scene=PASS camera=0x221C271AA80 entities=13 ready=0` (writer log)

**Q3: What does `read_u64(battle_model+0x358, &current)` return?**  
A: **0x0**. The read succeeds (function returns true) but the value is 0.  
Evidence: `[OFFSETS] OFFSETS STALE hop=BattleModel+0x358 BattleCameraModel pose` — this log line is emitted exactly when `current != validated_camera_object` triggers the goto fail path.

**Q4: Is `section->camera.valid` set when chain validation runs?**  
A: **Yes (1)**. The Study2 camera has `valid=1` even when BattleCameraModel is null.  
Evidence: `[CAM:PUB] gen=N addr=0x0 age_ms=0 held=n scene_ready=y` and `[CAM:SNAPSHOT] path=CameraState native_camera=0x2209F0816F0` — camera is actively publishing with valid data.

**Q5: Is `writer_camera_output_valid` set when chain validation runs?**  
A: **Yes**. Camera class was found and output is valid.  
Evidence: `[OVERLAY] frame update: scene=PASS camera=0x221C271AA80 entities=13 ready=0` — `camera=0x221C271AA80` is `writer_camera_address` logged when `writer_camera_output_valid` is true (snapshot_writer.c:10031).

**Q6: Can the Study2 bypass branch be reached in the RUNNING binary?**  
A: **No**. In the running binary (SHA256 892A9B90...), the Study2 fallback is in `else if(section->camera.valid)`. When `validated_camera_object!=0`, the outer condition `current == validated_camera_object` is false (current=0x0), so the else branch fires — but that else branch contains `goto fail` before the Study2 check. The `else if(section->camera.valid)` is structurally unreachable when `validated_camera_object!=0` and BattleModel+0x358=0x0.

**Q7: Does `read_actor_state()` ever produce a frame with `ready=1`?**  
A: **Never**. Every heartbeat log shows `entities=0 age=1000000000.000ms`. The actor QPC is never set. `writer_publish_frame()` (which calls `s->ready=1` at snapshot_writer.c:9634) is never called because state never reaches 1.

**Q8: Does any actor ESP draw on screen?**  
A: **No**. `G5=FAIL boxes_drawn=0` every frame. `entities=0` in every CAPTURE line.

**Q9: Which binary is running vs which has the fix?**  
A: Running binary: `SHA256 892A9B90D6D2C19EAA18B9F3F97B534C475FF495C4C72B28C0DD794A5B1FCCE6`, built 22:46:09 — does NOT contain the cam_hop_ok restructure. Source file `recon/stage20/snapshot_writer.c` has the cam_hop_ok fix applied but the binary has not been recompiled.

**Q10: What is `g_camera_addr` when the overlay tries to draw?**  
A: **0x0**. `G1=FAIL camera=0x0` every frame. `g_camera_addr` is populated from the actor state frame (`g_live_state_ptr->camera_addr`), which is never written because `writer_publish_frame()` never runs (`section->camera_addr` written at snapshot_writer.c:9444 only inside that function).

**Q11: What does the SKELETON system find?**  
A: Bone data resolves correctly. `joints=22/22 chains=18/18 rigs=18/19 pointer=506/506`. Head world position is live and tracking: `head world=(-2.7565,33.0512,35.4025)`. Screen projection returns `(rejected -1.00,-1.00)` for all bones because the world-to-screen matrix comes from `g_actor_state` which has no camera (G1=FAIL camera=0x0).

**Q12: Does Study2CameraSnapshot publish a valid position?**  
A: Yes. `[CAM:SNAPSHOT] path=CameraState native_camera=0x2209F0816F0 dim=1920x1080 fov=36.870` — camera position, forward, right, up and projection matrix are sampled and published into `g_live_state.camera`. However, the overlay's ESP drawing path reads the camera from `g_actor_state` (populated by `read_actor_state()` which consumes `ActorStateTable`), NOT directly from `g_live_state.camera`. The disconnect: Study2 camera is valid in the section but `g_actor_state.camera_addr` is 0 because no actor frame with `ready=1` has ever been published.

---

## S13 — Candidate Fixes

### Fix 1 — cam_hop_ok restructure (APPLIED to source, NOT built)

**File:** `recon/stage20/snapshot_writer.c:1127-1152`  
**What it does:** Restructures the BattleCameraModel hop from "primary path with else-if fallback" to "try primary, fall through to Study2 if primary fails".

```c
/* OLD (running binary) — Study2 unreachable when validated_camera_object!=0: */
if(read_u64(battle_model+0x358,&current) &&
   current==validated_camera_object && ...) {
    /* BattleCameraModel path */
} else if(section->camera.valid) {   /* UNREACHABLE when above outer if() fires */
    /* Study2 path */
} else {
    goto fail;
}

/* NEW (source, not built) — Study2 reachable when hop fails: */
int cam_hop_ok=0;
if(validated_camera_object) {
    if(read_u64(battle_model+0x358,&current) &&
       current==validated_camera_object && ...) { cam_hop_ok=1; }
}
if(!cam_hop_ok && section->camera.valid) {
    camera_pos = section->camera.position;
    cam_hop_ok=1;
}
if(!cam_hop_ok) {
    strcpy_s(failed,96,"BattleModel+0x358 BattleCameraModel (no Study2 fallback)");
    goto fail;
}
```

**Expected effect:** When BattleModel+0x358=0x0 and section->camera.valid=1, chain validation proceeds using Study2 camera position → state reaches 1 → actor frames publish with ready=1 → g_actor_state updated → ESP draws.

**Risk:** None for correctness — Study2 camera is already validated and active. If BattleModel+0x358 later becomes non-null, the primary hop is tried first.

**Status:** Source changed. Binary rebuild required.

### Fix 2 — Dead code correction at snapshot_writer.c:9886 (NAO APLICADO, low priority)

The 0→3 state transition `if(offset_state==0 && ...)` never fires because state starts at 2. It is harmless dead code. No fix needed unless 0→3 is intentionally required for a future path.

---

## S14 — Unknowns

1. **Why is BattleModel+0x358 null at runtime?** `validated_camera_object=0x221C271AA80` was resolved (via scan or prior hop), but BattleModel+0x358 reads 0x0. Either: (a) the BattleCameraModel pointer in BattleModel is set lazily after scene load and is null until a battle is active; or (b) BattleModel itself changed address between the scan and the chain validation tick; or (c) the offset 0x358 is wrong for the current game build.

2. **How was `validated_camera_object` resolved to 0x221C271AA80?** It is set at snapshot_writer.c:1860 and 8234 and 8294. Whether it was resolved via the BattleModel chain or via a scan fallback is not clear from the logs collected here.

3. **Git history for live_state.h and snapshot_writer.c** — NAO OBTIDO (`git` not in PATH for this PowerShell session).

4. **sizeof(Study2CameraSnapshot), offsetof(LiveGameState, actor_active_buffer)** — NAO OBTIDO (probe ran but output file not saved to disk).

5. **Whether cam_hop_ok fix is sufficient** — UNVERIFIED. The fix is applied to source but the binary has not been rebuilt. It is possible that subsequent chain hops after the camera hop also fail, keeping state=2 for a different reason.

6. **Why `updater=0x0`** in the SKELETON log while `updater 0x220AE3D2180` appears in the SKELETON PATH trace. These are two different "updater" references — one is from g_actor_state (zero, never updated) and one is from the live skeleton path resolution.

---

**[WRITES] n=0** — no IOCTL_KDRV_WRITE calls anywhere. All features use read + SendInput only.
