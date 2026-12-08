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

The script locates a Visual Studio 2022 x64 environment, builds the Stage 21 executable, copies it to `loader/brasamain.exe`, compiles the loader resources and executable, verifies the embedded overlay/driver/certificate hashes against their source files, and copies outputs to `artifacts/`. It does not launch the game, install a driver, or sign new code.

Primary outputs:

- `recon/stage21/BrasaCheats_RobRun_Stage21_loader.exe`
- `loader/brasamain.exe`
- `loader/BrasaCheats_Loader.exe`
- `artifacts/BrasaCheats_Loader_v<version>.exe` (version-marker-checked loader package for site uploads)
- matching copies under `artifacts/`
- `build_logs/build_loader.log` and `build_logs/embedded_resources.log`

Build only the overlay with `recon\stage21\build.bat [optional-output-path]`.

Rebuild the RtcIo driver source with `rtcio\build.bat`. That script emits an unsigned driver image; the loader package embeds the already signed `tools/loader/nvvhci.sys`.

## Runtime prerequisites

- Administrator rights for the loader's service/certificate operations.
- Elevated Discord and the in-game Discord overlay enabled for the expected shared-framebuffer path.
- The matching ROB RUN client build, with expected Unity IL2CPP modules and metadata accessible locally.
- A Windows machine on which Windows accepts the bundled signed driver. The package checks driver identity; no kdmapper or unsigned fallback is part of the current loader path.
- Network access for configured account/status/version endpoints if those UI flows are used.

Do not start/replace/reload the driver while the game is running. If Windows refuses the signed service, read the loader's error/log; the project does not ask you to disable HVCI/VBS or fall back to an unsigned mapper.

## Build/review checklist

1. Record `git rev-parse HEAD`; confirm the loader, shared header, RtcIo ABI, and signed driver all identify build 4082.
2. Run `build_loader.bat` and preserve `build_logs/build_loader.log`.
3. Confirm resource verification reports resource 104. Compare the extracted/rebuilt overlay hash to the Stage 21 artifact as appropriate.
4. Verify driver signature and hash from `docs/DRIVER_AND_SIGNING.md`.
5. Before runtime testing, ensure the GameAssembly fingerprint passes. `OFFSETS STALE` means the overlay must not render using stale state.
6. Test camera, actor, pose, transition, and menu paths separately. Source presence and successful compile are not runtime verification.

## Output and settings

The loader keeps runtime files under `%LOCALAPPDATA%\BrasaCheats\`; logs documented in `loader/README.md` include service identity and overlay lifecycle. User configuration and logs are not build inputs and should not be committed.
