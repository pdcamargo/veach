# 0139: Render interpolation between fixed steps, and frames paced by the display

Date: 2026-11-30

## Status

Accepted. Amends [0018](0018-engine-lifecycle-and-phases.md)'s main loop (the windowed pacing) and the frame cap of
[0126](0126-frames-never-wait-on-streaming.md)'s performance pass (at most one frame per step). Spec:
[render interpolation](../specs/render-interpolation/spec.md); findings: [performance pass, round 2](../research/spikes/perf/README.md#round-2-the-owners-retina-window-vch-195-vch-194).
Backlog VCH-194.

## Context

The simulation steps at a fixed 60 Hz ([0043](0043-determinism-tiers-and-strict-floating-point.md)); frames showed the
last step, so the windowed loop was paced to one frame per step: on the owner's 120 Hz ProMotion MacBook nothing
could go past 60, and a GPU-bound frame (40 to 50 fps in the forest) showed 16.7 ms jumps at uneven moments. The
owner's target is 90 to 120 fps on the M5 Max with a steady 60 at least (ARCHITECTURE non-negotiable 10). Poses live in
reference frames ([0045](0045-large-world-positions-and-reference-frames.md)): an entity's `FrameTransform` in its
frame, a frame's `ReferenceFrame` in its parent, rails written for the end of each step. Every extractor reads them
through `frame_pose` or `RenderSpaceMap`; several animate by the integer tick (waves, clouds, wind, particles).

## Decision

1. **Blend, don't extrapolate.** A frame shows the poses `alpha` of the way from the step before the last to the last,
   alpha being `FixedTimestep::alpha()` after the frame's steps: one step (16.7 ms) of latency, no overshoot.
2. **At the ECS level, around extraction.** `PoseInterpolation` (engine/ecs) records every `FrameTransform` and
   `ReferenceFrame` after each step; after PreExtract's propagation it writes the blended values in place (translation
   and frame positions in double, rotations by slerp, scale by lerp; the frame tree's cached rotations refreshed);
   after Render it writes the stepped ones back. Every extractor and `frame_pose` caller sees blended poses without a
   change; simulation, record/replay hashes and MCP edits between frames never do.
3. **What is not blended:** a pose a per-frame system changed after the step (shown as it is), one that changed frame
   (the camera moving between a planet's frames), a new one, and one that moved more than `snap_distance_m` (1 km) or
   turned more than `snap_angle` (0.5 rad) in a step: teleports and rails under time warp snap.
4. **`RenderTime`** (singleton, display only) holds the frame's moment: alpha, the simulated seconds shown and since the
   last frame. The waves (`OceanView::fraction`, `shown_tick` for the universe's sea), the clouds' clock and their
   motion vectors' drift, the wind's sway and the particles read it; auto-exposure adapts by the frame's wall-clock
   delta (it was a fixed 1/60 s, so 120 frames a second would adapt twice as fast).
5. **`RenderInterpolation`** (a reflected, Scriptable component on any entity; the engine reads the first): `enabled`
   (default on), `max_fps`, `snap_distance_m`, `snap_angle`. Off, frames show the last step at most 60 a second, as
   before.
6. **Pacing by the display:** while blending, a windowed frame is paced to a whole number of the display's refreshes
   (`Platform::refresh_rate`, SDL's display mode; `max_fps` overrides): the fewest that cover what a frame costs, the
   larger of the GPU's and the main thread's time (median of the last 30 frames), with 3% to spare going slower and
   10% going faster, never slower than 60 Hz. A frame within a millisecond of the pace counts as exactly one, so a
   120 Hz display blends at an even 0.5 and 0. Frames alternating between 8.3 and 16.7 ms (a GPU at 11 ms) read as
   judder; an even 60 does not.
7. **Headless runs never blend:** alpha 1, the render time the simulation's: images, goldens and recordings unchanged.

## Consequences

- At 120 Hz the orbit view runs 120 frames a second when its GPU frame fits in 8 ms; on the ground the slice paces
  at an even 60 until its GPU time comes down (findings). Windowed input-to-photon latency grows by up to one step.
- New per-frame code that writes a `Transform` is shown as written (not blended): a camera driven per frame (the lab's
  free camera) keeps its latency; one driven per step (the slice's) is blended.
- `PoseInterpolation` copies every pose once per step and blends the moving ones once per frame: about 0.1 ms of CPU in
  the slice. A world with hundreds of thousands of moving entities would want a component-level opt-in.
- Rails are blended along the chord of their step (1/60 s of an orbit: sub-millimeter error at 1x); under warp they
  snap, and frames past 60 a second repeat their image there.
- Revisit if: a dynamic-resolution target that follows the pace (aim for 8.3 ms where the GPU can) is wanted
  (VCH-195); extrapolation for lower latency in fast flight; a display whose refresh is not a multiple of 60.

## Alternatives considered

- **Blend in `RenderSpaceMap` only:** misses the extractors that call `frame_pose` directly (sky, ocean, clouds,
  terrain and scatter viewers) and the scene's `FrameTransform` reads.
- **A previous-pose component on each entity:** archetype changes on every entity, the poses in the simulation hash
  (a windowed recording would not replay headless), and Luau and MCP would see them.
- **Fractional ticks for rails** (`System::evaluate` at tick + alpha): exact arcs, but rails are canonical integer
  arithmetic (ADR 0047); a chord over one step is below a millimeter, and warp snaps anyway.
- **Pace to the refresh and let frames fall where they may:** a GPU at 11 ms alternated 8.3 and 16.7 ms frames on the
  owner's Mac.
