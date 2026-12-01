# 0149: Far trees are impostors baked from their own models, per species and variant

Date: 2026-12-01

## Status

Accepted. Supersedes [0124](0124-scatter-as-data-in-tiers.md) decision 2's far tier (merged canopies of crowns) and
closes VCH-180's impostors; builds on [0093](0093-gpu-driven-core.md) (the GPU scene, the visibility buffer),
[0133](0133-foliage-that-holds-still-and-reads-green.md) (coverage filtered by the pixel's footprint) and
[0140](0140-grass-is-geometric-blades-on-world-tiles.md) (vertices that carry data a shared function turns into
geometry in every pass). Backlog VCH-226, VCH-180; spec: [scatter](../specs/scatter/spec.md) (scatter.AC13);
findings and images: [impostors](../research/spikes/impostors/README.md).

## Context

The owner's playtest (2026-11-30): "the far merged trees look nothing like the trees they stand for; they're seeded,
so they could be merged knowing which tree each one is." The far tier drew each 256 m region's canopy as one mesh of
spinning tops (a cone up, a cone down, six sides) in one flat color per item: a forest from 1.5 km on read as green
bumps of another hue and shape than the trees in front of them, and the hand-over at `mid_m` showed. The trees are
procedural models (ADR 0117) with scanned leaf atlases and procedural bark; their look comes from their materials,
evaluated in Slang, which no CPU code reproduces.

## Decision

1. **Bake each tree model through the renderer, with its own materials.** A module asks for a bake by putting an
   `ImpostorBake` (a mesh, its materials, the sphere around it, a shared state) in `RenderWorld::impostor_bakes`. The
   scene renderer adds the model as a record no view culls (`instance_bake`) and draws it, two models a frame at most,
   in one instanced draw into an atlas of 8 x 8 frames: frame (i, j) is an orthographic view along the hemi-octahedral
   direction of its grid corner (Brucks 2018), the model's sphere filling the frame. The fragment shader evaluates the
   material as the shading would see it from that direction (`evaluateSurface`, the alpha test filtered by the bake's
   texel): albedo (sRGB-encoded) with coverage, and the shading normal (model space) with the share of light the surface
   lets through (ADR 0133's transmission). The bake renders at twice the atlas's 64 texels a frame, is copied out and
   read back (`ReadbackQueue`); on the render thread `impostor_atlas` averages each texel's samples weighted by their
   coverage, grows colors into uncovered texels within a frame (no dark fringes where filtering reaches them), builds
   five mips per frame (never mixing frames) and scales each coarser mip's alpha so the share of texels passing the
   cutoff is the finest's (coverage kept: a tree a few texels across neither thins nor vanishes). The module adds the
   two textures and a `NatureImpostor` material to the MeshStore.
2. **An impostor is a quad whose vertices carry the model's frame.** `render::impostor_quad` writes an upright square's
   corners around the capture's center with the model's up (normal), x axis (tangent) and the capture's radius
   (tangent.w); the mesh carries `MeshData::impostor_reach` (`instance_impostor` on its records; culling grows meshlet
   spheres by it). In every pass, `scene.slang`'s `impostor_vertex` (veach/impostor.slang) recovers the center and
   turns the square toward the camera (the `GrassFrame`'s), lifted 0.4 of its radius toward it so the half of the tree
   nearer the viewer does not sink behind its ground; as a shadow caster it faces the light (the cascade's depth row),
   so a tree casts its own silhouette as seen from the sun, steady while the camera turns. The uv carries the viewing
   direction's continuous frame coordinates in its integer part and the corner in its fraction, so the alpha test
   (which sees only the uv) and the shading agree.
3. **Three frames blended, at the pixel's mip.** `NatureImpostor` takes the three frames around the viewing direction
   with their barycentric weights, each at the same corner coordinates, blends coverage and premultiplied color, and
   reads the mip the uv's screen footprint asks (clamped to frames of four texels). Silhouettes morph as the view
   turns instead of switching; the baked normals turn with the instance's frame, so impostors are lit by the sun, the
   sky and its occlusion like the trees; their transmission lets backlit crowns glow as the leaves do.
4. **The mid tier hands over to the impostor; the far tier draws the same impostors.** Every tall item's variants
   (5 m and up) are baked once their models exist, each frame filling the sphere from the mesh's center to its
   farthest vertex. A batch of a tree gets its impostor as one more LOD where the tree fills `Scatter::impostor_screen`
   (0.06) of the view's height (render scale and `lod_scale` included, as every LOD), in place of the mesh LODs that
   would start below that size (the coarsest, one leaf in fourteen, thinner and paler than the tree, is never seen),
   cross-faded by the batch LOD dither. The far tier's regions place a tree
   per slot as the canopies did (the same canonical-shaped visual-tier sampling, `place_canopy`), now with the item's
   variant and a yaw from the slot's hash, and draw each as that variant's impostor, a little larger (the fourth root
   of the trees the slot stands for, at most 2) where one stands for several; the region dithers in past
   0.92 x `mid_m` as before. A loading screen waits for the bakes with the regions.
5. **Components.** `Scatter::impostors` (true) and `Scatter::impostor_screen`; `ScatterReadout::impostors` counts the
   models baked. Without impostors the far tier draws nothing.

## Consequences

- From 300 m up and from the ground, the forest past a few hundred meters is made of the trees in front of it: their
  species, their colors under the scans, their silhouettes; there is no band at `mid_m` (findings).
- A far tree is two triangles where a canopy crown was twelve, and a mid-tier tree past the hand-over two where its
  coarse LODs had hundreds: over the forest from 500 m, the visibility pass went from 7.5 to 2.0 ms and the sky map's
  views from 8.1 to 3.0 ms (approximate, findings).
- At the hand-over an impostor (64 texels a frame) is softer than the mesh it replaces.
- Every tall model costs a 512 x 512 atlas twice (rgba8, five mips: about 2.7 MB); the home planet's 22 tree models
  about 60 MB. Bakes take a few frames after the models exist, behind the loading screen.
- Impostors do not sway; at the hand-over distance the sway is a fraction of a pixel. Glowing parts (alien pods) are
  not baked: far alien trees do not glow.
- Photo mode draws neither batches nor the far tier (as before).

## Alternatives considered

- **A CPU bake** (rasterizing the model with its parameters' colors): it cannot see the scanned leaf atlases' texels
  without decoding the cooked BC7, nor the materials' Slang logic; colors would drift from the near trees'.
- **Keeping canopies with the leaves' scan color**: shapes still wrong, and no per-species silhouette.
- **One frame per view, nearest**: frames pop as the camera moves (every 20 degrees); three-frame blending costs two
  more taps per pixel.
- **Per-instance impostors for the whole far tier through `InstanceBatch`**: two GPU records per tree for hundreds of
  thousands of trees; merged region meshes of quads cost one record per region.
- **Pixel depth offset and parallax per frame (Brucks)**: sharper intersections with the ground, but the visibility
  buffer stores triangle ids, not depth written by materials; at the distances impostors draw the lift is enough.
