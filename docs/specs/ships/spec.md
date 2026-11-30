# Ships from generated parts

**Status:** Implemented (spike SP-ship-1, VCH-206; the owner's look review pending)
**Area:** parts | runtime | space | apps
**Owner:** dev lead

## Summary

Ships are short records of parts, each generated from its own generator, seed and parameters, fitted at the sockets
of the part it hangs from: a hull, a cockpit, wings and their tip fins, tail fins, engines, gear. One hard-surface
mesher turns every part into four LODs; a style family gives every part one shape language and the ship one paint. A
ship generator makes whole records for NPC and found ships. Tiers, unique parts and sets change the stats through one
effect hook. A ship lab shows them side by side and edits them live.

## Motivation

The owner's direction (2026-11-30): ships made of parts, each from its own seed, of several types, which players
combine ([research](../../research/ships/00-synthesis.md), [decisions](../../research/ships/decisions.md)). Decided in
[ADR 0134](../../adr/0134-ships-are-records-of-generated-parts-at-sockets.md) (records, sockets, generators, stats)
and [ADR 0135](../../adr/0135-ship-parts-are-lofted-hard-surface-sections.md) (geometry); what SP-ship-1 changed in
them: [ADR 0138](../../adr/0138-ship-parts-sp-ship-1-amendments.md).

## Requirements

- `engine/parts` MUST turn a generator id, parameters and a seed into a part (sections, sockets, physical quantities)
  and a four-LOD model, the same bits on macOS and Windows (ADR 0043); parameters are checked (`parts.invalid_params`
  with the fix) and described (kind, range, default, doc) for tools.
- An assembly MUST place parts at socket paths (`wing.l/tip`), mirror twins exactly across the parent's YZ plane, and
  report unknown sockets, kind and size mismatches, broken symmetry, empty required sockets and overlaps as errors
  with the fix, all at once.
- Parts MUST be cached by key (generator, resolved parameters, seed; never paint), so a swap regenerates one part.
- A ship record MUST carry its type, style (family, seed, paint overrides), hull and slots with generator, seed,
  parameters and tier (C, B, A, S, or U with a unique part's id) and optional set; its canonical JSON is hashed.
- `space:ship@1` MUST make a valid record from a type, a style family and a seed: the best of 8 scored candidates.
- The style's shape language MUST be written into each part's parameters (it travels with the part); the paint MUST be
  the host ship's.
- Tiers, unique parts and set bonuses MUST change the stat sheet through one effect hook, from rules data.
- `FlightAssist`'s authority (assist, boost and orbit acceleration, yaw rate, drag area) MUST come from the stat
  sheet and the rules when `Ship.derive_flight` is on (VCH-207's first step).
- `Ship`, `ShipGenerate`, `ShipInfo`, `ShipStats`, `Assembly`, `AssemblyInfo`, `AssemblySocket` and `AssemblyPart`
  MUST be reflected and Scriptable (C++, Luau and MCP alike).
- The ship lab MUST lay out a specimens file, rebuild on save, orbit a focus, and change the focused ship's type,
  style, seed, one slot's part and one parameter within its range.

## Design

- `engine/parts` (canonical, links core and nature): `Profile` (superellipse with chamfers and a wedge), `Station`,
  `Section` (a loft; wings, lathes and plates are lofts too), `Socket`, `Generator` with `ParamSpec`s,
  `PartGenerators`, `mesh_part`, `mirror_model`, `section_physics`, `assemble`, `aggregate`, `PartCache`, paints and
  `paint_materials`. Materials are one `ShipHull` per region (hull, trim, accent, dark, glass, emissive, nozzle),
  `engine/parts/shaders/ship_hull.slang`, registered with `veach_add_part_materials`.
- `engine/runtime`'s `AssemblyModule`: `Assembly` to part and socket child entities; meshes per part, mirror, LOD and
  paint.
- `space/` (`ships.hpp`, `ship_module.hpp`): records, styles, types and rules as data (`space/ships/*.json`, compiled
  in), the seven part generators, `space:ship@1`, `check_ship`, the components and `ShipModule`, the MCP tools
  `parts_list`, `ship_generate`, `ship_validate`.
- `apps/ship-lab` (`veach-ship-lab`): `ShipLab`, `ShipLabCamera`, `ShipLabReadout`; views in `scripts/shots/`.

Guide: [ships](../../guides/ships.md). Findings: [SP-ship-1](../../research/spikes/ship-1/README.md).

## Acceptance criteria

- **ships.AC1**: The 24 ships (shuttle, fighter, hauler, explorer, industrial and sleek, seeds 1 to 3) from
  `space:ship@1` are valid, and their record and part hashes equal the committed ones on the macOS gate and Windows CI.
- **ships.AC2**: Every part generator's default part (seed 7) equals its committed hash; its four LODs never grow and
  index only their vertices.
- **ships.AC3**: A mirrored twin's vertices are the exact mirror of its sibling's (bit for bit, in the root's space);
  changing one slot's seed regenerates that part only (cache hits for the rest).
- **ships.AC4**: A size-mismatched part, a part of the wrong kind, a missing cockpit, two overlapping parts, an
  unknown socket, a broken symmetric pair, and bad tiers, sets and types each give their error with a fix.
- **ships.AC5**: A wing moved from an industrial ship to a sleek one keeps its mesh key, and draws in the host's paint.
- **ships.AC6**: A unique part and a two-part set change thrust, lift and the hooks through the effect hook.
- **ships.AC7**: `ShipGenerate` through the engine yields the `Ship`, a valid `ShipInfo` with the record's hash, an
  `Assembly` whose parts are all drawn, and `ShipStats`; a second ship of the same record generates nothing; a bad
  record gives `ShipInfo.errors` with the fix and logs `ship.invalid_record`.
- **ships.AC8**: Generation time per part and per ship and triangles per LOD are printed with
  `VEACH_PRINT_SHIP_STATS=1`; every ship's LOD 3 is smaller than its LOD 0.
- **ships.AC10**: `flight_strength` gives every one of the 8 seed-1 ships a main-engine acceleration above 1 g and a
  smaller assist; a hauler's is lower than a fighter's, and so is its yaw rate; through `ShipModule` the derived
  fields land in the entity's `FlightAssist` and its feel fields stay, unless `Ship.derive_flight` is off.
- **ships.AC9** (by eye): the 24-ship sheet and close-ups read as one designed ship each, and the two styles are told
  apart ([findings](../../research/spikes/ship-1/README.md)).

## Out of scope

Stats per axis, convex colliders in physics and the ship flying the slice's route (the rest of VCH-207), greebles as
instances, a per-vertex wear channel, impostors for far ships, Luau part generators and effect hooks, project
overrides of the ship data, share codes (VCH-209), interiors (VCH-208).
