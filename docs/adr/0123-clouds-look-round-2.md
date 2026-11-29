# 0123: The clouds' look, round 2: weather wound by its systems, filtered far clouds, octave lighting, the aurora apart

Date: 2026-11-29

## Status

Accepted. Amends [0121](0121-volumetric-clouds-and-aurora.md) decisions 3, 4, 6, 7 and 8 for VCH-190. Spec:
[clouds](../specs/clouds/spec.md); findings: [spikes/clouds](../research/spikes/clouds/README.md#round-2-vch-190).

## Context

The dev lead's review of round 1 against the owner's Ultra Dynamic Sky references: from orbit the clouds were blocky,
pixelated white patches with no structure; from the ground cartoon puffs with bases as bright as their tops, flat grey
decks before rain, no towers with anvils; the aurora greyed by the mesopic shift; rain particles unrelated to the
drawn clouds. The causes, found by measurement: the composite's depth test dropped clouds over the sea pixel by pixel
when seen from above (their opacity-weighted distance is a few percent short of the sea's), far pixels point-sampled
the formations and the weather's convective cells (aliasing), far clouds were thinner than a march step, the weather's
cloud shields are round bumps, and the multiple-scattering term kept cloud interiors nearly as bright as their tops.

## Decision

1. **The weather is wound by its systems (visual tier).** The clouds over a place show the canonical weather from up
   the nearest systems' spirals (`space::cloud_weather_place`): each low turns the places around it about its center,
   most at the center and nothing at its rim, cyclonically for its hemisphere (tropical cyclones tighter), highs gently
   the other way. A round shield becomes a comma, bands become arms. The maps carry the displacement as each column's
   flow so the clouds' texture winds with the cover. The rain and snow particles read the same place
   (`space::weather_under_clouds`): they fall only under clouds drawn raining, never above their tops, and follow the
   `Clouds` component's overrides. Gameplay and the forecast read the weather where it is.
2. **Maps without aliasing.** The whole-body map is 64² a face (2 × 2 samples a texel), the local map 3 × 3 samples a
   texel; both are smoothed 1-2-1. The ground under a texel is queried once.
3. **The cover's structure.** Octaves of a smooth tileable field, at incommensurate turned scales from the formations'
   period up to the body's radius, modulate the cover by at most its distance from clear and from closed (clear stays
   clear, a deck stays closed, the mean holds); raining columns stay closed.
4. **Filtered far clouds.** The formations get mips; the volumetric density and the 2D layer both read them at the
   pixel's footprint, fade the erosion noise past its cells and, unresolved, hold a slab as thick as their cover says.
   The 2D layer starts at 6 times the tops (was 40): it thresholds the structure by the cover into crisp masses whose
   softness is what the pixel does not resolve, shades their relief toward the light (stronger the lower the sun), and
   varies their optical depth so decks have texture. Its mid-height follows each column's own base. The shadow map's
   far level reads the same layer where its texels are wider than the formations.
5. **The composite's occlusion is geometric.** Geometry hides the clouds where it is nearer than the ray's entry into
   the cloud layer, or well in front of the clouds' own distance inside it (distances read texel by texel).
6. **Lighting in octaves.** Multiple scattering as Wrenninge's octaves (weights 0.75ⁿ, extinction 0.3ⁿ, lobes tending
   to isotropic) replaces 1 / (1 + 0.08 τ): deep inside a cloud only the weak orders arrive, so bases and far sides are
   lit by the sky (blue-grey) while thin edges toward the light glow; a thick top seen from above still reflects about
   three quarters. The sky's light is occluded more by the cloud above; the powder darkening is milder.
7. **Storms.** Cumulonimbus cells are 2.6 times wider than cumulus, their strong cells reach the layer's top, anvils
   spread downwind wider than the towers at 75 to 100 % of the depth. Rain shafts hang under raining columns, from the
   drawn cloud's base (upwind by the fall's drift) to the ground, streaked, grey in the clouds' shade.
8. **The aurora apart.** Thin curtains folded at three scales with rays, a ragged lower edge with a pink fringe, little
   red. Its luminance travels beside the clouds' (the distance texture's second channel): it is neither metered by
   auto-exposure nor shifted by mesopic vision, like the stars behind it.

## Consequences

- AC6 changes meaning: the local map is the weather at the swirled places, averaged and smoothed (the test rebuilds
  that). AC8 and AC9 are new. The clouds golden moved.
- The whole-body map costs four times the weather samples (about 25 ms on the job system on an idle M5 Max, more under
  load; approximate, looks first): still a hitch every 10 minutes of the clock until the rebuild moves to the
  background (VCH-190 follow-up).
- The far layer is cheaper than the march from 6 times the tops up; the octave lighting and the aurora's 48 steps
  cost more near the ground (not measured; VCH-170).
- Rain where the weather has it but the drawn clouds do not (the swirl moved it) is not drawn and no particles fall:
  visuals agree with each other, not with gameplay's point queries.

## Alternatives considered

- **Swirling only the noise, not the weather**: round shields stay round from orbit; the comma and arms come from the
  cover itself.
- **Adding fronts and spiral bands as extra cover**: draws cloud where the weather is clear; winding what is there
  keeps "clear stays clear".
- **A separate texture for the aurora's luminance**: the distance texture had three free channels.
- **The weather systems on the GPU, evaluated per sample**: thirty systems per march step; baking the flow into the
  maps costs nothing per pixel.
