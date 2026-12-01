# Ships from generated parts

**Status:** Implemented (spikes SP-ship-1, VCH-206, and SP-ship-2, VCH-207; the owner's look review pending)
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
- Parts MUST declare their nozzles (where, which way they push, exit area, main or maneuvering); the stat sheet MUST
  sum every nozzle's thrust per axis (six directions), take mass, center of mass and inertia from the parts at their
  tiers, and turn the maneuvering thrusters' torque over the inertia into pitch and yaw rates.
- `FlightAssist`'s authority (acceleration per axis, the boost ratio, orbit thrust, yaw and pitch rates, drag area)
  MUST come from the stat sheet and the rules when `Ship.derive_flight` is on; the assist clamps each axis of its
  command to it and brakes a descent with what the lift leaves over gravity.
- A ship's collider MUST be the compound of its parts' convex hulls; a landed ship MUST stand on its gear only.
- A socket MAY carry a joint; the part fitted there MUST turn about it only in what is drawn, driven by a component.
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
  `parts_list`, `ship_generate`, `ship_validate`. `space:thruster.rcs@1`: a maneuvering thruster pod (belly lift jets,
  nozzles up, out, fore and aft) in four sockets on every hull; `space:ship@1` sizes its lift jets to the type's thrust
  to weight and lengthens the gear until only the feet touch ground tilted 5° from the ship's floor.
- `engine/runtime`'s `assembly_collider`: the compound of an assembly's hulls, its children naming their parts (a
  contact on the gear). `engine/physics`: `Shape::convex_hull`, `Shape::compound`, `PhysicsWorld::reshape`.
- The slice flies a generated ship by default (`Slice::craft = "ship"`, the box selectable): its collider, mass and
  `FlightAssist` from its parts, the camera framed by its size, its up settling onto the slope it lands on, F4 swapping
  its main engines while landed (a record edit in the fixed step, recorded and replayed).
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
- **ships.AC10**: Every one of the 8 seed-1 ships lifts more than 1.5 times its weight at 1 g, and `flight_strength`
  gives it an assist below its boost; a hauler's is lower than a fighter's, and so is its yaw rate; through `ShipModule` the derived
  fields land in the entity's `FlightAssist` and its feel fields stay, unless `Ship.derive_flight` is off.
- **ships.AC11**: Through the engine on the null RHI at s = 0.1, with whole-key inputs, the default shuttle and a
  hauler fly slice.AC8's route (boosted climb, circular orbit, landing): pushing along each of the six axes from a
  hover, the measured acceleration is within 1 % of `ShipStats`' thrust over mass on that axis (gravity added back on
  the vertical); the hauler is measurably slower to orbit; both land under 6 m/s; nothing logs an error.
- **ships.AC12**: Mass is the sum of the parts' at their tiers, and the center of mass and the inertia about Y match an
  independent sum within 1e-9 relative; the upward thrust is every nozzle's along +Y, and the hover margin its share
  of the weight.
- **ships.AC13**: On a 10° slope facing any of four ways, each of the 8 seed-1 ships settled to within 4° of the
  slope rests on its gear only (every contact's child is a gear part) and does not slide.
- **ships.AC14**: In the slice, landed, F4 swaps the main engines: `ShipStats` and `FlightAssist` change on the next
  step, the ship flies on them, and `--replay` repeats the run to the same state hash every frame.
- **ships.AC15**: A ship whose lift is below its weight gets the "cannot hover" warning, and the assist's command
  says it is underpowered (the slice's readout and HUD show why it falls); a generated ship never is.
- **ships.AC16**: `space:ornithopter` gives a valid record of the ornithopter set with two pairs of jointed dragonfly
  blades and the set's bonus; through the engine its `ShipArticulation` beats the blades in a hover (more than 30°
  of swing), folds them to their limit landed (the drawn rotation leaves the rest pose), and the record's hash never
  changes (visual only, [ADR 0144](../../adr/0144-articulated-parts-turn-at-socket-joints-visual-only.md)).
- **ships.AC17**: In the slice, steered (`FlightSteer`, [ADR 0148](../../adr/0148-steered-flight-any-attitude-toward-a-reticle.md)),
  the shuttle lifts off level, climbs along its nose with the throttle lever open, flies a loop with the reticle held
  up (nose past 75° up, inverted over the top, past 60° down, upright after), holds its course within 5° while
  drifting with the nose swung more than 60°, swings the course back toward the nose once released, lands with the
  engine stopping on the ground, and `--replay` repeats the run to the same state hash every frame.
- **ships.AC9** (by eye): the 24-ship sheet and close-ups read as one designed ship each, and the two styles are told
  apart ([findings](../../research/spikes/ship-1/README.md)).

## Out of scope

Turning the ship's attitude with physics torques (the attitude stays kinematic, its rates from the stats), gimballed
main engines, fuel, greebles as instances, a per-vertex wear channel, impostors for far ships, Luau part generators and effect hooks, project
overrides of the ship data, share codes (VCH-209), interiors (VCH-208).
