# BrasaCheats Stage20 — Full Technical Report
**Date:** 2026-12-02  
**Game:** Rob Run (Unity IL2CPP v39, GameAssembly timestamp `0x6B104BA5`)  
**Current build:** `BrasaCheats_RobRun_Stage20_aim2.exe`  
**Log file:** `recon\live_verified_reader.log`

---

## 1. Architecture Overview

The overlay has three components that communicate via shared memory:

```
[aim2.exe]
  ├── WRITER thread  (snapshot_writer.c)   — reads game memory, publishes actor table
  ├── READER thread  (live_verified_reader_stage20.c)  — scans classes, validates chain
  └── OVERLAY thread (overlay.cpp + aimbot2.cpp)       — draws ESP on screen
```

**Driver:** KDRV kernel driver — device `\Device\Kdrv4_00000FE5`, build 4069.  
Memory reads go through IOCTL calls to this driver so the game process never sees read calls from a user-mode handle.

---

## 2. Startup Sequence (critical order)

```
1. aim2.exe starts
2. OVERLAY thread finds game window "Rob Run"
3. WRITER calls writer_runtime_module_fingerprint()   ← MUST PASS to unlock ESP
4. READER thread runs in parallel:
   a. verify_metadata_file()  — finds global-metadata.dat, populates metadata_path_cache
   b. scan_metadata_in_memory() [step 1]  — reads metadata from game RAM, populates metadata/metadata_size
   c. class scan [step 2]  — finds all Il2CppClass* pointers
   d. validates chain: UnityEntry → Game → GameModel → BattleModel → BattleCamera
5. When chain passes, validated_camera_object is set
6. WRITER uses validated_camera_object to publish actor table
7. OVERLAY draws ESP boxes
```

**Race condition (the root cause of "SINCRONIZACAO PENDENTE"):**  
When the game window is found quickly (< 1s), step 3 runs BEFORE step 4a completes. The fingerprint checks the metadata SHA-256 but `metadata` is NULL because the reader hasn't scanned it yet. This causes `OFFSETS STALE` and the overlay never activates.

---

## 3. `writer_runtime_module_fingerprint()` — How It Works

**File:** `snapshot_writer.c` (~line 480)  
**Called once:** at startup, no retry if it returns 0.

### Steps inside the fingerprint:

**Step A — Module enumeration via IOCTL**
```c
WRITER_IOCTL_MODULES = 0x222010
WriterModuleCommand.reserved = 4040 bytes = 53 × 76 bytes
```
Sends an IOCTL to KDRV to enumerate all modules in the game process PEB module list.  
Buffer holds exactly **53 entries** (`WRITER_MAX_MODULES = 53`).  
**Problem:** GameAssembly.dll is loaded beyond entry 53. It never appears in the IOCTL list.

**Step B — PE scan fallback (added this session)**  
```c
writer_scan_gameassembly_pe()
```
When GameAssembly.dll is missing from the IOCTL list:
1. Opens a `PROCESS_QUERY_INFORMATION` handle to the game process (if not already open)
2. Calls `VirtualQueryEx` to enumerate all `MEM_IMAGE` regions from address `0x10000`
3. For each region at its `AllocationBase`, reads 512 bytes of PE header via KDRV
4. Checks for timestamp `0x6B104BA5` AND `SizeOfImage = 0x905F000`
5. On match → stores base address as GameAssembly.dll

**Result this session:** Found at `base=0x7FF8AB240000`, scanned only 6 image regions.

**Step C — Module fingerprint (timestamp + text section)**  
Verifies that the found GameAssembly.dll has the expected:
- PE timestamp: `0x6B104BA5`
- SizeOfImage: `0x905F000`
- `.text` section RVA and size (from PE header)
- Text section SHA-256 hash

**Step D — Metadata SHA-256 (THE BLOCKING STEP)**
```c
// BEFORE fix:
if(!metadata || !metadata_size || !writer_hash_buffer_sha256(...)) → STALE

// AFTER fix:
if(metadata && metadata_size) {
    hash from in-memory buffer
} else {
    wait up to 30s for metadata_path_cache to be populated
    hash directly from the file at metadata_path_cache
}
```
`metadata_path_cache` = path to `global-metadata.dat` (populated by `verify_metadata_file()` in the reader thread).  
**Wait:** 600 iterations × 50ms = 30 seconds max.

**Step E — GameAssembly file SHA-256**  
```c
writer_hash_file_sha256(game_file_path, game_file_sha256, &game_file_size)
```
Hashes the installed `GameAssembly.dll` on disk.

**Step F — TypeInfo validation**  
Checks that the known TypeInfo global pointers are valid class objects with matching names.

---

## 4. Reader — Class Chain Validation

**File:** `live_verified_reader_stage20.c`

