# RobRun overlay and loader — remaining verification

Last updated: 2026-12-11, after reviewing the current `%LOCALAPPDATA%\\BrasaCheats\\RobRunOverlay.log` and `RobRunWriter.log` plus the checked-in source. This update separates the current capture from older v1.0.36/v1.0.68/v1.0.69 notes below; the current overlay log starts in a no-data startup state, while the writer log reports `build_id=4085`. Do not treat a later read-only ring/capacity capture as evidence of the queue state during an earlier outage.

## Current problem-by-problem repair plan

Each item lists the observed failure, what the available evidence establishes, the likely fault domain, a concrete repair path, and a pass condition. The cause remains a hypothesis until the indicated controlled capture reproduces and correlates it. Do not change or replace the active runtime or signed driver as part of diagnosis.

### 1. Aimbot movement intermittently rejected (`ERROR_NOT_FOUND`, Win32 1168)

- **Problem:** Targeting and movement calculation can continue while the mouse injection fails, making the aimbot appear to stop intermittently.
- **Evidence:** The current `RobRunOverlay.log` has 30 `win32=1168` occurrences across overlay/writer logs and 55 `MouClass returned NOT_FOUND` occurrences in the overlay. At overlay lines 6050–6060, frames have a valid target and nonzero `step`, then the callback route reports `consumed=0`, the direct route reports NOT_FOUND, and `[AIM2:STALL]` records rejected input. Releases with `key_down=0` when the right button is up are expected and must not be counted as failures. A later read-only driver capture reportedly saw queue capacity 99/99 and successful injections again; it proves recovery later, not queue state during the earlier 1168.
- **Likely cause (not yet proven):** The cached direct MouClass device reference becomes stale or temporarily unresolvable during device/PnP churn. Both IOCTL routes failing together suggests a shared driver/device-resolution problem, not target selection. In `rtcio/rtcio.c`, `RtcioGetDirectReferences` keeps the cached device unless `g_mc_reselect_pending` is set; current source sets that flag on `STATUS_DATA_ERROR`, but a resolution failure returned by `RtcioResolveDirectLocked` can leave retries failing while no valid cache is established.
- **Repair plan:** Add bounded, rate-limited recovery for a failed cached-device lookup/injection: classify `STATUS_NOT_FOUND` separately from bad queue snapshots; clear and re-resolve only when reference/device validation indicates the cache is stale; retain the current anti-flap rule that does not reselect merely because a ring entry was not consumed before a short timeout. Keep one retry per request at most and preserve existing focus/key gates. Add counters for resolve attempts, selected `PointerClass` index, status, queue snapshot validity/capacity, PnP/reselect reason, and recovery latency, without logging pointer contents beyond the existing diagnostic policy. Do not modify/sign/install the active driver until the isolated build and controlled test pass.
- **Verify:** In a controlled test, capture the same monotonic timestamp window across overlay log and driver ring. Confirm each 1168 is followed by a bounded recovery or a persistent, explicit reason; healthy input succeeds after device re-enumeration; no retry storm; no regression in ordinary input. Keep expected key-up releases separate in the report.

### 2. ESP/camera unavailable or slow during startup/map transition

- **Problem:** ESP has no usable projection while the camera/FOV and actor sources are absent or recalibrating; long invalid periods delay the first coherent frame after a map transition.
- **Evidence:** The current overlay log begins with `scene_ready=0`, `camera=0`, `fov=0`, zero entities/poses and all S1–S8 gates failing (lines 13–28). It reports `reason=calibrating` at 313 ms and `reason=invalid` at 8016 ms (lines 29 and 55), with 16 calibrating and 241 invalid notices in the current writer log. Camera-generation resets clustered in bursts are documented in prior captures, but current startup entries alone do not prove a map change caused this particular startup wait.
- **Likely cause (not yet proven):** Camera/FOV generation is being rebound or not yet reacquired while actor/scene discovery is incomplete; ESP is correctly withholding projection when no coherent camera exists. Repeated invalidation or a slow resolver could extend that safe no-draw interval.
- **Repair plan:** Add an explicit transition state machine (old scene, transition, new scene validated) using the existing generation/context checks. Separate camera identity changes from entity-dictionary/roster churn; do not bump camera generation for actor-only changes. On transition, invalidate old actor/pose data immediately, keep only the existing short bounded camera bridge (never draw stale entities), and resolve camera/FOV/actors concurrently where safe. Instrument each generation bump with the exact triggering identity/context delta and per-stage timings. Add a readiness condition requiring a fresh stable FOV, coherent camera matrix/basis, matching generation and current-scene actors before first ESP publication.
- **Verify:** Record a real map transition start/end marker and measure time to fresh camera, stable FOV, first actor snapshot, first valid pose and first ESP draw. Confirm no old-map actor is drawn and no generation churn occurs without a real camera/context change. Set an agreed latency target from baseline before tuning; no number is established by these logs.

