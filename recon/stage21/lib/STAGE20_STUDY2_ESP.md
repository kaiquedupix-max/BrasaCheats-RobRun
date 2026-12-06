# Stage 20: Study2 ESP reconstruction

> **Historical note (2026-12-01):** This document records Stage 20 rendering and world-marker behavior only. Its original claim about which binary the loader selected is stale; the current package graph is in [the function map](../../../docs/FUNCTION_MAP.md) and [build guide](../../../docs/BUILD_AND_DEPENDENCIES.md). Treat runtime observations below as dated evidence, not current validation.

## Player ESP

`study2_esp.cpp` and `study2_esp.h` implement a separate renderer for players and world markers. The Stage19 player, skeleton, radar, loot, and ground-item draw block is not called by Stage20.

- Compose a row-major world-to-clip matrix from the runtime-validated BattleCameraModel basis and latest plausible FOV. A separate camera seqlock publishes the matrix, basis, dimensions, FOV, QPC, and sample time independently from the actor table.
- Project only finite clip values with `w > 0.001` and map normalized coordinates to the viewport.
- Use the 22 canonical pose slots and the published dynamic parent chain. Reject stale pose data, skip missing endpoints and links over 2.5 world units, clip skeleton segments, and draw the outline/core passes.
- Derive boxes from projected fresh pose points. The estimated-height fallback stays optional.

## Item and world-marker ESP

`study2_world_items.inc` replaces the Stage19 rare-item and loot-marker producers in Stage20. It follows Study2's `WorldEntitiesModel -> WorldEntitiesSetModel -> typed model -> typed position model` path and its class/identity/position checks. The world-field and position offsets come from the Study2 static table, not the Stage19 item collector.

The exact-position families implemented are containers, access entities, loot, vehicle loot, doors, vehicles, cars, helicopters, cargo, and grenades. Each category checks its wrapper/model class, position-model class, identity where Study2 supplies an identity field, finite coordinates, duplicate IDs, and a stable dictionary/array header. Scanning is incremental at 16 entries per ordinary family and 64 per moving-vehicle family per 150 ms refresh; output is capped at 96 markers per family and 1,024 total. Container markers are limited to 25 m at render time.

The configured world range now filters every Study2 world marker; the stricter 25 m container cap still applies.

The Misc tab now exposes Study2 per-family scan progress and positioned-marker counts. It reports the ten exact-position families; metadata-only families remain explicitly excluded from drawing.

Study2 marks other world dictionaries as coverage-only and does not establish their live position path. Stage20 does not draw those entries. Study2 also does not establish per-item rarity or item-description names in this collector, so Stage20 uses category labels and does not infer rarity or invent item positions.

## Reader boundary and verification

The existing read-only memory transport and actor/pose infrastructure remain shared. Stage20 has its own Study2 player renderer and world-marker collector/renderer. Stage19 files are left untouched. The target game and driver have been launched during live diagnosis; successful compilation still does not verify the runtime behavior of a new candidate.

## Camera publication and map transitions

The camera worker retains the last valid matrix and its original timestamp during a failed sample. The renderer accepts that camera for at most 1,500 ms while the map rebinds. FOV source status, CinemachineBrain, and fov_stable no longer gate ESP drawing; a cached or default projection FOV can still affect box scale. Actor publication remains seqlock-protected. The writer resets the entity count and clears only slots it reuses; readers validate sequence parity and frame identity, while `ready` is informational.

Dictionary topology is rescanned every 100 ms, or every 50 ms during a rebind. Cached actor positions are still read for each published actor frame. The writer logs measured actor publish frequency and average/maximum interval; this is the evidence to compare against the reported visual cadence. An unstable dictionary capture now retains the last coherent actor list for up to 500 ms (previously 100 ms), while scene invalidation still invalidates frame identity and the reader retains its last valid frame only until its normal age gate expires. If a live per-frame position read fails, the publisher may use the last validated dictionary position for up to 250 ms; valid live reads remain preferred.

The actor table and per-actor metadata now live in two pinned buffers. The reader pins the selected active buffer, copies it, and verifies that both the seqlock sequence and active-buffer index stayed stable. The writer fills only the inactive buffer and defers a publish if a reader still holds it. Camera publication remains in its separate camera seqlock. The reader holds the previous nonempty actor frame through one isolated empty frame; the second consecutive empty frame is accepted. Per-frame origin diagnostics are sent to the debugger, with a one-second copy in the normal log file so logging does not flush the file on every actor publish.

The external layered window recalculates its game bounds when Windows broadcasts `WM_DISPLAYCHANGE`; normal foreground synchronization continues to handle visibility and per-frame bounds.