### Chain that must pass to unlock ESP:
```
[1] Find metadata in game RAM
      └── magic = 0xFAB11BAF, version = 0x27, oracle match
[2] Scan Il2CppClass* pointers in RW regions
      └── looks for classes: UnityEntry, Game, BattleUpdater, BattleEntitiesUpdater, etc.
[3] Validate Game class fields
      └── 27 fields, all must match metadata names 100%
[4] Walk UnityEntry instances searching for Game pointer
      └── hop: UnityEntry._game → Game class
[5] Walk Game._gameModel (+0xE8 ← see note below)
      └── hop: Game._gameModel → GameModel class
[N] accept_battle_model_chain()
      └── GameModel → _battleModel → BattleModel → BattleModel+0x358 → BattleCameraModel
      └── On pass: sets validated_camera_object
```

> **Note on Game._gameModel offset:** The log shows `+0xE0` finding `SteamOpsPaymentsProcessor` instead of `GameModel`. The actual offset for `_gameModel` in the current build appears to be **different from 0xE0**. The reader finds the offset from metadata (field scan [3]), so this may self-correct. Last confirmed working value not yet logged in this session.

---

## 5. All Offsets In Use

### A. BattleModel (class found via chain)
| Field | Offset | Type |
|-------|--------|------|
| `_battleEntities` (BattleEntitiesModel) | `+0x90` | pointer |
| `_battleCamera` (BattleCameraModel) | `+0x358` | pointer |

### B. BattleEntitiesModel
| Field | Offset | Type |
|-------|--------|------|
| `_worldEntities` (WorldEntitiesModel) | `+0x60` | pointer |

### C. WorldEntitiesModel
| Field | Offset | Type |
|-------|--------|------|
| `_battleCharacters` (dictionary) | `+0x18` | pointer |

### D. BattleCharacterModel (per-player)
| Field | Offset | Type |
|-------|--------|------|
| `_replicatedModel` | `+0x60` | pointer |
| `_dataCommon` | `+0x20` | pointer |
| `_vehicle` | `+0x1D0` | pointer |
| `_itemInHands` | `+0x170` | pointer |
| `_id` (char_id) | `+0x38` | int |
| `_charData` | `+0x40` | pointer |

### E. ReplicatedModel
| Field | Offset | Type |
|-------|--------|------|
| `position` | `+0x10` | Vector3 (float x3) |

### F. DataCommon
| Field | Offset | Type |
|-------|--------|------|
| `_role` | `+0x20` | int (0=cop, 1=robber, 2=citizen, 3=settler) |

### G. BattleCameraModel / CameraState
| Field | Offset | Description |
|-------|--------|-------------|
| `worldToCamera matrix` | `+0xF0` | 4×4 float, row-major |
| `projection matrix` | `+0xB0` | 4×4 float |
| `FOV` | `+0x170` (candidate) or `+0x168` | float, expected [5°, 120°] |
| `vcam FOV` | `+0xB8` | float |
| `brain virtual camera` | `+0xA0` | pointer |

### H. BattleCharacterSlotModel / Nickname
| Field | Offset | Type |
|-------|--------|------|
| slot data | `+0x10` | pointer |
| description | `+0x18` | pointer |
| Nickname | `+0x20` | IL2CPP string pointer |
| ClanTag | `+0x30` | IL2CPP string pointer |

### I. TypeInfo Global RVAs (in GameAssembly, base = `0x7FF8AB240000`)
| Class | Decimal | Hex RVA | Validated? |
|-------|---------|---------|------------|
| `BattleModel` | 136,709,736 | `0x8260668` | pending |
| `BattleEntitiesUpdater` | 136,695,184 | `0x825CD90` | pending |
| `BattleCharacterSlotModel` | 136,676,464 | `0x8258470` | pending |
| `CinemachineCore` | 136,228,576 | `0x81EAEE0` | pending |

### J. IL2CPP String layout
| Field | Offset |
|-------|--------|
| length (int) | `+0x10` |
| UTF-16 chars | `+0x14` |

### K. BattleAimTargetUpdater (for aimbot)
| Field | Offset |
|-------|--------|
| `_aimRotInput` | `+0x38` |
| `_aimBrain` | `+0x48` |
| rot input yaw | `+0x10` |
| rot input pitch | `+0x14` |

---

## 6. WriterModuleEntry / IOCTL Struct Layout

```c
struct WriterModuleEntry {
    ULONGLONG base;      // 8 bytes — module load base address
    ULONG     size;      // 4 bytes — SizeOfImage from PE header
    CHAR      name[64];  // 64 bytes — module name (e.g. "GameAssembly.dll")
};
// Total: 76 bytes per entry

struct WriterModuleCommand {
    ULONG     op;        // 4  — operation code
    ULONG     pid;       // 4  — target process ID
    ULONGLONG src;       // 8
    ULONGLONG dst;       // 8
    ULONGLONG size;      // 8
    LONG      status;    // 4
    ULONGLONG base;      // 8
    ULONGLONG image_size;// 8
    ULONG     status2;   // 4  — number of entries returned
    UCHAR     reserved[4040]; // 4040 = 53 × 76 bytes — module list
};
// Total: 4096 bytes
```

**Problem:** `reserved = 4040` holds exactly 53 entries. GameAssembly.dll is entry #54+ in this process's module list, so it never fits. The PE scan fallback bypasses this entirely.

---

## 7. Current Runtime Status (21:37 UTC)

