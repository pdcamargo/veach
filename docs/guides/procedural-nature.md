# Procedural nature: plants, rocks and ground cover

How to put generated trees, bushes, alien flora, rocks and grass in a world, steer their look from data or Luau, and
iterate on them in the plant lab. Decision: [ADR 0117](../adr/0117-procedural-nature-parametric-skeletons.md); spec:
[procedural models](../specs/procedural-models/spec.md); survey: [research](../research/vegetation-and-rocks.md).

Placed by the thousand on a planet's ground, from biome scatter sets, with wind, LODs and far impostors: see
[scatter](scatter.md).

## Drawing one

Import the module and register the materials in the app's CMake:

```cpp
engine.import<veach::NatureModule>();
```

```cmake
veach_add_nature_materials(my-game-lib)
veach_add_scene_shaders(my-game-lib NAMESPACE my_game_shaders)
```

Then any entity with a transform and a `ProceduralModel` draws it:

```lua
local tree = veach.spawn("tree")
tree:set(c.Transform, { translation = veach.position(0, 0, 0), rotation = veach.quat.identity(), scale = vector.one })
tree:set(c.ProceduralModel, {
	preset = "veach:oak",             -- a starting point (below); "" for a bare generator
	generator = "",                   -- "" = the preset's; or "veach:plant@1", "veach:rock@1", "veach:grass@1"
	params = '{"height_m": 9, "leaves": {"color": [0.3, 0.1, 0.4]}}',  -- JSON merged over the preset's
	seed = "7",                       -- decimal, 64-bit
	lod = 0,                          -- 0 finest .. 3
})
```

The same component is set from C++ (`veach::ProceduralModel{...}`) or over MCP (`set_component`). The entity gets a
`RuntimeMeshInstance` and a `ProceduralModelInfo` (cache key, LOD count, triangles, height, width, and the error when
the parameters are wrong). Entities with equal preset, generator, parameters and seed share one model: a forest of
one species and seed is one mesh.

Parameters are checked: a misspelled key, a value out of range or an unknown choice logs `nature.invalid_params` with
the path and the fix (`'leaves.colour' unknown — did you mean 'color'?`) and draws nothing.

## Presets

| Preset | Generator | What |
|---|---|---|
| `veach:oak` | plant | spreading crown, oak sprigs (Quixel atlas when present) |
| `veach:birch` | plant | slender, white bark, small leaves |
| `veach:spruce` | plant | conical, whorled drooping branches, needle sprays |
| `veach:willow` | plant | weeping shoots with long leaves |
| `veach:palm` | plant | ringed curved trunk, drooping fronds |
| `veach:bush`, `veach:fern` | plant | shrub; rosette of fronds |
| `veach:wildflowers`, `veach:flowering_bush` | plant | a clump of stems with daisy-like heads (recolor the petals with `leaves.color`); a shrub in pink bloom |
| `veach:fallen_log`, `veach:fallen_branch`, `veach:stump` | plant | forest-floor clutter: a mossy trunk lying down (`lying`), a twiggy branch with dry leaves, a broken stump |
| `veach:mushrooms`, `veach:fly_agaric` | mushroom | a cluster of small brown mushrooms; red white-spotted toadstools |
| `veach:alien_mushroom` | mushroom | tall mushrooms with wide glowing teal caps |
| `veach:alien_bloom`, `veach:alien_frond` | plant | a cup of wide orange petals; a tall rosette of golden feathery fronds |
| `veach:alien_spiral` | plant | helical coiled stems, ring leaves |
| `veach:alien_bulb` | plant | swollen succulent stems, glowing pods |
| `veach:alien_fan` | plant | whip stems with fans in whorls |
| `veach:alien_tendril` | plant | weeping red tendrils with spikes |
| `veach:boulder`, `veach:chipped`, `veach:strata`, `veach:pebble` | rock | mossy boulder, sharp facets, layered sandstone, pebble |
| `veach:alien_crystal`, `veach:alien_ridged` | rock | spiky glowing host rock; ridged porous outcrop |
| `veach:meadow`, `veach:dry_grass`, `veach:alien_stalks`, `veach:reeds` | grass | ground cover clumps (cards); tall reeds with seed heads for wet ground |
| `veach:meadow_blades`, `veach:tall_blades`, `veach:alien_blades` | blades | tiles of geometric grass blades ([grass](grass.md)) |

