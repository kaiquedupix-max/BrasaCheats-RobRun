# Current ROB RUN Overlay Source

This directory contains the source used for the current Stage 21 overlay build.
It is kept in-repository so a clean clone does not depend on the developer's
separate `RR-Studio-External-Source` folder.

## Build

From this directory, run:

```bat
build_port.bat
```

The root `build_loader.bat` builds this overlay automatically. The active
source identity is build 4096 / ABI 3. Its staged driver is intentionally
unsigned for this offline handoff; the build verifies its embedded bytes but
does not make the result deployable. Do not launch it. Set `RR_OVERLAY_SOURCE`
only when intentionally overriding this checked-in source tree.

Offline tests live next to the sources and run through `check_offsets.bat`.
`inject_state_test.c` includes `rr_mem.c` with a fake IOCTL handler to verify
the mouse-injection path state machine, the off-thread worker, confirmed
completion, latest-wins displacement, retry backoff, INVALIDATE/PROBE recovery
ordering, and reset without opening a device or sending input.

## Aim diagnostics

The overlay writes a persistent, flushed aim diagnostic log to:

```text
%LOCALAPPDATA%\BrasaCheats\RobRun\aimbot.log
```

It survives the loader deleting its temporary run directory. The log includes
the activation/focus/snapshot gate, configuration, target-filter counts,
projected error and computed mouse counts, driver injection path/status values,
`SendInput` fallback results, and whether the camera view responded.
The previous log is rotated to `aimbot.1.log` when the current file exceeds 4
MiB. Send the client this file after reproducing the issue.

The target-state filter checks both `BattleCharacterCommonData.KnockoutEndTs`
and `KnockdownEndTs`; unreadable state is reported as `down-unknown` rather
than silently treated as healthy. Aim calibration defaults to 12 from the
measured `--aimtest` result. Profiles with the old uncalibrated value 100 are
migrated to 12 when loaded; other values remain configurable for different
sensitivities. `down-state` log entries report whether state was readable,
which data routes succeeded, the route supplying the selected timestamp, and
the timestamp itself, plus a bitmask showing how far each managed-object chain
was validated. The reader follows at most three ``PrimitiveModel`1`` wrappers
and rejects cycles.

Interactive overlay startup is single-instance: a named mutex prevents races
between current builds, and a process-name check also rejects older overlay
builds. Every `aimbot.log` record includes its overlay PID so historical or
externally launched records can be attributed.

`down-diag` is a success-bit mask: bits 0–3 validate the character-data and
common-data links; bits 4–7 validate the common knockout/knockdown timestamp
fields; bits 8–9 validate the state-model link; bits 10–13 validate its
legacy knockout route; bit 14 confirms a valid dead-flag read. A set field
pointer bit without its corresponding `*_LONG` bit means the object was
present but did not pass the LongData/read validation.

Dear ImGui is shared with `..\recon\third_party\imgui`; the active overlay uses
the Win32 and Direct3D 11 backends. The optional legacy WebView2 menu and its
local SDK binaries are not part of this active build.

## Aim presets

The Mira tab quick presets apply these values:

- **Legítimo:** input calibration 160, smoothing 10, FOV 40 px, neck and chest
  hitboxes, visibility check (line of sight) enabled.
- **Semi Rage:** input calibration 500, smoothing 5, FOV 160 px, neck hitbox,
  visibility check enabled.
- **Rage:** input calibration 500, smoothing 0, FOV 420 px, head-only hitbox,
  visibility check disabled.

Selecting Semi Rage or Rage opens a Portuguese warning modal stating that the
mode may result in an account ban and that the project is not responsible for
bans, suspensions, or other penalties. The preset is applied only after the
user confirms; a persistent warning is also shown under the preset buttons.
The visibility check is enabled for Legítimo and Semi Rage and disabled only
for Rage.

## Driver relationship

The aim tick submits relative movement through `rr_drv_queue_move()`. A
dedicated worker performs the synchronous MouClass IOCTLs so a slow callback
cannot stall the render tick. The pending slot is bounded and latest-wins; if
it replaces an unstarted move, that move is returned to the caller as carry.
The worker tries the SERVICE callback and uses the BUFFERED path according to
the existing retry state machine. Generic SERVICE failures may fall through to
BUFFERED, but `STATUS_NOT_FOUND` skips the second blocking IOCTL, parks retries
for 2 s, and queues worker-side `INVALIDATE` + ABI/build-checked `PROBE`.
Other transient failures park for 300 ms, unsupported IOCTLs for 2 s.
While BUFFERED is active, SERVICE is re-probed every 2 s.

Only a worker completion with `consumed == 1` counts as driver delivery. If the
driver confirms zero consumption, the worker may use the configured `SendInput`
fallback; a queued move is never sent through both paths. Calibration uses the
confirmed completion result, not a positive legacy return. Focus-gain RESELECT
is also queued to the worker. The synchronous `rr_drv_inject_move()` remains for
explicit diagnostic probes, the separate recoil worker, and offline transport tests.
An archived `--turnprobe` result measured 57.24 degrees from 1500 `SendInput`
counts against 0.00 degrees of drift in a 600 ms no-input control; that is prior
evidence, not a new runtime test. `--turnprobe` and `--aimtest` remain explicit
diagnostic modes and are separate from the normal aim loop. The signed driver
embedded by the loader remains `tools\loader\nvvhci.sys` (build 4090).

`rtcio\releases\rtcio-4091-signed.sys` is the signed build-4091 output of
`rtcio\rtcio.c`, and `rtcio-4089-unsigned.sys` is the previous unsigned local
WDK artifact; both are included for source/build comparison only and neither is
the loader's deployment payload.
