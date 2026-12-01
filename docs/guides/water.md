# Water: the sea

How to give a body a sea, query it, and see it. Design: [ADR 0110](../adr/0110-canonical-water-foundations.md) (the
canonical sea), [ADR 0116](../adr/0116-visual-ocean.md) and [ADR 0120](../adr/0120-ocean-look-amendments.md) (how it
looks), specs [water](../specs/water/spec.md) and
[visual-ocean](../specs/visual-ocean/spec.md), the owner's decisions in
[ADR 0106](../adr/0106-water-and-weather-owner-decisions.md). Today: sea level, the ocean mask, tides, the long waves
from the weather's wind, height queries, and the visual ocean (reflections, refraction, color from where it is, foam,
surf, swash, wet sand). Lakes and rivers: [below](#lakes-and-rivers). Not yet: underwater, currents, wakes, buoyancy, flooding (VCH-164).

## A sea on a planet

A planet type's `sea_level` gives every body it claims a sea ([biomes guide](biomes.md),
[ADR 0115](../adr/0115-moons-by-formation-and-seas-by-cover.md)): a fraction of the body's relief above its radius
(`0.28`), or the share of its surface under the sea, drawn per body (`{"cover": [0.35, 0.75]}`), and
`"frozen": true` for ice (no water; the biomes make the ice). `UniverseModule` builds it with the body's terrain: the mask from the ground at 128 × 128 cells
per cube face, tides from the rails. The log says how much of the surface is ocean:

```text
space: b1: sea level 531.3 m above the radius, ocean 37.1 % of the surface (36462 cells), 3299 basin cells stay dry;
       the ground's 10th, 50th and 90th percentiles -216, 70, 1097 m above sea level
```

