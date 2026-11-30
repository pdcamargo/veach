# 0134: A ship is a record of generated parts at sockets; stats come from the parts

Date: 2026-11-30

## Status

Accepted. The engineering shape of the owner's direction for ships (2026-11-30: procedural, modular, each piece its
own seed, ship types, players combine parts). Research: [ships](../research/ships/00-synthesis.md)
([02](../research/ships/02-part-grammars.md), [03](../research/ships/03-stats.md),
[05](../research/ships/05-ownership-persistence.md), [06](../research/ships/06-architecture.md)). Geometry:
[0135](0135-ship-parts-are-lofted-hard-surface-sections.md); interiors: [0136](0136-capital-ships-are-frames-with-their-own-scene-and-a-build-grid.md).
Follows [0117](0117-procedural-nature-parametric-skeletons.md)'s generator pattern, [0113](0113-features-are-reusable-components.md)
(components), [0043](0043-determinism-tiers-and-strict-floating-point.md) (tiers) and
[0055](0055-universe-identity-and-versioning.md) (versions). Validated by VCH-206 (SP-ship-1), VCH-207 (SP-ship-2) and
VCH-209 (SP-ship-4). The product choices it leaves open are in the [review packet](../research/ships/review-packet.md).

## Context

The slice's craft is a 20,000 kg box with a `FlightAssist` and a `Boardable`. The owner wants generated ships of
several types, built from parts that are each generated from their own seed (body, wings, engines, cockpit...), that
players combine, and big ships in orbit with interiors. No Man's Sky stores an owned ship as a scene file plus one
seed and assembles it from authored part sets; its 2024 fabricator and 2025 corvettes build ships from salvaged parts,
with stats from the parts. Elite, Star Citizen and Starfield fit sized and rated modules into fixed slots. A part must
be an item (found, salvaged, traded), look the same on any ship, and change what the ship can do. Everything players
share and every machine must agree on (colliders, mass, thrust) is canonical.

## Decision

1. **A ship is a record**: canonical JSON, hashable, a few hundred bytes.

   ```json
   {
     "format": 1,
     "type": "space:fighter",
     "style": { "family": "space:style.industrial@1", "seed": "77", "paint": {} },
     "hull": { "generator": "space:hull.dart@1", "seed": "9481", "params": {}, "tier": 2 },
     "slots": [
       { "slot": "cockpit",        "generator": "space:cockpit.canopy@1", "seed": "12", "params": {}, "tier": 2 },
       { "slot": "wing.l",         "generator": "space:wing.swept@1",     "seed": "4",  "params": {"span_m": 6}, "tier": 1 },
       { "slot": "wing.r",         "mirror": "wing.l" },
       { "slot": "wing.l/tip",     "generator": "space:fin.blade@1",      "seed": "5",  "params": {}, "tier": 1 },
       { "slot": "engine.main",    "generator": "space:engine.nozzle@1",  "seed": "3",  "params": {}, "tier": 3 }
     ],
     "requires": [ { "mod": "space", "version": "0.1.0" } ]
   }
   ```

   Every part carries its own generator `id@version`, seed (a decimal string, [0046](0046-64-bit-values-across-luau-json-mcp.md)),
   parameters (an RFC 7386 merge over the generator's or a preset's defaults, as 0117's) and tier. Slots are paths
   through the socket tree (`wing.l/tip`). Seeds are explicit, never derived from the ship's, so a part keeps its
   identity when it moves.
2. **Sockets come from parts, and the hull is the root part.** A generator returns its sockets from its resolved
   parameters: `{name, kind, size, transform, mirror, required, envelope}`. `kind` is an open string set (`cockpit`,
   `wing`, `engine`, `thruster`, `utility`, `weapon`, `gear`, `door`, `hangar`, and whatever games add); `size` is an
   integer class whose characteristic length grows by √2 per class; the part's +Z points out of the socket; `mirror`
   names the twin; `envelope` is the box a fitted part must stay inside. A part declares `fits: [{kind, sizes}]` and
   is generated for its socket's size and envelope. A mirrored slot copies its twin's part mirrored across the parent's
   YZ plane unless the hull marks the pair `asymmetric_allowed`.
3. **A part generator** is registered in `PartGenerators` (`engine/parts`) with an id and a version, `fits`, a
   `resolve(params)` that validates and fills defaults (unknown keys and bad values are `parts.invalid_params` with
   the fix, as `nature.invalid_params` is), `describe()` (parameters with types, ranges, defaults and docs) and
   `generate(resolved, seed, socket)` returning sections ([0135](0135-ship-parts-are-lofted-hard-surface-sections.md)),
   sockets, material regions and **physical quantities** (mass, center of mass, inertia, and by kind: nozzle area and
   thrust axis, planform area, frontal area, hold and tank volumes, seat and boarding point, gear contact points),
   computed from the parameters, never from triangles. Generation is canonical (0043): `+ - * /`, `sqrt`, `floor`,
   `veach::dmath`, counter hashing keyed by slot paths; each preset's output hash is committed and checked on
   Windows CI. Luau part generators run in the generator sandbox ([0070](0070-generator-sandbox-rules.md)) and emit
   sections like C++ ones.
4. **Style splits into shape and paint.** A style family (`id@version`, a generator) and a seed resolve to a shape
   language (profile family, chamfers, angularity, panel and greeble density, nozzle and canopy shapes) and a paint
   (palette, pattern, decals, wear). The shape values fill a part's defaults when it is generated for a ship and are
   written into that part's parameters, so they travel with it; the paint is always the host ship's, applied at draw
   time (visual tier) and excluded from mesh cache keys. A part's mesh key is 0117's: a canonical hash of the
   generator id, the resolved parameters and the seed.
5. **The ship generator** (`space:ship@1`) turns a type and a seed into a record: N candidate records from
   `hash(seed, i)` (N fixed per type), each scored canonically (silhouette ratios within the type's ranges, thrust
   line near the center of mass, part sizes in proportion, variety of structure), the best kept with ties broken by
   index. NPC, derelict and for-sale ships are such records and are never stored until anchored.
6. **Validation names the fix.** A record is valid when required sockets are filled, every part fits its socket's
   kind and size, parts' convex sections do not overlap beyond tolerance, gear contacts clear the hull, the hover
   margin and power budget meet the rules' minimums. Failures are errors with hints (`ship.socket_mismatch`,
   `ship.part_overlap`, `ship.missing_part`, `ship.underpowered`, added to `error_codes.inl` and
   [errors](../reference/errors.md) when built); heavy, slow or unbalanced are warnings. Nothing the validator
   decides is hidden or random.
