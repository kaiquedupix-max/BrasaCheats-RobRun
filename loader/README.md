# RobRun Loader

> **Status warning (2026-12-17):** this unsigned handoff is loader v1.0.158
> with an unsigned RtcIo build-4096 / ABI-v3 candidate in resource 110. Do not
> launch or install it. The previous signed build-4090/4091 reports document
> unload/crash findings; offline tests do not validate runtime behavior. The
> loader avoids `SERVICE_CONTROL_STOP`, but that does not resolve the signing,
> timestamp, compatibility, or runtime blockers. For current source/build
> boundaries and the active overlay's driver-first plus `SendInput` fallback path, see
> [`docs/AI_PROJECT_GUIDE.md`](../docs/AI_PROJECT_GUIDE.md) and
> [`overlay-source/README.md`](../overlay-source/README.md).

The RobRun loader owns its driver. This source handoff embeds an unsigned
RtcIo build-4096 `nvvhci.sys` candidate (resource 110) and contains code to
install it as the demand-start `nvvhci`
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
   certificates (resources 120-122) into the local machine stores. The current
   root is a local test root, not an approved timestamp authority, and the
   unsigned candidate has no signature chain to validate.
2. The loader probes `\\.\RtcIo` and its version IOCTL first, then falls back
   to the legacy `\\.\Kdrv4Mc` ABI. A matching active driver is reused. A stale
   active build cannot be replaced in place because the loader refuses
   `SERVICE_CONTROL_STOP` (the build-4090 unload triggers `0xE1`); that path
   fails closed and requires a Windows reboot.
3. The embedded driver is staged to a temporary path, verified, and moved over
   `%SystemRoot%\System32\drivers\nvvhci.sys` atomically when the service is
   not running.
4. The current source loader requires RTCIO build 4096 and ABI-v3 `PROBE`
   identity before starting the overlay. The local staged build-4096 driver is
   unsigned and must not be launched. The previous signed build-4090 pair is
   incompatible and is kept only for rollback.

A responding device without a running `nvvhci` service is refused, because that
means a mapper loaded it and the file cannot be replaced safely. Reboot clears
that state.

## Shutdown behavior

Closing ROB RUN or closing the loader finalizes only the overlay: `S_RUNNING`
gives the overlay child a short grace period to exit, terminates it if needed,
closes its process handle, and returns to the connected loader screen.
`wWinMain` cleanup also terminates any surviving overlay child and closes the
game/Discord handles. Neither path calls `ControlService` or sends
`SERVICE_CONTROL_STOP`; `stop_service_once()` is a defensive logging no-op.
The running `nvvhci` image stays loaded until Windows reboots, and the old
reboot-prompt/forced-reboot states were removed.

## Overlay and input

The loader builds and embeds the current overlay from the in-repository
`overlay-source` directory.
Its DirectComposition surface draws the ESP and interactive menu over ROB RUN;
Discord framebuffer publishing is a separate optional mirror. A Discord
connection shown as waiting does not prevent the local game overlay from
rendering. By default, `CoreRR.cfg` is stored persistently under
`%LOCALAPPDATA%\BrasaCheats\RobRun` so loader TEMP cleanup does not remove it.

The ordinary aim tick queues relative movement through `rr_drv_queue_move()`;
one dedicated worker performs the blocking SERVICE / BUFFERED IOCTLs and
reports exact driver consumption. Its pending slot is bounded latest-wins and
returns displaced, unstarted deltas for carry. SERVICE `STATUS_NOT_FOUND`
skips a second blocking IOCTL and queues worker-side `INVALIDATE` followed by
ABI/build-checked `PROBE`. Successful recovery releases the movement hold
immediately; a failed recovery uses a bounded transient retry. Generic SERVICE
failures may fall through to BUFFERED. Configured `SendInput` fallback runs
only after zero confirmed driver consumption. Recoil playback remains on its
separate worker and synchronous transport API. Focus-gain RESELECT is queued to
the injection worker. The reader opens `\\.\RtcIo` with shared access.
Some older notes in this directory or the driver reports describe the
pre-fix stop/unload or periodic-reselect behavior and are historical.

## Build

From the repository root, run:

```bat
build_loader.bat
```

The default overlay source is the repository's `overlay-source` directory; set
`RR_OVERLAY_SOURCE` only to intentionally override it. The current source
loader expects build 4096 / ABI 3 and embeds the unsigned staging payload. The
offline package build verifies resource hashes only; it does not sign or make
the loader/driver deployable. Do not launch or install either artifact.

## Logs

| Path | Contents |
|------|----------|
| `%LOCALAPPDATA%\BrasaCheats\loader_driver.log` | Service install/start/refusal, `GET_VERSION`, lifecycle |
| `%LOCALAPPDATA%\BrasaCheats\loadercf_trust.log` | Certificate store installation and driver verification |
| `%TEMP%\BCSxxx\recon\stage21\overlay.log` | Overlay runtime log while the loader owns it |
| `%LOCALAPPDATA%\BrasaCheats\RobRun\aimbot.log` | Persistent aim gates, target selection, movement, driver status, and fallback diagnostics |
