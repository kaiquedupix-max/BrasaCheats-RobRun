# RobRun Loader

The RobRun loader owns its driver. It embeds the signed RtcIo build-4089
`nvvhci.sys` (resource 110) and installs it as the demand-start `nvvhci`
kernel service before the game starts, exactly like the CrossFire loader. A
fresh machine needs nothing pre-installed: no kdmapper, no external driver
installer, no temporary service.

## Requirements

- Run the loader as Administrator. The manifest requests it.
- Run Discord (Stable, PTB, or Canary) as Administrator. The loader exits if
  it cannot find and monitor an elevated Discord process.
- HVCI and VBS do not need to be disabled. The loader does not change either
  setting. If Windows refuses to start the installed driver, the loader shows
  the service/device error without trying a mapper fallback.

## Driver lifecycle

1. `trust_install()` imports the embedded TSA root, signer, and intermediate
   certificates (resources 120-122) into the local machine stores so the
   driver chain validates on any PC.
2. The loader probes `\\.\RtcIo` and its version IOCTL first, then falls back
   to the legacy `\\.\Kdrv4Mc` ABI. A matching active driver is reused; a stale
   service is stopped before the on-disk image is replaced.
3. The embedded driver is staged to a temporary path, verified, and moved over
   `%SystemRoot%\System32\drivers\nvvhci.sys` atomically.
4. The `nvvhci` service is created when absent (`SERVICE_KERNEL_DRIVER`,
   `SERVICE_DEMAND_START`), started, and the loader requires
   `GET_VERSION.build_id == 4089` before waiting for the game.

A responding device without a running `nvvhci` service is refused, because that
means a mapper loaded it and the file cannot be replaced safely. Reboot clears
that state.

## Overlay and input

The loader builds and embeds the current overlay from the in-repository
`overlay-source` directory.
Its DirectComposition surface draws the ESP and interactive menu over ROB RUN;
Discord framebuffer publishing is a separate optional mirror. A Discord
connection shown as waiting does not prevent the local game overlay from
rendering. By default, `CoreRR.cfg` is stored persistently under
`%LOCALAPPDATA%\BrasaCheats\RobRun` so loader TEMP cleanup does not remove it.

Aimbot and recoil relative movement use the RtcIo MouClass IOCTL path only
(service callback first, buffered queue fallback). There is no `SendInput`
fallback: the game reads look from raw input, which ignores the user-mode
input queue, so `SendInput` measured 0.00 degrees of rotation against 7.2
degrees through the driver. A MouClass queue that is torn down under the
driver is recovered instead of hidden — `nvvhci` drops its cached class-device
pair after 150 ms of an unconsumed write, and the overlay sends
`IOCTL_RTCIO_RESELECT` when a locked target's error stops shrinking.
Driver/service recovery is logged. The reader opens `\\.\RtcIo` with shared
access.

## Build

From the repository root, run:

```bat
build_loader.bat
```

The default overlay source is the repository's `overlay-source` directory; set
`RR_OVERLAY_SOURCE` only to intentionally override it. The script builds the
overlay, embeds it with the signed RtcIo build-4089 driver,
and trust-chain certificates, links `loadercf/trust.cpp`, and outputs
`loader\BrasaCheats_Loader.exe`. It deliberately does not bump the driver build
ID: the loader and the signed driver must match build 4089.

Closing the loader terminates its overlay child and stops the `nvvhci` service.

## Logs

| Path | Contents |
|------|----------|
| `%LOCALAPPDATA%\BrasaCheats\loader_driver.log` | Service install/stop/start, `GET_VERSION`, lifecycle |
| `%LOCALAPPDATA%\BrasaCheats\loadercf_trust.log` | Certificate store installation and driver verification |
| `%TEMP%\BCSxxx\recon\stage21\overlay.log` | Overlay runtime log while the loader owns it |
