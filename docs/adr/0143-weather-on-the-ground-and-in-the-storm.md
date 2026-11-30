# 0143: Weather on the ground and in the storm: a ground state the shading applies, splashes on what the camera sees

Date: 2026-11-30

## Status

Accepted. Builds VCH-187 (surfaces that react to the weather) and VCH-189 (rain hitting surfaces) on
[0112](0112-canonical-weather.md)'s weather and [0131](0131-storms-as-they-rain-forced-weather-and-the-cloud-limb.md)'s
forced layer; uses [0101](0101-large-scale-sky-occlusion.md)'s height map and [0119](0119-particles.md)'s particles.
Spec: [surface weather](../specs/surface-weather/spec.md).

## Context

The owner wants surfaces to answer the weather as Ultra Dynamic Sky's do: ground darkening and pooling under rain,
snow building up on what faces up, splashes where drops land, and forced weather (F3) showing the change quickly. The
real-time renderer is a visibility buffer with binned shading ([0093](0093-gpu-driven-core.md)): every opaque pixel's
material is evaluated in one compute pass, which has the sky's frame (SkyFrame) and the sky occlusion's height map.
The weather is canonical and closed-form in the tick; the forced layer is state faded in fixed steps.

## Decision

1. **A ground state, not a material feature.** One state per world (wetness, standing water, lying snow, what falls)
   on a `SurfaceWeather` entity (`SurfaceWeatherState`), moved each fixed step by a pure model
   (`step_surface_weather`: soak at 0.5 mm, pool beyond it, drain and dry by temperature, snow below 1 °C, melt by
   degree-hours). The engine owns it; what falls comes through a seam (`SurfaceWeatherSource` on the
   `SurfaceWeatherSystem` service) or the component's own fields. The toolbox's source samples the weather the drawn
   clouds let fall on the ground under the camera, with the forced layer sped up by `WeatherOverride::ground_speed`,
   and on the first step, an hour's time skip or a 20 km jump returns the state the canonical weather's last twelve
   hours left there (48 samples): a bookmark starts wet where it rained.
2. **The shading applies it after the material**, in the binned shading pass, for every material kind
   (`veach/surface_weather.slang`): porosity from roughness and metalness decides darkening and gloss, thin sheets
   (double-sided and transmissive) take a sheen, a periodic world-anchored 3D field of hollows under a water level
   makes puddles on flat ground with rings, rivulets run down steep wet faces in the mesh's own space, snow covers by
   the up-facing of the normals plus a drift field. Its block rides in the SkyFrame (96 bytes). Exposure to the sky is
   read from the sky occlusion's height map (its highest surfaces, now in SkyOcclusionFrame): under a roof, a canopy
   or a craft nothing is wet or white.
3. **Stability first**: patterns anchored in the world through render space's origin wrapped by 4,200 m (every
   lattice divides it), animated by the world's fixed-step time wrapped by 600 s (every cycle divides it), rings and
   runs faded before their features are three pixels apart, puddle edges at least a few pixels soft, a roughness
   floor on wet surfaces with the pixel's footprint so no film glints off detail no pixel resolves.

## Consequences

- Every opaque material gets the weather with no change to it; a material cannot yet say it is porous (a stone and a
  soil of equal roughness darken alike) or opt out (an interior under an open sky gets wet: `SealedInterior` does not
  stop it). Photo mode does not draw it.
- One state for the camera's place: the ground kilometers away shares it (from the air a dry valley next to a storm
  is as wet as the ground under the camera). Its error is hidden by aerial perspective near the ground.
- The SkyFrame grew from 928 to 1,024 bytes; SkyOcclusionFrame keeps 160 (the heights handle took padding).
- The shade pass costs a few hundred ALU per pixel where it is wet or white and nothing where it is dry (the block is
  off when the state is dry and bare). Not measured on an idle machine (VCH-170).

## Alternatives considered

- **A per-material hook (`evalWeather` in IMaterial)**: every material would have to opt in, the terrain's six layers
  included; the post-material pass gives every surface the weather today, and a per-material porosity can be added
  later as a material record field.
- **A wetness map around the camera from each place's history** (a texture of states): the right answer for flights
  over weather fronts, at the cost of many weather samples per texel per step; a single state answers the ground the
  camera stands on, which is where it shows (VCH-220).
- **Exposure from the sky occlusion's ratios** (how much sky a pixel sees): walls in a canyon dim the sky but not the
  rain; the height map says what is overhead.
