# Terrain materials: scanned layers, rules and palettes

Voxel terrain draws with up to six surface layers per body, placed by rules you write and blended per pixel
([spec](../specs/terrain-materials/spec.md), [ADR 0098](../adr/0098-terrain-materials.md)). Three pieces:

| | What | Where |
|---|---|---|
| Layer library | the game's surfaces (grass, rock, sand...), cooked to two BC7 texture arrays | `veach/runtime/terrain_surface.hpp` |
| Surface | one body's slots: a layer, its rules, its color mode | `veach/runtime/terrain_surface.hpp` |
| TerrainMaterial | the shader that blends them | `engine/render/shaders/terrain/terrain_material.slang` |

The space toolbox builds surfaces for its planets itself (`veach/space/surface.hpp`); a game on the toolbox only
supplies the library.

## Register the material

```cmake
veach_add_terrain_material(my-app)               # before veach_add_scene_shaders
veach_add_scene_shaders(my-app NAMESPACE my_shaders)
```

An app that draws a surface without registering it logs `material kind 'TerrainMaterial' is not registered`.

## A layer library

```json
{
  "scans": "quixel", "cache": "cache/terrain-layers", "size": 2048,
  "layers": [
    { "name": "grass", "scan": "Grass_Wild_pjwbe0_2K_surface_ms", "tile_m": 2.0 },
    { "name": "cliff", "scan": "granite_rock_face_vissbgb_2k", "tile_m": 4.0,
      "fallback": { "color": [0.48, 0.46, 0.43], "roughness": 0.75, "relief": 1.0, "grain_m": 0.6 } }
  ]
}
```

```cpp
auto config = veach::read_terrain_library_config(json, local_assets_dir, veach::space::surface_layers());
auto library = veach::load_terrain_library(config->layers, config->settings, jobs);
veach::services(world).provide<veach::TerrainLayers>(layers);   // {library}: the toolbox's UniverseModule uses it
```

- **Scans.** A folder per layer; files are found by their names' endings: `_BaseColor` or `_Albedo`, `_Normal`,
  `_Roughness` (or `_Gloss`), `_AO`, `_Displacement` (or `_Bump`), JPEG or PNG. Color and normal are required. A
  Megascans JSON next to them gives the tile (`scanArea`) unless `tile_m` does. Normal maps of either green convention
  work: the cooker checks them against the height map.
- **Tiles** are rounded to 16 / n m (16, 8, 5.33, 4, 3.2, 2.67, 2, ... 0.25): chunk origins are multiples of 16 m, so
  such a tile continues across every chunk border.
- **The cache** holds each cooked layer as two KTX2 files and a JSON of its means, keyed by the sources' names, sizes
  and times and the size. 15 layers at 2048 cook in about 4 s on the M5 Max (release); a cache hit decodes nothing.
