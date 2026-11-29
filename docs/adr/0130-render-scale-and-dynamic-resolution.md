# 0130: Render scale with temporal upsampling, and dynamic resolution

Date: 2026-11-29

## Status

Accepted. Supersedes the "native resolution, always; no TAAU" part of
[0061](0061-temporal-accumulation-no-upscaling.md) (its no to MetalFX, FSR, DLSS, XeSS and ML reconstruction stands).
Amends [0097](0097-temporal-aa-as-built.md) (the resolve upsamples) and [0064](0064-quality-presets.md) (a render
scale exists, temporal, on every preset). Spec: [render scale](../specs/render-scale/spec.md); findings:
[render scale](../research/spikes/render-scale/README.md). Backlog VCH-201, from VCH-195.

## Context

The slice is GPU-bound on the ground: 19 to 25 ms at 2560 x 1440 on the M5 Max ([performance pass](../research/spikes/perf/README.md)),
and the owner played it in a 2560 x 1440 point window on a Retina display, 3024 x 1834 pixels, 50% more. The
owner, 2026-11-29: "75% resolution, sure! we might even do a dynamic resolution, I think we're definitely rendering
more pixels than we might need on a macOS retina screen." ADR 0061 had ruled out upsampling because the temporal
machinery then existed to denoise ray tracing; it left a spatial render scale to the presets (ADR 0064). Temporal AA
now exists ([0097](0097-temporal-aa-as-built.md)), with a jittered history that can carry detail finer than one
frame's samples, which a spatial upsample cannot.

## Decision

1. **`RenderScale` on a camera** (reflected, Scriptable): `mode` fixed or dynamic, `scale` (fixed; dynamic's start),
   `min_scale`, `max_scale`, `target_ms`, `max_pixels_per_point`. Without it: native resolution. `Renderer::render`
   resolves each view's internal size before features record (`RenderView::render_width`, `render_height`,
   `render_scale`); the scale is quantized to 2.5% steps, never above 1, never below 0.25.
2. **Everything before temporal AA runs at the internal resolution** (culling, the visibility buffer, HiZ, shadows'
   receivers, ambient and sky occlusion, contact shadows, shading, mesh blend, the transparent stage); **everything
   after it at the output's** (the space backdrop, the clouds' composite, bloom, metering, display, overlays: the HUD
   stays sharp). The jitter is in internal pixels, 16 Halton points below native resolution (8 at it).
3. **Temporal upsampling in the resolve:** for each output pixel the nearest internal sample is the one at
   floor(center x scale + jitter); this frame's value is the 3x3 samples around it weighed by their distance from the
   pixel's center in output pixels (Blackman-Harris's Gaussian fit, as UE4's TAAU), and it enters the history weighed
   by how near the nearest sample lands (its kernel weight), so detail between the two resolutions builds up over the
   jitter. Neighborhood clipping, rejection and the history (at the output's size) are ADR 0097's and 0129's. The
   resolve also writes the nearest sample's depth at the output's size, for the clouds' composite. Shading scales its
   texture gradients by the render scale (a mip bias of log2(scale)) so textures are filtered for output pixels.
   At scale 1 the resolve is the native one, unchanged (the temporal golden passes).
4. **No upsampling without temporal AA** (a camera with `AntiAliasing { temporal = false }`, photo mode,
   `VEACH_DISABLE_TAA=1`): scale 1. Goldens render headless without TAA and without the component: unchanged.
5. **High-DPI windows:** the internal resolution never exceeds `max_pixels_per_point` (default 1.5) rendered pixels
   per window point: 75% of the drawable on a 2x Retina display, no cap at 1x or headless. A Retina pixel is beyond
   what the eye resolves at a laptop's distance; temporal upsampling recovers most of the rest (findings).
6. **Dynamic resolution:** a controller per primary camera fed the GPU time of each finished frame
   (`Device::last_frame_gpu_ms`). After a change it discards three samples (frames in flight), then takes the median
   of eight: over `target_ms` it steps down, under 80% of it up, in between it holds (the dead band that keeps it from
   pumping); a step aims at 92% of the target assuming the GPU time follows the pixel count, at most 10% down and 5%
   up. It adapts only while frames are presented to a window: headless runs keep the starting scale and stay
   reproducible (`VEACH_RENDER_SCALE_ADAPT=1` adapts there too). `VEACH_RENDER_SCALE=s` forces every camera to a
   fixed, uncapped scale for comparisons.
7. **The slice** sets dynamic, 16.6 ms, from 75%, between 50% and 100% (75% at most on a Retina window by the cap).
8. **The transient pool frees textures no frame used for 120 frames**, so sizes that come and go do not pile up.

## Consequences

- GPU frame and image quality at the meadow, coast and ground start, 100% against 75% and dynamic: in the findings.
  75% at 2560 x 1440 saves about a third of the scene's pixel-bound passes; the clouds' march (at the output's half
  resolution), shadow maps and the post passes do not shrink.
- Still images at 75% are softer in the finest foliage (grass blades, fern pinnae: some moiré that native TAA
  averages away better); large shapes, silhouettes against the sky, stars and the HUD are as sharp as native.
- The blackboard's `visibility`, `depth` and `motion` are at the internal resolution; `hdr_color` at the output's.
  A feature recorded after the real-time renderer that reads them must use their size, not the frame's.
- Memory: the history stays at the output's size; the internal targets shrink with the scale.
- Revisit if: the upsampled foliage needs a sharper reconstruction (a Lanczos kernel, a reactive mask), the clouds'
  march should follow the scale (the clouds' work), or a platform's GPU timings are too coarse to drive the controller.

## Alternatives considered

- **A spatial upsample** (bilinear or FSR1-like, no history): cheaper to build, but 75% loses the detail TAAU keeps,
  and it shimmers in foliage; kept out of scope (views without TAA render natively).
- **MetalFX temporal scaling:** Metal-only (DX12 would need another path), a vendor black box under our TAA's
  disocclusion and backdrop rules, and ADR 0061's no to vendor upscalers stands.
- **Dynamic resolution driven by the CPU frame time:** the slice is GPU-bound on the ground but CPU-bound in streaming
  hitches; lowering the resolution cannot help the CPU and would pump on every hitch.
- **A PID controller:** smoother in theory, but GPU timings arrive two frames late and are noisy; a dead band with a
  settling time and a median is simpler and provably cannot oscillate inside the band.
- **Scaling the output (a smaller drawable):** the HUD and stars would blur with it.
