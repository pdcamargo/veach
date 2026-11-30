# Render interpolation: frames between fixed steps, paced by the display

**Status:** Implemented
**Area:** runtime, ecs, render, space
**Owner:** dev lead (the owner set the target: 90 to 120 fps on the M5 Max, a steady 60 at least)

## Summary

The simulation steps at a fixed 60 Hz. A windowed frame shows the poses between the last two steps, by how far the
wall clock is into the next one, so frames can come at the display's rate (120 Hz on a ProMotion MacBook) with motion
as smooth as the steps allow. Headless runs are unchanged: one step a frame, the last step shown.

## Motivation

Without it the windowed loop was paced to 60 at most: more frames would only repeat images (VCH-170), and ARCHITECTURE
non-negotiable 10 asks for 90 to 120 fps. Frames that come at an uneven rate (a GPU at 45 to 60 fps) also showed the
steps' 16.7 ms jumps at uneven times; blended, the motion is placed where the frame's moment is. Backlog VCH-194;
decision record [ADR 0138](../../adr/0138-render-interpolation-and-display-paced-frames.md).

## Requirements

- After each fixed step the engine MUST record every `FrameTransform` and `ReferenceFrame` (the step's end).
- In a windowed run with `RenderInterpolation.enabled`, after PreExtract's propagation the engine MUST put in place each
  pose blended from the step before to the last by alpha (`FixedTimestep::alpha()`): translation and frame positions in
  double, rotations by slerp, scale by lerp; after Render it MUST put the stepped poses back, bit for bit.
- A pose MUST be shown as it is (not blended) when it changed after the last step (a per-frame system wrote it), when
  its frame changed between the steps, when it is new, or when it moved farther than `snap_distance_m` or turned more
  than `snap_angle` in one step (teleports, time warp).
- `RenderTime` MUST say the moment a frame shows (alpha, simulated seconds, seconds since the last frame); extractors
  that animate by time (the waves, the clouds' clock and drift motion, the wind's sway, particles) MUST read it, and
  auto-exposure MUST adapt by the frame's wall-clock delta.
- Headless runs (`--headless`) MUST NOT blend: alpha is 1 and the render time is the simulation's, so images, goldens
  and recordings are unchanged.
- While blending, windowed frames MUST be paced to a whole number of the display's refreshes (`RenderInterpolation
  .max_fps` overrides): the fewest whose period covers what a frame costs (the larger of the GPU's and the main
  thread's time, the median of the last 30 frames), with a tenth to spare before pacing faster, and never slower than
  60 Hz. A frame within a millisecond of the pace counts as exactly one.
- Simulation state, record/replay hashes and MCP edits MUST never see a blended pose.

## API sketch

```cpp
struct RenderInterpolation {      // on any entity (the engine reads the first), Scriptable
    bool enabled = true;          // off: frames show the last step, at most 60 a second
    float max_fps = 0.0f;         // 0: the display's refresh rate
    double snap_distance_m = 1000.0;
    float snap_angle = 0.5f;      // radians in one step
};
struct RenderTime { double alpha, elapsed, delta; std::uint64_t frame; };  // singleton, display only
double render_elapsed(const World&);                       // RenderTime's, or Time's without the engine
std::pair<std::int64_t, double> render_tick(const World&); // (tick, fraction) the frame shows
double Platform::refresh_rate(std::uint32_t window) const; // Hz; 0 unknown
```

```lua
veach.spawn("pacing"):set(c.RenderInterpolation, { enabled = true, max_fps = 90, snap_distance_m = 1000, snap_angle = 0.5 })
```

`veach::space::shown_tick(world, universe)` gives the universe tick and fraction a frame shows (blended only at 1x).

## Acceptance criteria

- **interp.AC1** — `blend` takes translation in double, rotation by slerp and scale by lerp, and gives the ends
  exactly at 0 and 1.
- **interp.AC2** — Two recorded steps blend by alpha; `restore` gives back the stepped pose bit for bit; a pose moved
  after the step, or teleported, is shown as it is; alpha 1 blends nothing.
- **interp.AC3** — Frames blend too and `frame_pose` sees it; a pose that changed frame between the steps snaps.
- **interp.AC4** — `render_tick` and `render_elapsed` give the last step without blending, the step before plus alpha
  with it.
- **interp.AC5** — A headless engine run shows the last step: alpha 1, the render time the simulation's.

## Out of scope

- Extrapolation (no added latency, overshoot on changes): the blend shows the step before the last at alpha 0, one
  step (16.7 ms) behind, as every fixed-step engine that interpolates.
- CPU particles stepped by gameplay are drawn where their last step left them (their emitters' poses blend).
- Fractional ticks for rails: frames on rails are blended linearly between their step poses (a chord of an orbit over
  1/60 s); under time warp they snap.
