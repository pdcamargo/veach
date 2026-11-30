# Loading: what a start waits for, and the time to playable per bookmark (VCH-197)

The owner's playtest (2026-11-29): a windowed start drew trees standing on a flat sea for a long time, and the canyon
bookmark "takes so long to load the terrain that the game even crashes". Decision: [ADR 0127](../../../adr/0127-loading-screen-holds-the-simulation.md);
spec: [loading screen](../../../specs/loading-screen/spec.md).

All numbers: M5 Max (18 cores), release, windowed 2560 x 1440 on Metal, the owner's `local-assets`. The machine was
shared with other engineers' builds and tests the whole time (load averages 20 to 70): the absolute times are
approximate and about 2 to 3 times what an idle machine gives; the ratios hold.

## What the canyon "crash" was

No crash report was written because nothing crashed. Three waits, each long enough to look like one:

1. **Not responding, cold.** The first start of a seed erodes its canyon and mountain regions (25 s and 10 s) inside
   the startup script's `Universe` set, on the main thread before the first frame: no event pumped for 38 s, so macOS
   shows the beach ball and offers to force quit.
2. **No ground for a minute.** Windowed selections defer what they have not classified (ADR 0126), and the first
   classification of the ground around the canyon took 31 s (16 s at the default start): until it landed the planet
   drew its 8 root chunks, i.e. nothing, under the scatter's trees (placed by their own source). Then 3,030 chunks at
   100 to 250 ms of sampling each.
3. **A hang on quit.** Quitting waited for the classification prefetch in flight: 12 to 55 s, the window frozen.

## What changed

| Where | Change | Effect (same results) |
|---|---|---|
| procgen | `lattice_range` reuses its global pass and its per-radius pass (`RangeCache`) | canyon first classification 31.6 -> 9.7 s |
| voxel | a box's classification runs on the program specialized to the box | 9.7 -> 5.4 s (default start 16.6 -> 2.0 s) |
| procgen | veach:cells and veach:spots hash each cell once per batch | chunk sampling about 45 % faster (cells + spots 38 % -> 12 % of it) |
| voxel | box classes cached on disk (`.veach/cache/classes`) in windowed runs | a place seen before skips the classification |
| voxel | `stop()` cancels the prefetch | quit in 60 ms |
| space | genesis (erosion) on background jobs in a window, under a hold | the window draws the loading screen and responds |
| runtime | `LoadingScreen`: hold, checks, cover; terrain at lambda 2 while it is up | about 1,300 chunks to wait for at the canyon instead of 3,030 |

Tried and dropped: a budget on a classification's interval evaluations (past it, the box counts as surface). It cut
the canyon's classification to 0.8 s at 64 evaluations, but doubled the chunks (3,030 -> 6,000), and a chunk here
costs more than the proof it replaces; the setting stays (`classify_budget`, 0 = no limit).

## Time to playable per bookmark

From the loading screen's first frame (0.2 s after the process starts) to the frame it is ready (the cover then
fades over 0.6 s while the game runs). Cold: no `apps/slice/.veach/cache` (erosion and classes); warm: the run after. The load average before each run beside it.

