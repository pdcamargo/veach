# Volumetric clouds and the aurora

**Status:** Implemented (VCH-186; look round 2 VCH-190, [ADR 0123](../../adr/0123-clouds-look-round-2.md); performance in VCH-170)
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
- The aurora MUST glow in ovals around the magnetic poles, from data (star and body) or the `Aurora` component, and
  keep its colors: it is not metered nor shifted toward rod vision.
- Without a weather module the `Clouds` component alone MUST give clouds (the Sky's flat world included) (clouds.AC5).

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
  samples from (`space::cloud_weather_place`), 3 × 3 samples a texel averaged and smoothed 1-2-1 (cover, rain, heights
  above the base); where it rains there is cloud.
- **clouds.AC7** Golden `clouds_realtime.png`: scattered cumulus over the Sky's flat world toward a late sun, shadows,
  cirrus; the passes run on DX12 (WARP) without an error.
- **clouds.AC8** The weather's systems wind the clouds' weather: nothing outside a system, a turn about its center that
  is largest at the center and zero at the rim, cyclonic for its hemisphere, tighter for a tropical cyclone.
- **clouds.AC9** What falls under the clouds (`space::weather_under_clouds`) is the weather at the clouds' place,
  nothing above the drawn tops, the `Clouds` component's precipitation when it sets one, nothing when it is off.

## Out of scope

Lightning, clouds reflected in the sea, god rays,
weather-reactive surfaces (VCH-187), performance tuning (VCH-170).

## Open questions

None for the owner; tuning rounds are listed in the findings.

## Links

[ADR 0121](../../adr/0121-volumetric-clouds-and-aurora.md), [guide](../../guides/clouds.md),
[findings](../../research/spikes/clouds/README.md), [weather](../weather/spec.md), [ADR 0112](../../adr/0112-canonical-weather.md).