`veach::nature::presets()` lists them with their parameters (engine/nature/src/presets.cpp).

## Plant parameters (`veach:plant@1`)

A trunk, then `levels` of branches (0 to 3), then leaves on the last level (or from `leaves.from_level`). Angles are
degrees, sizes meters.

- `height_m` (8; 0.02 to 200): the trunk's length. `crown`: how branch length varies up the trunk: `conical`,
  `spherical`, `hemispherical`, `cylindrical`, `tapered` (default), `flame`, `inverse`, `tend_flame`.
- `trunk`: `radius` (0.03 of the height), `taper` (0.85: the tip's radius is 1 − taper of the base's), `flare`
  (root flare), `bulge` and `bulges` (swellings along it), `curve` (total bend), `curve_v` (wiggle), `twist` (the bend
  turns around the stem: helices and coils), `gravity` (+ bends up, − droops), `sides`, `segments`.
- `levels[i]`: `count` (children per parent), `start` (where on the parent they begin, 0 to 1), `length` (of the
  parent's), `length_v`, `angle` and `angle_v` (from the parent), `rotate` (phyllotaxis, 137.5), `radius` (of the
  parent's there), `taper`, `curve`, `curve_v`, `twist`, `gravity`, `bulge`, `bulges`, `sides`, `segments`. Arrays
  replace whole when merged over a preset: give every level.
- `leaves`: `count` per stem, `size_m`, `size_v`, `aspect` (width / length of a card), `angle` (from the stem),
  `bend` (curl along the card; with `segments` > 1 fronds arch), `start`, `roll`, `normals` (how much the normals
  lean out of the crown, for volume-like shading), `arrangement` (`along`, `tips`, `whorls`), `from_level`.
  The shape: `shape` (`broad`, `oval`, `lanceolate`, `needle`, `heart`, `lobed`, `frond`, `round`, `ring`, `spike`,
  `fan`, `sprig`) sets defaults for `width`, `widest`, `tip`, `lobes`, `lobe_depth`, `slant`, `serration`, `vein`,
  `hole`, `notch`, each overridable. Color: `color`, `color_tip`, `color_v` (variation), `glow` (nits), `roughness`.
  `scan` and `cells`: an atlas (below).
- `bark`: `color`, `ridges`, `depth`, `plates`, `lichen`, `lichen_color`, `tile_m`, `roughness`, `scan`.
- `lying` (false): the plant turned onto its side, the trunk along +X centered on the origin and resting on the ground:
  a fallen log or branch (scatter it with `align` near 1).

## Rock parameters (`veach:rock@1`)

`size_m`; `scale` (ellipsoid axes, e.g. `[1, 0.7, 0.85]`); `facets`, `facet_depth`, `roundness` (chips and how worn
their edges are); `noise`, `noise_scale`, `octaves`, `ridged`, `detail` (relief); `strata`, `strata_count`,
`strata_tilt` (layers with eroded lips); `spikes`, `spike_length`, `spike_sharpness` (crystal-like growths); `base`
(flattened bottom); `resolution` (LOD 0 grid; LODs halve it). Look: `color`, `color2`, `banding`, `grit`, `cavity`,
`moss`, `moss_color`, `glow`, `glow_color`, `roughness`, `scan` (projected triplanar). Variety: `tint` (rgb, multiplies
the color, scan or procedural: blue boulders on an alien body) and `color_v` (0 to 1: each seed, so each scatter
variant, comes out lighter or darker, warmer or cooler, with more or less moss).

## Mushroom parameters (`veach:mushroom@1`)

A cluster of `count` mushrooms within `spread_m`, the biggest in the middle, stems leaning out (`lean`, a share of the
height), each a stem (`stem`: its radius, a share of the height; `foot`: how it swells at the ground) and a cap turned
on a lathe: `height_m`, `size_v`, `cap` (its radius, a share of the height), `dome` (0 a flat disc, 1 a dome, 2 a
bell), `point` (0 round, 1 a cone), `droop` (how far the rim curls down), gills under it. Look: `color` (the cap's
middle), `color_rim`, `color_stem`, `color_gills`, `spots` and `color_spots`, `color_v`, `glow` (nits, on the cap),
`roughness`, `sides`.

## Ground cover parameters (`veach:grass@1`)

Clumps of cards for sparse cover (tufts, stalks). Meadows and carpets are `veach:blades@1` tiles: [grass](grass.md).

`cards`, `height_m`, `height_v`, `width_m`, `radius_m` (clump), `lean`, `curl`, `segments`; what each card draws:
`blades`, `blade_width`, `style` (`blades`, `stalks`, `fronds`, `tendrils`); `color`, `color_tip`, `color_v`,
`root_dark`, `normals`, `glow`.

## Scans and atlases

A material's `scan` names a folder under the local assets (`local-assets/`, or `VEACH_LOCAL_ASSETS`): its
`*_Albedo`/`*_BaseColor` (with `*_Opacity` as alpha) and `*_Normal` are cooked once to BC7, with mips that keep a
cutout's coverage, and cached in `local-assets/cache/nature/`. A leaf atlas takes `cells: [columns, rows]` (at most 16
each); every card picks a sprite. Without the folder the material draws its procedural look from the same parameters,
so a preset works on every machine. Scans are third-party assets and are never committed.

