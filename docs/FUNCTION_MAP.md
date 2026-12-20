# ROB RUN Stage 21 source and function map

> **Scope note (2026-12-14):** this map describes the parallel
> `recon/stage21/overlay.cpp` + `recon/stage21/lib/` implementation. The root
> `build_loader.bat` currently builds `overlay-source/` via
> `overlay-source/build_port.bat`; the similarly named Stage 21 output path is
> only the output filename. See `AI_PROJECT_GUIDE.md` for the active root build
> graph and the distinction between these source trees.

This follows the parallel Stage 21 build graph in `recon/stage21/build.bat`. It names public entry points and important reader/writer stages; tiny bounds, formatting, logging, and cache helpers are grouped by purpose.

## Data flow

```text
loader/loader.cpp
  -> trust.cpp + SCM driver install/start/version check (RtcIo build 4091)
  -> wait for game and launch resource-104 overlay
       snapshot_writer.c (includes live_verified_reader_stage20.c)
         -> validate local metadata and live metadata base
         -> discover runtime classes and FieldInfo offsets
         -> validate game build and object/camera chains
         -> publish actor/camera/pose snapshots
       overlay.cpp
         -> read pinned shared snapshots
         -> project positions and draw ESP/menu on Discord surface
          -> aimbot2::Update / study2::UpdateRecoil -> RtcIo MouClass IOCTL
```

`live_verified_reader_stage20.c` retains a historical filename but is compiled into the Stage 21 snapshot writer. The current overlay target is `recon/stage21/overlay.cpp`, not a Stage 20 executable.

## Metadata/runtime reader — `lib/live_verified_reader_stage20.c`

- `verify_metadata_file`: locates `global-metadata.dat`, checks size, IL2CPP magic (`0xFAB11BAF`) and supported version (`0x27`), loads bytes and logs path/hash context.
- `discover_metadata_base`, `verify_live_meta`: enumerate committed regions, find page-aligned metadata magic, and require the first `0x200` bytes to match the local file. PID changes restart registration/validation.
- `scan_named_classes`, `find_runtime_classes`, `verify_candidate`: find runtime class candidates by exact names/namespaces and metadata string references; selection also gates on field names and class eligibility.
- `walk_fields`: walks the runtime class `FieldInfo` array, decodes field name/type/value offset, and records metadata-name matches. This is version-specific runtime layout and must fail closed if stale.
- `verify_fields`, `field_offset_by_name`: require strong name coverage and resolve fields semantically. Auto-property backing-field names are handled explicitly.
- `select_battle_entities_by_type`, `battle_entities_type_signature`: identify the entity model by namespace, field-name coverage, and expected object/dictionary field types instead of trusting only a TypeDef index.
- `resolve_entity_position`, `scan_entity_class_hits`, `choose_entity_class_by_hits`: derive position candidates and score them using runtime samples/plausibility.
- `read_hop_object`, `read_hop_class`, `validate_battle_model_object`, `accept_unity_entry_chain`: accept and log object hops only when runtime class names match.
- `read_camera`: resolves `Position`, `Forward`, `Right`, `Up`, and FOV by name; checks finite values, basis lengths/orthogonality, class, and ranges. It refuses missing FOV instead of guessing.
- `extract_array_entities`, `validate_entity`, `add_entity`: enumerate and validate actors; reject invalid/duplicate pointers.
- `validate_dumps`, `write_entities`, `write_evidence`, `write_notes`, `verify_written_files`: diagnostic evidence pipeline for comparing candidate values/read-back.
- `run_live_state_reader` / `run_snapshot_writer`: attach, perform startup gates, refresh data, and hand off to the Stage 21 publisher. `main` is renamed to `live_reader_main` when included by `snapshot_writer.c`.
- `read_exact`, `read_u64`, `read_vec3`, `canonical`, `valid_position`, `read_string`: bounded read and plausibility helpers.

## Snapshot publisher — `lib/snapshot_writer.c`

The writer includes the reader and adds continuous publication, module identity, camera/pose discovery, cache lifecycle, and optional metadata.

