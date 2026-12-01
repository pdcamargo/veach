# Specs

Capabilities are specified before they are built (spec-driven development). How to write one:
[writing specs](../guides/writing-specs.md). Create one with `/spec <name>`.

Workflow: spec (Draft → Approved) → ADR if the change is architectural → implement → tests named after the
acceptance criteria (`[area.ACn] ...`) → status Implemented.

| Spec | Area | Status |
|---|---|---|
| [Engine lifecycle](engine-lifecycle/spec.md) | runtime | Implemented |
| [ECS and phases](ecs-and-phases/spec.md) | ecs | Implemented |
| [Scripting: Luau API v0](scripting-luau-api-v0/spec.md) | script | Implemented |
| [Asset system core](asset-system-core/spec.md) | asset | Implemented |
| [Platform and windows](platform-and-windows/spec.md) | platform | Implemented |
| [First light: RHI v0, render graph v0, golden images](first-light/spec.md) | render | Implemented |
| [MCP server v0](mcp-server/spec.md) | runtime | Implemented |
| [DX12 backend](dx12-backend/spec.md) | rhi | Implemented (WARP in CI) |
| [Views and cameras](render-views/spec.md) | render | Implemented |
| [Transforms and hierarchy](transforms/spec.md) | ecs | Implemented |
| [Input actions in Luau](input/spec.md) | script | Implemented |
| [Hot reload](hot-reload/spec.md) | asset | Implemented |
| [First real scene](first-real-scene/spec.md) | render, asset | Implemented |
| [Record and replay](record-replay/spec.md) | runtime | Implemented |
| [Physical sky and atmosphere](physical-sky/spec.md) | render | Implemented |
| [Real-time renderer (interim visibility-buffer path)](realtime-renderer/spec.md) | render, asset | Implemented; its path replaced by the GPU-driven renderer |
| [GPU-driven real-time renderer: the core](gpu-driven-renderer/spec.md) | render, rhi | Implemented |
| [Photo mode: the reference path tracer](photo-mode/spec.md) | render | Implemented |
| [Runtime meshes](runtime-meshes/spec.md) | render | Implemented |
| [Job system](job-system/spec.md) | core | Implemented |
| [Procgen: stage runtime, field graphs, generator sandbox](procgen/spec.md) | procgen | Implemented |
| [Space backdrop](space-backdrop/spec.md) | render, space | Implemented |
| [Planet atmosphere: aerial perspective from orbit to a cave](planet-atmosphere/spec.md) | render, physics, space | Implemented |
| [Ambient light and occlusion in the real-time renderer](ambient-light/spec.md) | render | Implemented |
| [Large-scale sky occlusion in the real-time renderer](sky-occlusion/spec.md) | render | Implemented |
| [Reference frames and double positions](frames/spec.md) | ecs, render, script | Implemented |
| [Physics: Jolt behind veach::physics, one scene per frame](physics/spec.md) | physics, runtime | Implemented |
| [Voxel terrain: streaming, edits and collider meshes](voxel-terrain/spec.md) | voxel, runtime | Implemented |
| [The first slice: the realization layer and the slice app](first-slice/spec.md) | space, apps | Implemented |
| [GPU-driven RHI: indirect work and non-blocking readback](gpu-driven-rhi/spec.md) | rhi, render | Implemented |
| [RHI textures and raster state: texture kinds, updates, blending, depth bias, samplers](rhi-textures/spec.md) | rhi, render | Implemented |
| [Terrain materials: scanned PBR layers, placed by the generator, with opt-in procedural color](terrain-materials/spec.md) | render, runtime, space | Implemented |
| [Sun shadows in the real-time renderer](sun-shadows/spec.md) | render | Implemented |
| [Temporal anti-aliasing](temporal-aa/spec.md) | render | Implemented |
| [Render scale and dynamic resolution](render-scale/spec.md) | render | Implemented |
| [Bloom](bloom/spec.md) | render | Implemented |
| [Moonlight and planetshine: light reflected by bodies, and suns lit per receiver](reflected-light/spec.md) | render, space | Implemented |
| [Dark adaptation and a tight glare](dark-adaptation/spec.md) | render | Implemented |
| [Biomes and terrain features, and the planet lab](biomes/spec.md) | space, procgen, voxel, apps | Implemented (phase 1) |
| [Terrain from orbit to the ground: smooth biome borders at any distance, LOD changes without pops](terrain-distance/spec.md) | render, runtime, space | Implemented |
| [Water foundations: the canonical sea, the transparent stage, the camera medium](water/spec.md) | water, render, space | Implemented (VCH-155 phases 0, 2, 3) |
| [The visual ocean](visual-ocean/spec.md) | render, water, space | Implemented (VCH-155 phase 5, the shore of phase 9) |
| [Volumetric clouds and the aurora](clouds/spec.md) | render, space | Implemented (first pass, VCH-186) |
| [Weather on the ground](surface-weather/spec.md) | render, space | Implemented |
| [The canonical weather: wind, precipitation, storms and the forecast on every body with air](weather/spec.md) | space, script, runtime, apps | Implemented (phase 1) |
| [Seas and tides from generation: moons by formation, oceans by cover](seas-and-tides/spec.md) | space | Implemented |
| [Erosion at generation: regions eroded once, cached, read by the terrain as maps](erosion/spec.md) | procgen, space | Implemented (spike) |
| [Lakes and rivers from drainage; a coastline that stays one line](lakes-and-rivers/spec.md) | procgen, space, render, apps | Implemented (first pass, VCH-155) |
| [Procedural models: plants, rocks and ground cover from a generator, parameters and a seed; the plant lab](procedural-models/spec.md) | nature, runtime, render, apps | Implemented (prototype, VCH-152) |
| [Ships from generated parts: records, sockets, the hard-surface mesher, styles, space:ship@1, the ship lab](ships/spec.md) | parts, runtime, space, apps | Implemented (spike SP-ship-1, VCH-206) |
| [Particles: components on the GPU, a CPU path for gameplay](particles/spec.md) | render, runtime, space, apps | Implemented |
| [Screen-space text overlay](text-overlay/spec.md) | render | Implemented |
| [Loading screen](loading-screen/spec.md) | runtime | Implemented |
| [Render interpolation: frames between fixed steps, paced by the display](render-interpolation/spec.md) | runtime, ecs, render, space | Implemented |
| [Grass: geometric blades on world tiles](grass/spec.md) | nature, render, runtime, space | Implemented |
| [Landing on the moons](moons/spec.md) | space, apps | Implemented |

Specs of the raytracing-first era (the real-time renderer v0, temporal direct lighting, soft shadows, real-time GI)
were removed at the reset ([ADR 0001](../adr/0001-reset.md)); they live in the `pathtracer-era` tag.