| Bookmark | Cold: playable (of it the planet's genesis) | Warm: playable | Load before cold / warm |
|---|---|---|---|
| `slice.luau` | 177 s (151 s) | 24.0 s | 53.75 / 52.18 |
| `slice_meadow.luau` | 106 s (94 s) | 11.2 s | 50.73 / 41.81 |
| `slice_coast.luau` | 52 s (39 s) | 16.0 s | 41.11 / 30.63 |
| `slice_storm.luau` | 79 s (67 s) | 10.0 s | 34.82 / 31.90 |
| `slice_snow.luau` | 98 s (74 s) | 19.2 s | 31.99 / 43.06 |
| `slice_canyon.luau` | 96 s (51 s) | 22.5 s | 45.42 / 40.73 |
| `slice_aurora.luau` | 69 s (56 s) | 10.5 s | 42.81 / 30.32 |
| `slice_night.luau` | 68 s (45 s) | 18.8 s | 29.74 / 32.47 |
| `slice_dusk.luau` | 57 s (46 s) | 10.1 s | 33.57 / 30.54 |
| `slice_orbit.luau` | 63 s (62 s) | 1.7 s | 29.00 / 27.88 |
| `slice_s1_ground.luau` | 97 s (80 s) | 18.9 s | 28.29 / 31.62 |

Every run exited with code 0, no error logged and no loading timeout. Not through `bench.sh`: another engineer's benchmark held its lock for over an hour, so the runs went without it (load averages 28 to 54 meanwhile: approximate, and well above an idle machine). The cold genesis alone took 38 s at a load of 3 earlier the same day against 39 to 151 s here; a cold start on the playtest machine, idle, should take about 40 to 60 s, a warm one about 5 to 10 s (VCH-198 tracks the rest). Before this change the warm canyon start showed no ground for over 40 s and never reached a settled selection in 60 s of play; the cold one did not respond for 38 s first.

## What a start looks like

The canyon bookmark: the loading screen, then the first frame after it (the ground, rocks and grass in, the cliffs
across the valley):

![Loading](canyon_loading.jpg)
![First frame](canyon_ready.jpg)

## What is left

- Terrain sampling is now most of a start (VCH-198): 100 to 250 ms per chunk through the whole biome program.
- After the cover goes the far ground refines from lambda 2 to 4 over a few seconds, behind the LOD fade.
- Quitting during a cold genesis still waits for the erosion to finish.

## VCH-198 and VCH-196, round 1: cheaper samples, batched scatter queries, models on jobs

Measured the same way (release, windowed 2560 x 1440 on Metal, the owner's `local-assets`, `VEACH_LOADING_QUIT=1`,
the landing screen's "ready in"), every run through `tools/scripts/bench.sh`. The machine was shared with two other
engineers the whole time and no idle window came: the load average beside each run, and the before runs took place
at a higher load (30 to 66) than the after runs (10 to 34), so part of the drop below is the machine, not the code.
The load-independent measures are under the table.

| Bookmark | Cold before | Cold after | Warm before | Warm after | Load cold before / after | Load warm before / after |
|---|---|---|---|---|---|---|
| `slice.luau` | 119.4 s | 43.6 s | 44.6 s | 8.7 s | 32.5 / 10.0 | 51.7 / 13.9 |
| `slice_meadow.luau` | 180.9 s (timed out) | 50.3 s | 61.7 s | 13.0 s | 59.3 / 16.0 | 62.7 / 22.3 |
| `slice_coast.luau` | 166.9 s | 77.6 s | 29.2 s | 17.2 s | 66.7 / 24.6 | 42.6 / 29.4 |
| `slice_storm.luau` | 94.5 s | 77.7 s | 26.0 s | 12.6 s | 38.8 / 34.4 | 35.5 / 33.8 |
| `slice_snow.luau` | 97.0 s | 55.0 s | 17.3 s | 8.7 s | 38.3 / 31.9 | 35.5 / 26.4 |
| `slice_canyon.luau` | 149.7 s | 112.4 s | 32.6 s | 22.6 s | 36.9 / 26.8 | 34.7 / 33.1 |
| `slice_aurora.luau` | 86.1 s | 53.1 s | 22.6 s | 9.6 s | 34.0 / 33.3 | 30.6 / 28.1 |
| `slice_night.luau` | 79.3 s | 69.6 s | 30.1 s | 11.4 s | 33.9 / 28.5 | 32.0 / 24.5 |
| `slice_dusk.luau` | 143.2 s | 53.8 s | 52.3 s | 14.1 s | 39.0 / 25.6 | 43.8 / 23.4 |
| `slice_orbit.luau` | 171.3 s | 63.1 s | 2.6 s | 2.1 s | 49.3 / 28.1 | 40.9 / 26.1 |
| `slice_s1_ground.luau` | 180.0 s (timed out) | 56.5 s | 40.2 s | 11.9 s | 41.7 / 26.2 | 45.6 / 21.3 |

Every after run exited with 0 and none timed out. Cold is still mostly the erosion genesis (unchanged here).

The moon bookmark (`slice_moon.luau`, ADR 0146), the same way after these changes: cold 53.9 s (52.2 s of it home's
genesis; load 29.3 before, 23.3 after), warm 5.5 s (load 20.6 / 27.0). Its first windowed run never got past 79 %:
the scatter's loading check waited for far canopy regions that a body with nothing tall to draw (the moon's biomes
scatter nothing) never builds, so the screen held until its 180 s timeout. Fixed: such a body waits for no far
region (`moons.AC5` checks the scatter check settles on the moon).

Where a warm start went (the canyon, `sample` on the workers, classes not yet on disk): about 60 % of the
workers' time classifying, 38 % placing scatter cells (of that, 55 % the two Newton steps onto the voxel ground,
each the whole planet program for one point), then chunk sampling once the classes were in. A chunk's sampling is
73 % the interpreter's noise and simple ops, 13 % spots, the rest cells and blocks; coarse chunks (levels 5 to 14)
cost 4 to 7 times a level-0 chunk and are most of a selection's time.

What each change bought, load-independent where it can be:

- **Chunks in specialized parts** (`ProgramDensitySettings::tile` = 9): 535 to 475 M instructions per chunk on
  one thread over 40 chunks of the default start's selection (`veach-bench-planet chunks`), the samples hash the
  same; the coarse chunks gain most.
- **Cell hashes in steps, pruned spot and block searches**: level-0 to level-4 chunks about 20 % less CPU
  (13.5 to 10.7 ms); coarse chunks unchanged (their samples each land in a new cell).
- **The scatter's ground queries batched on specialized programs**: the Newton steps and footing distances were
  single points through the whole program; now one batch per step on the cell's program. In the canyon's warm
  start the trees and rocks now finish within about 3 s of the ground instead of 6.
- **Models on jobs** (VCH-196): every scatter item's models are made on `soon` jobs when the body's source
  arrives; the main thread only uploads them (the log says "on a job"), so the start's first cells no longer
  generate about 1 s of rocks and trees in one frame.

Hashes: the procgen, voxel, biome, scatter and nature committed hashes and the slice's s = 0.01 replay are
unchanged (procgen.AC18, biomes.AC16 and nature.AC8 check the new paths against the old ones bit for bit).

Left: warm starts are 8.7 to 22.6 s at loads of 13 to 34, not yet "well under 10 s" measured; an idle-machine
run is still owed (the before table's own note puts idle at a half to a third of these). The next costs, in order:
the interpreter's noise itself (explicit SIMD, VCH-121); classifying a place seen for the first time (a moon, a jump:
the canyon's took 52 s at a load of 50), where the recursion could specialize per level as the chunk parts do; and
the slice benchmark's 50 ms frame bound for VCH-196, not re-measured here.
