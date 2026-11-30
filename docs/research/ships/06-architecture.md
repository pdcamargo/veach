# 06: Toolbox architecture fit

Part of the ships research ([synthesis](00-synthesis.md)). The question: where each piece lives (engine, `space/`,
apps; [ADR 0042](../../adr/0042-space-toolbox-layering.md)), which components carry the feature
([ADR 0113](../../adr/0113-features-are-reusable-components.md)), how generators are registered, and how creators,
agents and a future in-game builder use it.

## 1. Where things live

The rule is "generic goes down". Assembling generated parts at sockets is not about space: a rover, a mech, a
walker, a base module or a piece of furniture is the same problem. A room lattice in a frame is base building as much
as a freighter. What is about space is the ship: its types, its stats, flying it, orbits, hangars.

| Piece | Layer | Why |
|---|---|---|
| Part generator contract (`id@version`, `resolve`, `generate`), sections, the hard-surface mesher and its LODs, convex hulls per section, socket placement and mirroring, envelopes and overlap checks, mass and inertia aggregation | **`engine/parts`** (new; canonical; links core only, like `engine/nature`) | Any game assembling generated parts |
| `Assembly` component and `AssemblyModule` (draw through the MeshStore, collider compound, socket child entities) | **`engine/runtime`** (as `NatureModule` is) | The ECS and render binding of `engine/parts` |
| Convex hull and static compound shapes | **`engine/physics`** | Generic physics; Jolt has both |
| Build grid: a lattice in a frame, rooms and objects, ops, the room and portal graph, colliders | **`engine/build`** (new, with SP-ship-3) | Ship interiors and planet bases both use it |
| Portal culling of cells | **`engine/render`** (a feature fed at extraction) | Any interior |
| `FramePortal` (a volume that transfers bodies between scenes) | **`engine/runtime`** (frames and physics binding) | Airlocks, ramps, hangars, building doors, caves with their own scene |
| `Owner` and permissions | **`engine/ecs`**, with networking (VCH-095) | Bases, items, vehicles |
| Ship types, style families, rules (stats from physical quantities), ship part generators (hulls, cockpits, wings, engines, gear, freighter hulls, rooms), the ship generator, the interior layout generator | **`space/ships/`** (data in `space/ships/` like `space/biomes/`; code in `space/src/ships*.cpp`) | About ships |
| `Ship`, `ShipStats`, `ShipInfo`, `ShipInterior`, `GravityVolume`, `ShipModule` (record → `Assembly`, stats → `FlightAssist`, validation, interiors, bubbles and hangars) | **`space/`** | About ships, and the gravity registry is the toolbox's (ADR 0059) |
| The ship lab | **`apps/ship-lab`** (`veach-ship-lab`) | A tool, like the plant lab |
| What a game allows (where swaps happen, ownership limits, prices, loot) | **apps and games** | Game rules |

`engine/parts` follows `engine/nature`'s shape exactly (generator registry, validated parameters with fix-it errors,
presets merged by RFC 7386, a canonical cache key, committed hashes on both platforms), and shares its mesh output
type and the MeshStore path ([ADR 0072](../../adr/0072-runtime-meshes.md)). When the two meet (a plant pot on a
freighter shelf), a part generator may call a nature generator for its contents.

## 2. Components

Everything a game, a script or an agent needs is a reflected, Scriptable component (ADR 0113). Records are JSON text
inside components, as `ProceduralModel.params` is, until reflected arrays exist (VCH-099).

**Engine (`engine/runtime`, `engine/physics`, `engine/ecs`)**

| Component | Fields | Written by |
|---|---|---|
| `Assembly` | `root` (part JSON: generator, seed, params), `parts` (JSON array of `{slot, generator, seed, params, mirror}`), `paint` (JSON), `lod`, `colliders` | the user, or `ShipModule` on a ship |
| `AssemblyInfo` | cache keys, part count, triangles, extents, errors and warnings | `AssemblyModule` |
| `AssemblySocket` | `slot`, `kind`, `size`, `filled` | `AssemblyModule`, on a child entity per socket (so games attach particles, lights, weapons, cameras) |
| `AssemblyPart` | `slot`, `generator`, `key` | `AssemblyModule`, on a child entity per part (damage, highlighting) |
| `FramePortal` | `half_extents`, the two scenes' frame entities, `max_speed` | the user or a module (doors, hangars, bubbles) |
| `Owner` | owner's persistent id, permission preset, role list | the game, the server |

**Toolbox (`space/`)**

