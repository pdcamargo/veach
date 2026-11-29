# 0121: Volumetric clouds in a shell around the sky's planet, from the canonical weather; the aurora in the same march

Date: 2026-11-29

## Status

Accepted. Builds phase 7 of the water, sky and weather plan ([study](../research/water-sky-weather-study.md) §5 and §8)
for VCH-186, on [0112](0112-canonical-weather.md)'s weather and [0092](0092-aerial-perspective-follows-the-air.md)'s
atmosphere. Spec: [clouds](../specs/clouds/spec.md); findings: [spikes/clouds](../research/spikes/clouds/README.md).

## Context

The owner wants clouds that look right from the ground, flying through them, above a sea of them, from orbit and from
far out in space, never a flat plane, driven by the weather so the sky darkens and thickens before rain and clear sky
stays clear, moved by the wind, with shadows on the ground, night clouds against the stars, and an aurora; Ultra
Dynamic Sky is the look reference and the owner's own flat-world sky (`/Users/patrickdiascamargo/dev/rust/gta/oss/sky`)
the technical one. Veach renders spherical bodies at any scale (ADR 0049), a raster real-time path (ADR 0039) with
temporal AA (ADR 0097) and a physical atmosphere with aerial perspective and an ambient table (ADR 0092, 0096).

## Decision

1. **One shell march around the sky's planet**, reusing the SkyFrame's planet block: the PlanetSky's, or the Sky's
   flat world as a sphere under the camera, so the engine's own scenes get the same clouds. Stable ray-shell
   intersections in camera-relative meters with heights computed without cancellation; ground, inside and above the
   layer are the owner's three cases. Noise is read in body-fixed coordinates: periodic volumes in the camera's
   position plus the drift modulo the formation period (taken in double on the CPU, so precision holds on any planet),
   aperiodic fields (coverage clusters, cirrus patches) in absolute coordinates.
2. **The owner's cloud model, scaled by s_a.** A formation field (3D, tileable, power-law clusters and cumulus cells,
   two fields crossfaded over 40 minutes) thresholded by the coverage gives each column's outline; a height profile by
   kind and by depth inside the formation gives domes, decks and towers; one read of shape noise erodes it at every
   height, detail noise makes billows on top and wisps at the base; raining bases sag; cumulonimbus get anvils. Every
   height and horizontal size is times s_a (formation period 24 km × s_a), extinction is times 1/s_a: the same cloud at
   every scale, never a pancake. Aperiodic value noise clusters the coverage (a tiled field shows its lattice from
   orbit).
3. **Lighting from Veach's atmosphere.** The brightest light the clouds see (the sun, or a moon at night) marched
   toward with eight growing steps, the next one through the cloud's depth; droplet phase (HG + Draine, 15 µm),
   multiple scattering as 1 / (1 + 0.08 τ) with a forward lobe that fades with depth (thick clouds toward the sun are
   dark with bright rims), Beer-powder away from the sun, the sky's light from the ambient table occluded by the cloud
   above (dark bases, lit tops), ground and horizon light dimmed under cover; every light through the air and past the
   planet's limb (`sky_air_toward`, `sky_disk_past`), so the terminator and sunsets come from the atmosphere. Aerial
   perspective at the clouds' opacity-weighted distance.
4. **Where in the frame.** The march runs at half resolution per axis with jittered starts and sub-pixel offsets, a
   temporal resolve reprojects by the clouds' distance and the wind with variance clipping, and the composite comes
   after temporal AA and the space backdrop, before bloom and metering (study §5.4): the clouds cover the stars and the
   aurora, and auto-exposure meters them. The scene's depth limits the march, and the composite keeps geometry in front.
5. **The clouds light the world back.** A two-level shadow map on the tangent plane at the camera's footpoint (50 km ×
   s_a near, the visible disk far) holds, per ground point, the main light's direct transmittance, the share the cloud
   diffuses, and the sky's light let through. The sky's shading reads it through the SkyFrame (`cloud_light`): the sun
   and moons are shadowed on terrain, the sea and everything shaded, and the ambient table is dimmed and fed the
   diffused sunlight, so the ground under an overcast is grey and soft. `Clouds.shadows` turns the shadows off.
6. **Weather drives it, per place.** A `CloudFrame` carries a whole-body cube map (32² a face, 3 × 3 samples a texel) and
   a 64² map around the camera of the canonical weather's cover, kind (from its type and cover: broken cover is
   cumulus, a closed deck stratus, convection towers), rain (1 - e^(-rate / 3)), storm and heights above the radius
   (the weather's above the ground or sea there; cumuliform clouds get at least 2 km × s_a of depth). The toolbox
   rebuilds them as its clock moves (10 and 2 minutes, on the job system); the wind at the clouds' height over the camera
   carries the shapes (a deterministic per-tick drift). The renderer's own extractor gives the `Clouds` component's
   weather everywhere when no module knows the weather.
7. **From far away, a 2D layer.** Above 40 to 80 times the cloud tops, each pixel reads the layer half-way up as an
   optically thick slab (two-stream reflectance, coverage as area), the formations' outlines while a pixel resolves them
   and their mean beyond; the volumetric march fades out as it fades in.
8. **The aurora in the same pass**: emission between 85 and 320 km × s_a, curtains folding along ovals around the
   magnetic poles (equatorward and wider with activity), rays, green below, red high, a violet lower edge; behind every
   cloud. The toolbox derives its data from the records (a dynamo from the body's size and spin, the star's activity from
   its temperature on an 11-year cycle, the stellar wind from the light the body gets); the `Aurora` component
   overrides.
9. **Components (ADR 0113).** `Clouds` (coverage, kind, precipitation and heights overriding the weather, density,
   shape scale, cirrus, wind, shadows, evolution, quality) and `Aurora` (intensity, activity, oval latitude, speed,
   colors), reflected and Scriptable, on any entity; the toolbox draws its bodies' weather clouds without either.

## Consequences

- Rain-bearing clouds are where the canonical weather has precipitation (clouds.AC6): particles and gameplay read the
  same channels. The drawn shapes inside a column are visual tier.
- The canonical weather's convective cells are finer than the whole-body map; the local map resolves them near the
  camera (about 3.5 km texels at s = 0.1), the 3 × 3 average hides them from orbit.
- Cost is not tuned (owner, 2026-11-29: looks first, VCH-170 later). The maps' rebuild is synchronous: a hitch every two
  minutes of the clock in flight; the march is the owner's 96 steps at a quarter of the pixels.
- Not built: rain shafts and lightning (with VCH-174's precipitation), clouds in the sea's mirror (the ocean reflects
  the clear sky dimmed by the cloud above), god rays through the aerial-perspective volume, a cloudy sky-view table, the
  checkerboard march. Night clouds against stars need a moon in view: the moon lights them as a second light.

## Alternatives considered

- **Nubis-style noise thresholded by coverage alone**: no field statistics (sizes, clusters, streets); the owner's
  formation field reads better and costs one more read.
- **A light-space shadow map** (the owner's): needs one per light and a projection per receiver; the column map along
  the main light is one texture for the ground, the sea and the ambient dimming.
- **Clouds inside the shade pass or before temporal AA**: TAA would filter twice and smear the drift; the clouds keep
  their own history (study §5.4).
- **2D cloud layers everywhere** (a cheap path for weaker GPUs): flat from below and inside; kept only for far away.
