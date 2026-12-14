# BrasaCheats RobRun Stage20 — Complete Technical Report

**Target:** Rob Run (Unity IL2CPP v39, 64-bit Windows)
**Build tag:** Stage20
**Date written:** 2026-12-02
**Audience:** Someone who has never seen this codebase. Every concept is explained from scratch.

---

## Table of Contents

1. [System Architecture Overview](#1-system-architecture-overview)
2. [Kernel Driver Interface](#2-kernel-driver-interface)
3. [IL2CPP Runtime Navigation](#3-ilcpp-runtime-navigation)
4. [Shared Memory Layout (live_state.h)](#4-shared-memory-layout-live_stateh)
5. [Snapshot Writer — Game State Discovery](#5-snapshot-writer--game-state-discovery)
6. [Camera Pipeline](#6-camera-pipeline)
7. [Entity Pipeline](#7-entity-pipeline)
8. [Skeleton / Pose Pipeline](#8-skeleton--pose-pipeline)
9. [ESP Renderer (study2_esp.cpp)](#9-esp-renderer-study2_espcpp)
10. [Aimbot (study2_aim.cpp)](#10-aimbot-study2_aimcpp)
11. [Recoil Control (study2_recoil.cpp)](#11-recoil-control-study2_recoilcpp)
12. [Overlay Rendering Loop (overlay.cpp)](#12-overlay-rendering-loop-overlaycpp)
13. [Known Limitations and Failure Modes](#13-known-limitations-and-failure-modes)
14. [Known Bugs — Current Build](#14-known-bugs--current-build)
15. [Current Runtime Evidence: Camera, FOV, and Entity Refresh](#15-current-runtime-evidence-camera-fov-and-entity-refresh)

---

## 1. System Architecture Overview

The cheat is split into two independent Windows processes that communicate through a named shared-memory section.

```
┌─────────────────────────────────────────────────────────┐
│  snapshot_writer.exe  (runs as a separate process)      │
│                                                         │
│  Kernel driver ──→ read game memory ──→ LiveGameState  │
│  (IOCTL over \Device\Kdrv4_FE3)        (shared memory) │
└─────────────────────────────────────────────────────────┘
                           │  shared memory section
                           │  "Local\BrasaCheats_LiveState_v20"
                           ▼
┌─────────────────────────────────────────────────────────┐
│  overlay.exe  (the visible D3D11 overlay)               │
│                                                         │
│  LiveGameState ──→ ESP draw ──→ screen                 │
│                ──→ aimbot ──→ SendInput                 │
│                ──→ recoil control ──→ SendInput         │
└─────────────────────────────────────────────────────────┘
```

### Why two processes?

The kernel driver's read IOCTL requires the caller to supply the PID of the target process and the source virtual address. If the overlay and the writer were merged into one binary, the overlay's D3D/ImGui event loop would block the writer's high-frequency read loop. Separating them also means the overlay can be restarted without restarting the driver session.

### File list

| File | Language | Role |
|---|---|---|
| `snapshot_writer.c` | C | Reads game memory, publishes LiveGameState |
| `overlay.cpp` | C++ | D3D11 overlay, reads LiveGameState, runs aimbot |
| `study2_esp.cpp` | C++ | ESP draw functions |
| `study2_esp.h` | C++ | Structs: Camera, Pose, Actor, Settings, Stats |
| `study2_aim.cpp` | C++ | Aimbot logic |
| `study2_aim.h` | C++ | Structs: AimActor, AimSettings, AimState, AimResult |
| `study2_recoil.cpp` | C++ | Recoil compensation logic |
| `study2_recoil.h` | C++ | RecoilSettings, RecoilState, RecoilResult |
| `live_state.h` | C/C++ | Shared-memory layout (used by both processes) |

---

## 2. Kernel Driver Interface

### Device

The kernel driver exposes itself as `\Device\Kdrv4_FE3`. The user-space handle is opened with `CreateFile` using the device path `\\.\Kdrv4_FE3`.

### IOCTL codes

Three IOCTL codes are used:

| Code (hex) | Name | Purpose |
|---|---|---|
| `0x222010` | `IOCTL_KDRV_GET_VERSION` | Verify driver is loaded and responsive |
| `0x222014` | `IOCTL_READ` / PID-register op | Register the target PID (op=5) or perform a memory read (op=1) |
| `0x222014` with op=1 | Read | Copy `size` bytes from `src` (game process VA) to `dst` (local buffer) |

### CMD structure

```c
typedef struct {
    ULONG op;        // 1 = read, 5 = register PID
    ULONG pid;       // target process PID
    ULONGLONG src;   // source virtual address in target process
    ULONGLONG dst;   // destination buffer in this process
    ULONG size;      // byte count
    LONG status;     // driver fills: 0 = success
    ULONGLONG base;  // driver fills: module base (for version IOCTL)
    ULONG image_size;
    ULONG status2;
    UCHAR reserved[4040];
} CMD;
```

The structure is exactly 4096 bytes (one page).

### Maximum read size

`MAX_READ = 0x0FC0` (4032 bytes). Reads larger than this are split into multiple IOCTL calls automatically by the wrapper function `read_bytes`.

### writer_counted_device_io_control

This is a wrapper around the real `DeviceIoControl`. It:
1. Silently drops any IOCTL that is not op=1 (read) or op=5 (PID register), returning ERROR_ACCESS_DENIED and incrementing the fail counter.
2. On a successful read, increments `writer_read_ok_total` and resets `writer_read_fail_streak` to 0.
3. On any failure, increments `writer_read_fail_total` and `writer_read_fail_streak`.

The `writer_read_fail_streak` counter is monitored by the writer's main loop. If it exceeds a threshold, the writer interprets this as the game having crashed or exited and triggers a PID re-scan.

### Memory read helpers

```c
// Read 8-byte pointer from game VA
int read_u64(ULONGLONG va, ULONGLONG *out);

// Read 4-byte integer
int read_u32(ULONGLONG va, ULONG *out);

// Read a float
int read_float(ULONGLONG va, float *out);

// Read a Vec3 (12 bytes: x, y, z floats)
int read_vec3(ULONGLONG va, Vec3 *out);

// Read an arbitrary number of bytes
int read_bytes(ULONGLONG va, void *buf, ULONG size);
```

Each helper calls `DeviceIoControl` via the wrapper, then validates the returned size and driver status code.

### Module enumeration

On startup, the writer sends a special IOCTL (`WRITER_IOCTL_MODULES = 0x222010`) to get a list of all loaded modules in the target process (up to 53 entries). Each entry is a `WriterModuleEntry` (76 bytes: base address, image size, and name). The writer uses this to find:
- `GameAssembly.dll` — the IL2CPP native code
- `UnityPlayer.dll` — the Unity runtime
- `mono-2.0-bdwgc.dll` — if present (this is an older Mono build; Stage20 targets IL2CPP, so this is absent in the retail build)

The SHA-256 of `GameAssembly.dll`'s `.text` section is compared to `WRITER_EXPECTED_GAMEASSEMBLY_SHA256` to ensure offsets derived from the dump are still valid. If the hash mismatches, offsets are refused.

---

## 3. IL2CPP Runtime Navigation

Rob Run uses Unity's IL2CPP backend. This means the game's C# code was compiled to native C++ and then to x64 machine code. There is no .NET runtime; instead, IL2CPP provides a type system, reflection-like metadata, and a garbage-collected heap at runtime.

### Why IL2CPP navigation matters

IL2CPP does not have fixed field offsets. The offset of a field within a class is determined at runtime by IL2CPP's initialization code and varies between builds and platforms. The writer cannot assume `PlayerController.health` is always at `+0x18` — it must ask the runtime.

### Key IL2CPP concepts

| Concept | What it is |
|---|---|
| `Il2CppClass *` | The runtime representation of a C# class. Contains: name, namespace, field list, method list, parent pointer, instance size. |
| `FieldInfo *` | Describes one field: its name, type, and byte offset within the instance. |
| `Il2CppObject *` | Any managed heap instance. Starts with an `Il2CppClass *` pointer at offset 0 (the vtable/klass pointer). |
| `Il2CppString *` | A managed string. Length as a 32-bit int at `+0x10`, UTF-16 chars at `+0x14`. |
| `Il2CppArray *` | Managed array. Length at `+0x18`, first element at `+0x20`. |

### writer_field_offset_by_name

```c
int writer_field_offset_by_name(ULONGLONG klass, const char *name, ULONG *offset_out);
```

This is the most-called function in the writer. It:
1. Reads the `fields` pointer from `klass` (offset `+0x80` in IL2CPP v39).
2. Reads `field_count` from `klass+0x11C`.
3. Loops over all `FieldInfo` entries in the array.
4. For each field, reads its `name` pointer, then reads the name string from the game process.
5. Compares with `name` using `strcmp`.
6. If matched, reads the `offset` field from `FieldInfo` (offset `+0x18` within `FieldInfo`) and writes it to `*offset_out`.

Field offsets in IL2CPP instances include a hidden header of 16 bytes (the klass pointer and a monitor/lock word). So field offset 0x20 in `FieldInfo` means the data is at `instance + 0x20`. The writer always uses these raw offsets directly.

### writer_field_info_by_name

Same as above but also returns the full `Field` struct, which includes the type descriptor (used to validate that the field is a pointer type, a float, etc., not just any bytes).

### writer_class_name

```c
int writer_class_name(ULONGLONG klass, char *name_out, size_t cap);
```

Reads `klass->name` (a char pointer at a known offset) from the game process and copies it into a local buffer. Used to verify that a pointer actually points to the expected class before dereferencing it further.

### walk_fields

Iterates all fields of a class and prints them. Used during development/debugging to discover field layouts when working with a new class.

### canonical

```c
int canonical(ULONGLONG addr);
```

Validates that an address looks like a valid 64-bit Windows user-space pointer: not null, not in the kernel half (`>= 0x0000800000000000`), not suspicious round numbers. Returns 0 for obviously invalid addresses. Used as a lightweight sanity check before passing an address to a read function.

### writer_read_managed_string

```c
int writer_read_managed_string(ULONGLONG str_ptr, char *out, size_t out_cap);
```

Reads an `Il2CppString` from the game process:
1. Reads the 32-bit length at `str_ptr + 0x10`.
2. Validates: length must be `> 0` and `<= 128` (to prevent reading multi-kilobyte strings by accident).
3. Reads `length * 2` bytes of UTF-16LE data starting at `str_ptr + 0x14`.
4. Converts UTF-16LE to UTF-8 by truncating each character to its low byte (simple ASCII-only downcast; works for player names which are ASCII or basic Latin).

### writer_dynamic_pointer and writer_dynamic_value_depth

Some IL2CPP fields are wrapped in observable/reactive wrapper objects (`ReactiveProperty<T>`, `ReactiveValue<T>`). These store the actual value inside a `_value` or `_data` field rather than directly. `writer_dynamic_pointer` unwraps one level: it reads `_value` or `_data` from the wrapper. `writer_dynamic_value_depth` does it up to 2 levels deep.

### writer_authoritative_model_for_entity

```c
int writer_authoritative_model_for_entity(ULONGLONG entity, ULONGLONG entity_klass,
    ULONGLONG *model_out, ULONGLONG *model_klass_out);
```

Finds the primary data model object for a game entity (a `BattleCharacterEntity` or similar). It navigates: `entity → Data → AuthoritativeModel`. Used to find the character's data record (health, role, etc.).

### writer_slot_data_for_entity

```c
int writer_slot_data_for_entity(ULONGLONG entity, ULONGLONG entity_klass,
    ULONGLONG *slot_data_out);
```

This function finds the `SlotData` for an entity — an object that holds the player's nickname, public ID, and other account-level data. The path is:
```
BattleModel → _slotByEntityId (Dictionary) → lookup by entity_id → SlotData
```
It relies on `writer_tutorial_values[]`, a lookup table of entity addresses to keys, populated by `writer_tutorial_values_scan` which walks the dictionary's internal bucket array. This table allows converting entity memory addresses to their dictionary keys (entity IDs) for reverse lookup.

---

## 4. Shared Memory Layout (live_state.h)

The two processes communicate through a named Windows shared-memory section. The layout is defined in `live_state.h` and shared between `snapshot_writer.c` and `overlay.cpp`.

### Section name and size

The section is named `Local\BrasaCheats_LiveState_v20`. Its size is `sizeof(LiveGameState)`, typically around 2–4 MB depending on compile-time constants.

### Top-level LiveGameState structure

```c
typedef struct {
    // Actor state — double-buffered seqlock
    volatile LONG actor_sequence;         // odd = writer is writing
    volatile LONG actor_active_buffer;    // 0 or 1: which buffer is current
    volatile LONG actor_readers[2];       // reader reference counts per buffer
    ActorStateBuffer actor_buffers[2];    // double buffer

    // Camera — seqlock array (one per PID slot)
    Study2CameraSnapshot camera_snapshots[WRITER_MAX_CAMERA_SLOTS];

    // Pose records
    LivePoseRecord pose_records[kMaxActors];

    // Status / diagnostics
    char offset_self_test_reason[256];
    volatile LONG offset_self_test_state;  // 0=init, 1=ok, 2=fail, 3=map_wait
    volatile LONG64 writer_pid;
    volatile LONG64 writer_generation;

    // Rotation model for aimbot
    volatile LONG64 rotation_model_address;
    // ... additional fields
} LiveGameState;
```

### ActorStateBuffer

Holds up to `kMaxActors` (128) actors in flat arrays. All arrays are indexed by the same slot index:

```c
typedef struct {
    // Presence
    uint8_t entity_kind[kMaxActors];     // 0=empty, 1=player, 2=vehicle
    uint8_t in_vehicle[kMaxActors];
    uint8_t downed[kMaxActors];
    uint8_t same_party[kMaxActors];
    uint8_t role[kMaxActors];            // 1=cop, 2=robber, etc.
    uint8_t state[kMaxActors];           // 0=unknown, 1=active, 2=downed, 3=dead

    // Position
    Vec3 root[kMaxActors];               // world-space entity root
    Vec3 vehicle_position[kMaxActors];

    // Stats
    float health[kMaxActors];
    float armor[kMaxActors];

    // Identity
    uint64_t entity_addr[kMaxActors];
    int64_t entity_id[kMaxActors];

    // Strings
    char nickname[kMaxActors][64];
    char weapon[kMaxActors][64];

    uint32_t actor_count;
} ActorStateBuffer;
```

### Study2CameraSnapshot

The camera data for each running camera source. The writer publishes to this using a seqlock (see Camera Pipeline section).

```c
typedef struct {
    volatile LONG sequence;      // seqlock: odd = being written
    float world_to_clip[16];     // row-major 4x4 matrix
    Vec3 position;               // camera world position
    Vec3 forward;                // normalized forward vector
    Vec3 right;                  // normalized right vector
    Vec3 up;                     // normalized up vector
    float fov_y;                 // vertical FOV in degrees
    uint32_t width, height;      // screen dimensions
    uint64_t sampled_ms;         // GetTickCount64 at sample time
    int64_t sampled_qpc;         // QueryPerformanceCounter at sample time
    uint32_t valid;              // 1 when data is usable
    uint32_t pid;                // PID of game when this was written
} Study2CameraSnapshot;
```

### LivePoseRecord

One per entity. Holds the latest skeleton joint positions.

```c
typedef struct {
    uint64_t addr;               // entity memory address
    int64_t entity_id;           // entity numeric ID
    uint64_t updated_ms;         // last write timestamp
    uint64_t point_updated_ms;   // last time any joint was updated
    uint32_t valid;
    uint8_t has_head;
    Vec3 head;                   // head position (world space)
    Vec3 aim_point;              // aim target (world space)
    PoseRig rig;                 // 22 joints + parent indices
} LivePoseRecord;
```

### PoseRig

```c
typedef struct {
    Vec3 world[22];        // world-space positions of 22 joints
    uint8_t parent[22];    // parent joint index for each joint
    uint32_t valid_mask;   // bitmask: bit i = joint i is valid
} PoseRig;
```

### Seqlock protocol (double-buffered actors)

The actor state uses a double-buffer + seqlock pattern:

**Writer side:**
```c
// Before writing:
InterlockedIncrement(&state->actor_sequence);  // make it odd = write in progress
MemoryBarrier();
// ... write to actor_buffers[1 - actor_active_buffer] ...
MemoryBarrier();
InterlockedExchange(&state->actor_active_buffer, new_buffer);
InterlockedIncrement(&state->actor_sequence);  // make it even = write done
```

**Reader side:**
```c
while (true) {
    LONG seq1 = InterlockedCompareExchange(&state->actor_sequence, 0, 0);
    if (seq1 & 1) continue;  // odd = writer active, spin
    int buf = state->actor_active_buffer;
    // copy data from actor_buffers[buf]
    LONG seq2 = InterlockedCompareExchange(&state->actor_sequence, 0, 0);
    if (seq1 == seq2) break;  // sequence unchanged = read is consistent
}
```

This ensures readers never see a partially-written frame.

---

## 5. Snapshot Writer — Game State Discovery

The snapshot writer is the core of the system. It is a C program that runs in an infinite loop, reading game state through the kernel driver and writing it to the shared memory section.

### Startup sequence

1. Open `\Device\Kdrv4_FE3` (kernel driver handle).
2. Create/open the named shared memory section.
3. Scan all running processes for `RobRun.exe` (or its full executable name).
4. Register the found PID with the driver (op=5 IOCTL).
5. Find `GameAssembly.dll` and `UnityPlayer.dll` bases via module enumeration.
6. Validate the `GameAssembly.dll` SHA-256 hash.
7. Find the IL2CPP metadata root (`il2cpp_domain_get`, `il2cpp_domain_get_assemblies`, etc.) by scanning the `.text` section of `UnityPlayer.dll` for known byte patterns.
8. Load the metadata dump file (a pre-generated `.json` or binary file containing class/field/method metadata for the specific game build).
9. Start the camera worker thread.
10. Start the entity poll loop.

### writer_handle_pid_change

Called whenever a new game PID is detected (game restarted or first launch). It:
1. Resets all cached addresses to 0: `writer_camera_address`, `writer_camera_klass`, `writer_brain_address`, etc.
2. Resets `writer_camera_source_address` to 0 via `InterlockedExchange64` (critical: old process VA space is gone).
3. Resets `writer_fov_source` to `WRITER_FOV_NONE`.
4. Resets the entity slot table.
5. Triggers a full re-scan of all IL2CPP addresses.

**Why clearing `writer_camera_source_address` on PID change matters:** The source address is a virtual address in the game process's address space. When the game restarts, that VA space no longer exists. If the writer kept using the old address, all reads would return garbage or fail silently. After PID reset, the camera worker must find a new valid camera address before it can publish.

### Game model scan

The writer walks the IL2CPP object graph starting from fixed static roots:

```
UnityPlayer.dll → GameObjectManager global → ActiveSceneState
    → BattleModel (the top-level game state object)
    → BattleCameraModel (camera basis)
    → BattleCharacterEntities (entity list)
```

The `GameObjectManager` global pointer is found by scanning `UnityPlayer.dll`'s `.text` section for a known byte signature (a unique sequence of bytes that precedes the pointer load in the disassembly). This scan is done once and the result is validated by checking that it points to a structure with plausible values.

### writer_scene_ready

A flag (`int writer_scene_ready`) that is set to 1 once the writer has found both `BattleModel` and `BattleCharacterEntities` with plausible data. All entity and camera reading is gated on this flag.

On map transitions, `writer_scene_ready` is set back to 0 and the writer re-scans for the new scene objects. During this re-scan period, the camera and entity data are stale.

---

## 6. Camera Pipeline

The camera pipeline is the most complex part of the system. It runs in a dedicated thread at 165 Hz and publishes a 4×4 world-to-clip matrix + camera basis to the shared memory camera seqlock.

### Why a dedicated thread?

Camera data changes every frame (the game runs at ~60–144 FPS). Reading it in the entity poll loop would add latency. A dedicated 165 Hz thread means the overlay always has camera data that is at most ~6 ms old.

### volatile LONG64 writer_camera_source_address

This is the central state variable for the camera pipeline. It holds the game-process virtual address of the `BattleCameraModel` instance that the camera worker is currently reading.

- Set to 0 on PID reset (old process address space is gone).
- Set to the validated address when a new camera is found and passes all validation checks.
- **NOT cleared on map transitions** — this is the key design decision (see Map Transition Behavior below).

### Camera value reading: writer_camera_values

```c
int writer_camera_values(ULONGLONG klass, Vec3 *pos, Vec3 *fwd, Vec3 *right, Vec3 *up);
```

Given the game-process address of the `BattleCameraModel` class, reads the four vectors using runtime `FieldInfo` offsets:
- `Position` → Vec3 at `model + field_offset("Position")`
- `Forward` → Vec3
- `Right` → Vec3
- `Up` → Vec3

After reading, the function validates:
- All four vectors are finite (no NaN/Inf).
- The forward vector length is between 0.9 and 1.1 (approximately normalized).
- The dot product `dot(forward, right)` is below 0.1 (they are approximately perpendicular).
- The dot product `dot(forward, up)` is below 0.1.

If any check fails, the read returns 0 (failure) and the camera worker does not update the published matrix.

### FOV chain: writer_read_brain_fov

The camera pose (position, forward, right, up) gives the camera's location and orientation, but not its zoom. The vertical FOV is read separately through the `CinemachineBrain` chain.

The writer tries four sources in order, stopping at the first that succeeds:

**Source 1 — CurrentCameraState.Lens.FieldOfView**
```
CinemachineBrain → CurrentCameraState (at brain+0xB0)
    → first float at CameraState pointer
```
If the float is between 30° and 120°, it is accepted.

**Source 2 — OutputCamera.fieldOfView**
```
CinemachineBrain → OutputCamera (at brain+0x50)
    → Camera.fieldOfView FieldInfo offset
    → float
```

**Source 3 — PreviousFrameVirtualCamera.m_Lens.FieldOfView**
```
CinemachineBrain → mActiveCameraPreviousFrame (at brain+0xA0)
    → m_Lens FieldInfo offset
    → LensSettings struct → first float (FieldOfView)
```

**Source 4 — NativeCamera.fieldOfView** (added in Stage20)
```
writer_output_camera_address → Camera component
    → fieldOfView FieldInfo offset
    → float
```

This source is a fallback that bypasses the Cinemachine chain entirely. It reads the native `Camera` component directly. It is less accurate during cinematic sequences but always works.

**Stability gate:** A candidate FOV is only accepted after 8 of 10 consecutive samples (spaced 16 ms apart) return a value in the same 1° window. This prevents brief glitches (map loading, camera cuts) from corrupting the matrix.

**fov_available fallback:** If `writer_fov_source == WRITER_FOV_NONE` (no source has been validated yet), the camera worker will still publish with `fov_y = 60.0°` as a default. This prevents the ESP from being stuck waiting forever on the first map load. The 60° default may cause slightly wrong projection during the first few seconds, but it is better than no ESP at all.

### Matrix construction

Once the writer has a valid pose and FOV, it builds a row-major 4×4 world-to-clip matrix:

```
tanV = tan(fov_y_degrees * π / 360)
tanH = tanV * (screen_width / screen_height)

row 0: [Right.x/tanH,  Right.y/tanH,  Right.z/tanH,  -dot(position,Right)/tanH ]
row 1: [Up.x/tanV,     Up.y/tanV,     Up.z/tanV,     -dot(position,Up)/tanV    ]
row 2: [Forward.x,     Forward.y,     Forward.z,     -dot(position,Forward)     ]
row 3: [Forward.x,     Forward.y,     Forward.z,     -dot(position,Forward)     ]
```

This is a custom matrix that is NOT a standard perspective projection. It has no near/far clip planes. The W component in clip space (`clip.w`) equals `dot(world - camera_position, forward)`, which is the camera-space depth. The ESP's `Project()` function rejects points where `clip.w <= 0.001` (behind the camera).

### Publishing with seqlock

The camera worker writes to `camera_snapshots[slot]` using the seqlock:
1. Increment `snapshot.sequence` (makes it odd = write started).
2. Write `world_to_clip`, `position`, `forward`, `right`, `up`, `fov_y`, `width`, `height`, `sampled_ms`.
3. Increment `snapshot.sequence` again (makes it even = write done).

The overlay reads with the inverse pattern, retrying if `sequence` is odd or changes between the two reads.

### Map transition behavior

When the writer detects a map change (new `BattleModel` or scene generation counter increments), it:
1. Sets `writer_scene_ready = 0`.
2. Sets `writer_context_valid = 0`.
3. Sets `writer_camera_address = 0` (the camera model address is gone).
4. Does **NOT** clear `writer_camera_source_address`.

**Why not clear it?** If the source address is cleared on map change, the camera worker cannot publish until a new camera is found and validated (which involves the 10-sample stability gate = ~160 ms minimum). During those 160+ ms, the overlay's camera data ages past `kCameraGraceMs = 1500 ms` and ESP stops rendering.

By keeping the old source address, the camera worker will attempt reads from it. Those reads will fail silently (the old camera object was freed), so no publish happens, and the last good snapshot stays valid within the 1500 ms grace window. Meanwhile, the writer's re-scan finds the new camera address (usually within 100–300 ms), passes the stability gate, and updates `writer_camera_source_address` to the new address. The ESP has no visible gap.

**On PID reset, the source address IS cleared**, because the entire virtual address space of the old process is gone. Keeping a dead-process address would cause the driver read IOCTL to return garbage or errors.

---

## 7. Entity Pipeline

The entity pipeline reads all player entities from game memory and publishes them to the `ActorStateBuffer` in shared memory.

### Entity list discovery

```
BattleModel → BattleCharacterEntities (FieldInfo "entities")
    → Il2CppArray of BattleCharacterEntity*
```

The array length and each element pointer are read from the game process. The writer iterates all elements.

### Per-entity data extraction

For each entity pointer, the writer reads:

**Health and armor:**
```
entity → AuthoritativeModel (writer_authoritative_model_for_entity)
    → HealthComponent FieldInfo offset
    → current_health float, max_health float
    → ArmorComponent FieldInfo offset
    → current_armor float
```

**Role (cop, robber, etc.):**
```
entity → AuthoritativeModel → Data → CommonData → Role → Id (string)
```
The role string is mapped to a numeric code (0=unknown, 1=cop, 2=robber, 3=citizen, etc.).

**Root position:**
```
entity → Transform → position Vec3
```
This is the entity's world-space feet position.

**Vehicle state:**
Checks `entity → InVehicle bool`. If in a vehicle, also reads the vehicle's `CarModel` or `HelicopterModel` transform for `vehicle_root`.

**Party / same team:**
```
entity → PartyComponent → party_id int64
```
Compared to local player's party_id to determine `same_party`.

**Weapon:**
```
entity → EquippedWeaponModel → WeaponData → Name string
```

**Nickname:**
```
writer_slot_data_for_entity(entity, entity_klass, &slot_data)
    → slot_data → Nickname FieldInfo offset → nickname_model
    → writer_dynamic_pointer(nickname_model, &managed_string)
    → writer_read_managed_string(managed_string, out, out_cap)
```
The nickname is wrapped in a reactive observable; `writer_dynamic_pointer` unwraps one level to get the actual `Il2CppString*`. Then `writer_read_managed_string` converts UTF-16 to UTF-8.

### writer_tutorial_values — the entity-ID dictionary

The `writer_slot_data_for_entity` function requires knowing each entity's integer ID (used as a dictionary key). IL2CPP dictionaries are hash tables with bucket arrays; the writer scans the bucket array of `BattleModel._slotByEntityId` and builds a local lookup table `writer_tutorial_values[4096]` mapping entity memory addresses to their keys.

`writer_tutorial_values_scan` does this scan:
1. Reads the dictionary's `_buckets` array pointer.
2. Reads the `_entries` array pointer.
3. For each entry in `_entries`, reads the `key` (int64 entity_id) and `value` (SlotData pointer).
4. Looks up each entity address in the entity list to find which entity corresponds to which SlotData.
5. Populates `writer_tutorial_values[]` with `{entity_addr → entity_id}` pairs.

This scan runs every few seconds to stay current as players join/leave.

### Publishing the actor buffer

After collecting all entity data, the writer atomically publishes the double-buffered actor state:
1. Writes to the inactive buffer (the one NOT pointed to by `actor_active_buffer`).
2. Atomically swaps `actor_active_buffer` using `InterlockedExchange`.
3. Increments `actor_sequence` by 2 (always keeps it even after the write).

---

## 8. Skeleton / Pose Pipeline

The skeleton pipeline reads the positions of 22 bone joints for each entity and publishes them to `LivePoseRecord` slots in shared memory.

### kJointCount = 22

The game's character animator has exactly 22 bones that the writer tracks. The joint indices map to:

| Index | Bone |
|---|---|
| 0 | Hips |
| 1 | Spine |
| 2 | Chest |
| 3 | Neck |
| 4 | Head (primary) |
| 5 | Head (secondary / duplicate) |
| 6–10 | Left arm chain (shoulder → wrist) |
| 11–14 | Right arm chain |
| 15–18 | Left leg chain (thigh → foot) |
| 19–21 | Right leg chain |

**Bone 4 and 5** are both "head" bones — the game stores two overlapping head transforms. Drawing a skeleton line from parent to child for bones 4 and 5 creates a spurious line across the head. The ESP renderer's `draw_skeleton` explicitly skips `child == 4` and `child == 5` in the bone line drawing loop, drawing the head as a separate circle instead.

### Pose reading path

```
entity → Animator → BoneTransform array
    → for each bone: BoneTransform.position Vec3
```

The writer reads all 22 transforms in a single batch if possible (using a MAX_READ-sized IOCTL), then validates each:
- Position must be finite.
- Position must be within reasonable game-world bounds (not NaN or billions).

For each valid joint, the writer sets the corresponding bit in `valid_mask` and writes the position to `rig.world[i]`.

### Parent indices

The parent index for each joint (`rig.parent[i]`) is determined by the game's animator hierarchy. The writer reads this from the `Animator` component's bone parent table on the first scan, then caches it. This is used by the ESP renderer to draw bone lines from each joint to its parent.

### PoseRig stamping

Each `LivePoseRecord` has `point_updated_ms` (last time any joint was written) and `updated_ms` (last time the entire record was written). The overlay uses `point_updated_ms` to decide if a pose is fresh enough to draw.

### kPoseFreshMs and kPoseStaleMs

- `kPoseFreshMs = 400 ms`: A pose is "fresh" if it was written within the last 400 ms. Fresh poses are drawn with full skeleton.
- `kPoseStaleMs = 750 ms`: A pose is "stale but acceptable" if it is 400–750 ms old. Stale poses are still drawn (with potentially outdated joint positions), but a debug indicator shows them in a different color.
- Beyond 750 ms: The pose is rejected; no skeleton is drawn.

---

## 9. ESP Renderer (study2_esp.cpp)

### Project() — world to screen

```cpp
bool Project(const Camera &camera, Vec3 world, ImVec2 &screen, float *depth);
```

This is the fundamental operation that converts a 3D world-space point to a 2D screen pixel coordinate.

**Algorithm:**
1. Multiply the world point `(x, y, z, 1)` by `camera.world_to_clip[16]` (row-major 4×4 matrix).
2. This produces a clip-space vector `(clip[0], clip[1], clip[2], clip[3])`.
3. Reject if `clip[3] <= 0.001` (point is behind the camera plane).
4. Compute normalized device coordinates: `ndcX = clip[0] / clip[3]`, `ndcY = clip[1] / clip[3]`.
5. Convert to pixel: `x = (ndcX * 0.5 + 0.5) * width`, `y = (1 - (ndcY * 0.5 + 0.5)) * height`.
6. The Y flip `(1 - ...)` converts from OpenGL-style Y-up NDC to screen-space Y-down.

**Depth:** `clip[3]` equals the camera-space depth (distance from camera plane). Returned via the optional `depth` pointer.

### pose_bounds() — skeleton bounding box

```cpp
bool pose_bounds(const Camera &camera, const Actor &actor, uint64_t now_ms,
    Bounds &out, bool allow_stale = false);
```

Projects all valid joints onto screen and computes the axis-aligned bounding rectangle. Requirements:
- At least 4 joints must project to screen successfully (rejects players barely peeking around a corner where only 1-2 joints are visible).
- The resulting box must be taller than 2 pixels and shorter than 85% of screen height (rejects degenerate cases).
- The box must be wider than 2 pixels and narrower than 45% of screen width.
- Width must be less than 1.75× height (rejects horizontal artifacts).

A small padding is added: 3.5% of height on X sides, 2.5% on Y sides.

### estimated_bounds() — fallback box

When no skeleton is available, the writer uses a simple height-based estimate:
1. Project the entity root position (feet) to screen.
2. Project `root + (0, fallback_height_m, 0)` (a point above the feet).
3. The vertical extent between these two points gives the box height.
4. Width is `height * 0.20` on each side.

This gives a reasonable box for players whose skeletons failed to read.

### vehicle_pose_near_root()

For players inside vehicles, skeleton joint positions can be wildly wrong if the pose is computed in world space while the vehicle is moving. This function validates that all skeleton joints are within 4.5 m of the vehicle root transform. If any joint is farther than 4.5 m, or fewer than 4 joints pass, the pose is rejected.

### draw_skeleton() — bone lines and head circle

```cpp
uint32_t draw_skeleton(ImDrawList *dl, const Camera &camera,
    const Actor &actor, const Bounds &bounds, ImU32 color, float thickness,
    int mode, bool head_dot);
```

**Skeleton modes:**
- `mode == 2`: Head-only (draws the head circle, no bone lines).
- `mode == 3`: Simple skeleton (a subset of "important" joints only: spine, hips, neck, wrists, knees, ankles).
- `mode == 4`: Full skeleton (all 22 joints minus bones 4 and 5).

**Head rendering:**
1. Uses bone 4 (Head) as the primary position.
2. If bone 5 (second head) is close (0.04–0.32 m), uses the midpoint of bones 4 and 5.
3. Estimates head radius using the neck-to-head distance (joints 3→4): `radius_world = clamp(neck_head * 1.15, 0.07, 0.14)`.
4. Projects a point along the head axis by `radius_world` to get a projected radius in pixels.
5. Draws: shadow circle → black outline circle → colored circle → optional white center dot.

**Bone line rendering:**
1. Skip bones 4 and 5 as line endpoints (they are drawn as the head circle above).
2. For each other joint, draw a line from `joint → parent[joint]`.
3. Reject lines where the 3D distance between joint and parent exceeds `kMaxBoneLength = 2.5 m` (prevents long, spurious lines to distant bones from bad reads).
4. Use `clip_segment()` to crop lines that extend outside the screen.
5. Each line gets three passes: thick dark shadow, slightly thinner dark fill, thin colored outline. This gives the hand-painted look.

### interpolate_pose() — temporal smoothing

```cpp
Pose interpolate_pose(uint64_t identity, const Pose &input, uint64_t now_ms);
```

The writer publishes poses at ~30–60 Hz, but the overlay renders at ~144 Hz. Without interpolation, skeletons would appear to stutter. This function:
1. Keeps a `PoseHistory` per entity (previous pose + latest pose).
2. Computes a render target time: `now_ms - delay_ms`, where `delay_ms` is clamped between 8 and 50 ms based on the inter-pose interval.
3. Linearly interpolates joint positions between `previous` and `latest` based on `t = (target - previous_ms) / (latest_ms - previous_ms)`.
4. Only interpolates joints that are valid in both frames (`shared_mask`).
5. Prunes entries for entities not seen in the last 500 ms.

### draw_radar()

A circular minimap drawn in a configurable corner of the screen. Shows all actors as colored dots:
- Blue: police (role == 1)
- Orange-red: robbers (role == 2)
- Light purple: others

If `settings.radar_rotate` is true, the map is rotated to align the local player's forward direction with up. Scale: `radius / radar_range_m` pixels per meter.

### draw_offscreen()

If an actor is beyond the render distance but within the offscreen arrow range, draws a small triangle (arrow) on the screen edge pointing toward the actor's projected position. The arrow is placed at the intersection of the screen edge with the direction from screen center to the projected point.

### Draw() — main render entry point

```cpp
void Draw(ImDrawList *dl, const Frame &frame, const Settings &settings,
    uint64_t now_ms, Stats *stats_out);
```

Called once per frame by the overlay. The pipeline per actor:
1. Gate on camera freshness: skip the entire draw if `now_ms - camera.sampled_ms >= 1500 ms`.
2. Skip actors that fail settings filters (local player, downed, dead, in vehicle, beyond max distance).
3. Try to get a bounding box via `pose_bounds` → fallback `pose_bounds(allow_stale)` → vehicle marker → `estimated_bounds`.
4. Classify why skeleton cannot draw (null model, zero bones, stale pose, seated in vehicle, distance cull, class reject).
5. Draw skeleton or fallback indicator dot.
6. Draw bounding box.
7. Draw health bar (vertical bar on the left side of the box).
8. Draw labels (name, state, weapon, distance) using the `draw_label` helper.

---

## 10. Aimbot

The aimbot has two layers that run in sequence every frame:

1. **`study2::UpdateAim()` in `study2_aim.cpp`** — target selection and lock logic. Returns `AimResult` containing the best target's world-space position (`result.target_world`) and screen-space pixel deltas (`result.move_x/y`).
2. **`update_study2_aim()` in `overlay.cpp`** — takes `result.target_world` and **writes the rotation directly** into the game's rotation model (yaw/pitch fields) via `snapshot_writer_write_aim()`. Does **not** use `result.move_x/y` or SendInput.

---

### Layer 1 — study2::UpdateAim() (study2_aim.cpp)

```cpp
AimResult UpdateAim(AimState &state, const Camera &camera,
    const AimActor *actors, uint32_t actor_count,
    const AimSettings &settings, uint64_t now_ms);
```

#### Pre-flight checks

Before any candidate selection, UpdateAim validates:
- `settings.enabled` — aimbot is turned on.
- `settings.foreground` — Rob Run is the foreground window.
- `settings.activation_held` — the activation key (usually mouse side button) is held.
- `settings.actor_age_ms < 150 ms` — the actor frame is recent.
- Camera is fresh: `now_ms - camera.sampled_ms < kPoseFreshMs (200 ms)`.
- FOV is valid: 30°–120°.
- Target joint is in range: 0–21.

If any check fails, `ResetAim` is called (clears lock state) and an empty result is returned with a status string.

#### candidate_allowed()

Filters which actors can be targeted:
- Not null identity.
- Not the local player.
- Finite root position.
- Distance <= `max_distance_m`.
- Not dead (`state == 3`).
- Not downed if `skip_downed`.
- Not same party if `!include_teammates`.
- Not role 6 (clan) if `!include_clan` and role filter is not explicitly "clan".
- Not police if `skip_police`.
- Passes `role_matches(role, role_filter)`.

#### Target point selection

For each allowed actor:
1. Check if the desired joint (`settings.joint`) has a valid, fresh pose.
2. For vehicle players, also validate `vehicle_pose_near_root`.
3. If the joint is unavailable and `pose_fallback` is enabled: estimate the joint position using `root + fallback_height_m * height_fraction[joint]`. The `height_fraction` array gives each joint's approximate height as a fraction of the character's total height.
4. Project the point to screen with `Project()`.
5. Compute screen distance from screen center: `sqrt(dx² + dy²)`.

#### Lock retention

If the previously locked target is visible on screen and within `retain_radius = radius * 1.75`, it is kept locked regardless of whether a closer target exists. This prevents the aimbot from "flicking" between targets.

#### Move calculation (screen-space deltas — used for reference only)

```cpp
const float dx = (selected_screen.x - center_x) * fov_scale;
const float dy = (selected_screen.y - center_y) * fov_scale;
```

These `move_x/y` values are computed but **not used** for mouse input in the current build. `overlay.cpp` reads `result.target_world` instead and writes the rotation model directly (see Layer 2).

#### accumulate_step() — sub-pixel accumulation

```cpp
float accumulate_step(float delta, float alpha, float &remainder);
```

Mouse movements are integer pixels. If `alpha * delta = 0.3 pixels`, we cannot send 0.3 — we send 0 and accumulate the 0.3 as a remainder for the next frame. This prevents the aimbot from "losing" small corrections. The function:
1. Computes `desired = delta * clamp(alpha, 0, 1)`.
2. If the desired direction reversed (remainder and desired have opposite signs), flush the remainder.
3. Sum `desired + remainder`.
4. If the sum is below `kMinimumStep = 0.25`, accumulate and return 0.
5. Otherwise clamp to ±64, truncate to integer, store the fractional part as new remainder.

---

### Layer 2 — update_study2_aim() (overlay.cpp)

This is the **actual rotation-write layer**. Called once per frame after `study2::UpdateAim()` returns a valid target.

#### Pre-flight (overlay side)

- `result.target_valid` must be true.
- `g_rotation_model_addr` must be non-zero (rotation model resolved by snapshot_writer).
- `snapshot_writer_read_rotation()` must succeed to get current `cur_yaw` and `cur_pitch`.
- Live camera must be fresh (`now - camera.sampled_ms < 1500 ms`).
- Target world position and camera position must both be finite vectors.
- Distance from camera to target must be >= 0.5 m.

#### World-space yaw/pitch formula (Unity convention)

```cpp
const float dx = target_world.x - camera_position.x;
const float dy = target_world.y - camera_position.y;
const float dz = target_world.z - camera_position.z;
const float dist = sqrtf(dx*dx + dy*dy + dz*dz);

const float target_yaw   =  atan2f(dx, dz) * (180.0f / π);
const float target_pitch = -asinf(dy / dist) * (180.0f / π);
```

- **Yaw:** `atan2(x, z)` — Unity's forward is +Z, right is +X. This gives the horizontal angle directly in the game's coordinate space.
- **Pitch:** `-asin(dy / dist)` — negative because positive pitch = looking down in Unity. `dy > 0` (target above) → negative pitch → look up.

#### Smoothing

```cpp
const float delta_yaw   = aim_wrap_degrees(target_yaw - cur_yaw);
const float delta_pitch = target_pitch - cur_pitch;
const float alpha = 1.0f - expf(-dt_ms / smoothing_ms);

float new_yaw   = cur_yaw   + delta_yaw   * alpha;
float new_pitch = cur_pitch + delta_pitch * alpha;
```

- `aim_wrap_degrees()` wraps the yaw delta to [-180, +180] to avoid the 359°→0° discontinuity.
- `smoothing_ms` (configurable, clamped 12–300 ms) controls how quickly the aim snaps to target. Lower = faster, higher = more natural.
- `dt_ms` is clamped to 50 ms per frame to prevent huge jumps after a stall.
- Final yaw is wrapped to [-180, +180]; pitch is clamped to [-89, +89].

#### Rotation write

```cpp
snapshot_writer_write_aim(g_rotation_model_addr, new_yaw, new_pitch, 0);
```

Writes the validated yaw/pitch fields in the game's rotation model. The writer validates both fields are IL2CPP R4 (float) via FieldInfo before writing. No sensitivity manipulation is performed.

---

## 11. Recoil Control (study2_recoil.cpp)

### Purpose

When firing a weapon, the game's camera pitches upward (recoil). The recoil controller detects this upward pitch and sends a downward mouse movement to compensate, keeping the crosshair on target.

### UpdateRecoil()

```cpp
RecoilResult UpdateRecoil(RecoilState &state, Vec3 camera_forward,
    int64_t camera_tick_us, const RecoilSettings &settings,
    bool new_camera_sample);
```

Called each time a new camera sample is available (when `new_camera_sample == true`).

**Algorithm:**
1. Convert `camera_forward` to `(yaw, pitch)` in degrees via:
   - `yaw = atan2(forward.x, forward.z) * 57.296°`
   - `pitch = asin(forward.y) * 57.296°`
2. Compute delta: `delta_yaw = wrap_degrees(yaw - previous_yaw)`, `delta_pitch = pitch - previous_pitch`.
3. Reject if delta exceeds 20° per frame (this would be a camera cut, not recoil).
4. Compute correction:
   - `strength = settings.strength_percent / 100.0`
   - `gain = settings.counts_per_degree * strength`
   - `move_x = delta_yaw * yaw_sign * gain`
   - `move_y = delta_pitch * pitch_sign * gain`
5. Clamp to ±1200 counts.

**Preconditions (all must be true):**
- `settings.enabled` — recoil control is on.
- `settings.foreground` — Rob Run is foreground.
- `settings.local_ready` — local player has been found.
- `settings.primary_fire_held` — left mouse button is held (not spraying while released).
- `settings.aim_locked` is false (do not apply recoil compensation while actively aiming, to avoid double-correction).

**yaw_sign and pitch_sign:** These are `+1` or `-1` calibration values that account for the game's mouse Y-axis inversion and camera space convention. Set in the overlay's settings UI.

---

## 12. Overlay Rendering Loop (overlay.cpp)

### Startup

1. Find the game window (`RobRun.exe` by window class or title).
2. Create a fullscreen transparent D3D11 overlay window over the game.
3. Set `WDA_EXCLUDEFROMCAPTURE` on the overlay HWND — this prevents screen capture software (OBS, game recording) from capturing the overlay.
4. Start `snapshot_writer_run_inprocess()` in a background thread — this runs `snapshot_writer.c`'s main loop inside the overlay process.
5. Initialize ImGui with D3D11 backend.
6. Enter the main render loop.

### D3D11 overlay window

The overlay window is:
- Layered window (`WS_EX_LAYERED`) for per-pixel alpha.
- Transparent (`WS_EX_TRANSPARENT`) so mouse clicks pass through.
- Always-on-top (`WS_EX_TOPMOST`).
- Sized to the game window, repositioned each frame if the game moves.
- Uses DXGI composition surface (`IDCompositionTarget`) for smooth blending.

### Main render loop

```
while (running) {
    1. Poll Windows messages.
    2. If game window moved or resized, reposition/resize overlay.
    3. Update ImGui input state.
    4. ImGui::NewFrame().
    5. If menu key pressed, toggle menu visibility.
    6. If menu visible, draw ImGui menu (settings sliders, toggles, etc.).
    7. Read LiveGameState from shared memory (seqlock protocol).
    8. Build study2::Frame from actor/camera data.
    9. study2::Draw(draw_list, frame, settings, now_ms, &stats).
    10. UpdateAim / UpdateRecoil → SendInput mouse moves.
    11. ImGui::Render().
    12. D3D11 present (DXGI_PRESENT_DO_NOT_WAIT for minimal latency).
}
```

### Reading LiveGameState

The overlay reads actor state using the double-buffer seqlock:
```cpp
while (true) {
    int seq1 = g_live_state.actor_sequence;
    if (seq1 & 1) continue; // writer active
    int buf = g_live_state.actor_active_buffer;
    memcpy(&g_actor_state, &g_live_state.actor_buffers[buf], sizeof(ActorStateBuffer));
    int seq2 = g_live_state.actor_sequence;
    if (seq1 == seq2) break; // read is consistent
}
```

Camera is read from the camera seqlock in the same way.

### Building the study2::Frame

```cpp
study2::Frame frame{};
frame.camera = g_study2_camera;      // from camera snapshot
frame.actors = g_study2_actors;
frame.actor_count = actor_count;
frame.local_position = local_root;
frame.local_forward = camera_forward;
// ... etc.
```

Pose records are merged from `g_pose_records` (the overlay's local pose cache, populated from `LivePoseRecord` slots in shared memory).

### Sending mouse input

Aimbot and recoil output `move_x` and `move_y` pixel deltas. The overlay sends these using:
```cpp
INPUT input{};
input.type = INPUT_MOUSE;
input.mi.dwFlags = MOUSEEVENTF_MOVE;
input.mi.dx = move_x;
input.mi.dy = move_y;
SendInput(1, &input, sizeof(INPUT));
```

`SendInput` with `MOUSEEVENTF_MOVE` and without `MOUSEEVENTF_ABSOLUTE` sends a relative mouse movement, the same as physically moving the mouse. It is processed by the game's raw input or DirectInput handler exactly like real mouse movement.

### snapshot_writer_write_aim

```c
int snapshot_writer_write_aim(uint64_t rotation_model, float yaw, float pitch, int zero_look);
```

An alternative aim method that writes directly to the game's rotation model in memory (rather than sending mouse input). It writes the desired yaw and pitch angles directly to the game's player rotation object via the kernel driver. This bypasses mouse input entirely and cannot be detected by anti-cheat systems that monitor DirectInput/RawInput. Currently exposed but not the primary aim delivery method.

---

## 13. Known Limitations and Failure Modes

### ESP dies after multiple map changes (fixed in Stage20)

**Root cause:** Clearing `writer_camera_source_address` on map transition caused the camera worker to stop publishing. The snapshot aged past 1500 ms and ESP stopped rendering.
**Fix:** Do not clear `writer_camera_source_address` on map change. Only clear it on PID change.

### Player names show as `#number` (fixed in Stage20)

**Root cause:** `writer_slot_data_for_entity` was returning the entity's numeric ID instead of a name, because `writer_tutorial_values[]` scan was incomplete or the nickname path was wrong.
**Fix:** Use the exact reference path: `slot_data → Nickname → writer_dynamic_pointer → writer_read_managed_string`.

### Aimbot aims at wrong position (fixed in Stage20)

**Root cause:** The aimbot was computing `atan2(dx, dz)` on world-space delta vectors, which assumes yaw increases clockwise and Z is forward — assumptions that did not hold.
**Fix:** Use screen-space delta (target_screen - screen_center) with `fov_scale` normalization. This is convention-independent.

### Many players without skeleton (ongoing)

**Root cause (multiple possible):**
1. `pose_bounds` requires at least 4 joints visible on screen. For distant or partially-occluded players, fewer joints project onto the visible viewport.
2. `vehicle_pose_near_root` rejects players in vehicles with bad pose data.
3. The 400 ms freshness window may not be enough if the pose scan loop is slow.

**Mitigation:** `estimated_bounds` provides fallback boxes. `allow_stale` path extends to 750 ms.

### Camera grace window

If the writer stops publishing camera data for any reason (game freeze, driver error), the overlay will stop rendering after 1500 ms. There is no visual indicator of this; the overlay silently goes blank.

### GameAssembly SHA-256 mismatch

If the game updates, the dump hash no longer matches and the writer refuses to use hardcoded offsets. All `FieldInfo` lookups still work (they use the runtime reflection API), but any code that uses hardcoded offsets will break or be disabled.

### MacBook Air M3 compatibility

The kernel driver (`Kdrv4_FE3`) requires a Windows kernel, so this codebase does not run on macOS natively. For testing on a Mac, CrossOver/Whisky (Wine) or a Windows VM is required. The driver will not load in either environment without specific setup. Cheat Engine and DLL injection are also Windows-only techniques that don't apply directly on macOS. For native macOS work, `mach_vm_read` / `mach_vm_write` and Frida are the equivalent tools.

### IL2CPP version dependency

The field offsets within IL2CPP's own internal structures (e.g., `fields` at `klass+0x80`, `field_count` at `klass+0x11C`) are correct for IL2CPP v39. A game update that ships a different IL2CPP version would change these and break all `writer_field_offset_by_name` calls.

---

---

## 14. Known Bugs — Current Build

These are confirmed issues in the current Stage20 build. Each entry describes the symptom, the root cause (where known), reproduction steps, and the code area responsible.

---

### Bug 1 — ESP drawn position goes to the sky when inside a vehicle

**Symptom:** When the local player is a driver or passenger in a vehicle, the ESP boxes and skeleton lines for other entities are projected to wildly wrong screen positions — often extreme heights near the top of the screen or completely off-screen.

**Root cause (working hypothesis):**
When the player enters a vehicle, the game's `BattleCameraModel` position may change rapidly as the camera re-anchors to the vehicle. If `writer_camera_values()` reads the camera position mid-transition, the camera basis vectors may be valid but the position is temporarily in a wrong place (e.g., the previous on-foot camera position, or an interpolated value). The world-to-clip matrix is then built with a wrong position, causing all world-to-screen projections to be wrong.

A secondary cause: `vehicle_pose_near_root()` may reject the entity's skeleton pose (joints farther than 4.5 m from vehicle root), so the ESP falls back to the vehicle root marker. The vehicle root is then projected with the wrong camera matrix, landing at a wrong screen position.

**Reproduction:**
1. Start the overlay with the game running.
2. Have the local player enter any vehicle (car or helicopter).
3. Observe: other players' ESP boxes immediately jump to incorrect positions.
4. The issue may resolve after a few seconds when the camera settles.

**Code area:**
- `snapshot_writer.c` → `writer_camera_values()`: verify that position reads are stable during the vehicle camera re-anchor.
- `snapshot_writer.c` → `writer_camera_source_address`: check whether the camera source address needs to be re-validated after a vehicle entry event.
- `study2_esp.cpp` → `vehicle_pose_near_root()`: the 4.5 m radius check may be too strict for some vehicles, causing valid poses to be rejected and forcing the fallback to vehicle root with the bad matrix.
- `study2_esp.cpp` → `pose_bounds()`: if fewer than 4 joints project because the pose was rejected, `estimated_bounds()` is used with the same wrong matrix.

**Investigation checklist:**
- Log `camera.position` before and after the local player enters a vehicle. Does it jump to a wrong value?
- Log `vehicle_pose_near_root()` rejection count per frame during vehicle entry.
- Check if the bug persists on a stationary vehicle (parked car). If not, the issue is with the moving camera, not the pose.

---

### Bug 2 — ESP dies completely after more than one map change

**Symptom:** After the second (or later) map switch, the entire ESP stops rendering. No boxes, no skeletons, no names. The overlay window is still visible but draws nothing.

**Root cause:**
`study2_esp.cpp` → `Draw()` has an early-return guard:
```cpp
if (now_ms - frame.camera.sampled_ms >= kCameraGraceMs) return;
```
Where `kCameraGraceMs = 1500 ms`. If the camera snapshot's `sampled_ms` is not updated within 1500 ms of a map change, `Draw()` early-returns and nothing is drawn.

This happens because:
1. On the first map change, `writer_camera_address = 0` is set (the old model is gone).
2. The camera worker stops publishing new snapshots (source address is stale / reads fail).
3. The last published snapshot ages past 1500 ms.
4. `writer_fov_retry_thread` wakes up, re-scans for the new camera. This scan involves the 10-sample stability gate (10 × 16 ms = 160 ms minimum). If the FOV chain takes longer — e.g., CinemachineBrain re-initialization takes several seconds on some maps — the snapshot stays stale past 1500 ms.
5. After the second map change, the retry thread's backoff timer (5–60 seconds) compounds the delay.

The fix applied in this session (not clearing `writer_camera_source_address` on map change) should prevent this. If the bug still occurs after the fix, the remaining cause is the FOV retry backoff being too long.

**Reproduction:**
1. Launch game and overlay. Confirm ESP works.
2. Switch map once. Confirm ESP resumes.
3. Switch map a second time. Observe: ESP stops rendering and does not resume.

**Code area:**
- `snapshot_writer.c` → map transition handler (around line 7264): confirm `writer_camera_source_address` is NOT cleared on map change (only on PID change).
- `snapshot_writer.c` → `writer_fov_retry_thread`: the FOV retry backoff schedule. Reduce or disable backoff after map changes to ensure faster camera re-acquisition.
- `snapshot_writer.c` → camera worker thread: the `study2_projection_sanity` check (if present) may be rejecting the new matrix — log whether the worker is publishing or stalling after the second map change.
- `live_state.h` → `Study2CameraSnapshot.sampled_ms`: check whether the timestamp is being updated at all after the second map change.

**Investigation checklist:**
- Add a log line in the camera worker: "published new snapshot at time X". Does it appear after the second map change?
- Check `writer_fov_source` after the second map change. Is it still `WRITER_FOV_NONE`?
- Check `writer_read_fail_streak` after the second map change. If it is high, the driver reads are failing (maybe the game restarted and PID was not updated).

---

### Bug 3 — Aimbot aims at random places, never at the selected bone

**Symptom:** With the aimbot enabled and activation key held, the mouse moves but not toward the target. The cursor drifts in a random or constant direction, or overshoots and flies past the target.

**Root cause:**
The original aimbot in `overlay.cpp` computed the yaw/pitch correction using world-space delta vectors:
```cpp
// OLD (incorrect):
const float delta_yaw   = atan2f(dx, dz) * (180.0f / kPi);
const float delta_pitch = atan2f(dy, fwd_len) * (180.0f / kPi);
```
This assumed the game's yaw is measured from the Z axis in the XZ plane, clockwise. Rob Run may use a different convention (e.g., Y-up, Z-forward, left-handed) or the camera's forward vector may already include roll, making a simple `atan2(x,z)` incorrect.

**Current fix (applied this session, not yet confirmed working):**
The formula was replaced with a camera-space delta approach in `overlay.cpp`:
```cpp
const float right_comp = dx*camera.right.x + dy*camera.right.y + dz*camera.right.z;
const float up_comp    = dx*camera.up.x    + dy*camera.up.y    + dz*camera.up.z;
const float fwd_comp   = dx*camera.forward.x + dy*camera.forward.y + dz*camera.forward.z;
const float delta_yaw   = atan2f(right_comp, fwd_comp) * (180.0f / kPi);
const float delta_pitch = atan2f(up_comp,    fwd_comp) * (180.0f / kPi);
```
This projects the world-space delta onto the camera's right/up/forward basis and measures the angular offset in camera space. This approach is convention-independent. However, the target-to-screen pipeline in `study2_aim.cpp` already uses `Project()` to get the target's screen position and computes a pixel delta from screen center — this pixel delta path (`result.move_x`, `result.move_y`) does NOT use the `atan2` formula. The `atan2` path is in `overlay.cpp`'s aim delivery block, which may apply an additional rotation after `UpdateAim()`. Whether the fix resolves the issue depends on which path is actually used to deliver mouse input.

**Reproduction:**
1. Enable aimbot. Set joint to 4 (head).
2. Walk near another player.
3. Hold activation key.
4. Observe: cursor should move toward the target's head. If it moves in a fixed direction regardless of target position, the formula is wrong.

**Code area:**
- `overlay.cpp` → aimbot aim delivery block (around line 3160–3200): contains the `atan2` formula that was replaced.
- `study2_aim.cpp` → `UpdateAim()`: returns `result.move_x` and `result.move_y` as screen-space pixel deltas. This is the correct path.
- Verify which path `overlay.cpp` actually uses to call `SendInput`. If it uses `result.move_x / result.move_y` from `UpdateAim()` directly, the aimbot was already correct and the `atan2` block is dead code.

**Investigation checklist:**
- Add a debug label to the overlay showing `result.move_x, result.move_y` from `UpdateAim()`. Are these values pointing toward the target's screen position?
- If yes: the issue is in `overlay.cpp`'s call to `SendInput`, not `UpdateAim()`.
- If no: the issue is in `study2_aim.cpp` → `Project()` or the `selected_screen` selection logic.
- Temporarily draw a cross at `selected_screen` position (from `AimResult.target_world` projected via `Project()`). Does the cross land on the target?

---

### Bug 4 — Item ESP does not work

**Symptom:** The in-game loot/item markers (weapons on the ground, ammo crates, loot boxes) do not appear as ESP markers in the overlay, even though the item ESP feature is listed in the settings.

**Root cause (suspected):**
The item/loot scan is handled by `writer_refresh_study2_world_markers()` (or equivalent) in `snapshot_writer.c`. This function scans for loot entities in the game world (using IL2CPP class scanning for `LootItem`, `DropItem`, or similar class names). Possible failure points:
1. The loot class name or field names have changed in the current game build (the dump may be for an older version).
2. The scan finds the class but reads zero instances (the entity list for loot items is in a separate scene list that the writer does not scan).
3. The marker array in `LiveGameState` is populated but the overlay's `Frame.marker_count` is set to 0 (gating condition not met).
4. The loot scan feature is disabled behind a compile-time flag (`#ifdef WRITER_ITEM_SCAN`).

**Reproduction:**
1. Drop a weapon on the ground in-game.
2. Enable item ESP in the overlay menu.
3. Look at the dropped weapon's position.
4. Observe: no marker appears.

**Code area:**
- `snapshot_writer.c` → `writer_refresh_study2_world_markers()`: check whether it is finding any loot entities. Add a log line for the count found.
- `live_state.h` → `LiveGameState.markers` / `marker_count`: check whether this field exists and is being written.
- `overlay.cpp` → `Frame` construction: check whether `frame.marker_count` is populated from `g_live_state.marker_count`.
- `study2_esp.cpp` → `Draw()` → marker loop: starts at `frame.markers`. Verify the loop runs with `marker_count > 0`.

**Investigation checklist:**
- Log `writer_refresh_study2_world_markers` result count after each call.
- If count is always 0: loot class scan is not finding anything → check class name in the metadata dump.
- If count > 0 but markers don't appear: the pipeline from writer to overlay is broken.
- Check whether item ESP worked in the reference build (`city_fov_rebind_candidate.exe`). If the reference did not have item ESP, the feature may not have been implemented in Stage20.

---

### Bug 5 — Name ESP shows `#<entity_id>` instead of real player names

**Symptom:** Instead of showing the player's in-game nickname (e.g., "xX_Player_Xx"), the name label shows `#1234567` where the number is the entity's internal numeric ID.

**Root cause:**
`writer_entity_nickname()` in `snapshot_writer.c` is returning 0 (failure) for most entities, so `nickname[]` in the actor buffer stays empty. The overlay then falls back to `snprintf(fallback, "#%lld", entity_id)`.

The nickname function path:
```
writer_slot_data_for_entity(entity, entity_klass, &data)
    → data → Nickname FieldInfo → nickname_model
    → writer_dynamic_pointer(nickname_model, &managed_string)
    → writer_read_managed_string(managed_string, out, out_cap)
```

Failure modes at each step:
1. **`writer_slot_data_for_entity` fails:** The `writer_tutorial_values[]` scan has not yet populated the entity-ID lookup table, so the entity cannot be found in `BattleModel._slotByEntityId`. This is a timing issue — if the nickname is read before `writer_tutorial_values_scan` runs, it will always fail.
2. **Nickname FieldInfo not found:** The field is named differently in this build (e.g., `NickName` vs `Nickname`, or it is on a parent class rather than `SlotData` directly).
3. **`writer_dynamic_pointer` fails:** The `Nickname` field in `SlotData` may be a 2-level reactive wrapper, but `writer_dynamic_pointer` only unwraps one level. The managed string pointer ends up being the wrapper object itself, not the string.
4. **`writer_read_managed_string` fails:** The resulting pointer is not a valid `Il2CppString` (length is 0 or > 128, or the pointer is not canonical).

Two fix paths were attempted this session:
- **(a) Reference path:** `writer_slot_data_for_entity → Nickname` — this matches the reference build exactly. Currently active.
- **(b) CommonData path:** `writer_authoritative_model_for_entity → Data → CommonData → Nickname` — tried and abandoned; `CommonData` may not have a `Nickname` field.

**Reproduction:**
1. Launch game with other players present.
2. Enable name ESP.
3. Observe: all name labels show `#XXXXXXX` format.

**Code area:**
- `snapshot_writer.c` → `writer_entity_nickname()` (around line 6324).
- `snapshot_writer.c` → `writer_tutorial_values_scan()`: verify it is running and populating the table before `writer_entity_nickname()` is called.
- `snapshot_writer.c` → `writer_slot_data_for_entity()`: add logging to identify which step fails (slot lookup, FieldInfo, dynamic pointer, string read).
- `snapshot_writer.c` → `writer_dynamic_pointer()`: check if two levels of unwrapping are needed.

**Investigation checklist:**
- Add temporary logging: after `writer_tutorial_values_scan`, print the count of entries found. Is it > 0?
- For one test entity, manually step through each hop and log the intermediate address. Which step returns 0?
- Check if `writer_entity_public_id()` works (it also uses `writer_slot_data_for_entity`). If public IDs display correctly, the slot lookup works and the issue is specific to the Nickname field path.
- Use `walk_fields(SlotData_klass)` in a debug build to print all fields of `SlotData`. Confirm the exact field name and type of the Nickname field.
- Try calling `writer_dynamic_value_depth(nickname_model, 2, &managed_string)` instead of `writer_dynamic_pointer` to handle a possible 2-level reactive wrapper.

---


## 15. Current Runtime Evidence: Camera, FOV, and Entity Refresh

**Evidence date:** 2026-12-02. This addendum records the supplied game capture and a stable 50-line snapshot of `RobRunOverlay.log`, captured at 2026-12-02 22:49:17 local time. Earlier log records in this report are historical and show that camera resolution can change between samples.

### Current finding

At the captured log sample, the camera address is `0x221C2475EE0` and G1 is `PASS`. FOV remains `0.000`, `proj_ok=n`, screen projections are rejected, and boxes drawn are zero. The actor frame is `54010.227` ms old with `15` entities. The captured sample passes the camera gate but fails the FOV/projection path. A checked sample at 22:47:27 had `camera=0x0` and G1 failing; by this 22:49:17 sample the camera was nonzero and G1 passed again. Camera acquisition/publication is therefore intermittent. The exact condition causing the change is not identified by these logs.

The screenshot reads `entities 14 | boxes 0/0 | camera waiting | FOV 0` and shows the game toast `Camera nao calibrada`. Its capture time is unknown, so it cannot be synchronized precisely with the log snapshot.

### Screenshot evidence

The screenshots referenced by the original working notes were not included in
this repository, so the visual claims cannot be independently checked from this
checkout.

### Latest log snapshot

The original log was `%LOCALAPPDATA%\BrasaCheats\RobRunOverlay.log`. Its
50-line tail was captured at **2026-12-02 22:49:17 local time** from
**103289381 bytes**, but the raw log and tail attachment were not included in
this repository. The following lines were transcribed into the report:

```text
[READY] chain=y degraded=n camera=0x221C2475EE0 proj_ok=n entities=15 gate=n
G1=PASS camera=0x221C2475EE0 klass=0x21E624C0B50 pos=(-2.3372,33.3209,32.9962) norms=(1.0000,1.0000,1.0000) dots=(0.0000,0.0000,0.0000); G2=FAIL fov=0.000 source=0; G3=FAIL local-screen=(-1.0,-1.0) bounds=(576.0..1344.0,324.0..756.0); G4=FAIL ahead=(-1.0,-1.0); G5=PASS boxes_drawn=0; G6=FAIL near/far=0.00/0.00; G7=FAIL fps=40.00 entities=15 age=54010.227ms screen=1920x1080
[CAPTURE] overlay_attached=yes render_path=window_swapchain pid=15780 age_ms=54010.227 camera_entity_delta_ms=-1.000 fps=40.00 overlay_present_interval_ms=16 discarded_frames=934435 entities=15
[CAM:MOTION] ActorStateTable tick_us=34961221113 cam_extrap=0 draw_dt_ms=0.000 applied=0 pos=(-2.34,33.32,33.00) vel=(0.00,0.00,0.00) angvel=(0.000,0.000,0.000).
```

In this latest G1 line, the camera and class pointers are nonzero and the basis passes G1. The `norms` and `dots` fields describe basis validation; they are not a camera-to-player `dotfwd` measurement. A nearby earlier sample had both pointers at zero. The screenshot count is 14, while this captured log sample reports 15; a previously checked sample reported 14. Because the screenshot time is unknown and the actor frame is over 54 seconds old, these values do not establish real-time entity refresh.

The log's `[CAPTURE]` line shows the overlay presentation path remains active at about 16 ms intervals. `G2` fails because FOV is zero; `G3` and `G4` return the rejected coordinate `(-1,-1)`; `G5` says `boxes_drawn=0`; and `G7` fails on the actor-state age. `G5=PASS` does not mean boxes appeared. Nearby diagnostics report S1–S5 pass, S6–S8 fail, `heads=0/0`, and projected sample points rejected.

The `CAM:MOTION` line repeats the same actor tick in the captured tail with `draw_dt_ms=0` and `applied=0`. Other checked log samples showed entity counts of 19 and 12 before this latest count of 14. The values have changed across log samples, but the age and absent synchronized screenshot/join-leave test prevent treating them as a current player count.

The separate reader log is `recon\live_verified_reader.log`; it was about 1.27 GB at its last size check. It is not copied into this handoff. The concise latest overlay-log tail is attached instead.

### Status of the four candidate causes

| Candidate cause | Evidence | Assessment |
|---|---|---|
| Stale hardcoded IL2CPP TypeInfo selects the wrong BattleModel | The supplied game identity matches (`GameAssembly` timestamp `0x6B104BA5`, image size `0x905F000`, metadata v39). The newest supplied TypeInfo RVAs differ from older embedded values. A prior runtime sample resolved a class named `BattleModel` with plausible `+0x90` and nonzero `+0x358`. | Still a risk for code paths using old TypeInfo values. It is not enough to explain every sample: the camera pointer has previously been nonzero and passed G1. |
| Wrong BattleModel object or null `BattleModel+0x358` | Prior diagnostics found plausible `BattleEntitiesModel` and `BattleCameraModel` pointers. The captured 22:49:17 sample has a nonzero camera and G1 pass; an intervening 22:47:27 sample had `camera=0x0` and G1 fail. | Camera resolution is intermittent in current evidence. The nonzero sample disproves a permanently wrong object/null field, but the intervening zero must be traced through resolve and publish. Do not reject the BattleCameraModel merely because it is far from the player; supplied offset research says the gameplay camera can differ substantially, and an earlier sample showed about 108 units of separation. |
| Native Cinemachine path does not provide valid FOV/view data | Earlier active-brain diagnostics found a non-null output Camera but FOV `0` at `+0x170` and an invalid view matrix at `+0xF0`. The latest sample again reports `fov=0.000 source=0`. | Confirmed blocker for projection and boxes. A fresh active-brain inventory is not present in the latest tail. |
| Actor/entity state does not refresh in real time | The user reports the HUD count stays at 14 during player joins/leaves. The screenshot shows 14 and this captured log sample shows 15; a prior log sample showed 14. Their times are not aligned. The latest actor age is `54010.227` ms and its tick repeats. | Staleness of the consumed actor state is confirmed. Whether the HUD count represents candidates, published actors, or a filtered subset remains unresolved. |

### Function map for the current failure path

The earlier sections of this report explain the broader codebase. These functions connect the current camera, FOV, entity, and box symptoms.

| Function and source location | Responsibility | Current evidence |
|---|---|---|
| `writer_refresh_runtime_context` — `snapshot_writer.c:8346` | Reacquires scene objects and runtime context after scene changes. | `chain=y` indicates the scene chain is available; it does not guarantee camera or FOV publication. |
| `writer_resolve_camera` — `snapshot_writer.c:1917` | Selects and validates the `BattleCameraModel`. | Camera address has passed from nonzero/G1 pass to zero/G1 fail across samples. |
| `writer_camera_values` — `snapshot_writer.c:1714` | Reads camera position and forward/right/up basis and validates it. | The latest sample has a nonzero camera pointer and passes basis validation; `dotfwd` is absent. The pointer was zero in an intervening sample. |
| `writer_read_brain_fov` — `snapshot_writer.c:2010`; `writer_scan_active_brain_list` — `:2777`; `writer_fov_retry_thread` — `:10370` | Finds active Cinemachine brains, reads FOV candidates, and retries. | FOV remains zero and source remains zero. |
| `writer_study2_camera_matrix` — `snapshot_writer.c:9076`; `writer_study2_projection_matrix` — `:9114`; `writer_camera_snapshot_worker` — `:9580` | Builds and publishes the independent camera/projection snapshot. | `proj_ok=n`; no usable projection reaches the overlay. |
| `writer_read_entity_movement` — `snapshot_writer.c:3037`; `writer_refresh_dictionary_entities` — `:3314` | Reads replicated entity positions and refreshes entity candidates. | The log count is 14 in this sample, but actor age shows the count is not from a fresh actor frame. |
| `writer_read_local_head_position` — `snapshot_writer.c:3057`; `writer_refresh_entity_bones_verified` — `:5301`; `writer_publish_pose_table` — `:8839` | Supplies a local projection reference and refreshes entity poses/head positions. | Nearby diagnostics say `heads=0/0`; projected sample points are rejected. |
| `writer_publish_frame` — `snapshot_writer.c:9893`; `run_live_state_reader` — `:10436` | Publishes actor data and coordinates reader threads. | Repeated tick and age over 60 seconds indicate stale actor publication/consumption. |
| `read_camera_state` — `overlay.cpp:1604`; `prepare_draw_camera` — `:1235`; `project` — `:1786`; `evaluate_gates` — `:2524` | Reads camera snapshot, prepares draw matrices, projects world points, and reports G1–G7. | Overlay presents frames, but camera/FOV/projection gates prevent boxes. |

### What a specialist should verify next

1. Capture screenshot and log in one timestamped sample. Record dictionary size, valid entity models, published actor count, HUD count, camera address, FOV, actor tick, and age together. This will identify which count the HUD displays.
2. Trace why the actor tick stops advancing while the overlay continues presenting frames. Inspect `writer_publish_frame`, buffer selection/readers, seqlock changes, and the timestamp used for `age_ms`.
3. Trace `BattleModel+0x358` through `writer_resolve_camera` and `writer_camera_snapshot_worker` to `read_camera_state`. Log each reason for rejecting or zeroing the camera pointer.
4. Enumerate current active Cinemachine brains and identify the gameplay output Camera. Validate `Camera+0x170` FOV and `+0xF0` matrix directly. A non-null Camera object alone is insufficient.
5. Once the camera, FOV, and actor freshness are valid, verify local-head and entity-head projections before judging the entity enumerator by the box count.

### Acceptance status

This captured sample passes G1 and fails G2, G3, G4, G6, and G7. G5 reports `boxes_drawn=0`. FOV is zero, the camera address is nonzero, projection is invalid, actor age is `54010.227` ms, and screenshot/log counts are not synchronized. The three-map-transition loop and live FOV aim-change check are not present in this evidence. Earlier runtime evidence reported `[WRITES] n=0`; this captured tail has no fresh writes-counter line, so it does not independently re-verify that counter.

*End of technical report.*
