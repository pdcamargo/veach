# Grass: fields of blades that move with the wind and under your feet

How meadows and alien carpets are made and drawn, and how to steer them from biome data, C++, Luau and MCP. Decision:
[ADR 0140](../adr/0140-grass-is-geometric-blades-on-world-tiles.md); spec: [grass](../specs/grass/spec.md); research:
[grass](../research/grass/README.md); screenshots and numbers: [findings](../research/spikes/grass/README.md).

## What it is

A grass field is a cover set of the [scatter](scatter.md) whose items are `veach:blades@1` tiles: squares (2 m by
default) of real blades on a jittered grid. The scatter lays one tile per slot of the cover lattice, edges along it,
so the tiles abut and the field is one carpet; the cover's weight there (its rules, its biome, its clusters) is the
share of a tile's blades that grow. Every frame the GPU turns each blade's data into its blade, the same way in every
pass (visibility, shadows, shading):

- its root on the ground as drawn (the ground map), on slopes too, a little sunk;
- a cubic Bézier to a tip pushed by its lean, the wind's gusts and a flutter, and the trample map;
- tapered (pointed, or rounded with `tip`), normals rolled across it, a little wider where it is seen edge-on (its
  width along the view, measured in 3D: looking down at it or at a flattened blade adds nothing), its width turning
  across its bend when pushed sideways, so it never folds into a sliver;
- shaped by the tile's patch fields (below): bare ground, short and wild grass, dry and lush tones, flowers;
- thinned by distance: half the blades remain at `Grass::thin_m`, fewer and wider ones as the square of the distance
  past it, every blade shrinking to nothing before `Scatter::cover_m` (150 m; the ground map, 320 m across, covers
  it); the tile's LODs only drop blades already gone;
- colored from root (`color`, taking some of the ground's color) to tip (`color_tip`, drying toward `color_dry` in
  drifts), darker low and in dense tiles, letting light through (`translucency`), and fading into the ground's own color
  with distance, brightness first, hue last, so the terrain carries the field past the grass's range.

Blades are opaque geometry: nothing to alpha-test, nothing to sparkle the way cards of thin blades did.

## Patches: a meadow, not a lawn

A tile's `bare`, `wild` and `flowers` parameters switch on noise fields anchored in the world (meters on the ground,
the same every frame and from every viewpoint), evaluated per blade where it is built:

- **bare** (share of the ground): openings of a few to tens of meters where the blades thin out and shorten toward
  their edge, showing the terrain (a short lawn on Earth-like ground, soil on alien ones);
- **wild** (strength): a field of heights with patches cut short (half height, fresher green) and patches grown wild,
  up to 1 + 1.1 x `wild` times as tall and drier at the tips; a tile's culling reach grows with it;
- **tones**: every field drifts between lush (deeper, fresher green), plain and dry (straw from the tips down, by
  `dry` and `color_dry`) over 11 and 57 m drifts, and in brightness over 9 m;
- **flowers** (strength): flowering patches (a few meters across) where a share of the blades are flowers instead:
  stiffer, a little taller, a thin stalk to a head that faces the camera, one species a patch: `flower_color`, the
  same turned in hue (`gbr`), or a cream white.

Without them a tile is one even carpet with drifts of dry tips (as before). The built-in presets set them; override in
an item's `params`.

## In biome data

```json
{
  "id": "meadow", "colors": "scanned", "cover": true, "patch_m": 16, "density": 1, "spacing_m": 2,
  "rules": [{"slope": {"below": [0.1, 0.22]}, "depth": "surface", "moisture": {"above": [0.15, 0.3]}}],
  "items": [{"preset": "veach:meadow_blades", "params": {"height_m": 0.6}, "size_m": [2, 2], "variants": 3, "wind": 2.5}]
}
```

A cover set is laid as tiles when every item is a `veach:blades@1` model; then `spacing_m` is the tile's size (match
the item's `tile_m`), `density` (up to 1) scales the share of blades that grow, and `size_m` is ignored (tiles are as
wide as their slot). Give a set one item (with variants): different items would change look tile by tile. Color drifts
come from the blades' own `dry` and `color_dry`. The grassland biome's `meadow` and `alien_carpet` are such sets.

Presets: `veach:meadow_blades` (temperate meadow: some bare ground, wild patches, yellow, violet and white flowers),
`veach:tall_blades` (tall, sparse field grass), `veach:alien_blades` (wide, rounded violet fronds with teal drifts and
orange, violet and cream flowers).

## `veach:blades@1` parameters

| Key | Default | What |
|---|---|---|
| `tile_m` | 2 | the tile's edge |
| `density` | 90 | blades per m² near the camera |
| `height_m`, `height_v` | 0.5, 0.35 | blade height and its variation (skewed short: a few stand out) |
| `width_m`, `width_v` | 0.038, 0.3 | width at the root |
| `lean`, `lean_v` | 0.55, 0.5 | how far over the tip rests (a share of the height) |
| `tip` | 0 | 0 pointed, 1 rounded (wide fronds) |
| `stiffness` | 1 | the wind and trampling bend it by its inverse |
| `segments` | 4 | the near LOD's segments (7 triangles a blade at 4) |
| `color`, `color_tip`, `color_dry`, `dry` | greens | root, tip, dry tips, how much drifts dry |
| `color_v` | 0.25 | per-blade variation |
| `root_dark`, `ground` | 0.55, 0.2 | darkening low on the blade; how much of the ground's color the root takes |
| `roughness`, `translucency`, `glow` | 0.7, 0.35, 0 | shading; glowing tips (nits) |
| `bare`, `wild`, `flowers` | 0, 0, 0 | patch fields (above): share of bare ground, wild/short patches, flowering patches |
| `flower_color` | yellow | the first flower species' head color (the others derive from it) |

## Components

On a body's frame entity, beside `Scatter` (Scriptable; without one, the defaults):

| `Grass` | Default | What |
|---|---|---|
| `enabled` | true | false: no blade tiles drawn |
| `thin_m` | 18 | camera distance where half the blades remain |
| `density` | 1 | scales every tile's share of growing blades |
| `wind` | 1 | scales the blades' wind response |

On any entity with a transform (Scriptable): `GrassInteractor { enabled, radius_m, strength, reach_m, downwash }` flattens
the blades around it while it is at most `reach_m` above the ground; they recover over a few seconds once it has
gone. `downwash` blows them outward over its disc (a craft's engine). The slice gives the pilot one and switches the
craft's between a footprint and its downwash as the engine fires.

```cpp
frame.set(veach::Grass{.thin_m = 24.0f});
rover.set(veach::GrassInteractor{.radius_m = 1.5f, .strength = 1.0f, .reach_m = 1.5f});
```

Over MCP: `set_component universe::system::b1::fixed Grass {"density": 0.5}`.

An entity can draw a tile on its own too (`ProceduralModel` of `veach:blades@1`): every blade, never thinned.

## Measuring

`apps/slice/scripts/foliage_meadow.luau` (the meadow from the craft), the same with `VEACH_SLICE_AUTOPILOT=1` (it
lands, gets out, walks and digs; at 2,400 frames the pilot stands in the grass), `grass_alien.luau` (a palette body's
carpet) and `grass_landing.luau` (down from 500 m). `VEACH_SCREENSHOT_FRAMES` and `VEACH_SCREENSHOT_STEP` write frame
sequences ([rendering](rendering.md)).
