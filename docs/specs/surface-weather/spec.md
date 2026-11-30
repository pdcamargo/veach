# Weather on the ground: wet surfaces, puddles, snow cover, rain splashes

**Status:** Implemented
**Area:** render, space
**Owner:** dev lead

## Summary

Rain wets what it falls on and snow covers it: a state around the camera (how wet, how much standing water, how
much snow) that the weather builds up and that goes back after it, applied by the real-time shading to every opaque
surface open to the sky; drops splash where they land and ring the puddles and the sea. Components a game drives
(`SurfaceWeather`, `WeatherSplashes`), the toolbox from its canonical weather and its forced layer. Visual tier.

## Motivation

The owner (2026-11-29, VCH-187 and VCH-189): surfaces should react to the weather as Ultra Dynamic Sky's do; a storm
on dry, bright ground does not read as a storm. F3's forced weather should show the change quickly.

## Requirements

- MUST keep a state per world (wetness 0 to 1, standing water mm, lying snow mm of water) that rain and snow build
  and that drains, dries (faster when warm) and melts (above 0 °C) after; snow that falls on warm ground melts as it
  lands. Pure and testable (`step_surface_weather`).
- MUST be driven by whoever knows the weather through a seam (`SurfaceWeatherSource`); the engine never names the
  toolbox. The toolbox's source reads the weather the drawn clouds let fall on the ground under the camera, with its
  forced layer sped up by `WeatherOverride::ground_speed` (60 by default), and on the first step, a time skip of an
  hour or a jump of 20 km sets the state from the canonical weather's last twelve hours there.
- MUST let a game force the look (`wetness`, `puddles`, `snow`) or what falls (`rain`, `snowfall`, `temperature`), slow
  or speed it (`speed`) and turn it off (`enabled`), from C++, Luau and MCP.
- MUST darken and saturate wet porous surfaces (rough dielectrics) and make them glossier, give smooth and metallic
  ones a film, give thin sheets (leaves, blades) a sheen; collect puddles on flat ground where a world-anchored field
  of hollows lies under the water's level, with rings where drops land; run water down steep wet faces; cover what
  faces up with snow in drifts as it accumulates.
- MUST leave surfaces under a roof, a canopy or a craft dry and bare (the sky occlusion's height map).
- MUST be temporally stable at any render scale: every pattern anchored in the world and band-limited by the pixel's
  footprint (no ring, run or edge finer than a few pixels), no new specular aliasing far away.
- MUST splash: `WeatherSplashes` on an emitter whose shape is `surface` spawns short-lived droplets on the surfaces the
  camera sees around it, at a rate from the rain; the sea rings where drops land.

## API sketch

```cpp
world.entity("ground").set(veach::SurfaceWeather{.rain = 6.0f});        // rain on the ground (no weather module)
world.entity("ground").set(veach::SurfaceWeather{.snow = 1.0f});        // the look, forced
const auto& s = e.get<veach::SurfaceWeatherState>();                    // wetness, water_mm, snow_mm, rain, ...
services(world).get<veach::SurfaceWeatherSystem>().set_source(std::make_shared<MySource>());
```

```luau
veach.spawn("ground"):set(c.SurfaceWeather, { wetness = 1, puddles = 0.6 })
veach.spawn("storm"):set(c.WeatherOverride, { condition = "rain", ground_speed = 120 })
```

## Acceptance criteria

- **surface_weather.AC1** — Steady rain soaks the ground within minutes (about 0.5 mm), fills puddles past that, and
  once it stops the puddles drain and the ground dries, faster when warm; one long step equals many short ones.
- **surface_weather.AC2** — Snow lies below freezing, melts above it at 0.2 mm/h per °C into wet ground, and snow
  falling on warm ground melts as it lands.
- **surface_weather.AC3** — The look of a dry, bare state is nothing (no frame); the component's forced fields replace
  the state's; `enabled = false` draws nothing.
- **surface_weather.AC4** — In the slice the toolbox sets the state from the weather's history on the first step;
  forced heavy rain soaks the ground within seconds; forced snow lies.
- **surface_weather.AC5** — On the GPU, wet ground in the open is darker and snow-covered ground brighter than dry
  ground, and ground under a roof is unchanged.
- **surface_weather.AC6** — A `surface` emitter spawns its particles on visible surfaces within its extent and none
  in the sky or beyond it; `WeatherSplashes` drives its rate from the rain and stops when it stops.

## Out of scope

- Per-place history across a region (the state is the camera's place; the ground kilometers away shares it): VCH-220.
- Snow depth displacing geometry (grass buried, footprints), frost, sand and ash settling, wet hulls in photo mode:
  VCH-220.

## Open questions

None.

## Links

- ADRs: [0143](../../adr/0143-weather-on-the-ground-and-in-the-storm.md)
- Backlog: VCH-187, VCH-189, VCH-220
- Guides: [weather](../../guides/weather.md#on-the-ground), [particles](../../guides/particles.md)
