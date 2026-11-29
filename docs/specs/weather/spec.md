# The canonical weather: wind, precipitation, storms and the forecast on every body with air

**Status:** Implemented (phase 1 of VCH-154)
**Area:** space, script, runtime, apps
**Owner:** dev lead (the owner decided weather is data, [ADR 0106](../../adr/0106-water-and-weather-owner-decisions.md))

## Summary

Every body with an atmosphere has weather: prevailing winds from its rotation, moving highs and lows (and tropical
cyclones on warm wet worlds), clouds, precipitation of the kind its air allows (rain, snow, acid or methane rain, CO2
frost), dust and ash, storms and a forecast. The weather is a canonical clock function of the universe seed, the body
and the tick, so every machine and every server computes the same bits without syncing state, and any tick, a year
ahead included, is one evaluation. The toolbox exposes the channels; games decide what they do. Wind pushes craft:
flight's drag reads it. Agents and scripts read the same channels through the same three functions.

## Motivation

The owner asked for believable planets with weather (VCH-154) and decided its shape (ADR 0106): weather is data, wind
on flight and sails is built in. The study of the owner's weather code
([water-sky-weather-study](../../research/water-sky-weather-study.md) §3, §5, §8) puts the canonical weather core first:
the sea state (VCH-155), clouds and precipitation visuals and the forecast all hang off it. ADR 0057 already names
weather a clock function.

## Requirements

- The weather of a body MUST be a pure function of the universe seed, the body's records and the universe tick:
  `veach::dmath`, `veach::hash` and + − × ÷ √ only (ADR 0043, 0044), the same bits on macOS arm64 and Windows x64.
- Evaluating tick N directly MUST give the same channels as reaching it tick by tick (catch-up, ADR 0057); the
  forecast MUST be the same function at future ticks.
- Prevailing winds MUST come from the body's rotation and air: circulation cells per hemisphere from the Held-Hou
  width of the Hadley cell (one on slow rotators), surface winds alternating easterly and westerly from the equator,
  trade winds toward the equator, jets aloft at the cells' edges, the bands following the thermal equator (seasons).
- Moving systems MUST be seeded by the counter hash per slot and generation and move in closed form along their band;
  lows MUST turn counterclockwise in the north and clockwise in the south (highs the other way), with friction turning
  surface winds into lows and out of highs.
- The wind MUST be defined at any body-fixed point and height: a log profile below 10 m, the boundary layer, the jet
  at the tropopause, nothing above the atmosphere's top, gusts from value noise in space and tick.
- Precipitation's kind MUST follow what condenses on the body and the temperature: water as rain, sleet or snow (acid
  rain under CO2-rich air), methane as rain or snow, CO2 frost; dry worlds MUST lift dust above a wind threshold that
  follows air density, volcanic ground MUST throw ash on a per-cell eruption schedule.
- Storms MUST be thresholds on those channels (gale by the wind's push, thunderstorm, tropical cyclone, blizzard, dust
  storm, ash storm).
- Flight MUST apply drag ½ρ|v − w|²C_dA against the canonical wind; the slice MUST stay deterministic (recorded and
  replayed landings), its committed hashes changed on purpose.
- MCP and Luau MUST expose `weather_at`, `forecast` and `weather_systems` with the same arguments and results.
- A creator or a test MUST be able to force the weather over a region or a whole body (`WeatherOverride`: a
  condition, coverage, precipitation), faded in and out deterministically per fixed step; it is a visual and gameplay
  layer over the canonical weather, never part of it (weather.AC12, [ADR 0129](../../adr/0129-storms-as-they-rain-forced-weather-and-the-cloud-limb.md)):
  the canonical function, its hashes and the wind and air flight reads are untouched. `weather_at` and `forecast` report
  the forced weather (with `forced`, 0 to 1) unless asked `canonical: true`.
- The planet lab SHOULD draw the weather over the planet so it can be read from orbit.

## API sketch

```cpp
// space/include/veach/space/weather.hpp (canonical)
auto model = WeatherModel::make(system, body, closed_form_climate(*system, system->bodies[body]));
WeatherTick w = model->at(tick);                          // the systems and the sun at a tick
WeatherSample s = model->sample(w, position, height);     // every channel at a body-fixed point
WeatherModel::Air a = model->air(w, position, height);    // wind (with gusts) and density: what flight reads
std::vector<WeatherSample> f = model->forecast(position, height, from, step, count);

// space/include/veach/space/weather_module.hpp (UniverseModule imports it)
auto& weather = veach::services(world).get<veach::space::Weather>();   // models per body, the terrain's climate
// space/include/veach/space/flight.hpp
math::dvec3 drag = drag_force(params, air.density, velocity, air.wind);
```

