# 0131: Storms drawn as they rain, forced weather over the canonical one, the clouds' limb and the air in their shade

Date: 2026-11-29

## Status

Accepted. Amends [0121](0121-volumetric-clouds-and-aurora.md) decisions 3, 6 and 7 and
[0123](0123-clouds-look-round-2.md) decisions 1 and 4; builds VCH-171's local half (the weather's overrides, ADR
[0112](0112-canonical-weather.md)). Specs: [clouds](../specs/clouds/spec.md) (`clouds.AC10`, `clouds.AC11`),
[weather](../specs/weather/spec.md) (`weather.AC12`). Findings:
[spikes/clouds](../research/spikes/clouds/README.md#round-3-the-playtests-storm-the-limb-and-forced-weather).

## Context

The owner's playtest of the slice (2026-11-29) found three things. Climbing through 21 km at s = 0.1, a hard, solid
line ran along the horizon, and the clouds seen from above were dotted with holes. The storm bookmark read
"thunderstorm 10.2 mm/h" under bright cumulus with blue gaps. And there was no way to pick the weather.

The causes, measured:

- **The line** is the cloud layer seen edge-on: rays passing just over the ground's horizon cross a hundred km of
  cloud near their lowest point, all with tops at one height, so the layer ended in a hard edge above the planet's
  rim; and the aerial-perspective volume, whose cells are a screen cell wide, mixes rays that meet the ground with rays
  that pass over it there, so those clouds came out nearly unveiled (white, where the air should redden and dim them).
  Without clouds the limb's gradient to black is smooth.
- **The holes** are thin decks skipped by the march: away from the eye its empty strides were up to 2.5 times
  0.8 % of the distance (480 m at 24 km), longer than a stratus deck a hundred meters deep is along the ray.
- **The storm**: the canonical weather's thunderstorm cells are a few km wide at s = 0.1 (its convection lattice is
  40 km on the physical planet), its cover there only 0.8 of the convection (0.68 at the bookmark). The map around the
  camera had 4.4 km texels on the ground (three times the clouds' horizon over 64 texels), averaged 3 × 3 samples and
  smoothed: over the camera it said cover 0.57, rain 0.23, kind 0.6 (cumulus) where the camera's weather said 10 mm/h.
  Also: the air under the clouds scattered full sunlight (the haze stayed bright blue under an overcast), the shadow
  map's 20 steps over the whole layer skipped thin decks (the sun shone on the ground under a raining deck), and long
  rays under a deck ran out of steps before reaching it (the clear sky showed between the hills and the overcast).

## Decision

1. **Where it rains the sky over it is closed** (visual tier, `space::cloud_drawn_cover`): from 0.3 mm/h, overcast
   from 3 mm/h. The renderer draws the closure as a deck under the clouds (`rain_deck` in `clouds.slang`: from the
   sagging base through the lower fifth to third of the column, textured underneath), while the towers above keep the
   weather's own cover. From the ground the base is dark and closed; from above, cumulonimbus towers and lumpy anvils
   stand over a nimbostratus deck. (A first version closed the maps' cover itself: from above every raining region
   became one flat slab.)
2. **The map around the camera is focused**: 128² texels that crowd toward the camera (a rational warp,
   `render::cloud_square_warp`, six times finer than even at the center: about 370 m on the ground at s = 0.1,
   13 km at the rim), 2 × 2 samples a texel, rebuilt once the camera is 3 % of its side from its center. It still
   reaches three times the clouds' horizon; the storms around the camera are resolved. Its wide rim texels take
   more samples (up to 6 × 6), and a low's core turns almost as one (`space::cloud_weather_place`: the turn falls as
   (1 - r²)², flat at the center): resolved, the old turn wound the cover into tight rings around each low.