### 3. ESP skeleton coverage is intermittent/incomplete

- **Problem:** Some snapshots have actors but few usable rig joins or no head/joint map, so skeletons can flicker or disappear even when the actor scan is alive.
- **Evidence:** The current overlay configuration requests skeleton ESP (`enabled=1`, `skeleton=1`) but startup has zero actors/poses. Earlier writer evidence in this report documented partial joins, changing view/entity addresses and a 0/22 rig; current writer capture also shows S1 initially unavailable, followed by a direct `BattleEntitiesUpdater` chain with S2/S3/S5 passing and valid view chains. This indicates delayed discovery/reacquisition and intermittent rig coverage, not a globally broken reader. The current log search found no `map=0/22` literal, so that old exact tuple is not asserted as current.
- **Likely cause (not yet proven):** Scene transition invalidates updater/view caches; the background scan can take seconds to find a valid updater, while per-actor dictionaries/animation references can temporarily be empty or replaced. Existing root/joint plausibility checks may also reject genuinely valid rigs when the root sample is bad.
- **Repair plan:** Preserve strict pointer/generation checks. Make background updater scanning cancelable and generation-scoped, avoid redundant full-heap scans when the same generation is still scanning, and prioritize reacquisition from a newly validated BattleModel/EntitiesUpdater link. Log per-stage counts and explicit rejection reasons (view lookup, animation ref, index/pointer, root distance, stale actor identity). Keep actor identity stable across address changes only when independent identifiers validate it; do not transfer old poses to a new actor by proximity alone. Revisit any root-distance threshold only with matched live samples demonstrating false rejection.
- **Verify:** On repeated map changes, compare actor count, view count, valid animation count, mapped joints, head count and rejected reasons per generation. Require coherent skeletons to recover without cross-actor pose leakage; quantify coverage and time-to-recovery against a recorded baseline.

### 4. Discord framebuffer capture is missing

- **Problem:** The overlay's Discord-first render path is not attached, so the ESP surface may not be visible even when internal draw state is valid.
- **Evidence:** Current overlay log has `[DISCORD:FB] retry pid=14852 error=2` and `[CAPTURE] overlay_attached=no render_path=discord_framebuffer discord_fb=waiting` (lines 24–26). Win32 error 2 is `ERROR_FILE_NOT_FOUND`; this is consistent with the expected per-process framebuffer mapping not yet existing, not proof of a renderer failure.
- **Likely cause (not yet proven):** Discord overlay/framebuffer is disabled, not attached to this game process, or creates its mapping later than the overlay's first lookup.
- **Repair plan:** Verify the Discord overlay is enabled and attached to the same game PID; check whether the mapping appears after Discord initializes. Preserve retry behavior but rate-limit logs and expose attach state/PID/last-success timestamp. If Discord capture is not an intended requirement, document that this path is optional instead of treating it as a game ESP failure.
- **Verify:** Confirm mapping/attachment for the same PID and visible frames after startup; test the expected behavior when Discord is absent. Do not infer success from a menu/window being ready.

### 5. Armor icon coverage is unknown for actors whose config class is missing

