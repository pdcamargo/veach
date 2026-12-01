# Biomes and terrain features: shaping a planet from data

A planet's ground is two kinds of JSON file and, optionally, a little Luau ([spec](../specs/biomes/spec.md),
[ADR 0103](../adr/0103-biomes-and-terrain-features.md), [design](../research/13-biomes.md)). The toolbox's built-ins
are in [space/biomes/](../../space/biomes/); a project's own go in its `biomes/` folder. Humans and agents edit the
same files and see the result in the planet lab.

## The planet lab

```sh
build/debug/apps/planet-lab/veach-planet-lab --window                       # the slice planet at s = 0.1
build/debug/apps/planet-lab/veach-planet-lab --mcp --headless --rhi metal   # the same, for an agent
```

Keys: W/S/A/D move over the ground (speed follows the altitude), Q/E turn, R/F up and down, the arrows pitch, O jumps
to orbit, 1-9 switch the planet type's biomes (in blend order), F1-F9 its features, V cycles the weather overlay and
N/M move the weather shown 6 hours back and ahead ([weather guide](weather.md#seeing-it)). Edit a file in `biomes/` and the
planet rebuilds within a second (the window rescans the folder; `live = false` on `PlanetLab` stops that).

The same over MCP (the components are the lab's whole state):

```json
{"tool": "planet_find",   "arguments": {"feature": "space:temperate/volcanoes"}}
{"tool": "set_component", "arguments": {"entity": "camera", "component": "PlanetCamera",
                                        "value": {"latitude": -48.0, "longitude": 165.2, "altitude": 1500, "pitch": -10}}}
{"tool": "step_frames",   "arguments": {"count": 300}}
{"tool": "screenshot",    "arguments": {"path": "volcano.png"}}
{"tool": "set_component", "arguments": {"entity": "lab", "component": "PlanetLab",
                                        "value": {"disabled_features": "space:temperate/volcanoes", "hour": 10}}}
{"tool": "planet_point",  "arguments": {"latitude": -47.7, "longitude": 165.2}}
{"tool": "reload",        "arguments": {}}
{"tool": "planet_biomes", "arguments": {}}
```

`planet_biomes` lists the catalog, the feature kinds with their parameters and the last load error, and rescans
`biomes/` (headless runs find new files only then). `planet_point` gives the ground at a place: height, the height
the climate saw, temperature, moisture, each biome's mask and weight, what each feature adds in meters, the cave
field. `PlanetLab.hour` holds the sun at that local time over the camera (−1 lets the clock run);
`PlanetLab.planet_type` forces a type on the home planet.

Without the renderer, `veach-bench-planet` (release preset) reads the same terrain on the CPU: `preview --find
space:desert/canyons --size-km 8` writes a shaded relief of the place and its profile at true scale (shape checks in
seconds), `mouths --lat .. --lon ..` lists cave mouths and chambers to aim the lab's camera at, and `stream` measures
a governed descent's chunk demand and chunks/s (all take `--scale` and `--biomes DIR`, a folder of biome files layered
over the built-ins).

## A biome

```json
{
  "$schema": "../../schemas/biome.schema.json",
  "veach_biome": 1,
  "id": "mygame:redwoods",
  "version": 1,
  "envelope": { "priority": 15, "temperature": { "above": [6, 10], "below": [22, 26] }, "moisture": { "above": [0.6, 0.7] } },
  "features": [
    { "id": "ravines", "kind": "space:canyons@1",
      "params": { "profile": "valley", "wavelength": { "planet_m": 250000 }, "width": 0.04, "depth": { "m": 60 } } }
  ],
  "surface": [
    { "role": "soil", "palette": "soil", "rules": [{ "slope": { "below": [0.15, 0.3] }, "depth": "surface" }] }
  ],
  "scatter": [
    { "id": "trees", "density": 0.01, "rules": [{ "slope": { "below": [0.1, 0.2] }, "depth": "surface" }],
      "items": [{ "preset": "veach:spruce", "params": { "height_m": 40 }, "size_m": [30, 80], "collides": true },
                { "model": "models/stump.glb", "weight": 0.1 }] }
  ]
}
```

- **Windows** are `{"above": [from, to]}` (rises from 0 to 1), `{"below": [from, to]}` (falls to 0), or both.
- **The envelope** says where the biome is: temperature (C), moisture (0 to 1), altitude (a fraction of the body's
  relief above its sea level, or above its radius without a sea, from the planet features' height), and optionally `"patch": {"wavelength": {"planet_m": 500000},
  "above": [0.1, 0.3]}` for scattered regions. Biomes blend in priority order: each adds its features' change of the
  ground times its mask, so a higher priority wins where it is full. A biome with no envelope is everywhere (the
  base).
- **A tint** on a slot (`"tint": [0.3, 0.1, 0.045]`, linear) paints it that color on every body, scanned or
  palette, over the scan's light and shade: red sandstone walls on a scanned planet.
- **Rock beds and broken rock** on a slot: `"strata": 1` paints it with the body's colored beds (an erosion region's
  `strata.colors`, below: canyon walls banded by bed, talus the color of the beds above it); `"rock": 1` breaks its steep
  faces into joint blocks, cracks and ledges up close ([ADR 0122](../adr/0122-rock-beds-broken-rock-and-inland-canyon-country.md)).
- **Surface slots** are terrain layers by role (`grass`, `cliff`, `soil`, `beach_sand`, `rocky_ground`, `snow`,
  `red_sand`, `cracked`, `basalt`, `lava`, `salt`, `sandstone`, `ice`, `gravel`, `sand`) with ADR 0098 rules over
  altitude (fraction of the relief), slope, depth (`"surface"` is untouched ground), temperature and moisture, and a
  palette color (vegetation, rock, sand, soil, snow, ice, salt, lava, regolith) for palette planets. A role used by
  several biomes is one slot; a planet type's biomes may use at most six roles (VCH-146).
- **Scatter sets** grow trees, bushes, rocks, flora and grass carpets on the ground by the same rules (VCH-159,
  [ADR 0124](../adr/0124-scatter-as-data-in-tiers.md)): procedural models (a nature `preset` and/or `generator` with
  `params`) or handmade ones, with clusters (forests and clearings), `colors` (alien flora on palette bodies) and
  `cover` (grass carpets). Every key: [scatter](scatter.md).

## Features

| Kind | What | Parameters (defaults in the kind) |
|---|---|---|
| `space:continents@1` | continents and ridged ranges (planet types only) | `continent_wavelength`, `mountain_wavelength`, `amplitude` |
| `space:basins@1` | rolling basins, a moon's planetary band (planet types only) | `wavelength`, `octaves`, `amplitude` |
| `space:detail@1` | the meter band: rocks and hummocks (planet types only, usually in `finish`); with `shore` (a height) it grows from `shore_keep` (default 0.1) at the sea level to its whole strength that far above or below it, and never moves ground across the waterline ([ADR 0151](../adr/0151-lakes-and-rivers-from-drainage.md): no islets or puddles on a flat coast) | `wavelength`, `octaves`, `amplitude`, `shore`, `shore_keep` |
| `space:volcanoes@1` | cones with a caldera, scattered | `cell`, `chance`, `radius`, `height`, `caldera`, `caldera_depth`, `variation` |
| `space:craters@1` | bowls with a raised rim, scattered | `cell`, `chance`, `radius`, `depth`, `rim` |
| `space:canyons@2` | a deep meandering gorge: walls of rock layers (cliffs over benches), an inner gorge, side canyons and amphitheaters, buttes; or (`"valley"`) a smooth river valley | `profile`, `wavelength` (the course's meanders), `octaves`, `width` (rim to rim), `depth`, `widening`, `gorge`, `gorge_width`, `rim`, `buttes`, `tributaries`, `reach`, `layers`, `cliff`, `bench` |
| `space:canyons@3` | a canyon system: a meandering main canyon, side canyons and their forks eaten back into the plateau (amphitheaters, promontories), buttes and temples, walls of horizontal beds and formations (sheer cliffs over talus and benches) broken along joints, an inner gorge; or (`"valley"`) a smooth river valley | `profile`, `wavelength` (meanders), `octaves`, `width` (main canyon, rim to rim), `depth`, `widening`, `gorge`, `gorge_width`, `rim`, `buttes`, `tributaries`, `reach`, `forks`, `layers`, `formations`, `cliff`, `bench`, `joint_spacing`, `joints` |
| `space:canyons@4` | canyons@3 whose walls break into joint blocks: each block (meters across) stands out or back by a few meters, so cliffs, ledges and benches step across the joints; plateaus and floors stay whole ([ADR 0142](../adr/0142-canyon-walls-break-into-joint-blocks.md)) | canyons@3's, `blocks` (a block's width, `{"m": 16}`), `block_shift` (`{"m": 5}`), `block_joint` (0.12) |
| `space:canyons@2` | phase 2's gorge (superseded by @3; kept for saved universes, and the arid planet's badlands) | as @3 without `forks`, `formations`, `joint_spacing`, `joints` |
| `space:canyons@1` | phase 1's channels (superseded; kept for saved universes) | `profile`, `wavelength`, `octaves`, `width`, `depth`, `steps`, `sharpness` |
| `space:ranges@2` | mountain ranges: a chain along a long belt, the main divide down its middle, massifs and passes, a network of V valleys with sharp divides between, ridged spurs | `belt_wavelength`, `belt_width`, `wavelength` (the widest valleys' spacing), `height`, `octaves`, `warp`, `massifs`, `base`, `valleys` (octaves carved as valleys) |
| `space:ranges@1` | phase 2's ranges (superseded by @2) | `belt_wavelength`, `belt_width`, `wavelength` (ridge spacing), `height`, `octaves`, `warp`, `peaks`, `foothills` |
| `space:rifts@1` | rifts and trenches: a long straight-sided valley between stepped fault walls, raised shoulders, a flat floor | `wavelength`, `width`, `depth`, `floor`, `steps`, `shoulder`, `segments` |
| `space:escarpments@1` | cliff lines with layered faces; a high threshold leaves mesas and buttes | `wavelength`, `octaves`, `threshold`, `height`, `edge`, `layers`, `cliff` |
| `space:mesas@1` | stepped table-tops where a noise is high | `wavelength`, `octaves`, `threshold`, `height`, `steps`, `sharpness` |
| `space:dunes@1` | ridged waves | `wavelength`, `octaves`, `height` |
| `space:flats@1` | ground pulled toward a level: beaches, salt pans, swamps, sea ice; `level` may be an altitude, `{"altitude": 0}` (the sea level) | `level`, `strength`, `reach` |
| `space:shore@1` | ground stepped away from the sea level: `rise` × (2 smoothstep(-`band`, `band`, height - sea) - 1), a beach rising out of the water and a shelf under it, the waterline where it was | `rise`, `band` |
| `space:caves@3` | cave systems that follow the ground ([ADR 0152](../adr/0152-caves-follow-the-ground-and-sealed-cavities-are-not-drawn.md)): rounded passages (an ellipse with a flat floor) at a depth below the surface that dives to `depth` and comes back up to the air at mouths every few hundred meters (`dive`), climbing out toward the system's rim; domed chambers along them; a roof thinner than `roof` opens (a skylight) instead of standing as a shell; nothing is scattered at an opening. Never sealed mazes under the ground | `cell`, `chance`, `radius` (the systems), `width`, `height`, `wavelength` (the course's), `depth`, `dive`, `mouth` (how far above the ground a mouth's center is), `roof`, `chambers`, `chamber_height`, `roughness` |
| `space:caves@2` | phase 2's cave systems on rock-bed levels (superseded by @3: sealed mazes at every level, box-shaped passages; kept for saved universes) | `cell`, `chance`, `radius` (the systems), `spacing` (between levels), `height`, `width`, `wavelength`, `undulation`, `chambers`, `chamber_height` |
| `space:caves@1` | phase 1's tunnels anywhere in the band (superseded: the band cannot be proven solid) | `wavelength`, `octaves`, `width`, `size` |
| `space:graph@1` | your own field-graph nodes ([procgen guide](procgen.md)) | `nodes`, `output` |

Horizontal lengths are `{"planet_m": x}` (scale with the planet: the same landforms at every scale) or `{"m": x}`
(never scale). Heights are `{"relief": f}` (of the body's relief), `{"planet_m": x}` (scales like relief) or
`{"m": x}`. A feature's `"enabled": false` keeps it in the file but out of the terrain.

**From scratch** with `space:graph@1`: your nodes read `p` (planet meters), `q` (meters), `ps` and `qs` (the same
projected onto the body's sphere), `height`, and in a biome `temperature`, `moisture` and `altitude`; `output` names
the node that is the new height. Read `ps`/`qs` for anything finer than the height it adds: a noise at `p` changes
with the altitude it is sampled at, so a kilometer-high feature a few kilometers across folds over itself; on the
sphere it is a heightfield ([ADR 0108](../adr/0108-landforms-on-the-sphere-and-local-box-ranges.md)).
`veach:strata@1` turns a height into rock layers (cliffs over benches), `veach:fold@1` folds a value onto levels
([procgen guide](procgen.md)).

### Canyons that look like canyons

`space:canyons@3` ([ADR 0114](../adr/0114-canyon-systems-mountain-chains-and-chunk-programs.md)) cuts an erosion e
(0 on the plateau, 1 at the river) from a drainage network: the main canyon (`width` rim to rim, breathing by
`widening`, meandering at `wavelength`), side canyons a third as wide whose floors rise from the main floor to the
plateau `reach` half widths out (`tributaries`: how deep they join), their forks a third as wide again (`forks`),
chutes on walls already cut, ragged rims (`rim` scales the erosion by 1 ± rim, never pitting the plateau) and buttes
and temples where a noise stops the erosion short (`buttes`). The cut surface is notched along joints
(`veach:cells@1` walls `joint_spacing` apart, `joints` of a bed deep) and layered over its absolute height: `layers`
beds through the depth (each with a `cliff` share of hard rock and a `bench` slope) inside `formations` thicker units,
so the same beds run through every wall and butte. An inner gorge is cut below the floor (`gorge` of the depth,
`gorge_width` of the half width). Color the walls with a slot on steep ground and a `tint`, the benches with one on
flat ground.

`veach-bench-planet preview --find space:desert/canyons --size-km 30` shows the system's plan in seconds.

```json
{ "id": "terraces", "kind": "space:graph@1", "params": { "output": "out", "nodes": [
    { "id": "n", "type": "veach:fbm@1", "inputs": { "p": "p" }, "params": { "wavelength": { "planet_m": 90000 }, "octaves": 2 } },
    { "id": "t", "type": "veach:terrace@1", "inputs": { "x": "n" }, "params": { "steps": 6, "sharpness": 8 } },
    { "id": "lift", "type": "veach:remap@1", "inputs": { "x": "t" }, "params": { "from": [-1, 1], "to": [0, 120] } },
    { "id": "out", "type": "veach:add@1", "inputs": { "a": "height", "b": "lift" } } ] } }
```

## A planet type

```json
{
  "veach_planet": 1, "id": "space:temperate", "version": 1, "priority": 30,
  "when": [{ "habitable": true }, { "atmosphere": ["space:atmosphere.temperate"] }],
  "climate": { "greenhouse_k": 33, "mean_c": [14, 24] },
  "colors": "scanned", "cave_depth_m": 500, "sea_level": { "cover": [0.35, 0.75] },
  "features": [{ "id": "continents", "kind": "space:continents@1" }, { "id": "volcanoes", "kind": "space:volcanoes@1" }],
  "finish": [{ "id": "detail", "kind": "space:detail@1" }],
  "biomes": ["space:grassland", "space:desert", "space:coast", "space:highlands", "space:snowfields"]
}
```

The highest-priority type whose `when` holds claims a body (`atmosphere` kinds, `habitable`, `moon`,
`temperature_k` [lo, hi)); a type without `when` claims whatever is left. The climate: temperature is the body's mean
(plus `greenhouse_k`, clamped to `mean_c`) + `equator_c` − `pole_drop_c` sin² latitude − `lapse_c` × altitude ±
`wobble_c`; moisture is a continental noise, a little drier up high, times `moisture_scale` plus `moisture_bias`.
`sea_level` sets the body's sea ([ADR 0115](../adr/0115-moons-by-formation-and-seas-by-cover.md)): a fraction of the
relief above the radius (`0.28`), or `{"cover": [lo, hi]}`, the share of the surface under it, drawn per body (the
mean of two uniform draws, so middle values are common) and found from the planet features' heights; add
`"frozen": true` for ice instead of water (the biomes shape the ice: the cold type's `space:sea_ice`). Altitude is
measured from it, so 0 is the shore on every body: the coast biome's beaches and shelves sit at 0 whatever the level.
The ocean is the ground below it that reaches the open sea; a cut-off hollow below it stays dry (nothing floods, ADR
0106). The built-ins: temperate a third to three quarters of the surface, arid a twentieth to a sixth, cold a sixth to
almost half (frozen), airless none. The [water guide](water.md) covers the sea itself.

## Erosion

A planet type can erode regions of its ground once, when a body is generated ([ADR 0118](../adr/0118-terrain-from-generated-erosion-maps.md),
[spec](../specs/erosion/spec.md)): rivers carve drainage networks, soft beds retreat under hard ones, debris piles as
talus. The result is cached and the terrain reads it as maps; noise still adds the fine detail.

```json
"erosion": { "regions": [ {
  "id": "canyon", "at": "space:desert/canyons",
  "avoid": ["ranges", "volcanoes", "rifts"],
  "size": { "relief": 12 }, "nodes": 1024, "blend": 0.15,
  "input": { "space:desert/canyons": { "kind": "space:canyons@4", "params": { "profile": "valley", "forks": 0 } } },
  "exclude": ["detail"],
  "inland": { "relief": 8 }, "max_latitude": 45, "seek": "area",
  "erosion": { "iterations": 400, "incision": 0.03, "weathering": 0.06, "routing": "mfd", "diffusion": 0.15,
               "channel": 400, "sediment_decay": 0.04 },
  "strata": { "thickness": 0.03, "cliff": [0.25, 0.55], "bench": 0.2,
              "colors": { "formations": [ { "color": [0.88, 0.80, 0.66], "beds": [1, 2] },
                                          { "color": [0.70, 0.34, 0.18], "beds": [2, 3] } ] } },
  "detail": { "keep": 0.2 }
} ] }
```

- **Where**: centered where the `at` feature (`<owner id>/<feature id>`, or the planet type's own feature by its id,
  which stays the type's own under `extends`) changes the ground most, less what the `avoid` features change there, on
  ground above sea level (a body where it shapes no dry ground gets no region); a square `size` reliefs on a side (lengths follow the relief, so the landform keeps its
  proportions at every scale), `nodes` a side (the cost grows with its square), fading out over the outer `blend` of
  the side. `inland` ({"relief": 8}) keeps the center that far from open sea (the ocean mask: a dry basin below sea
  level is land), so canyon country is dry and its rivers leave through the region's border; `max_latitude` (degrees)
  keeps it out of the polar winter; `"seek": "area"` centers it where the feature changes the most ground over the
  square rather than at its deepest point. `coast` ({"relief": 3}) asks the opposite of `inland`: open sea within
  that distance, so the region's rivers run into the sea inside it.
- **The ground it starts from**: the terrain with `input` params for the named features (inside the region the terrain
  uses them too: a canyon starts as a smooth valley network and the erosion cuts its walls), without the `exclude`d
  features (fine detail, added back over the eroded ground at `detail.keep` of its strength).
- **`erosion`**: `iterations`; `incision` (stream power per iteration: a river lowers its bed by incision ×
  erodibility × √area × slope), `channel` (nodes of area before water cuts a channel); `weathering` (a fraction of a
  node per iteration that exposed rock steeper than `weathering_slope` wears back, times its bed's rate);
  `routing` (`"mfd"`: water spreads to every lower neighbor, so a plateau grows a few side canyons instead of a comb
  of parallel rills; `"d8"`, the default: all of it to the steepest); `diffusion` (0 to 0.15: hillslope creep across
  slopes gentler than `diffusion_slope`, which fills small rills and sets how far apart side canyons are);
  `talus_rate`, `talus_steps`, `sediment_talus` (debris's angle of repose, tan), `sediment_erodibility`,
  `sediment_decay` (the share of loose debris that leaves each iteration), `shield` (in nodes: sediment that thick
  halves weathering), `roughness`, `flood_every`, `drainage_every`, `uplift` ({"relief": f} over the run), `rock`
  (rates for a region without strata: `erodibility`, `weathering`, `talus`).
- **`strata`**: beds `thickness` reliefs thick over absolute height, each a soft part under a hard part that is `cliff`
  of the bed; `hard` and `soft` rates. The same beds are laid over the eroded ground as `veach:strata@1` (`bench`), so
  the cliffs the erosion left sharpen at any distance. `colors` (display data, not in the cache key): `formations`
  from the plateau (the region's 90th-percentile height) down, each a `color` (sRGB) and a run of `beds` ([lo, hi],
  drawn per run), the list repeating below; `soft` (how much darker a bed's soft part is), `vary` (each bed's
  brightness, either way). Slots with `"strata"` show them.
- **`detail`**: `keep` (the excluded detail's strength inside), `beds` (0 to 1), `wetness` (the drainage makes the
  surface's moisture field wetter: green valley floors), `talus` (thick debris does), `cliffs` (rock detail on the
  region's steep walls, [ADR 0142](../adr/0142-canyon-walls-break-into-joint-blocks.md): `slope` [lo, hi] (the eroded
  ground's rise over run where it fades in; the map gains a `slope` channel), `cell_m`, `depth_m`, `joint` (joint
  blocks that move the beds up or down), `beds_m`, `cliff`, `bench` (thin beds that break a wall into ledges)).
- **Rivers end at the sea**: ground below the body's sea level where the ocean mask has open sea is held; a basin below
  sea level cut off from it erodes like land.
- **`water`** (rivers and lakes, [ADR 0151](../adr/0151-lakes-and-rivers-from-drainage.md), [water guide](water.md#lakes-and-rivers)):
  `rivers` (`area`: the share of the region's area draining through a node where a river starts; `full`: the share at
  which it is `width_m[1]` wide and `depth_m[1]` deep; `width_m`, `depth_m` [lo, hi]; `bank_m`: its surface under the
  ground it crosses; `bank_slope`; `manning`; `smoothing`), `lakes` (`count` basins dug behind dams on valley floors
  draining `on` [lo, hi] of the region, `radius_m`, `depth_m`, `rise_m` (the water over the valley floor),
  `spacing_m`, `border`; `min_depth_m`, `min_area_m2`: natural depressions this deep and large hold lakes, smaller
  ones fill), `calm_m` [lo, hi] (the meter band is off within the first of the water, whole past the second),
  `banks_m` and `wetness` (wet, greener banks; nothing scattered within about two thirds of `banks_m`), `dry_m`. The
  map gains channels `water`, `level`, `flow_e`, `flow_n`, `calm`, `bank`.
- **Cached** under the project's `.veach/cache/erosion/` (`VEACH_CACHE_DIR` overrides), one file per region keyed by
  everything it is made from: the first build of a body generates it (seconds), later ones read it. Switch a region off
  like a feature: `disabled_features = "space:temperate/erosion.canyon"`. Each region is also a feature of the query
  (`<type>/erosion.<id>`), so `planet_find` finds it; `veach-bench-planet preview --erosion-out PREFIX` writes what
  the erosion did.

## Override, extend, add

- **Replace** a built-in: a file in `biomes/` with its id.
- **Patch** a built-in: `"extends": "space:desert"` in a file with the same id. Objects merge, arrays replace (RFC
  7386): to change one feature, give the whole `features` list.
- **Derive** a new one: `"id": "mygame:red_desert", "extends": "space:desert"`.
- **Add a biome to a planet**: patch the planet type's `biomes` list (`"extends": "space:temperate"`).

Bump `version` when you change what a biome produces: a saved universe pins its bodies' terrain (ADR 0055).

## Hooks

A biome may name a hook (`"hook": "lava.biome.luau"`, next to the file) and the numbers it writes, with defaults
(`"hook_outputs": {"volcano_chance": 0.4}`). Feature parameters read them: `{"hook": "volcano_chance"}`. The hook runs
once per body in the generator sandbox ([ADR 0070](../adr/0070-generator-sandbox-rules.md): strict Luau, no `^`,
canonical `math`, `ctx.random`), with the body's physical record as `ctx.params` (`radius_m`, `gravity`,
`temperature_k`, `relief_m`, `habitable`, `moon`, `atmosphere`, and the defaults):

```lua
--!strict
return function(ctx, _inputs, outputs)
	local heat = math.clamp((ctx.params.temperature_k - 200) / 300, 0, 1)
	buffer.writef64(outputs.volcano_chance, 0, 0.2 + 0.35 * heat + 0.05 * ctx.random(1))
end
```

## In C++

```cpp
#include <veach/space/biomes.hpp>
auto catalog = veach::space::build_biome_catalog(project_files, hook_reader);
auto terrain = veach::space::planet_terrain(system, body, *catalog, {.disabled_biomes = {"space:desert"}});
veach::space::TerrainPoint p = (*terrain)->query(position);   // what planet_point returns
```

`UniverseModule` builds home and its moons this way from the world's `Biomes` service (`veach/space/biome_module.hpp`);
`Universe.terrain = "legacy"` keeps the first slice's fixed graphs. Screenshots and measurements:
[spikes/biomes](../research/spikes/biomes/README.md).
