# BrasaCheats — ROB RUN (Stage 21)

Private source and build repository for the Stage 21 external overlay and its Windows loader. It includes Stage 21 source, the snapshot writer/reader, UI dependencies, driver sources/shared protocol, historical signed artifacts/public certificates, existing package artifacts, and a documented build recipe.

> **Runtime status — do not launch or install this handoff.** The source package
> is RTCIO build 4096 / ABI 3 and embeds the unsigned candidate at
> `tools/loader/nvvhci.sys`; its loader is also unsigned. The prior signed
> build-4090 loader and matching signed SYS are preserved under `..\backup\`;
> that historical pair is not compatible with the current identity gate. The
> previous loader is itself unsigned. Earlier signed images have
> documented unload/crash findings. Offline builds/tests and resource hashes
> are not runtime validation. See the [AI project guide](docs/AI_PROJECT_GUIDE.md)
> before making changes.
>
> **Shutdown fix (v1.0.108, offline-only):** closing the game or loader now
> finalizes only the overlay and its device handle. The loader never calls
> `SERVICE_CONTROL_STOP` because signed build 4090's unload path bugchecks
> `0xE1` in `nt!IopLoadUnloadDriver`; the demand-start service stays loaded
> until reboot. The old reboot-prompt states were removed. This package has
> compiled and passed offline tests only and was not launched.
>
> **Current source handoff (2026-12-17):** `build\unsigned\rtcio.sys` and
> `tools/loader/nvvhci.sys` are the same unsigned build-4096 / ABI-v3 image.
> The offline loader/package build passed and embeds those bytes, but neither
> binary is deployable. Signing remains blocked pending an authorized current
> code-signing key and an approved RFC 3161 TSA.

> **Version gate:** the current reader fingerprints a specific `GameAssembly.dll`/metadata dump. A game update must fail closed until the exact new binaries are dumped, fingerprinted, and revalidated. These constants are not universal offsets.

## Start here

1. [AI project guide and source-of-truth map](docs/AI_PROJECT_GUIDE.md)
2. [Build and dependencies](docs/BUILD_AND_DEPENDENCIES.md)
3. [Function map](docs/FUNCTION_MAP.md) — primarily the alternate `recon/stage21` implementation; see the AI project guide for the root package build.
4. [Offsets, metadata, and dump update workflow](docs/OFFSETS_AND_DUMPS.md)
5. [Driver/signing inventory](docs/DRIVER_AND_SIGNING.md)
6. Existing [loader guide](loader/README.md), [driver parity notes](docs/robrun-loader-driver-parity.md), and Stage 21 evidence in `recon/stage21/lib/*.md`.

## Layout

- `overlay-source/`: current Stage 21 overlay C/C++ source and standalone build script. Dear ImGui is shared from `recon/third_party/imgui/`.
- `recon/stage21/overlay.cpp`: earlier Stage 21 overlay implementation and historical sources.
- `recon/stage21/lib/`: shared Stage 21 modules: live reader, snapshot publisher, ESP, aim/input, recoil, resources, and historical evidence.
- `rtcio/`: RtcIo kernel-driver source, ABI, build script, and probe source.
- `recon/third_party/imgui/`: vendored Dear ImGui and upstream license.
- `loader/`: RobRun launcher source/resources. Resource 104 is the Stage 21 executable; resource 110 references the unsigned staged SYS; resource 120 is the local test TSA root and 121–122 are the signer/intermediate certificates.
- `drivers/kdrv4-mouclass/` and `driver/`: current MouClass driver source plus related base-driver source/project.
- `shared/`: driver/user-mode packet definitions and build identity.
- `tools/loader/` and `Assinatura Drivers/`: the unsigned current staging candidate, historical signed `.sys` backups, public certificate files, and operator-only signing tools. The local TSA private key is ignored by Git.
- `artifacts/`: packaged binaries, including a version-marked `BrasaCheats_Loader_v<version>.exe` for site uploads; build from source for fresh local outputs.

## Runtime architecture

The root package build compiles `overlay-source/` and embeds
`tools/loader/nvvhci.sys` as resource 110. The current outputs are
build 4096 / ABI 3, with both the driver and loader unsigned. The offline build
permits this explicit candidate mode and verifies resource hashes; that does
not make the package deployable. Do not launch or install either binary until
operator signing and trust prerequisites are resolved. The ordinary
aim tick queues relative movement to
`rr_drv_queue_move()`; a dedicated worker performs the blocking SERVICE /
BUFFERED IOCTLs and reports confirmed consumption. Its bounded pending slot is
latest-wins and returns displaced unstarted deltas for carry. SERVICE
`STATUS_NOT_FOUND` skips the second blocking IOCTL and queues worker-side
`INVALIDATE` + ABI/build-checked `PROBE` recovery. Successful recovery releases
the movement hold immediately; failed recovery uses the bounded transient
retry. Generic SERVICE failures may fall through to BUFFERED. Configured
`SendInput` fallback
runs only after zero confirmed driver consumption, so an accepted driver move
is not duplicated. RtcIo remains the external memory transport as well.
Older loader and function documentation describes a different input path or
an all-SendInput loop and must be treated as historical. On shutdown, the
loader closes or terminates the overlay child and releases its client device
handle; it refuses `SERVICE_CONTROL_STOP`, so the signed build-4090 unload
path and its `0xE1` bugcheck are not invoked. Build success only confirms compilation
and resource packaging; it does not validate driver safety or live game
behavior. Aim diagnostics, when produced by an authorized prior runtime, are
persistent at `%LOCALAPPDATA%\BrasaCheats\RobRun\aimbot.log`.

The reader resolves runtime class/field layouts from the matching IL2CPP runtime and metadata, and validates game/module fingerprints plus selected live object chains. Compiling is not proof that every feature works on the live game build. See the logs and state flags described in the docs.

## Build

On Windows x64 with Visual Studio 2022 C++ tools and Windows SDK, from repo root:

```bat
build_loader.bat
```

This builds `overlay-source/`, embeds it and the unsigned staged driver/certificate resources into the loader, verifies the embedded hashes, and writes local output copies under `loader/`, `recon/stage21/`, and `artifacts/`. Set `RR_OVERLAY_SOURCE` to override the in-repository source path. Build logs go to `build_logs/`.

Build only the active overlay with `overlay-source\build_port.bat`; set `RR_OUTPUT` to choose a non-default output path. A WDK is needed only to rebuild the kernel driver. The current package build uses unsigned `tools/loader/nvvhci.sys`; it does not sign it.

## Dump/update boundary

Game-specific dump files are not redistributed. To update offsets, obtain matching local `GameAssembly.dll` and `global-metadata.dat` from the same game build, then regenerate and validate the dump. Record hashes and source metadata, update explicit identity gates, and validate runtime `FieldInfo`/object chains. Do not change only the expected hash to silence a failure. See [OFFSETS_AND_DUMPS.md](docs/OFFSETS_AND_DUMPS.md).

## Privacy and signing

This private repository is not a vault. Public certificates and signed driver images are included; `.pfx` private keys, `KEY.txt`, tokens, and signing tools are excluded. The existing signed driver is enough to rebuild the user-mode package. See [DRIVER_AND_SIGNING.md](docs/DRIVER_AND_SIGNING.md).
