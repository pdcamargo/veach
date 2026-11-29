# Procedural vegetation and rocks: findings (VCH-152)

The prototype behind [ADR 0117](../../../adr/0117-procedural-nature-parametric-skeletons.md) and the
[research note](../../vegetation-and-rocks.md), seen in the plant lab (`apps/plant-lab`, VCH-163). Every image is the
real-time renderer (visibility buffer, sun shadows, TAA, the physical sky) at 1600x900 on the M5 Max, taken headless:

```sh
VEACH_LOCAL_ASSETS=<repo>/local-assets build/debug/apps/plant-lab/veach-plant-lab --rhi metal --headless --frames 24 \
    --script scripts/shots/<view>.luau --screenshot out.png
```

"Scans" means the owner's local Quixel sets (local-assets/quixel-vegetation and local-assets/quixel, never committed:
oak and birch leaf atlases, a spruce needle atlas, birch, pine and oak bark, a grass, sand and rock surface);
"procedural" is the same parameters without them (`VEACH_LOCAL_ASSETS` pointing nowhere), which is what CI and a
machine without the scans draw.

## Screenshots

| | View | What to look at |
|---|---|---|
| ![](01_overview.png) | `overview`: specimens.json, every preset | Rocks in front, alien flora in the middle, Earth-like trees behind, on a scanned grass ground with 14,000 meadow clumps |
| ![](02_earth_mid.png) | `earth_mid`: earth.json with scans | Oak (atlas sprigs), birch, spruce (needle sprays from `leaves.from_level` 1), willow (gravity −2.4 shoots), palm (fronds at the tips) |
| ![](03_earth_mid_procedural.png) | `earth_mid`, procedural | The same parameters without scans: the leaf material draws sprigs, ovals, lanceolate leaves and fronds from its shape parameters |
| ![](04_alien_mid.png) | `alien_mid`: alien.json | Helical spiral tree, swollen bulb plants, fan whorls, a weeping red tendril tree, crystal and ridged rocks, glowing stalk ground cover on red sand |
| ![](05_oak_close_scans.png) | `oak_close`, scans | Oak sprig cards from the atlas, bark scan with its normal map, crown-leaning leaf normals |
| ![](06_oak_close_procedural.png) | `oak_close`, procedural | Procedural sprigs (pinnate leaflets) and procedural bark furrows |
| ![](07_alien_spiral_close.png) | `alien_close` | Ring leaves (`shape: ring`), twisted stems (`twist` 720° and 500°), violet lichen on bark |
| ![](08_alien_bulb_close.png) | `bulb_close` | Bulges along the stems, round pods at the tips with a little glow, stalk ground cover |
| ![](09_rocks_mid.png) | `rocks_mid`: rocks.json | Mossy boulders, chipped granite (scan, triplanar), layered sandstone, pebbles, the alien crystal and ridged outcrop |
| ![](10_rocks_close.png) | `rocks_close` | Chips from 30 planes with 0.02 roundness, the granite scan; the crystal host rock behind |
| ![](11_lods.png) | `lods`: lods.json | One oak at LOD 0 to 3 (front), the spiral and a chipped rock at LOD 0 to 3 (back): the silhouette holds while leaves thin and grow |
| ![](12_ground_close.png) | `ground_close` | Meadow clumps at eye level: cards with material-drawn blades (the cards' flat fans show up close) |
| ![](13_earth_trees.png) | `earth_trees` | Birch, spruce, willow at 34 m |

## Numbers

Generation on one thread (engine/nature is optimized in Debug, so the debug build's numbers are representative),
triangles per LOD, seed 7: `VEACH_PRINT_NATURE_STATS=1 veach-tests -tc="*generation time*"`.

| preset | generator | LOD 0 | LOD 1 | LOD 2 | LOD 3 | generate, ms (median of 5) |
|---|---|---|---|---|---|---|
| veach:oak | veach:plant@1 | 14138 | 5658 | 1384 | 392 | 20.4 |
| veach:birch | veach:plant@1 | 18932 | 9340 | 2732 | 1048 | 28.8 |
| veach:spruce | veach:plant@1 | 13312 | 6244 | 2122 | 558 | 19.5 |
| veach:palm | veach:plant@1 | 768 | 162 | 56 | 18 | 1.1 |
| veach:willow | veach:plant@1 | 25392 | 12316 | 3212 | 1112 | 37.1 |
| veach:bush | veach:plant@1 | 4004 | 2134 | 614 | 238 | 7.7 |
| veach:fern | veach:plant@1 | 156 | 36 | 18 | 6 | 0.3 |
| veach:alien_spiral | veach:plant@1 | 5336 | 1444 | 680 | 304 | 8.0 |
| veach:alien_bulb | veach:plant@1 | 2310 | 606 | 192 | 106 | 2.8 |
| veach:alien_fan | veach:plant@1 | 1400 | 484 | 238 | 112 | 2.3 |
| veach:alien_tendril | veach:plant@1 | 9344 | 4280 | 800 | 340 | 15.2 |
| veach:boulder | veach:rock@1 | 19200 | 4800 | 1200 | 300 | 9.9 |
| veach:chipped | veach:rock@1 | 19200 | 4800 | 1200 | 300 | 13.1 |
| veach:strata | veach:rock@1 | 19200 | 4800 | 1200 | 300 | 10.6 |
| veach:pebble | veach:rock@1 | 6912 | 1728 | 432 | 108 | 3.1 |
| veach:alien_crystal | veach:rock@1 | 49152 | 12288 | 3072 | 768 | 193.0 |
| veach:alien_ridged | veach:rock@1 | 19200 | 4800 | 1200 | 300 | 9.9 |
| veach:meadow | veach:grass@1 | 42 | 16 | 4 | - | 0.05 |
| veach:dry_grass | veach:grass@1 | 54 | 20 | 6 | - | 0.07 |
| veach:alien_stalks | veach:grass@1 | 48 | 16 | 4 | - | 0.07 |

Measured on the M5 Max at a 1-minute load of 4.6 (other engineers' work running), directly rather than through
bench.sh: its machine-wide lock was held by another agent's benchmark for over 40 minutes. Approximate. The
crystal is slow because its preset asks for resolution 64 (49,152 triangles) and every spike costs a `pow` per sample;
the other rocks are 3 to 13 ms. Leaf cards dominate plant triangles (two per card per segment); LOD 3 keeps 3 to 6
percent of LOD 0 for trees, 1.6 percent for rocks.

Scans: cooking a 4K Quixel set (decode, resize to 2048, BC7 with coverage-preserving mips, color and normal) takes
5 to 7 s once per set in the debug build; later runs read the KTX2 cache in about 60 ms.

## What the prototype shows

- **One parametric model spans the brief.** The same `veach:plant@1` knobs make an oak, a birch, a spruce, a willow, a
  palm, a fern, a bush and four alien forms; the differences are data (presets.cpp). Twist, negative gravity, bulges
  and leaf-shape parameters carry most of the alien range.
- **Scans make Earth-like trees convincing up close**; the procedural leaf material is a credible fallback and the only
  option for alien flora. Coverage-preserving mips keep atlas leaves from thinning with distance.
- **Rocks**: chipped and layered star-shaped solids read well at 1 to 10 m, best with a scan projected triplanar.
  Crystals are smooth bumps, not prisms (VCH-182).
- **Ground cover** as card clumps is cheap (42 to 48 triangles a clump) and reads as grass from a few meters; up close
  the cards' straight fans show, which geometric blades (Ghost of Tsushima style) would fix.
- **Bulk**: without LOD selection every specimen draws LOD 0; a 20,000-clump meadow is 20,000 entities, slow to
  extract in the debug build. LOD selection (VCH-139), impostors (VCH-180) and the GPU scatter (VCH-159) are what make
  forests cheap.

## Looks to review with the owner

Leaf density and size per species, bark tiling, the willow's and birch's sparseness at distance, grass up close,
crystal facets, leaf translucency (the BRDF has none, so backlit leaves read dark).
