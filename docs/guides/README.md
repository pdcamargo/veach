# Guides

- [building.md](building.md) — prerequisites, presets, build options, tests, regenerating generated files, formatting.
- [conventions.md](conventions.md) — one-page cheat sheet: coordinates, units, naming, errors, logging, determinism.
- [extending.md](extending.md) — how to add a component, system, module, Luau binding, engine subsystem, asset loader, error code, extractor or generation stage.
- [luau-api.md](luau-api.md) — the `@veach` Luau API v0: every function, its semantics, and how to type-check scripts.
- [flecs-v4/README.md](flecs-v4/README.md) — Flecs v4.2 idioms used in Veach and the v3 → v4 traps; vendored upstream docs in [flecs-v4/upstream/](flecs-v4/upstream/README.md).
- [profiling.md](profiling.md) — Tracy zones, headless capture and reading traces as CSV.
- [writing-specs.md](writing-specs.md) — when and how to write a spec, acceptance-criteria ids, status flow.
- [procgen.md](procgen.md) — field graphs (JSON and the Luau builder), generator hooks and generation stages in `engine/procgen`.
- [physics.md](physics.md) — scenes per frame, bodies, characters, the gravity hook and terrain collider installs in `engine/physics`.
- [biomes.md](biomes.md) — planet types, biomes and terrain features as data and Luau, the planet lab, and the planet MCP tools.
- [clouds.md](clouds.md) — volumetric clouds and the aurora: the Clouds and Aurora components, what drives them, how they are drawn.
- [weather.md](weather.md) — the canonical weather of every body with air: reading it from Luau, MCP and C++, what makes it, and the planet lab's overlay.
- [grass.md](grass.md) — meadows and carpets of geometric blades: blade tiles in biome data, `Grass` and `GrassInteractor`, wind, trampling, thinning into the terrain.
- [procedural-nature.md](procedural-nature.md) — procedural plants, rocks and ground cover: the ProceduralModel component, presets and every parameter, scans, the plant lab, adding a generator.
- [ships.md](ships.md) — ships from generated parts: ShipGenerate and Ship, the record, types, styles and rules, the part generators, the MCP tools, the ship lab, adding a part generator.
- [playing-the-slice.md](playing-the-slice.md) — playing `veach-slice`: running it, every control, the bookmark scripts and what to look at.
- [space-realization.md](space-realization.md) — the space toolbox: a universe from a seed and scale settings, `UniverseModule`, flight policy, and running the first slice.
- [voxel-terrain.md](voxel-terrain.md) — terrain bodies in `engine/voxel`: density from field programs, streaming, edits, colliders, and `TerrainModule`.
- [particles.md](particles.md) — particle emitters as components (GPU and CPU), forces, collision, the look, weather-driven rain and snow, from Luau, MCP and C++.
- [rendering.md](rendering.md) — render features, shaders (Slang), the render graph, screenshots and golden images.
- [dx12-port.md](dx12-port.md) — the DX12 backend: where things are, what is decided, what DX12 resists.
- [local-tools.md](local-tools.md) — tools installed outside the repo (xwin), why, and how to remove them.

See also: [../reference/errors.md](../reference/errors.md) (every error code), [../ARCHITECTURE.md](../ARCHITECTURE.md), [../adr/](../adr/), [../specs/](../specs/).
