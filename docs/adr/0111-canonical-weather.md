# 0111: The weather is a canonical clock function of the seed, the body and the tick

Date: 2026-11-28

## Status

Accepted. Implements [0106](0106-water-and-weather-owner-decisions.md) decision 3 (weather is data, wind on flight is
built in) and [0057](0057-simulation-lod.md)'s "weather is a clock function". Spec:
[weather](../specs/weather/spec.md), backlog VCH-154 (phase 1). Study:
[water-sky-weather-study](../research/water-sky-weather-study.md) §5 and §8.

## Context

Flight, the sea state (VCH-155), clouds and precipitation visuals, AI and a forecast all need the same wind and the
same weather, on every machine, at any tick, for any body with air, at every scale. The owner's flat-world weather
(`weather/src/climate.rs`) is a pure function of seed and time for one place; a planet needs space as well, and the
universe needs it on Mac and Windows alike without sending it (ADR 0043, 0056).

## Decision

1. **A pure function, no state.** `WeatherModel::at(tick)` gives the body's moving systems and its sun at a tick;
   `sample(at(tick), position, height)` gives every channel. Built on `veach::dmath`, `veach::hash` and + − × ÷ √
   (canonical files, committed hashes). Catch-up is evaluating the tick; the forecast is evaluating future ticks. The
   only state a later phase adds is overrides (replicated, VCH-169).
2. **Continuous in space; cells for means and records.** Winds and pressure are continuous functions of the
   position (compact bumps on the unit sphere, no cell edges). The sim cells of ADR 0057 (cube sphere, level 5, 6,144
   per body, gnomonic, SP-07's face layout, `space/sim_cells.hpp`) hold the climate means and the eruption schedule,
   read with a four-cell blend that crosses face edges, and are the weather's per-cell records (`cells()`).
3. **Prevailing winds from rotation.** Cells per hemisphere n = round(90° / φ_H), φ_H the Held-Hou width of the
   Hadley cell (√((5/3) g H Δθ/θ₀) / (Ω R), H the tropopause, Δθ/θ₀ = 1/3), one when φ_H passes 81°, at most 7.
   Surface winds −U sin(π φ / Δ) east, alternating by cell; meridional flow toward the equator in the Hadley cell;
   jets at the cells' edges aloft, one superrotating jet on a slow rotator; pressure belts (a low trough, subtropical
   highs) of 0.3 % of the mean pressure. The bands follow the thermal equator, half the subsolar latitude, which
   comes from the rails.
4. **Moving systems as hashed slots.** 24 extratropical slots (half per hemisphere) and 6 tropical ones. A slot's
   generation, born at `floor((tick + offset) / G)`, draws from `hash(seed, "weather:system", body, slot, generation)`
   its life, kind, latitude, longitude, strength and size; it drifts in closed form with the steering wind. Its wind is
   a compact bump's gradient turned by the hemisphere (smoothly to zero across the equator), its pressure from
   gradient-wind balance, friction turns surface winds 25° across the isobars. Tropical cyclones only form where the
   climate is warm (25 °C) and wet.
5. **Scale (ADR 0049).** The weather map is the physical planet's on the unit sphere: band count, system sizes and
   their drift in angle per second come from the physical radius and the real rotation, so s = 0.01 shows Earth's map
   with Earth's timing. Winds are physical m/s at every scale (they push craft); heights in the air (boundary layer,
   cloud base, tropopause) follow s_a; roughness and gust lengths are real meters.
6. **Air from the records.** Density at the ground from the composition (p M / R T), falling over the realized scale
   height; surface winds × (ρ_⊕/ρ)^(1/6) in thin air and × √(ρ_⊕/ρ) in dense air (Mars blows harder, Titan and Venus
   barely); gales by the wind's push (the speed giving the same dynamic pressure in Earth's air), dust lifted above
   7 m/s × (ρ_⊕/ρ)^(1/4).
7. **What falls, from composition (a first classifier).** Temperate air condenses water (rain, sleet, snow by the
   temperature; acid rain when CO2 is at least 1 %); hazy N2/CH4 air methane (rain above 90.7 K, snow below, none above
   its boiling point); CO2 air water if liquid water can exist, CO2 frost below its frost point otherwise; dust where
   the regolith is dry or the aerosol is dust; ash from a per-cell eruption schedule on volcanic ground (lava biomes and
   volcano features in the planet terrain's climate bake). The composition gains condensables of its own later
   (VCH-170).
8. **Climate from the biomes when there are some.** A body with a planet terrain bakes each cell's temperature and
   moisture from the biome stage's climate fields; others use a closed form from the body's mean temperature. The
   weather's committed hashes use the closed form, so terrain changes don't move them.
9. **Flight feels the air.** `drag_force` (½ρ|v − w|²C_dA) is a physical force on the craft, not part of the assist's
   command: the assist closes on its target velocity against it, so wind drifts and gusts buffet by what its authority
   leaves. A 20 t craft barely notices 10 m/s; light craft and sails will.
10. **One API for agents and scripts.** `weather_at`, `forecast` and `weather_systems` are MCP tools and Luau
    functions with one handler each. The engine gains a generic seam for this, `ScriptFunctions` and
    `veach.call(name, args)` (JSON-shaped arguments and results, read-only handlers), so any module's queries reach
    Luau without the engine naming the toolbox (ADR 0042).

## Consequences

- Any machine computes the same weather; nothing is sent, saved or caught up. Committed hashes on the macOS gate and
  Windows CI pin it; changing the model is a determinism-contract change (ADR 0055) and moves them.
- Cost: a tick's systems are tens of µs; a point a few µs; a whole planet's 6,144 cells tens of ms in a debug build,
  so per-frame consumers sample points, maps are rebuilt on coarse ticks.
- Weather depends on the terrain's climate through the bake: a terrain change changes the home planet's weather (and
  the slice's hashes, which move with terrain anyway).
- The slice's landing and dig hashes moved: the craft feels the wind.
- **Reopen if** the clouds spike (VCH-154 phase 7) needs the weather's coverage at a finer scale than the systems and
  noise give, the sea-state spike (VCH-155) needs a wind history the closed-form drift can't give, or sampling cost
  shows in a profile.

## Alternatives considered

- **A simulated atmosphere (a coarse fluid solver per cell).** Believable fronts, but state to save, sync and catch
  up, and no closed-form forecast; ADR 0057 rules it out for an unwatched universe.
- **Weather per cell, interpolated (the study's first sketch).** Systems evaluated only at cell centers would show
  their 290 km cells at s = 1 in flight; continuous bumps cost the same per point and have no seams.
- **Scaling the weather map with s_p in time** (systems crossing a small planet in hours): a s = 0.01 planet's sky
  would race; the owner's direction for scale keeps the physical planet's look.
- **Luau bindings per toolbox query in the engine:** the engine would name the toolbox (ADR 0042). A component
  probe (`WeatherProbe` filled each step) fits per-entity reads but not forecasts; it can come later on the same model.