- **Problem:** Armor plate/icon ESP cannot be trusted for actors when the game-side armor configuration class is unresolved.
- **Evidence:** Current logs contain 20 `ArmorConfigs class not found` occurrences. Prior report notes the draw primitive exists and the actor-root fallback draws only when equipped armor is positively known; absence of bounds/world markers (`frame_added=0`) does not establish that an actor is unarmored.
- **Likely cause (not yet proven):** Runtime class discovery or metadata resolution fails for the active map/build, leaving armor presence unknown.
- **Repair plan:** Resolve the class/field from the matching build's metadata/dump and validate it against live objects before using it. Keep unknown distinct from false; do not guess armor state. Log resolver source, class identity, read validity and fallback reason. Once known, use the existing root projection fallback when bounds are unavailable.
- **Verify:** Compare known equipped and unequipped actors against the resolved field and confirm the icon appears only for confirmed equipped state, including when actor bounds are missing.

### 6. Entity/name misses need classification, not blanket retry

- **Problem:** Name lookup misses can be misread as remote-name loss, while some misses are expected for the local player or transitional entities.
- **Evidence:** Current writer log contains 813 `[NAME:MISS]` matches. Earlier read-only live dump confirmed city-map remote nicknames resolve through `BattleCharacterModel.Nickname`; the local player was the observed missing entity. This does not classify every current miss or prove remote names are currently failing.
- **Likely cause (not yet proven):** Misses include expected local/invalid/transitional entities, and log volume obscures any real remote failure.
- **Repair plan:** Tag misses by actor role, generation, model identity, nickname route attempted and precise rejection reason; suppress or sample expected local-player misses. Keep nickname resolution build-validated and avoid inferring remote identity from stale cached names.
- **Verify:** In a live dump, confirm each remote actor with a valid model has either a current nickname or a specific documented rejection; local-player misses should be explicitly categorized as expected.

### 7. Startup writer/scene readiness requires timing breakdown

- **Problem:** The overlay starts rendering/logging before the reader has a scene, camera or actor snapshot, producing repeated zero-state diagnostics and obscuring the actual bottleneck.
- **Evidence:** Current overlay log starts with `writer_exited=0`, `synchronized=0`, `session=0x0`, `scene_ready=0`, and zero entities/poses; frame cadence is around 40 FPS and overlay present interval is 16 ms, so rendering cadence itself is not the obvious startup blocker.
- **Likely cause (not yet proven):** In-process writer initialization, offset/session synchronization, camera resolver and updater scan have no concise per-stage readiness timing in the summarized overlay lines.
- **Repair plan:** Add one structured startup timeline with durations for process attach, offset validation, session sync, scene discovery, actor snapshot, camera/FOV validation and first pose publication. Report “waiting for X” rather than repeated generic all-gates-fail output. Keep rendering independent from reader readiness and do not let a missing optional Discord mapping block reader progress.
- **Verify:** Each startup and map transition should identify the longest stage and its outcome; repeated runs should distinguish expected wait from a stuck resolver.

## Priority order

1. Collect synchronized, timestamped evidence for the MouClass outage without changing the active driver; then make any recovery change only in an isolated candidate and validate it before considering deployment.
2. Instrument camera generation/readiness and map-transition timing; fix unnecessary invalidation only when the triggering identity delta is demonstrated.
3. Improve generation-scoped updater/view reacquisition and measure skeleton coverage while retaining conservative stale-data rejection.
4. Separately validate optional Discord framebuffer attachment and armor metadata resolution.
5. Categorize name misses and reduce startup log noise after the functional signals are measurable.

## Current-capture scope and limitations

- Current `RobRunOverlay.log` is a fresh startup capture for game PID 14852: the first 8 seconds have no camera, no entities and no pose joins; it is not by itself a measured map-transition capture.
- Current `RobRunWriter.log` reports driver build ID 4085. The previous report's v1.0.36, v1.0.68 and isolated v1.0.69 candidate observations are historical and must not be presented as the current runtime's version or behavior without matching process/build identity.
- A later queue-capacity/ring snapshot and successful injection do not establish queue state during an earlier 1168 interval.
- No code, driver, loader or overlay binaries were changed or launched during this documentation update. Every proposed cause above remains subject to the verification conditions listed per item.

## Delivered in this pass

