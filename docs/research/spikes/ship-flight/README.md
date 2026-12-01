# Steered ship flight and the third-person camera (VCH-229, VCH-231)

From the owner's playtest of 2026-11-30 ([feedback](../../../playtest/2026-11-30-b-feedback.md)): flying was not fun
(no loops, no dodges) and looking up on foot put the camera inside the pilot. Decision:
[ADR 0148](../../../adr/0148-steered-flight-any-attitude-toward-a-reticle.md); how to fly:
[ships guide](../../../guides/ships.md#flying-a-ship), [playing the slice](../../../guides/playing-the-slice.md#controls).

## The screenshots

`VEACH_SLICE_DEMO=loop VEACH_SLICE_SHOTS=dir build/release/apps/slice/veach-slice --rhi metal --headless --frames 4000
--script scripts/slice_ship.luau` (from `apps/slice`), the industrial shuttle of seed 1 at s = 0.1:

- `reticle_climb.jpg`: climbing out with the lever open. `( )` is the reticle (where the nose is going), `+` the
  nose, `-o-` the velocity (above the nose: the ship is still rising out of its hover).
- `loop_1.jpg` to `loop_5.jpg`: a loop with the reticle held up, every 40 steps: nose up, over on its back, down.
  The chase camera rolls with the ship.
- `roll.jpg`: Q/E roll; the horizon tilts with the ship.
- `drift.jpg`: drifting (Left Ctrl): the nose swung right of the course, the velocity held.
- `foot_look_up_40.jpg`, `foot_look_up_70.jpg`: on foot, looking up 40° and 70°: the camera stays behind the shoulder
  and tilts to the sky (the pilot is still the slice's placeholder box). At 70° the pilot is below the frame.

## Measured (ships.AC17, debug, null RHI)

| What | Value |
|---|---|
| Lift-off with R, 150 steps | 50 m, level (pitch and roll under 0.05°) |
| Climb to 300 m, lever open, reticle 25° up | 347 steps at 99 m/s |
| Loop with the reticle held up | 282 steps (4.7 s), no height lost below the entry, upright after |
| Drift, nose swung 90° | course moved under 0.01° |
| After the drift, 300 steps coupled | course 11° from the nose (the shuttle's side thrusters are weak) |
| Landing from about 1 km, S then F | 1,287 steps, engine stopped on the ground |

The heading assist's committed hashes (slice.AC5/AC6 at s = 0.01, ships.AC14) are unchanged: steering enters the
state hash only while it flies.

## Left

- A heavy ship slides through turns: its course follows the nose only as fast as its side thrusters push. Wing lift
  in air would tighten turns; not modelled (ADR 0148).
- The main exhaust's smoke comes toward the chase camera in a climb; steered, the plume is thinned above the hover.
  The exhaust from the nozzles that fire is VCH-220.
- The pilot is hidden, not faded, when the camera is inside it (no per-instance opacity in the renderer).
- Rolled steeply and looking high up, the daytime sky shows stars (`roll.jpg`): the s = 0.1 sky near the zenith or
  the camera's roll; a question for the sky's owner (VCH-228).
- Autopilot and a cockpit view stay in VCH-229.
