# Caves that follow the ground (VCH-235, VCH-240)

Decision: [ADR 0152](../../../adr/0152-caves-follow-the-ground-and-sealed-cavities-are-not-drawn.md). The owner's
report: [2026-12-01 feedback](../../../playtest/2026-12-01-feedback.md) (screenshots 1 to 4).

## Measured

`veach-bench-planet enclosed --lat .. --lon ..` (release): the drawn set around a viewer standing at the place, split
into connected surfaces welded by lattice position; a closed surface whose normals face in is a sealed cavity.

| | Default start (40° N, 60° W) | Meadow (0.9° S, 121.2° W) |
|---|---|---|
| Triangles drawn, `space:caves@2` | 4,940,068 | 4,031,636 |
| of them in sealed cavities | 1,183,044 (23.9 %) | 721,540 (17.9 %) |
| Triangles drawn, `space:caves@3` and the chunk cull | 3,715,170 | 3,260,000 |
| of them in sealed cavities | 11,422 (0.3 %) | 2,828 (0.1 %) |
| Every cave off | 3,615,884, none sealed | |

GPU over the default start, 60 m up (planet lab, `gpu_timings`, a loaded machine): about 26 ms a frame before, 22 ms
after; the ground albedo pass 2.9 to 0.5-1.0 ms, visibility 2.2 to 1.4-1.7 ms, the ground map 0.45-0.8 to 0.2-0.3 ms.

## Screenshots

- `under_before.jpg`, `under_after.jpg`: the camera 8 m inside the rock under the meadow, looking level (the owner's
  screenshots 1 and 2). Before: the stacked, box-shaped mazes of every level. After: only the caves that reach the air.
- `mouth_ground_after.jpg`: a mouth north of the meadow: an entrance pit leading into an arched passage.
- `mouth_air_after.jpg`: the same hillside from 45 m up: an entrance pit, a skylight slot where a passage runs
  shallow.
- `slice_cave_after.jpg`: the slice's new bookmark, `scripts/slice_cave.luau`.
