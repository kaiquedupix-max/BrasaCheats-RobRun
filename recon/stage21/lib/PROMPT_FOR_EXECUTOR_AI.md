# Executor Prompt — Stage20 Current-Build Dump and Overlay

You are continuing the existing project at:

`C:\Users\maciotahook\Desktop\kdrv\recon\stage20`

Work through the full brief without asking routine questions. Measure uncertain values. Never promote an offset because its name looks similar. If a required dump integrity check fails, stop using that dump for offset resolution, log the failure, and continue only with work independent of the rejected offsets. Do not invent a replacement value.

## Goal

Adopt the current-build dump from `dotgeris/robrun`, validate its type-info roots and candidate offsets against the installed build, then deliver one Stage20 build with the verified reader, camera/projection, names, actor/loot paths, and the existing Aim2 mannequin sizing fix.

The current reader/overlay uses the Stage20 source files. Do not rewrite the driver, change the KDRV ABI, or replace the existing actor transport as part of this task.

## Project paths and source files

- `recon\stage20\snapshot_writer.c` — active Stage20 collector/writer.
- `recon\stage20\live_verified_reader_stage20.c` — included directly by `snapshot_writer.c`; this is part of the active build.
- `recon\stage20\overlay.cpp` — overlay and ESP preview.
- `recon\stage20\aimbot2.cpp` — Aim2 hitbox mannequin and target selection.
- `recon\stage20\build.bat` — builds the writer and overlay together. Pass an output path so the old candidate is not overwritten.
- `recon\stage20\RobRunESP.ini` — current test configuration.
- Local dump reference: `recon\il2cpp_dump\RobRun_update_20261202\dump.cs` and `script.json`.

The current build script compiles `snapshot_writer.c`, which includes `live_verified_reader_stage20.c`. Do not treat that reader as an unused standalone source.

## Current-build dump source

Use the two files on the repository's `main` branch:

