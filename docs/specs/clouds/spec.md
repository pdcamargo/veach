# Volumetric clouds and the aurora

**Status:** Implemented (VCH-186; look round 2 VCH-190, [ADR 0123](../../adr/0123-clouds-look-round-2.md); performance in VCH-170; storms, the limb and forced weather [ADR 0131](../../adr/0131-storms-as-they-rain-forced-weather-and-the-cloud-limb.md); composited before temporal AA [ADR 0132](../../adr/0132-clouds-and-transparents-before-temporal-aa.md))
**Area:** render, space
**Owner:** dev lead

## Summary

Clouds marched in a shell around the sky's planet, from the canonical weather: cumulus, stratus, cumulonimbus and
cirrus whose coverage, kind, darkness and heights come from the weather at each place, moved by its wind, lit by the
suns, moons and sky through Veach's atmosphere, shadowing the ground and the sea, drawn from the ground, inside a cloud,
above a sea of clouds, from orbit and from far away; and the aurora in the same pass. Decisions:
[ADR 0121](../../adr/0121-volumetric-clouds-and-aurora.md), amended by [ADR 0123](../../adr/0123-clouds-look-round-2.md).

## Motivation

The owner's direction (2026-11-29, VCH-186): clouds that look right from every distance and are never a flat plane,
driven by the weather so the sky darkens and thickens before rain, per-climate looks, moved by the wind, night clouds
against the stars, cloud shadows on the ground (opt-out), an aurora; Ultra Dynamic Sky as the look reference
(`docs/research/references/clouds/uds_ref_1..6.png`), the owner's sky code and the study
([§2, §5](../../research/water-sky-weather-study.md)) for the technique.

## Requirements

- Clouds MUST be volumes in a shell around the sky's planet at any scale; heights and horizontal sizes MUST follow s_a.
- Their coverage, kind, rain and heights MUST come from the canonical weather per place when a module provides it
  (clouds.AC6): where the weather is clear no cloud is drawn; rain-bearing columns are darker, thicker and lower.
- The wind at the clouds' height MUST carry them, deterministically per tick (clouds.AC3).
- They MUST be lit by the brightest light they see and a second one, through the air and past the planet's limb, by the
  sky's ambient light occluded by the cloud above, and seen through the air in front (aerial perspective).
- They MUST cast shadows on the ground and the sea and dim the sky's light under them; `Clouds.shadows` turns the
  shadows off.
- From far away they MUST read as a layer wrapping the planet without the noise's tiling, and never alias: far pixels
  see the formations' mean over their footprint; from orbit, crisp cloud masses with the weather's systems winding
  them (cyclones, commas).
- Rain and snow particles MUST fall only under clouds drawn raining, never above their tops (clouds.AC9).
- Where the weather rains, the sky drawn over it MUST be closed: a deck under the clouds, overcast from 3 mm/h, under
  towers that keep their own cover (cumulonimbus and anvils over a nimbostratus deck from above), resolved around the
  camera (clouds.AC10). Seen from above, a deck MUST keep its cells and relief, without holes.
- The air under the clouds MUST be in their shade (grey, dim haze under an overcast); seen from above, the cloud layer
  along the limb MUST fade into the haze with no hard edge, and thin decks MUST never be skipped (no holes).
- Forced weather (`space::WeatherOverride`, [weather](../weather/spec.md)) MUST draw over the maps, blended per frame
  over its region and its fade (clouds.AC11).
- The aurora MUST glow in ovals around the magnetic poles, from data (star and body) or the `Aurora` component, and
  keep its colors: it is not metered nor shifted toward rod vision.