The built-in temperate type covers a third to three quarters of each body (the slice's home: 55.5 % ocean, drawn 56.4 %),
arid ones a twentieth to a sixth, and cold ones freeze theirs. `scripts/planet_lab_oceans.luau` shows the slice's
home from 2,000 km; `scripts/planet_lab_water.luau` puts the camera 20 m over the water off one of its beaches (the
planet lab's `biomes/seas.planet.json` keeps the water spike's fixed level, 0.28 of the relief, for comparisons):

```sh
build/release/apps/planet-lab/veach-planet-lab --script scripts/planet_lab_water.luau --window
```

Over a sea `PlanetCamera.altitude` is above the water's still level, and `PlanetLabReadout.sea_m` is the canonical
surface under the camera.

## The wind and the tide

The sea follows `water::WindField`: home's sea reads the weather's wind 10 m up (`space::WeatherWind`, ADR 0112), so
it grows and calms with the weather. A `WindStub` on the Universe entity holds one wind everywhere over home instead
(labs, tests, a calm cutscene): `speed` (m/s) and `heading` (degrees from north, where it blows to).

```lua
universe:set(c.WindStub, { speed = 15, heading = 200 })  -- the sea grows toward it over the next frames
universe:remove(c.WindStub)                                 -- back to the weather's wind
```

Tides keep their physical height in meters at every scale (ADR 0106), timed by the scaled orbits; `Universe.tide`
multiplies them (genesis, like the other Universe settings). Generated moons form as real ones do (S1 v2, ADR 0115): on habitable
worlds that turn, tides are 0.5 m at the median and 1.5 m at the 90th percentile; the slice's home's moon, at 53 radii,
raises 0.31 m and its star 0.14 m. The model's numbers are the `Universe` component's `moon_*` fields
(genesis: impact chances, the impact moon's mass ratio, the tidal Q range, small moons, giants' satellites).

## Queries (C++)

```cpp
const auto& u = veach::services(world).get<veach::space::UniverseWorld>();
if (auto ocean = u.ocean(u.home().index)) {
    if (auto w = ocean->sample(body_fixed_point, u.tick())) {
        // w->height_m above ocean->desc().radius_m: tide and waves; w->normal, w->velocity, w->depth_m
    }
}
```

`sample` and `height_at` are canonical (the same bits on every machine) and give the surface right over the point.
The first query of a tick evolves the grids of the sea states there (about 1 ms each in release); later ones cost a
few microseconds. An engine-only game builds a `water::Ocean` itself from a radius, a wind, a tide and a mask.

## Drawing it

`UniverseModule` registers `render::OceanSurface` and an extractor that fills a `render::OceanFrame` from the sea under
the camera; the surface draws in the transparent stage ([rendering guide](rendering.md#the-transparent-stage-forward-surfaces)).

A game without the space toolbox puts a sea on a round body with a component (`OceanModule`, imported by the lab):

```lua
local sea = veach.spawn("sea")  -- its Transform is the body's center
sea:set(c.Transform, { translation = veach.position(0, -50000, 0), rotation = veach.quat.identity(), scale = vector.one })
sea:set(c.OceanBody, { radius = 50000, wind_speed = 11, wind_heading = 200, seed = 7, gravity = 9.81 })
```

C++ with its own `water::Ocean` does the same with `veach::OceanFrames::build` and `apply_camera_medium`
(`veach/runtime/ocean.hpp`).

### How it looks

`OceanLook` on any entity tunes it (none: the defaults):

```lua
veach.spawn("look"):set(c.OceanLook, {
    foam = 1, foam_decay = 4,   -- whitecaps and surf foam, and how many seconds foam lasts
    surf = 1, swash = 1,        -- breaking waves over shallow ground; how far the swash runs up the beach
    clarity = 1, sediment = 1,  -- how far one sees in; the shallows' sediment
    tint = vector.one,          -- the water's own color, times this
    shore = true,               -- bake the ground near the camera for surf and swash
})
```

The water's color comes from where it is: its optics from the sea's temperature at the camera (clear blue warm seas,
greener temperate ones, darker polar ones), the bottom seen through it and darkened by depth, sediment in the shallows,
the sky it reflects. The sun's glint follows Cox and Munk's slopes for the wind: a glitter path with dark water
beside it, glints near the camera (ripples drawn where a pixel can show them), a soft patch from orbit. Whitecaps cover
as much of the sea as they do at sea for the wind (none in a light breeze, about 1 % at 10 m/s, a tenth in a gale) and
age into lace and, in strong winds, streaks along the wind; `foam` scales that coverage. Shallow water shows its bottom
with caustics. The shore needs the ground: the toolbox bakes it from the planet terrain around the camera (1 km
and 16 km squares, on the job system); beaches look like beaches where the terrain has them (a biome with sand at the
sea level, like the built-in `space:coast`). `OceanBody` seas have no shore map: the depth fade still meets the
land without a line, but there is no surf or swash.

## Lakes and rivers

Inland water comes from an eroded region's drainage ([ADR 0149](../adr/0149-lakes-and-rivers-from-drainage.md),
[spec](../specs/lakes-and-rivers/spec.md)): a region with a `"water"` block ([biomes guide](biomes.md#erosion)) runs
`veach::procgen::hydrology` on its eroded ground once, when the body is generated, and caches the result with the
region's map. Lakes stand at their spill level in basins deep and large enough, and in `lakes.count` basins dug behind
dams on gentle valley floors (the water fills the valley's contours up its side valleys); rivers follow the drainage
where its area passes `rivers.area` of the region, as wide and deep as their area says, cut into the ground, down to
the sea, a lake or the region's border. The slice's home has one such region by the sea (`space:temperate/erosion.rivers`):

```sh
build/release/apps/slice/veach-slice --window --script scripts/slice_river.luau   # on a river's bank
build/release/apps/slice/veach-slice --window --script scripts/slice_lake.luau    # on a lake's shore
```

Queries are canonical, like the sea's:

```cpp
const std::vector<space::InlandWater> w = planet->inland_water(points);  // body-fixed positions
// w[i].water(), w[i].depth_m (negative on land), w[i].level_m (above the radius), w[i].flow (m/s), w[i].bank
```

MCP's `planet_point` returns the same as `inland_water`. The meter band is calm at the water, so the ground drawn and
collided with is the ground the water was computed over; nothing scattered stands in it or on its nearest banks.

The surface draws in the transparent stage after the sea (`render::InlandWaterSurface`, fed an `InlandWaterFrame` by
the toolbox): one mesh per region at the water's level, reaching under the banks, where the terrain hides it, so the
shoreline is wherever the ground meets the water. `InlandWaterLook` on any entity tunes it:

```lua
veach.spawn("look"):set(c.InlandWaterLook, {
    enabled = true,            -- draw lakes and rivers
    clarity = 1, ripples = 1,  -- how far one sees in; the wind's ripples on lakes, the current's on rivers
    foam = 1,                  -- on water running faster than about 1 m/s
    tint = vector.one,         -- the water's own color, times this
})
```

Lakes are clear and green-blue, rivers carry silt; the bottom turns to silt over the first meter; the sky and what
stands on the banks are mirrored where a short march through the screen finds them. Inland water does not float
anything yet (buoyancy is VCH-155's phase 4), and rivers run only in regions with water (a whole-planet drainage is
VCH-233).