| Component | Fields | Written by |
|---|---|---|
| `Ship` | `type`, `style`, `style_seed`, `hull` (part JSON), `slots` (JSON), `derive_flight` | the user (this is the record) |
| `ShipGenerate` | `type`, `seed` | the user: a request; `ShipModule` replaces it with the generated `Ship` |
| `ShipInfo` | record hash, valid, errors and warnings with fixes, part count | `ShipModule` |
| `ShipStats` | mass, center of mass, thrust and acceleration per axis, angular rates, hover margin, power, fuel, cargo, jump range, drag area ([03](03-stats.md)) | `ShipModule` |
| `ShipLoad` | fuel, cargo mass | gameplay |
| `ShipInterior` | layout generator `id@version`, seed, `materialized`, budget use | the user; `ShipModule` builds the frame, scene, grid and portals |
| `GravityVolume` | shape (box, cylinder), extents, g, priority, blend | the user or `ShipModule` (one per hull gravity zone) |
| `FlightAssist`, `Boardable` (existing) | authority fields derived from `ShipStats`; feel fields authored; reach from the cockpit's boarding point | `ShipModule` writes the derived ones |

The slice becomes: spawn a ship (`ShipGenerate { type = "shuttle", seed = ... }` or a saved `Ship`) where it spawns
the box today; the module gives it its mesh, collider, mass, `FlightAssist` and `Boardable`. The pilot's box is a
character model, which is not ship work (a character generator or authored model, separate).

## 3. Registries

- **`PartGenerators`** (service, `engine/parts`): `add({id@version, name, fits, resolve, generate, describe})`.
  `describe` returns the parameters with types, ranges, defaults and docs, so the ship lab, MCP and a future builder
  UI list them without hard-coding. Presets live beside them (`space:fighter.dart`, `space:engine.ion_large`).
- **Ship types, style families and rules** are data in `space/ships/` (JSON, compiled in, overridable by a project's
  `ships/` folder as biomes are, [ADR 0103](../../adr/0103-biomes-and-terrain-features.md)).
- **Luau part generators** register by id like C++ ones and run in the procgen sandbox
  ([ADR 0070](../../adr/0070-generator-sandbox-rules.md)), emitting sections for the shared mesher (as VCH-183 plans a
  Luau skeleton hook for plants).

## 4. Tools, agents and creators

- **MCP tools** (module-registered, [extending](../../guides/extending.md#k-an-mcp-tool)): `parts_list` (generators,
  presets, socket kinds), `ship_generate {type, seed}` (a record), `ship_validate {record}` (errors with fixes and the
  stat sheet), `ship_parts_for {record, slot}` (what fits a socket, with the stat change each would make),
  `ship_share {record}` and `ship_unshare {code}` (codes, [05](05-ownership-persistence.md)). Components do the rest
  through `set_component`.
- **"An agent designs a ship part"**: write a preset (parameters over a generator) or a Luau part generator; open the
  ship lab over MCP; `reload`; `screenshot` from the lab's views; read `AssemblyInfo` and `ShipInfo`; iterate. The same
  loop a person uses with the file open in an editor.
- **The ship lab** (`veach-ship-lab`, SP-ship-1): a specimens file of ships (a record, or a type and seeds) and loose
  parts in rows, rebuilt on save, only changed parts regenerated; orbit, focus, LOD, exploded view, socket gizmos, paint
  on and off; `ShipLab`, `ShipLabCamera` and `ShipLabReadout` components so Luau and MCP drive it; views for
  screenshots in `apps/ship-lab/scripts/shots/`. The plant lab is the template
  ([guide](../../guides/procedural-nature.md#the-plant-lab)).

## 5. What a game's ship builder needs from the data (not built now)

- **Queries**: the sockets of a record and what fits each (`ship_parts_for`), the stat delta of a candidate swap, and
  validation with fixes before anything is applied (Starfield's flight check, without its hidden randomness).
- **Edits**: a swap, a tune, a paint change and an interior op are each one transactional write (the `CommandBuffer`),
  applied in the fixed step; undo is the previous record, since a record is a value.
- **Items**: inventories hold part records; taking a part off a ship moves its record into an inventory; a part's
  look and size are known from the record alone, so a UI can preview it without a ship.
- **Previews**: an `Assembly` in a UI view with no physics (the same component, `colliders = false`).

## 6. Cost to the frame

A ship of a dozen parts is a dozen meshes shared by every ship with the same parts and seeds, four LODs each, one
merged far mesh; its compound collider is a dozen convex hulls. Generation is milliseconds per part on a job (to be
measured in SP-ship-1, as ADR 0117 measured plants), cached by key (VCH-153). An empty freighter is a frame on rails
and a far mesh; an occupied one adds one physics scene and the rooms the portals reveal. None of it adds per-frame
CPU work per instance once built.
