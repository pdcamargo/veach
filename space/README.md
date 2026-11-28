# space/: the space toolbox

The reusable toolbox for space games built on Veach: procedural planets and solar systems, editable volumetric
terrain, atmospheres, oceans, vegetation, fauna and flora, NPCs and factions, base and ship building, multiplayer.
Games use it, and extend it through C++ modules and Luau hooks.

**The realization layer is real code** (VCH-115, [spec](../docs/specs/first-slice/spec.md),
[guide](../docs/guides/space-realization.md)): `realization.hpp` (a seed and scale settings to a `StarSystem`, the only
place a scale factor enters), `universe.hpp` (`UniverseModule`: frames on rails, terrain, gravity, the sky), `flight.hpp`
(governor, handoff bands, assisted flight and cruise) and the stage `space:body.atmosphere` in `gen/`. `apps/slice`
is the game built on it.

**Biomes are data** (VCH-158, [spec](../docs/specs/biomes/spec.md), [guide](../docs/guides/biomes.md)): `biomes/`
holds the built-in planet types, biomes and hooks (compiled in by `biomes/embed.cmake`); `biomes.hpp` lowers them to a
body's terrain, `biome_module.hpp` loads a project's own and serves the planet MCP tools. `apps/planet-lab` edits them
live.

**The rest is spike code** ([docs/research/spikes/](../docs/research/spikes/)), throwaway prototypes that
validated the architecture ([docs/ARCHITECTURE.md](../docs/ARCHITECTURE.md#toolbox-architecture-decided-in-the-research-phase),
[docs/research/00-synthesis.md](../docs/research/00-synthesis.md), ADRs 0043-0069): the universe clock and bodies on
rails (SP-04, `src/`, `include/`) and the system generation stages (SP-05, `gen/`). `SpaceMcpModule`
(`mcp_tools.hpp`) exposes both to agents as MCP tools, `orrery_state` and `generate_system` (VCH-100). The real toolbox replaces them as
the spikes toward the first slice (VCH-082 to VCH-091) land.

## Rules ([ADR 0042](../docs/adr/0042-space-toolbox-layering.md))

- The toolbox sits on top of the engine and uses only its public API (`veach::veach`), like any game.
- The engine never knows the toolbox exists: nothing under `engine/` names it. `tools/scripts/check_repo.py`
  enforces this.
- When the toolbox needs something generic (large-world coordinates, a job system, GPU readback), it goes into
  the engine as an engine feature, with its own spec or ADR, and the toolbox uses it from there.
- Toolbox features are Veach modules (Flecs modules), imported with `engine.import<T>()`; their components are
  reflected and Scriptable like the engine's.

The build target is `veach::space`, a static library that links `veach::veach` and `space/gen`.
