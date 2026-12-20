# ROB RUN Stage 21 — build and dependencies

## Build machine

- Windows 10/11 x64.
- Visual Studio 2022 Desktop C++ tools (MSVC compiler/linker, resource compiler, Windows SDK headers/libraries).
- Dear ImGui is checked in at `recon/third_party/imgui/`; scripts compile its core plus Win32/DX11 backends.
- A Windows Driver Kit is needed to rebuild `rtcio/rtcio.c` or the legacy `drivers/kdrv4-mouclass/driver4mc.c`.
- To create a fresh game dump: matching local `GameAssembly.dll`, `global-metadata.dat`, and an IL2CPP dump tool compatible with that exact Unity/metadata version. The source repo intentionally does not contain proprietary game files or a dump tool installer.

The code is Windows-specific: Win32 process/service APIs, kernel IOCTLs, Direct3D 11, WIC, WinHTTP, and x64 layouts. It is not a macOS-native app.

## Build the complete package

From repository root:

```bat
build_loader.bat
```

The script locates a Visual Studio 2022 x64 environment, builds the active overlay from `overlay-source/`, copies it to the loader/resource output paths, compiles the loader, verifies the embedded overlay/driver/certificate hashes against their source files, and copies outputs to `artifacts/`. In this handoff, the staged driver and resulting loader are unsigned. The script does not launch the game, install a driver, or sign code.

Primary outputs:

- `recon/stage21/BrasaCheats_RobRun_Stage21_loader.exe`
- `loader/brasamain.exe`
- `loader/BrasaCheats_Loader.exe`
- `artifacts/BrasaCheats_Loader_v<version>.exe` (version-marker-checked loader package for site uploads)
- matching copies under `artifacts/`
- `build_logs/build_loader.log` and `build_logs/embedded_resources.log`

Build only the active overlay with `overlay-source\build_port.bat`; set `RR_OUTPUT` to choose a non-default output path. `recon\stage21\build.bat` belongs to the alternate historical implementation.

Rebuild the RtcIo driver source with `rtcio\build.bat`. That script emits an unsigned driver image to `build/unsigned/`; the offline handoff stages that image at `tools/loader/nvvhci.sys` and embeds it for hash verification only. The resulting loader and driver are unsigned and must not be launched or installed.

## Runtime prerequisites

- Administrator rights would be required for a future authorized loader's service/certificate operations; this unsigned handoff must not be launched.
- Elevated Discord and the in-game Discord overlay enabled for the expected shared-framebuffer path.
- The matching ROB RUN client build, with expected Unity IL2CPP modules and metadata accessible locally.
- The current source handoff has no deployable driver: its build-4096 candidate is unsigned. A future runtime package requires an authorized valid signature and approved RFC 3161 timestamp chain. The loader checks driver identity; no kdmapper or unsigned fallback is part of the current loader path.
- Network access for configured account/status/version endpoints if those UI flows are used.

Do not launch or install this unsigned handoff. For a future authorized signed runtime, do not start/replace/reload the driver while the game is running; if Windows refuses the signed service, inspect the loader log. The project does not ask you to disable HVCI/VBS or fall back to an unsigned mapper.

## Shutdown / overlay finalization

The loader cleanup path finalizes only the overlay and releases its client device handle; it never sends `SERVICE_CONTROL_STOP` to `nvvhci`. That avoids the documented `0xE1` unload finding in the preserved signed build-4090 rollback image. The current resource-110 candidate is unsigned and must not be loaded. The old reboot-prompt states were removed, `stop_service_once()` is a defensive logging no-op, and pending-service/stale-build replacement paths fail closed.

## Build/review checklist

1. Record `git rev-parse HEAD` if available; confirm RtcIo build 4096 / ABI 3 matches in `rtcio/rtcio_abi.h`, `overlay-source/rr_mem.c`, and the loader gate. The current staged SYS is unsigned; do not treat it as deployable.
2. Run `build_loader.bat` and preserve `build_logs/build_loader.log`.
3. Run `overlay-source\check_offsets.bat` (including `inject_state_test`) and overlay `--selftest`; neither launches the game or driver.
4. Confirm resource verification reports overlay 104, driver 110, and certificates 120–122, with hashes matching their source files.
5. For this handoff, confirm the driver and loader remain unsigned and compare hashes to `docs/DRIVER_AND_SIGNING.md`. Any future signing requires a separately authorized signer and approved live RFC 3161 endpoint.
6. Before runtime testing, ensure the GameAssembly fingerprint passes. `OFFSETS STALE` means the overlay must not render using stale state.
7. Test camera, actor, pose, transition, and menu paths separately. Source presence and successful compile are not runtime verification.
8. For shutdown changes, confirm no active `ControlService`/`SERVICE_CONTROL_STOP` call remains in `loader/loader.cpp`, that `S_RUNNING` returns to `S_CONNECTED` after finalizing the overlay, and that cleanup closes only the overlay/game/Discord handles. Do not launch the current unsigned handoff; any future runtime test requires resolving the signing and driver findings first.

## Output and settings

The loader keeps runtime files under `%LOCALAPPDATA%\BrasaCheats\`; logs documented in `loader/README.md` include service identity and overlay lifecycle. User configuration and logs are not build inputs and should not be committed.