3. **The air under the clouds is in their shade**: the aerial-perspective volume scatters, below the layer's tops,
   what the clouds let through of the main light (direct, diffused and the sky's share, from the shadow map). The haze
   under an overcast or a storm is grey and dim; it is the first step of god rays.
4. **The clouds' limb**: seen far toward the horizon from above the clouds, the layer's silhouette past the rim is
   soft (a ray meets cloud the more often the lower it passes, from the bases to the highest tops; a slab too far to
   resolve thins toward its top); the clouds just short of the rim, under the limb's glow at a grazing angle, fade
   into it (to a quarter at the ground's horizon); and the air in front of far clouds is marched per pixel instead of
   read from the volume. Clouds along the limb redden and dim into the haze, as the sky above them does: measured at
   31 km, the band's rise into the sky spreads over twice the rows and ends below the limb's own brightness.
5. **The march never skips a deck, and keeps its sampling**: main's steps (long far from the eye, the first sample in
   a cloud landing at some depth inside it, which is what gives a deck from above its cells and relief), with one
   addition: an empty step that would carry the ray down through a whole thin deck lands in its middle instead
   (jittered by the pixel's offset), so decks show no holes. It stops at the farthest of the full-resolution pixels
   a texel covers (no clear sky leaking along silhouettes); a ray that runs out of steps inside the layer holds the
   column's share of cloud for the rest of its way. The shadow map marches only through the clouds of the columns its
   path crosses, 32 steps. (A first version bounded every step by the thinnest deck: it found each surface exactly
   and drew decks from above as flat white sheets; a view extinction that saturated at a diffusion depth brought some
   relief back but greyed them. Both are gone.)
6. **Storms from above**: far away, cumulonimbus tops follow the formations at a third of their frequency (towers and
   overshooting tops), anvils keep a texture a few km across and merge into one shield over a raining storm.
7. **Silhouettes under clouds**: temporal AA resolves edges and foliage against the clear sky before the clouds are
   composited; the composite replaces that sky's share (the sky pixels among the neighbors, or the pixel's brightness
   against the clear sky in front of a cloudy one) with the clouds, never removing more than the pixel holds.
8. **Forced weather** (`space::WeatherOverride`, VCH-171's local half): a component on any entity picks a condition
   (clear, partly or mostly cloudy, overcast, rain, heavy rain, thunderstorm, snow), a coverage and a precipitation, over
   a region (center, radius, edge) or a whole body, faded in and out over seconds of fixed steps (deterministic, warp
   independent; `WeatherOverrideState` eases a change of condition). It is a **layer over the canonical weather**:
   `space::weather_effective` (the readouts, `weather_at`, `forecast`, the rain and snow) applies it to clouds,
   precipitation and what falls, the storm, humidity and visibility; the canonical function, its hashes, and the wind
   and air flight's drag reads are untouched. The clouds get it as `render::CloudForcing` regions blended by the
   renderer per frame (smooth fades without rebuilding maps). `weather_at` reports `forced` (0 to 1) and takes
   `canonical: true`. The slice cycles it with F3 and shows a forecast line.

## Consequences

- The clouds golden moved (the haze under the clouds is shaded, cloud edges and bases are seen a little deeper);
  regenerated on purpose.
- The local map costs about 65,000 weather samples per rebuild (was 37,000), on the background jobs (ADR 0126), and is
  rebuilt more often while flying (every 3 % of its side). The march takes more steps near decks; the air is marched
  per pixel for far clouds seen from above, the aerial volume reads the shadow map per slice. Not measured (looks
  first; VCH-170).
- Overrides are world state, not replicated yet: the server's half of VCH-171 (a director forcing weather for every
  client) is left. Gameplay that reads `weather_effective` sees the forced weather; flight still feels the canonical
  wind, so a forced storm brings no gusts.
- The canonical weather's thunderstorm cover stays 0.8 of its convection; only the drawn sky closes over rain.

## Alternatives considered

- **Raising the canonical weather's cover where it rains**: moves the committed hashes (weather.AC2) and the
  forecast for a visual problem; the drawn cover is the clouds' business.
- **A third, finer weather map around the camera**: two more textures and a third blend in every column lookup; one
  focused map does the same.
- **Overrides baked into the weather maps**: a fade needs a map rebuild every frame; the renderer blends a region in
  a loop of at most four instead.
- **A brighter, wider limb (more Rayleigh at the top)**: the limb's gradient without clouds already fades smoothly; the
  line was the clouds'.