- Without a weather module the `Clouds` component alone MUST give clouds (the Sky's flat world included) (clouds.AC5).
- The clouds MUST be part of the image temporal AA resolves (ADR 0132): composited into the scene at its internal
  resolution after the surfaces that write depth (water) and before what blends without it (particles) and temporal
  AA, so silhouettes in front of them (leaves, the craft) have no clear-sky outline or trail and particles in front of
  them are drawn over them, particles beyond them hidden by them (clouds.AC12). The march MAY run at a reduced
  resolution with its own history; its history MUST NOT keep what geometry hid (clouds.AC13).
- Falling rain MUST haze the air under raining clouds (distant hills fade into it, a few km of visibility in heavy
  rain), and a storm's base MUST be structured (pouches, thick and thin patches), not an even grey (clouds.AC14).
- Storms MUST strike lightning around the camera from the canonical storm (and the forced layer): channels to the
  ground and flashes in the cloud that light the cloud around them and the scene (clouds.AC15), each with its
  thunder's delay and loudness as data for games (clouds.AC16). Visual tier: nothing in the simulation reads them.

## API sketch

```lua
veach.spawn("clouds"):set(c.Clouds, { coverage = 0.45, cirrus = 0.5, wind_speed = 8, wind_heading = 90 })
veach.spawn("aurora"):set(c.Aurora, { intensity = 1.5, activity = 0.6 })
```

```cpp
// A module that knows the weather: one frame per Extract (veach/render/clouds.hpp).
out.emplace<render::CloudFrame>(frame);  // cube and local maps of CloudColumn, drift, wind, scale, aurora data
```

## Acceptance criteria

- **clouds.AC1** The weather's cover, type and rain map to the clouds' kind and darkness: broken cover without
  convection is cumulus, a closed deck stratus, convection towers; rain 1 - e^(-rate / 3).
- **clouds.AC2** The weather maps' texels: the cube in the RHI's face order, faces meeting at their edges; the square
  centered on the camera's footpoint.
- **clouds.AC3** The drift is the same for the same ticks however frames fall; a jump of over an hour restarts it; the
  component's wind heading is degrees from north toward east.
- **clouds.AC4** The shadow map covers 50 km × s_a near the camera and the visible disk from altitude.
- **clouds.AC5** A Clouds component alone gives a CloudFrame with its weather everywhere; turned off, none.
- **clouds.AC6** The toolbox's local map is the canonical weather at the places the systems wind each texel's
  samples from (`space::cloud_weather_place`), 2 × 2 to 6 × 6 samples a texel of its focused square (more toward its wide rim) averaged and smoothed 1-2-1
  (cover, rain, heights above the base); where it rains there is cloud. AC2 also checks the
  focus: the warp and its inverse agree, texels at the center six times finer than even.
- **clouds.AC7** Golden `clouds_realtime.png`: scattered cumulus over the Sky's flat world toward a late sun, shadows,
  cirrus; the passes run on DX12 (WARP) without an error.
- **clouds.AC8** The weather's systems wind the clouds' weather: nothing outside a system, a turn about its center that
  is largest at the center and zero at the rim, cyclonic for its hemisphere, tighter for a tropical cyclone.
- **clouds.AC9** What falls under the clouds (`space::weather_under_clouds`) is the weather at the clouds' place,
  nothing above the drawn tops, the `Clouds` component's precipitation when it sets one, nothing when it is off.
- **clouds.AC10** Rain closes the deck drawn under the clouds (`space::cloud_drawn_cover`, the shader's rain deck:
  unchanged under a trace, overcast from 3 mm/h, clear stays clear); at the slice's storm bookmark the local map's
  texel over the camera is raining (enough to close the deck) and cumulonimbus where the camera's weather rains
  10 mm/h.
- **clouds.AC11** A `WeatherOverride` becomes a `render::CloudForcing` region in the CloudFrame (its condition's
  column, center, radius, edge and faded weight), and rain falls under a forced storm where the canonical weather is
  dry.
- **clouds.AC12** On the GPU, at 75% render scale with temporal AA, under a closed deck: the frame's graph runs the
  clouds' composite, then the particles' draws, then temporal AA; a bright particle 15 m in front of the camera shows
  over the clouds, one 3 km away beyond the deck is hidden (`tests/particles_tests.cpp`, with particles.AC10).
- **clouds.AC13** By eye, in the slice at 75% (the findings' before/after pairs): crowns against an overcast without an
  outline, standing and while the camera turns; the craft's exhaust in front of the clouds below while it climbs;
  no clear-sky trail behind the craft moving sideways over clouds.
- **clouds.AC14** By eye, in the slice at 75% (VCH-202 findings): under a forced thunderstorm at the default start the
  hills a few km away fade into the rain (and are clear with `Clouds.rain_haze = 0`); looking up at the storm
  bookmark the base shows darker and lighter patches.
- **clouds.AC15** A `Lightning` stroke draws its channel (near white) and lights the ground around it; its brightness
  is a leader, return strokes and an afterglow, nothing after it ends; the same seed gives the same channel.
- **clouds.AC16** Under a forced thunderstorm the toolbox strikes around the camera, each stroke with a `Thunder` whose
  delay is its distance over 343 m/s and whose loudness is 0 to 1; with `StormLightning.enabled = false` none strike.

## Out of scope

Clouds reflected in the sea, god rays beyond the shaded aerial-perspective volume, intra-cloud channels drawn (in-cloud
strokes only flash), performance tuning (VCH-170). Weather on the ground: [surface weather](../surface-weather/spec.md).

## Open questions

None for the owner; tuning rounds are listed in the findings.

## Links

[ADR 0121](../../adr/0121-volumetric-clouds-and-aurora.md), [guide](../../guides/clouds.md),
[findings](../../research/spikes/clouds/README.md), [weather](../weather/spec.md), [ADR 0112](../../adr/0112-canonical-weather.md),
[ADR 0143](../../adr/0143-weather-on-the-ground-and-in-the-storm.md).
