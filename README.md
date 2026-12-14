# BrasaCheats — ROB RUN (Stage 21)

Private source and build repository for the Stage 21 external overlay and its Windows loader. It includes Stage 21 source, the snapshot writer/reader, UI dependencies, driver sources/shared protocol, signed driver artifacts/public certificates, existing package artifacts, and a documented build recipe.

> **Version gate:** the current reader fingerprints a specific `GameAssembly.dll`/metadata dump. A game update must fail closed until the exact new binaries are dumped, fingerprinted, and revalidated. These constants are not universal offsets.

## Start here

1. [Build and dependencies](docs/BUILD_AND_DEPENDENCIES.md)
2. [Function map](docs/FUNCTION_MAP.md)
3. [Offsets, metadata, and dump update workflow](docs/OFFSETS_AND_DUMPS.md)
4. [Driver/signing inventory](docs/DRIVER_AND_SIGNING.md)
5. Existing [loader guide](loader/README.md), [driver parity notes](docs/robrun-loader-driver-parity.md), and Stage 21 evidence in `recon/stage21/lib/*.md`.

## Layout

- `overlay-source/`: current Stage 21 overlay C/C++ source and standalone build script. Dear ImGui is shared from `recon/third_party/imgui/`.
- `recon/stage21/overlay.cpp`: earlier Stage 21 overlay implementation and historical sources.
- `recon/stage21/lib/`: shared Stage 21 modules: live reader, snapshot publisher, ESP, aim/input, recoil, resources, and historical evidence.
- `rtcio/`: RtcIo kernel-driver source, ABI, build script, and probe source.
- `recon/third_party/imgui/`: vendored Dear ImGui and upstream license.
- `loader/`: RobRun launcher source/resources. Resource 104 is the Stage 21 executable; resource 110 is the signed RtcIo build-4089 driver; 120–122 are public certificate-chain files.
- `drivers/kdrv4-mouclass/` and `driver/`: current MouClass driver source plus related base-driver source/project.
- `shared/`: driver/user-mode packet definitions and build identity.
- `tools/loader/` and `Assinatura Drivers/`: signed `.sys` artifacts and public certificate files. No exportable signing keys or passwords are committed.
- `artifacts/`: packaged binaries, including a version-marked `BrasaCheats_Loader_v<version>.exe` for site uploads; build from source for fresh local outputs.

## Runtime architecture

The loader checks prerequisites, installs/verifies the bundled signed `nvvhci.sys` as a demand-start service, and probes the RtcIo ABI first, requiring build 4089 before launching the overlay (with a legacy Kdrv4Mc probe fallback). Stage 21 publishes reader state to an in-process shared structure; the overlay takes coherent snapshots and draws ESP/UI. Aim movement uses the RtcIo MouClass path only: the game reads look from raw input, so `SendInput` cannot reach it and is no longer used. A stalled MouClass queue recovers itself — the driver drops its cached class-device pair after 150 ms of an unconsumed write, and the overlay forces a reselect when a locked target's error stops shrinking.

The reader resolves runtime class/field layouts from the matching IL2CPP runtime and metadata, and validates game/module fingerprints plus selected live object chains. Compiling is not proof that every feature works on the live game build. See the logs and state flags described in the docs.

## Build

On Windows x64 with Visual Studio 2022 C++ tools and Windows SDK, from repo root:

```bat
build_loader.bat
```

This builds `overlay-source/`, embeds it and the checked signed driver/certificates into the loader, and writes local output copies under `loader/`, `recon/stage21/`, and `artifacts/`. Set `RR_OVERLAY_SOURCE` to override the in-repository source path. Build logs go to `build_logs/`.

Build only the Stage 21 overlay with `recon\stage21\build.bat`. A WDK is needed only to rebuild the kernel driver. The package build uses the existing signed `tools/loader/nvvhci.sys`; it does not sign it.

## Dump/update boundary

Game-specific dump files are not redistributed. To update offsets, obtain matching local `GameAssembly.dll` and `global-metadata.dat` from the same game build, then regenerate and validate the dump. Record hashes and source metadata, update explicit identity gates, and validate runtime `FieldInfo`/object chains. Do not change only the expected hash to silence a failure. See [OFFSETS_AND_DUMPS.md](docs/OFFSETS_AND_DUMPS.md).

## Privacy and signing

This private repository is not a vault. Public certificates and signed driver images are included; `.pfx` private keys, `KEY.txt`, tokens, and signing tools are excluded. The existing signed driver is enough to rebuild the user-mode package. See [DRIVER_AND_SIGNING.md](docs/DRIVER_AND_SIGNING.md).
