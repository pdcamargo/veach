# Architecture Decision Records

An ADR records one decision: the context, what we chose, what it costs, and what we rejected.

- **When:** write one for anything that changes how the engine is structured, a dependency, a convention, or a process rule. Code-local choices (naming inside a module, a helper's shape) don't need one.
- **How:** run `/adr <title>`, or copy [0000-template.md](0000-template.md) to the next free number (`NNNN-kebab-title.md`) and add it to the table below.
- **Immutable once Accepted:** to change a decision, write a new ADR and mark the old one `Superseded by NNNN`. Don't edit the old decision.
- **Product changes:** an ADR that contradicts [VISION.md](../VISION.md) or a non-negotiable in [ARCHITECTURE.md](../ARCHITECTURE.md) needs sign-off from the product owner first.
- **Series:** the series restarted at [0001](0001-reset.md) when the raytracing-first era ended. The old ADRs live in the `pathtracer-era` git tag (`git show pathtracer-era:docs/adr/<file>`); their numbers mean nothing in this series.
- **Same commit:** an ADR lands together with the code that implements it, or before it.

| #    | Title | Status |
|------|-------|--------|
| 0001 | [Reset: from a raytracing-first engine to the foundation of a space-game toolbox](0001-reset.md) | Accepted |
| 0002 | [Language and build system](0002-language-and-build-system.md) | Accepted |
| 0003 | [Platforms and hardware target: bindless GPUs, ray tracing optional](0003-platforms-and-hardware-target.md) | Accepted |
| 0004 | [Keep our own thin RHI; do not adopt SDL_GPU or a third-party renderer](0004-own-rhi-not-sdl-gpu.md) | Accepted |
| 0005 | [ECS: Flecs v4](0005-ecs-flecs-v4.md) | Accepted |
| 0006 | [Flecs barrel, not a wrapper](0006-flecs-barrel-not-wrapper.md) | Accepted |
| 0007 | [Scripting with Luau](0007-scripting-luau.md) | Accepted |
| 0008 | [Shaders in Slang](0008-shaders-slang.md) | Accepted |
| 0009 | [Shader compilation](0009-shader-compilation.md) | Accepted |
| 0010 | [Asset formats and identity](0010-asset-formats-and-identity.md) | Accepted |
| 0011 | [glTF import and cooked runtime formats](0011-gltf-import-and-cooking.md) | Accepted |
| 0012 | [Platform layer on SDL3](0012-platform-sdl3.md) | Accepted |
| 0013 | [Conventions and math](0013-conventions-and-math.md) | Accepted |
| 0014 | [Profiling with Tracy](0014-profiling-tracy.md) | Accepted |
| 0015 | [Code quality tooling](0015-code-quality-tooling.md) | Accepted |
| 0016 | [Leak checking with macOS `leaks`](0016-leak-checking-with-macos-leaks.md) | Accepted |
| 0017 | [Dependency set](0017-dependency-set.md) | Accepted |
| 0018 | [Engine lifecycle and phases](0018-engine-lifecycle-and-phases.md) | Accepted |
| 0019 | [Veach modules and services](0019-veach-modules-and-services.md) | Accepted |
| 0020 | [Renderer data and the extraction boundary](0020-renderer-data-and-extraction.md) | Accepted |
| 0021 | [Git LFS for binaries](0021-git-lfs-for-binaries.md) | Accepted |
| 0022 | [Process: SDD, ADRs, backlog](0022-process-sdd-adrs-backlog.md) | Accepted |
| 0023 | [License: MIT](0023-license-mit.md) | Accepted |
| 0024 | [Repository layout](0024-repository-layout.md) | Accepted |
| 0025 | [Structured logging and errors](0025-structured-logging-and-errors.md) | Accepted |
| 0026 | [Reflection everywhere](0026-reflection-everywhere.md) | Accepted |
| 0027 | [Resource binding model: bindless handles, null descriptors, validated in debug](0027-resource-binding-model.md) | Accepted |
| 0028 | [Metal residency through one residency set; passes name only what the GPU writes](0028-metal-residency-set.md) | Accepted |
| 0029 | [Render graph synchronization and barrier model](0029-render-graph-sync-and-barriers.md) | Accepted |
| 0030 | [Frame and synchronization model](0030-frame-and-sync-model.md) | Accepted |
| 0031 | [Image comparison with FLIP, and one shared set of golden images](0031-image-comparison-and-goldens.md) | Accepted |
| 0032 | [Windows is verified only through GitHub-hosted CI](0032-windows-verified-in-hosted-ci.md) | Accepted |
| 0033 | [DX12 is verified on WARP in hosted CI, on a pinned Agility SDK](0033-dx12-on-warp-in-ci.md) | Accepted |
| 0034 | [No self-hosted GPU runner; real-GPU tests run in the pre-push gate](0034-pre-push-gate-no-gpu-runner.md) | Accepted; test sets superseded by 0137 |
| 0035 | [Material model: Slang interfaces with overridable defaults](0035-material-model.md) | Accepted |
| 0036 | [Lights are components in photometric units](0036-lights-in-photometric-units.md) | Accepted |
| 0037 | [Physical camera exposure and the AgX tonemapper](0037-exposure-and-agx.md) | Accepted |
| 0038 | [The physical sky: Hillaire LUTs shared by both renderers, one Sky component](0038-physical-sky.md) | Accepted |
| 0039 | [The real-time renderer is a PBR rasterizer: no real-time GI or path tracing](0039-realtime-renderer-is-raster-pbr.md) | Accepted |
| 0040 | [The interim real-time path: the visibility buffer with one basic shading pass](0040-interim-realtime-path-visibility-buffer.md) | Superseded by 0060 |
| 0041 | [Photo mode: the reference path tracer, accumulated while the camera is still](0041-photo-mode.md) | Accepted |
| 0042 | [The space toolbox is a layer above the engine, in `space/`](0042-space-toolbox-layering.md) | Accepted |
| 0043 | [Determinism tiers, strict floating point and veach::dmath](0043-determinism-tiers-and-strict-floating-point.md) | Accepted |
| 0044 | [Counter-based hash randomness for generation and simulation](0044-counter-based-hash-randomness.md) | Accepted |
| 0045 | [Large-world positions: doubles in a reference-frame tree, float32 only on the GPU, no floating origin](0045-large-world-positions-and-reference-frames.md) | Accepted |
| 0046 | [64-bit values and positions across Luau, JSON and MCP](0046-64-bit-values-across-luau-json-mcp.md) | Accepted |
| 0047 | [The universe clock: int64 ticks, exact orbital phase, time-warp policy](0047-universe-clock.md) | Accepted |
| 0048 | [Bodies on rails: a barycenter tree of registered motion models; suns and eclipses as queries](0048-bodies-on-rails.md) | Accepted |
| 0049 | [The scale model: body, orbit and atmosphere scale factors; what never scales; derived quantities](0049-scale-model.md) | Accepted |
| 0050 | [Universe addresses and hashed seeds](0050-universe-addresses-and-seeds.md) | Accepted |
| 0051 | [Generation is a staged pipeline of typed physical records, registered by stable id, that never reads scale](0051-staged-generation-pipeline.md) | Accepted |
| 0052 | [Procgen runtime: code-first stages and JSON field graphs, CPU-authoritative, GPU visual-only, a Luau procgen sandbox](0052-procgen-runtime.md) | Accepted |
| 0053 | [Terrain is a signed density field in chunked body-local octrees, meshed on the CPU](0053-terrain-density-field.md) | Accepted |
| 0054 | [Terrain edits: brush operations on the wire, absolute override samples at rest; water as levels](0054-terrain-edits-and-water.md) | Accepted |
| 0055 | [Universe identity and generator versioning: genesis, epochs, stability classes, body pinning, save layout](0055-universe-identity-and-versioning.md) | Accepted |
| 0056 | [Multiplayer: server-authoritative replication, one world per process with an authority role](0056-server-authoritative-multiplayer.md) | Accepted |
| 0057 | [Simulation LOD: four tiers per observer, baseline plus deltas plus clock functions, verified catch-up](0057-simulation-lod.md) | Accepted |
| 0058 | [Physics: Jolt in double precision, one scene per frame, per-body gravity, deterministic collider installs](0058-physics-jolt.md) | Accepted |
| 0059 | [Gravity, flight and travel: sphere-of-influence gravity, flight-model plug-ins, the travel governor](0059-gravity-flight-travel.md) | Accepted |
| 0060 | [The real-time renderer: a GPU-driven visibility buffer with clustered lights and forward transparency](0060-gpu-driven-visibility-buffer.md) | Accepted |
| 0061 | [Temporal accumulation at native resolution; no upscaling](0061-temporal-accumulation-no-upscaling.md) | Accepted; native resolution superseded by 0130 |
| 0062 | [Shadows, ambient light and reflections without ray tracing](0062-shadows-ambient-reflections.md) | Accepted |
| 0063 | [Astronomical rendering: per-body atmospheres, N suns, distant bodies, starfield, depth and exposure](0063-astronomical-rendering.md) | Accepted |
| 0064 | [Quality presets never change simulation outcomes](0064-quality-presets.md) | Accepted |
| 0065 | [Engine areas for the toolbox: frames, physics, procgen, voxel; what stays in space/](0065-engine-areas-for-the-toolbox.md) | Accepted |
| 0066 | [The owner's product decisions after the research phase](0066-owner-decisions-research-phase.md) | Accepted |
| 0067 | [veach::dmath on LLVM libc's header-only math, one no-FMA path](0067-dmath-on-llvm-libc.md) | Accepted |
| 0068 | [Amendments from SP-05: orbit scale at least body scale, radius in the system stage, habitability bias](0068-amendments-from-sp-05.md) | Accepted |
| 0069 | [Amendments from SP-04: the phase formula, the Kepler starter, binary pairs, pausing the clock](0069-amendments-from-sp-04.md) | Accepted |
| 0070 | [Rules for Luau generators, from SP-07](0070-generator-sandbox-rules.md) | Accepted |
| 0071 | [Field-graph precision rules, from SP-06](0071-field-graph-precision-rules.md) | Accepted |
| 0072 | [Runtime meshes live in a renderer-owned MeshStore of immutable snapshots](0072-runtime-meshes.md) | Accepted |
| 0073 | [The job system: enkiTS behind veach::JobSystem, fixed chunks, results in index order](0073-job-system-enkits.md) | Accepted |
| 0074 | [Amendments from SP-08: LOD-independent samples, remeshing on neighbor change, lattice positions](0074-amendments-from-sp-08.md) | Accepted |
| 0075 | [Amendments from SP-11: Jolt's build flags, AVX2 on x64, Jolt optimized in Debug](0075-amendments-from-sp-11.md) | Accepted |
| 0076 | [Amendments from SP-10: the march's cost, eclipses per sample, a body-sized aerial-perspective volume](0076-amendments-from-sp-10.md) | Accepted |
| 0077 | [Amendments from SP-12: brush reach, owned override samples, K = 2, waking bodies on collider swaps](0077-amendments-from-sp-12.md) | Accepted |
| 0078 | [Sidedness decides the shading surface: vertex normals for solids, the triangle for thin sheets](0078-sidedness-decides-the-shading-surface.md) | Accepted |
| 0079 | [Amendments from SP-09: companded samples, measured streaming rates, a visual-only speed floor](0079-amendments-from-sp-09.md) | Accepted |
| 0080 | [Amendments from SP-13: fictitious forces in rotating free flight, velocity-tracking scenes, handoff bands](0080-amendments-from-sp-13.md) | Accepted |
| 0081 | [Creator control over atmosphere scaling and sunsets; s_a = √s_p stays the default](0081-creator-control-over-atmosphere-scaling.md) | Accepted |
| 0082 | [Amendments from SP-14: metering rules, fp16 clamps, occluded aerial perspective, layered far bodies](0082-amendments-from-sp-14.md) | Accepted |
| 0083 | [Terrain colliders carry their neighbors' border triangles as adjacency](0083-terrain-colliders-with-an-adjacency-ring.md) | Accepted |
| 0084 | [Amendments from building engine/procgen: per-sample positions, no level-based band limits, two domains](0084-amendments-from-building-procgen.md) | Accepted |
| 0085 | [Amendments from VCH-111: the render origin on a 64 m grid, frame up, FrameTransform's frame, pose sources](0085-amendments-from-vch-111.md) | Accepted |
| 0086 | [Amendments from building engine/voxel: provable box bounds, whole-selection swaps, a thin binding in runtime](0086-amendments-from-building-voxel.md) | Accepted |
| 0087 | [Amendments from building engine/physics: the gravity hook's contract, rings for rigid bodies, four threads per step, Jolt optimized in MSVC Debug](0087-amendments-from-vch-113.md) | Accepted |
| 0088 | [The realization layer and the first slice: an atmosphere stage after B1, a cruise drive that hands over at a brakeable speed, two collider fixes, the slice as its own app](0088-the-realization-layer-and-the-first-slice.md) | Accepted |
| 0089 | [Indirect work without count buffers, and readback at a fixed latency of frames in flight](0089-indirect-work-and-fixed-latency-readback.md) | Accepted |
| 0090 | [Texture kinds as types with layer-addressed faces, uploads through a frame-recycled ring, raster state as presets](0090-rhi-texture-kinds-updates-and-raster-state.md) | Accepted |
| 0091 | [The space backdrop: a baked band and nebulae, stars per pixel, its own exposure](0091-space-backdrop.md) | Accepted |
| 0092 | [Aerial perspective follows each ray through the air; caves are found by the camera's sky visibility](0092-aerial-perspective-follows-the-air.md) | Accepted |
| 0093 | [The GPU-driven core: a persistent GPU scene, two-phase meshlet culling, binned shading](0093-gpu-driven-core.md) | Accepted |
| 0094 | [Atmosphere luminance tables in float32; a march step is lit for its part outside the planet's shadow](0094-twilight-precision.md) | Accepted |
| 0095 | [Sun shadows: cascades culled and drawn by the GPU-driven path, chosen by view depth, filtered by the sun's size](0095-sun-shadows.md) | Accepted |
| 0096 | [The sky's ambient light per shaded point from an SH table per medium; GTAO at half resolution without history](0096-ambient-light-and-occlusion.md) | Accepted |
| 0097 | [Temporal AA as built: unjittered views, surface ids for disocclusion, the backdrop after the resolve](0097-temporal-aa-as-built.md) | Accepted |
| 0098 | [Terrain materials: six slot weights per vertex from the generator's rules, layers blended per pixel in body space, palettes opt-in](0098-terrain-materials.md) | Accepted |
| 0099 | [Bloom: threshold-free and screen-relative, between the backdrop and the display; 2 stops of highlight pull](0099-bloom.md) | Accepted |
| 0100 | [Sun shadow culling: scene residency in one graph group, casters culled by this frame's receivers and by the light's occlusion, far cascades kept while the scene is still](0100-sun-shadow-culling.md) | Accepted |
| 0101 | [Large-scale sky occlusion from a height map of the scene drawn from above, traced per 8 x 8 pixel cell](0101-large-scale-sky-occlusion.md) | Accepted |
| 0102 | [Light reflected by bodies as per-receiver sphere lights from data; a planet's suns lit per receiver](0102-reflected-light.md) | Accepted |
| 0103 | [Biomes and terrain features are creator data lowered to one canonical field graph per body](0103-biomes-and-terrain-features.md) | Accepted |
| 0104 | [Far terrain evaluates its layer rules per pixel from a baked field map; LOD changes cross-fade with a dither](0104-far-terrain-weights-and-lod-cross-fades.md) | Accepted |
| 0105 | [The design target is the owner's M5 Max, 90-120 fps](0105-design-target-m5-max-120-fps.md) | Accepted |
| 0106 | [Water and weather: tides in meters, no flooding yet, weather is data](0106-water-and-weather-owner-decisions.md) | Accepted |
| 0107 | [Auto-exposure adapts to darkness as an eye does, by default; bloom's glare stays close to its source](0107-limited-dark-adaptation-and-tight-glare.md) | Accepted |
| 0108 | [Landforms are heightfields on the body's sphere; boxes are proven from local ranges; caves come in systems](0108-landforms-on-the-sphere-and-local-box-ranges.md) | Accepted |
| 0109 | [Amendments from VCH-166: the sky occlusion's walk never steps over a wall, and what it sees is lit only where the sun reaches it](0109-sky-occlusion-amendments-from-vch-166.md) | Accepted |
| 0110 | [Canonical water: integer wave phases on the cube-sphere chart, the GPU drawing the same band; a transparent stage and the camera medium](0110-canonical-water-foundations.md) | Accepted |
| 0111 | [Aerial perspective reads each cell by how its ray ends: the span fraction alike, the distance across the horizon](0111-aerial-cells-read-by-how-their-rays-end.md) | Accepted |
| 0112 | [The weather is a canonical clock function of the seed, the body and the tick](0112-canonical-weather.md) | Accepted |
| 0113 | [Every feature is a reusable component; apps compose, they don't implement](0113-features-are-reusable-components.md) | Accepted |
| 0114 | [Canyon systems from a drainage network, mountain chains from a valley network, chunks sample a program specialized to their box](0114-canyon-systems-mountain-chains-and-chunk-programs.md) | Accepted |
| 0115 | [Moons by how they form (S1 v2); seas by the share of the surface they cover, and altitude above sea level](0115-moons-by-formation-and-seas-by-cover.md) | Accepted |
| 0116 | [The visual ocean: optics from where the water is, the shore from the terrain near the camera, surf and swash on depth, detail by footprint](0116-visual-ocean.md) | Accepted |
| 0117 | [Procedural plants grow parametric skeletons; rocks are star-shaped solids; both are canonical models cached per key](0117-procedural-nature-parametric-skeletons.md) | Accepted |
| 0118 | [Terrain reads erosion simulated once at generation and cached; field programs read generated maps](0118-terrain-from-generated-erosion-maps.md) | Accepted |
| 0119 | [Particles are components simulated per emitter on the GPU, with a CPU path in the fixed step](0119-particles.md) | Accepted |
| 0120 | [Amendments to the visual ocean: Cox and Munk's Gaussian glint, ripples near the camera, whitecaps by coverage, a refracted path and caustics](0120-ocean-look-amendments.md) | Accepted |
| 0121 | [Volumetric clouds in a shell around the sky's planet, from the canonical weather; the aurora in the same march](0121-volumetric-clouds-and-aurora.md) | Accepted |
| 0122 | [Terrain shows its rock beds and broken rock; canyon country is inland, its side canyons carved by multiple-flow erosion](0122-rock-beds-broken-rock-and-inland-canyon-country.md) | Accepted |
| 0123 | [The clouds' look, round 2: weather wound by its systems, filtered far clouds, octave lighting, the aurora apart](0123-clouds-look-round-2.md) | Accepted |
| 0124 | [The scatter is data placed canonically per cell and drawn in tiers; entities only on demand](0124-scatter-as-data-in-tiers.md) | Accepted; grass cover cards superseded by 0140 |
| 0125 | [Rails warp in play: a TimeWarp component, real time for the player's bodies, coasting craft on their ellipse](0125-rails-warp-in-play.md) | Accepted |
| 0126 | [Frames never wait on streaming: job priorities, background builds, windowed runs take what is done](0126-frames-never-wait-on-streaming.md) | Accepted |
| 0127 | [A loading screen holds the simulation while the world around the viewers streams in](0127-loading-screen-holds-the-simulation.md) | Accepted |
| 0128 | [Scatter colliders follow the simulated bodies, canonically, in the fixed step](0128-scatter-colliders-follow-the-simulated-bodies.md) | Accepted |
| 0129 | [Stable foliage: the shadow texel grid anchored near the camera, TAA history kept for still and thin surfaces](0129-stable-foliage-shadow-grid-and-taa-history.md) | Accepted |
| 0130 | [Render scale with temporal upsampling, and dynamic resolution](0130-render-scale-and-dynamic-resolution.md) | Accepted |
| 0131 | [Storms drawn as they rain, forced weather over the canonical one, the clouds' limb and the air in their shade](0131-storms-as-they-rain-forced-weather-and-the-cloud-limb.md) | Accepted |
| 0132 | [The frame's order: clouds and transparents before temporal AA, so its history holds the whole image](0132-clouds-and-transparents-before-temporal-aa.md) | Accepted |
| 0133 | [Foliage that holds still and reads green: filtered alpha tests, band-limited grass, leaves lit through, stable inputs](0133-foliage-that-holds-still-and-reads-green.md) | Accepted; band-limited grass cards in meadows superseded by 0140 |
| 0134 | [A ship is a record of generated parts at sockets; stats come from the parts](0134-ships-are-records-of-generated-parts-at-sockets.md) | Accepted |
| 0135 | [Ship parts are lofted hard-surface sections meshed by one shared mesher](0135-ship-parts-are-lofted-hard-surface-sections.md) | Accepted |
| 0136 | [Ships with interiors are frames with their own physics scene; interiors are a build grid stored whole once edited](0136-capital-ships-are-frames-with-their-own-scene-and-a-build-grid.md) | Accepted |
| 0137 | [CPU tests run in hosted CI on every branch; the local gate runs only the GPU tests](0137-cpu-tests-in-hosted-ci-gpu-tests-in-the-local-gate.md) | Accepted |
| 0138 | [Ship parts after SP-ship-1: size class in the part, envelopes checked not clamped, parts.* errors, paint per material](0138-ship-parts-sp-ship-1-amendments.md) | Accepted |
| 0139 | [Render interpolation between fixed steps, and frames paced by the display](0139-render-interpolation-and-display-paced-frames.md) | Accepted |
| 0140 | [Grass is geometric blades on world tiles, built on the GPU from blade data in every pass](0140-grass-is-geometric-blades-on-world-tiles.md) | Accepted |
| 0141 | [Scatter items stand on the distance field, sink by their slope and follow the drawn ground; rocks collide as their mesh](0141-scatter-footing-and-rock-colliders.md) | Accepted |
| 0142 | [Canyon walls break into joint blocks in the canonical field; talus blocks are scattered](0142-canyon-walls-break-into-joint-blocks.md) | Accepted |
| 0143 | [Ship flight from nozzles: authority per axis, thruster pods, colliders from the parts' hulls](0143-ship-flight-from-nozzles-and-colliders-from-hulls.md) | Accepted |
| 0144 | [Articulated parts turn at socket joints, driven by a component, visual only](0144-articulated-parts-turn-at-socket-joints-visual-only.md) | Accepted |
| 0145 | [Weather on the ground and in the storm: a ground state the shading applies, splashes on what the camera sees, rain haze and lightning](0145-weather-on-the-ground-and-in-the-storm.md) | Accepted |
| 0146 | [Moons are reached by patched conics between bodies with terrain and a travel drive](0146-moons-are-reached-by-patched-conics-and-a-travel-drive.md) | Accepted |
| 0147 | [Far shadow cascades are redrawn a strip a frame into a second layer and swapped in when whole](0147-far-shadow-cascades-drawn-a-strip-a-frame.md) | Accepted |
| 0148 | [Steered flight: any attitude, the nose turning toward a reticle, coupled or drifting](0148-steered-flight-any-attitude-toward-a-reticle.md) | Accepted |
| 0149 | [Far trees are impostors baked from their own models, per species and variant](0149-far-trees-are-impostors-baked-from-their-models.md) | Accepted |
| 0150 | [Fog is a layer over the valley floors, marched into its own froxel slices beside the air](0150-fog-is-a-layer-over-the-valley-floors-in-its-own-froxel-slices.md) | Accepted |
| 0151 | [Lakes and rivers come from an eroded region's drainage; the coast is one line](0151-lakes-and-rivers-from-drainage.md) | Accepted |
| 0152 | [Caves follow the ground and come up to the air; sealed cavities are neither built nor drawn](0152-caves-follow-the-ground-and-sealed-cavities-are-not-drawn.md) | Accepted |
