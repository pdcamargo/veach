# Ships: synthesis

The owner's direction (2026-11-30): ships are generated procedurally and the slice's craft and pilot boxes go away;
not a whole ship from one seed, but each piece generated from its own seed and several pieces composing a ship (body,
wings, engines, cockpit...), of different types, which players put together; and big ships that stay in orbit, such as
cargo ships, with interiors a player can own and build in. Multiplayer comes later. This research answers how, in six
parts, and turns the answers into three engineering ADRs, a spike plan and one review packet for the product choices.

| Part | Question | Main answer |
|---|---|---|
| [01 Taxonomy](01-taxonomy.md) | Roles and size classes in the genre; what Veach starts with | S craft, M corvettes, L capital ships; six types as data |
| [02 Part grammars](02-part-grammars.md) | Joining generated parts into valid, good-looking ships; shape techniques | A socket tree with envelopes and mirroring; shape language travels with parts, paint with the ship; lofted sections |
| [03 Stats](03-stats.md) | Stats from parts; FlightAssist; determinism | Physical quantities from parameters, gameplay numbers from rules data; FlightAssist derived |
| [04 Interiors](04-interiors.md) | Interiors in moving ships; editing; performance | The ship is a frame with its own scene and a bubble; a build grid; stored whole once edited; portal culling |
| [05 Ownership and persistence](05-ownership-persistence.md) | Owners, saves, versions, sharing, multiplayer, mods | Anchor on first interaction; looks pinned per part; the record is the share code |
| [06 Architecture](06-architecture.md) | Layers, components, registries, tools | `engine/parts` and `engine/build` generic; `space/ships` the ships; a ship lab |

Decisions: [ADR 0134](../../adr/0134-ships-are-records-of-generated-parts-at-sockets.md) (records, sockets,
generators, stats, versions, share codes), [ADR 0135](../../adr/0135-ship-parts-are-lofted-hard-surface-sections.md)
(geometry), [ADR 0136](../../adr/0136-capital-ships-are-frames-with-their-own-scene-and-a-build-grid.md) (frames,
interiors, saves, ownership). Product choices: [review packet](review-packet.md).

## 1. The design in plain language

A ship is a short record: its type, its style, and one entry per slot naming a part generator with its version, a
seed, parameter overrides and a tier. The hull is the root part; every part says where its sockets are (kind, size,
position, mirrored twin, the box a fitted part may fill), and every part says which sockets it fits. Each part is
generated on its own, canonically, like a plant from ADR 0117: lofted sections, wings and lathed shapes meshed by one
shared hard-surface mesher into LODs, a convex collider per section, and physical quantities (mass, thrust axis,
nozzle area, wing area, volumes) computed from its parameters. A ship's style resolves into a shape language that is
baked into each part when it is made, so a salvaged wing keeps its shape, and a paint that always comes from the ship
the part sits on, so a ship of mixed parts still reads as one. Stats aggregate the parts' physics and pass it through
rules data that designers rebalance without touching shapes; `FlightAssist`'s authority comes from them. NPC ships come
from a ship generator that scores a few candidate records and keeps the best, so they too are made of salvageable
parts.

A ship with an interior is a reference frame. A freighter rides a parked orbit on rails, never lands, and owns one
physics scene in its frame covering its inside and a bubble around it, with artificial gravity inside the hull and
none in the bubble. Small craft enter the bubble, fly into the hangar and land; the pilot walks to the bridge while the
freighter does 7.9 km/s, which exists only in the frame's pose. Interiors are rooms on a lattice in the ship frame,
generated from the hull's envelope and the seed, edited by ops, and stored whole from the first edit. Planet bases use
the same grid.

## 2. The dev lead's proposal, reviewed

| Proposal | Verdict | Change |
|---|---|---|
| A ship is a small canonical record {type, style seed, slots: [{slot, part generator id@version, seed, params}]} | **Validated** (NMS stores a generator id and a seed; Elite's `Loadout` is slots and items; EVE's fittings are text) | Add a `tier` per part, a `requires` list, a `format`; slots are paths in a socket tree; seeds explicit per part |
| The hull defines sockets (slot type, size class, transform) | **Improved** | Every part may define sockets (wing tips, engine exhausts); sockets add a mirror twin, `required` and an envelope that makes overlaps impossible by construction |
| Parts declare which sockets they fit | **Validated** (KSP attach nodes, Star Citizen item ports) | Parts are generated for their socket's size and envelope |
| Each part is its own versioned generator like the nature generators | **Validated** | Same contract plus `describe()`, sockets and physical quantities; Luau part generators in the sandbox |
| A shared style seed and palette keep parts coherent | **Improved** (Kalogerakis 2012's latent style, Avorion's styles, Spore's whole-model paint) | Split style into shape language (baked into the part, travels with it) and paint (the host ship's, visual) |
| Stats derive from parts so swapping matters | **Improved** | Physical quantities from parameters (never triangles), gameplay numbers from rules data in the epoch: a rebalance never changes a look |
| Parts can become items | **Validated** | The part record is the item's identity |
| (not proposed) | **Added** | A ship generator scoring candidates for NPC ships; interiors as frames with a bubble scene; the record as a share code; looks pinned per part version |

