# Erosion at generation: findings (VCH-175)

The next round (colored beds, broken rock, the canyon inland, side canyons from the solver) is
[spikes/terrain-look](../terrain-look/README.md) ([ADR 0122](../../../adr/0122-rock-beds-broken-rock-and-inland-canyon-country.md)):
the canyon below is no longer where it was.

[ADR 0118](../../../adr/0118-terrain-from-generated-erosion-maps.md), [spec](../../../specs/erosion/spec.md), guide:
[biomes](../../../guides/biomes.md#erosion). The owner approved the spike on 2026-11-28 after three noise-only rounds
([biomes findings](../biomes/README.md)) stayed soft against the Grand Canyon references
([references/canyons](../../references/canyons/)): no sharp cliff edges, no talus, shallow pale canyons from the air,
ranges like dunes.

Every shot is the planet lab on the slice planet (seed 42, `S:1000400100008000`), release, Metal, headless, 300 frames
per view, the sun held at the hour named; "before" is the same view with both regions switched off
(`disabled_features = "space:temperate/erosion.canyon,space:temperate/erosion.range"`): the round-3 terrain with the
seas of ADR 0115. 2560 x 1440, downscaled to 1280. The erosion panels are `veach-bench-planet preview --erosion-out`:
the input ground and the eroded ground (shaded, the same color scale), the sediment (yellow, saturating at 20 m) and the
drainage (log area).

## What it is

When the slice planet's terrain is first built, two regions of its planet type (temperate v5) are eroded and cached:

| Region | At | Size, nodes | s = 0.1 | s = 1 |
|---|---|---|---|---|
| `canyon` | where the desert's canyon system carves deepest, less what ranges, volcanoes and rifts change, on dry ground | 12 reliefs, 1024² | 22.8 km at 22.3 m | 72 km at 70.4 m |
| `range` | where the temperate ranges rise most | 12 reliefs, 1024² | 22.8 km at 22.3 m | 72 km at 70.4 m |

Pipeline (ADR 0118): the terrain is built once with the regions' `input` params (the canyon system as a smooth valley
network, no forks; the meter band left out), each region's ground is sampled on its grid, eroded
(`veach::procgen::erode`), and kept as a field map with four channels (the change faded out over the border band, the
fade, sediment, drainage). The terrain is then built again reading the maps (`veach:map@1`): inside a region the input
params and the eroded change, the canyon's beds laid over the eroded ground (`veach:strata@1`, the same beds the erosion
ran over), the meter band back at a fifth of its strength; outside, the round-3 terrain bit for bit.

The erosion model, per iteration (400 for the canyon, 300 for the range):

- **Rivers**: each node drains to its steepest neighbor; drainage area down the tree; stream power above a channel area
  of 100 nodes, solved implicitly down the tree (Braun and Willett 2013), sediment first at four times the rock's rate.
- **Depressions**: every 16 iterations, a priority flood from the border and the sea; a hollow whose way out leads to a
  lower outlet is drained by cutting that way down (Lindsay's breaching), only those below every outlet fill.
- **Weathering**: exposed rock steeper than 0.2 wears back by 0.06 of a node per iteration times its bed's rate (soft 1,
  hard 0.03), the debris landing below as sediment, shielded by the sediment on it.
- **Collapse**: rock steeper than its bed stands (hard 4, soft 0.7) and loose debris steeper than 0.6 slide to their
  lower neighbors, each by its own excess: debris runs off cliffs and piles as talus at their feet.
- **Sediment thins** by 2 % per iteration (sheetwash, wind).
- **Beds**: 0.03 reliefs thick (57 m at s = 0.1), each a soft part under a hard part 25 to 55 % of the bed.

## The canyon

