# 0105: The design target is the owner's M5 Max, 90-120 fps

Date: 2026-11-28

## Status

Accepted (the owner's decision). Supersedes the hardware target of [0066](0066-owner-decisions-research-phase.md)
(M3 Pro at 1440p60) and the M1 measurements planned in VCH-097.

## Context

ADR 0066 made an M3 Pro at 1440p and 60 fps the design target, and estimates throughout the renderer work scaled the
M5 Max's measurements to it. The owner has only the M5 Max and won't buy other hardware to test on: "If we can maintain
a good FPS on my macOS (which in theory reaches 120 fps) I am good with that for now."

## Decision

1. **The target is the M5 Max at 90 to 120 fps: 8.3 to 11.1 ms per frame**, GPU and CPU. 120 fps is the aim; with
   clouds, water, oceans and dense foliage on screen, 90 to 100 fps is acceptable (the owner, 2026-11-28), at the display's resolution with the
   renderer's defaults, in the slice and the labs, from orbit to the ground. Measurements on this machine are the
   numbers that count; estimates for other hardware stop.
2. **CPU hitches count as failures,** not averages: a frame over budget while terrain colliders build, an edit
   remeshes, or a system is generated is a bug.
3. Quality presets ([0064](0064-quality-presets.md)) stay the way to serve other machines later; nothing is tuned for
   them now.

**Owner, 2026-11-29:** the dev lead owns the frame-rate target. If 90 fps can't be held with everything on, less is
acceptable, as long as a full game (multiplayer, simulation, gameplay) holds a steady 60 fps on the M5 Max; the
renderer's share of the frame is set with that headroom in mind.

## Consequences

- Features are judged against 8.3 ms. Today's slice near the ground is inside it on the GPU but has CPU hitches
  (VCH-122), which are now a priority.
- Windows stays verified on WARP for correctness only (ADR 0032); its performance is not a target.
