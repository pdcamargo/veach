# SP-ship-1 findings: parts from seeds at sockets, in a ship lab (VCH-206)

What the first ship spike built and measured. Plan and criteria: [synthesis](../../ships/00-synthesis.md#sp-ship-1-vch-206-parts-from-seeds-at-sockets-in-a-ship-lab);
spec: [ships](../../../specs/ships/spec.md); guide: [ships](../../../guides/ships.md); decisions:
[ADR 0134](../../../adr/0134-ships-are-records-of-generated-parts-at-sockets.md),
[ADR 0135](../../../adr/0135-ship-parts-are-lofted-hard-surface-sections.md) and what changed in them,
[ADR 0138](../../../adr/0138-ship-parts-sp-ship-1-amendments.md).

## What exists

- `engine/parts`: superellipse profiles with chamfers and a wedge, lofted between stations (hulls, pods, wings, fins,
  nozzles, struts and greebles are all lofts), one hard-surface mesher (creases at profile corners, chamfer edges,
  pointed tips and hard stations; caps; UVs in meters; seven material regions), four LODs, convex point sets per
  section at LOD 2, sockets with mirrored twins and envelopes, assemblies with fit, symmetry, required-socket and
  overlap checks (errors with fixes, all at once), mass and inertia by the parallel-axis rule, a part cache by key.
- `ShipHull` (`engine/parts/shaders/ship_hull.slang`): panel seams with a bevel and per-panel tint from the mesher's
  UVs, chipped paint and dirt, a two-tone belly or patchwork panels, vents, nozzle heat rings, glass, glow.
- `AssemblyModule` (`engine/runtime`): `Assembly` to part and socket child entities; meshes per part, mirror, LOD and
  paint.
- `space/`: the ship record (tiers C, B, A, S, U; unique parts and sets), styles `space:style.industrial@1` and
  `space:style.sleek@1`, types shuttle, fighter, hauler and explorer, seven part generators (`hull.dart`,
  `hull.brick`, `cockpit.canopy`, `wing.swept`, `fin.blade`, `engine.nozzle`, `gear.strut`), `space:ship@1` (best of
  8), rules data with an effect hook (`space:unique.ember_drive`, `space:set.kestrel`), `Ship`, `ShipGenerate`,
  `ShipInfo`, `ShipStats`, and the MCP tools `parts_list`, `ship_generate`, `ship_validate`.
- `veach-ship-lab`: the specimens file, live rebuilds, orbit and focus, type, style and seed cycling, slot swaps and
  parameter tuning on the focused ship, views in `apps/ship-lab/scripts/shots/`.

## The criteria

| # | Criterion | Result |
|---|---|---|
| 1 | 24 ships render side by side for the owner's eye | Below; the owner's call is pending |
| 2 | Preset and record hashes committed, equal on macOS and Windows | `ships.AC1` (24 records and their parts), `ships.AC2` (7 generators); Windows: on the branch's CI |
| 3 | A mirrored pair is the exact mirror; a swap regenerates one part | `ships.AC3`: bit-exact in the root's space; 1 made, the rest cache hits |
| 4 | Size mismatch, missing cockpit, overlap give errors with fixes; the 24 give none | `ships.AC4`, `ships.AC1` |
| 5 | A moved wing keeps its mesh key and takes the host's paint | `ships.AC5` |
| 6 | Generation time per part and per ship, triangles per LOD | Below |
| 7 | `ShipGenerate` over MCP; editing the specimens file rebuilds | `ships.AC7` (the component path); checked by hand over `--mcp` (`spawn_entity` with a `ShipGenerate`: a valid explorer, 10 parts, 12,424 triangles); the lab polls the file's time every 30 frames |

## The 24 ships

Shuttles, fighters, haulers and explorers from front to back; on each row industrial (three seeds) then sleek (three
seeds). `veach-ship-lab --rhi metal --headless --frames 30 --script scripts/shots/sheet.luau`.

![The 24-ship sheet](sheet.jpg)

Close-ups, seed 1 of each (`scripts/shots/<type>_<style>.luau`):

| Industrial | Sleek |
|---|---|
| ![](shuttle_industrial.jpg) | ![](shuttle_sleek.jpg) |
| ![](fighter_industrial.jpg) | ![](fighter_sleek.jpg) |
| ![](hauler_industrial.jpg) | ![](hauler_sleek.jpg) |
| ![](explorer_industrial.jpg) | ![](explorer_sleek.jpg) |

### The look, judged against "one designed ship, not stitched together"

Two rounds. Round 1 fixed three things the first renders showed ([before](round1_before_shuttle_industrial.jpg)):
panel seams spiralled across tapering noses (the around coordinate was meters per ring; now each ring's share of the
middle ring's perimeter, ADR 0138), panels lined up like brick courses (now each row has its own panel length and
offset), and chipped paint showed bright metal that read as blue paint under the sky (now chips go to a dark primer
with a thin metal edge, and industrial wear is lower). Round 2 was framing only.

Where it stands, honestly:

- **Reads as designed**: the sleek fighters and explorers (chines, bubble canopies, thin raked wings with accent tips
  that repeat on the fins and the engine rings), the industrial fighters and haulers (chamfered faceted hulls, slab
  wings and fins with the same accent band, block nozzles, cargo pods with accent ends, hoops), and the industrial
  shuttle. The two styles are told apart at a glance in the sheet.
- **Weaker**: the sleek hauler reads as a train or a bus more than a spaceship (a long rounded box with pods); the
  dart-hulled shuttle is a stubby fish; the canopy glass reads as black more than as glass at this light; the
  industrial palette's whites and teals repeat across seeds; nothing breaks a hull's silhouette below the cockpit
  (no intakes, no stepped decks), so shapes are clean but simple next to a modeled ship.
- **Not tried yet**: the hull families per type are one or two; variety comes mostly from proportions and paint.
  More hull families (stepped, split, ring) and intakes or radiators as parts are the next lever, more than mesher
  work.

## Generation time and triangles

Debug build (the part code at -O2), M5 Max, load average 22 to 26 while other engineers built: approximate.
`VEACH_PRINT_SHIP_STATS=1 build/debug/tests/veach-tests -tc="*ships.AC8*"`.

Per part, default parameters, seed 7 (generator: sections, sockets and physics; mesher: four LODs and hulls):

| Generator | Generate ms | Mesh ms | Triangles LOD 0 / 1 / 2 / 3 |
|---|---|---|---|
| `space:hull.dart@1` | 1.6 | 9.4 | 4,896 / 2,656 / 608 / 224 |
| `space:hull.brick@1` | 4.5 | 28.3 | 4,840 / 3,192 / 1,168 / 600 |
| `space:cockpit.canopy@1` | 0.8 | 1.3 | 1,056 / 512 / 192 / 64 |
| `space:wing.swept@1` | 1.0 | 1.0 | 768 / 320 / 96 / 48 |
| `space:fin.blade@1` | 1.0 | 1.0 | 768 / 320 / 96 / 48 |
| `space:engine.nozzle@1` | 0.5 | 1.7 | 1,152 / 576 / 224 / 112 |
| `space:gear.strut@1` | 0.7 | 2.3 | 696 / 400 / 208 / 112 |

Per ship, seed 1 (record: `space:ship@1` scoring 8 candidates and assembling the best to check it; parts: making
every part of that record in a fresh cache):

| Type | Style | Record ms | Parts ms (made) | Triangles LOD 0 / 1 / 2 / 3 |
|---|---|---|---|---|
| shuttle | industrial | 73 | 69 (6) | 16,608 / 9,984 / 3,440 / 1,816 |
| shuttle | sleek | 29 | 28 (6) | 11,752 / 6,136 / 2,512 / 1,208 |
| fighter | industrial | 62 | 61 (6) | 13,968 / 8,176 / 2,512 / 1,272 |
| fighter | sleek | 21 | 19 (6) | 11,240 / 5,520 / 2,032 / 928 |
| hauler | industrial | 79 | 79 (5) | 19,872 / 12,080 / 4,240 / 2,296 |
| hauler | sleek | 43 | 41 (5) | 14,152 / 7,768 / 3,376 / 1,688 |
| explorer | industrial | 63 | 62 (6) | 15,808 / 9,224 / 2,872 / 1,488 |
| explorer | sleek | 21 | 20 (6) | 12,584 / 6,224 / 2,320 / 1,072 |

Industrial hulls cost more: boxy profiles turn their chamfers into extra crease vertices, and greebles (vents,
panels, hoops, pods) are sections of their own. The mesher's cost is `dmath::pow` per profile point per LOD; both are
far inside a loading screen, and a ship is generated once per key.

## SP-ship-2: the first step

VCH-207's first step, built on this spike:

- **`FlightAssist` from the parts** (`flight_strength`, ships.AC10): the boost is the main engines' thrust over the
  mass; the assist's authority and the orbit drive are the rules' shares of it (a quarter, a sixteenth, as the box's
  40 and 10 are of its 160 m/s²); the yaw rate grows with the assist over the length (0.45 √(a / L), 0.2 to 1.2
  rad/s); the drag area is 0.8 times the hull's frontal area. `ShipModule` writes them into the entity's
  `FlightAssist` when `Ship.derive_flight` is on; the feel fields stay. Calibrated so the types differ the way the
  research asks (thrust per m² of nozzle 1 MN at tier factor 1; fighter engines larger, hauler engines smaller, the
  brick hull denser with its cargo structure):

  | Seed 1 | Mass | Boost m/s² | Assist | Yaw rad/s | Drag m² |
  |---|---|---|---|---|---|
  | shuttle, industrial / sleek | 23.1 t / 20.2 t | 43 / 58 | 11 / 14 | 0.43 / 0.47 | 9.3 / 8.5 |
  | fighter | 11.2 t / 7.4 t | 70 / 120 | 17 / 30 | 0.51 / 0.67 | 3.5 / 2.8 |
  | hauler | 155 t / 141 t | 24 / 29 | 6 / 7 | 0.22 / 0.23 | 27 / 25 |
  | explorer | 16.0 t / 10.8 t | 60 / 96 | 15 / 24 | 0.41 / 0.52 | 4.1 / 3.3 |

  The box craft had 160 m/s² with the boost; every generated ship is slower, a hauler about a sixth of it.
- **A generated ship in the slice**: `Slice { craft = "ship", ship_type, ship_style, ship_seed }`
  (`apps/slice/scripts/slice_ship.luau`) flies a ship from `space:ship@1`: drawn by its parts, its collider the box
  around them (gear included, so it stands on its gear's feet; convex compounds are the rest of VCH-207), its mass
  and authority from its parts. `craft = "box"` is the default and what the tests fly, so the slice's committed
  hashes and goldens are unchanged; switching the default waits for the ship to fly slice.AC8's route in a test
  (VCH-207), when the hashes are regenerated on purpose.

![The industrial shuttle, seed 1, landed at the first slice's site](slice_shuttle.jpg)

## Left

- VCH-207 (SP-ship-2), the rest: thrust per axis and angular rates from thruster torque, convex hulls and compounds in
  physics with gear contacts, the ship flying slice.AC8's route within 1 % of thrust over mass, an engine swap while
  landed replayed, then the slice's default craft switched to a ship.
- The look: more hull families per type, intakes and radiators as parts, glass that reads as glass, a wider
  industrial palette (backlog VCH-212).
- Greebles as instances and a per-vertex wear channel (ADR 0138; backlog VCH-213).
- A golden image of a ship (`ShipHull` is covered by the ship lab's runs, not by a golden yet; VCH-213).
- Project overrides of `space/ships/*.json` (a project's `ships/` folder, as biomes have).