## Loot list coverage

The ten Study2 families retain their existing checks. A bounded supplemental collector resolves the twelve requested WorldEntitiesModel list names using runtime FieldInfo. It accepts reference fields whose live wrapper is WorldEntitiesSetModel, model fields named PositionModel or InteractPositionModel, and X/Y/Z fields whose runtime type is R4. Entries require finite coordinates and a distance no greater than 150 m. Markers are deduplicated by model address across both collectors.

The supplemental lists have not been exercised against the current live map yet. Lists that do not match the runtime wrapper or position model contract are skipped and counted; the runtime log must identify which names resolved before claiming all twelve are covered.

## Aim write validation

PlayerRotationInputModel remains a separate feature gate from ESP. The writer requires runtime FieldInfo entries named _yaw and _pitch, both with type R4, reads their actual offsets and values, and logs a 64-byte object dump before enabling writes. A write stages the smallest span covering the two fields, preserves intervening bytes, and writes only those two floats. The reader logs requested and read-back yaw/pitch, wrapped yaw error, pitch error, and age after each write.

The current candidate replaces camera-versus-field heuristics with an explicit calibration button. While the player is stationary, it writes pitch +20 and -20, checks live camera `forward.Y` movement and readback, restores the original angles, then writes yaw +20 and determines direction from the XZ forward-vector cross product. It saves both signs, UTC calibration time, and the GameAssembly full-file SHA-256 in the user config. A build SHA mismatch blocks aim writes until recalibration. Normal aim computes target world yaw and the signed pitch formula, then applies the configured smoothing interval. This is compiled but not yet verified live; the above/same-height/below target checks and 20 activation check remain pending.

## Current actor-dropout diagnosis

The supplied trace showed successful position reads and a bad range origin: `(355.08, 11.41, -120.49)` was compared with `(15.31, -494.91, -10.20)`, yielding 619.65 and failing the old 500-unit cap. The candidate now prefers the FieldInfo-validated local-player transform, falls back to the camera, checks the chosen origin against the prior accepted actor centroid, and uses the centroid when the origin differs by over 100 Y units while actor heights are coherent. With no prior centroid it marks the source unverified and skips range filtering for that frame. The range cap is configurable, default 1,000 units; it uses horizontal distance while the origin is not verified and full 3D distance once verified.

The candidate emits `[OVERLAY:ACTOR:ORIGIN]` with origin source, trust flag, corrected `dy`, raw `dy`, horizontal distance, accepted count, cap rejections, origin rejections, cap value, and read-failure counters on every actor publish via `OutputDebugString`; it mirrors the latest line to the file once per second. On source/base changes it also emits the raw 48-byte origin structure. The code fix is compiled, but the accepted reference sample and ten-minute continuity criterion still require a live run.

## Build identity

Startup retains the live driver-read GameAssembly .text hash and additionally hashes the GameAssembly file beside the running executable and exact loaded metadata bytes. The current install reported GameAssembly SHA-256 94c2170240de55f755a3cc6f233c7cd5e11277ef721186ed51b4437fbaf29871 and metadata SHA-256 98b301bb30660de00e137e70d933a7d0b1507f780e021d3740ee5152e1126ead. Its live GameAssembly timestamp, image size, and .text hash matched the reference, and its metadata header was FAB11BAF/version 39 (0x27). The previous full-file reference hashes differed; runtime class, signature, and FieldInfo checks still gate all offsets.

## Discord integration status

The current candidate keeps the existing separate layered, transparent, no-activate tool window. The streamproof checkbox applies WDA_EXCLUDEFROMCAPTURE only when enabled and defaults to WDA_NONE so ordinary capture can include the ESP. The window is placed topmost with no activation and reasserted every 500 ms, immediately when a foreground `DiscordOverlay*` or `DiscordHook*` class is detected. Click-through remains active when the menu is closed. Discord stream capture and z-order have not yet been verified on the target PC.

## Stage20 stability candidate — 2026-12-02

The source changes are in `snapshot_writer.c`, `overlay.cpp`, `study2_overlay.inc`, `live_state.h`, `study2_aim.h`, and `study2_aim.cpp`. The matrix builder and camera seqlock layout/publication, `Project`, pose interpolation and 50 ms cap, 1,500 ms age limit, actor publish cadence, and informational `ready` semantics are unchanged. The reader now keeps the last coherent independent camera sample across an invalid sample and no longer rebuilds the Study2 draw camera from actor-frame camera fields. The driver source and mapper flags were not changed.

