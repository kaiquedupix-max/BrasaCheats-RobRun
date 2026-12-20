# ROB RUN Project: AI Engineering Handoff

**Workspace:** `C:\Users\hook.sys\Desktop\atualizado\BrasaCheats-RobRun`  
**Scope:** source tree, active build graph, data flow, file map, function map, tests, and verification boundaries.  
**Last source review:** 2026-12-17.

This document is intended to let a new engineer or coding agent orient itself
before editing. It describes what is actually wired into the current root build
separately from historical implementations, diagnostics, packaged binaries,
and driver candidates. Paths and symbols are used instead of line numbers
because line numbers drift.

## 1. Read this first

### Current source-of-truth hierarchy

1. The root `build_loader.bat` and `overlay-source/build_port.bat` define what
   the current packaged loader actually compiles.
2. The C/C++ sources and ABI/offset headers used by those scripts define current
   behavior. In the active overlay, start with `overlay-source/rr_esp.c`,
   `rr_game.c`, `rr_mem.c`, `rr_aim.c`, `rr_draw.c`, and `menu_imgui.cpp`.
3. Build logs and runtime logs are evidence only for the exact binary, PID, and
   date recorded in them. Do not transfer an old log conclusion to a new build.
4. Documents under `docs/` and `recon/stage21/lib/` are useful, but several are
   dated or describe a different implementation. Check them against the source
   and build scripts before relying on them.
5. `build-validation-*`, `artifacts/`, `.obj`, `.exe`, `.sys`, and old `.bak`
   files are outputs or evidence, not the current source to edit.

### Active build versus similarly named Stage 21 code

The root `build_loader.bat` sets `OVERLAY_SOURCE` to `overlay-source/` and
invokes that directory's `build_port.bat`. Its default overlay output happens
to be named
`recon/stage21/BrasaCheats_RobRun_Stage21_loader.exe`; that filename does **not**
mean the executable was built from `recon/stage21/overlay.cpp`.

`recon/stage21/overlay.cpp` plus `recon/stage21/lib/` is a separate,
older/parallel implementation with its own build script,
`recon/stage21/build.bat`. It is not the overlay input used by the root loader
build. `docs/FUNCTION_MAP.md` mainly maps that parallel tree; use this guide
when tracing the root loader's active `overlay-source/` build.

### Driver and runtime boundary — do not skip

- The current unsigned handoff embeds `tools/loader/nvvhci.sys`, RtcIo build
  **4096 / ABI 3**, as resource 110. It is an unsigned 51,712-byte candidate;
  its SHA-256 is
  `65E6AA4A26CFE7FC36152BF76FAA5A58313C12458F8A4516FAE0AD1316AA2D67`.
  `loader/loader.cpp` gates on build 4096 and ABI 3. The prior signed build-4090
  payload and its matching (unsigned) loader are preserved under `..\backup\`;
  do not mix or launch the old pair with the new source.
- `rtcio/releases/README.md` marks signed build 4091 as retired and says **do
  not deploy**. `rtcio/DRIVER_REPORT.md` documents the 2026-12-14 build-4091
  `0x50` fault in `RtcioFindService` and an earlier build-4090 `0xE1` unload
  finding. Build 4096 is unsigned and has not been live-tested; an ABI/build
  identity match is not a safety or runtime validation. On normal game/overlay
  exit and loader cleanup, the loader now
  finalizes only the overlay (waits briefly for it to exit, terminates it if
  needed, and releases its device handle) and refuses `SERVICE_CONTROL_STOP`.
  `stop_service_once()` is a logging no-op, the old reboot-prompt states were
  removed, and the signed build-4090 unload path is not invoked. Reuse of the
  still-loaded demand-start service is not live-verified because runtime
  launch remains blocked by the unresolved driver findings.
- Do not start, stop, replace, or reload the driver or launch the loader/game
  as a “test” while the crash issue remains unresolved. Offline builds and
  synthetic tests are separate from runtime validation.
- The ordinary aim tick in `overlay-source/rr_esp.c` calls
  `rr_drv_queue_move()` and never waits for an injection IOCTL. A single worker
  owns the blocking SERVICE/BUFFERED calls; its one-entry pending slot is
  latest-wins and returns a displaced, unstarted delta for carry. Only a worker
  completion with `consumed == 1` is driver delivery. Configured `SendInput`
  fallback runs only after the worker confirms zero driver consumption (or the
  queue itself refuses the request), never after a confirmed driver move.
- SERVICE `STATUS_NOT_FOUND` skips a second blocking BUFFERED call and queues
  worker-side `INVALIDATE` followed by ABI/build-checked `PROBE`. Successful
  recovery releases the movement hold immediately; failed recovery retries
  after 300 ms. Other transient failures also park for 300 ms, unsupported
  IOCTLs for 2 s, and SERVICE is re-probed every 2 s while BUFFERED is active.
  Focus-gain RESELECT and manual reopen are dispatched through the worker. The
  synchronous `rr_drv_inject_move()` remains for explicit diagnostics, the
  recoil worker, and offline transport tests; it is not the ordinary aim-tick
  path.
- The loader requires RTCIO build 4096 and ABI-v3 PROBE identity before starting
  the overlay. `RTCIO_MOVE_IN` is 40 bytes and carries `build_id`; the driver
  rejects a mismatch before acquiring the cache lock. The separate legacy
  `shared/kdrv_shared.h` protocol currently declares `KDRV_BUILD_ID 4093`;
  do not conflate that protocol with RTCIO's build identity.

The current unsigned package was built from this source on 2026-12-17:

```text
Version: 1.0.158
artifacts\BrasaCheats_Loader_v1.0.158.exe
SHA-256: 179372D1BAD2CD715650C565CAA1BFB41AE5132D4BB3320D1E18E496D7A32192
Overlay:  build\RobRunPort.exe (RTCIO build 4096 / ABI 3)
SHA-256: 9771234962802F86DB0FF6161155E89C417B3A538F67E9FACB03C463275E1E1D
Driver:   build\unsigned\rtcio.sys (RTCIO build 4096 / ABI 3; unsigned)
SHA-256: 65E6AA4A26CFE7FC36152BF76FAA5A58313C12458F8A4516FAE0AD1316AA2D67
```

The overlay and driver were rebuilt; `check_offsets.bat` and the build-time
aim/transport tests passed. Embedded resource hashes matched the 3,481,088-byte
overlay and unsigned build-4096 SYS. The loader is 5,360,640 bytes and unsigned.
No signing, installation, launch, or live-driver test was performed. These
results do not validate runtime aim, filtering, lifecycle, or ESP behavior.

## 2. System architecture and data flow

```text
build_loader.bat
  ├─ overlay-source/build_port.bat
  │    ├─ rr_mem.c ── RtcIo device transport / target memory reads
  │    ├─ rr_unity.c ── IL2CPP object, class, string, list, array, dictionary helpers
  │    ├─ rr_game.c ── discovery, validation, caches, RR_PLAYER/RR_CAMERA snapshots
  │    ├─ rr_esp.c ── reader/render workers, feature gates, ordinary aim via driver + SendInput fallback
  │    ├─ rr_aim.c ── target selection and pure bounded steering math
  │    ├─ rr_draw.c + gpu.cpp ── ESP geometry and Direct3D 11 drawing
  │    └─ menu_imgui.cpp ── ImGui controls and shared BR_Config
  ├─ loader/loader.cpp + loadercf/trust.cpp
  │    ├─ certificate/driver checks and Windows service lifecycle
  │    ├─ account/status/update UI and game-process monitoring
  │    └─ resource 104 overlay, resource 110 driver, resources 120–122 certificates
  └─ artifacts/ and build_logs/