- The supplied `RobRunOverlay.log.prev` was reviewed (14,966 lines). The clearest actionable signal is repeated camera-generation invalidation, camera-invalid periods, and pose publication drops. `snapshot_writer.c` no longer treats `BattleEntitiesModel` replacement alone as a camera/FOV context change; a true BattleModel or active-camera change still rebinds the camera.
- `writer_pose_pass` now keeps an already-coherent pose table through the existing <=250 ms held-camera bridge rather than clearing it during a short camera sample interruption.
- The validated-camera facing check retains the camera when the player looks away. The v1.0.68 FOV resolver no longer rejects `CurrentCameraState` because IL2CPP's encoded type token cannot decode to the runtime class name.
- A live transition from generation 6 to 7 reacquired a plausible `CurrentCameraState.Lens.FieldOfView` 253 ms after the reset; the source logged `stale=y` while the published source was freshly read. The current source marks a FOV that passed freshness, stability, and generation checks as non-stale.
- A read-only live dump confirmed city-map character nicknames are correctly resolved through `BattleCharacterModel.Nickname` for multiple actors; a `[NAME:MISS]` is the local-player entity, not the missing remote nicknames. The probe now parses the expanded miss records. The current overlay still reports `names=0` on the local entity, as expected.
- The newest live overlay log is from the active v1.0.36 runtime (loader PID 9100, overlay PID 12628, game PID 14852), not the earlier v1.0.68 session. It reports 4,314 nonzero movement frames and repeated `win32=1168` failures on both the direct and callback routes with `consumed=0`. The activation-key releases still show `key_down=0` with `foreground=1`; those are expected while right mouse is up.
- A fresh read-only driver diagnostic reports all queue capacities as 99/99 and a 440,448 ms ring with 998 successful injections, 24 scan/queue-selection errors, and a successful queue selection at the end. This confirms intermittent MouClass device-resolution loss rather than a permanently unavailable driver. Driver 4085 remains unchanged.
- The later live frames still show a target and nonzero step after the last logged 1168 at line 26935, and no subsequent input failure in the sampled tail; this is consistent with recovery inside the driver after the device reappears or re-enumerates, ahead of a controlled overlay/build change.
- Pose/ESP logs show fast actors with stale or incomplete rigs. Fresh same-actor head anchors translate by the current-root delta only when that delta is <=0.75 m; stale or divergent samples are rejected. The latest root gate requires at least two mapped joints within 6 m of the actor model root, preventing the previous 34.7–48 m HeadPosition displacement from validating a rig. Live segment continuity still needs verification. The aimbot's writer-point and estimated-head fallbacks now run only if the head joint is selected.
- The armor plate draw primitive existed but actor fallback required bounds and world-marker counts currently show `frame_added=0`. The new source draws the plate icon at a projected actor root when equipped armor is known but bounds are absent, and recognizes additional armor terms.
- The standalone overlay candidate was rebuilt after the latest input and pose source edits, then embedded in an isolated v1.0.69 loader candidate. Resource checks pass for IDs 104, 110, 120, 121, and 122; the signed driver resource hash is unchanged. Neither candidate was launched.

## Log findings and disposition

- Startup repeatedly reported camera/FOV invalid while the camera and actor sources were unavailable. Later runs reported many `AIM2:SNAPSHOT` retries and invalid/stale camera notices. The source now avoids invalidating FOV merely because the entity dictionary/local-player model changed and bridges short pose-publication gaps.
- Camera-generation reset messages cluster in bursts (for example generations 2 through 12), with the actor table temporarily empty. This supports separating camera calibration from actor-source churn; the log does not include enough resolver context to prove every reset had the same trigger.
- `DISCORD:FB retry ... error=2` is `ERROR_FILE_NOT_FOUND` for Discord's per-process framebuffer mapping. It appeared during startup and in a later PID; it is expected if Discord has not created that mapping. This pass did not change the integration contract or claim that Discord was running.
- The active v1.0.68 logger records one `ERROR_NOT_FOUND` per retry window (including the long outages), and its recent frames still calculate nonzero steps; no same-time raw queue result proves a movement was accepted at those times. The source now keeps the direct buffered path primary and tries the documented callback IOCTL 0x847 only after direct-route `ERROR_NOT_FOUND` or `ERROR_DATA_CHECKSUM_ERROR`; this fallback is compile-validated in the isolated candidate only, not live-tested. It does not bypass the key or foreground gates.
- Repeated `AIM2:SNAPSHOT retry failed` entries mean the overlay deliberately skipped input when it could not get a consistent camera/actor snapshot; no unsafe stale snapshot was used. FPS/render counters in the log are mixed across startup and active frames, so they do not isolate a separate renderer defect.
- The latest live log tails still report valid camera/FOV, about 19–20 entities and 4 skeletons (76–152 segments) per sample, but only 10–18 pose joins and 1–9 identity misses; that is consistent with intermittent missing skeletons rather than a global extraction failure. One observed failure is a repeated 0/22 map with no head across several seconds. The current full writer tail has no exact `view id=6023` tuple, so that earlier actor cannot yet be definitively matched.