Build succeeded for `BrasaCheats_RobRun_Stage20_stability_calibration_discord_candidate.exe` (2,421,248 bytes; SHA-256 `A43114565C2356127520C32E5C1169DACFEBB273FC7E3C9E9877A8AF7D13D70B`). It was not launched. Runtime acceptance is still pending: confirm the reference actor becomes accepted; run continuous movement for 10 minutes; inspect blink suppression; run aim calibration and the three vertical target checks; test a map transition; and verify Discord capture with streamproof both off and on. No live measurements are claimed here.

## City-map FOV rebind candidate — 2026-12-02

The FOV resolver now treats PID, scene, and active-camera changes as a new context. It clears the cached updater/brain and immediately reruns the validated chain/scan; candidates are rejected if the context changes during their ten-sample validation. Ordinary local-player and vehicle motion still resets camera-motion smoothing without triggering a full FOV scan. The independent camera worker publishes a fresh matrix only while its FOV source is validated for the current context and is no older than 1,500 ms. If that source is lost, it retains the previous matrix and its original timestamp, preserving the existing renderer grace window instead of making a 37°/60° fallback look fresh.

The previously running build's latest log repeatedly reported `source=CurrentCameraState.Lens.FieldOfView`, `fov=60.000`, `stable=yes`, using brain `0x2754E1F0C40` and updater `0x2754A50D690`. The current dump confirms `CinemachineBrain.CurrentCameraState` at `+0xB0`, `CameraState.Lens` at `+0x00`, and `LensSettings.FieldOfView` at `+0x00`. Therefore this 60° reading is a type/layout-valid source, not the source-less 60° fallback; runtime verification must confirm whether a fresh city-map rebind selects the active camera chain or still returns this value.

Build succeeded for `BrasaCheats_RobRun_Stage20_city_fov_rebind_candidate.exe` (2,422,272 bytes; SHA-256 `E26BD0C5427411693C58FF42B520026F084AD1E23CD267599261BE02743E5195`). It was not launched. The matrix builder, camera seqlock layout, `Project`, pose interpolation, actor cadence, driver, mapper flags, and Secure Boot configuration were not changed. Runtime confirmation on both the initial and city maps remains pending. The aim path remains write-gated until the existing stationary, build-keyed angle calibration is run; no aim behavior is claimed as fixed.

## Presentation rebuild

- ESP and world-marker labels now use the selected TrueType font. Font atlases rasterize at 32 px with oversampling; visible text is clamped to 16–24 px. Draw-list line and fill antialiasing are explicitly enabled.
- Skeleton rendering keeps the previous and latest validated pose per actor and interpolates them at render time using the observed pose interval, capped at 50 ms. Pose freshness is still checked against the latest source sample; there is no unbounded extrapolation.
- Canonical slot 4 (`m_head_1_jnt`) now renders as a round head outline. Its projected radius uses neck-to-head spacing when available; the optional head dot remains a separate setting. Head-only, simple, and full skeleton modes now draw distinctly.
- Recoil input handling lives in `study2_recoil.cpp` as a separate Study2-derived state machine, gated by menu state, foreground game window, local-player validity, primary-fire input, and active aim lock.
- Vehicle transform data is now kept separate from a seated actor's own root. The actor renderer uses the actor's validated position/pose for its bounds; the car marker uses the Study2 vehicle transform. The basis-camera fallback orthogonalizes forward/right/up before projection to prevent elevation-dependent vertical drift.
- The vehicle pass now checks that an occupied actor's cached car transform is within 12 m of that actor. A seated pose is accepted only when every published joint remains within 4.5 m of that car transform; otherwise the renderer uses a compact marker at the validated car position instead of projecting a full body from mismatched coordinates. Radar and off-screen arrows use that same car position when valid.
- The Study2 actor renderer now respects the existing state-label, occupied-vehicle-label, and local-view-angle controls. The angle HUD is computed from the published forward vector; downed/dead and occupied-vehicle labels are independently switchable.
- Adaptive estimated boxes now use the recovered downed posture height. The fallback is limited to non-vehicle actors without a fresh pose.
- The off-screen arrow range is now independent from the normal visual range, so arrows can remain available for farther actors without drawing their full ESP.
- The periodic Study2 ESP log now reports rejected seated poses, compact car-marker fallbacks, and seated actors without a validated car root, so the next in-game capture can distinguish bad pose coordinates from missing vehicle data.

This remains a behavior-level reconstruction from recovered Study2 evidence, not a verified exact clone. Player action tags, movement, armor amount, ammunition, and vehicle type/seat stay unavailable where the recovered live data path is not validated.
