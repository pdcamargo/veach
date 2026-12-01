# Sun shadows in the real-time renderer

**Status:** Implemented
**Area:** render
**Owner:** dev lead

## Summary

The brightest suns cast cascaded shadow maps in the real-time renderer, from the cockpit out to a kilometer, through
the GPU-driven path of ADR 0093: each cascade culled on the GPU into its own compacted draw lists and drawn depth-only,
alpha-tested foliage with its coverage test. The shading function looks the shadow up in one place. Photo mode is
unchanged.

## Motivation

Nothing cast a shadow in real time: the slice looked flat, the dug hole's walls were sunlit, Bistro's street had no
shade. ADR 0062 decided cascaded shadow maps near and analytic occluders far; ADR 0090 gave the RHI depth bias,
comparison samplers and texture arrays; ADR 0093 gave the culling and indirect draws the cascades reuse. Item 4 of the
renderer pass (VCH-142).

## Requirements

- The brightest directional lights (at most two, ADR 0062) MUST cast shadow maps; other lights MUST stay unshadowed
  by geometry, and a camera MUST be able to choose fewer (`SunShadows.suns`, 0 turns shadow maps off).
- Each shadowed light MUST have 1 to 4 cascades (default 4) ending at `SunShadows.distance` meters (default 1000), each
  a quarter of the next; distances MUST be meters at every body scale.
- A cascade MUST be fitted to the bounding sphere of its slice of the camera's frustum and snapped to whole texels of
  a grid fixed in the render frame, so static shadows neither change size as the camera turns nor shimmer as it moves,
  including when render space moves to another 64 m cell (ADR 0045, ADR 0085).
- Casters MUST be culled per cascade on the GPU by the GPU-driven culling, against the cascade's box and against the
  camera's frustum slice swept away from the light, dropping casters under 0.35 texel in radius and instances under
  2.5 texels (grass clumps and pebbles in a far cascade, [ADR 0133](../../adr/0133-foliage-that-holds-still-and-reads-green.md));
  survivors MUST be drawn by indirect draws from compacted lists (ADR 0089), alpha-tested ones with their alpha test
  filtered by the shadow texel's footprint, and cascades with texels of 10 cm or more without the wind's sway.
- Casters MUST also be culled, without changing any pixel, where they shadow none of this frame's receivers (the
  camera's depth, marked on each cascade's map as far as its lookups reach) and where they hide behind other casters
  as the light sees them (two-phase occlusion from the light: last frame's map of the cascade, then this frame's first
  phase), and the shading MUST skip the filter where every texel it could read is nearer the light (VCH-143).
