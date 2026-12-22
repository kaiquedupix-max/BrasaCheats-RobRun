# ROB RUN offsets, metadata, SDK/dump update workflow

## Current version gate

The active implementation is Stage 21's `snapshot_writer.c` plus the included `live_verified_reader_stage20.c`; the latter's filename is historical.

The writer records `WRITER_OFFSETS_VERSION="20261222"`, GameAssembly SHA-256 `ba1f6c3e1ce673a6339699d5db6721707b1417937dc07992e5f889a75f784e22`, PE timestamp `0x6B2A7FCF`, and `SizeOfImage=0x81F7000`. The metadata hash `b5959723f2f09bd2200253ab4ff5d95482997f37e06a33ee7c35d49175fcdb70` is advisory in the current source: a mismatch logs a warning but does not revoke the GameAssembly gate. UnityPlayer identity is logged but is not the current offset gate. Dump notes identify a local dump from the installed build using Il2CppDumper (net8.0), captured `2026-12-22 17:41`; the 2026-12-22 dump diff changed only network/config fields (ConnectUpdater, NetworkConfig, GameConfigJsonContext, GameConfig, new UDP challenge classes), so all overlay offsets and the UnityPlayer GOM RVA stayed unchanged.

The metadata loader requires magic `0xFAB11BAF`, version `0x27`, and minimum size `META_SIZE=0x1CC7818`. These are build/version constraints, not generic IL2CPP constants.

## Offset families and provenance

| Family | Source/derivation | Status |
|---|---|---|
| Metadata string pool | `STRING_OFFSET`/`STRING_SIZE` in `live_verified_reader_stage20.c`; used to map runtime name pointers/indices to names. | Active, version-sensitive; validate against new metadata tables. |
| Runtime `Il2CppClass`/`FieldInfo` | `klass+0x80` to field array; `0x20`-byte entries; field offset at entry `+0x18`, name/type pointers at `+0/+0x08`. | Active runtime-layout assumptions; validate against exact dump/runtime version. |
| Managed field offsets | `field_offset_by_name`, `writer_field_info_by_name` resolve semantic field name/type. Position, camera basis/FOV and many links are resolved this way. | Preferred over fixed constants, but still gated by class/value checks. |
| Model/object links | `snapshot_writer.c` contains build-specific links such as `BattleModel +0x90`, `BattleEntitiesModel +0x50/+0xD0`, camera `+0x358`, and other chain fields. | Each is followed and checked against runtime class names/counts; never update from a pointer-only hit. |
| TypeInfo/function RVAs | `writer_validate_current_dump_typeinfo` and `writer_accepted_signatures` hold dump-derived RVAs and class/function names/bytes. | Exact-build only; rederive from a matching module and preserve evidence. |
| UnityPlayer GameObjectManager | Direct candidate RVA, with bounded masked-signature fallback resolving a RIP-relative global and checking container shape. | Build-specific. The old global noted in source is obsolete/unverified. |
| Skeleton hierarchy | `writer2_*` code inspects live hierarchy/references and caches validated mappings; semantic joint labels are separate from indexes. | Recheck after game skeleton/animation changes. |

### Historical constants are not all active

`TYPEDEF_OFFSET`, `TYPEDEF_STRIDE`, and `TYPEDEF_COUNT` are explicitly marked historical; TypeDef-table resolution is disabled. Do not use them for current type indexing. `META_SIZE` is active as a minimum-size check, and `STRING_OFFSET`/`STRING_SIZE` are actively used: revalidate them for a new metadata file.

Logs print the fresh dump-derived TypeInfo RVAs and accepted function signatures used for this build. The enforced source is the runtime-checked `writer_validate_current_dump_typeinfo`, `writer_validate_accepted_signatures`, and live class/field chain; follow those gates rather than advisory warnings.

## Generate a matching dump

These inputs are local and are not included in this repository:

1. Obtain `GameAssembly.dll` and `global-metadata.dat` from the **same** installed ROB RUN build. Do not mix patch dates, regions, architectures, or Unity builds.
2. Record game version/install path, file size, SHA-256, PE machine/timestamp/`SizeOfImage`, and metadata magic/version. Keep untouched evidence copies.
3. Run a compatible local IL2CPP dumper (such as a matching Il2CppDumper or Cpp2IL version) to produce class/field/method metadata. Tool support depends on the exact Unity and metadata version; the repo needs no dumper executable to build.
4. Compare output with runtime class/FieldInfo observations. For each used member, record namespace, class, field name/type, static-vs-instance, offset, source dump, and live class/value checks. Resolve native code RVAs against the matching `GameAssembly.dll`.
5. For every native function RVA, identify the method using the dump/symbols, inspect bytes in that exact binary, and record RVA, bytes/pattern, file hash, and a disassembly excerpt. A raw byte search is a candidate, not provenance.
6. For an object chain, document each hop as `(owner class, field name, field type, runtime offset, observed next-class name, range/shape check)`.
7. Update the expected GameAssembly SHA, PE timestamp/size, metadata identity, offsets version, TypeInfo entries, and signatures together. Rebuild and preserve fingerprint/gate logs.
8. Require runtime `OFFSETS`/`OFF:VALID` checks to pass on that exact build. If they fail, leave the state stale; do not bypass by changing only the expected hash.

Key functions: `writer_runtime_module_fingerprint`, `writer_validate_accepted_signatures`, `writer_validate_current_dump_typeinfo`, `writer_resolve_game_object_manager`, and `writer_validate_live_offset_chain` in `snapshot_writer.c`; metadata/class/FieldInfo checks are in `live_verified_reader_stage20.c`.

## Metadata behavior

`verify_metadata_file` searches beside the executable and under the usual Unity `<game>_Data/il2cpp_data/Metadata` path, validates magic/version/size, loads the file, and records its path. `discover_metadata_base` enumerates committed regions and requires an exact `0x200`-byte prefix match before accepting a runtime metadata base. Class candidates use exact names/namespaces and FieldInfo/name-coverage gates.

This is not a generic parser. A metadata-version change can affect header/table ranges, string pool, `Il2CppClass`, `FieldInfo`, and code registration. Re-derive those assumptions rather than relaxing version checks.

## Evidence to keep per update

Record date, game/region/Unity version, architecture; GameAssembly and metadata hashes/sizes/headers; dump tool/version/command/output hashes; each changed RVA/offset with semantic name/source/old/new value; runtime class/FieldInfo and object-hop validation logs; camera/FOV/actor/pose gates; compiler version, build result, and commit. Do not commit game binaries, account data, raw memory dumps, signing secrets, or tokens. Retain only derived material you are allowed to keep.