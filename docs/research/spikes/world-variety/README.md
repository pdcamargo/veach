# World variety: flowers, shrubs, forest-floor clutter, mushrooms, varied rocks (VCH-227)

The owner's playtest ([feedback](../../../playtest/2026-11-30-b-feedback.md)): "not enough variety: foliage, plants,
trees, rocks and biomes, with more color and more interesting things to look at. Compare how alive No Man's Sky looks"
([reference](../../references/world/nms_world_rich.png)). This pass adds what grows between the trees and the grass;
grass variety, far trees, fog and the coast are separate work.

## What changed

Data (`space/biomes/grassland.biome.json` v5, `highlands` v6, `desert` v7), sets added after the existing ones:

| Set | Bodies | What, where |
|---|---|---|
| `wildflowers` | Earth-like | drifts (`patch_m` 9) of daisies, yellow, red and violet flowers; cover, out to 80 m; in the forest's clearings (`cluster.with`, `outside`) |
| `reeds` | Earth-like | tall reed clumps on wet ground (moisture above 0.55 to 0.7), in patches |
| `shrubs` | Earth-like | flowering shrubs (pink, white, yellow) and plain bushes, more in the clearings |
| `forest_floor` | Earth-like | fallen logs, stumps, fallen branches, ferns, mushrooms and fly agarics, in the forests' patches |
| `rocks` | all | boulders, chipped rocks and pebbles in clusters, each variant its own tint and moss (`color_v`) |
| `alien_blooms`, `alien_fronds`, `alien_mushrooms`, `alien_rocks` | palette | orange, magenta and gold cup flowers in the clearings; golden and blue frond rosettes; tall glowing-capped mushrooms in the alien forests; blue rocks (`tint`) |

The existing rocks of the grassland, highlands and desert take `color_v` too (their placement is unchanged).

Engine (`engine/nature`, canonical): `veach:mushroom@1` (a cluster of lathed stems and caps, drawn by the new
`NatureMushroom` material: cap gradient, spots, gills, a glowing cap); plant@1 `lying` (fallen logs and branches);
rock@1 `color_v` and `tint` (a seed's tint, scan or procedural, in the material's never-metallic slot); 12 presets
([procedural nature](../../../guides/procedural-nature.md)). Scatter: `cluster.with` and `cluster.outside` (a set
follows an earlier set's cluster noise, inside or outside: [scatter](../../../guides/scatter.md)).

## Screenshots

Planet lab (`apps/planet-lab/scripts/variety_tour.luau`, `variety_tour_alien.luau`: six views 200 frames apart, the
meadow bookmark's place at s = 0.1, 10:00; release build, local Quixel scans):

- `before_earth.jpg`, `after_earth.jpg`: the meadow at eye height, its flowers, open woods with a fallen log, the forest's
  edge from 50 m, the meadow from 50 m and the clearing's edge.
- `before_alien.jpg`, `after_alien.jpg`: the same on the palette-colored home (the alien bookmark).
- `specimens.jpg`: the plant lab's `specimens/variety.json` (`scripts/shots/variety.luau`; `variety_tour.luau` frames
  each specimen up close).

## Cost (approximate)

Median GPU ms per pass over 200 frames (`VEACH_GPU_TIMINGS=200,400`), planet lab at 2560 x 1440 and full render
scale, **with the machine's load average at 27 to 31 (other engineers building)**: numbers are approximate.

| View | Before total | After total | Visibility | Instance batches | Shading |
|---|---|---|---|---|---|
| meadow, eye height (`planet_lab_scatter.luau`) | 30.4 | 30.3 | 5.17 → 5.44 | 0.54 → 0.78 | 7.40 → 7.44 |
| meadow from 50 m (`variety_still.luau`) | 35.6 | 36.7 | 9.19 → 10.08 | 0.52 → 0.76 | 9.29 → 9.39 |

About +0.3 ms at eye height and +1 ms from 50 m, mostly the visibility pass (more triangles) and the batch expansion
(more instances). Small things are drawn close only (`draw_m`: flowers 80 m, mushrooms 45 m, branches 60 m, pebbles
70 m, reeds and alien blooms 100 m, boulders 600 m).

## Stability

The meadow from 50 m, still (`variety_still.luau`), four consecutive frames compared with `veach imgdiff`: mean FLIP
between neighbors 0.0115 before and 0.0122 after (99.9th percentile 0.092 and 0.100); the error maps show no new hot
spots (flowers past 80 m are not drawn, where they would be a pixel).

## Known gaps

- Logs are drawn but collide as nothing (a fallen trunk would need a capsule along its length, not the standing
  trunk's): they are below the craft's and the pilot's concern for now.
- Leaf litter and twigs as ground decals (the terrain's material, not meshes), vines and creepers on trunks.
- Tints are per variant (3 to 5 a set), not per instance: a per-instance tint needs a value in the batch record.
- Mushrooms under 0.5 m disappear in tall grass; they show where the grass is short or thin.

## The bookmarks with everything merged (2026-12-01)

Grass patches (VCH-225), far-tree impostors (VCH-226), fog (ADR 0150) and this variety together, release build,
headless at 2560 x 1440, 75 %, before (main at 07d1cb3) and after: `slice_meadow_open.luau` (open meadow),
`slice_alien.luau`, `slice_dawn_fog.luau` (dawn: before has no fog), `foliage_forest.luau`, and `foliage_far.luau`
after (far trees as impostors).

| | Before | After |
|---|---|---|
| Open meadow | ![](bookmark_open_meadow_before.jpg) | ![](bookmark_open_meadow_after.jpg) |
| Alien | ![](bookmark_alien_before.jpg) | ![](bookmark_alien_after.jpg) |
| Dawn | ![](bookmark_dawn_before.jpg) | ![](bookmark_dawn_after.jpg) |
| Forest | ![](bookmark_forest_before.jpg) | ![](bookmark_forest_after.jpg) |
| Far trees | | ![](bookmark_far_after.jpg) |