Nothing in the proposal is rejected. Generating a whole ship from one seed stays only as the NPC ship generator, whose
output is a modular record.

## 3. How it fits together

```mermaid
flowchart TB
  subgraph DATA["Records (canonical JSON)"]
    REC["Ship record: type, style, hull, slots[generator@v, seed, params, tier]"]
    INT["Interior record: rooms and objects (absolute once edited)"]
    RULES["Ship rules: physical quantities to stats (epoch data)"]
  end
  subgraph SPACE["space/ (toolbox)"]
    SHIPGEN["space:ship@1: type + seed to best-of-N record"]
    PARTS["Ship part generators: hulls, cockpits, wings, engines, gear, rooms"]
    STYLE["Style families: shape language + paint"]
    SM["ShipModule: Ship to Assembly, ShipStats, FlightAssist, validation, interiors"]
  end
  subgraph ENGINE["engine/ (generic)"]
    EP["engine/parts: generator registry, sections, hard-surface mesher, sockets, mirroring, mass"]
    AM["AssemblyModule: meshes, LODs, compound collider, socket entities"]
    EB["engine/build: lattice, rooms, ops, room and portal graph"]
    PH["engine/physics: scenes, transfers, convex hulls, compounds"]
    FR["frames: ReferenceFrame tree, FramePortal"]
    RD["render: MeshStore, instance batches, portal culling"]
  end
  SHIPGEN --> REC
  REC --> SM
  STYLE --> PARTS
  PARTS --> EP
  SM -->|"Assembly"| AM
  AM --> EP
  AM -->|"meshes"| RD
  AM -->|"compound collider"| PH
  RULES --> SM
  SM -->|"ShipStats to FlightAssist"| PH
  INT --> EB
  SM -->|"ShipInterior"| EB
  EB -->|"room colliders"| PH
  EB -->|"cells and portals"| RD
  FR --> PH
  FR --> RD
```

The freighter's frames, as in [04](04-interiors.md):

```mermaid
flowchart LR
  SYS["system (inertial)"] --> ORB["planet orbit frame (inertial, rails)"]
  ORB --> BF["planet body-fixed frame (rotating): terrain, surface scene"]
  ORB --> FRT["freighter frame (inertial, parked orbit)"]
  FRT --> SC["freighter scene: hull, rooms, crew, landed craft; gravity -Y inside, zero in the bubble"]
  FF["shuttle in free flight scene"] -->|"FramePortal: the bubble"| SC
  SC -->|"FramePortal: the bubble"| FF
```

## 4. The ship record (draft)

The schema is ADR 0134's; here with the interior and state that a saved ship adds:

```json
{
  "format": 1,
  "type": "space:freighter",
  "style": { "family": "space:style.industrial@1", "seed": "77", "paint": { "accent": [0.9, 0.5, 0.1] } },
  "hull": { "generator": "space:hull.freighter@1", "seed": "31", "params": { "length_m": 600 }, "tier": 1 },
  "slots": [
    { "slot": "bridge",        "generator": "space:bridge.tower@1",  "seed": "2", "params": {}, "tier": 1 },
    { "slot": "engine.l",      "generator": "space:engine.block@1",  "seed": "8", "params": {}, "tier": 2 },
    { "slot": "engine.r",      "mirror": "engine.l" },
    { "slot": "hangar",        "generator": "space:hangar.bay@1",    "seed": "5", "params": {}, "tier": 1 }
  ],
  "interior": { "layout": "space:interior.freighter@1", "seed": "31", "materialized": true },
  "requires": [ { "mod": "space", "version": "0.1.0" } ]
}
```

The entity around it, as saved (`entities/<frame-id>.jsonl`): the `Ship` record, `Owner`, the orbit or pose in its
frame, `ShipLoad` (fuel, cargo), damage. The materialized interior is `ships/<ship-id>/interior.json`: rooms (cell
footprint, room generator `id@version`, seed, opened faces) and objects (kind, fixed-point position, yaw, state).

## 5. Components