## Remaining verification

- **Aimbot input outage:** live v1.0.36 logs confirm both direct and callback IOCTL routes can return `ERROR_NOT_FOUND` while the driver is intermittently unable to resolve a usable MouClass queue. A read-only diagnostic later sees 99/99 capacity and successful driver injections again. The isolated v1.0.69 candidate source contains a callback fallback but was not active during this log capture; do not claim it fixes the current runtime. Controlled test/rebuild and runtime result remain outstanding. Do not modify the signed driver or weaken activation/focus gates.
- **Pose/ESP flicker and missing skeleton:** the active writer still reports intermittent partial rigs (including `map=0/22`, `head=no`) across changing view/entity addresses; no reliable identity for the earlier view 6023 case has been established. The root gate now requires at least two joints within 6 m of the actor model root and rejects the former distant-HeadPosition substitution. This may conservatively reject rigs whose actor-root sample is invalid, so live segment continuity needs controlled verification before replacement.
- **Armor plate icon:** confirm an equipped vest or armor loot marker renders the new icon in game. The live logs show `ArmorConfigs class not found`, so armor presence is unknown for some remote actors and cannot be safely guessed.
- **Loader runtime:** the rebuilt overlay and rebuilt v1.0.69 loader candidate are isolated and not launched. The active v1.0.68/game session was left running and driver 4085 is unchanged.
- **Discord framebuffer:** logs still report the Discord framebuffer waiting/missing; verify Discord's overlay is enabled and attached to the same PID if that rendering path is expected.

## Build outputs and verification

- Standalone overlay candidate rebuilt from the current sources in isolation: `build-validation-20261211-fovfix\source-rebuild\artifacts\BrasaCheats_RobRun_Stage21_v1.0.69.exe` (SHA-256 `16393289523C843BDDD4DE6D3D3A5C1EC04A7BE620EABD6A6AA9A75D915633A0`). The Stage 21 build completed; it was not launched.
- Rebuilt isolated v1.0.69 loader candidate: `build-validation-20261211-fovfix\source-rebuild\package\loader\BrasaCheats_Loader_v1.0.69_candidate.exe` (SHA-256 `7A13FD3734A971BD9FED6A50B8E8D1AABC0D416DD22AA3C82A95BF896539100C`). Embedded-resource verification passes for IDs 104, 110, 120, 121, and 122 in `build-validation-20261211-fovfix\source-rebuild\embedded_resources_rebuilt_overlay_validation.log`; resource 104 matches the rebuilt overlay and resource 110 remains unchanged at `7d4e76fb419dffa0cec2a705f7ef228052da59f530e737e9706e39a8d464aa0d0`.
- The read-only name probe is `build-validation-20261211-fovfix\live_dump_names_probe.exe`; its parser build succeeded and it confirmed multiple city player names on the model nickname route.
- Latest read-only driver capture: `build-validation-20261211-fovfix\source-rebuild\rtcio_diag_live_2238.txt`; it queried capacity and ring history only and did not inject input or write game memory.
- The active runtime at the last check was v1.0.36 (loader PID 9100, overlay PID 12628, game PID 14852). No candidate was launched; driver 4085 is unchanged. Rebuilds and diagnostics stayed isolated.

## Driver observations retained

- Cosmetic LOCK line in the driver log.
- Stress-run anomaly: the game's event count dropped to 0 while the driver reported success.