```

At runtime, `ReadThread` calls `game_snapshot` and publishes a double-buffered
copy of actor/world-marker records and the camera. `RenderThread` copies a
coherent snapshot, updates feature workers, computes whether a frame changed,
and schedules painting. `draw_esp` projects and emits drawing commands through
`gpu.cpp`; the menu is rendered through `menu_imgui.cpp`.

The normal aim path is deliberately split:

1. `aa_tick` rejects input if the feature/key/focus/menu/camera/snapshot gates
   are not satisfied.
2. `rr_aim_pick` filters actors and selects a valid measured point from
   `RR_PLAYER` snapshot data.
3. `rr_aim_step` converts the projected error to bounded relative counts.
4. `aa_move_mouse` queues work with `rr_drv_queue_move` and drains worker
   completions. Configured `SendInput` fallback runs only after zero confirmed
   driver consumption (or a refused queue); the log records the gate, picker
   counters, correction, driver path/status, fallback result, and camera
   response.

This means “the checkbox is on” is not proof that movement can occur. Inspect
the gate and snapshot fields before changing steering math.

### Shared types and contracts

- `overlay-source/rr_game.h`: `RR_PLAYER`, `RR_CAMERA`, discovery/snapshot and
  projection APIs. `health == -1` means unknown; zero is an actual zero-health
  sample. `health_max` is validated or conservatively inferred.
- `overlay-source/menu_bridge.h`: `BR_Config`, settings schema, defaults,
  validation bounds, session-only friend list, telemetry. `BR_MAGIC` and
  `BR_VERSION` protect persisted configuration; `BR_SETTINGS(X)` is the schema
  source used to declare and validate settings.
- `overlay-source/rr_mem.h`: interface between game code and memory transport.
  The active implementation and actual embedded driver are authoritative where
  comments in this header disagree.
- `rtcio/rtcio_abi.h` and `shared/*.h`: user/kernel packet and build-ID
  contracts. A structure or IOCTL change must be synchronized on both sides
  and verified with static size assertions.
- `overlay-source/robrun_offsets.h`, `robrun_sdk_offsets.h`, and
  `rr_build_offsets.h`: game-specific managed/native field layouts and
  fingerprint context. They are not universal Unity offsets.

## 3. Repository map

| Path | Role / editing guidance |
|---|---|
| `README.md` | Repository entry point and root build overview. Some runtime input claims are stale; use the active source and this guide. |
| `REMAINING_WORK.md` | Dated diagnosis and historical evidence. Its “current” captures are from 2026-12-11 and do not describe every later build. |
| `SECURITY.md` | Secret handling, build identity, and driver handling requirements. |
| `build_loader.bat` | Root package build. Auto-increments `loader/loader.cpp` version, builds overlay, compiles loader, verifies resources, and writes output copies. Run from a disposable/staged copy if preserving the source version/artifacts matters. |
| `docs/` | Build, offsets, driver, calibration, and function documentation. `FUNCTION_MAP.md` maps the parallel `recon/stage21` code more than the current root build. |
| `overlay-source/` | **Active overlay source** used by the root loader build. |
| `loader/` | Loader UI/state machine, resource script, manifest, icon/logo, and loader README. |
| `loadercf/` | Certificate installation and signed-image verification implementation (`trust.cpp`) plus public cert files. |
| `shared/` | Shared user/kernel protocol and build identity headers. |
| `rtcio/` | RtcIo kernel source, ABI, WDK build/sign scripts, probes, reports, and historical candidate releases. Current source is build 4096 / ABI v3; its output is unsigned and not deployable. |
| `drivers/kdrv4-mouclass/` | Separate MouClass driver fork and WDK project; not the same thing as `rtcio/rtcio.c`. |
| `driver/` | Related/base driver project and IOCTL headers; do not assume it is used by the root package. |
| `tools/` | Version bump, embedded-resource verification/package scripts, and the unsigned build-4096 staging candidate at `tools/loader/nvvhci.sys`. The previous signed payload is preserved under `..\backup\`; never select a `.bak` by filename alone. |
| `recon/stage21/` | Alternate Stage 21 overlay and build tree. Its output path is reused by the root build, but its sources are not. |
| `recon/stage21/lib/` | Reader/writer, alternate overlay, evidence, reports, and old handoff notes. Consult reports by date; do not treat old instructions as current authority. |
| `recon/third_party/imgui/` | Vendored Dear ImGui and Win32/DX11 backends compiled by the active overlay and loader builds. Avoid editing upstream code for feature changes. |
| `artifacts/` | Historical and packaged binaries. Build fresh in isolation; do not patch binaries as source. |
| `build_logs/` | Root build output logs. |
| `build-validation-*` | Isolated historical validation copies and logs; not canonical source. |
| `Assinatura Drivers/` | Driver/signing artifacts and certificates. No private signing key should be added. |
| root `*.obj`, runtime logs, and `.git/` | Generated/local state, not application source. Preserve and inspect before cleanup. |

## 4. Active overlay file atlas

### Runtime and features

| File | Responsibility |
|---|---|
| `overlay-source/rr_esp.c` | Overlay process entry point, config persistence, hotkeys/focus, reader/render threads, ESP scheduling, ordinary aim gates, focus-gain reselect, driver injection with `SendInput` fallback, synthetic demo/selftest and command diagnostics. This is the main runtime orchestrator. |
| `overlay-source/rr_game.c` / `rr_game.h` | Game attachment/discovery, IL2CPP object validation, world/entity/vehicle/loot/party caches, camera and pose sampling, snapshot API and `RR_PLAYER`/`RR_CAMERA` types. |
| `overlay-source/rr_mem.c` / `rr_mem.h` | RtcIo transport, process registration, bounded reads, module lookup, statistics, and legacy/optional IOCTL interfaces. A declared API may intentionally return unavailable. |
| `overlay-source/rr_unity.c` / `rr_unity.h` | Guarded Unity/IL2CPP primitives: object/class validation, class-name checks, strings, chains, lists, arrays, dictionaries, and bounded scans. |
| `overlay-source/rr_aim.c` / `rr_aim.h` | Snapshot-only target filtering, joint selection, FOV/lock hysteresis, projected error, motion point prediction, and bounded steering math. It does not send input. |
| `overlay-source/rr_draw.c` / `rr_draw.h` | Actor, health, labels, boxes, skeleton, radar, vehicle/cham and world-marker ESP generation. Uses `gpu.h` primitives. |
| `overlay-source/gpu.cpp` / `gpu.h` | Win32/DX11 drawing device, Direct2D text/brushes, primitive batching, mesh/cham layers, bitmap upload and presentation. |
| `overlay-source/menu_imgui.cpp` / `menu_imgui.h` | ImGui lifecycle, config UI, ESP/radar/aim/color/settings tabs, mannequin/hitbox picker, menu window input. |
| `overlay-source/menu_bridge.h` | Shared config layout, feature defaults/ranges, friends, and inline shared policy helpers. |
| `overlay-source/rr_weapon.c` / `rr_weapon.h` | Weapon state worker and feature status for recoil/spread options, validated pointer/type paths. |
| `overlay-source/rr_recoil_input.cpp` | Separate recoil playback/input worker. It has a driver injection call; do not confuse it with the ordinary `aa_tick` injection backend in `rr_esp.c`. |
| `overlay-source/rr_silent.c` / `rr_silent.h` | Optional silent-aim direction/input writer and status counters. Write-dependent; availability/gates must be checked before enabling or testing. |
| `overlay-source/rr_aimlog.c` / `rr_aimlog.h` | Persistent aim log path, rotation, synchronized writes, and log accessors. |
| `overlay-source/rr_discord_fb.cpp` / `rr_discord_fb.h` | Optional Discord shared-framebuffer connection/publish/disconnect. It is a mirror path, not the core local DX11 rendering contract. |
| `overlay-source/rr_weapon_icons.cpp` / `rr_weapon_icons.h` / `weapon_icon_data.inc` | Weapon-name/icon lookup and embedded icon data/texture upload. |

### Discovery, geometry, cache safety, and support headers

| File(s) | Purpose |
|---|---|
| `rr_chain.c`, `rr_chain.h` | Parse and evaluate named pointer chains used by diagnostics/selftest. |
| `rr_classscan.c`, `rr_nodescan.c`, `rr_find.c`, `rr_spawn.c` and matching headers | Explicit offline/live diagnostic scanners, node/class searches, symbol/hit tracking, and process/overlay startup helpers. Treat live modes as live access, not unit tests. |
| `rr_los.c`, `rr_los.h` | LOS worker, source generation/cache and query interface. |
| `rr_los_capture.c`, `rr_los_capture.h` | Convert validated in-game LOS/collision data into owned static/runtime structures and free them. |
| `rr_los_geom.c`, `rr_los_geom.h` | Pure segment intersection tests for AABBs, boxes, triangles, capsules, hulls, and static geometry. |
| `rr_los_runtime.c` | Runtime BVH/body/terrain trace logic consumed by LOS queries. |
| `rr_hiding.h` | Hide-object/voice/slot snapshots, identity and position helpers. |
| `rr_target_state.h` | Knockout/knockdown/dead-state extraction and provenance diagnostics. |
| `rr_capture.h` | Overlay capture-affinity/streamer-mode update helper. |
| `rr_frame_pacing.h` | Fractional frame deadline math used to bound render cadence. |
| `rr_pose_gate.h`, `rr_cham_coherence.h` | Short temporal confirmation for abrupt pose/cham changes; designed to avoid stale pose reuse. |
| `rr_cham_types.h`, `rr_cham_model.h`, `rr_cham_anchors.h`, `rr_vehicle_cham_model.h` | Rig palette, body/vehicle cham model definitions, anchors, and semantic transforms. |
| `rr_body_joints.h`, `rr_rig_map.h`, `rr_mesh_safety.h` | Semantic joint categories, parent/mapping validation, and mesh bounds/safety checks. |
| `rr_rapid.h`, `rr_ascii.h`, `rr_documented_links.h`, `rr_reveal_patch.h`, `rr_weapon_patch.h`, `rr_weapon_paths.h`, `rr_world_marker_select.h` | Small header-only helpers for timing, bounded text, documented chains, reversible patch bookkeeping, weapon resolution and world-marker selection. These are consumed by runtime sources and tests. |
| `robrun_offsets.h`, `robrun_sdk_offsets.h`, `rr_build_offsets.h`, `robrun_runtime.txt` | Instance/SDK/build-specific offsets plus persisted runtime discovery candidates. Validate against the exact game build; do not transplant from `estudo/` or old dumps. |

### Build resources, tests, diagnostics, and local outputs

| File(s) | Purpose |
|---|---|
| `build_port.bat` | Active overlay source build graph; compiles the first-party C/C++ units and shared ImGui backends. |
| `check_offsets.bat`, `offsets_test.c`, `target_state_test.c`, `documented_links_test.c`, `inject_state_test.c` | Compile-time offset assertions, synthetic state/link tests, and synthetic mouse-injection path tests. No game/backend is required; `inject_state_test.c` includes `rr_mem.c` with a fake IOCTL handler. |
| `aim_speed_test.c` | Deterministic projection and steering/target-filter math tests. No input, game, or driver access. |
| `mesh_safety_test.c`, `capture_test.c`, `weapon_patch_test.c`, `reveal_patch_test.c`, `silent_aim_test.c`, `transport_test.c`, `audit_probes.c` | Focused harnesses/mocks for mesh/capture, patch restoration, silent-aim math, transport behavior, and reader probes. Inspect each test before running; some are mock-only and some test source interfaces. |
| `app.rc`, `app.manifest`, `app_resources.h` | Overlay resources, application manifest, resource IDs. |
| `brasa_cheats_logo.png`, `robrun_char.png` | UI/preview artwork. |
| `selftest.log`, `turnprobe.log` | Local runtime/diagnostic logs, not source. Their presence does not prove the current binary passed or was run. |

## 5. Function map: active overlay

The following maps the current `overlay-source/` runtime. Static helper names
are included where they represent a meaningful subsystem boundary; trivial
formatting and individual UI widgets are grouped with their owning file.

### `rr_esp.c` — process, scheduling, gates, and diagnostics

| Function | Responsibility |
|---|---|
| `br_player_list`, `br_exclude_friend` | Expose the current roster to UI and bind/unbind session-only friend exclusions by identity. |
| `overlay_instance_acquire` | Enforce one interactive overlay instance and reject conflicting older instances. |
| `hklogf`, `hk_action`, `vk_to_id`, `hk_release`, `hk_deliver`, `kb_hook_proc` | Log and normalize hotkey press/release events from the low-level keyboard hook. |
| `game_focused`, `discord_overlay_focused`, `find_game_window`, `sync_game_window`, `raw_input_on` | Resolve the target window, ensure focus policy, and configure raw input/window ownership. |
| `br_config_maintenance`, `br_config_set` | Force unavailable/write-dependent settings off, validate bounds and update a setting by schema key. |
| `cfg_module_path`, `cfg_ensure_directory`, `cfg_path`, `cfg_save_at`, `cfg_load_at`, `br_config_save`, `br_config_load` | Resolve persistent config location, create its directory, serialize and validate profiles, and load/save the current `BR_Config`. |
| `delete_logs_in_directory`, `cleanup_overlay_logs` | Remove transient overlay logs in permitted locations; persistent config/account data are preserved. |
| `sendinput_move`, `aa_move_mouse` | Submit ordinary relative aim movement through `rr_drv_inject_move` first; fall back to `SendInput` (`path=3`) only when the driver delivered zero moves, and record success/failure and recovery. This is the actual backend for `aa_tick`. |
| `aa_clear_path`, `aa_tick` | Bridge LOS checks into target selection; request driver reselect on focus gain only, enforce gates, update lock, call `rr_aim_pick`/`rr_aim_step`, log diagnostics, and dispatch allowed mouse counts. |
| `sa_tick` | Publish a current eye/target pair to the separate silent-aim worker only when its focus, menu, camera and snapshot gates pass. |
| `demo_snapshot` | Create deterministic synthetic actors/camera for visual testing without game or driver data. |
| `overlay_exit` | Signal worker shutdown and close the overlay window without requesting driver unload. |
| `ReadThread` | Reattach when needed, call `game_snapshot`, publish a locked double buffer, update status, and pace reader work. |
| `frame_signature` | Hash camera, settings and visible snapshot values so unchanged frames are not repainted. Include any new draw-affecting field here. |
| `KeyPressed` | Edge-detect a virtual-key press rather than repeat while held. |
| `RenderThread` | Copy the published snapshot, run recoil/aim/silent ticks, then schedule invalidation at bounded cadence. |
| `OverlayProc` | Handle paint, timers, hotkeys/raw input, menu hit-testing, focus, and window lifecycle. |
| `out_open`, `out_close`, `out`, `check`, `run_selftest` | Open/close diagnostic output, print test results and run offline invariant checks. `--selftest` returns before live initialization. |
| `cls_of`, `run_probe`, `run_salook`, `inputtest_proc`, `run_inputtest` | Class-name and live-reader probes; input-test hook and timed raw-input diagnostics. These are not all offline. |
| `rr_log_stack`, `rr_crash_filter` | Capture exception context and write the overlay crash log. |
| `loot_hexdump`, `loot_dump_obj`, `ci_contains`, `loot_dump_entry`, `loot_report`, `run_lootdump` | Format and inspect loot-cache objects and classification. `run_lootdump` reads live target state. |
| `run_lootset`, `run_itemset` | Explicit write-oriented loot/item diagnostics; do not run as ordinary tests. |
| `cash_visited`, `run_cashscan`, `klass_name_at`, `cashcls_note`, `cashfind_report`, `run_cashfind` | Bounded graph/heap cash discovery and result reporting. Live scan modes access target memory. |
| `run_xfprobe`, `aimtest_yaw`, `run_aimtest` | Transform/camera and aim-calibration diagnostics; calibration requires valid current game snapshots. |
| `find_game_window_cb`, `find_game_window_for_pid`, `force_foreground`, `turn_angle`, `run_turnprobe` | Window lookup/focus and camera-response diagnostic. `run_turnprobe` can generate actual input; never treat it as offline. |
| `run_aimloop`, `run_partydiag`, `run_ctxread`, `find_game_threads`, `run_writetest` | Live aim-loop/party/context/thread diagnostics and explicit write test. `run_writetest` is not a safe selftest. |
| `cli_pause`, `run_chamdiag` | Optional command-line pause and cham/pose diagnostic report. |
| `WinMain` | Selects `--selftest`, `--demo`, and diagnostic modes before normal startup; otherwise initializes config/logging/window, driver-backed memory reader and workers. Check mode dispatch before adding startup work. |

**Ordinary aim gate order:** `aa_on` → activation key down → menu closed →
game foreground → valid/current camera → nonempty render snapshot → snapshot
age at most 50 ms. `aa_tick` resets the lock and steering state on a failed
gate. It also avoids repeating an input for the same snapshot or before the
minimum elapsed interval.

### `rr_game.c` — game discovery and snapshot production

This file is large because discovery, caches, geometry, and snapshots are
kept together. Follow the data path rather than moving code across subsystems
without preserving lock/generation assumptions.

| Function group | Functions and responsibilities |
|---|---|
| Status/config | `set_status` formats reader state; `game_status` copies it; `runtime_save`/`runtime_load` persist discovered candidates; `game_instance_mode`, `game_world_addr`, `game_battle_model`, `game_battle_entities`, `game_lens_debug`, `game_prim_offset`, and `game_dict_offset` expose validated state/diagnostic compatibility. |
| Cached motion and root validation | `motion_slot` finds/allocates per-object pose history; `class_named` checks a runtime class; `camera_validate` and `camera_near_local` validate camera identity/plausibility; `ascii_at` safely reads bounded ASCII. |
| Optional UnityEntry path | `roots_from_entry`, `character_dictionary`, `character_class_from_world`, `entry_component`, `entry_roots_unlocked`, `entry_roots`, and `game_entry_probe` resolve/test candidate global roots. `class_plausible`, `find_names`, and `find_class` support guarded runtime class discovery. |
| Actor/hidden cache | `hidden_object_find`, `hidden_object_position`, and `fill_entry` validate hide-object data and populate one cached character record. `game_scene_debug` exposes battle/updater/scan status. |
| Initial discovery | `char_scan_thread`, `scan_window`, `instance_scan`, and `scan_worker` search candidate process regions for character objects; `cam_scan_thread` and `find_camera_scan` search camera candidates. |
| World/battle discovery | `dict_looks_valid`, `probe_world_class`, `resolve_world_class`, `world_scan_range`, and `find_world_instance` locate/validate the world. `views_updater_valid`, `scene_search_thread`, and `scene_search` validate and locate scene links. `find_battle_for_world` and `find_views_updater` specialize that search; `battle_scan_worker` coordinates it. `probe_battle_class`, `resolve_battle_class`, and `find_battle_instance` resolve battle objects. |
| Party/name/mesh identity | `party_id_wrapper` reads a typed party ID; `cache_party_relationships` publishes verified roster membership and replicated party health; `game_party_diag` prints the chain; `cache_roster_identity` joins names/public IDs/clan/party; `cache_mesh_views` maps entity views to rig data. |
| Snapshot cache builders | `cache_from_battle`, `cache_from_world`, `cache_world_markers`, `cache_hide_objects`, `loot_delegate_value`, and `cache_loot` build validated character, marker, hide-object, and loot snapshots. |
| Reattach and loot API | `game_reattach_reset` discards process-specific anchors; `rr_local_player` returns the validated local model; `rr_loot_snapshot` copies the cached loot list; `rr_loot_refresh` refreshes it; `rr_loot_vacuum` counts or applies configured local loot modifications and must remain gated by backend capability. |
| Vehicles | `vehicle_seat_count` validates occupants; `cache_vehicle_render_root` and `cache_vehicle_views` resolve vehicle visuals; `vehicle_owner_role` resolves vehicle ownership metadata; `cache_vehicles` publishes vehicle data. |
| Render camera and heap diagnostics | `game_refresh_render_camera` updates a validated render camera; `list_regions` and `find_heap_regions` enumerate readable ranges; `pat_thread`, `scan_pattern`, `hit_thread`, `collect_hits`, `is_hit`, `add_cand`, `collect_candidates`, `probe_class`, `probe_camera_class`, `resolve_camera_class`, and `resolve_class` implement guarded class/pattern candidate diagnostics. |
| Inventory reveal bookkeeping | `reveal_duration_readable`, `reveal_exact_class`, `reveal_descriptions`, `reveal_instance_valid`, `reveal_patch_valid`, `reveal_io_read`, `reveal_io_write`, `reveal_scan_reset`, `reveal_collect_classes`, `reveal_scan_instance`, `reveal_apply_root`, `reveal_clear_root`, `inventory_reveal_tick`, `game_inventory_reveal_restore`, and `game_inventory_reveal_stop` validate, track, apply, and restore reveal-field patches. Check `rr_write_available` and the saved-original/identity invariants before touching this path. |
| Transform pool and mesh reconstruction | `xf_thread`, `xf_pool_init`, `xf_read`, and `skel_config` manage transform reads/config; `mesh_point` reconstructs a world point from transforms; `read_mesh_array` performs bounded native reads; `diag_native_names` and `diag_validate_bone_names` report mapping evidence; `cache_mesh_span`, `native_joint_belongs`, and `cache_cham_rig` build/validate mesh and rig links. |
| Cham/pose math | `cham_matrix_multiply`, `cham_local_matrix`, `vehicle_cham_matrix`, `read_vehicle_pose_batch`, and `diag_quat_similarity` implement transform composition and temporal pose diagnostics. `build_mesh_bones` builds the caller's semantic pose from a validated rig. |
| Camera/snapshot | `vehicle_marker_position`, `read_camera_from_local`, and `read_camera` resolve camera candidates; `game_pose_diag_init` primes pose diagnostics; `game_init` initializes discovery; `game_discovery_active` reports worker state; `game_is_aiming`/`game_shot_event` exist only under `RR_PORT_DIAGNOSTICS`; `snapshot_read` forms the validated player array; `read_frame_clock`/`frame_clock_changed` identify coherent game ticks; `game_snapshot` is the public snapshot boundary; `game_snapshot_current` checks that a camera still belongs to the current scene; `game_w2s_many` batch-projects points. |
| Pose diagnostics | `game_pose_diag_enable` resets/enables counters; `game_pose_diag_results` returns their snapshot. |

For health, the intended active path is character `PrivateModel` → `HealthModel`
→ `HealthData` wrapper → primitive payload, with max-health data and a party
replication fallback. A missing value must remain `-1`; never invent current
health from maximum health. See `rr_game.c`, `robrun_offsets.h`, and the
`show_health` guards in `rr_draw.c`.

### `rr_mem.c` — transport API

| Function(s) | Responsibility |
|---|---|
| `lock_init`, `lock_acquire`, `lock_release` | Initialize and use the process-handle/registration lock. |
| `rr_stat_calls`, `rr_stat_bytes`, `rr_stat_reset` | Read/reset transport counters. |
| `close_process_handles`, `nt_open`, `open_device`, `drv_cmd` | Manage target-related handles, open RtcIo, and perform one METHOD_BUFFERED command checking both packet and IRP status. |
| `read_version`, `register_pid`, `ensure_registered`, `rr_drv_open`, `rr_drv_close` | Enforce ABI/build/PID registration and own the device handle lifecycle. |
| `rr_drv_live`, `rr_drv_ready`, `rr_drv_build`, `rr_drv_last_error` | Expose transport state and last driver error. |
| `read_chunk`, `read_range`, `rr_read`, `scratch_get`, `rr_read_batch` | Perform bounded reads, split requests at the packet limit, merge/dispatch batch ranges, and publish only successful results. |
| `rr_write_available`, `close_write_handle`, `write_handle`, `rr_write` | Gate and implement the optional user-process write fallback. Treat availability as a feature gate, not a guarantee that every write succeeds. |
| `rr_ok`, `rr_u64`, `rr_u32`, `rr_i32`, `rr_f32` | Thread-local “last read succeeded” state and typed reads. A returned zero alone cannot distinguish a valid zero from failure. |
| `rr_stat_injected`, `inject_note_path`, `inject_call`, `inject_park`, `rr_drv_inject_moves`, `rr_drv_inject_move`, `rr_drv_queue_move`, `rr_drv_queue_reselect`, `rr_drv_poll_inject_result`, `rr_drv_inject_probe`, `rr_drv_inject_path`, `rr_drv_inject_available`, `rr_drv_reselect`, `rr_drv_reset_inject_path`, `rr_drv_inject_stat` | RtcIo mouse transport and telemetry. Aim ticks queue to a dedicated worker; a single latest-wins pending slot returns displaced deltas for carry, and completion results report exact driver `consumed` counts. The synchronous API remains for explicit diagnostics, the separate recoil worker, and offline tests. The worker retains the SERVICE/BUFFERED retry state machine and applies configured `SendInput` fallback only after zero driver consumption. |
| `open_query_handle`, `rr_query_region`, `rr_process_visible`, `rr_attach` | Region/process discovery and target process attachment. |
| `ioctl_ptr`, `rr_image_base`, `rr_peb`, `driver_modules`, `peb_module`, `rr_module`, `rr_modules` | Retrieve image/PEB information and enumerate modules through driver then PEB routes. |
| `rr_drv_hide_process`, `rr_drv_alloc_remote`, `rr_drv_get_context` | Legacy declarations whose support depends on the active build; they may intentionally fail. |
| `rr_scan` | Pattern scan a bounded module/process range. |

### `rr_aim.c`, `rr_draw.c`, and UI/render files

| File / function | Responsibility |
|---|---|
| `rr_aim.c: rr_aim_joint_info` | Return semantic joint metadata (rig index, fallback group, parent, mannequin position and radius). |
| `rr_aim.c: rr_aim_group_mask` | Convert configured hitbox group into a joint bitmask. |
| `rr_aim.c: aim_view_angle` | Validate a point and compute camera-forward angle used by bounded fallback selection. |
| `rr_aim.c: rr_aim_pick` | Filter invalid/local/hidden/dead/down/party/friend/role/range actors, project enabled joints, apply LOS/FOV and lock hysteresis, and record rejection counters. |
| `rr_aim.c: aim_response_ms`, `rr_aim_motion_point` | Map smoothing to a response time and optionally predict a point from bounded recent motion. |
| `rr_aim.c: aim_screen_angle`, `aim_servo`, `aim_emit_counts`, `rr_aim_step` | Convert screen error to angle, accelerate/brake a bounded servo, carry fractional counts, and reject nonfinite/extreme inputs. |
| `rr_aim.c: rr_aim_bone_in_group`, `full_rig_point`, `mesh_anchor`, `group_point`, `limb_point`, `rr_aim_visible_point`, `rr_aim_joint_point`, `rr_aim_point` | Resolve a valid measured rig/mesh/group point and optionally select a clear LOS point. |
| `rr_aim.c: rr_aim_last_stats` | Return the thread-local last-picker diagnostics. |
| `rr_draw.c: slot_color`, `role_color`, `player_color`, `player_role_label`, `role_badge_color`, `health_bar_color`, `weapon_level`, `corner_box` | Map config/role/health/weapon data to colors, labels, tiers and box geometry. |
| `rr_draw.c: cham_diag_enable`, `cham_diag_results`, `cham_visual_pose`, `cham_diag_sample`, `mesh_highlight` | Maintain identity-scoped visual pose continuity, collect diagnostics, and draw validated mesh highlights. |
| `rr_draw.c: fmt_num`, `fmt_copy`, `world_marker_visible`, `vehicle_mesh`, `draw_vehicle_cham`, `draw_loot`, `draw_esp` | Format values, filter marker classes, resolve vehicle geometry, and emit the frame's ESP layers. |
| `menu_imgui.cpp: br_get`, `br_start_menu`, `br_stop_menu`, `br_set_menu_visible`, `br_request_toggle`, `br_menu_initialize`, `br_menu_wndproc`, `br_menu_render`, `br_menu_shutdown` | Shared config/menu lifecycle, visibility, initialization, input forwarding, per-frame UI, and teardown. |
| `menu_imgui.cpp: release_account_avatar`, `download_account_avatar`, `create_account_avatar_texture`, `next_account_line`, `load_account_data`, `load_esp_preview_fonts` | Account avatar/data and font/preview support. |
| `menu_imgui.cpp: find_game_window_for_focus`, `checkbox_config`, `slider_meters`, `color_control`, `esp_preview_font`, `esp_preview_text_size`, `draw_header` | UI utility and common widgets. |
| `menu_imgui.cpp: draw_esp_tab`, `draw_radar_tab`, `draw_aim_tab`, `draw_colors_tab`, `draw_settings_tab` | Draw the five settings pages. Keep existing menu organization when adding controls. |
| `menu_imgui.cpp: aim_picker_position`, `aim_picker_hit_radius`, `draw_aim_mannequin`, `update_menu_mouse_input` | Mannequin joint picker geometry and menu mouse capture. |
| `gpu.cpp: gpu_init`, `gpu_ready`, `gpu_shutdown`, `gpu_size`, `gpu_begin`, `gpu_frame_ready`, `gpu_present`, `create_swap`, `release_target` | Initialize, resize, begin, validate and present the overlay device/swap chain. |
| `gpu.cpp: r_text`, `r_text_w`, `r_text_height`, `r_text_width`, `gpu_font`, `font_from_file`, `make_format`, `text_run` | Font selection and text layout/drawing. |
| `gpu.cpp: gpu_pen`, `r_line`, `r_line_c`, `r_rect`, `r_fill`, `r_ellipse`, `r_fill_ellipse`, `r_polyline`, `r_fill_triangles` | Primitive drawing API consumed by `rr_draw.c`. |
| `gpu.cpp: mesh_resources`, `ensure_batch`, `gpu_mesh_flush`, `chams_resources`, `gpu_chams_alloc`, `gpu_chams_draw` | Allocate and draw batched mesh/cham resources. |
| `gpu.cpp: gpu_record_error`, `gpu_last_error`, `gpu_d3d_device`, `gpu_d3d_context`, `gpu_set_menu_interactive` | Expose device/error state and synchronize menu input behavior. |
| `gpu.cpp: ensure_fb_staging`, `release_fb_staging`, `gpu_bitmap_upload`, `gpu_bitmap_draw`, `gpu_bitmap_release_all` | Bitmap texture staging/upload/draw/release, including optional framebuffer path. |

### Remaining active support modules

| File | Function-level summary |
|---|---|
| `rr_unity.c` | `u_valid` validates aligned pointers; `u_klass` gets a class pointer; `u_class_name` decodes class names; `u_is` checks expected type; `u_static_fields` gets static storage; `u_string` copies a bounded managed string; `u_chain` follows validated offsets; `u_list`, `u_array`, `u_dict` validate container shapes; `u_dict_value_offset` samples entry layout; `u_find_float` performs a bounded diagnostic float scan. |
| `rr_chain.c` | `trim` cleans expression text; `find_sym` locates a symbol; `chain_load` parses definitions; `eval` resolves nested expressions with depth/cycle limits; `chain_addr`, `chain_defined`, `chain_count`, `chain_name`, `chain_value` expose parsed chains. |
| `rr_weapon.c` | `trace_pointer` and `trace_type` validate weapon links; `rr_weapon_recoil_status`/`rr_weapon_spread_status` expose worker state; `worker` samples the weapon feature chain; `rr_weapon_start`/`rr_weapon_stop` own its thread. |
| `rr_recoil_input.cpp` | `armed` checks activation/fire state; `allowed` checks current runtime gates; `rounded` and `smooth` handle deterministic playback math; `playback` emits scheduled compensation; `worker` waits for allowed/armed state; `rr_recoil_publish`, `rr_recoil_start`, `rr_recoil_stop` are the C ABI/config/lifecycle. |
| `rr_silent.c` | `rr_silent_status`, `rr_silent_writes`, `rr_silent_failures`, `rr_silent_polls`, `rr_silent_skips`, `rr_silent_input_writes` expose counters; `rr_silent_mode`/`rr_silent_idle` publish state; `sa_input_ok` and `sa_chain` validate input chains; `silent_write_look` and `silent_write_input` perform gated writes; `silent_writer`, `rr_silent_start`, `rr_silent_stop` own the worker. |
| `rr_los_geom.c` | `sub`, `dot`, `cross`, `plus`, `scale`, `clamp01`, `finite3`, `arr`, `local_point` are pure vector/coordinate helpers; `rr_los_aabb_segment`, `rr_los_box_segment`, `rr_los_triangle_segment`, `rr_los_capsule_segment`, `rr_los_hull_segment`, `rr_los_static_trace` perform pure segment intersection queries. |
| `rr_los_capture.c` | `read_chunked`, `class_has`, `read_array`, `read_list_nodes` validate/copy target collision data; `rr_los_capture_static`, `rr_los_capture_runtime` create owned snapshots; `rr_los_capture_free`, `rr_los_runtime_free` release them. |
| `rr_los_runtime.c` | `runtime_box`, `body_ignored`, `terrain_trace` create and test runtime collision geometry; `rr_los_runtime_trace` is the runtime trace entry point. |
| `rr_los.c` | `clear_locked` clears cached state; `source` validates world/data identity; `los_worker` refreshes capture; `rr_los_start`, `rr_los_stop`, `rr_los_check` manage/query it. |
| `rr_aimlog.c` | `aim_dir`, `aim_build_path`, `aim_utf8_path` resolve log location; `aim_rotate`, `aim_write_header`, `aim_open_locked`, `aim_close_locked` own file lifecycle; `aimlog_init`, `aimlog_shutdown`, `aimlog_enabled`, `aimlog_path_w`, `aimlog_path_a`, `aimlogf` expose the persistent logger. |
| `rr_discord_fb.cpp` | `discord_log` reports integration errors; `discord_fb_connect` validates/maps a target framebuffer; `shared_buffer_capacity` checks capacity; `unpremultiply` converts pixel channels; `rr_discord_fb_disconnect` and `rr_discord_fb_connected` manage/report the connection. Publishing is performed in the rest of this module's frame path. |
| `rr_weapon_icons.cpp` | Provides bounded weapon-name normalization and lookup against `weapon_icon_data.inc`, then uploads/draws/releases icon textures through GPU helpers. |
| `rr_spawn.c`, `rr_nodescan.c`, `rr_classscan.c`, `rr_find.c` | Diagnostics/utilities: process/overlay spawn, node scan, class/name/pointer scan, hit de-duplication and reporting. Their “run” entry points may attach to the live game; do not invoke merely because they compile. |

## 6. Loader, trust, and driver source map

### `loader/loader.cpp`

The loader is a Win32/DX11 ImGui application driven by the `State` enum near
the top of the file. Its lifecycle areas are:

| Area | Functions and responsibility |
|---|---|
| State/log/resource helpers | `now_ms`, `safe_release`, `set_state`, `post_driver_log`, `extract_resource`, `ensure_directory`, `log_driver_identity`, `init_driver_identity_log`. |
| Version/update helpers | `parse_version_triplet`, `version_is_newer`, `update_attempt_marker_path`, `read_update_attempt_marker`, `write_update_attempt_marker`, `clear_update_attempt_marker`, `validate_loader_pe`, `powershell_quote`, `write_utf16_script`, `update_thread`. These parse version markers, bound update loops, validate payloads, and run the updater. |
| Driver/service lifecycle | `driver_version_matches`, `query_service_state`, `stop_service_once`, `verify_driver_signature`, `install_or_update_signed_driver`, `log_service_status_detail`, `terminate_orphan_runtime`, `recover_pending_service`, `clear_stale_device_symlink`, `start_installed_driver_only`, `start_signed_driver`, `request_signed_driver_start`, `driver_start_worker`, `set_driver_identity_error`. These own resource-110 extraction, signature/service/device/build checks, worker execution, and recovery. `stop_service_once` is a defensive logging no-op that never sends `SERVICE_CONTROL_STOP`; normal runtime/cleanup paths finalize only the overlay and leave the demand-start service loaded. This is the hazardous path blocked by the current 4090/4091 driver findings. |
| Preconditions/process lifecycle | `process_is_elevated`, `is_discord_executable`, `find_elevated_discord`, `find_process`, `refresh_prereqs`, `launch_overlay`, `prepare_runtime_payloads`, `cleanup_overlay_logs_in`, `cleanup_temp_payloads`, `cleanup_loader_logs`. These locate prerequisites, start the embedded overlay, monitor/clean temporary files and keep persistent config/logs. |
| Identity/credentials/API | `compute_hwid`, `get_creds_path`, `load_saved_creds`, `save_creds`, `jstr`, `jint`, `jbool`, `http_get_bytes`, `http_get_api`, `parse_login_response`, `startup_check_thread`, `launch_status_check_thread`, `begin_launch_status_check`, `auth_thread`, `start_login`, `start_register`. These implement local credential state, HTTP/API parsing and asynchronous login/status work. Review privacy and secret handling before changing. |
| UI | `load_logo`, `set_red_theme`, `render_logo_centered`, `render_close_button`, `render_user_banner`, `render_frame`, `init_d3d`, `init_rtv`, `wnd_proc`. These own ImGui frame layout, D3D11 and Windows messages. |
| State machine/entry | `state_tick` advances startup/login/connected/driver/game/launch/running/error states (the old reboot-prompt states were removed); when the game or overlay ends, `S_RUNNING` finalizes only the overlay and returns to `S_CONNECTED` without stopping the driver. `wWinMain` initializes the window, workers, message loop and shutdown. |

`LOADER_VERSION` is in `loader/loader.cpp`. The root build invokes
`tools/bump_version.ps1` against that file before building, so running the root
script modifies the source version and overwrites several package outputs.
Stage a copy first when producing an isolated build.

### `loadercf/trust.cpp`

`trust_set_stage_logger` sets the loader callback; `stage_log`/`stage_logf` and
`trust_log` report trust stages. `load_resource` accesses embedded public
certificates; `sha256_hex` and `thumbprint_bytes` compute/parse identities;
`cert_exists_in_store` avoids duplicate certificate installation.
`trust_install` installs the embedded chain; `trust_install_chain_from_image`
extracts/installs the chain associated with a driver. `winverifytrust_file`,
`extract_signer_thumbprint`, and `pe_digest_cb` validate the signed PE and
expected signer; `trust_verify` is the public verification operation.
`trust_remove` and `trust_clear_revocation_cache` are cleanup/cache operations.

### Kernel and shared-driver directories

| Path | Main units and role |
|---|---|
| `rtcio/rtcio.c` | RtcIo kernel implementation. `DriverEntry`/`RealInit` initialize the device; `DriverDispatch`/`HandleIoctl` process the ABI; `RegisterPid`/`IsPidAllowed` gate registered memory reads; image-size/hash helpers implement identity; trace/APC functions implement the separate trace IOCTL; `RtcioRingLog` provides diagnostics; `RtcioFindService` and the queue/device discovery functions are the risky legacy MouClass path; `RtcioPnpNotify`, alias helpers, and `DriverUnloadDummy` handle device/PnP/unload lifecycle. See `rtcio/DRIVER_REPORT.md` for the detailed function-by-function analysis and the 4090/4091/4092 distinction. |
| `rtcio/rtcio_abi.h` | IOCTLs, packed request/response and feature packet layouts. ABI assertions are critical. |
| `rtcio/build.bat`, `rtcio/sign_kingteller.ps1` | WDK source build and protected signing workflow. The current build emits an unsigned build-4096 / ABI-v3 candidate; signing is a separate blocked operator step. |
| `rtcio/probe/` | Device/version/queue diagnostics and historical output. Probe scripts can open a live device or inject; inspect the exact command before use. |
| `drivers/kdrv4-mouclass/driver4mc.c` | Separate MouClass fork, not an alias for RtcIo. Its build/summary/IOCTL header are in the same directory. |
| `driver/driver.c`, `driver/kdrv_ioctl.h`, `driver/driver.vcxproj` | Related base driver/project and packet declarations; root package build does not directly compile this WDK project. |
| `shared/kdrv_shared.h`, `shared/kdrv4mc_shared.h` | Cross-component build ID and packet declarations. Change only in lockstep with user/kernel code. |
| `tools/loader/nvvhci.sys` | Staging input for embedded resource 110: unsigned build-4096 / ABI-v3 candidate (51,712 bytes, SHA-256 `65E6AA4A26CFE7FC36152BF76FAA5A58313C12458F8A4516FAE0AD1316AA2D67`). Do not launch or install it. The old signed SYS and matching unsigned loader are in `..\backup\`. |
| `tools/bump_version.ps1`, `hash_embedded_resources.ps1`, `package_versioned_loader.ps1` | Bump loader semver, extract/hash/compare embedded resources, and create a version-marker-checked artifact. |

`rtcio/DRIVER_REPORT.md` is more current than the older `docs/mouclass-resolution.md`
or `docs/driver-fork.md` for RtcIo's crash and source status. Those older docs
describe different drivers/builds and must not be treated as permission to
load a candidate.

## 7. Alternate Stage 21 implementation and historical evidence

`recon/stage21/` contains `overlay.cpp`, `build.bat`, `tools/live_dump.c`,
identity/evidence notes, and `lib/`. The library includes:

- `snapshot_writer.c` and `live_verified_reader_stage20.c`: in-process reader
  and snapshot writer; the `stage20` name is historical.
- `live_state.h`: packed shared producer/consumer ABI with sequence/pinning
  protocol. Any ABI change requires both sides and assertions to change.
- `overlay.cpp`, `study2_esp.cpp`, `study2_recoil.cpp`, `aimbot2.cpp`: the
  alternate renderer/aim/recoil implementation.
- `study2_*.inc`, `weapon_icon_*`, `resource.h`, `.rc`, images: included
  features/resources for that separate build.
- `fields_map_*.txt`, `DUMP_AUDIT_*`, `FORENSIC_REPORT.md`,
  `AIM2_INPUT_OUTAGE_*`, `OVERLAY_EVIDENCE.md`, `SKELETON_EVIDENCE.md`,
  `TECHNICAL_REPORT.md`, `STATE.md`, and `TASKS.md`: evidence or dated task
  reports. Match the report's date/PID/version to the question before using it.
- `HANDOFF_FOR_NEXT_AI.md` and `PROMPT_FOR_EXECUTOR_AI.md` contain old,
  workspace-specific instructions and must not override this project’s current
  source/build boundary or the current task.

Use `docs/FUNCTION_MAP.md` for additional function names in this tree, but
remember that the root `build_loader.bat` currently builds `overlay-source/`.

## 8. Build and verification workflow

### Root loader build

From a clean/staged Windows x64 copy with VS 2022 C++ tools and Windows SDK:

```bat
build_loader.bat
```

The script:

1. finds/calls `vcvars64.bat`;
2. bumps `LOADER_VERSION` in `loader/loader.cpp`;
3. calls `overlay-source/build_port.bat`, overriding `RR_OUTPUT` to the
   `recon/stage21/` output path;
4. copies the overlay to `loader/brasamain.exe`;
5. compiles `loader.cpp`, `loadercf/trust.cpp`, ImGui and `loader/loader.rc`;
6. verifies resources 104, 110 and 120–122 against source payloads;
7. writes copies to `loader/`, `recon/stage21/`, and `artifacts/`, plus the
   versioned loader artifact.

The resource check proves packaging consistency, not safe driver behavior or
game compatibility. Preserve `build_logs/build_loader.log` and
`build_logs/embedded_resources.log`.

### Offline tests

- `overlay-source/check_offsets.bat`: compile-time offset assertions and
  synthetic target/documented-link tests.
- `overlay-source/aim_speed_test.c`: pure math/filter/steering tests; supplies
  a synthetic projection and does not send input.
- Embedded `--selftest --no-pause`: offline overlay selftest; dispatch occurs
  before ordinary reader startup.
- `--demo`: synthetic snapshots for renderer/menu checks; aim input is disabled
  in demo mode.
- Standalone harnesses such as `mesh_safety_test.c`,
  `weapon_patch_test.c`, `reveal_patch_test.c`, `transport_test.c`, and
  `silent_aim_test.c` should be run only after reviewing their exact compile
  dependencies and side effects.

### Runtime modes are not unit tests

The overlay has explicit modes such as `--probe`, `--inputtest`, `--lootdump`,
`--lootset`, `--itemset`, `--cashscan`, `--cashfind`, `--aimtest`,
`--turnprobe`, `--aimloop`, `--partydiag`, `--ctxread`, `--writetest`,
`--chamdiag`, and scanner modes. Some only read live process data; some can
send input or write memory. Read `WinMain` dispatch and the selected `run_*`
implementation before invoking any mode. `--turnprobe` is not an offline
steering test; `--writetest` is explicitly write-oriented.

### Runtime logs/settings

- Persistent aim log: `%LOCALAPPDATA%\BrasaCheats\RobRun\aimbot.log`
- Persistent user config: `%LOCALAPPDATA%\BrasaCheats\RobRun\CoreRR.cfg`
- Loader service lifecycle: `%LOCALAPPDATA%\BrasaCheats\loader_driver.log`
- Trust installation: `%LOCALAPPDATA%\BrasaCheats\loadercf_trust.log`
- Temporary overlay status/output: loader-owned temp directory and/or
  executable directory, depending on mode.

For aim failures, start at the first `gate-change` and establish:
`aa_on`, bind state, `menu`, foreground PID, target PID, camera validity,
snapshot-current result, entry count, and age. Only if the gate is `ready`
should target filters, projection/FOV, counts, `inject-fail` driver status
(`path`, `svc`, `buf`), `path=3` fallback lines, and camera response be
investigated in order. Do not tune `rr_aim_step` to compensate for
`pid=0`, no camera, an empty snapshot, stale data, a closed input gate, or
failed input dispatch.

## 9. Offset/update rules

The active overlay's `rr_build_offsets.h` identifies a local ROB RUN build and
deliberately disables unverified static type-info RVAs. `robrun_sdk_offsets.h`
and `robrun_offsets.h` document semantic names, layout assumptions and dump
provenance. A future game update requires matching local `GameAssembly.dll`
and `global-metadata.dat`, a fresh dump, exact module fingerprints, and runtime
class/field/object-chain validation.

Required rules:

- Never “fix” `OFFSETS STALE` by editing only the expected hash.
- Keep static RVAs, instance offsets, metadata assumptions, signatures and
  module fingerprints separate; a `newest_dump` comparison is not proof that a
  production path uses that candidate.
- Check object class/type, bounds, finite values, counts, scene identity, and
  read success at each important hop. A readable pointer is not proof of a
  valid object.
- Keep unknown distinct from false/zero. Example: unknown health is `-1`;
  unknown armor is not “no armor.”
- Invalidate cached pointers/poses on PID/world/camera generation changes.
  Never transfer a cached pose merely because a new object is nearby.
- Keep raw game binaries, dumps, account data, tokens, certificates with
  private keys, and `.pfx` material out of commits.

See `docs/OFFSETS_AND_DUMPS.md` for the formal dump workflow.

## 10. Recommended change procedure for the next AI

1. Confirm the workspace path and read this guide plus `SECURITY.md`.
2. Inspect the current source and exact build script before editing. Check
   whether the requested code belongs to `overlay-source/` or the alternate
   `recon/stage21/` build.
3. Preserve all user changes and existing artifacts. Stage isolated builds
   under `%LOCALAPPDATA%\Temp\opencode\...`; the root build modifies the
   loader version and overwrites output copies.
4. For a feature change, trace producer → shared type/config → consumer →
   renderer/input; update snapshot hashing and tests when a new field affects
   rendering or selection.
5. Run only offline checks unless a safe runtime build and explicit runtime
   authorization exist. Current 4090/4091 driver findings block runtime launch.
6. Report exactly what compiled, which offline tests ran, which artifact was
   produced, its hash, and what remains unverified. Never state “works in game”
   from source inspection or a successful build.
