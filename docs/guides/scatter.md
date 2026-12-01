# Scatter: forests, meadows, rocks and flora on a body

How a body grows its vegetation and rocks from biome data, how they are drawn from eye height to orbit, and how to
steer them. Decision: [ADR 0124](../adr/0124-scatter-as-data-in-tiers.md); spec: [scatter](../specs/scatter/spec.md);
the models themselves: [procedural nature](procedural-nature.md); screenshots: [findings](../research/spikes/scatter/README.md).

## In an app

```cpp
engine.import<veach::NatureModule>();
engine.import<veach::ScatterModule>();
engine.import<veach::space::UniverseModule>();  // adds a PlanetScatter for every terrain body it builds
```

```cmake
veach_add_terrain_material(my-game-lib)
veach_add_nature_materials(my-game-lib)
```

The scatter streams around `TerrainViewer` entities. The slice and the planet lab do this; try
`apps/planet-lab/scripts/planet_lab_scatter.luau` (a meadow at a forest's edge) and `planet_lab_scatter_alien.luau`.

## Scatter sets (biome data)

A biome's `scatter` array (see [biomes](biomes.md)) lists sets; each is a layer:

| Key | What |
|---|---|
| `density` | instances per m² where the rules and the clusters give 1 |
| `spacing_m` | slot grid: about the closest two come (a crown's radius for trees) |
| `cluster` | `{wavelength_m, cover, edge, floor}`: forests and clearings, scree fields; `floor` keeps a share outside. `with` (an earlier set of the biome) follows that set's clusters: the same patches, so undergrowth, logs and mushrooms grow in its forests; `outside: true` grows in the clearings instead (flowers), `floor` of it inside |
| `colors` | `any`, `scanned` (Earth-like bodies) or `palette` (alien-colored bodies grow it instead) |
| `rules` | surface-slot rules (slope, altitude, temperature, moisture); times the biome's weight. Nothing grows below the sea. |
| `cover`, `patch_m` | ground cover: dense clumps near the viewer only, items in drifts `patch_m` wide; a set of `veach:blades@1` items is laid as abutting grass tiles ([grass](grass.md)) |
| `items` | what grows, below |

Items: `preset` and/or `generator` with `params` (a [procedural model](procedural-nature.md)), or `model` (handmade:
placed, not drawn yet); `weight`; `size_m` (the model's largest extent is scaled into it); `variants` (seeds a planet
shares); `align` (0 upright, 1 along the ground); `sink_m`; `collides`, `harvestable`; `wind` (sway response: 1 a tree,
2-3 grass, 0 rocks); `blend_m` (MeshBlend seam width at its base); `draw_m` (small things: drawn out to here).

**Footing** ([ADR 0141](../adr/0141-scatter-footing-and-rock-colliders.md)): `footprint` (the radius of what touches the
ground as a share of the size: a trunk 0.03, a rock 0.35), `bury` (a share of the size below the ground, added to
`sink_m`; a rock's origin is its center) and `max_slope` (degrees: none on steeper ground). An item with a footprint
stands on the voxel surface itself (the ground is refined on the distance field, which the biome height and two Newton
steps missed by up to meters), is skipped where there is no rock under it (a cave's mouth, an overhang's lip), and goes
down by its footprint's drop across the slope, so a trunk's downhill side never shows air. Without these keys an item
is placed as before. The built-in biomes give trees `"align": 0.08, "footprint": 0.03, "max_slope": 35` and rocks
`"align": 0.9, "bury": 0.12, "footprint": 0.35, "max_slope": 40`.

Trees and rocks also follow the ground as drawn (visual only): near the camera by the ground map, farther down by about
the coarse chunks' error (a thousandth of the distance), so a coarser chunk on a hilltop never leaves one floating.

Species differ per planet: an item's seed is `hash(body seed, set, item)`, variant k draws seed + k.

## Tiers

Set on the body's frame entity (`Scatter`, Scriptable; the toolbox writes its `wind` each frame from the weather):

| Field | Default | What |
|---|---|---|
| `near_m` | 150 | fine LODs, swaying in the wind |
| `mid_m` | 1500 | coarse LODs, still; LODs and the window dither in and out |
| `far_m` | 5000 | each 256 m region's trees as one merged mesh of impostors; past it, the terrain's color |
| `impostors`, `impostor_screen` | true, 0.06 | trees (items 5 m and up) baked into impostors; a tree's impostor takes over from its meshes where it fills this share of the view's height |
| `cover_m` | 150 | ground cover placed and drawn out to here, thinning in three tiers (grass tiles: their blades thin, [grass](grass.md)) |
| `promote_m` | 30 | `collides` instances near a viewer become entities (with colliders where the frame has a `PhysicsScene` and no `ScatterCollision`) |
| `density`, `lod_scale`, `sway`, `cells_per_frame` | 1, 1, 1, 32 | look and budget knobs |
| `shadow_lod_m` | 60 | beyond it an instance casts from its next coarser LOD (its coarsest from four times as far), drawn into the shadow maps alone; 0: the camera's LOD |

LODs hand over sooner by the render scale (at 75%, a quarter nearer): a model the same size in the image's pixels
draws the same LOD at any scale, and dynamic resolution lowers the vertex work along with the pixels. Ground cover
keeps its fine LODs three times farther than its size asks. Cover sits on the ground map (the chunks near the camera
seen from above), whose texels stay on a grid anchored near the camera, so a clump's height never changes as the
camera moves ([ADR 0133](../adr/0133-foliage-that-holds-still-and-reads-green.md)).

`ScatterReadout` on the same entity reports cells, pending cells, instances, models, batches, far regions, promoted
entities and edits. Cells are placed and built one by one, but drawn merged: one `InstanceBatch` per model and
thinning tier over each 256 m square of cells (about 2,000 batches around the ground start instead of 20,000), remade
when one of its cells changes (VCH-170). A windowed run takes placements and far regions when their jobs finish; a
headless one waits for them, frame-exact. Over MCP: `get_component universe::system::b1::fixed ScatterReadout`.

## Far trees: impostors

Every tree model (each variant of every item 5 m tall and up) is baked once into an impostor ([ADR 0149](../adr/0149-far-trees-are-impostors-baked-from-their-models.md)):
the renderer draws the model with its own materials from 8 x 8 directions over the upper hemisphere into an atlas of its
color, coverage, normals and light transmission, which the far tier and the mid tier's farthest trees draw as one quad
each, turned toward the camera (toward the sun in the shadow maps) and blending the three nearest views. So a forest
past a few hundred meters is made of its own trees, species by species, lit like them. `ScatterReadout.impostors`
counts the models baked; the loading screen waits for them. `VEACH_IMPOSTOR_DUMP=<folder>` writes every atlas's
finest mip as PNGs when it arrives. Over MCP, `set_component universe::system::b1::fixed Scatter {"impostor_screen": 0}`
keeps the meshes out to `mid_m` (a side-by-side), and `render::impostor_quad` and `RenderWorld::impostor_bakes` give
any module impostors of its own models.

## Collisions

The bodies a game simulates collide with the `collides` items (trees, boulders, large rocks) through
`ScatterBodies::update_colliders`, called in the fixed step before the physics step with the bodies as probes
([ADR 0128](../adr/0128-scatter-colliders-follow-the-simulated-bodies.md)):

```cpp
std::vector<veach::ScatterProbe> probes{{.position = craft_r, .velocity = craft_v}, {.position = pilot_r}};
scatter.update_colliders(planet_frame, physics, surface_scene, probes);   // body-frame m and m/s
```

Every `collides` instance within `radius_m` of a probe's path (to where its velocity takes it in `lookahead_s`) gets
a static collider in that scene: a trunk capsule up to `trunk_height` of the tree's size, a rock its model's coarsest
mesh at its size and turn (a box rests on a boulder's top, the pilot stops at it or climbs it); instances under
`min_size_m` (0.4 m) get none, so pebbles never collide. It is
canonical (cells placed on the spot when the stream has not yet, colliders added in id order), so recordings replay
and machines agree. Settings on the body's frame entity (`ScatterCollision`, Scriptable):

| Field | Default | What |
|---|---|---|
| `enabled` | true | false: every collider goes |
| `radius_m` | 30 | around each probe's path |
| `lookahead_s` | 1 | the path's length in time: a craft at 100 m/s gets the trunks 100 m ahead |
| `keep_m` | 10 | a collider goes once it is this much farther than `radius_m` from every path |
| `trunk_height` | 0.7 | a trunk collider's height as a share of the tree's |
| `min_size_m` | 0.4 | smaller `collides` instances get no collider |

`ScatterReadout.colliders` counts them. With a `ScatterCollision` on the frame, the viewers' promotion below makes
no colliders (its entities still draw the near trees). The slice sets it on home's body-fixed frame; over MCP:
`set_component universe::system::b1::fixed ScatterCollision {"enabled": false}` turns collisions off.

## Harvesting

A promoted instance (a tree near the player) is an entity with a `ScatterPromoted` (its id, layer, item, whether
harvestable) and a static collider. Add `ScatterHarvest` to remove it for good: a canonical edit in the body's journal
(`ScatterBodies::journal`, `journal_hash`), respected by every tier and by every later placement of the cell. From C++:
`ScatterBodies::remove_instance(frame, id, tick)`; `near(frame, point, radius)` lists instances for gameplay.

## Looks on any entity

- `Sway { response }`: bends in the scene's wind (procedural plants branch by branch, other meshes by height).
- `MeshBlend { width_m }`: soft seams where it meets the terrain or another blending surface.
- `ContactShadows { enabled, length_m, thickness_m, intensity }` on a camera: short shadows the cascades miss. On by
  default; `VEACH_DISABLE_CONTACT_SHADOWS=1` and `VEACH_DISABLE_MESH_BLEND=1` turn the passes off for A/B shots.

## In C++ without the toolbox

Implement `ScatterSource` (`radius_m`, `seed`, `layers`, and the canonical sampler: `radii` along directions,
`weights` per layer at points) and `ScatterBodies::add(frame, source)`. `veach::nature::place`, `place_cover` and
`place_canopy` (the far tier's trees) are pure functions a server can run.
