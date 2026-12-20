# RobRun loader — driver parity with the CrossFire loader

Date: 2026-12-06

> Historical snapshot: this note records the earlier build-4079/Kdrv4Mc state
> and a later build-4089 package. It is superseded: the current source handoff
> is unsigned RtcIo build 4096 / ABI v3, and must not be launched or installed.
> See `loader/README.md` and `docs/DRIVER_AND_SIGNING.md`.

## What was asked

- Audit the RobRun loader source.
- Remove the SendInput aim path and run the aimbot on the signed-service
  MouClass IOCTL.
- Remove the "driver must already be installed" dependency: the loader must
  install its own signed driver and create the service on any machine, the way
  the CrossFire loader does.

## Audit result

| Area | Before |
|------|--------|
| Driver | `request_signed_driver_start()` only did `StartServiceW` on an existing `nvvhci` service. No install, no `CreateService`, no trust chain. A fresh machine failed with "service unavailable". |
| Aimbot | Current Stage 21 build (`recon/stage21/overlay.cpp` + `recon/stage20/aimbot2.cpp`) already moves the mouse through `IOCTL_KDRV4MC_INJECT`. No `SendInput` import in the shipped `brasamain.exe`. |
| Legacy Stage 20 overlay | `recon/stage20/overlay.cpp` still applied recoil with `SendInput` and never called `aimbot2::InitializeInput`, so its aim path could not work through the driver at all. |

So the aim was already on MouClass in the production overlay; the real
SendInput leftovers were the Stage 20 recoil path and the missing input
initialisation. Both are fixed.

## Changes

### `loader/loader.cpp`

New driver lifecycle, ported from `loadercf/loadercf.cpp`:

- `query_service_state()` — running / stopped / absent / unknown.
- `stop_service_once()` — `ControlService` + wait for `SERVICE_STOPPED`.
- `verify_driver_signature()` — `WinVerifyTrust` on the staged file.
- `install_or_update_signed_driver()` — stages resource 110 to a temp path,
  verifies it, atomically `MoveFileExW`s it over
  `%SystemRoot%\System32\drivers\nvvhci.sys`, then creates the `nvvhci`
  service as `SERVICE_KERNEL_DRIVER` / `SERVICE_DEMAND_START` when absent.
- `start_signed_driver()` — installs the trust chain, refuses to touch the
  driver while `ROB RUN.exe` runs, stops a responding stale build before
  replacing it, refuses an unknown active provider, starts the service, waits
  for `SERVICE_RUNNING`, and requires `GET_VERSION.build_id == 4079`.
- `request_signed_driver_start()` is now a thin wrapper, so the existing state
  machine keeps working unchanged.
- `g_last_driver_device_opened` added so the stale-device check after a service
  stop is possible.

### `loader/loader.rc`

```
110 RCDATA "..\\tools\\loader\\nvvhci.sys"
120 RCDATA "..\\loadercf\\assets\\tsa-root.cer"
121 RCDATA "..\\loadercf\\assets\\signer.cer"
122 RCDATA "..\\loadercf\\assets\\intermediate.cer"
```

### `build_loader.bat`

Compiles `loadercf/trust.cpp` into the loader and links `wintrust.lib` +
`crypt32.lib`.

### `recon/stage20/overlay.cpp`

- Recoil now calls `aimbot2::MoveRelative()` instead of `SendInput`.
- `aimbot2::InitializeInput()` is called at startup so the MouClass handle is
  opened once; a failed open logs and leaves input disabled.
- Header comment updated: no SendInput path.

## Verification

Built with `build_loader.bat` and `recon\stage20\build.bat`.

| Binary | SendInput import | Kdrv4Mc | Size |
|--------|------------------|---------|------|
| `loader\BrasaCheats_Loader.exe` | no | yes | 4,285,952 |
| `loader\brasamain.exe` | no | yes | 2,469,888 |
| `recon\stage21\BrasaCheats_RobRun_Stage21_loader.exe` | no | yes | 2,469,888 |
| `recon\stage20\BrasaCheats_RobRun_Stage20_aim2.exe` | no | yes | 2,479,104 |

Embedded payload check on `loader\BrasaCheats_Loader.exe` (byte-for-byte):

| Resource | Source | Embedded |
|----------|--------|----------|
| 110 driver | `tools\loader\nvvhci.sys` (28,408 B) | yes |
| 120 TSA root | `loadercf\assets\tsa-root.cer` | yes |
| 121 signer | `loadercf\assets\signer.cer` | yes |
| 122 intermediate | `loadercf\assets\intermediate.cer` | yes |

Loader SHA-256: `A61919F914415B882D46DBC87507FA8C3823145E662F524A877735EFA1F31B86`.

Note: `recon\stage9_visual_keys_inventory_candidate\brasa_cheats_logo.png` and
`robrun_char.png` were missing from the working tree and blocked both overlay
resource compiles. They were restored from git; no other files in that folder
were touched.

## Not done here

- No live run against `ROB RUN.exe`. The install path compiles and embeds the
  correct bytes, but service creation, driver start, and `GET_VERSION` must be
  confirmed on a clean machine (and after a reboot clears a previously mapped
  driver).
- `loader/kdmapper.exe`, `loader/driver.sys`, and `loader/overlay.exe` are
  leftovers from the mapper era. Nothing in the build references them and they
  are not embedded.
