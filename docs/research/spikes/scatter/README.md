# Scatter: findings and screenshots (VCH-159, VCH-184, VCH-177, VCH-178, VCH-181)

The first version of the scatter ([ADR 0123](../../../adr/0123-scatter-as-data-in-tiers.md),
[guide](../../../guides/scatter.md)) on the slice's planet at s = 0.1 (seed 42, `S:1000400100008000`), in the planet
lab: `apps/planet-lab/scripts/planet_lab_scatter.luau` and `planet_lab_scatter_alien.luau`, mid-morning, debug build,
the owner's Quixel leaves and bark (`VEACH_LOCAL_ASSETS`, never committed) except shot 10. Each shot stepped 160 frames
after moving the camera so placement finished.

| Shot | What it shows |
|---|---|
| [01](01_meadow_ground.png) | Eye height at a forest's edge: the meadow carpet (three grass items in drifts) to the trees, oaks and spruces near |
| [02](02_forest_200m.png) | 200 m up: forests and clearings from the cluster noise, boulders, the mid tier to 1.5 km, the far canopy beyond |
| [03](03_forest_2km.png) | 2 km up: the far tier (merged canopies per 256 m region) shows forests, clearings and the coast's edge |
| [04](04_orbit.png) | Orbit: the terrain's color carries the land (no forest tint yet) |
| [05](05_alien_ground.png) | The same place on a palette body: violet and teal carpets, glowing pods, spiral and tendril trees |
| [06](06_alien_200m.png) | The alien forest from 200 m |
| [07](07_desert_rocks.png) | The desert: strata rocks and boulders sitting on the dunes, dry tufts, scrub |
| [08](08_rock_blend_contact_on.png) / [09](09_rock_blend_contact_off.png) | A boulder's foot with mesh blending and contact shadows, and without |
| [10](10_near_tier_procedural.png) | The near tier without scans: procedural bark and leaves (an oak in front) |

## What it took

- **Instances stand on the drawn surface.** The biome height (`PlanetTerrain::heights`) is the field before what only
  the voxel density adds (eroded regions, the finish band); on the desert's dunes rocks floated by meters. Two Newton
  steps on `ProgramDensity::distance` along the radius put them on the surface the chunks are meshed from.
- **Grass sits on the chunks as drawn.** Past ~10 m the terrain chunks are coarser than a 0.6 m clump is tall and sit
  off the canonical surface: the carpet sank out of sight a few meters out. Cover batches now read a ground map (the
  chunks near the camera from above, depth only) in the batch expansion.
- **Reach is along the ground.** Cells and regions are chosen by distance along the ground at the viewer's height
  (a viewer 2 km up reaches no near cells), and the far tier uses its own 256 m grid.
- **Grass looks like a carpet when clumps are wide and overlap** (16 cards over a 1 m clump, 1.6 clumps per m²) and
  when its coarse LODs are kept several times farther than a tree's: dropping cards opened holes a few meters out.
- **Mesh blending wants a narrow band and no mirror.** A wide band sampling the other surface mirrored across the
  seam read as a reflection of the rock in the sand; the band now takes the other surface a few pixels past the seam,
  quadratic falloff, the ground taking less of the rock than the rock of the ground, widths about 0.2 m.

## Known gaps (backlog)

- The far canopy is a flat color per species: darker and bluer than the mid tier's lit cards at the hand-over around
  1.5 km (02, 06); octahedral impostors (VCH-180) or a canopy material that matches the leaves.
- From orbit there is no forest tint on the terrain (04).
- Placement runs on jobs (a forest cell is hundreds of terrain queries); arriving somewhere, cells fill in over some
  frames. The disk cache (VCH-153) and the performance pass (VCH-170: two records per instance, cascades never cached
  with batches) are next.
- Rough GPU numbers were not taken: looks first (VCH-170 measures on an idle machine).
