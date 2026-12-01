# Weather

The canonical weather of every body with an atmosphere ([spec](../specs/weather/spec.md),
[ADR 0112](../adr/0112-canonical-weather.md)): wind, pressure, temperature, clouds, precipitation and its kind, dust and
ash, storms and the forecast. It is data: the toolbox computes the channels, a game decides what rain or a storm does
([ADR 0106](../adr/0106-water-and-weather-owner-decisions.md)). Wind pushes craft through flight's drag.

The weather is a pure function of the universe seed, the body and the tick. Every machine computes the same bits, so
nothing is sent or saved; any tick, past or a year ahead, is one evaluation; the forecast is the same function later.

## Reading it

**Luau**, in any app with a universe (`UniverseModule`: the slice, the planet lab, your game):

```luau
local veach = require("@veach")
local w = veach.call("weather_at", { latitude = 12.5, longitude = -40 })      -- 10 m above the ground, now
if w.storm_kind == "thunderstorm" then ... end
local f = veach.call("forecast", { latitude = 12.5, longitude = -40, count = 8, step_hours = 3 })
for _, step in f.forecast do veach.log.info(`{step.hours_ahead} h: {step.condition}`) end
```

**MCP** (`veach-planet-lab --mcp` or `veach-slice --mcp`): the same three tools with the same JSON.

**C++**:

```cpp
auto& weather = veach::services(world).get<veach::space::Weather>();
veach::space::WeatherSample s = weather.sample(body, position_body_fixed, height_above_ground, tick);
veach::space::WeatherModel::Air air = weather.air(body, position, height, tick);  // wind (with gusts) and density
```

For many points at one tick, take the model and the tick once: `auto m = weather.model(body); auto w = m->at(tick);`
then `m->sample(w, p, h)` per point (`m->cells(w)` gives all 6,144 sim cells).

## The functions

| Function | Arguments | Returns |
|---|---|---|
| `weather_at` | `body?` ("b1"; default home), `latitude?`, `longitude?` (degrees) or `position?` ([x, y, z] body-fixed m), `height?` (m above the ground, default 10), `tick?` (string; default now), `canonical?` (true: without forced weather) | `{body, tick, forced, latitude, longitude, atmosphere, condition, cell, height, wind: {speed, from_deg, east, north, vector}, wind_mean, wind_10m, gust, pressure_hpa, pressure_anomaly_hpa, temperature_c, surface_temperature_c, humidity, cloud_cover, cloud_type, cloud_base_m, cloud_top_m, precipitation_mm_h, precipitation_kind, airborne, airborne_kind, storm, storm_kind, visibility_m, air_density}` |
| `forecast` | as `weather_at` but `from_tick?` instead of `tick`, `step_hours?` (default 3), `count?` (1-240, default 8) | `{body, latitude, longitude, height, from_tick, step_ticks, forecast: [{tick, hours_ahead, condition, temperature_c, wind_speed, wind_from_deg, gust, cloud_cover, precipitation_mm_h, precipitation_kind, storm_kind, pressure_hpa, visibility_m}]}` |
| `weather_systems` | `body?`, `tick?` | `{body, tick, atmosphere, condensable, acidic, dusty, cells_per_hemisphere, hadley_edge_deg, subsolar_latitude_deg, thermal_equator_deg, systems: [{slot, kind, latitude, longitude, radius_km, radius_physical_km, wind, peak_wind, pressure_anomaly_hpa, life, storm, born_tick, dies_tick}]}` |