- `writer_runtime_module_fingerprint`, `writer_fingerprint_module`, `writer_scan_gameassembly_pe`: enumerate module identity and fingerprint PE headers/sections and `.text`.
- `writer_validate_accepted_signatures`: checks exact bytes at selected `GameAssembly` RVAs before dependent layouts proceed.
- `writer_validate_current_dump_typeinfo`: checks selected TypeInfo slots by reading runtime class names. Nearby `newest_dump` diagnostics are comparisons; they do not mean all production lookups switched to those values.
- `writer_resolve_game_object_manager`: checks a direct UnityPlayer candidate, then has a bounded masked-signature fallback that resolves a RIP-relative global; validates the resulting container.
- `writer_validate_live_offset_chain`, `writer_offset_object`: validate `BattleModel`, `BattleEntitiesModel`, dictionary, local-player and camera hops; publish `OFFSETS STALE` on a required-gate failure.
- `writer_field_info_by_name`, `writer_field_offset_by_name`, `writer_resolve_rotation_layout`: resolve live field names/types and validate float rotation fields. Input movement uses relative mouse movement, not an unchecked camera-angle write.
- `writer_resolve_camera`, `writer_refresh_camera`, `writer_refresh_fov`, `writer_read_brain_fov`: obtain camera basis/FOV through validated object paths and candidates.
- `writer_refresh_dictionary_entities`, `writer_sync_local_player_from_entities`, `writer_add_entity`: refresh and publish actor records.
- `writer_refresh_entity_bones_verified`, `writer2_refresh_hierarchy_cache`, `writer2_extract_hierarchy`, `writer_compute_entity_bones`: resolve/cache pose hierarchy and semantic joints, tracking validity per joint.
- `writer_refresh_entity_metadata`, `writer_health`, `writer_armor`: optional actor enrichment; each field can be absent/stale independently.
- `writer_refresh_rare_items`, `writer_refresh_loot_markers`, `writer_publish_loot_cache`: experimental world/loot layers, not prerequisites for the core Stage 21 build.
- `writer_handle_pid_change`, `writer_mark_camera_context_changed`, `writer_cache_maintenance`: invalidate process/map caches and advance generations.
- `writer_publish_frame`, `writer_publish_pose_table`, `writer_copy_camera_snapshot`: publish data via the sequence/pinning protocol in `live_state.h`.
- `snapshot_writer_request_stop`, `snapshot_writer_run_inprocess`: overlay-facing lifecycle functions.

## Shared ABI — `lib/live_state.h`

`LiveGameState` is a packed/versioned shared structure. Actor buffers, camera snapshots, and pose records are separately published with sequence/pinning counters. Compile-time size/offset checks protect the producer/consumer ABI. Change the ABI version and both sides together; never hand-edit only a consumer offset.

`offset_self_test_state` means pending, valid, stale, or chain-pending. `overlay.cpp` refuses to draw a partly validated frame. `offsets_stale`, camera generation, and read-failure counters supplement that gate.

## Stage 21 overlay — `recon/stage21/overlay.cpp`

- `start_live_reader`, `cleanup`: initialize/stop the live writer and release handles/resources.
- `read_actor_state`, `read_camera_state`, `read_pose_state`: take sequenced snapshots; `merge_live_poses` joins by stable actor identity.
- `project`, `project_entity_box`, `study2_projection_ready`, `study2_projection_sanity`: world-to-screen projection and camera/screen gates.
- `draw_box_style`, `draw_skeleton`, `draw_hp_bar`, `draw_startup_popup`: render visual layers.
- `draw_menu`, `draw_hitbox_picker_aim2`, `process_keys`: menu and shortcut handling; settings are local INI state.
- `discord_fb_connect`, `discord_fb_publish`, `discord_fb_disconnect`: use the Discord shared framebuffer path.
- `create_device_and_composition`, `initialize_window`, `sync_game_visibility`, `update_game_bounds`: DX11 composition/window lifecycle.
- `evaluate_gates`, `log_gate_state`, `write_evidence`, `write_skeleton_evidence`: record feature gates and diagnostics.
- `update_study2_recoil`: calls recoil logic only when foreground/local/fire/aim gates permit it.

## Aim/input — `lib/aimbot2.cpp`

`read_actor_buffer`, `read_pose_snapshot`, `read_camera_snapshot`, `read_snapshot` consume versioned data; `point_in_view`, `fov_radius_px`, `effective_pool` filter candidates; `parse_joint_list` decodes semantic joints; `Update` runs stateful target-selection/smoothing/step logic; `MoveRelative` submits a bounded relative input packet; `InitializeInput`/`ShutdownInput` own the device handle; `LoadSettings`, `SaveSettings`, `DrawSettings`, `DrawOverlay` own settings and UI. It does not write camera angles.

## ESP and recoil — `lib/study2_esp.cpp`, `lib/study2_recoil.cpp`

`Project` transforms world positions; `pose_bounds` and `estimated_bounds` create actor bounds; `draw_box`, `draw_skeleton`, `draw_offscreen`, `draw_radar`, `Draw` render layers. `pose_fresh` applies timestamp limits and `clip_segment` clips line segments. `camera_angles`/`wrap_degrees` derive wrapped camera deltas; `ResetRecoil`/`UpdateRecoil` maintain gated state and return a relative movement result. Calibration is hardware/build-specific; see `docs/aim-calibration.md`.

## Loader — `loader/loader.cpp` and `loadercf/trust.cpp`

`loader.cpp` owns UI/auth/status/update, resource extraction, signed demand-start service install/start, device build checks, game wait, overlay launch, and lifecycle monitoring. `trust.cpp` handles embedded public certificate resources and driver verification. `loader/README.md` is the detailed state/resource/log reference.
