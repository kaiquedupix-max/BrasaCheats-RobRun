# Aim2 input outage — 2026-12-12

Runtime evidence from `%LOCALAPPDATA%\BrasaCheats\RobRunOverlay.log`,
`RobRunWriter.log`, the ring dumped at the outage (`RtcIoRing.bin`) and a
second read-only dump taken afterwards (`RtcIoRing.now.bin`, driver build 4087,
`GET_VERSION` + `QUEUE_CAPACITY` + `RING_DUMP` only).

## Symptom

Aim2 keeps tracking, keeps computing steps, and every injection is rejected.
`MoveRelative` returns false, `[AIM2:STALL] input rejected` is logged, and aim
assist does nothing for minutes.

## What the user-mode log shows

- 527 log lines carry `win32=1168` (`ERROR_NOT_FOUND`). They are rate-limited
  to one per second and belong to a single `MouClass injection recovered after
  502922 ms` event.
- Both routes fail on the same frame: `callback route unavailable win32=1168`
  (IOCTL `0x847`) then `MouClass inject failed ok=0 win32=1168`
  (IOCTL `0x84B`).
- 309 `MouClass direct route; device=RtcIo` lines: the handle was reopened 309
  times during the outage and changed nothing.
- The game was healthy: `RobRunWriter.log` at `19:13:53Z`-`19:13:59Z` reports
  `scene_ready=y`, `[CAM:PUB] gen=422`, 7 entities.
- No PnP, HID, USB or Kernel-PnP event exists between 18:00Z and 20:00Z, so the
  mouse stack was not re-enumerated during the outage.

## What the driver ring shows

Ring content of the dump (rolling window, recovery included):

| count | type | meaning |
|---:|---|---|
| 539 | 1 `INJECT` / 6 `LOCK` | healthy injections, all before the outage or after the 502 s mark |
| 553 | 2 `ERROR` `0xC0000225` | `INJECT` with no service, `SCAN_MISS`, failed resolve |
| 184 | 3 `SCAN` | `mcDevCount=1` on every single scan |
| 184 | 0 `INIT` `0xC0000225` | `RtcioFindService` found no `CONNECT_DATA` |
| 47 | 0 `INIT` `0xC000003E` | resolver rejected `PointerClass0` on `invalid_queue_state` |
| 1 | 5 `LEARN` | real `ExtraInformation` learned at `ts=2517233` |
| 1 | 0 `INIT` `0x0` | `PointerClass0` accepted, `y=100` slots, same `ts` |

Outage start:

| slot | ts | type | status | meaning |
|---:|---:|---|---|---|
| 0-5 | 2014278-2014288 | 1 / 6 | 0 | healthy injects, ~10 ms apart |
| 6 | 2014301 | 4 `REJECT` | `0xC000003E` | snapshot of the **cached** device failed 13 ms after a good inject |
| 7 | 2014301 | 0 `INIT` | `0xC000003E` | re-resolve rejected `PointerClass0` (`invalid_queue_state`, rtcio.c:1081) |
| 8 | 2014301 | 2 `ERROR` | `0xC0000225` | `INJECT`: no service |
| 9 | 2014301 | 3 `SCAN` | `mcDevCount=1` | MouClass still owns exactly one device; image base `0xBA330000`, size `0x15000` |
| 10 | 2014301 | 2 `ERROR` | `0xC0000225` | `SCAN_MISS` depth 0, driver `mouhid` |
| 11 | 2014301 | 2 `ERROR` | `0xC0000225` | `SCAN_MISS` depth 1, `HidUsb` |
| 12 | 2014301 | 0 `INIT` | `0xC0000225` | `RtcioFindService` found no `CONNECT_DATA` |
| 13 | 2014301 | 2 `ERROR` | `0xC0000225` | `INJECT` still has no service |

Recovery, from the same dump:

```
1701  ts=2517233  type=5 LEARN  x=0xEAC60910  real ExtraInformation learned
1702  ts=2517233  type=0 INIT   status=0  x=0  y=100   PointerClass0 accepted, 100 slots
1703+ ts>2517233  type=1 INJECT status=0  dx=49,48,47,1,2,1 ...
```

`2517233 - 2014301 = 502,932 ms`, matching the user-mode 502922 ms. Occupancy at
dump time: `free=99 total=99`.

## Root cause

The class device keeps existing and keeps validating; its **queue state** stays
unreadable for the whole 502 s.

1. The snapshot of the cached device fails (`REJECT`, `STATUS_DATA_ERROR`).
   `rtcio.c:1645` reacts by dropping the cache and re-resolving.