```luau
local w = veach.call("weather_at", { latitude = 12.5, longitude = -40 })   -- any app with a universe
print(w.condition, w.wind.speed, w.wind.from_deg, w.precipitation_kind)
local f = veach.call("forecast", { latitude = 12.5, longitude = -40, count = 8, step_hours = 3 })
veach.spawn("storm"):set(c.WeatherOverride, { condition = "thunderstorm", radius = 30000, latitude = 12.5,
                                              longitude = -40 })   -- forced weather (a visual and gameplay layer)
```

MCP: the same three names, the same JSON ([guide](../../guides/weather.md)).

## Acceptance criteria

- **weather.AC1** — The 6,144 sim cells tile the sphere (every center maps back to its cell, six faces at level 5) and
  the four-cell blend is continuous across face edges.
- **weather.AC2** — Committed hashes of the systems and the channels at three ticks, for a water world at s = 0.01 and
  1, a thin CO2 world and a methane world, checked on the macOS gate and Windows CI.
- **weather.AC3** — A tick reached step by step over ten minutes equals the same tick evaluated alone by a fresh
  model; a year ahead is one evaluation, whatever was asked before.
- **weather.AC4** — The forecast at each step is bit for bit the weather at that tick.
- **weather.AC5** — Each body's cell count follows the Held-Hou rule; with the systems removed, surface winds
  alternate easterly and westerly by cell in both hemispheres, the trades blow toward the equator, and a 12-hour
  rotator has more bands than a 48-hour one.
- **weather.AC6** — A low circulates counterclockwise in the north and clockwise in the south (highs the other way);
  surface flow crosses into lows and out of highs; their pressure anomalies have the right sign.
- **weather.AC7** — Water worlds get rain, sleet and snow only; methane worlds methane rain or snow; a thin cold CO2
  world CO2 snow and dust; the water world with 5 % CO2 acid rain; volcanic cells ash; an airless body vacuum.
- **weather.AC8** — A tropical cyclone's core is a tropical-cyclone storm with heavy rain; over a month every gale,
  thunderstorm and blizzard meets its threshold.
- **weather.AC9** — Drag is zero in vacuum and when drifting with the air, ½ρv²C_dA hovering in wind; the air flight
  reads is the sample's wind and density, and none above the atmosphere's top.
- **weather.AC10** — Cost: every cell of a planet at one tick, measured and printed (debug build: about 36 ms for
  6,144 cells, 7 µs for flight's air sample, 0.08 ms for a tick's systems).
- **weather.AC11** — `weather_at`, `forecast` and `weather_systems` answer over MCP on a live slice; `veach.call`
  returns the same values in Luau; an unknown name fails with a did-you-mean.
- **weather.AC12** — A `WeatherOverride` fades in over its fade in fixed steps (half way at half of it), forces its
  condition (a thunderstorm: closed cover, 16 mm/h, the storm), leaves the wind, pressure and air density bit for bit
  canonical; `weather_at` reports it with `forced` = 1 and the canonical weather with `canonical: true`; the forecast
  holds it; a region forces inside, blends over its edge, leaves outside alone; snow cools the readout below -3 °C;
  turned off it fades out and nothing is forced.
- The slice's landing and dig hashes ([slice.AC5], [slice.AC6]) were changed on purpose: the craft feels the wind.

## Out of scope

- Clouds, rain, snow and dust as visuals (VCH-154 phases 7 and 8), wet and snowy ground, lightning (strike times are
  canonical but not generated yet).
- Overrides replicated as server state (a director forcing weather for every client): VCH-171. The local override
  (`WeatherOverride`) is built.
- The sea state from the wind and swell (VCH-155), sails (no sailing craft yet).
- Condensables from the generation stages (today a classifier from the atmosphere kind), weather from the biome data
  (a planet type's own weather rules): VCH-172.
- Default gameplay effects of precipitation and storms (ADR 0106: games decide).

## Open questions

None.

## Links

- ADRs: [0112](../../adr/0112-canonical-weather.md), [0106](../../adr/0106-water-and-weather-owner-decisions.md),
  [0057](../../adr/0057-simulation-lod.md), [0043](../../adr/0043-determinism-tiers-and-strict-floating-point.md),
  [0044](../../adr/0044-counter-based-hash-randomness.md), [0059](../../adr/0059-gravity-flight-travel.md)
- Backlog: VCH-154 (phase 1), VCH-171, VCH-172
- Guides: [weather](../../guides/weather.md), [Luau API](../../guides/luau-api.md)
- Findings: [docs/research/weather/README.md](../../research/weather/README.md)