- [robrun.json](https://github.com/dotgeris/robrun/blob/main/robrun.json)
- [robrun2.json](https://github.com/dotgeris/robrun/blob/main/robrun2.json)

Both files report `dumped_at = 2026-12-02 19:46`. The repository content has no target GameAssembly or metadata SHA-256. The Git blob IDs observed on `main` were:

- `robrun.json`: `797d948cbc31effdeb90dc42e817a35a4078b59e`
- `robrun2.json`: `6a7346549203973235b8bca7f943088539fbd63d`

These are Git blob identifiers, not SHA-256 values of the installed game files. Log the actual installed file hashes separately.

### Type-info RVAs in robrun2.json

The JSON stores these values as decimal integers. Their hexadecimal equivalents and expected class names are:

| JSON key | Decimal | RVA | Expected runtime class name |
|---|---:|---:|---|
| `battle_model_ti` | 136709736 | `0x8260668` | `BattleModel` |
| `updater_ti` | 136695184 | `0x825CD90` | `BattleEntitiesUpdater` |
| `slot_ti` | 136676464 | `0x8258470` | `BattleCharacterSlotModel` |
| `cmcore_ti` | 136228576 | `0x81EAEE0` | `CinemachineCore` |

The local `script.json` currently agrees with those four names and addresses. Still verify each value against the running GameAssembly; the JSON itself does not prove which installed build it came from.

Important naming corrections:

- `updater_ti` is for `BattleEntitiesUpdater`, not `BattleAimTargetUpdater`.
- `slot_ti` is for `BattleCharacterSlotModel`, not a generic `SlotModel`.
- The local dump shows `BattleCharacterSlotModel.Nickname` at `+0x20`; validate the current build before using it.

## 1. Prove dump provenance and validate all four type-info roots

At startup, after obtaining the installed GameAssembly and metadata hashes, log:

```
[DUMP:SRC] repo=dotgeris/robrun ref=main dumped_at=2026-12-02T19:46 robrun_blob=797d948cbc31effdeb90dc42e817a35a4078b59e robrun2_blob=6a7346549203973235b8bca7f943088539fbd63d gameassembly_sha256=<actual> metadata_sha256=<actual>
```

The Stage20 writer already computes SHA-256 values for the installed GameAssembly file and parsed metadata buffer. Reuse those exact values; do not substitute the expected constants for the actual hashes. Keep existing hard identity gates intact.

For each type-info slot above:

1. Verify `module + RVA` is inside the verified GameAssembly image, with overflow-safe bounds checks.
2. Read the pointer from the slot. Require a readable, non-null, canonical pointer.
3. Read the class name using the validated `fc_il2cpp_class_name = 0x10` offset.
4. Compare it byte-for-byte with the expected name in the table.
5. Log:
   ```
   [TI:CHECK] name=<expected> rva=0x<rva> got=<actual> ok=<s|n> reason=<reason>
   ```
6. If any of the four checks fails, invalidate the JSON for offset resolution. Do not use its dependent offsets. Log all observed values and the exact failure.

The class object returned by a type-info slot is runtime metadata and need not lie inside the GameAssembly image. The slot address must lie inside the image; validate the dereferenced class pointer by readability, canonical form, and exact class name.

## 2. Resolve globals through verified type-info and statics

The dump provides `il2_statics = 0xB8`. For every class whose static field is used:

1. Resolve its class from a type-info slot already proven by `[TI:CHECK]`.
2. Read `statics = *(class + 0xB8)`; require a readable canonical pointer.
3. Find the static field by exact field name using current-build metadata/FieldInfo. Do not guess a static field offset from an instance-field offset.
4. Read `value = *(statics + verified_static_field_offset)`.
5. Validate pointer alignment/readability and, for class-valued pointers, validate the exact runtime class name.
6. Log:
   ```
   [GLOBAL:TI] name=<field> owner=<class> class=0x<addr> statics=0x<addr> field=0x<offset> value=0x<addr> ok=<s|n> reason=<reason>
   ```

Do not conflate the four type-info classes above with the four object types named in the acceptance request: `WorldModel`, `BattleCameraModel`, `WorldEntitiesModel`, and `BattleCharacterModel`.

The two repository JSON files do not contain literal `WorldModel_ti`, `BattleCameraModel_ti`, `WorldEntitiesModel_ti`, or `BattleCharacterModel_ti` keys. The earlier local analysis recorded candidate slots for BattleCameraModel (`0x8253190`), WorldEntitiesModel (`0x8241CF8`), and BattleCharacterModel (`0x8256F50`), and reported no WorldModel TypeInfo global. Treat those as candidates only: verify exact names and the installed file identity before use. Never invent a `WorldModel_ti`.

The local dump also shows that `WorldModel` has no static fields, `WorldEntitiesModel` primarily contains instance dictionaries, `BattleCharacterModel` has instance data, and `BattleCameraModel` has only the static `_flip` field. Confirm these against the current dump. If a requested object is not stored in that class's statics, resolve it through the verified owning-class field chain and log the actual owner/field. Do not read an arbitrary statics offset and label it as a global.

The expected instance paths to verify include:

- `BattleModel + 0x90` -> `BattleEntitiesModel` / `IBattleEntitiesModel`
- owning BattleEntitiesModel `+ 0x60` -> `WorldEntitiesModel` candidate
- `WorldEntitiesModel + 0x18` -> `BattleCharacterModel` dictionary candidate
- `BattleModel + 0x358` -> `BattleCameraModel` candidate
- existing `UnityEntry -> Game -> GameModel -> _battleModel` path in the reader

Use exact class-name and field-name checks at each hop. The `+0x60` field above belongs to the owning BattleEntitiesModel type, not to the WorldEntitiesModel dictionary layout.

## 3. Replace active typedef-table resolution

The existing values `TYPEDEF_OFFSET=0x2F0930` and `TYPEDEF_STRIDE=664` are known-bad. Do not scan for a replacement stride and do not block this work on finding one.

- Remove TypeDef table lookup from the active class/global resolution path.
- Keep the old constants only as clearly labelled historical documentation if useful.
- Root the four current classes through their verified type-info slots.
- For other required classes, use an exact runtime class name plus verified FieldInfo/type signatures and a validated object chain.
- Do not report a TypeDef index/name as proof that an offset belongs to the installed build.

## 4. Validate the current-build offset map

The following are candidate values from the supplied dump, not unconditional truth. Each use requires class/field identity validation and runtime plausibility.

| Field or path | Candidate |
|---|---:|
| `fc_aim_rot_input` on BattleAimTargetUpdater | `0x38` |
| `fc_aim_brain` on BattleAimTargetUpdater | `0x48` |
| `fc_rot_input_yaw` / `fc_rot_input_pitch` | `0x10` / `0x14` |
| `fc_rot_input_quat` / `fc_rot_input_look` | `0x1C` / `0x2C` |
| slot data / description / nickname | `0x10` / `0x18` / `0x20` |
| `pl_slots_dict` / `pl_slots_model` | `0x10` / `0x4D0` |
| IL2CPP string length / UTF-16 chars | `0x10` / `0x14` |
| `battle_entities` / `battle_camera` on BattleModel | `0x90` / `0x358` |
| `world_entities` on owning BattleEntitiesModel | `0x60` |
| `ents_models` | `0x50` |
| `battle_characters` / `char_id` / `char_data` | `0x18` / `0x38` / `0x40` |
| `replicated` / `repl_pos` | `0x60` / `0x10` |
| `data_common` / `common_role` | `0x20` / `0x20` |
| `bc_vehicle` / `item_in_hands` | `0x1D0` / `0x170` |
| WorldEntitiesModel containers, loots, vehicles, and related maps | See exact keys in `robrun2.json`; verify each owner class before use |

Specifically replace the older vehicle offsets `bc_vehicle=0x1C8` and `item_in_hands` with the candidates `0x1D0` and `0x170` only after proving the field names and plausible values on this build.

### FOV conflict that must be measured

`robrun.json` reports `fc_cam_fov = 368 decimal = 0x170`. The supplied brief also lists `0x168`. Do not silently choose one.

- Resolve the owning class and exact field name from the current dump/FieldInfo.
- Read both candidates only as diagnostics.
- Accept only the offset whose exact field identity and runtime value pass the checks below.
- Log both candidate results and the accepted source.

Other camera candidates from `robrun.json` are: `fc_cam_w2c=0xF0`, `fc_cam_proj=0xB0`, `fc_cam_c2w=0x70`, `fc_vcam_fov=0xB8`, and `fc_brain_vcam=0xA0`.

## 5. Camera and projection

1. Prefer direct `worldToCamera` matrix data at `0xF0` and projection matrix at `0xB0), after proving both field names on the resolved current-build camera class.
2. Form `world_to_clip = projection * world_to_camera` using the renderer's established row-major convention.
3. Validate finite matrix elements, camera basis, clip-space `w), and near/far rejection against live actor anchors before using it for ESP.
4. Use the verified camera FOV candidate only if finite and within `[5, 120]`.
5. Keep the validated CameraState route as fallback and log the selected route:
   ```
   [CAM:SRC] primary=matrix|state fov=<value> matrix_ok=<s|n> fov_ok=<s|n>
   ```
6. Do not enable drawing from matrix-read success alone. Require projected live actor anchors to land inside the actual client rectangle and scale correctly with distance.

## 6. Names and clan data

- Resolve `BattleCharacterSlotModel` through its validated TypeInfo/class name.
- Read its `Nickname` string field at candidate offset `0x20), after confirming exact FieldInfo name and class.
- Follow slot data at candidate `+0x10); confirm the actual owner and exact clan field before using candidate `+0x30`.
- Decode IL2CPP strings as UTF-16 using the validated length at `+0x10` and characters at `+0x14). Bound the length and reject malformed strings.
- Log:
  ```
  [NAME:SRC] addr=0x<slot> field=Nickname string=0x<addr> len=<n> text=<decoded> ok=<s|n>
  ```
- Clan remains separate from nickname; log its owner/field and do not substitute clan text into the nickname.

## 7. Per-value validation and fail-closed use

Emit one `[OFF:VALID]` line per required value per validation cycle, not every render frame:

```
[OFF:VALID] name=<field> owner=<class> rva_or_offset=0x<value> observed=<value> ok=<s|n> reason=<reason>
```

Required checks:

- Pointers: readable, non-null, canonical, correctly aligned, and exact class name where applicable.
- Position X/Y/Z: finite and `abs(component) < 20000`.
- FOV: finite and in `[5, 120]`.
- IsDead: exactly `0` or `1`.
- Counts: in `[0, 4096]`, with count not exceeding capacity.
- Strings: bounded UTF-16 length, readable characters, and valid termination/decoding.
- Matrices: all required elements finite; camera/projection sanity passes.
- Actor/loot values: only enable a path when all required hops and fields for that path pass.

Do not turn a plausible-looking value into a pass if its owner class or field identity failed. Keep a reason for every failed gate. A rejected path must stay disabled.

## 8. Aim2 mannequin sizing from the earlier handoff

Preserve the earlier UI requirement unless the user explicitly removes it:

- Aim2 drawing is in `aimbot2.cpp`, function `draw_hitbox_mannequin()`.
- The ESP mannequin sizing reference is in `overlay.cpp`, in the ESP preview child around its `ih`, `iw`, aspect-ratio, and available-width calculation.
- Make the rendered image bounds match the ESP preview rule.
- Keep Aim2's current canvas/layout reservation so the menu's vertical height does not change.
- Preserve clickable joints, ignored-joint styling, and all existing target settings.

## 9. Build and runtime verification

Before testing, set `Boxes=1` and enable the skeleton in the test INI. Preserve the current INI bytes and restore them after the runtime check.

Build a separately named output:

```bat
recon\stage20\build.bat recon\stage20\BrasaCheats_RobRun_Stage20_dump1202.exe
```

Then:

1. Record the output SHA-256 and build time.
2. Use a fresh log created by that exact executable; record the executable SHA-256 and current GameAssembly/metadata hashes in its header.
3. Verify all four `[TI:CHECK]` entries are `ok=s`. If any one fails, reject the JSON and stop using its offsets.
4. Verify each `[GLOBAL:TI]` path or report that the requested object is not stored in the target class's statics; use only a separately proven owner chain.
5. Verify matrix projection, camera fallback, actor positions, boxes, skeleton, real names, and loot/item paths in a live game scene.
6. Verify the Aim2 target converges on a selected valid target and does not destabilize the ESP path.
7. Confirm `Boxes=1` and skeleton were active in the run, then restore the user's original INI.

If the game or registered driver is unavailable, finish all source and build work possible, record that exact runtime precondition, and do not claim runtime acceptance. Do not change or rebuild the driver for this task.

## Acceptance checklist

- [ ] `[DUMP:SRC]` reports actual installed GameAssembly and metadata SHA-256 plus the dump timestamp and pinned repository file IDs.
- [ ] All four TypeInfo slots resolve to the exact expected runtime class names.
- [ ] A TypeInfo mismatch rejects the JSON for all dependent offsets.
- [ ] No active resolution path depends on the guessed TypeDef stride/table.
- [ ] Every global object comes from a validated static field or a validated owning-class chain; no guessed statics slot is labelled as a global.
- [ ] Current-build field owners and offsets are validated, including the disputed camera FOV field.
- [ ] Camera matrix route passes projection sanity; CameraState fallback remains available.
- [ ] Real player names and separate clan data are logged and validated.
- [ ] Position, FOV, IsDead, list counts, and each required pointer hop have meaningful `[OFF:VALID]` records.
- [ ] `Boxes=1` and skeleton are confirmed active during the runtime sample.
- [ ] Actor list resolves; ESP boxes and skeleton draw; item/loot markers render; Aim2 converges.
- [ ] Aim2 mannequin matches ESP preview bounds with no menu-height change.
- [ ] One build exists at `BrasaCheats_RobRun_Stage20_dump1202.exe`, and its SHA-256 is recorded.
- [ ] Runtime evidence is fresh and tied to that executable hash. Compilation alone is not a runtime pass.


