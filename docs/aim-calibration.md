# Aim Calibration

## Gate 0 — LLMHF_INJECTED verification (2026-12-04)

| Source | flags | LLMHF_INJECTED | Result |
|--------|-------|---------------|--------|
| Physical mouse | 0x0000 | 0 | hardware baseline |
| SendInput | 0x0001 | 1 | software-injected, detectable |
| kdrv4mc driver | 0x0000 | 0 | flag not set in this measurement |

In that test, the observed event did not carry `LLMHF_INJECTED`. This is a
narrow measurement of that hook flag, not a general input-path verification or
a statement about other telemetry.

**Evidence scope:** this is the recorded result of the dated test, not a
re-measurement in the current documentation pass. The current
`aim_input_init()` first tries `\\.\Kdrv4Mc` and selects `SendInput` if the
device cannot be opened. Check the relevant run's `[Aim] input_path=...` log
entry before applying this result to that run.

## Sign convention (verified with kdrv_mc_test)

| LastX | LastY | Cursor movement |
|-------|-------|----------------|
| positive | — | right |
| negative | — | left |
| — | positive | down |
| — | negative | up |

Aimbot mapping:
- target right of crosshair → positive X counts
- target above crosshair → negative Y counts (screen Y positive = down)

## Calibration procedure

Run once per sensitivity level **inside the game** (aim at a fixed wall point):

```
1. record yaw_before = atan2(fwd.x, fwd.z) from kViewMatrixRva
2. send exactly 500 X counts via DriverMouse
3. wait ~50ms (one reader tick)
4. record yaw_after
5. counts_per_deg_x = 500 / |yaw_after - yaw_before| (in degrees)
6. repeat 5x, take median; check variance < 10%
7. do same for Y (pitch from -asin(fwd.y))
8. write entry to crossfire\aim_calibration.json keyed by sensitivity
```

**Refuse to aim** if no entry exists for the current sensitivity (±5% tolerance).

## aim_calibration.json format

```json
[
  {
    "sensitivity": 1.0,
    "counts_per_deg_x": 12.34,
    "counts_per_deg_y": 12.10,
    "variance_x": 0.012,
    "variance_y": 0.015,
    "piecewise": false
  }
]
```
