# Far trees as impostors (VCH-226, VCH-180)

Findings for [ADR 0149](../../../adr/0149-far-trees-are-impostors-baked-from-their-models.md). Release build, Metal,
2560 x 1440 at 75% render scale, headless. GPU numbers were taken while other engineers were building (load 15 to 19):
approximate.

## Before and after

From the craft's descent over the meadow bookmark's site (`apps/slice/scripts/grass_landing.luau`, frame 150, about
500 m over the ground):

| Before: merged canopies past 1.5 km | After: impostors |
|---|---|
| ![](before_descent_canopies.jpg) | ![](after_descent_impostors.jpg) |

Before, past `mid_m` the forest turned into blotches of flat-colored spinning tops; after, it is made of the same
spruce, oak and birch out to the far tier's 5 km. Lower in the descent: [after_descent_lower.jpg](after_descent_lower.jpg).

The default start (`foliage_far.luau`: the landing site without the HUD), spruce from 30 m to the far ridges:
[default_start.jpg](default_start.jpg). The coast's palms past 200 m: [coast_palms.jpg](coast_palms.jpg). The alien
bookmark: [alien.jpg](alien.jpg).

## The hand-over

The same view with impostors (`Scatter::impostor_screen` 0.06, the default) and with the meshes kept out to `mid_m`
(`impostor_screen` 0), over MCP:

| Impostors past 0.06 of the view's height | Meshes (coarse LODs) |
|---|---|
| ![](handover_impostors.jpg) | ![](handover_meshes.jpg) |

The impostors keep the silhouette and density of the near spruce (LOD 0, which they are baked from); the coarse mesh
LODs had thinned to one leaf in five or fourteen, paler and see-through. The impostor takes over where LOD 3 would
have started, so that thinned LOD is never seen. At the hand-over an impostor is softer than the mesh it replaces (64
texels a frame for a tree about 90 pixels tall).

A spruce's atlas (8 x 8 frames over the upper hemisphere, the center straight down; `VEACH_IMPOSTOR_DUMP=<folder>`
writes them): [albedo and coverage](atlas_spruce_albedo.png), [normals and transmission](atlas_spruce_normal.png).

## Stability

At rest (the default start, three consecutive frames): mean FLIP 0.0065 between frames, the rest of the difference the
rain's streaks. During the descent the frames differ by the camera's motion only; no far tree blinks (frames blend
three views at the pixel's mip; shadows come from quads turned toward the sun, independent of the camera).

## GPU cost (approximate)

The descent view at frame 250, impostors on vs the mid tier's meshes out to 1.5 km (the far tier is impostors in both):

| Pass | Impostors | Meshes |
|---|---|---|
| visibility | 2.0 ms | 7.5 ms |
| sky map (three views) | 3.0 ms | 8.1 ms |
| shadows | 1.1 ms | 1.2 ms |
| shading | 2.7 ms | 3.1 ms |
| frame | 15.5 ms | 27.9 ms |

The bake: two models a frame, a few frames after their models exist (22 tree models on the home planet), behind the
loading screen. Each atlas is 512 x 512 twice (rgba8, five mips): about 2.7 MB per model.

## Known gaps

- Impostors do not sway (a fraction of a pixel at the hand-over distance) and glowing parts are not baked (far alien
  pods do not glow).
- An impostor at the hand-over is softer than the mesh; frames of 96 or 128 texels (BC7-compressed to stay within
  memory) would sharpen it (VCH-180 follow-up).
- Atlases are baked every run; the disk cache (VCH-153) would keep them per model key.