The canyon region lands at 26.1° S, 78.44° W on the slice planet at both scales: a canyon system cut into a plateau
that falls south to the sea. Its floors reach below sea level where the system opens to the ocean, so the sea fills
them (a drowned canyon, like Lake Powell rather than the Colorado's river): the seas of ADR 0115 put about half the
surface under water. Cameras from `veach-bench-planet views` (over the lowest dry ground, on the highest ground within
1.5 km of it, and 3 km up 7 km away).

| Owner's reference | Round 3 (noise only, [biomes](../biomes/README.md#phase-3-canyon-systems-mountain-chains-pruned-chunks)) | Eroded (this spike) |
|---|---|---|
| ![](../../references/canyons/owner_ref_1.png) | ![](../biomes/63_canyon_rim_s0.1.png) | ![](01_canyon_rim_s0.1.png) s = 0.1, 150 m over the rim at 16:00: flat-topped mesas ending in cliffs over the canyon, beds in the walls, a butte. |
| ![](../../references/canyons/owner_ref_4.png) | ![](../biomes/61_canyon_air_s0.1.png) | ![](03_canyon_air_s0.1.png) s = 0.1 from 3 km: the trunk and side canyons as the valley network left them, their walls cut back into spurs and gullies, the plateau dissected by rills toward the sea. |
| ![](../../references/canyons/owner_ref_2.png) | ![](../biomes/64_canyon_inside_s0.1.png) | ![](05_canyon_inside_s0.1.png) s = 0.1, 60 m over the floor: walls of beds, cliff bands over benches, an arch where a cave passage meets a wall. |
| ![](../../references/canyons/owner_ref_1.png) | ![](../biomes/66_canyon_rim_s1.png) | ![](11_canyon_rim_s1.png) s = 1, 150 m over the rim: a canyon system 1 km deep with stepped walls, buttes and temples, the flooded floor winding off. |
| ![](../../references/canyons/owner_ref_4.png) | ![](../biomes/65_canyon_air_s1.png) | ![](13_canyon_air_s1.png) s = 1 from 3 km: mesas and promontories in beds, side canyons, talus spurs. |
| ![](../../references/canyons/owner_ref_3.png) | | ![](15_canyon_inside_s1.png) s = 1 on the floor. |

The same views with the regions switched off (the round-3 terrain at this place, with ADR 0115's seas: the canyon
system's own lowering is wider and deeper there, so the sea drowns most of it):

| | |
|---|---|
| ![](02_canyon_rim_s0.1_off.png) s = 0.1 rim, off | ![](04_canyon_air_s0.1_off.png) s = 0.1 from 3 km, off |
| ![](12_canyon_rim_s1_off.png) s = 1 rim, off | ![](14_canyon_air_s1_off.png) s = 1 from 3 km, off |

What the erosion did (s = 0.1; input, eroded, sediment, drainage): ![](40_canyon_erosion_s0.1.png)

## The range

The range region lands at 27.94° N, 66.48° W: a belt of the temperate ranges by the sea.

| Before (switched off) | Eroded |
|---|---|
| ![](22_range_air_s0.1_off.png) s = 0.1 from 3 km | ![](21_range_air_s0.1.png) the same: valleys cut down to the sea and flooded (a fjord coast), ridges sharper, snow and green following the eroded ground |
| ![](24_range_valley_s0.1_off.png) s = 0.1 in a valley | ![](23_range_valley_s0.1.png) the same: graded valley floors with lakes and beaches, green valley sides (drainage wetness), rock and snow above |
| ![](32_range_air_s1_off.png) s = 1 from 3 km | ![](31_range_air_s1.png) the same: spur-and-gully ridges instead of smooth domes, green valleys |
| | ![](33_range_valley_s1.png) s = 1 in a valley |

What the erosion did (s = 0.1): ![](41_range_erosion_s0.1.png)

## Cost

Release, M5 Max (18 cores, `JobSystem(0)`: 17 workers), through `tools/scripts/bench.sh` with the load it printed.
Other engineers were building and benchmarking on the same machine all along: the numbers are approximate (the first
run waited the full 30 minutes for a quiet machine and ran at load 5.8 to 10.8; the others ran at 3.8 to 7.3 with
the limit raised to 16). Generation is `veach-bench-planet preview` with an empty cache directory; reading back, the
same with the cache filled.

| s | Region | Grid | Generated | Depressions | Drainage | Rivers | Weathering | Collapse | Load |
|---|---|---|---|---|---|---|---|---|---|
| 0.1 | canyon (400 iterations) | 1024², 22.3 m | 15.7 s | 3.0 s | 3.2 s | 4.9 s | 1.4 s | 2.8 s | 5.8 to 10.8 |
| 0.1 | range (300) | 1024², 22.3 m | 10.6 s | 2.7 s | 2.0 s | 3.1 s | 0.6 s | 1.9 s | 5.8 to 10.8 |
| 1 | canyon (400) | 1024², 70.4 m | 11.3 s | 2.1 s | 2.6 s | 4.0 s | 0.7 s | 1.6 s | 3.8 to 4.7 |
| 1 | range (300) | 1024², 70.4 m | 7.3 s | 1.5 s | 1.6 s | 2.8 s | 0.2 s | 0.9 s | 3.8 to 4.7 |

- **Per planet**: both regions, about 18.5 s at s = 1 on a near-quiet machine (26 s at s = 0.1 under load), once per
  seed, scale and generator version. The rest of the time (sampling the input ground on the grid, finding the place,
  the ocean mask, the map's pyramid) is under 0.3 s a region. The drainage tree, the stream-power pass and the
  depression floods are sequential (about 60 % of the time); collapse and weathering run on the job system.
- **Cache**: 16,777,383 bytes a region (four float channels of 1024² nodes and a 183-byte header): 32 MB a temperate
  planet at one scale. Reading a region back and rebuilding its map: 76 ms (load 3.8).
- **Without the regions** the slice planet's terrain builds in 0.13 s (the whole preview run); with them and a filled
  cache it builds the terrain once more with the regions' input params first (its hash keys the cache) and reads the
  two maps (76 ms each).
- **Streaming** (`veach-bench-planet stream --descent 0`, the 100 m selection over the canyon floor at 26.13° S,
  78.50° W, s = 0.1): the specialized chunk programs are bit-identical to the whole program in every chunk (0 of
  3,239 differ), and cheaper inside the region than without it, because the canyon system's own lowering multiplies a
  0 there and drops out: on one thread a chunk's grid takes 25.6 ms (whole program 41.5 ms; 57 noise octaves and 1,462
  words a sample) against 34.0 ms (40.5 ms; 59 octaves, 1,601 words) with the regions off. The whole program grows from
  83 octaves and 2,467 words to 95 and 2,903 (the input lowering, the map nodes, the beds), paid only where a chunk sees
  a region's border band. The parallel chunks/s moved with the load (412 against 270 per second) and are not a
  comparison. At s = 1 the same: 24.2 ms on one thread with the regions (0 of 4,219 chunks differ) against 33.5 ms
  without (load 5.4 and 9.3).

## What it showed

- **Closer to the references from low and middle distances.** Cliff bands over benches, flat-topped mesas ending in
  sheer edges, buttes and spurs, debris slopes at the feet of walls: what three noise rounds could not get, because the
  erosion leaves the hard beds steep and the soft ones at their angle of repose, and the beds node then sharpens
  exactly those beds below the grid's spacing. Mountain belts get dendritic spurs and graded valleys instead of domes.
- **Still short from far away and in color.** From kilometers up the walls' beds are geometry only, and far chunks are
  coarse: the bands of the references are color (red, white, tan formations), which needs a color per bed (VCH-146).
  The talus is the right shape but the desert's slots paint it the same as the plateau; making debris wetter (the
  `talus` detail) turned whole walls grassland-grey, so it is off.
- **The drainage plan still comes from noise.** On a flat plateau with no inherited drainage the solver makes a dense,
  regular comb of rills (D8 routing: channels along the grid's eight directions) rather than a few deep side canyons.
  The canyon therefore starts from the canyon system's own course as a smooth valley network (its `input` params, the
  same seeds as outside the region, so the two meet across the border band) and the erosion cuts, widens and steps its
  walls. A real side-canyon network from erosion alone needs either far more iterations with an inherited slope or a
  multiple-flow router: not a spike's budget.
- **Breaching, not filling.** The first runs flood-filled every closed hollow below the border's outlets: the canyon's
  trunk (its floor deeper inside than where it leaves the region) became a lake of sediment. Draining hollows by cutting
  their way out down to an open border (a river through a barrier) kept canyons open; only hollows below every outlet
  fill now.
- **Debris has to leave the faces.** With one material per node, debris landing on a cliff made the cliff loose
  sediment that stood at 31°: every wall slumped to a debris slope. Two materials per node (the rock under, the debris
  on top) each sliding by its own excess let cliffs stand and talus pile at their feet.
- **The seas decide where a canyon can be.** ADR 0115's seas (a third to three quarters of the surface) drown most deep
  canyon floors near a coast. The region is placed on ground above sea level, away from ranges, volcanoes and rifts;
  its trunk still opens to the sea, and the sea fills the lower canyon. A canyon country far inland needs the place
  search to prefer a continent's interior (the ocean mask's distance to the sea) — a decision for the owner whether
  drowned canyons are welcome.
- **The map is the right seam.** `veach:map@1` costs one B-spline per sample where a region is near and nothing
  elsewhere: outside a region the node is provably 0 and every chunk program folds it away, so the terrain there is the
  round-3 terrain bit for bit (`[erosion.AC5]`). The slice's landing and dig hashes moved once, on purpose (the
  terrain's heights feed the weather and the ocean mask); it still lands on land and digs.
- **No whole-planet map.** A coarse cube-sphere erosion at kilometer cells would shape continental drainage, which
  nothing a player sees near the ground reads today, and would need the solver and the map's bounds across cube-face
  seams. It waits for rivers and lakes (VCH-155), which need continental drainage anyway.
