# 0145: Weather on the ground and in the storm: a ground state the shading applies, splashes on what the camera sees, rain haze and lightning

Date: 2026-11-30

## Status

Accepted. Builds VCH-187 (surfaces that react to the weather), VCH-189 (rain hitting surfaces) and VCH-202's storm
leftovers (rain haze, a structured base, lightning) on
[0112](0112-canonical-weather.md)'s weather and [0131](0131-storms-as-they-rain-forced-weather-and-the-cloud-limb.md)'s
forced layer; uses [0101](0101-large-scale-sky-occlusion.md)'s height map and [0119](0119-particles.md)'s particles.
Specs: [surface weather](../specs/surface-weather/spec.md), [clouds](../specs/clouds/spec.md) (`clouds.AC14` to
`clouds.AC16`). Findings: [spikes/weather-ground](../research/spikes/weather-ground/README.md).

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

4. **Splashes are particles born on what the camera sees.** `ParticleShape::surface`: a point of the emitter's box
   carried along the camera's ray onto this frame's depth, kept if it lands facing up inside the box (a few percent
   around a chase camera; the rest die the frame they are born). The toolbox's `WeatherSplashes` drives one from the
   rain under the clouds; puddles and the sea get rings in their shading (the same lattices).
5. **Rain hazes the air** in the aerial-perspective volume: an extinction from the rain each column carries (the cloud
   shadow map's fourth channel), 0.4 x (mm/h)^0.6 per km, in-scattering the air's own light in grey, under the layer.
   The clouds' rain shafts stop scaling their opacity by 1 / s_a (at small scales they closed the sky over the
   camera into an even grey): the haze is the visibility, the shafts the curtains. A storm's rain deck hangs pouches
   and varies in thickness (light comes through its thin patches).
6. **Lightning is an engine component, struck by the toolbox.** `veach::Lightning` on an entity (aged and removed by
   the renderer module), drawn as additive streaks with the particles (a midpoint-displaced channel with branches, a
   core and a glow at least a few pixels wide, seen through a share of the cloud and rain in front as its glow
   would be), its brightest flash in the SkyFrame lighting the clouds' march from inside and the shading. The toolbox
   (`StormLightning`) strikes each 2 km cell around the camera each half second by a counter hash of the cell and
   the slot, with a chance from the storm the drawn clouds have there, and gives every stroke a `Thunder` (delay at
   343 m/s, loudness) for games. Visual tier, replayable (the same run strikes the same).

## Consequences

- Every opaque material gets the weather with no change to it; a material cannot yet say it is porous (a stone and a
  soil of equal roughness darken alike) or opt out (an interior under an open sky gets wet: `SealedInterior` does not
  stop it). Photo mode does not draw it.
- One state for the camera's place: the ground kilometers away shares it (from the air a dry valley next to a storm
  is as wet as the ground under the camera). Its error is hidden by aerial perspective near the ground.
- The SkyFrame grew from 928 to 1,024 bytes; SkyOcclusionFrame keeps 160 (the heights handle took padding).
- In heavy rain distant bolts are dim, as they are: the rain hides them (a third of their light comes through).
  A flash's light is 3e10 cd at its peak, so a daytime storm visibly brightens; at night it lights the land.
- Not found in this round: the rings with darker centres around storm cells seen from 15 to 40 km up. They are not in
  the weather maps' cover (`VEACH_CLOUDS_DEBUG=cover` shows clean blobs), nor the far layer's relief shading, nor the
  anvils' erosion (each taken out on its own: the rings stayed); the volumetric march's tops are the next suspect
  (VCH-221).
- The shade pass costs a few hundred ALU per pixel where it is wet or white and nothing where it is dry (the block is
  off when the state is dry and bare). Not measured on an idle machine (VCH-170).

## Alternatives considered

- **A per-material hook (`evalWeather` in IMaterial)**: every material would have to opt in, the terrain's six layers
  included; the post-material pass gives every surface the weather today, and a per-material porosity can be added
  later as a material record field.
- **A wetness map around the camera from each place's history** (a texture of states): the right answer for flights
  over weather fronts, at the cost of many weather samples per texel per step; a single state answers the ground the
  camera stands on, which is where it shows (VCH-221).
- **Exposure from the sky occlusion's ratios** (how much sky a pixel sees): walls in a canyon dim the sky but not the
  rain; the height map says what is overhead.
- **Splashes from the sky occlusion's height map** (the highest surface from above, where rain really lands, seen or
  not): the particles feature would need the map and its frame, which the realtime renderer owns; the depth buffer
  holds what is seen, which is where a splash shows.
- **Lightning as its own render feature** (a pipeline of its own for the channel): the particles already draw
  additive streaks lit by nothing, depth-tested, behind the clouds by their opacity and through the air.
- **Scud** (torn fragments under the base): tried; at small scales its band reached the ground and drew blocks of fog
  along the map's texels. Left for the clouds' next round.