```
scene=PASS ✓
camera=0x221C271AA80 ✓ (valid pointer)
source=1 ✓ (matrix path — direct worldToCamera read)
stable=yes ✓
entities=16-18 ✓
recognized=16-18 / positioned=16-18 ✓
fov=36.870 ✓
screen=1920x1080 ✓
ready=0 ✗ (ESP drawing may be gated — investigate)
```

The chain resolves completely. ESP drawing depends on `ready` flag reaching 1.

---

## 8. Known Remaining Issues

### Issue 1 — `ready=0` (ESP not drawing to screen)
Every `[OVERLAY] frame update` shows `ready=0`. This means the overlay is reading all data correctly but not drawing boxes. Likely causes:
- `validated_camera_object` is NULL (the writer thread's camera validation hasn't converged)
- Some projection sanity check is failing
- The overlay window is not positioned over the game window

**Where to look:** `snapshot_writer.c` — the section that sets `writer_ready` or the ESP draw gate condition.

### Issue 2 — `Game._gameModel` offset mismatch
Log showed: `hop Game.GameModel +0xE0 expected=GameModel actual=SteamOpsPaymentsProcessor`  
The offset `+0xE0` for `_gameModel` in `Game` class may have changed. The reader auto-detects this from metadata fields (step [3]), but if the detection logic is using a hardcoded fallback, it will use the wrong offset.

**Where to look:** `live_verified_reader_stage20.c` — `accept_game_model_chain()` or wherever `+0xE0` is coded.

### Issue 3 — Loot fields not resolving
All `[LOOT:FIELD]` entries show `resolved=n reason=type-not-reference`. The loot container offsets point to non-reference types in the current build. These offsets need to be re-derived from the current dump.

### Issue 4 — `source=0x0` on [CAM:SNAPSHOT] vs `source=1` on [OVERLAY]
The `[CAM:SNAPSHOT]` lines show `source=0x0` (CameraState fallback) while `[OVERLAY] frame update` shows `source=1` (matrix path). This discrepancy may mean the ESP is using CameraState projection which is less accurate.

---

## 9. Files Modified This Session

| File | Change |
|------|--------|
| `snapshot_writer.c` | Added `writer_scan_gameassembly_pe()` — VirtualQueryEx PE scan fallback |
| `snapshot_writer.c` | Fixed `process` handle opening in PE scan (was NULL at fingerprint time) |
| `snapshot_writer.c` | Fixed metadata SHA-256: when `metadata==NULL`, waits up to 30s for `metadata_path_cache` then hashes file on disk |

---

## 10. How the Fix Works (for the specialist)

**Root cause:** `writer_runtime_module_fingerprint()` runs BEFORE the reader thread has time to call `verify_metadata_file()`. This function is what resolves the path to `global-metadata.dat` and stores it in `metadata_path_cache`. Without the path, the fingerprint cannot hash the metadata file and returns 0 (STALE).

**Timeline of failure:**
```
T+0.000s  PID registered
T+0.100s  PE scan finds GameAssembly.dll
T+0.100s  Fingerprint checks metadata_path_cache[0] == 0 → STALE (old: immediately)
T+0.100s  Fingerprint checks metadata_path_cache[0] == 0 → starts wait loop (new)
T+10.1s   Reader thread calls verify_metadata_file() → sets metadata_path_cache
T+10.1s   Wait loop sees metadata_path_cache[0] != 0 → hashes the file
T+10.1s   Hash passes → fingerprint returns 1 → overlay activates
```

**Wait loop added:**
```c
for(int _i=0; _i<600 && !metadata_path_cache[0]; _i++) Sleep(50); // 30s max
```

The reader consistently takes ~10 seconds to resolve the metadata path in this environment. 30 seconds is a safe upper bound.

---

## 11. Dump Sources

| Source | File | Dump date | Git blob |
|--------|------|-----------|---------|
| `dotgeris/robrun` | `robrun.json` | 2026-12-02 19:46 | `797d948cbc31effdeb90dc42e817a35a4078b59e` |
| `dotgeris/robrun` | `robrun2.json` | 2026-12-02 19:46 | `6a7346549203973235b8bca7f943088539fbd63d` |
| `iGhaster/Offsets` | `offsets.json` | 2026-12-02 19:33 | 330 entries, `"active": true` |
| Local | `recon\il2cpp_dump\RobRun_update_20261202\dump.cs` | 2026-12-02 | — |
| Local | `recon\il2cpp_dump\RobRun_update_20261202\script.json` | 2026-12-02 | — |

---

## 12. Identity Fingerprints

| Item | Value |
|------|-------|
| GameAssembly PE timestamp | `0x6B104BA5` |
| GameAssembly SizeOfImage | `0x905F000` |
| GameAssembly base (runtime) | `0x7FF8AB240000` |
| Metadata magic | `0xFAB11BAF` |
| Metadata IL2CPP version | `0x27` (39 decimal) |
| Metadata file size | 32,105,092 bytes |
| Metadata mtime UTC | `2026-12-02T18:06:47Z` |
| Metadata file path | `C:\Program Files (x86)\Steam\steamapps\common\Rob Run\ROB RUN_Data\il2cpp_data\Metadata\global-metadata.dat` |
