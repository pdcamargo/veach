# 0104: Far terrain evaluates its layer rules per pixel from a baked field map; LOD changes cross-fade with a dither

Date: 2026-11-28

## Status

Accepted. Amends [0098](0098-terrain-materials.md) decision 1 (weights per vertex) for far terrain and
[0086](0086-amendments-from-building-voxel.md) decision 2 (whole-selection swaps) for what is drawn, not for what is
selected. Builds on [0097](0097-temporal-aa-as-built.md) (temporal AA) and [0093](0093-gpu-driven-core.md) (the
alpha-tested draw lists). VCH-162, [spec](../specs/terrain-distance/spec.md),
[findings](../research/spikes/terrain-distance/README.md).

## Context

The owner wants planets that look right from orbit and keep looking right all the way down, with little popping. Two
things got in the way. The six layer weights live on chunk vertices, and LOD keeps triangles about 20 pixels wide on
screen at every distance; near the ground height blending hides that, but far away, where only the layers' means are
left, a snow line or a beach border followed the coarse triangles: stair steps from orbit. And the streamed selection
swapped whole in one frame when every chunk was meshed: shape, normals and colors of everything that changed level
jumped at once, which the stationary holds measure as a per-frame jump of up to 0.125 (99.9th-percentile FLIP).
Everything here is the visual tier ([0043](0043-determinism-tiers-and-strict-floating-point.md)):
samples, meshes, the canonical vertex weights and the colliders stay as they are.

## Decision

1. **Far terrain evaluates the rules per pixel.** Past a pixel footprint the surface names (0.04 to 0.25 m per pixel
   by default: from about 60 m to 400 m away at 1440p), TerrainMaterial cross-fades from the vertices' weights to
   weights it evaluates itself from the same rules: altitude and slope from the pixel's interpolated position and
   normal, the two fields from a map, depth 0 (digs are near). The rules travel in the layer table (25 x 7 RGBA32F):
   up to four per slot, the depth window at 0 folded into the strength, rules only a dig shows left out. A finite window
   narrower than the altitude's change across the pixel is widened to it, so a border is never thinner than a pixel.
   Near the ground the vertices' canonical weights, with depth, stay; height blending is unchanged.
2. **The fields come from an octahedral map over the body.** A radial body with fields bakes, once, on the job system
   (bands of 16 rows, polled without waiting), the two fields at the datum and at `field_map_height_m` above it (the
   toolbox: the relief, across which its climate is linear in height), 1024 x 1024 texels by default, packed to RGBA8
   with each field's range in the table, and attached to the material's base-color slot when done. Per pixel the two
   shells are interpolated linearly in altitude (and extrapolated past them). Until it is attached, or on a flat body
   with fields, far terrain keeps the vertices' weights. A body without fields needs no map.
3. **The material reconstructs the body-frame position.** `MeshDraw` gains `material_wraps`, the whole periods
   `material_origin` was wrapped by (three int16 in the instance record's padding): `wraps * 65,536 m + origin +
   object position`, in float, half a meter at Earth's radius, plenty for borders seen from afar.
4. **A LOD change cross-fades with a dither.** The binding (`TerrainLodFade` in `engine/runtime`) keeps showing the
   last adopted selection; when the body's drawn set changes, the chunks new to it dither in while those it drops
   dither out over `TerrainLook::lod_fade_s` (0.35 s, a smoothstep), with complementary thresholds on one per-pixel
   noise (interleaved gradient noise, shifted every frame), and chunks in both sets are drawn whole. Each pixel shows
   exactly one of two complete, crack-free sets, so "never a hole" holds; temporal AA, whose disocclusion test already
   accepts a new LOD of the same ground by depth, averages the dither into a blend. Changes arriving during a fade wait
   for it (it runs three times faster) and are adopted together; an edit's remesh (the same slot) swaps at once; evicted
   meshes stay in the MeshStore while a fade draws them. Dissolving instances go through the alpha-tested lists
   (`vis_fs_masked` tests the dither, the material's alpha only when it is masked); shadow views draw the appearing set
   from halfway and the disappearing one before; photo mode skips the disappearing set. `lod_fade_s = 0` is the old
   swap.
5. **Distance haze is left as it is.** Aerial perspective already follows each ray through the air
   ([0092](0092-aerial-perspective-follows-the-air.md)); thickening it to hide LOD would be wrong for the atmosphere
   and is not needed once changes fade.

## Consequences

- From orbit the slice's planet shows its snow lines, beaches and rocky highlands along the ground's contours, at
  s = 1 and s = 0.01; up close nothing changes. Before and after: [findings](../research/spikes/terrain-distance/README.md).
- A LOD change is spread over 21 frames at 60 Hz instead of one: at the stationary holds the largest per-frame jump
  (99.9th-percentile FLIP, net of the jitter) drops 2 to 8 times (s = 1, 1 km: 0.099 to 0.027; s = 0.01, 10 km: 0.063 to
  0.008). New detail shows up to 0.35 s later (0.12 s more for a change waiting on a fade).
- Cost: the far rules take about 1.1 ms of shading on a screen of far terrain at 1440p on the M5 Max (up to 24 rules x
  5 table loads per pixel, only past the cross-over); the field map is 4 MB per body and bakes in 0.04 to 0.23 s on the jobs;
  fading chunks draw twice through the alpha-tested pipeline for 21 frames, with no measurable cost.
- The vertices' weights and the per-pixel ones are the same rules on the same surface, but the map holds the fields at
  10 to 20 km a texel at s = 1: a field-driven border can sit a little differently beyond the cross-over than in the
  ground's weights; the cross-over happens a few hundred meters away, where it is soft.
- `SurfaceInput` carries `material_wraps`; the instance record's last padding is used (`dissolve`).

## Alternatives considered

- **Geomorphing** (a finer chunk's vertices morph toward the coarser level's surface over a distance band): smooth for
  shape, but Transvoxel's transition cells sit in the coarser chunk with full-resolution vertices on the shared face,
  so the morph targets of both sides would have to agree bit for bit, and normals and colors still pop. The dither
  covers shape, normals and colors at once without touching meshing.
- **A per-parent swap** (0053's rule): needs meshes for mixed old and new neighborhoods' transition masks; 0086 left it
  until measurements demand it, and the fade makes the whole-selection swap's latency the only cost.
- **A baked weight map per body** (six weights per texel from the same rules): borders at the map's resolution (tens of
  kilometers a texel at s = 1) and no altitude or slope detail; the field map keeps those per pixel.
- **Climate fields evaluated per pixel** (the procgen program on the GPU): exact, but the toolbox's fields are a
  procgen program the engine does not compile to shaders, and per-pixel noise of ten octaves costs more than one map
  read.
- **Thicker haze at distance:** hides pops by hiding the planet; physically wrong at most altitudes.
