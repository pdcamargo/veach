# Rendering: features, shaders, render graph, goldens

How to draw something in Veach today. Design: [ADR 0027](../adr/0027-resource-binding-model.md) (bindless
binding), [ADR 0029](../adr/0029-render-graph-sync-and-barriers.md) (barriers),
[ADR 0009](../adr/0009-shader-compilation.md) (shader compilation), [spec](../specs/first-light/spec.md).
The working example is `apps/lab/src/triangle_feature.cpp`.

**Where the renderer is going.** The real-time renderer is a stylized PBR rasterizer with no real-time GI or path
tracing ([ADR 0039](../adr/0039-realtime-renderer-is-raster-pbr.md)). It is a GPU-driven visibility buffer
([ADR 0060](../adr/0060-gpu-driven-visibility-buffer.md)); its core is described below ([ADR 0093](../adr/0093-gpu-driven-core.md),
[spec](../specs/gpu-driven-renderer/spec.md)). Real-time features never require hardware ray tracing
([ADR 0003](../adr/0003-platforms-and-hardware-target.md)); only photo mode uses it.

## The shape of a frame

```
Extract:  extractors read components   ->  RenderWorld (renderer-owned, rebuilt every frame)
Render:   RenderGraph: "clear" -> every RenderFeature::record() -> the overlays' record() -> "present" / "screenshot"
          compile (order, culling, barriers) -> execute into one CommandList -> submit
```

**Cameras.** A `veach::Camera` on an entity with a `veach::Transform` becomes a `render::RenderView` (view and
projection matrices, reverse-Z, infinite far plane). `FrameContext::view` is the primary one, or null when no
camera is active: a feature that draws in render space multiplies by `view->view_projection` (or unprojects with
`inverse_view_projection` for rays) and falls back to identity. Spec: [render-views](../specs/render-views/spec.md).

**Render space, not world space.** Positions are doubles in reference frames ([frames](../specs/frames/spec.md),
ADR 0045). Extraction picks one render origin per frame, the primary camera's position in its frame rounded to a 64 m
grid, and puts every view, draw and light relative to it, in that frame's axes (`RenderWorld::space`), computing in
double and casting to float32. So the GPU never sees a large number, and a flat scene near the origin renders exactly
as before. Use `view.height_in_frame` and `view.up` for altitude-like quantities, never `view.position.y`. A module that
draws its own content gets it into render space with `render::RenderSpaceMap(world, out.space)` (`matrix(pose)`,
`point(frame, p)`); keep GPU vertices relative to small local origins and rebase only the origins.

Gameplay never sees GPU handles. A module gets data across by registering an **extractor**, which copies
components into a type stored in `RenderWorld`. It draws by adding a **feature**:

```cpp
auto& renderer = veach::services(world).get<veach::render::Renderer>();
renderer.add_extractor("my.thing", [](const veach::World& w, veach::render::RenderWorld& out) {
    w.each([&](const Thing& t) { out.emplace<ThingState>({t.size}); });
});
renderer.add_feature(std::make_unique<ThingFeature>());
```

## Writing a feature

```cpp
class ThingFeature final : public veach::render::RenderFeature {
public:
    std::string_view name() const override { return "my.thing"; }

    veach::Result<> prepare(veach::rhi::Device& device) override {
        // Create pipelines, buffers and acceleration structures once. A failure disables the feature and is logged.
    }

    void record(veach::render::RenderGraph& graph, const veach::render::FrameContext& frame) override {
        const ThingState* state = frame.world.get<ThingState>();
        if (!state) return;
        auto data = graph.import(buffer_, "thing data", veach::rhi::ResourceState::shader_read);
        graph.add_graphics_pass("thing",
            [&](veach::render::PassBuilder& b) {           // declare EVERY access: barriers + residency come from this
                b.read(data);
                b.color_target(frame.scene_color, veach::rhi::LoadOp::load);
            },
            [this, data](veach::render::PassContext& ctx) {
                ctx.cmd.set_pipeline(pipeline_);
                ctx.cmd.set_parameters(Params{ctx.device.descriptor(ctx.buffer(data))});
                ctx.cmd.draw(3);
            });
    }
};
```

Rules:

- **Declare every resource a pass touches**, with the state it is used in. The graph turns those declarations
  into barriers (DX12) and residency (`useResource` on Metal). An undeclared resource works by accident on one
  backend and fails on the other. Metal validation catches it in debug builds.
- **Never issue barriers yourself.** If you need a state the graph can't express, extend the graph.
- Resources you own across frames are `import()`ed with the state they are in *now*. Track it yourself, the
  way `TriangleFeature` tracks its acceleration structures (`undefined` before the first build, `accel_read`
  after). Transient textures (`graph.create_texture`) are allocated and reused by the graph.