- The last two cascades (of three or four) MUST be kept from frame to frame while nothing in the scene, the render
  frame or the lights changed since the frame before and their map still covers the slice they serve: drawn whole
  once, with spheres 1.125 times their slice's (always, so their texels never change size), then not drawn again.
  When something over a kept cascade changes (streaming, a craft, the camera moving, the light turning), it MUST stay
  in use while its next map is drawn a strip a frame into a second layer of the map, on a fit held for the cycle and
  placed where the slice will be (VCH-214, [ADR 0147](../../adr/0147-far-shadow-cascades-drawn-a-strip-a-frame.md)):
  16 strips for the third of four, 24 for the last, cut so each costs about as much GPU time as the others (from an
  earlier cycle's), fewer and several a frame when the camera moves too fast for the kept map to cover the slice
  meanwhile; a light's two cascades take turns a frame each while both draw. The new map MUST be swapped in when
  whole, and redrawn again at once if something changed over a strip it had already drawn. Only a kept map that no
  longer covers the slice (the camera turned) is drawn whole at once, as is every kept cascade on the first frame and
  on a frame the render frame or the lights changed: never for that frame's receivers alone, since the sky occlusion
  looks up points the camera does not see in the kept cascades (only those, `ShadowFrame::view_axis.w`), and a map
  without them lit a cave's chamber on its first frame (VCH-223). Render space moving to another cell MUST carry the
  kept maps along, not drop them.
- Casters between a cascade and the light MUST cast even when they lie beyond its near plane.
- Acne and peter-panning MUST be held off by a slope-scaled raster bias on the casters and a normal offset and a
  constant bias on the receivers, sized in texels of each cascade.
- Lookups MUST filter with the comparison sampler (PCF), widened by a blocker search to the penumbra the light's
  angular radius gives (soft shadows that harden at contact), at least 1.5 texels wide.
- Each cascade's last tenth MUST blend into the next, and the last cascade MUST fade out over the last fifth of the
  distance; beyond it nothing in the scene shadows the sun (the surface's own facing still does).
- The lookup MUST be one call in the shared shading function (`light_shadow`), returning 1 for a light without a map.
- Nothing MUST need ray tracing; photo mode MUST be unchanged.
- What each cascade drew MUST be readable (`CullStats::shadow_meshlets_drawn`, MCP `gpu_timings`).
- The scene's mesh buffers and textures MUST be declared to the render graph once per frame, as read-only groups
  (`RenderGraph::import_group`), so that the cascades' passes cost no CPU per scene resource (VCH-143).

## API sketch

```cpp
// On a camera entity (Scriptable). Without it a camera has these defaults.
struct SunShadows {
    std::uint32_t suns = 2;           // 0 turns shadow maps off; at most 2
    float distance = 1000.0f;         // meters from the camera where the last cascade ends
    std::uint32_t cascades = 4;       // 1 to 4, each four times the reach of the one before
    std::uint32_t resolution = 2048;  // texels per side of every cascade, 256 to 4096
};

// The geometry, public for tests and tools (veach/render/shadow_cascades.hpp):
std::array<float, 4> render::cascade_splits(float distance, std::uint32_t count);
render::CascadeFit render::fit_cascade(const RenderView&, const math::dvec3& origin, math::vec3 toward_light,
                                       float near, float far, std::uint32_t resolution);
std::vector<std::uint32_t> render::shadowed_lights(std::span<const RenderLight>, std::uint32_t max);
```

```lua
camera:set(c.SunShadows, { suns = 1, distance = 200, cascades = 3, resolution = 2048 })  -- a cockpit-scale scene
```

```slang
// The seam in the shading function (realtime_shade.slang): the share of light i its shadow map lets through.
const float shadow = light_shadow(shadows, i, position, facing, l, cos_l, view_distance, light.size);
```

## Acceptance criteria

- **shadows.AC1** — Cascades end at the shadow distance, each a quarter of the next, at most four.
- **shadows.AC2** — A cascade keeps its radius and texel size as the camera turns; a static point keeps its place
  within its texel as the camera moves by fractions of a texel; render space moving 64 m with the camera in place
  leaves every texel coordinate unchanged.
- **shadows.AC3** — The two brightest directional lights cast; point and spot lights and dark lights do not; `suns`
  limits the count.
- **shadows.AC4** — On the GPU (Metal, DX12/WARP): a box shadows the floor under a sun (the shaded floor loses the
  sun's share), the same pixel is lit with `suns = 0`, and a box whose shadow falls away from the view is not drawn
  into the nearest cascade (`CullStats::shadow_meshlets_drawn`).
- **shadows.AC5** — The goldens that change on purpose are regenerated and listed with their FLIP deltas (Bistro at
  noon and sunset, FlightHelmet in real time, the runtime mesh in real time); the others, photo mode's included,
  pass unregenerated. The thin-triangles golden turns shadow maps off: it checks shading, not the fins' shadows.
- **shadows.AC6** — Screenshots of Bistro at noon and sunset (against photo mode), the slice landed and from inside the
  dug hole at s = 0.01 and s = 1, the SP-16 field and a low sun's long shadows, and a moving camera's frames, show no
  acne, no peter-panning and no shimmer ([findings](../../research/sun-shadows/README.md)).
- **shadows.AC7** — A read-only group is one access per pass: the plan shows it once, every pass names the same group
  id to the backend in a frame and the next frame's is another; writing it, or reading it in another state, is
  `render.graph_invalid`.
- **shadows.AC8** — On the GPU: a box hidden from the sun behind a roof, its shadow on a floor the camera sees, and a
  box whose shadow falls on floor the roof hides from the camera, are not drawn into the cascade; the image is the
  frame's before the culling knew of them.
- **shadows.AC9** — On the GPU: in a still scene the third cascade is drawn whole on the first frame, then not at all,
  with the image unchanged; a box that moves has it drawn again (a strip a frame,
  shadows.AC12), then kept again once the scene is still.
- **shadows.AC10** — The texel grid is anchored to the render origin rounded to 256 m, not to the frame's origin: a sun
  turning by a planet's spin (6.6e-7 rad a frame at the slice's meadow, render origin 640 km from the frame's)
  slides the grid against a point near the camera by under 0.05 texel over eight frames. Anchored at the frame's
  origin it slid by a random fraction every frame and every thin caster's shadow re-rasterized: the blinking dark
  dots on the slice's grass and leaves (VCH-200).
- **shadows.AC11** — A kept cascade rebased to render space moved by a cell keeps every point's place and depth on its
  map and its culling planes; it covers its own slice with an eighth of its radius to spare, less the lookups' margin
  (`cascade_slack`), and stops covering once the camera has moved past that; a cascade fitted with a lead is the one
  fitted from the camera moved by it.
- **shadows.AC12** — On the GPU: after a box moves over a kept third cascade, the next map is drawn over at least
  eight frames, none drawing a third of the whole map's meshlets, then kept; the image then matches, within one level
  of 255, the same scene with the cascade drawn whole.

## Out of scope

- Shadows of point and spot lights, cloud shadows, ring shadows (ADR 0062's analytic occluders; eclipses already dim
  the sun's radiance), far-terrain self-shadowing beyond the last cascade (a horizon map from the toolbox's coarse
  heights), quality presets choosing the cascade count and resolution (ADR 0064), cached cascades in a scene where
  something always moves (a static/dynamic caster split): VCH-143.
- Temporal filtering of the penumbrae (with TAA, ADR 0061).

## Open questions

None.

## Links

- ADRs: [0095](../../adr/0095-sun-shadows.md), [0100](../../adr/0100-sun-shadow-culling.md), [0062](../../adr/0062-shadows-ambient-reflections.md),
  [0093](../../adr/0093-gpu-driven-core.md), [0090](../../adr/0090-rhi-texture-kinds-updates-and-raster-state.md),
  [0045](../../adr/0045-large-world-positions-and-reference-frames.md),
  [0147](../../adr/0147-far-shadow-cascades-drawn-a-strip-a-frame.md)
- Backlog: VCH-142, VCH-143, VCH-214
- Guides: [rendering](../../guides/rendering.md)
- Measurements: [sun shadows](../../research/sun-shadows/README.md), [far cascades a strip a frame](../../research/spikes/perf/README.md#far-shadow-cascades-a-strip-a-frame-vch-214)