`wind.from_deg` is where the wind blows from, clockwise from north (meteorology's convention). `wind` includes gusts
(what a craft feels); `wind_mean` is without them; both are at `height`. Values:

- `condition`: `vacuum`, `clear`, `partly_cloudy`, `mostly_cloudy`, `overcast`, `fog`, a precipitation kind
  (`heavy_rain` at 8 mm/h and more), `dust`, `ash_fall`, or a storm kind.
- `precipitation_kind`: `none`, `rain`, `sleet`, `snow`, `acid_rain`, `methane_rain`, `methane_snow`,
  `carbon_dioxide_snow`. `precipitation_mm_h` is liquid-equivalent.
- `airborne_kind`: `none`, `dust`, `ash`; `airborne` is 0 to 1.
- `storm_kind`: `none`, `gale`, `thunderstorm`, `tropical_cyclone`, `blizzard`, `dust_storm`, `ash_storm`; `storm` is 0
  to 1.

## Forcing the weather

For creators and tests: a `WeatherOverride` on any entity forces the weather over a region or a whole body, faded in
and out over `fade` seconds of fixed steps ([ADR 0131](../adr/0131-storms-as-they-rain-forced-weather-and-the-cloud-limb.md)).

```luau
local storm = veach.spawn("storm")
storm:set(c.WeatherOverride, { condition = "thunderstorm" })                       -- everywhere, over 8 s
storm:set(c.WeatherOverride, { condition = "rain", latitude = 12, longitude = -40,
                               radius = 20000, edge = 5000 })                       -- a region (m on the ground)
storm:set(c.WeatherOverride, { coverage = 0.8 })                                    -- just a cover
storm:set(c.WeatherOverride, { enabled = false, condition = "rain" })               -- fade back to the natural weather
```

Conditions: `clear`, `partly_cloudy`, `mostly_cloudy`, `overcast`, `rain`, `heavy_rain`, `thunderstorm`, `snow`;
`coverage` (0 to 1) and `precipitation` (mm/h) override the condition's. `body` limits it to one body ("b1"). The
module writes `weight` (how much is blended in now) and `WeatherOverrideState` (the forced weather reached, eased when
the condition changes). Over MCP, `set_component` with the same fields.

It is a layer over the canonical weather, never part of it: the clouds draw it, rain and snow fall from it, and
`space::weather_effective` (the slice's readout, `weather_at`, `forecast`) reports it, with `forced` (0 to 1) in
`weather_at`'s result; `weather_at { ..., canonical = true }` gives the canonical weather alone. The canonical function
and its hashes, and the wind and air flight's drag reads, never change: a forced storm brings no gusts. In the slice,
F3 cycles clear, partly cloudy, overcast, rain, thunderstorm, snow and the natural weather.

## On the ground

Rain wets what it falls on and snow covers it ([spec](../specs/surface-weather/spec.md),
[ADR 0145](../adr/0145-weather-on-the-ground-and-in-the-storm.md)). The engine keeps one state for the place under the
camera on a `SurfaceWeather` entity (`SurfaceWeatherState`: `wetness` 0 to 1, `water_mm` standing, `snow_mm` lying as
water, what falls now), and the real-time shading applies it to every opaque surface open to the sky:

- **Wet**: rough ground, rock and bark darken and saturate by their porosity and turn glossy; smooth and metal surfaces
  take a film; leaves and blades a sheen. About 0.5 mm of rain soaks the ground (minutes of steady rain); it dries in
  one to a few hours, faster when warm.
- **Puddles** fill past that (from about 0.5 mm of standing water, full at 2 mm) on flat ground where a field of
  hollows fixed in the world lies under the water's level, with rings where drops land; they drain at 0.25 mm/h and
  more when warm.
- **Runs**: water running down steep wet faces (a hull, a rock face) in thin rivulets, in the mesh's own space.
- **Snow** lies below 1 °C and covers what faces up in drifts (1 mm of water, a centimeter, covers most of it); it
  melts at 0.2 mm/h per °C above zero (faster in rain), the melt wetting the ground.
- Nothing under a roof, a canopy or a craft (the sky occlusion's height map, 1 m of clearance).

The toolbox drives it from the weather the drawn clouds let fall on the ground under the camera, flying or not, and
sets it from the canonical weather's last twelve hours on the first step, a time skip of an hour or more and a jump
of 20 km. Forced weather is sped up by `WeatherOverride.ground_speed` (120: F3's rain soaks the ground in about five
seconds, snow covers it in about twenty). A game drives or forces it itself:

```luau
veach.spawn("ground"):set(c.SurfaceWeather, { rain = 6 })                  -- it rains on the ground (mm/h)
veach.spawn("ground"):set(c.SurfaceWeather, { wetness = 1, puddles = 0.5 }) -- the look, forced (< 0: the state's)
veach.spawn("ground"):set(c.SurfaceWeather, { snow = 1, speed = 30 })       -- snow; the state 30 times faster
```

Fields: `enabled`, the look `wetness`, `puddles`, `snow` (0 to 1; < 0: the state's), what falls `rain`, `snowfall`
(mm/h, < 0: the weather's) and `temperature` (°C, below -273: the weather's), `speed`, and the strengths `darkening`,
`ripples`, `streaks`. In C++ the seam is `SurfaceWeatherSystem::set_source`. Visual only: nothing in the simulation
reads it. Photo mode does not draw it yet.

## Fog

Fog lies in the low ground ([ADR 0150](../adr/0150-fog-is-a-layer-over-the-valley-floors-in-its-own-froxel-slices.md)):
a layer over the valley floors around the camera (and the sea), thick at the bottom and thinning in tens of meters,
broken into banks a couple of hundred meters across that are fixed on the ground, over a thin haze that reaches a few
hundred meters up. It is lit by the sun through the air above it (a glow toward a low sun) and by the sky, in the
clouds' shade, and the aerial-perspective volume carries it, so terrain, foliage, water, clouds, particles and the sky
fade into it alike. Hills stand out of it; walking uphill takes you out of it. Past a few kilometers it gives way to
its haze.

The toolbox drives how foggy it is from the hour and the air at the camera: radiation fog builds through the night,
is thickest from about 05:00 to 07:00, burns off by late morning and starts again after 17:00, scaled by the
humidity, cleared by wind above about 10 m/s, thickened by rain, and never less than the canonical weather's own fog
(`weather_at`'s `fog`, the one in its visibility). The layer's floor is the mean of the lowest quarter of the ground
over two rings (600 m and 1.4 km) around nodes 800 m apart fixed on the body, interpolated under the camera, never below
the sea. `scripts/slice_dawn_fog.luau` is the meadow at 06:30.

The engine keeps the state on a `Fog` entity (`FogState`: `amount` 0 to 1, `floor_m`), eased toward the source over
about 20 s. A game forces it or tunes it:

```luau
veach.spawn("fog"):set(c.Fog, { amount = 0.8 })                        -- a foggy morning, wherever the source says
veach.spawn("fog"):set(c.Fog, { amount = 0.6, floor_m = 0 })           -- a flat world's ground (or a body's radius + m)
veach.spawn("fog"):set(c.Fog, { enabled = false })                     -- none at all
veach.spawn("fog"):set(c.Fog, { visibility_m = 80, mist = 0.9, glow = 0.8, color = vector.create(1, 0.95, 0.9) })
```

Fields: `enabled`; `amount` (0 to 1; < 0: the source's) and `floor_m` (m above the body's radius; below -1e8: the
source's); the look at an amount of 1: `visibility_m` (200: how far one sees at the floor), `height_m` (35: e-folding
height, less when thin), `density`, `mist` (0 even, 1 banks with clear gaps), `mist_m` (180: the banks' size),
`haze`, `color` (its albedo), `glow` (forward scattering), and `speed`. The density at the floor is a² x 3.912 /
`visibility_m` with a = (amount - 0.05) / 0.95: none below 0.05 (a clear day is as before), about 1.1 km of
visibility at a morning amount of 0.45. In C++ the seam is `FogSystem::set_source`. Visual only.

## Lightning and thunder

Storms strike around the camera: see [clouds](clouds.md#storms-rain-haze-the-base-lightning). Each stroke carries a
`Thunder` (its delay at 343 m/s and loudness) for games.

## What makes it

- **Bands from rotation.** Each hemisphere has n circulation cells (Held-Hou: 3 on an Earth-like rotator, 1 on a slow
  one, up to 7 on fast ones): trade easterlies, westerlies, polar easterlies, jets aloft, pressure belts, all following
  the thermal equator (the seasons come from the rails).
- **Moving highs and lows**, and tropical cyclones where the climate is warm and wet: seeded per slot by the counter
  hash, born, drifting with the steering wind and dying in closed form. Lows turn counterclockwise in the north.
- **Climate** from the biomes' temperature and moisture fields per sim cell when the body has a planet terrain, else
  a closed form; the season, the afternoon's convection and the systems' lift on top.
- **What condenses** from the atmosphere: water (rain, sleet, snow; acid rain when CO2 is 1 % or more), methane (rain
  or snow), CO2 frost; dust on dry worlds above a wind threshold that follows the air's density; ash from a per-cell
  eruption schedule on volcanic ground.
- **Scale:** the weather map is the physical planet's (s = 0.01 shows Earth's map, with Earth's timing); winds are
  physical m/s; heights in the air follow s_a.

## Seeing it

The planet lab draws it from orbit ([biomes guide](biomes.md#the-planet-lab)):

```sh
build/debug/apps/planet-lab/veach-planet-lab --window --script scripts/planet_lab_weather.luau
```

V cycles the overlay (`all`, `wind`, `precipitation`, `pressure`, off), N and M move the weather shown 6 hours back
and ahead; or set `PlanetLab.weather` and `PlanetLab.weather_hours` over MCP. The readout (`PlanetLabReadout`) gives
the condition, wind and precipitation under the camera. Colors: wind blue (calm) to red (22 m/s and more); rain blue,
sleet light blue, snow white, acid rain lime, methane orange and peach, CO2 snow pale blue, dust tan, ash grey, storms
magenta; lows red, highs blue, tropical cyclones magenta. Screenshots: [findings](../research/weather/README.md).

## Changing it

The model is canonical (`space/src/weather.cpp`): only `veach::dmath`, `veach::hash` and + − × ÷ √. Any change moves
the committed hashes in `tests/weather_tests.cpp` ([weather.AC2]) and, through the craft's drag, the slice's: update
them on purpose, with the reason in the commit.
