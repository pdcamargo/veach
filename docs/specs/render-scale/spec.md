# Render scale and dynamic resolution

**Status:** Implemented
**Area:** render
**Owner:** dev lead (the owner approved rendering below the output's resolution, 2026-11-29)

## Summary

The real-time renderer shades the scene at a share of the output's resolution and temporal AA upsamples it to the
output with its jittered history; the HUD and everything composited after the resolve stay at the output's resolution.
A camera's `RenderScale` component sets a fixed scale, or a dynamic one that moves between bounds to hold a GPU frame
time. High-DPI windows never shade more pixels than they need.

## Motivation

The owner's playtest of the slice ran a 2560 x 1440 point window on a MacBook's Retina display: 3024 x 1834 pixels,
50% more than 1440p, and the slice is GPU-bound at 19 to 25 ms on the ground at 1440p alone (VCH-195,
[performance pass](../../research/spikes/perf/README.md)). The owner: "75% resolution, sure! we might even do a dynamic
resolution". ADR 0061 had ruled upsampling out; ADR 0130 replaces that part. Backlog VCH-201.

## Requirements

- Every pass of the real-time renderer before temporal AA (culling, the visibility buffer, shadows' receivers, ambient
  occlusion, sky occlusion, contact shadows, shading, mesh blend, the transparent stage and the clouds' composite
  inside it, [ADR 0132](../../adr/0132-clouds-and-transparents-before-temporal-aa.md)) MUST run at the internal
  resolution; temporal AA MUST resolve to the output's resolution; the space backdrop, the aurora's share of metering,
  bloom, metering, the display transform and the overlays (text) MUST run at the output's.
- The jitter MUST stay in internal pixels; below native resolution its sequence MUST be 16 long (8 at native).
- Upsampling MUST weigh this frame's samples by their distance from each output pixel's center (in output pixels), and
  add a sample to the history by how near it lands, so detail finer than the internal resolution builds up.
- The internal resolution MUST NOT exceed the output's, and on a window with more than `max_pixels_per_point` drawable
  pixels per point MUST NOT exceed that many per point.
- Without temporal AA, or in photo mode, the scale MUST be 1.
- Without a `RenderScale`, a camera MUST render at native resolution (capped on high-DPI windows only): goldens, which
  render headless, are unchanged.
- Dynamic mode MUST hold the target GPU time within its bounds, change at most every settling time (frames in flight
  plus a window of samples, by their median), step down at most 10% and up at most 5%, quantize to 2.5%, and hold
  between 80% and 100% of the target (no pumping).
- Dynamic mode MUST adapt only while frames are presented to a window (headless runs keep its starting scale, so they
  are reproducible), unless `VEACH_RENDER_SCALE_ADAPT=1`.
- Transient render targets of a size no frame used for `TransientPool::keep_frames` frames MUST be freed.
- `VEACH_RENDER_SCALE=s` MAY force every camera to a fixed, uncapped scale (comparisons and benchmarks).
- The current scale MUST be readable: `Renderer::render_scale_status()` and MCP `gpu_timings`' `render_scale`.

## API sketch

```lua
camera:set(c.RenderScale, { mode = "dynamic", scale = 0.75, min_scale = 0.5, max_scale = 1, target_ms = 16.6 })
camera:set(c.RenderScale, { mode = "fixed", scale = 0.75 })
camera:set(c.RenderScale, { scale = 1, max_pixels_per_point = 0 })  -- native, even on a Retina window
```

```cpp
enum class RenderScaleMode : std::uint8_t { fixed, dynamic };
struct RenderScale {  // on a camera; Scriptable
    RenderScaleMode mode = RenderScaleMode::fixed;
    float scale = 1.0f, min_scale = 0.5f, max_scale = 1.0f, target_ms = 16.6f, max_pixels_per_point = 1.5f;
};
// RenderView: render_scale_settings, render_scale, render_width, render_height (resolved by Renderer::render)
std::pair<std::uint32_t, std::uint32_t> render::scaled_size(std::uint32_t w, std::uint32_t h, float scale);
float render::render_scale_cap(const RenderScale&, float pixels_per_point);
float render::next_dynamic_scale(render::DynamicScale&, const RenderScale&, float cap, double gpu_ms);
const render::RenderScaleStatus& render::Renderer::render_scale_status() const;
```

```sh
VEACH_RENDER_SCALE=0.75 veach-slice ...      # every camera at 75%, fixed
VEACH_RENDER_SCALE_ADAPT=1 veach-slice ...   # dynamic resolution adapts headless too
```

## Acceptance criteria

- **rscale.AC1** — The internal resolution is the output's times the scale, rounded, at least 1 pixel and never above
  the output; a 2x window caps the default at 75%, a 1x window and headless runs not at all, `max_pixels_per_point = 0`
  never; the jitter's period is 8 at native resolution and 16 below (`tests/render_scale_tests.cpp`).
- **rscale.AC2** — Dynamic resolution, against a GPU model (a fixed part plus a part per pixel) with two frames of
  timing lag: over budget it steps down to a scale within 80 to 100% of the target and holds it for the last five
  seconds; with headroom it climbs to the top in steps of at most 5%; a GPU that cannot make it ends at the lowest
  scale; in the dead band and without timings it holds; a lower cap applies at once; one slow frame in eight moves
  nothing.
- **rscale.AC3** — The renderer resolves each view before features record: native without a component, 960 x 540 at
  75% of 1280 x 720 with the output unchanged, dynamic holds headless and reports it is not adapting, and without
  temporal AA the scale is 1.
- **rscale.AC4** — The transient pool keeps only the recent sizes of a resolution that keeps changing, and a size used
  every frame.
- **rscale.AC5** — On the GPU: the turning helmet before the stars (`taa_motion`) at 75% matches it at native
  resolution after 24 frames within a mean FLIP of 0.03, at the output's size (`render scale: 75% upsampled matches
  native`).
- **rscale.AC6** — The slice's meadow, coast and ground start at 100%, 75% and dynamic: screenshots, FLIP against
  100% still and in flight, and the GPU frame at each, in the [findings](../../research/spikes/render-scale/README.md).
- **rscale.AC7** — Instance batches hand their LODs over sooner by the render scale (LODs by rendered pixels,
  [ADR 0133](../../adr/0133-foliage-that-holds-still-and-reads-green.md)): the forest view at 50% renders in 15.4 ms
  instead of 16.7, at 75% in 19.4 instead of 20.3 (visibility 3.4 to 2.4 ms and 3.5 to 3.0); native unchanged;
  measured in the [foliage findings](../../research/spikes/foliage/README.md).

## Out of scope

- A spatial (non-temporal) upsampler for views without temporal AA: they render at native resolution.
- MetalFX or other vendor upscalers, and ML reconstruction (ADR 0130 keeps ADR 0061's no on those).
- Render interpolation above 60 fps (VCH-194); dynamic resolution only holds a GPU budget.

## Open questions

None.

## Links

- ADRs: [0130](../../adr/0130-render-scale-and-dynamic-resolution.md), [0061](../../adr/0061-temporal-accumulation-no-upscaling.md),
  [0097](../../adr/0097-temporal-aa-as-built.md), [0129](../../adr/0129-stable-foliage-shadow-grid-and-taa-history.md)
- Backlog: VCH-201, VCH-195
- Guides: [rendering](../../guides/rendering.md), [playing the slice](../../guides/playing-the-slice.md)
- Research: [findings](../../research/spikes/render-scale/README.md)