- Many resources that no pass writes (a scene's mesh buffers and textures) are one `import_group()`: a pass reads
  the group as one access, the graph emits no barrier for it, and Metal resolves which members need naming once per
  frame. Bistro's scene is two groups instead of about 3,000 accesses in every pass that reads it.
- `frame.scene_color` is `rgba8_unorm`, already cleared to `render::background_color`. Draw into it with
  `color_target(..., LoadOp::load)` or write it as a storage texture from compute (`shader_write`).
- See what the graph decided: `--log-level debug` prints `RenderGraph::describe()` (order, culled passes,
  barriers) whenever it changes.

## Overlays: drawn over the finished frame

Features record in registration order, and an app usually registers its scene renderer after the engine's modules.
A feature that must draw over the finished, display-referred image (a HUD, a debug label) returns true from
`RenderFeature::overlay()`: `Renderer::render` records every other feature first, then the overlays, each group in
registration order. An overlay draws into `frame.scene_color` with `LoadOp::load` and must not write anything a later
feature reads. The screen-space text overlay is the example: `render::TextRenderer` (`src/text.cpp`,
`shaders/text.slang`, [spec](../specs/text-overlay/spec.md)), which draws every `ScreenText` component as one
instanced pass, "text overlay".

## The transparent stage: forward surfaces

Surfaces that are not in the visibility buffer (water, particles; glass later) draw in ADR 0060's transparent
stage ([ADR 0110](../adr/0110-canonical-water-foundations.md)): override `RenderFeature::record_transparent`. The
real-time renderer calls it for every prepared feature, by `transparent_order()` (default 0; particles, which blend
without writing depth, return 100, [ADR 0119](../adr/0119-particles.md)) then registration order, after opaque shading and before
temporal AA. The sky's clouds are composited into `radiance` between the two groups, at
`render::transparent_order_after_sky` (50, [ADR 0132](../adr/0132-clouds-and-transparents-before-temporal-aa.md)): a
surface that writes depth (water, glass) returns less and the clouds are marched against it; what blends without
writing depth returns 50 or more, is drawn over the clouds and reads them in `TransparentStage::clouds`
(`render::CloudLayer`: their color and distance at the march's resolution) to fade where a cloud is nearer. The stage runs inside the real-time renderer's own `record` (so possibly before your feature's `record` of the same frame: do your compute
there or in whichever of the two runs first). `TransparentStage` hands you:

- the targets: `radiance` (rgba16_float, pre-exposed, alpha 1 on a surface), `motion` (rg16_float, previous minus
  current UV without the jitter), `visibility` (rg32_uint) and `depth` (reverse-Z): draw with `view_projection` (the
  jittered one), test `greater` and write depth, write `{render::forward_surface_bit | forward_surface_id(key), 0}`
  into visibility so temporal AA keeps your surface's history;
- the shade pass's lighting: the `SkyFrame`, the lights, the sun shadow maps and the exposure state, declared at once
  by `read_lighting(builder)`; the same Slang functions as `realtime_shade.slang` (`punctual_irradiance`,
  `sky_light_irradiance`, `ambient_light`, `aerial_perspective`) light the surface like the opaque scene;
- with `reads_opaque_copy()` returning true, `opaque_radiance` and `opaque_depth`: the scene before the stage, for
  refraction and depth fades.

The sun shadow maps are fitted to the opaque depth before the stage, so a surface far above the opaque one under it
(water over a sea floor) reads them wrongly; the ocean does not read them yet (VCH-155). `shaders/ocean.slang` and
`src/ocean.cpp` are the working example.

**The camera's medium.** `RenderView::medium` says what the camera is in: `air` by default, `interior` for a camera
with a `SealedInterior` component, `water` (with its depth) when a module's extractor finds it under a water surface
(the toolbox's ocean does). Underwater rendering will read it.

## Depth, culling and integer targets

A graphics pass declares its attachments; the pipeline states how it uses them:

```cpp
auto ids = graph.create_texture({w, h, rhi::Format::rg32_uint, rhi::TextureUsage::color_target, "ids"});
auto depth = graph.create_texture({w, h, rhi::Format::depth32_float, rhi::TextureUsage::depth_target, "depth"});
graph.add_graphics_pass("visibility",
    [&](PassBuilder& b) {
        b.color_target_uint(ids, rhi::LoadOp::clear, {0xFFFFFFFF, 0xFFFFFFFF, 0, 0});  // integers, exact
        b.depth_target(depth, rhi::LoadOp::clear, 0.0f);  // reverse-Z: 0 is the far plane
    }, ...);

rhi::GraphicsPipelineDesc desc;  // ...entries, as before
desc.color_formats = {rhi::Format::rg32_uint};
desc.depth_format = rhi::Format::depth32_float;  // must match the pass's depth attachment
desc.depth_test = true;
desc.depth_write = true;
desc.depth_compare = rhi::CompareOp::greater_equal;  // nearer is greater (reverse-Z)
desc.cull = rhi::CullMode::back;                    // front faces wind counter-clockwise (glTF)
```

- The defaults are no depth test, no depth write and no culling. A pipeline that tests or writes depth without a
  `depth_format` is rejected (`rhi.invalid_pipeline`).
- The depth target is in `depth_write` for the pass; the graph emits its barriers like any other access.
- Integer formats (`rg32_uint`, `r32_uint`) are read with `Load` (never filtered) and cleared with
  `color_target_uint`. Metal clears them exactly; DX12 clears through floats, so integer clear values must be at
  most 2^24 or exactly `0xFFFFFFFF` (anything else is logged as an error).
- **MSAA, Metal only (spike SP-16).** A texture with `sample_count` 2, 4 or 8 lives in tile memory: usable only as a
  color or depth target of one pass, never loaded, stored, sampled or copied. `PassBuilder::resolve(ms, target)`
  averages its samples into a single-sampled `target` at the end of the pass (depth: the farthest sample). Pipelines
  set the same `sample_count`, and `alpha_to_coverage` for foliage. DX12 rejects it (`rhi.not_implemented`); the
  real-time renderer does not use it ([ADR 0060](../adr/0060-gpu-driven-visibility-buffer.md),
  [SP-16](../research/spikes/sp-16-visibility-vs-forward.md)).

## Indirect draws and dispatches

A compute pass writes the arguments; a later pass draws or dispatches with them
([spec](../specs/gpu-driven-rhi/spec.md), [ADR 0089](../adr/0089-indirect-work-and-fixed-latency-readback.md)):

```cpp
// BufferUsage::indirect for arguments (storage too, so a shader can write them); BufferUsage::index for indices.
graph.add_compute_pass("cull", [&](PassBuilder& b) { b.read(instances); b.write(args); }, ...);
graph.add_graphics_pass("draw",
    [&](PassBuilder& b) {
        b.read(args, rhi::ResourceState::indirect_argument);
        b.read(indices, rhi::ResourceState::index_read);   // indexed draws only
        b.color_target(color);
    },
    [=](PassContext& ctx) {
        ctx.cmd.set_pipeline(pipeline);
        ctx.cmd.set_parameters(params);
        ctx.cmd.draw_indexed_indirect(ctx.buffer(indices), ctx.buffer(args), /*offset*/ 0);
    });
// In a compute pass: ctx.cmd.dispatch_indirect(ctx.buffer(args), offset) after b.read(args, indirect_argument).
```

- The shader writes `rhi::DispatchIndirectArgs`, `DrawIndirectArgs` or `DrawIndexedIndirectArgs` as `uint`s into a
  `RWStructuredBuffer<uint>`; they are both APIs' own layouts.
- `draw_indirect(args, offset, draw_count, stride)` draws `draw_count` records; the count is the CPU's. To vary the
  amount of work on the GPU, compact the survivors into a list and write `instance_count`, or zero the records you
  skip. There are no count buffers (Metal has none).
- Keep `first_instance` and `vertex_offset` 0: Metal adds them to `SV_InstanceID` and `SV_VertexID`, D3D12 does
  not. Put offsets in your own data.
- Offsets and strides are multiples of 4; every backend, null included, asserts that the records fit.

## Reading GPU results back

`FrameContext::readbacks` copies a buffer to the CPU without waiting. The bytes reach your callback exactly
`frames_in_flight` frames later (2 by default), on every backend:

```cpp
frame.readbacks->read(graph, counts, sizeof(std::uint32_t), [this](Result<render::ReadbackData> data) {
    if (data) {
        std::memcpy(&visible_, data->bytes.data(), sizeof(visible_));  // data->frame: the frame that copied it
    }
});
```

- The source buffer needs `BufferUsage::copy_src`; the queue adds a transfer pass that reads it in `copy_src`.
- Callbacks run inside `Renderer::render()`. Copy the bytes into your module's own state and read them from a
  system later; never write the World from a callback. GPU results are visual or diagnostic only: never feed them
  into canonical simulation (ADR 0043).
- On the null RHI the bytes are zeros. A frame whose graph fails to compile drops its readbacks
  (`render.readback_dropped`).
- `Device::is_complete(submission)` answers "has this finished?" without waiting, for code outside the frame loop.

## Texture kinds, updates, blending and samplers

[Spec](../specs/rhi-textures/spec.md), [ADR 0090](../adr/0090-rhi-texture-kinds-updates-and-raster-state.md).

```cpp
// A froxel volume written in compute and sampled as a Texture3D.
auto volume = device.create_texture({.width = 160, .height = 90, .format = rhi::Format::rgba16_float,
                                     .usage = rhi::TextureUsage::storage | rhi::TextureUsage::sampled,
                                     .debug_name = "froxels", .type = rhi::TextureType::d3, .depth = 32});
params.out = ctx.device.descriptor(ctx.texture(v), rhi::View::storage);   // RWTexture3D<float4>
params.volume = ctx.device.descriptor(ctx.texture(v));                    // Texture3D<float4>

// Shadow cascades: a 2D array of depth, one layer per pass, PCF through a comparison sampler.
b.depth_target(cascades, rhi::LoadOp::clear, 0.0f, {.layer = i});
desc.depth_bias = {.constant = -2, .slope = -1.5f};   // reverse-Z: negative pushes away from the light
auto pcf = device.create_sampler({.compare = rhi::CompareOp::greater_equal});  // SamplerComparisonState

// Streaming: stage bytes and copy them into a box of one mip, in a transfer pass the graph orders.
render::upload_texture(graph, *frame.uploads, layers, {.mip = 0, .base_layer = 2, .layer_count = 1}, bytes);

// Transparency and terrain.
desc.blend = {rhi::BlendMode::premultiplied};
auto terrain = device.create_sampler({.address = rhi::AddressMode::repeat,
                                      .max_anisotropy = rhi::terrain_anisotropy});
```

- **Types.** `d2`, `d2_array`, `d3`, `cube` (6 layers: +X, -X, +Y, -Y, +Z, -Z) and `cube_array`. Read descriptors
  have the type's Slang type; storage descriptors are `RWTexture2D`, `RWTexture3D`, or `RWTexture2DArray` for arrays
  and cube faces. In Slang a depth texture is `Texture2D<float>` and `SampleCmp` works on it on both backends.
- **Parts.** `descriptor(texture, view, {.base_mip, .mip_count, .base_layer, .layer_count})` views a run of mips and
  layers; storage views see one mip. Point absent textures at `null_descriptor(DescriptorKind::texture_3d)` and the
  other kinds, as for any handle (ADR 0027).
- **Data.** Initial data and uploads are tightly packed per mip in KTX2 order: layers, then depth slices, then rows
  (`rhi::mip_bytes`). `upload_texture` regions with zero extents reach the edge of the mip; regions uploaded to one
  texture in one frame must not overlap. The ring's memory is reused when its frame slot comes round, so stage only
  in the frame that copies.
- **Barriers.** The graph keeps a state per mip. `graph.mips(texture, first, count)` is a resource of its own over
  those mips: a pass can read mip n - 1 while it writes mip n (a HiZ pyramid, a mip chain), and passes touching
  different mips are not ordered against each other. Shaders reach them through
  `descriptor(ctx.texture(view), view, ctx.range(view))`. A pass may not touch a mip twice (through the texture and a
  view of it). A texture whose mips end the graph in different states moves to its final state, or mip 0's. Layers
  are still tracked together: a pass writing one layer and a pass reading another are ordered.
- **Blend modes.** `alpha` is straight alpha, `premultiplied` expects `rgb * a` from the shader, `additive` adds color
  and keeps the destination's alpha. Integer targets cannot blend.

## GPU timings

The graph times every pass it executes with GPU timestamps (`CommandList::begin_timing`/`end_timing`; Metal
samples at encoder boundaries, DX12 writes timestamp queries). `device.last_frame_timings()` returns the last
completed frame's passes by name, in execution order; MCP `gpu_timings` returns the same after waiting for the
GPU. A device that cannot time passes says why in `FrameTimings::unavailable`. On Metal a pass's time spans its
encoders, so a transfer pass with many builds is first start to last end.

## Shaders

1. Write Slang in `<module>/shaders/<name>.slang`. Reach resources only through `DescriptorHandle<T>` fields in a
   `[[vk::push_constant]] ConstantBuffer<Params>`.
2. Register it in CMake:
   ```cmake
   veach_add_shader(my-target shaders/thing.slang ENTRIES vs_main:vertex fs_main:fragment)
   veach_add_shader(my-target shaders/thing_cs.slang ENTRIES main:compute)
   veach_shader_library(my-target NAMESPACE my_shaders)   # once per target, after the shaders
   ```
3. Include `"my_shaders.hpp"` and pass `&my_shaders::thing()` to the pipeline description. For compute,
   `threads_per_group` must equal the shader's `[numthreads]`.
4. Mirror `Params` with a C++ struct and **check it against the shader's reflected layout** (VCH-041):
   ```cpp
   struct TraceParams { rhi::DescriptorHandle output; rhi::DescriptorHandle scene; std::array<std::uint32_t, 2> size; };
   static_assert(rhi::parameters_match<TraceParams>(my_shaders::layout::thing_cs,
       {VEACH_PARAM(TraceParams, output), VEACH_PARAM(TraceParams, scene), VEACH_PARAM(TraceParams, size)}));
   ```
   `my_shaders::layout::<stem>` is generated from Slang's reflection of the shader. Different field names, order,
   offsets or sizes are a compile error, and the hygiene check fails if a shader with a parameter block has no
   such check. The shader build itself fails on `float3`/`uint3` members and 3-row or 3-column matrices, whose
   layout differs between Metal and HLSL (ADR 0027). Use 8-byte `rhi::DescriptorHandle`s for handles, and never
   leave one unwritten (handle 0) where a shader might read it, even behind a flag: the compiler may load the
   descriptor before the branch. Point absent resources at `device.null_descriptor(kind)` (ADR 0027). Keep raster and compute entry points that need different parameters
   in separate `.slang` files.

macOS builds compile to `.metallib`. Windows builds compile every entry point to DXIL, and the Windows CI job
renders the goldens with it on WARP, so non-portable Slang fails CI either way.

## Scenes, materials, lights, and the two renderers

- **Scenes:** `SceneInstance { path = "assets/x.gltf" }` spawns the glTF as child entities (`Transform`,
  `MeshInstance`, lights). Import and cooking, meshlets included: [ADR 0011](../adr/0011-gltf-import-and-cooking.md).
- **Materials** are Slang types conforming to `IMaterial` (`shaders/veach/material.slang`). Every function has
  a default (glTF metallic-roughness), and a material overrides only what it changes:

  ```slang
  import veach.material;
  struct GlowMaterial : IMaterial {
      override float3 evalEmission(MaterialContext c) { return standardEmission(c) * stripes(c.surface.uv); }
  };
  ```

  Register it with `veach_add_material(<app> GlowMaterial shaders/glow_material.slang [EMISSIVE])`, then
  `veach_add_scene_shaders(<app> NAMESPACE <ns>)`. A glTF material selects it with `"extras": {"veach_material":
  "GlowMaterial"}`. Renderers call `evaluateSurface(kind, context)` and never read material records directly
  ([ADR 0035](../adr/0035-material-model.md)). A material whose channels share work overrides `evalSurface` (all
  channels at once). Procedural and triplanar materials read `SurfaceInput`'s object-space position, normal, tangent
  (as stored), pixel gradients (`object_dx`, `object_dy`), `object_to_world` and the draw's `material_origin`; a
  `MaterialAsset` gives a kind two 2D arrays (`array_textures`), a `custom` vec4 and anisotropic filtering
  (`max_anisotropy`), with runtime textures from `MeshStore::add_texture`. The engine's `TerrainMaterial` is one
  (`veach_add_terrain_material(<app>)`, [terrain materials](terrain-materials.md)). A material's alpha is tested in the
  visibility and shadow passes with the pixel's UV gradients (`uv_dx`, `uv_dy`; times the render scale in the
  visibility pass, the shadow texel's footprint in a cascade), so it must filter its coverage by them: a texture from
  its mip (cutouts are cooked with coverage-keeping mips: `TextureCookSettings::coverage_cutoff`, which glTF masked
  base colors get), a procedural pattern band-limited to what a pixel holds
  ([ADR 0133](../adr/0133-foliage-that-holds-still-and-reads-green.md); `NatureGrass` merges its blades). A thin,
  double-sided sheet lets light through with `evalTransmission` (`SurfaceSample::transmission`, a diffuse
  transmittance): the lights and the sky's diffuse light behind it reach the viewer. `SurfaceInput::side` says which
  side of the triangle faces the viewer (1 front, -1 back).
- **Lights:** `DirectionalLight` (lux), `PointLight` and `SpotLight` (candela), shining down −Z, and emissive
  surfaces (nits) ([ADR 0036](../adr/0036-lights-in-photometric-units.md)). `PointLight.radius`, `SpotLight.radius`
  (meters) and `DirectionalLight.angle` (angular diameter, radians) give a light a size: soft shadows in photo mode.
  In real time the two brightest directional lights cast shadow maps whose penumbrae follow `angle` (below); every
  other light is an unshadowed point. `Camera.ev100` sets exposure, or derives it from
  `aperture`, `shutter` and `iso` when 0; the display pass applies it and the AgX tonemapper
  ([ADR 0037](../adr/0037-exposure-and-agx.md)).
- **One feature, two renderers.** The app adds `render::SceneRenderer(SceneShaders{<ns>::path_tracer(),
  <ns>::realtime_visibility(), <ns>::realtime_shade_bins()}, <ns>::material_kinds, assets)`. It keeps the scene on the
  GPU (meshes with their meshlets and meshlet bounds, the GPU scene's instance records, material and light records) and
  draws each view with the renderer its camera asks for.
  Both share surface reconstruction and the BRDF (`veach/scene.slang`, `veach/brdf.slang`), so a material is the same
  surface in both. Sidedness means something: a double-sided material is a thin sheet whose triangle is the surface; a
  single-sided one bounds a solid whose vertex normals are the surface, so a triangle of it seen edge-on or from behind
  (a fold, a Transvoxel seam) shades like the surface around it
  ([VCH-108](../research/notes/vch-108-pinholes.md)).
- **The real-time renderer** ([spec](../specs/gpu-driven-renderer/spec.md), [ADR 0093](../adr/0093-gpu-driven-core.md))
  draws a camera without `PhotoMode`, GPU-driven:
  1. **The GPU scene** (`gpu_scene.cpp`): every drawn mesh's `InstanceRecord` in one persistent buffer, in render
     space, with last frame's transform; only changed records are uploaded (a still scene uploads nothing).
  2. **Culling, phase 1** (`gpu_cull.slang`): instances, then meshlets in tasks of 64 (one-meshlet instances inline):
     the frustum, the normal cone (single-sided materials, uniform scale), last frame's HiZ pyramid. Survivors go to
     eight compacted draw lists (opaque and alpha-tested, by meshlet size); the occluded go to recheck lists.
  3. `visibility`: the lists drawn indirectly, opaque then alpha-tested, into the `rg32_uint` visibility buffer
     (`{instance, meshlet << 7 | triangle}`), reverse-Z depth and `rg16_float` motion (previous minus current UV).
     Instance batches pick each instance's LOD by distance times the render scale (LODs by rendered pixels, ADR 0133);
     a record flagged `instance_camera_only` or `instance_shadow_only` is drawn by one kind of view only (a batch's
     shadow LOD, `InstanceBatch::shadow_lod_m`).
  4. `hiz 0..n` (`hiz.slang`): the pyramid of that depth, a pass per mip (`RenderGraph::mips`).
  5. **Culling, phase 2**: the rechecked instances and meshlets against the new pyramid; `visibility (late)` draws what
     became visible, so a camera that jumps never shows a hole.
  6. `classify` (`classify.slang`): each 8x8 tile into the bins it shows (the sky, then one per material kind), and
     the sky's motion; `shade`: one indirect dispatch per bin, each its own entry point
     (`realtime_shade_bins.slang`, generated by `veach_shade_bins()`), lighting with every punctual light (the
     suns through their shadow maps), the sky's ambient light (below) and emission, the sky behind geometry and aerial
     perspective in front; before it, `ao: ...` (ambient occlusion, below) and `sky map: ...`, `sky occlusion: ...`
     (the large-scale sky occlusion, below);
  7. `taa`, `taa sharpen` ([spec](../specs/temporal-aa/spec.md), [ADR 0097](../adr/0097-temporal-aa-as-built.md)):
     temporal anti-aliasing on the pre-exposed radiance. The projection is jittered by `RenderView::jitter` (Halton,
     by frame) for culling, the visibility pass and shading only; `RenderView`'s matrices stay unjittered, and motion
     vectors leave the jitter out. Each pixel blends with its history, reprojected, clipped to its neighborhood, and
     dropped where another surface (by `InstanceRecord::id` and depth) was there, unless this one is in front of it or
     neither moved (thin foliage the jitter samples in turn keeps its history, ADR 0129); the displayed image is sharpened a
     little where it moves. A camera turns it off with `AntiAliasing { temporal = false }`, every camera with
     `VEACH_DISABLE_TAA=1`. A feature that reconstructs positions from `depth` uses
     `render::jittered_view_projection(view.view_projection, view.jitter, width, height)`.
     **Render scale** ([spec](../specs/render-scale/spec.md), [ADR 0130](../adr/0130-render-scale-and-dynamic-resolution.md)):
     a camera's `RenderScale { mode, scale, min_scale, max_scale, target_ms, max_pixels_per_point }` shades
     everything before the resolve at `RenderView::render_width` x `render_height` (the jitter is in those pixels) and
     the resolve upsamples to the output with its history; the passes after it and the overlays run at the output's
     size. `dynamic` holds `target_ms` of GPU time between the bounds (only while presenting to a window); a high-DPI
     window is capped at 1.5 rendered pixels per point (75% at 2x); without TAA the scale is 1. The blackboard's
     `visibility`, `depth` and `motion` are at the internal size. `VEACH_RENDER_SCALE=0.75` forces a fixed scale on
     every camera (comparisons); MCP `gpu_timings` reports `render_scale`.
     The clouds (`clouds: march`, `clouds: resolve`, `clouds: composite`) run inside the transparent stage, before
     this resolve, so its history holds them ([ADR 0132](../adr/0132-clouds-and-transparents-before-temporal-aa.md)).
  8. `space backdrop` (when there is one, on the share of the sky the clouds left clear); `clouds: aurora share` (when
     an aurora is drawn: its light leaves metering); `bloom: down 0..n`, `bloom: up n..0` ([spec](../specs/bloom/spec.md),
     [ADR 0099](../adr/0099-bloom.md)): the glare of a lens, threshold-free and energy-conserving, a 13-tap downsample
     chain from half resolution (Karis's average into level 0) and a tent upsample, its levels weighted by their size
     on the screen (`render::bloom_chain`), half the glow per octave farther out ([ADR 0107](../adr/0107-limited-dark-adaptation-and-tight-glare.md)),
     each pixel's part limited to 8 stops over white; metering (without the bloom); `display`: the bloom blended in
     (`lerp(image, bloom, intensity)`), the rods' look on dim pixels (`DarkAdaptation::mesopic`), then AgX. A camera's
     `Bloom { intensity, radius, falloff, source_max_stops }` tunes it (0.04, 0.12 of the image height, 1 and 8 by
     default; `intensity = 0` turns it off), every camera with `VEACH_DISABLE_BLOOM=1`. Auto-exposure adapts as an
     eye does unless the camera's `DarkAdaptation { mode = "full" }` says otherwise
     ([spec](../specs/dark-adaptation/spec.md)); `VEACH_EXPOSURE_REPORT=1` logs each frame's adapted, target and metered
     EV100 (category `exposure`).

  `FrameContext::blackboard` hands `visibility`, `depth`, `motion`, `hdr_color` (the resolved image) and
  `ambient_occlusion` to features recorded after it. What culling did (`render::CullStats`: instances visible and
  rechecked, meshlets culled, occluded and drawn per phase) is read back each frame (`SceneRenderer::cull_stats`, MCP `gpu_timings`' `culling`). Lighting has no indirect light
  from surfaces and no local reflections, and uses no ray tracing: `VEACH_DISABLE_RAY_TRACING=1` renders the same
  image. Example: `scripts/flight_helmet_realtime.luau`.
- **Sun shadows** ([spec](../specs/sun-shadows/spec.md), [ADR 0095](../adr/0095-sun-shadows.md),
  [ADR 0100](../adr/0100-sun-shadow-culling.md)): the brightest
  directional lights (at most two) cast cascaded shadow maps, before shading (`shadows.cpp`). A camera's `SunShadows`
  sets how many suns cast (`suns`, 0 turns them off), where the last cascade ends (`distance`, meters, default 1000),
  how many cascades (`cascades`, 1 to 4, each a quarter of the next) and their size (`resolution`, default 2048).
  Each cascade is the bounding sphere of its slice of the frustum, snapped to its texels in the render frame,
  on a grid anchored at the render origin rounded to 256 m (no shimmer as the camera moves, render space changes cell
  or the sun turns with a planet, [ADR 0129](../adr/0129-stable-foliage-shadow-grid-and-taa-history.md)), culled by `gpu_cull.slang` with `cull_shadow_view` (no
  normal cones; casters must be big enough and their shadow must reach the camera's slice) into its own draw lists,
  and drawn depth-only into a layer of one `depth32_float` 2D array (`shadow_vs_opaque`, `shadow_vs`,
  `shadow_fs_masked` in `realtime_visibility.slang`; instances under 2.5 texels cast nothing into a cascade, and cascades with texels of 10 cm or more draw their casters without the wind's sway, ADR 0133). Culling also drops casters that shadow none of this frame's
  pixels (receiver pyramids marked from the camera's depth) and casters hidden from the light behind others (two
  phases, as the camera's HiZ), both in `shadow_pyramids.slang`; the last two of three or four cascades are kept from
  frame to frame while nothing over them changes, and when something does, their next map is drawn a strip a frame
  into a second layer of the array and swapped in when whole ([ADR 0147](../adr/0147-far-shadow-cascades-drawn-a-strip-a-frame.md));
  a lookup reads the layer its cascade names (`shadow_map_layer`). `VEACH_SHADOW_NO_RECEIVERS=1`,
  `VEACH_SHADOW_NO_OCCLUSION=1` and `VEACH_SHADOW_NO_CACHE=1` turn each off, to compare; `VEACH_SHADOW_LOG=1` logs
  what stales a kept cascade and each whole redraw. Shading calls `light_shadow` (`veach/shadows.slang`) once per light: the cascade by
  view depth, a blocker search, then comparison-sampler PCF as wide as the light's angular radius makes the
  penumbra; the last tenth of each cascade blends into the next and the last fifth of the distance fades out.
  Beyond `distance` only a surface's own facing darkens it. `CullStats::shadow_meshlets_drawn` reports each
  cascade's meshlets.
- **Ambient light and occlusion** ([ADR 0096](../adr/0096-ambient-light-and-occlusion.md),
  [spec](../specs/ambient-light/spec.md)): the shading reaches the sky's light on a surface through one call,
  `ambient_light(sky, camera, AmbientSurface)` (`veach/ambient.slang`): diffuse on the normal and specular along the
  GGX lobe's dominant direction (split-sum, Karis's fit), from the medium's **ambient table**, L2 SH of the sky around
  a point by its altitude and each sun's angle there (`sky_ambient_lut`, built with the medium's other tables and
  when a planet's ground albedo changes), so walls see the lit ground and a night side gets the night's light
  wherever the camera is. **GTAO** (`ambient_occlusion.slang`, `ambient_occlusion.cpp`) darkens it, never direct
  light: from the visibility depth alone, traced at half resolution (2 slices of 3 steps each way, a fixed 4 x 4
  pattern), blurred twice across no depth edge, upsampled by depth; no temporal history, so a still camera's image
  never changes. A camera's `AmbientOcclusion { enabled, radius, intensity }` tunes it (on by default, 1.5 m);
  `VEACH_SHOW_AO=1` draws the occlusion in grey instead of the lit image.
- **Large-scale sky occlusion** ([ADR 0101](../adr/0101-large-scale-sky-occlusion.md),
  [spec](../specs/sky-occlusion/spec.md)): `sky_occlusion.cpp` draws the scene from above around the camera (the
  highest surface, the lowest, the highest face turned down; 1024² over 500 m, through the GPU-driven culling), again
  only when its center crosses a 62.5 m cell or every 60 frames; `sky_occlusion.slang` traces it per 8 x 8 pixel cell
  in 8 azimuths out to about 160 m, never stepping over a wall
  ([ADR 0109](../adr/0109-sky-occlusion-amendments-from-vch-166.md)), asks the sun shadow maps (or, where they do not
  reach, the height map) whether what each azimuth sees is sunlit (a slab's underside never is), and stores the share
  of the ambient table's diffuse and specular light that the scene leaves (`sky_ambient_occluded`).
  `ambient_light` scales the sky's light by it (`AmbientSurface::sky`, `sky_occlusion_at`); within its reach it
  replaces the camera's `SkyVisibility`. `AmbientOcclusion::sky_distance` (200 m; 0 off) tunes it;
  `VEACH_DISABLE_SKY_OCCLUSION=1` turns it off and `VEACH_SHOW_SKY_OCCLUSION=1` draws the ambient light alone on white
  surfaces. A height map cannot show air under an overhang that overlaps a solid below it, or several floors.
- **Moonlight and planetshine** ([ADR 0102](../adr/0102-reflected-light.md), [spec](../specs/reflected-light/spec.md)):
  a module lists the bodies that reflect a sun's light (`ResolvedSky::reflectors`, `render::ReflectedBody`: center,
  radius, albedo, the sunlight on it); after extraction `resolve_reflected_light` keeps the sky's planet and the
  brightest other at the camera and adds a directional `RenderLight` for each (`reflected`). The shading evaluates
  them per lit point (`veach/sky_lights.slang`): a Lambertian sphere, (2/3) a E (R/d)² Φ(α) by the phase seen from
  there, none on the body itself, the sky's planet only above its air (the ambient table fades out there). Moonlight
  joins a planet's night sky as a sun without a disk. A planet's sun (`RenderLight::sky_sun`) is lit per point too:
  through the air, past the limb, under the eclipses there; its `radiance` stays what reaches the camera, for photo
  mode and the shadow maps. Reflected light casts no shadow map.
- **Photo mode** ([ADR 0041](../adr/0041-photo-mode.md), [spec](../specs/photo-mode/spec.md)) path traces a camera that
  has `PhotoMode { samples_per_frame, max_bounces }`: the reference path tracer (`shaders/path_tracer.slang`), with
  BLASes and a TLAS built only for it. It accumulates while nothing changes and restarts on any change; no denoiser.
  It fails the run on accumulation that reads back wrong (`render.history_lost`) and on NaN or infinite samples
  (`render.nonfinite_samples`). On a device without hardware ray tracing it logs `rhi.backend_unavailable` and the
  camera renders in real time. MCP `photo_mode { samples }` renders a reference image of the current state.
  Example: `scripts/cornell_box.luau`.
- **The sky** ([ADR 0038](../adr/0038-physical-sky.md)): a `Sky` component on any entity, physical by default. Its
  lookup tables (transmittance, multiple scattering, sky view, the ambient table) and aerial-perspective volume are built by the
  scene renderer's passes and read by both renderers: the real-time background, ambient light and haze, and photo
  mode's escaped rays. Without a `Sky` entity the sky follows the scene's brightest directional light; with one, it
  drives the sun from `time_of_day`. Closed test scenes set `Sky { mode = "none" }` (a warning says so when the scene
  has lights). Example: `scripts/bistro_sunset.luau`.
- **A planet's atmosphere** ([spec](../specs/planet-atmosphere/spec.md), [ADR 0092](../adr/0092-aerial-perspective-follows-the-air.md)):
  a module fills `ResolvedSky::planet` (`render::PlanetSky`: the medium, the center, up to four suns and four
  occluder spheres that eclipse them per sample). Aerial perspective is a 3D volume (one cell per 16 × 16 pixels, 32
  slices) whose slices span each ray's own path through the air, so it serves orbit and the ground alike; a shading
  path applies it with `aerial_perspective(sky, direction, uv, distance)` (near the horizon, from inside, it reads the
  four cells around the pixel itself: by span fraction where their rays end as the pixel's does, by distance across
  the horizon, [ADR 0111](../adr/0111-aerial-cells-read-by-how-their-rays-end.md)) and occludes the sky's ambient light with
  `sky_visibility_at(sky, distance_km)`. A camera's `SkyVisibility { visibility, reach }` keeps haze and sky light
  out of caves and interiors; `physics::sky_visibility` measures it from static colliders. The tables that hold
  luminance are float32 (twilight is millions of times fainter than day, under half floats' range), and every march
  lights each step for its part outside the planet's shadow ([ADR 0094](../adr/0094-twilight-precision.md)); a new
  march over the air should do the same (`planet_shadows`, `planet_in_scatter`).
- **The space backdrop** ([ADR 0091](../adr/0091-space-backdrop.md), [spec](../specs/space-backdrop/spec.md)): stars,
  the galactic band and nebulae beyond every body, behind the sky and through its air. Data in
  `ResolvedSky::backdrop` (`render::Backdrop`, from a module's extractor or the `SpaceBackdrop` component's `seed`;
  `generate_backdrop(seed, GalaxyView)` makes one). The band and nebulae are baked once into a 4096 x 2048 lat-long
  in galactic coordinates (`space backdrop bake`, when they change); the stars are drawn per pixel by the
  `space backdrop` pass after shading and temporal AA, along unjittered rays, so stars are never filtered in time
  (0.3 ms at 1440p on the M5 Max). It has its own exposure
  (`SpaceBackdrop.exposure_compensation`, `exposure_follow`), whose boost the sky in front hides where it outshines
  the backdrop in the world and in the image
  ([rule](../specs/space-backdrop/spec.md#the-sky-in-front-hides-the-boost): starless by day, whole in space), and
  is left out of auto-exposure's metering: the radiance target's alpha is the share of a pixel that is metered, so
  a pass that writes the HDR target before metering writes alpha 1. Example: `scripts/space_backdrop.luau` (deep
  space, no meshes: a scene with a backdrop draws).
- **Meshes made at run time** ([spec](../specs/runtime-meshes/spec.md), [ADR 0072](../adr/0072-runtime-meshes.md)):
  terrain chunks and other generated geometry go through the `render::MeshStore` service, not the cook step.
  `add(MeshData{vertices, indices, triangle_slots, materials})` validates the data (`render.mesh_invalid`), builds
  meshlets with the cooker's `build_meshlets` and returns an id; `add_material(MaterialAsset)` makes a material the
  same way. An entity with `RuntimeMeshInstance { mesh }` and a `Transform` draws it in both renderers. `update(id,
  data)` re-uploads it once, the next frame it is drawn, and retires the old buffers; `remove(id)` frees its GPU
  memory. The store owns the mesh, not the component. Ids are `AssetId`s that never collide with assets
  (`render::is_runtime_id`). Example: the lab's `RuntimeMeshDemo` (`apps/lab/src/runtime_mesh_demo.cpp`) and
  `scripts/runtime_mesh_realtime.luau`.
- **Looking around:** the lab runs `scripts/dev/fly_camera.luau` after every scene (`"dev_scripts"` in its
  `veach.project.json`), so any windowed run flies its active camera with W/A/S/D, Q/E, the arrows and shift:
  `veach-lab --rhi metal --window --script scripts/bistro.luau`. It writes the camera only while a key is held, so
  goldens and replays keep the scene's view.

## Screenshots and golden images

```sh
veach-lab --rhi metal --headless --frames 3 --script scripts/flight_helmet_realtime.luau --screenshot out.png
build/debug/tools/veach-cli/veach imgdiff tests/golden/flight_helmet_realtime.png out.png --max-mean 0.01 --diff diff.png
```

- `--screenshot` captures the last frame's scene color (needs `--frames N` and a GPU RHI). `VEACH_SCREENSHOT_FRAMES=n`
  also captures the n - 1 frames before it, as `PATH-1` .. `PATH-(n-1)` counted back from the last: consecutive frames
  of one run, to measure flicker with `veach imgdiff` ([foliage findings](../research/spikes/foliage/README.md));
  `VEACH_SCREENSHOT_STEP=k` keeps only every k-th of them (a sequence over a long run, such as a landing).
- `veach imgdiff` compares with NVIDIA FLIP. On failure it writes a magma error map with `--diff`. Mean FLIP 0
  means identical; up to about 0.01 is invisible.
- Golden tests are CTest tests named `golden: ...` (Metal on macOS, DX12/WARP on Windows CI). They **skip**, never
  pass, on GPUs without Metal 3, and photo-mode ones also on GPUs without ray tracing. Set `VEACH_REQUIRE_GPU=1` on
  machines that must run them (the pre-push gate does).
- On Metal the golden image is rendered with `MTL_SHADER_VALIDATION=0`, and a second run with it on (the debug
  default) must exit 0: under shader validation, ray queries that read instance data after a hit or trace twice
  return shadows that vary from run to run. Take screenshots you compare the same way.
- Goldens render **without temporal AA** (`golden_test.cmake` sets `VEACH_DISABLE_TAA=1`): each tests one frame's
  shading. A temporal golden (`veach_golden_test(... TAA FRAMES n)`) renders n frames of the fixed jitter sequence and
  is byte-identical from run to run; screenshots you compare with a golden need the same setting. Goldens render
  **with bloom** (it has no history, so it is deterministic).
- **Regenerating goldens is a deliberate act:** `cmake --build --preset debug --target update-goldens` writes
  `tests/golden/*.png` (stored in Git LFS). Look at the images before committing, and say why they changed in
  the commit message.

## Adding a golden test

Add a lab script that sets up the scene, then `veach_golden_test(...)` calls in `tests/CMakeLists.txt`, one per
backend (`FRAMES n` for photo mode, `NO_RAY_TRACING` to render with ray tracing disabled, `TAA` for a temporal
golden), plus an entry in the
`update-goldens` list. Generate the golden on
Metal, inspect it, and commit it.