| Layer | Components |
|---|---|
| `engine/runtime`, `engine/ecs` | `Assembly`, `AssemblyInfo`, `AssemblySocket`, `AssemblyPart`, `FramePortal`, `Owner` |
| `space/` | `Ship`, `ShipGenerate`, `ShipInfo`, `ShipStats`, `ShipLoad`, `ShipInterior`, `GravityVolume`; existing `FlightAssist` (authority derived) and `Boardable` (reach from the cockpit) |
| `apps/ship-lab` | `ShipLab`, `ShipLabCamera`, `ShipLabReadout` |

Fields and who writes each: [06 §2](06-architecture.md#2-components).

## 6. Generators to build first

| Generator | Kind | Sections | First used in |
|---|---|---|---|
| `space:style.industrial@1`, `space:style.sleek@1` | style family | shape language + palette rules | SP-ship-1 |
| `space:hull.dart@1` | hull (fighter, explorer, shuttle) | lofts | SP-ship-1 |
| `space:hull.brick@1` | hull (hauler, shuttle) | chamfered lofts, plates | SP-ship-1 |
| `space:cockpit.canopy@1` | cockpit | loft pod, glass canopy region, boarding point | SP-ship-1 |
| `space:wing.swept@1`, `space:fin.blade@1` | wing, fin | wings | SP-ship-1 |
| `space:engine.nozzle@1` | main engine | lathe nozzle, loft nacelle | SP-ship-1 |
| `space:thruster.rcs@1` | maneuvering thruster | lathe, plate | SP-ship-1 |
| `space:gear.strut@1` | landing gear | plates, lathe foot, contact points | SP-ship-1 |
| `space:greeble.vent@1`, `.panel@1`, `.antenna@1`, `.light@1` | greeble kit | small sections | SP-ship-1 |
| `space:ship@1` | ship generator | records, best of N | SP-ship-1 |
| `space:hull.freighter@1`, `space:bridge.tower@1`, `space:engine.block@1`, `space:hangar.bay@1` | L hull and parts | lofts, plates, interior envelope | SP-ship-3 |
| `space:room.corridor@1`, `.hangar@1`, `.bridge@1`, `.storage@1`; `space:interior.freighter@1` | rooms; layout | plates, lathes; room graph | SP-ship-3 |

## 7. Spike plan

Small validated steps, like VCH-077 to VCH-097. Each is throwaway where it says so and builds the seam where it
doesn't; each has a visible success criterion. Order: SP-ship-1 → SP-ship-2 → SP-ship-3 → SP-ship-4; SP-ship-5 after
the owner's answer on M ships. Size by scope: SP-ship-1 is the largest (a new engine area, a mesher, a dozen
generators, an app); SP-ship-2 is mostly wiring plus two physics shapes; SP-ship-3 is a new engine area and the first
walk in a moving ship; SP-ship-4 is persistence plumbing.

### SP-ship-1 (VCH-206): parts from seeds at sockets, in a ship lab

Builds `engine/parts` (sections, the hard-surface mesher, collars, mirroring, four LODs, per-section convex hulls as
data, `PartGenerators`), `Assembly` and `AssemblyModule`, the SP-ship-1 generators of §6, `Ship`, `ShipGenerate`,
`ShipInfo` with validation, the `ShipHull` material, and `veach-ship-lab`.

Done when:

