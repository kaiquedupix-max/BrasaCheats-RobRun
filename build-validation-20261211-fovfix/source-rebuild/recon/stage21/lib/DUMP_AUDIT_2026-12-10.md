# IL2CPP Dump Audit — 2026-12-10

First dump taken against the **currently installed** build. Every offset the
overlay relies on was re-verified against it; one code path was confirmed dead
and one earlier "fix" was reverted because the dump disproved it.

## Target build

| Item | Value |
| --- | --- |
| Unity | 6000.3.29f1 (96d2fe17529c) — `UnityPlayer.dll` 6000.3.29.9884414 |
| IL2CPP metadata version | **39** |
| `GameAssembly.dll` | 148,323,840 bytes, 2026-12-10 07:18 |
| `global-metadata.dat` | 32,055,860 bytes, 2026-12-10 07:18 |
| `CodeRegistration` | `0x1868FC2E0` |
| `MetadataRegistration` | `0x1878668B0` |
| Output | `dump.cs` 81.8 MB, `il2cpp.h` 129.7 MB, `script.json` 262.8 MB, `stringliteral.json` 3.0 MB, 215 dummy assemblies |

Note: the previous known-good dump (`RR-Studio-External-Source`, build label
2026-12-03) was `GameAssembly` 148,395,008 bytes. **The binary changed**, so all
offsets had to be treated as suspect until re-checked.

## How to reproduce

Il2CppDumper v6.7.46 and 3.2.1 both fail with
`ERROR: Metadata file supplied is not a supported version[39]`. Rewriting the
header version field to 31 does not help — v39 turned every table descriptor
into `(offset, byteSize, count)` triples, so the string-literal table decodes to
garbage. A v39-capable build is required.

```powershell
# framework-dependent build, runs on a local .NET 8 runtime (no admin, no install)
Invoke-WebRequest 'https://aka.ms/dotnet/8.0/dotnet-runtime-win-x64.zip' -OutFile dotnet-runtime8.zip
Expand-Archive dotnet-runtime8.zip -DestinationPath .\dotnet8

Invoke-WebRequest 'https://github.com/c01ns/Il2CppDumper/releases/download/v39.1/Il2CppDumper-win-x64-net8-v39.1.zip' -OutFile dumper.zip
Expand-Archive dumper.zip -DestinationPath .\dumper

$g = 'C:\Program Files (x86)\Steam\steamapps\common\Rob Run'
.\dotnet8\dotnet.exe .\dumper\Il2CppDumper.dll `
    "$g\GameAssembly.dll" `
    "$g\ROB RUN_Data\il2cpp_data\Metadata\global-metadata.dat" `
    .\out
