# 0115: Moons by how they form (S1 v2); seas by the share of the surface they cover, and altitude above sea level

Date: 2026-11-28

## Status

Accepted. The owner's decision of 2026-11-28 ("make the generator place moons more like real systems, so typical tides
land near a few meters"), and the water spike's findings 3 and 4 ([spikes/water](../research/spikes/water/README.md)).
Versions S1 under [0055](0055-universe-identity-and-versioning.md); extends the planet types of
[0103](0103-biomes-and-terrain-features.md) and the sea of [0110](0110-canonical-water-foundations.md). Spec:
[seas and tides](../specs/seas-and-tides/spec.md); findings: [spikes/seas](../research/spikes/seas/README.md).

## Context

Tides keep real heights at every scale ([0106](0106-water-and-weather-owner-decisions.md)). S1 v1 put a solid planet's
giant-impact moon at 1.5-4.5 Roche radii (4-13 planet radii): the slice's home had a moon of 0.46 % of its mass at
10.5 radii, a 39 m tide (Earth's Moon raises 0.54 m). Over the sample universe, 10 % of habitable planets had tides
over 90 m. Real impact moons form there and are then pushed out by the tides they raise, for billions of years.

The built-in temperate type's `sea_level` (0.02 of the relief) lay under almost all of its ground: no ocean at all.
A fixed level is fragile anyway: the share of a planet under a given level depends on the planet features' heights,
which change whenever a feature does (landform work is going on in parallel), and the coast biome's altitude window
was measured from the radius, not from the sea.

## Decision

1. **S1 v2 makes moons by how they form** (`space/gen/src/system.cpp`, `make_moons_v2`):
   - *Giant-impact moons*, for 40 % of solid planets of at least 0.5 Earth masses (15 % below): m/M lognormal, median
     0.7 % (σ_ln 0.7, clamped to 0.05-3 %), formed at 1.2-1.8 Roche radii and pushed out over the star's age by tidal
     recession, (a/R)^(13/2) = (a₀/R)^(13/2) + (39/2)(k₂/Q)(m/M) sqrt(GM/R³) t with k₂ = 0.3 and Q log-uniform in
     15-80 (Q = 34 takes Earth's Moon to 60 radii in 4.5 Gyr). The moon is lost beyond 0.36 Hill radii (Barnes &
     O'Brien 2002) or the prograde stability limit, and around a planet the star has locked (it spirals in).
   - *Small moons*: none to two per solid planet (10^-9 to 10^-7 of it, Phobos and Deimos, out to 0.03 Hill radii),
     none to two irregular ones per giant (10^-12 to 10^-9, 0.1-0.3 Hill radii, eccentric and inclined).
   - *Regular satellites of giants*: 2-5 (gas) or 1-5 (ice) sharing ~2 × 10^-4 or 10^-4 of the planet, from 2-4
     Roche radii outward at 11 + Exp(7) mutual Hill radii, to 0.06 Hill radii.
   - At most six moons a planet; moons keep 11 mutual Hill radii apart (validation: 10).
   - These numbers are the defaults of `space::gen::MoonSettings`, a genesis creator setting in G0 like the
     habitability bias ([0113](0113-features-are-reusable-components.md)): the impact chances, the impact moon's
     median mass ratio, the planets' tidal Q range, the small-moon chance and the giants' satellite shares. C++ sets
     `UniverseRecord::moons` (`UniverseConfig::moons`); Luau and MCP set the `Universe` component's `moon_*`
     fields; MCP's `generate_system` takes `moons`. Out-of-range values are `universe.settings_invalid`.
2. **A version reseeds only the models it changes.** v2's star, disc, planets, spins and angles keep v1's seed
   (`stage_seed(..., "space:system", 1)`); its moons draw from v2's. A new moon model never moves a planet. S1 v1
   stays runnable side by side (`generate_system(ctx, 1)`, the registry's `Stages::system_v1`) with its committed
   hashes; choosing it per epoch for saved universes is VCH-094's.
3. **A sea level is a fixed fraction or a drawn cover.** A planet type's `sea_level` is a number (a fraction of the
   relief above the radius, as before) or `{"cover": [lo, hi], "frozen": bool}`: each body draws the share of its
   surface under the sea, the mean of two uniform draws keyed by its terrain seed (middle values common, the ends
   rare), and its level is the height under which that share of its area lies. The heights are the planet features'
   (before the biomes) at 6 × 32 × 32 equal-angle cells, weighted by solid angle, sorted with the cell index breaking
   ties: canonical (`space/src/biome_terrain.cpp`, `sea_level_for_cover`). The level is part of the terrain graph
   (it moves the altitude), so the terrain hash pins it. `PlanetTerrain::sea_level_m()` and `sea_cover()` report it.
4. **Altitude is above sea level.** The climate's altitude, biome envelopes and surface rules measure altitude from
   the sea level, in fractions of the relief: 0 is the shore on every body, whatever its level. A type without a sea
   measures from the radius, as before (its terrain is unchanged bit for bit). A flats level may be an altitude
   (`{"level": {"altitude": 0.0}}`), so beaches and frozen seas follow each body's sea.
5. **The built-in types:** temperate `{"cover": [0.35, 0.75]}` with a coast biome that pulls the ground on both sides
   of the waterline toward it (beaches rising out of shallow sandy shelves) and a seabed biome (mud below the shelves);
   arid `{"cover": [0.04, 0.15]}`, its salt flats ringing the seas and flattening the dry basins near sea level; cold
   `{"cover": [0.15, 0.45], "frozen": true}` with a sea ice biome that raises the ground under the sea to a flat plain
   of ice (a frozen sea makes no liquid water: `body_ocean` returns null); airless none.
6. **The slice lands on land:** its site picker skips every candidate whose ground is less than 10 m over the still
   sea level.

## Consequences

- Over 20,000 systems the time-varying tide on potentially habitable planets that turn is 0.06 m (10th percentile),
  0.53 m (median), 1.5 m (90th), 4.1 m (99th), at most 8.8 m; S1 v1 gave 91 m at the 90th percentile. 84 % of
  habitable planets are locked to their star (M dwarfs): their star's bulge stands still and they keep no impact moon.
  The slice's home keeps its moon (0.48 % of its mass, now at 53 radii): 0.31 m.
- G0's hash covers the moon settings, so its value changed once; the defaults keep S1's records as calibrated.
- Every universe generated from now on has new moons (and new stage hashes); planets, stars and terrain stay as they
  were. The slice's committed hashes moved: its stage and realization hashes (moons), its terrain and landing (seas).
- Bodies of a type with a cover get their level from 6,144 evaluations of the planet features when their terrain is
  built (once per body).
- Altitude windows of types with a sea are now relative to it: the temperate highlands moved from 0.42-0.58 to
  0.12-0.28 of the relief, the cold frozen peaks from 0.45-0.6 to 0.18-0.33. A creator's type that extends a built-in
  with a sea and keeps old altitude windows sees them shifted by the level.
- Coastal tides are the equilibrium amplitude: no resonance of shelves and bays (Earth's coastal ranges of a few
  meters come from it). A later coastal amplification would be a water feature, not a generator change.

## Alternatives considered

- **Keep v1's moons and lower the `Universe.tide` multiplier**: every habitable world would have tides scaled by the
  same wrong factor, and the moons would still sit at 10 planet radii in the sky.
- **Bump S1 and reseed everything**: a new moon model would have replaced every star and planet, the slice's home
  included. Reseeding only the changed model keeps the universe recognizable across versions.
- **A fixed sea level per type, tuned until the slice's home looks right**: the share under a level is steep in the
  level (37 % at 0.28 of the relief, 0 % at 0.02) and moves whenever a planet feature changes; a cover is what a
  creator means and holds whatever the features are.
- **A level from the final ground's heights**: the biomes come after the level (their windows read altitude), so the
  level would depend on itself. The planet features' heights are what altitude was always measured from.
- **Altitude renormalized to the land's relief (0 at the shore, 1 at the top)**: one more rescaling for creators to
  reason about; a fraction of the relief above sea level is the same unit as everywhere else.
- **Liquid water on cold worlds, frozen by the renderer later**: the ice is ground players walk on; terrain makes it
  now, and the water layer stays liquid only.