2. The resolver re-opens the same `PointerClass0` and rejects it on the same
   snapshot failure (`invalid_queue_state`).
3. This is not a one-off: 47 `INIT`/`0xC000003E` entries are spread over the
   entire outage (`ts` 2353619 ... 2477563), all at index 0. `IoEnumerateDevice
   ObjectList` reports `mcDevCount=1` on every scan and the walk below it still
   reaches `mouhid` -> `HidUsb`. So the device object, its name and its
   extension stay valid while the queue invariants inside
   `RtcioReadQueueStateLocked` (rtcio.c:930) stay rejected.
4. Every injection therefore returns `STATUS_NOT_FOUND` -> `win32=1168`.
5. Recovery coincides exactly with a real packet being consumed: the `LEARN`
   entry and the accepted resolve share `ts=2517233`, and injection resumes
   13 ms later. In other words the queue became readable again on its own, and
   the resolver's very next attempt succeeded.

The ring cannot say *which* invariant was rejected, because
`RtcioReadQueueStateLocked` returns a bare `FALSE`, and the `INIT` rejection
only records the device index. The candidates inside that function are:
invalid `Base`/`QueueSize`, `Write` or `Read` outside `base..end` or off the
entry stride, `usedBytes % entrySize`, or `Used >= MaxEntries`.
`ERROR_NO_SYSTEM_RESOURCES` (1450, full ring) never appears in the log, so the
rejected state is not simply "queue full".

## Falsified: the retry storm

An earlier reading was that the 250 ms retry storm kept the stack wedged and
that silence healed it. The ring disproves that. Between `ts=2352250` and
`ts=2477563` the outage contained windows with **no injection attempt at all**:

| from | to | gap |
|---:|---:|---:|
| 2385572 | 2413600 | 28.0 s |
| 2357112 | 2380793 | 23.7 s |
| 2424563 | 2439580 | 15.0 s |
| 2453536 | 2466700 | 13.2 s |
| 2440144 | 2451570 | 11.4 s |
| 2467004 | 2476690 | 9.7 s |
| 2415160 | 2423519 | 8.4 s |

Each gap is longer than the 3 s cap used by the new backoff, and none of them
ended the outage. A gap only appears when the aimbot has no step to send, so
silence was never the missing ingredient. Retry pacing and handle reopening are
noise reduction, not a cure.

It also rules out the "stale user-mode handle" theory: `IRP_MJ_CREATE` and
`IRP_MJ_CLOSE` in this driver are no-ops, so a reopen cannot change kernel
state.

## Changed now (user mode only, deployable)

`recon/stage21/lib/aimbot2.cpp`:

- `NOT_FOUND` backoff starts at 100 ms and doubles to a 3000 ms cap instead of a
  flat 250 ms: ~20 probes per minute instead of ~4 per second, with no
  injection attempt in between.
- The handle reopens once per second for ordinary failures, but only every 30 s
  while the driver answers `NOT_FOUND`. That keeps driver-reload recovery
  possible without adding hundreds of pointless reopens per outage.
- The first-failure log line states the new pacing and the reopen cadence.

This does not fix the outage. It bounds how much the aimbot disturbs a queue
that is already unusable.

## Next step — needs a driver build, so not applied

The signed 4087 driver is live and untouched. To identify the rejected
invariant, one diagnostic build has to record it:

1. In `RtcioReadQueueStateLocked`, ring-log the failing reason plus `Base`,
   `Write`, `Read`, `QueueSize`, `InputCount` and `MaxEntries` instead of
   returning a bare `FALSE` (two `x/y` payloads are not enough; use the
   extended log path or a dedicated dump IOCTL).
2. In `RtcioResolveDirectLocked`, ring-log the per-index
   `IoGetDeviceObjectPointer` status and the `no_valid_mouclass` branch, which
   today only reaches `DbgPrint`.
3. Decide the fix from that data: either tolerate a momentarily unreadable
   snapshot in the resolver (keep the cached device, return a retryable status
   instead of nuking the cache) or fix the reader if it mis-parses the queue
   in this state.
4. Expose the same snapshot through the existing `QUEUE_CAPACITY` IOCTL with
   its failure status, so a user-mode probe can tell `NOT_FOUND` from
   `DATA_ERROR` during the next outage without a kernel debugger.

Any new driver needs `rtcio\build.bat`, signing, a service reload, and a build
ID bump in `shared/kdrv_shared.h`, `rtcio/rtcio_abi.h` and `loader/loader.cpp`
together.
