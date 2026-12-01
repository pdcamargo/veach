# 0149: Lakes and rivers come from an eroded region's drainage; the coast is one line

Date: 2026-12-01

## Status

Accepted. Builds on [0118](0118-terrain-from-generated-erosion-maps.md) (erosion regions, field maps, the cache),
[0110](0110-canonical-water-foundations.md) (the canonical sea), [0116](0116-visual-ocean.md) and
[0120](0120-ocean-look-amendments.md) (the ocean's look), [0115](0115-moons-by-formation-and-seas-by-cover.md) (sea
level by cover), [0106](0106-water-and-weather-owner-decisions.md) (nothing floods), [0113](0113-features-are-reusable-components.md).
Spec: [lakes-and-rivers](../specs/lakes-and-rivers/spec.md). Backlog: VCH-155, VCH-227, VCH-233.

## Context

The owner approved lakes and rivers (2026-11-30, VCH-155) and asked for the coast to read as the sea: from the coast
bookmark there was no open water, only small sandy islands and lagoons ([feedback](../playtest/2026-11-30-b-feedback.md)).

The coast: home's coastal plain falls about 1.5 m per km. The coast biome pulled the ground within 60 m of the sea
level 60 % of the way to it, flattening it further, and the planet's meter band (`space:detail@1`, about ±15 m at
300 m) was then added on top. Over kilometers of ground a few meters from the sea level, the band's bumps rose above
it as sandbars and islets and its hollows sank below it as lagoons. Neither the ocean mask (7.8 km cells) nor the sea
level was at fault.

Rivers and lakes: the erosion regions already compute drainage, but only as a wetness; there was no water inland, no
query for it and no way to draw a surface off the sea's level.

## Decision

1. **The coastline is the contour of the ground under the meter band.** `space:detail@1` takes `shore` (a height)
   and `shore_keep`: the band grows from `shore_keep` at the sea level to its whole strength `shore` meters above or
   below it, and never moves ground across the waterline: on land it lowers the ground by at most half its height
   over the sea, under it raises the seabed by at most half its depth (the other side is bounded at 2.5 times the
   height: an unbounded or steep bound's interval kept deep boxes from proving solid). A new
   feature, `space:shore@1` (`rise`, `band`), steps the ground away from the sea level: `rise × (2 smoothstep(-band,
   band, height - sea) - 1)`, a beach rising out of the water and a shelf dropping under it, the waterline left where
   it is. The coast biome (v5) uses it with a gentler pull toward the level; the temperate type (v8) sets the band's
   `shore` to 14 m.
2. **Rivers and lakes are data of an erosion region.** A region's `"water"` block runs `veach::procgen::hydrology` on
   the eroded ground (generic, canonical): a priority flood from the outlets (the open sea, the border) gives the
   drainage tree and the filled surface; depressions deep and large enough hold lakes at their spill level, smaller
   ones fill with sediment; `lakes.count` more are dug on gentle valley floors behind a dam across the valley, so the
   water fills the valley's contours up its side valleys; rivers follow the drainage where its area passes a share of
   the region (`rivers.area`), their centerlines smoothed, width and depth growing as the area's square root, their
   surface under the ground they cross and never below the water downstream, the ground cut to the channel and its
   banks, their speed by Manning's formula. The region's map gains channels `water` (the surface over the region's
   ground: depth in the water, negative on land), `level`, `flow_e`, `flow_n`, `calm` and `bank`; regions without
   water keep their maps and keys bit for bit (`space:hydrology@3` is in the key of those with water).
3. **Canonical where it matters.** `PlanetTerrain::inland_water(points)` gives depth, surface level, flow and the
   banks' wetness, from the maps (B-spline, canonical) like the sea's queries; MCP's `planet_point` reports it. The
   meter band is off at the water (`calm`), so the ground the terrain draws and collides with is the ground the water
   was computed over. Nothing grows in the water or within about 40 m of it (`bank`): open banks, the trees standing
   back. The banks are wetter (greener).
4. **Drawn as fresh water.** `render::InlandWaterSurface` (engine, generic) draws meshes at the water's surface that
   reach a little under the banks: the terrain hides them there, so the shoreline is wherever the drawn ground meets
   the water, per pixel. The space toolbox builds one mesh per region from its map once. The look: the sky's reflection
   and what stands on the banks (a short screen-space march), the sun's glint off ripples that drift with the wind on
   lakes and run with the current on rivers (a two-phase flow map), refraction through water that absorbs and scatters
   by its depth (a lake's clear green-blue, a river's silt), a silted bottom, foam on fast water, rain's rings. It is
   tuned by the Scriptable `InlandWaterLook` component.
5. **Home has a river country.** The temperate type gains a third region, `rivers`: 8 reliefs square at the grassland's
   river valleys, open sea within 3 reliefs (`coast`), so its rivers run down to the sea; three dug lakes. The slice
   has `site = "river"` and `"lake"` and bookmarks for them.

## Consequences

- Home's terrain hash changes (temperate v8, coast v5): the committed slice, terrain and erosion hashes are regenerated
  on purpose. The first run generates a third region (about 10 s in release on an M5 Max; cached after).
- Rivers exist only in eroded regions with water: elsewhere, river valleys stay dry. A whole-planet drainage (VCH-233)
  is the next step; a river leaving a region through its border fades out over the border band.
- Inland water is visual-only for physics today: nothing floats or swims in it (buoyancy is VCH-155 phase 4, for the
  sea and for this water alike).
- Coastal plains within 14 m of the sea are smoother (hummocks grow with the height over the sea): beaches and flats.

## Alternatives considered

- **Draw lakes and rivers with the sea's rings** (a variable still level near the camera): one surface for all water,
  but the rings are coarse far away and a river is narrower than their spacing at a few hundred meters; the sea's
  shader is built around the canonical bands, which fresh water does not have.
- **Rivers as vector curves evaluated by a new field node:** sharp at any distance, but a new node with a spatial
  index in the canonical evaluator; the region's grid (15 m) resolves rivers 12 m and wider, which is what home needs.
- **Lakes from the input's depressions held during erosion:** the noise's depressions are where they happen to be,
  often none in a region; dug basins behind dams put lakes on the valleys the erosion made.
- **Flatten the whole coastal band to the sea level** (the old beaches, stronger): that is what made the islets.
