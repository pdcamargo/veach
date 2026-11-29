# 0127: Stable foliage: the shadow texel grid anchored near the camera, TAA history kept for still and thin surfaces

Date: 2026-11-29

## Status

Accepted. Amends [0095](0095-sun-shadows.md) (where a cascade's texel grid is fixed) and
[0097](0097-temporal-aa-as-built.md) (decisions 2 and 3: when history is rejected, how it is clipped). Backlog
VCH-197; specs: [sun shadows](../specs/sun-shadows/spec.md) (`shadows.AC10`), [temporal AA](../specs/temporal-aa/spec.md)
(`taa.AC6`); images: [render scale findings](../research/spikes/render-scale/README.md#the-blinking-dots).

## Context

The owner's playtest of the slice: leaves and grass "blink on darker dots every frame". Measured at the meadow
bookmark (frame 600, 2560 x 1440, release, Metal): two consecutive frames differ by a mean FLIP of 0.08 to 0.10
with about 12,000 pixels above 0.5, with the camera still. Taking the suspects out one at a time (wind off, LOD
dither fixed, contact shadows off, mesh blend off, TAA off, each shadow optimization off) left two causes:

1. **The sun's shadow maps changed every frame.** Each cascade's center snaps to a texel grid fixed in the render
   frame, measured from the frame's origin. On a planet that origin is the planet's center, 640 km away; the sun
   turns with the planet by 6.6e-7 rad a frame at s = 0.1, which slides the grid 0.42 m against the scene each frame
   (a random fraction of a 1 cm texel). Every thin caster (blades, leaves, needles) rasterized differently each
   frame: shadow speckles that change every frame, dark on lit ground and leaves. With TAA off, wind off and the
   dither fixed, two frames still differed by 0.07; with sun shadows off by 0.01 to 0.03.
2. **TAA dropped the history of thin surfaces every few frames.** A pixel keeps its history only if one of the 3x3
   history texels shows its surface id or a surface at its depth (2 %). With jitter, a grass blade or a needle comes
   and goes from a pixel; the 3x3 texels last frame showed the ground behind it, or a needle at the crown's other
   side, meters away. So 5 % or so of foliage pixels started over each frame and showed this frame's raw, aliased
   sample: a dark or bright dot for a frame. A debug view (history reset in red, young in blue) lit the whole field
   and every far canopy.

## Decision

1. **The shadow grid is anchored near the camera:** at the render origin rounded to 256 m, in double. A sun turning
   by an angle slides the grid by the anchor's distance times the angle: 0.17 mm a frame at the meadow, under 0.02 of
   the nearest cascade's texel. Render space moving by 64 m still keeps every texel except when the anchor moves to
   the next 256 m cell (once in four moves, a frame of resampled shadows while the camera travels).
2. **TAA keeps history for two more cases**, beside the same id or depth in the 3x3 texels:
   - **in front:** the texel it lands on held a surface farther than this one (by the 2 % tolerance), for a pixel
     moving under 8 px a frame: something thin came into view, nothing was uncovered; clipping keeps the background
     from ghosting into it;
   - **still:** the pixel moves under half a pixel a frame and the texel's pixel did too (one bit of the history ids,
     with 7 bits of sample count, up to 127): with nothing moving there is nothing to uncover. A moving object's
     trail over a still background still starts over: its history texels carry the moving bit.
3. **A still pixel clips to a wider box:** 3 standard deviations (inside the min/max box), falling to ADR 0097's 1 at
   a pixel a frame. The jittered 3x3 neighborhood of sub-pixel foliage changes every frame; a 1-sigma clip pulled the
   history to it each frame, a shimmer of its own.

## Consequences

- At the meadow, two consecutive frames: mean FLIP 0.083 to 0.050, pixels above 0.5 from about 12,000 to 3,500
  (TAA's own shimmer at 1/12 weight is the rest); still scene with every per-frame source off, TAA off: 0.07 to 0.011.
  The image is otherwise the same (mean FLIP between the two builds' frames equals frame-to-frame noise).
- A still pixel whose color changes (a shadow sweeping over still ground) converges as before (1/12 a frame) but
  through a wider clip: a lag of a few frames where a 1-sigma clip would have snapped. Not visible in the slice.
- Every golden is unchanged: goldens render without TAA, the temporal golden's pixels move, and the lab's scenes
  have their render origin within 128 m of 0.
- Revisit if: a fast-spinning sun (a warp of 10,000x) makes the shadows crawl (quantize the shadow direction), or
  ghosting shows on still ground under moving shadows (narrow the still gamma).

## Alternatives considered

- **Quantizing the sun's direction for the shadow maps** (update it in steps): between steps the shadows hold, but
  with the grid anchored at the planet's center each step still slides the grid by a random fraction (a pop every
  step); with the anchor near the camera it is not needed.
- **No disocclusion test for any pixel that does not move:** the trail of a moving object over still ground would
  ghost; the moving bit keeps it.
- **A reactive mask** per material for foliage: the noise was not in the materials.