- **Fallbacks.** A missing or incomplete folder is a procedural layer (tileable noise height, normal, AO, the fallback
  color); a library with no scans at all is 256x256 RGBA8. Layers without a `fallback` take the one of their name in
  the defaults you pass (the toolbox's roles).

### The slice's library

`apps/slice/terrain_layers.json` maps the toolbox's roles to the Quixel Megascans surfaces the owner downloaded from
Fab. They are **never committed**: they live in `local-assets/quixel/` at the repository root (gitignored; manifest in
its README), and the cache in `local-assets/cache/`. `VEACH_LOCAL_ASSETS=/path/to/local-assets` points the slice
elsewhere (a worktree uses the main checkout's). Without the folder the slice draws the procedural stand-ins.

## A surface

```cpp
using W = veach::TerrainWindow;  // {lo0, lo1, hi0, hi1}: 0 below lo0, 1 from lo1 to hi0, 0 above hi1
constexpr float big = std::numeric_limits<float>::max();
veach::TerrainSurfaceDesc desc{.name = "hills", .up = veach::TerrainUp::y, .datum_m = 0.0};
desc.slots = {
    {.layer = *library->find("grass"), .rules = {{.slope = W{-big, -big, 0.12f, 0.22f}}}},
    {.layer = *library->find("cliff"), .rules = {{.slope = W{0.16f, 0.30f, big, big}},      // steep ground ...
                                                 {.depth = W{1.6f, 2.6f, big, big}}}},   // ... or deep in a dig
    {.layer = *library->find("soil"), .rules = {{.depth = W{0.08f, 0.3f, 1.8f, 2.8f}, .strength = 4.0f}},
     .use_palette = true, .palette = {0.12f, 0.06f, 0.04f}},
};
desc.fields = [](std::span<const veach::math::dvec3> p, std::span<std::array<float, 2>> out) { /* thread-safe */ };
auto surface = veach::TerrainSurface::make(library, desc);
terrain.add(frame, body, {.materials = {*(*surface)->material(store)}, .surface = *surface});
```

- **Inputs.** Altitude above the datum (`radial`: |p| − datum; `y`: y − datum), slope = 1 − cos(angle from up) (0.29 at
  45°, 0.5 at 60°), depth below the generated surface (non-zero only in chunks an edit touches), and the two fields
  your function returns per vertex (body-frame positions in, called on chunk jobs). A slot's weight is the largest of
  its rules, each the product of its windows times its strength; the six weights are normalized per vertex.
- **Keep it canonical** if your game hashes or replays anything that depends on it: fields from procgen programs and
  + − × ÷ √ only. The weights are then the same bits everywhere (`[terrain_materials.AC3]` commits a hash).
- **Color modes.** By default a slot shows its scan's color. `use_palette` paints `palette` (linear RGB) times the
  scan's luminance over its mean (`palette_contrast` scales it): the scan's light and shade in the planet's color.
  Far away, where only the scan's mean is left, that ratio is 1: a palette body from orbit shows exactly `palette`.
- **Look settings** on the desc: `macro_strength` (large-scale brightness variation), `height_blend` (how much the
  layers' heights decide their borders), `triplanar_sharpness`, `fade_start` / `fade_end` (detail fades by the pixel's
  footprint relative to each tile), `ao_strength`, `normal_scale`.

### Rock beds and broken rock

[ADR 0122](../adr/0122-rock-beds-broken-rock-and-inland-canyon-country.md): canyon walls banded by bed, cliffs that
break into blocks up close.

```cpp
desc.strata.bottom_m = -600.0;   // altitude of the first bed's base (above the datum)
desc.strata.thickness_m = 57.0;  // every bed's height
desc.strata.beds = {{.soft = {0.30f, 0.07f, 0.03f}, .hard = {0.38f, 0.09f, 0.04f}, .hard_from = 0.12f}, ...};  // linear
desc.slots[1].strata = 1.0f;     // the cliff slot takes the beds' colors
desc.slots[1].rock = 1.0f;       // and breaks into joint blocks up close
desc.rock.block_m = 7.0f;        // TerrainRockDetail: joint spacing, course height, laminae, tilt, cracks
```

- **Strata** (`TerrainStrata`): a column of beds over altitude, bottom up; below the first and above the last, the end
  beds go on. A slot's `strata` share repaints its color with the bed at the pixel's height, keeping the scan's light and
  shade. On ground gentler than `bare` (a slope window), the slot shows the mean of the beds from its height to
  `talus_beds` above, times `talus_light`: debris is the color of the walls it fell from. A pixel spanning several beds
  shows their mean, so bands stay steady from orbit. The beds need no slots or vertex data: they are three rows of the
  layer table.
- **Rock** (`TerrainRockDetail`, a slot's `rock` share): on faces steeper than `faces`, vertical joints `block_m` apart
  crossed by courses `block_height` × `block_m` high make blocks, each tilted by up to `tilt`, cracks darkened by up to
  `crack`; finer facets and laminae `ledge_m` apart, and dark streaks down the face. Normals and shade only, each scale
  faded by the pixel's footprint: from a few hundred meters on, only the scans and the bands remain.

## Far terrain

A vertex's weights are only as fine as its chunk's triangles, which far away span kilometers. So past a pixel
footprint of `far_from_m` (0.04 m) and fully from `far_to_m` (0.25 m), about 60 to 400 m away at 1440p, the material
evaluates the rules itself per pixel ([ADR 0104](../adr/0104-far-terrain-weights-and-lod-cross-fades.md)): altitude
and slope from the pixel, depth 0, and the fields from a **field map**. Borders then follow the ground's contours at
any distance, and never get thinner than a pixel.

- **The field map.** A radial surface with `fields` gets one: TerrainModule bakes it once on the job system (the
  fields at each of `field_map_size`² octahedral directions, at the datum and `field_map_height_m` above it), then
  attaches it to the material (`TerrainSurface::attach_field_map`); the log says `far terrain's field map (1024x1024)
  baked in ... s`. Per pixel the two shells are interpolated linearly in altitude, so make `field_map_height_m` span
  the range where your fields are linear in height (the toolbox: the body's relief). Until it is attached, far
  terrain keeps the vertices' weights.
- **What counts far away:** up to four rules per slot (`terrain_far_rules`), the first ones that can show at depth 0;
  a rule only a dig shows is left out. Keep the rules that matter from orbit first.
- **Flat bodies with fields** (`TerrainUp::y`) have no map: their weights stay the vertices' at every distance. A
  surface without fields needs none. `field_map_size = 0` turns far weights off for bodies with fields.

## What the shader does

Per pixel: read the six weights (far away, evaluate the rules instead and cross-fade, above); per layer with weight, sample both arrays triplanar in the chunk's object space (the
body frame) at a near tile and a far one (about 2.7 times larger), varying the near one by the far one; past each
scale's fade, the layer's mean color and roughness stand in (no texture read). Then height blending (weight plus
height near the best wins: sand fills the cracks between stones), a low-frequency noise in the body frame against
tiling, AO into the color, and the bumps added to the vertex normal. Slots with `strata` take the beds' colors at the
pixel's altitude; slots with `rock` add the broken-rock normals and shade on steep faces near the camera. From orbit
only the means (and the bands) remain, so a planet shows the colors of its ground.

## The space toolbox's surfaces

`space::surface_desc(system, body, library, colors)` picks a biome set from the body (temperate on potentially
habitable planets; arid, cold or airless otherwise), places its roles (`space::surface_layers()`: grass, beach_sand,
cliff, rocky_ground, snow, soil, red_sand, cracked, basalt, lava, salt, sandstone, ice, gravel, sand) with climate
fields (temperature in °C from the body's mean, latitude and height; moisture from continental noise), and colors:
the scans' on habitable planets, palettes from the star and the body's rock elsewhere. Airless bodies take regolith
instead of the rock pick: space-weathered dust, grey to brown, albedo near the Moon's 0.12 (darker lowlands, brighter
highlands). The creator overrides it:

```lua
veach.spawn("universe"):set(c.Universe, { seed = "42", system = "S:1000400100008000", scale = 0.01,
                                          surface_colors = "palette" })   -- "" (auto), "scanned", "palette"
```

## Checking your terrain

- `veach-lab --rhi metal --headless --frames 4 --script scripts/terrain_materials.luau --screenshot out.png`: the
  golden scene (procedural layers, a dug hole).
- `VEACH_SLICE_AUTOPILOT=1 VEACH_SLICE_SHOTS=out veach-slice --script scripts/slice_s1.luau --rhi metal --headless
  --frames 40000`: the flight, with shots at 10 km and of a cliff close-up; `scripts/slice_alien_s1.luau` in palettes.
- The log's `frame times at ...` lines give the `shade` pass, where TerrainMaterial runs.
- Popping and far terrain: `VEACH_SLICE_STRIP=n` (a screenshot every n steps of the descent), `VEACH_SLICE_HOLD=m`
  (the camera stops m meters up while terrain streams around the descending craft, a screenshot a step for
  `VEACH_SLICE_HOLD_FRAMES`), `VEACH_SLICE_SIZE=1280x720` ([findings](../research/spikes/terrain-distance/README.md)).
  For A/B runs, `VEACH_TERRAIN_NO_FAR_WEIGHTS=1` keeps the vertices' weights at every distance and
  `VEACH_TERRAIN_NO_FADE=1` swaps LOD changes at once.
