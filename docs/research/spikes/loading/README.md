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
