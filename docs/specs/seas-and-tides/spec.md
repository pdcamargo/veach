# Seas and tides from generation

**Status:** Implemented
**Area:** space
**Owner:** dev lead (the owner's decision of 2026-11-28 on tides)

## Summary

The generator places moons the way real ones form, so tides on habitable worlds are 0.1 to a few meters, and
Earth-like worlds get oceans over about half their surface, with beaches and shallow shelves at the waterline. Arid
worlds get small seas, cold ones frozen seas, airless ones none.

## Motivation

The water foundations (VCH-155, [ADR 0110](../../adr/0110-canonical-water-foundations.md)) found 39 m tides on the
slice's home (its moon at 10.5 planet radii) and no ocean on the built-in temperate type (its sea level under almost
all of its ground). Tides keep real heights at every scale ([ADR 0106](../../adr/0106-water-and-weather-owner-decisions.md)),
so the generator's moons must be plausible; oceans are what makes an Earth-like world one.

## Requirements

- S1 MUST make moons by formation: giant-impact moons pushed out by tides over the system's age, small captured moons,
  regular satellites of giants within the Roche limit and Hill radius rules; it MUST keep every moon valid (Roche,
  Hill, spacing).
- A new S1 version MUST keep the earlier one runnable with its committed hashes (ADR 0055) and MUST NOT move planets.
- A planet type's `sea_level` MUST accept a fixed fraction of the relief or a cover range drawn per body; the draw and
  the level MUST be canonical.
- Altitude (climate, envelopes, surface rules) MUST be measured from the sea level; a type without a sea MUST keep
  its terrain unchanged.
- Coasts MUST be tied to the sea level: sand and flattened ground on both sides of the waterline.
- A frozen sea MUST make no liquid water; its ground MUST be flat ice at the level.
- The slice's landing site MUST be on land.
- The moon model's numbers MUST be creator settings (C++, Luau, MCP), with the calibrated model as defaults
  ([ADR 0113](../../adr/0113-features-are-reusable-components.md)).

## API sketch

```json
{ "id": "space:temperate", "sea_level": { "cover": [0.35, 0.75] } }
{ "id": "space:cold", "sea_level": { "cover": [0.15, 0.45], "frozen": true } }
{ "id": "lab:seas", "sea_level": 0.28 }
{ "kind": "space:flats@1", "params": { "level": { "altitude": 0.0 } } }
```

```cpp
space::gen::SystemRecord v2 = space::gen::generate_system(ctx);     // S1 v2
space::gen::SystemRecord v1 = space::gen::generate_system(ctx, 1);  // still runnable
std::optional<double> sea = terrain->sea_level_m();                  // meters above the radius
std::optional<double> cover = terrain->sea_cover();                  // the drawn share
bool ice = terrain->sea_frozen();
```

## Acceptance criteria

- **seas.AC1** — Over 20,000 systems, the tide on potentially habitable planets that turn is over 0.05 m at the 10th
  percentile, 0.1-1 m at the median, under 4 m at the 90th and under 20 m at the 99th; planets locked to their star
  keep no moon raising over 1 cm; every system is valid; the distribution's hash is committed. S1 v1's hashes still
  hold.
- **seas.AC2** — Eight temperate bodies draw covers in [0.35, 0.75]; each one's ocean plus dry basins is its draw
  within 10 %; the shares vary by body; the levels and masks hash to a committed value.
- **seas.AC3** — Altitude is (base height - sea level) / relief; nine in ten warm points at the waterline are in the
  coast biome; every point deeper than 0.05 of the relief is seabed.
- **seas.AC4** — Arid: a cover in [0.04, 0.15] and an ocean of 1-15 %; cold: a frozen level, no liquid sea, every
  point under it on flat ice; airless: no sea.
- **seas.AC5** — The slice lands at least 5 m above home's sea level, and home has a sea.
- **seas.AC6** — The moon model's settings are creator data: at impact chance 0 no rocky planet has an impact moon,
  at 1 more than twice the default count; a higher tidal Q leaves moons closer (larger tides); out-of-range settings
  are rejected in C++ and by MCP's `generate_system`.

## Out of scope

- Coastal amplification of tides (shelves, bays, resonance) and tidal currents: the water's later phases (VCH-155).
- Lakes and rivers from drainage (VCH-155); flooding (VCH-164).
- Coastline shaping over a distance-to-shore input (VCH-160).
- Choosing S1 v1 per epoch for saved universes (VCH-094).

## Open questions

None.

## Links

- ADRs: [0114](../../adr/0114-moons-by-formation-and-seas-by-cover.md), [0110](../../adr/0110-canonical-water-foundations.md),
  [0106](../../adr/0106-water-and-weather-owner-decisions.md), [0103](../../adr/0103-biomes-and-terrain-features.md),
  [0055](../../adr/0055-universe-identity-and-versioning.md)
- Backlog: VCH-175
- Guides: [biomes](../../guides/biomes.md), [water](../../guides/water.md)
- Findings: [spikes/seas](../../research/spikes/seas/README.md)