1. Twenty-four ships (shuttle, fighter, hauler, explorer × two style families × three seeds) from `space:ship@1`
   render in the ship lab; side-by-side screenshots go to the owner, who judges whether each reads as one design and
   whether the two styles are told apart (by eye, the project's rule for looks).
2. Every preset's model hash and the 24 records' hashes are committed and equal on the macOS gate and Windows CI.
3. A mirrored pair is the exact mirror of its twin; swapping one slot regenerates only that part (cache hits for the
   rest, reported in `AssemblyInfo`).
4. A size-mismatched part, a missing cockpit and two overlapping parts each give their error with a fix; the 24
   records give none.
5. A wing moved from a ship of one style to one of the other keeps its mesh key and takes the new ship's paint.
6. Generation time per part and per ship (Tracy, M5 Max) and triangles per LOD are in the findings.
7. `ShipGenerate` set over MCP produces the ship; editing a preset in the specimens file rebuilds it on save.

### SP-ship-2 (VCH-207): stats from parts, flown in the slice

Builds physical quantities in the generators, the rules data v1, `ShipStats`, the `FlightAssist` derivation, convex
hull and static compound shapes in `engine/physics`, gear contacts; replaces the slice's box craft with a generated
shuttle (a hauler and a fighter by bookmark).

Done when:

1. `ShipStats` hashes for the 24 records are committed on both platforms; mass is the sum of parts; center of mass and
   inertia match an independent sum within 1e-9 relative.
2. Through the engine on the null RHI with recorded whole-key inputs at s = 0.1, a shuttle and a hauler fly
   slice.AC8's route (boosted climb, circular orbit, landing): measured acceleration per axis is within 1 % of
   `ShipStats`' thrust over mass, the hauler is measurably slower to orbit, both land under 6 m/s, and nothing logs an
   error.
3. A landed ship rests on its gear on a 10° slope with no hull contact, and still meets slice.AC14's trunk.
4. Swapping the main engine while landed (a record edit in the fixed step) changes `ShipStats` and `FlightAssist` on
   the next step, and `--replay` repeats the run to the same state hash every frame.
5. A ship whose hover margin is negative gets the warning and the landing assist's reason.
6. The slice's tests pass, with hashes regenerated on purpose where the craft's mass and shape changed them.

### SP-ship-3 (VCH-208): walk in a freighter while it orbits

Builds the freighter hull and parts, `GravityVolume`, a ship frame on a parked orbit, the freighter's scene with its
bubble, `FramePortal`, `engine/build` (lattice, rooms, ops, room and portal graph), the four room generators and the
layout generator, `ShipInterior`, materialize-on-edit, and portal culling.

Done when:

1. At s = 0.1 and s = 1, on the null RHI and recorded: the SP-ship-2 shuttle flies into a generated freighter's
   bubble and hangar, lands, the pilot gets out and walks the corridor to the bridge; `--replay` gives the same hash.
2. While the freighter orbits (7.9 km/s at s = 1), a crate on the deck and the standing pilot move less than 1 mm
   relative to the floor in ten minutes; every transfer keeps |Δv| under 1 mm/s; the same holds standing inside under
   rails warp at 1,000×.
3. Taking off from the hangar and leaving the bubble returns the shuttle to free flight with a continuous inertial
   velocity.
4. Placing and removing a room and three objects by ops, then save, load, save, is byte-identical; the first edit
   materializes the interior; a second version of the layout generator changes an unedited freighter and not the
   edited one.
5. From the bridge only rooms seen through open portals are drawn (counts logged); from outside, interior rooms only
   through the hangar mouth; GPU timings, instance counts and screenshots (inside, and the planet through the windows)
   are in the findings.
6. The renderer gaps it meets (local lights, interior ambient) are filed in the backlog.

### SP-ship-4 (VCH-209): ships as items, saves, versions and share codes

Builds ship anchoring and saving, part records in an inventory, salvage, `Owner`, share codes, and a second version
of one part generator.

Done when:

1. A part salvaged from a generated derelict moves to the player's ship with its mesh key unchanged and the host's
   paint; the derelict becomes anchored and saves without the part.
2. Save, load, save is byte-identical with two owned ships, one of them a freighter with an edited interior.
3. With `space:wing.swept@2` registered beside `@1`, the owned ship's meshes are unchanged (same hash, FLIP 0), a new
   generated ship uses `@2`, and `@1`'s golden still passes on both platforms.
4. `ship_share` then `ship_unshare` gives the same record hash; a code that needs an absent mod fails naming the mod
   and version; code lengths for the 24 records are reported.
5. A change in the rules data (thrust per tier) changes every ship's `ShipStats` and the universe fingerprint, and no
   mesh.

### SP-ship-5 (VCH-210): a corvette you walk in while it flies and lands

Waits on the owner's answer about M ships. Builds the corvette hull and its interior (two scenes, the interior frame
following the exterior body), the ramp portal.

Done when:

1. A generated corvette with a three-room interior flies slice.AC8's route; during a 2 g burn the pilot walks from the
   cockpit to the cargo room with no visible jitter (screenshots), moves less than 1 cm relative to the floor that the
   walk does not explain, and never contacts anything but floors and doors.
2. Down the ramp onto the terrain and back up, every transfer keeps |Δv| under 1 mm/s.
3. `--replay` gives the same hash; the frame time with the interior occupied is in the findings.

## 8. What is expensive to undo

1. **The record format and part identity** (explicit per-part seeds, `id@version`, slot paths): every save, item,
   share code and multiplayer message carries them.
2. **The style split** (shape baked into parts, paint from the ship): items depend on it.
3. **Socket kinds and size classes**: every part generator and mod fits against them.
4. **Ships as frames with their own scene**: interiors, hangars, multiplayer interest and prediction rest on it.
5. **Interiors stored whole once edited**: cheap to keep, but switching to overrides later would need a migration.

## 9. Open engineering questions left to the spikes

- The socket size ladder's base (class 1 about 1 m) and the lattice size (4 m cells, 4 m decks): working defaults.
- N in best-of-N and the score's terms: tuned by eye in SP-ship-1.
- Whether the far LOD needs impostors (VCH-180) for fleets, or merged meshes suffice.
- The interior's renderer needs (local lights, ambient): measured in SP-ship-3.
- Whether a corvette's interior can follow an accelerating body smoothly (SP-ship-5), and what replaces it if not.
