# 0132: The frame's order: clouds and transparents before temporal AA, so its history holds the whole image

Date: 2026-11-29

## Status

Accepted. Supersedes [0130](0130-render-scale-and-dynamic-resolution.md) decision 2's "the clouds' composite" after
temporal AA and the resolve's output depth (decision 3), [0131](0131-storms-as-they-rain-forced-weather-and-the-cloud-limb.md)
decision 7 (the composite's swap of the clear sky along silhouettes), and [0121](0121-volumetric-clouds-and-aurora.md)
decision 4's place of the composite. Specs: [clouds](../specs/clouds/spec.md) (`clouds.AC12`, `clouds.AC13`),
[particles](../specs/particles/spec.md) (`particles.AC10`, `particles.AC11`), [render scale](../specs/render-scale/spec.md).
Backlog VCH-203; closes VCH-202's sparkle item.

## Context

The owner's playtest of the slice (release, Retina window, dynamic render scale near 75%) found:

1. an outline on tree leaves when the clouds are behind them;
2. the craft's exhaust drawn behind the clouds while climbing, the clouds kilometers below it;
3. a blue trail behind the craft when it moves sideways over clouds below;
4. rain streaks turning sideways when the camera swings around.

The causes, confirmed with screenshots before and after (findings below):

- **1, 2 and 3 are the frame's order.** Since ADR 0130 the clouds were composited at the output's resolution after
  temporal AA, on the pixels whose depth said "sky". Temporal AA had already mixed the clear sky into every leaf and
  branch edge, which the composite could only patch by guessing the sky's share (ADR 0131's heuristic). Particles
  draw in the transparent stage without writing depth, so the later composite painted clouds over the exhaust
  wherever the depth said sky.
- **3 is also the clouds' own history.** Their march stops at the scene's depth; texels the craft covered held no
  cloud, and when the craft moved on, the clouds' resolve reprojected that empty history into the uncovered texels and
  kept it for about ten frames (a weight of 0.1): a trail of clear sky. Clipping to the 3x3 neighborhood could not
  catch it (the craft's empty texels are in the neighborhood).
- **4 is the streak's axis.** Streaks lie along the particle's motion relative to the camera; a chase camera swung
  around the craft moves at tens of m/s, so rain falling at 7 m/s streaked sideways.

## Decision

1. **The real-time order** (internal resolution unless said):
   opaque visibility, shading and mesh blend → the transparent stage's surfaces that write depth (water;
   `transparent_order()` below `render::transparent_order_after_sky`, 50) → **the clouds**: march (half the internal
   resolution per axis), resolve (their own history), composite into the radiance → the stage's blended features
   (particles, 100 and up), which read the composited clouds → **temporal AA**, upsampling to the output → the space
   backdrop (output) → the aurora's share of metering (output) → bloom, metering, display → overlays (the HUD).
2. **The composite, before temporal AA:** each internal pixel reads the clouds at the unjittered position its sample
   was taken at (the jitter is in `CloudGpu::jitter`), keeps geometry in front (ADR 0123's geometric test), and writes
   `clouds + (1 - opacity) × scene`. Over the sky it also writes the clouds' own motion (their distance and the wind,
   blended with the sky's by their opacity), so temporal AA reprojects clouds as clouds while the camera travels. The
   pixel's backdrop share (alpha 1 + share, ADR 0091) is multiplied by the clouds' transmittance: the stars after
   temporal AA dim behind them. ADR 0131's swap of the clear sky along silhouettes is gone: nothing to swap.
3. **The clouds' history rejects what the scene hid:** the march writes where it stopped (the texel's farthest scene
   distance); the resolve drops last frame's texel when its march stopped at less than half of this one's, and starts
   such a texel (and any texel without history) from the mean of the neighbors whose march went as far, not its one
   noisy sample. The history's two slots keep their own sizes and are read by UV, so a dynamic-resolution step keeps
   it.
4. **Particles behind clouds:** `TransparentStage::clouds` (`render::CloudLayer`: the resolved clouds and their
   distance at the march's resolution) is given to the features after the composite; a particle farther than the
   clouds' distance at its pixel fades by their opacity (a plume entering a cloud), one in front is untouched.
5. **The aurora** stays in the march (behind every cloud, in front of geometry from orbit) and is composited with the
   clouds; after temporal AA and the backdrop a small pass (`clouds: aurora share`, only while an aurora is drawn)
   takes its luminance out of the metered share (alpha), so it is still neither metered nor mesopic (ADR 0123).
6. **Streaks:** `ParticleLook::camera_motion` (0 to 1, default 1) is the share of the camera's motion a velocity
   streak counts. The weather's rain and snow set 0: they streak along their fall in the world, whatever the camera
   does; speed lines and sparks keep 1.
7. **Temporal AA no longer writes an output-sized depth** (nothing after it needs one).

## Consequences

- Leaves and branches against clouds have no outline: temporal AA resolves them against the clouds themselves. The
  exhaust is in front of clouds below it. Moving over clouds leaves no clear-sky trail. Cloud edges, which were
  composited after temporal AA one marched texel per two output pixels (a speckled, stepped edge), are now resolved by
  it too and are smooth; they are also a little softer, the march following the render scale (half of 75%).
- GPU: the march now runs at half the internal resolution (at 75%, 56% of its former rays) and the composite at the
  internal resolution: at the meadow, 2560 x 1440 at 75%, the march went from about 7 to 4-5 ms (findings,
  approximate: a shared machine).
- The clouds are filtered in time twice (their resolve, then temporal AA). ADR 0121 had kept them out of temporal AA
  for that reason (it would smear the drift); the clouds' motion vectors (decision 2) are what keeps them sharp while
  the camera moves.
- Goldens render without temporal AA and without a render scale: the composite's order changes nothing there except
  where water or particles meet clouds (none in the goldens' scenes). The clouds golden moved by a mean FLIP of 0.02
  (its first frames' texels start from their neighbors' mean, decision 3): regenerated on purpose.
- A feature that blends over the scene must return a `transparent_order()` of 50 or more to be depth-tested against
  the clouds; one that writes depth (water, glass) stays below 50, and the clouds are marched against it.

## Alternatives considered

- **Keep the composite after temporal AA and make it smarter** (ADR 0131's swap, a reactive mask, a depth-aware
  upsample of the clouds): the history still holds the clear sky (trails), and particles still need depth the stage
  does not write.
- **Particles writing depth:** soft, additive particles have no single depth; they would cut holes in the clouds.
- **The clouds before the water:** the sea would paint over the clouds between it and the camera (flying over a deck
  over the sea).
- **The march at a fixed share of the output** (half of it, as before): more rays at 75% for detail temporal AA now
  recovers anyway, and a texel would no longer cover whole internal pixels (the march's limit and the composite's
  edges assume it).
- **The space backdrop before temporal AA:** stars would be filtered in time (ADR 0091 keeps them crisp); its share is
  what temporal AA filters, and the clouds now reduce it.
