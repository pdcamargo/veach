# 0150: Fog is a layer over the valley floors, marched into its own froxel slices beside the air

Date: 2026-12-01

## Status

Accepted. Part of VCH-227 (a richer, more alive world). Builds on [0076](0076-amendments-from-sp-10.md) and
[0091](0091-space-backdrop.md) (the aerial-perspective volume), [0096](0096-ambient-light-and-occlusion.md)
(the ambient table), [0112](0112-canonical-weather.md) (the canonical weather), [0145](0145-weather-on-the-ground-and-in-the-storm.md)
(a state the engine keeps, a source the toolbox sets) and [0113](0113-features-are-reusable-components.md).
Guide: [weather](../guides/weather.md#fog). Findings: [spikes/fog](../research/spikes/fog/README.md).

## Context

The owner's playtest (2026-11-30): "No volumetric fog", and the world should look as alive as No Man's Sky's. The
sky already had height-varying air (Rayleigh, Mie, ozone) and rain haze in a froxel volume (screen cells of 16 pixels,
32 slices) that every surface, the water, the particles and the clouds read through one function
(`aerial_perspective`). That volume's slices follow each cell's ray span through the atmosphere, hundreds of
kilometers for a ray over the horizon and a few for one into the ground, crowding near the camera as w⁴: right for air
that changes over kilometers, wrong for a fog tens of meters thick. Marched into those slices, fog showed a seam at
the horizon (neighboring rays of very different spans) and a few slices for its first hundred meters, where dense
fog's transmittance falls by orders of magnitude.

Fog belongs where the ground is low (valleys, over water), at an altitude fixed in the world: never following the
camera up a hill. Nothing in the shader knows the ground's height away from the camera.

## Decision

1. **A layer over a floor.** The fog's extinction at a point is the layer's (its density at the floor times
   e^(-above / height), thinning below the floor three times more slowly, broken into banks by a two-octave value noise
   of planet-centered coordinates, a third as tall as wide, denser banks standing taller) plus a thin haze
   (e^(-above / 250 to 600 m)). The floor is one altitude for the view, chosen on the CPU and fixed in the world; the
   layer gives way to the haze between 1.5 and 5 km from the camera, where that floor stops describing the ground.
2. **Its own slices, in the same pass.** The aerial-volume pass marches each cell's ray a second time into a fog volume
   (48 slices at distance = 30 km x w³, each 4 to 24 sub-steps by its length over half a bank, never by the ray's
   direction): per slice, the optical depth so far and the mean light the fog scattered over that path. Reading depth
   linearly and taking e^(-depth) is accurate where interpolating transmittance is not. `aerial_perspective` composites
   it in front of the air; the sky's pixels read its last slice. With no fog the air's volume is exactly as before.
3. **Lit as the air is.** Each sun through the transmittance table (out of the planet's shadow) by a phase of 0.6 of a
   Cornette-Shanks lobe (`Fog::glow`) plus 1/π (standing in for the light a fog of albedo near 1 scatters many
   times), the sky's mean radiance from the ambient table, the clouds' shade, the surroundings' sky visibility; times
   `Fog::color`. No shadows of terrain or trees inside it (no shafts).
4. **A component, a state, a source.** `Fog` (Scriptable: amount and floor forced or the source's, visibility,
   height, density, mist, bank size, haze, color, glow, speed) and `FogState` (amount, floor) on any one entity,
   registered by the renderer module, eased each fixed step toward a `FogSource` on the `FogSystem` service; the
   renderer's `fog` extractor turns them into a `FogFrame`, read into the SkyFrame's fog block.
5. **The toolbox's source.** How foggy: the hour (building through the night, thickest 05:00 to 07:00, gone by 10:30,
   back from 17:00), times the humidity, cleared by wind, thickened by rain, at least the canonical weather's own fog
   (now a `WeatherSample::fog` channel, already in its visibility; not hashed). The floor: nodes 800 m apart on a
   lattice fixed on the body, each the mean of the lowest quarter of 17 ground heights around it (600 m and 1.4 km
   rings), at least the sea's level, interpolated trilinearly under the camera and cached per node.

## Consequences

- Dawn at the meadow lies in a low mist with banks along the forest; from 300 m the hollows hold fog and the hills stand
  out; noon is as before; turning the camera shows no flicker in the fog (consecutive frames, findings).
- The aerial pass costs about 0.3 ms more with fog (0.42 against 0.12 ms at the meadow at dawn, 2560 x 1440 at 75%, approximate: load 55); the fog volume is 48 slices of rgba32 per cell.
- One floor per view: a lake or valley well below the camera's floor gets a thinning mist, one well above none; a floor
  map (VCH-227 follow-up) would put each valley's own level under its fog. No light shafts through trees (the volume
  has no shadow maps) and no fog drift with the wind yet.
- Photo mode reads the same `aerial_perspective`, so it shows the fog too (unchanged reference: it is camera-space).

## Alternatives considered

- **Fog in the air's slices:** one march, but the seam at the horizon and too few near slices (tried first).
- **Per-pixel analytic height fog (exponential, closed form):** exact for a plain layer and cheap, but no banks and
  one more path every consumer would need; the volume already carries the sun, the sky and the clouds.
- **A ground-relative layer (height above the terrain under each sample):** the right shape, but the shader has no
  ground height away from the camera; the sky occlusion's height map covers 200 m.
- **Light shafts from the shadow cascades per froxel:** the cells are 16 pixels and the cascades cover the near field
  only; left for a later pass with a finer fog grid.