7. **Stats: physics from the generators, numbers from the rules.** `ShipStats` aggregates the parts' physical
   quantities (mass and inertia by parallel axes; thrust and acceleration per ship axis; angular rates from thruster
   torque over inertia; drag and lift areas) and passes them through the **ship rules**: data (JSON or Luau) mapping
   physical quantities, kind, size and tier to thrust, fuel use, cargo, power, shields and jump range. The rules are
   simulation-role data in the universe's epoch: a rebalance is a new epoch and applies to every ship; it never
   changes a shape. Stats and rules are canonical, so a server sends records, never stats.
8. **`FlightAssist` is derived.** With `Ship.derive_flight` on (the default) the ship module writes `max_acceleration`
   (the weakest lateral or vertical axis), `boost_acceleration` (main engines), `orbit_thrust`, `yaw_rate`,
   `drag_area`, the body's mass and its compound collider from `ShipStats`; feel fields (`assist_tau`, `landing_tau`,
   `touchdown_speed`, the governor) stay authored. A record edit is a command in the fixed step, so recordings replay
   swaps.
9. **A part is an item.** Its record (`generator`, `seed`, `params`, `tier`, its size class) is the item's identity:
   salvaged, bought or traded, it fits any socket of its kind and size and keeps its shape.
10. **Looks are pinned per part; old versions stay runnable.** The part registry keeps every released version with
    committed golden hashes, as 0055 requires of stages; changing a version's output without bumping it fails CI. New
    ships and unanchored generated ones use the newest versions through the ship generator. A bake migration is the only
    way to retire a version.
11. **The record is the share code.** `veach-ship:1:` plus base64url of the compressed canonical JSON and a checksum;
    the same JSON is a `.vship.json` file. It names the mods and versions it needs (`requires`), so a recipient missing
    one gets an error naming it and the fix. Meshes, stats and paint assets are never in it.
12. **Layering and components.** `engine/parts` (canonical, links core only, like `engine/nature`): the generator
    contract, sections and mesher, socket placement, mirroring, envelopes, overlap checks and mass aggregation.
    `engine/runtime`'s `AssemblyModule` draws `Assembly { root, parts, paint, lod, colliders }` (reporting
    `AssemblyInfo`, socket and part child entities with `AssemblySocket` and `AssemblyPart`) for any game. `space/`
    owns `Ship` (the record; the ship module writes its `Assembly`), `ShipGenerate` (a type and seed request),
    `ShipInfo`, `ShipStats`, `ShipLoad`, ship types, style families, the rules, the ship part generators and the ship
    generator, with data in `space/ships/` overridable by a project's `ships/` folder.

## Consequences

- The slice's box becomes a generated ship by replacing one spawn; flight tuning follows from the parts, so a heavy
  hauler and a light fighter fly differently with the same assist code.
- Parameters, socket kinds and the record format are public API: changing what a parameter does is a generator
  version bump, and the record has a `format` for migrations.
- Old part generator versions accumulate, as stage versions do, each with goldens.
- Shape and numbers can be tuned independently; players see a rebalance without any ship changing its look.
- Physics needs convex hulls and static compounds (engine work in VCH-207).
- **Reopen if** SP-ship-1 shows independently generated parts cannot look like one designed ship with a shared shape
  language and paint (then: authored part sets per style family, generated within each, as NMS does), or the rules
  layer proves too indirect for designers (then: stats as generator outputs, versioned with the look).

## Alternatives considered

- **One seed per ship** (NMS's storage): the owner rejected it; parts could not be items, swapped or salvaged.
- **Stats from the triangle mesh** (volume, areas): couples a mesher fix to balance and costs work per change; the
  parameters give the same quantities analytically.
- **Stats as each generator's own output, versioned with its look**: a balance patch would need new part versions
  and would change shapes or leave old ships unbalanced.
- **Style applied wholly at draw time**: a salvaged wing would change shape on its new ship; shape must travel with
  the part, paint need not.
- **A graph of parts with several parents** (free building): many joints per part, cycles, and no clean mirroring;
  a tree covers every shipped part-swap game and KSP.
- **Free block building** (Space Engineers, Avorion): a different game, whose ships look like what players placed,
  not like a generated style; a product question in the review packet, and the record does not preclude a
  block-hull generator later.
- **Authored part sets only** (NMS's descriptors): high quality but finite and artist-bound; supported as kitbash
  generators ([0135](0135-ship-parts-are-lofted-hard-surface-sections.md)), not the default.
