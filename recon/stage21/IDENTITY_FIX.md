# ESP identity and party fix — December 3, 2026

Target: ROB RUN, Unity IL2CPP, Windows x64, C collector / C++ overlay.

## Findings

- `BattleCharacterEntityModel+0x28` is `ServerModel`, not `PublicId`.
  Only `PlayerEntityModel` stores a public ID directly at that offset.
- The remote public-ID path required `writer_dump_typeinfo_valid`, even
  though the runtime slot chain could be validated independently.
- `BattleCharacterSlotModel.Nickname` is at `+0x20` in the December 2 dump.
  The old primary path could permanently cache a fallback of `+0x1C0`.
- The ESP renderer required every actor's party data to be ready before
  hiding even an individually confirmed teammate.
- The December 3 log showed three actors, zero resolved names, and two
  actors with unknown party data.

## Changes

Names resolve through the entity-ID slot dictionary for local and remote
actors. Remote public IDs come from slot data; the public-ID nickname
fallback now uses this same typed resolver. Runtime field offsets take
precedence, with dump offsets accepted only after checking the object class.
Dictionary reads are bounded by both count and capacity.

The renderer uses individually validated teammate flags. Failed party reads
publish no teammate flag and emit throttled `[PARTY:FAIL]` diagnostics.

## Build and checks

From the repository root:

```bat
python tools\test_identity_reader.py
recon\stage21\build.bat recon\stage21\BrasaCheats_RobRun_Stage21_identity_fix.exe
```

The isolated test compiles the actual reader functions against synthetic
memory. It covers remote names without legacy TypeInfo, 64-bit IDs, runtime
offset precedence, wrong slot classes, invalid dictionary bounds, party
allies/enemies, removed members, missing local membership, and solo state.

The loader package embeds the new overlay as resource 104. For the standard
full driver/overlay/loader rebuild, run `build_loader.bat` from the root.

## Runtime verification

Exit the existing overlay and launch `loader\BrasaCheats_Loader.exe`.
Check a known teammate and a non-teammate with teammate hiding enabled.
Confirm names resolve, then repeat after leaving/rejoining the party and
changing maps. Inspect `recon\live_verified_reader.log` for `[NAME:SRC]`,
`[PARTY:FAIL]`, and metadata name/party counts.

Compilation and isolated tests passed. Live in-game behavior has not been
verified by this change.