```

The `Console.ReadKey` exception at the end is cosmetic — output is already
written when stdin is redirected.

## Verified against the live offsets in the code

| Chain | Field | Offset | Status |
| --- | --- | --- | --- |
| `BattleModel` | `CharacterSlotsModel` | 0x248 | ✅ matches |
| `BattleModel` | `BattleCameraModel` | 0x358 | ✅ matches |
| `BattleCameraModel` | `Position` / `Orientation` | 0x10 / 0x1C | ✅ matches |
| `BattleCameraModel` | `Forward` / `Right` / `Up` | 0x3C / 0x48 / 0x54 | ✅ matches |
| `BattleCameraModel` | `LookAtCameraOrientation` | 0x2C | ✅ present (unused by us) |
| `ClientCharacterSlotsModel` | `_slotByPublicId` | 0x10 | ✅ matches |
| `ClientCharacterSlotsModel` | `_slotByEntityId` | 0x18 | ✅ matches |
| `BattleCharacterSlotModel` | `_data` | 0x10 | ✅ matches |
| `BattleCharacterSlotModel` | `Nickname` (plain `string`) | 0x20 | ✅ matches |
| `BattleCharacterEntityModel` | `_slots` | 0x18 | ✅ matches |
| `PlayerEntityModel` | `PublicId` | 0x28 | ✅ matches |
| `EntityModel` | `Id` | 0x10 | ✅ matches |
| `SkeletonConfig` | `BonesCount` … `Head1Index` (`RootIndex` 0x34, `Head1Index` 0x48) | 0x10–0x4C | ✅ names present |
| `BattleUpdater` | `_battleModel` / `_battleEntitiesUpdater` | 0xE0 / 0x90 | ✅ 0x90 hardcode valid |
| `BattleEntitiesUpdater` | `_characterEntityViews` (Dictionary<int, …View>) | 0x110 | ✅ hardcode valid |
| `WorldEntitiesModel` | `_containers` / `_battleCharacters` / `_loots` | 0x20 / 0x18 / 0x38 | ✅ matches |

All 14 `writer_identity_field(...)` name lookups resolved to the same offset as
their hardcoded fallback — no drift.

## Findings

### 1. The pose-recovery assist chain is dead (real, dump-proven)

`snapshot_writer.c` ~8120–8212 walks
`BattleModel.BattleAssistanceModel.BattleAssistanceTargets ->
BattleAssistanceTargetModel.MainTargetPointModel.Transform`.

None of these exist in the current build:

```
BattleAssistanceModel            — no such type
BattleAssistanceTargetModel      — no such type
BattleAssistanceTargetPointModel — no such type
BattleAssistanceTargets          — no such field
```

What survives under that name is only the view/config layer
(`BattleAssistanceViewDescription`, `BattleAssistanceTargetView`,
`BattleAssistanceWeaponViewDescription`, `BattleAssistanceSettingsPreset`).
The aim target we can still read is `BattleModel.AimTargetModel` (0x198) /
`AimTargetModel.CharacterId` (0x10), which carries an id, not a position — so it
is not a drop-in replacement for the transform the old code wanted.

Effect: `[OVERLAY:AIM] source=BattleModel.BattleAssistanceModel…` can never
appear again; pose falls through to the bone path every time. Harmless
(guarded, no crash) but the code is misleading and costs a full failed walk per
frame. Left in place deliberately until the pose path is re-measured in-game.

### 2. Nickname offset was already correct — an attempted "fix" was reverted

`BattleCharacterSlotData` has **no** `Nickname`. Its fields are
`EntityId` 0x20, `PublicId` 0x28, **`ClanTag` 0x30**, `EOSProductUserId` 0x38,
`HasChatAccess` 0x40. Older reference material that puts "Nickname @ 0x30"
is describing a different build.

`BattleCharacterSlotModel` carries the nickname directly:
`_data` 0x10, `Description` 0x18, `<Nickname>k__BackingField` 0x20 (a plain
`string`).

A change that added a `BattleCharacterSlotData+0x30` fallback was written and
then **reverted** — at 0x30 it would have read `ClanTag`, i.e. printed the clan
tag as a nickname. Current code is back on `SlotModel+0x20` only.

If nicknames still render as `#entity_id`, the fault is downstream of the
offset: the entity→slot key match, or the resolution of the managed string —
not the field layout. Diagnostics already in place: `[NICK:KEY]`, `[NICK2:FAIL]`
with the failing stage named (`no_pubid`, `no_slots_ctr`, `no_slot_map`,
`no_entries`, `bad_count`, `MISS`) and `[NAME:SRC]`.

### 3. ADS camera

DS/ADS applies a separate aiming camera, not just a narrower FOV:
`CameraAnimationUpdater` holds `_deltaFovArmed` 0x40, `_deltaFovAimed` 0x44,
`_deltaDutchArmed` 0x48, plus per-shot FOV attack (`ResolveFovAttack`) and roll
kick. `BattleCameraModelUpdater` writes `BattleCameraModel` from a
`Cinemachine3rdPersonFollow`. So during ADS the synthesized
`BattleCameraModel` matrix can legitimately diverge from what is rendered —
position/FOV yes, roll/dutch no — while the native
`Camera.worldToCameraMatrix × projectionMatrix` decode tracks it exactly.

Confirmed direction for the ADS drift: prefer the native matrix path and only
fall back to synthesis when the native decode fails validation. The matrix math
in `writer_study2_camera_matrix` is a correct right-handed look-at, so a wrong
FOV there rescales rather than shifts; a vertical shift fingerprints a camera
source mismatch, not a bad formula.

### 4. Legacy fallbacks that can never fire (harmless)

* `field_offset_by_name(klass, "BattleModel")` — always follows a `_battleModel`
  attempt, which is the real field name. Dead second chance.
* `field_offset_by_name(runtime_class_addresses[3], "BattleUpdater")` in
  `writer2_start_instance_scan` — `BattleModel` has no `BattleUpdater` field in
  either direction (the updater holds the model). Cannot ever succeed.

Neither regresses anything; noted so nobody "fixes" them into something worse.

## Artifacts

Dump lives outside the repo (regenerable in ~2 minutes):

```
%LOCALAPPDATA%\Temp\opencode\robrun_dump_v39\
    dump.cs  il2cpp.h  script.json  stringliteral.json  DummyDll\
%LOCALAPPDATA%\Temp\opencode\fields_map.txt   # class|field|offset, 132,016 rows
%LOCALAPPDATA%\Temp\opencode\dotnet8\         # private .NET 8 runtime
%LOCALAPPDATA%\Temp\opencode\il2cppdumper-v39.1\
```

`fields_map.txt` is the flat index used to diff offsets; regenerate it from
`dump.cs` rather than trusting a stale copy.
