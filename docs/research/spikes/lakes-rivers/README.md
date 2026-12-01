# Lakes and rivers, and the coast (VCH-155, VCH-227)

Findings of the first pass of inland water and of the coast fix ([ADR 0151](../../../adr/0151-lakes-and-rivers-from-drainage.md),
[spec](../../../specs/lakes-and-rivers/spec.md)). Screenshots from the slice's release build, headless, 400 frames,
on an M5 Max.

## The coast

Why the coast bookmark showed sandy islands and lagoons instead of the sea: home's coastal plain falls about 1.5 m per
km; the coast biome pulled the ground within 60 m of the sea level 60 % of the way to it; the meter band (±15 m at
300 m wavelengths) then rose above the level as sandbars and sank below it as lagoons, over kilometers. Probing the
bookmark's site with `planet_point`: the planet features put the ground 15 to 26 m above the sea, the beaches pulled
it 9 m down, the band added -14 to +18 m.

| Before | After |
|---|---|
| ![before](coast_before.jpg) | ![after](coast_after.jpg) |

After: the band never moves ground across the waterline and grows to its whole strength 14 m above or below it; `space:shore@1` steps a beach 4 m out of the water. In a 6 km square around the beach, land and sea are one piece each (lakes-rivers.AC4). The
bookmark now also forces a partly cloudy sky and a 7 m/s breeze: under the overcast it had, the open sea at a grazing
angle mirrors a white sky and reads as a white plain.

## Rivers and lakes

Home's temperate type has a third eroded region, `rivers` (8 reliefs, 1,024 nodes 14.8 m apart at s = 0.1) by the
sea. Its hydrology: 4 lakes (3 dug behind dams), about 4,000 river nodes and 4,200 lake nodes, in 270 ms after the
region's erosion (about 10 s); one mesh of about 57,000 triangles draws all of it.

| A river's bank (`slice_river.luau`) | A lake's shore (`slice_lake.luau`) |
|---|---|
| ![river](river_bank.jpg) | ![lake](lake_shore.jpg) |

![river country from 500 m](river_country_air.jpg)

What was learned:

- **Draw the surface under the banks, let the terrain cut the shoreline.** A mesh at the water's level reaching three
  nodes under the banks gives an edge as fine as the drawn ground, with no shoreline geometry. Where the ground beside
  the water is lower than it (a floodplain under a river's level, the valley below a dam) the surface must drop well
  under the ground, or it shows through the coarser spline of the terrain in stair-steps. Far away (coarse terrain
  LOD) the shoreline comes from the water's own depth instead.
- **Dig basins relative to the ground.** Basins cut down to the water's level from a slope left rock walls ringing
  a pit; lowering the valley floor by a bowl and raising a dam downstream fills the valley's contours instead, with
  arms up the side valleys.
- **Render space is not camera space.** The surface's origin must include the view's position in render space: on
  the ground the slice's render origin is the surface scene's, and the water was drawn hundreds of meters off and
  over the sky until it did.
- **Clear water over grass reads as grass.** The bottom seen through the water turns to silt over the first meter,
  and the lake's optics absorb more (a green-blue lake), so lakes read as water from the bank.
- **Trees stand back.** Nothing is scattered within about 40 m of the water: the chase camera behind a craft on a
  bank otherwise starts inside a tree.

Left (VCH-234): rivers outside eroded regions (a whole-planet drainage), reeds, waterfalls and spray, the far shore's
reflection where the screen-space march misses it, a mesh LOD for distant water.