## How leaves and grass are drawn

So foliage holds still under temporal AA and reads green ([ADR 0133](../adr/0133-foliage-that-holds-still-and-reads-green.md),
[findings](../research/spikes/foliage/README.md)):

- **Coverage follows the pixel.** Every alpha test filters by the pixel's footprint: a scan's alpha comes from the mip
  its color does (cooked to keep a cutout's coverage); a grass card's blades merge in pairs once a blade and its gap
  span under four pixels (fewer, wider blades, the same coverage); fronds' leaflets and leaves' lobes and teeth fade
  into their average width. Photo mode draws every blade.
- **Leaves face the viewer.** Leaf normals lean out of the crown (`leaves.normals`); the part across the card follows
  the side the camera sees, so a crown seen through its leaves' backs shades like its front.
- **Light comes through.** Leaves transmit 0.4 of their color, grass blades 0.3, deepened in hue: a light behind a card
  and the sky's light on its far side reach the viewer (`SurfaceSample::transmission`). Not yet per species, nor in
  photo mode.

## The plant lab

`veach-plant-lab` (apps/plant-lab) lays out a specimens file in rows: `specimens.json` by default,
`specimens/earth.json`, `alien.json`, `rocks.json` and `lods.json`. Each item is a `preset` and/or `generator` with
`params`, a `seed`, `variants` (seeds seed, seed + 1, ...), a `lod` and a `label`; the file also sets `gap_m`,
`row_gap_m`, the `ground` (`scan`, `tile_m`, `color`) and the `grass` (a ground-cover item plus `count`, `radius_m`,
`variants`). Save the file and the rows rebuild; only changed models regenerate.

Keys: arrows or left-drag orbit, Q/E or the wheel zoom, N/B next and previous specimen, 0 the overview, L the next
LOD, G grass on and off, R reload. Its state is `PlantLab` (file, live, hour, focus, lod, grass) and `PlantLabCamera`
(yaw, pitch, distance), so Luau and MCP drive it the same way; `PlantLabReadout` reports the specimens, the focus and
the triangles drawn. Views for screenshots are in `apps/plant-lab/scripts/shots/`:

```sh
VEACH_LOCAL_ASSETS=$PWD/local-assets build/debug/apps/plant-lab/veach-plant-lab --rhi metal --headless --frames 24 \
    --script scripts/shots/oak_close.luau --screenshot oak.png
```

## Adding a generator

A generator is a `veach::nature::Generator`: an id with a version (`mygame:mushroom@1`), a `resolve(params)` that
validates and fills defaults (engine/nature/src/build.hpp's `Params` does the checking and the error messages), and a
`generate(resolved, seed)` that returns a `veach::nature::Model`, canonically (only `+ - * /`, `sqrt`, `floor`,
`veach::dmath` and `veach::hash`). Register it before entities ask for it:

```cpp
veach::services(world).get<veach::NatureModels>().generators().add({"mygame:mushroom@1", "Mushrooms", resolve, generate});
```

Commit a hash of its output in a test (as tests/nature_tests.cpp does) so Windows CI checks it. Changing what a
version generates breaks every cache of it: bump the version instead.
