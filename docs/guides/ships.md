# Ships from generated parts

How to put a generated ship in a world, read and write ship records, steer parts and styles from data, Luau or MCP,
and iterate on ships in the ship lab. Decisions: [ADR 0134](../adr/0134-ships-are-records-of-generated-parts-at-sockets.md),
[ADR 0135](../adr/0135-ship-parts-are-lofted-hard-surface-sections.md),
[ADR 0138](../adr/0138-ship-parts-sp-ship-1-amendments.md); spec: [ships](../specs/ships/spec.md); research:
[ships](../research/ships/00-synthesis.md); findings: [SP-ship-1](../research/spikes/ship-1/README.md).

## Drawing one

Import the toolbox's ship module (it imports the engine's `AssemblyModule`) and register the part material:

```cpp
engine.import<veach::space::ShipModule>();
```

```cmake
veach_add_part_materials(my-game-lib)
veach_add_scene_shaders(my-game-lib NAMESPACE my_game_shaders)
```

Ask for a generated ship, or set a record:

```lua
local ship = veach.spawn("ship")
ship:set(c.Transform, { translation = veach.position(0, 0, 0), rotation = veach.quat.identity(), scale = vector.one })
ship:set(c.ShipGenerate, { type = "space:fighter", style = "space:style.sleek@1", seed = "7" })
-- ShipGenerate is replaced by the Ship that space:ship@1 made; edit it like any component:
local s = ship:get(c.Ship)   -- type, style, style_seed, paint, hull (JSON), slots (JSON), derive_flight
```

The module checks the record and writes `ShipInfo` (record hash, `valid`, errors with fixes, warnings, tiers, the
canonical record JSON), `ShipStats` (mass, center of mass and inertia, the main engines' thrust, acceleration per
axis, lift area, hover margin, length, what it gives `FlightAssist`, the effects applied) and an
`Assembly` whose child entities draw the parts (`AssemblyPart`: slot, generator, mesh key, mirrored) and mark the
sockets (`AssemblySocket`: slot, kind, size, filled) where a game attaches lights, particles or weapons. Ships with the
same parts share meshes; two ships differ only in paint.

Every part declares its **nozzles** (`parts::Nozzle`: where, which way it pushes, exit area, main or not): an
engine one main nozzle, a thruster pod (`space:thruster.rcs@1`) belly lift jets and nozzles up, out, fore and aft.
The stat sheet turns each into a force (the rules' thrust per m² at its tier) and sums them along the ship's six
directions (`accel_right` ... `accel_back`, thrust over mass); the maneuvering nozzles' torque about the center of
mass over the inertia gives pitch and yaw rates (`rate = turn_k √(torque / inertia)`, within the rules' limits); the
lift jets over the weight at the rules' reference gravity is the hover margin (below 1: a "cannot hover" warning).

With `Ship.derive_flight` on (the default) and a `FlightAssist` on the entity, its authority follows the parts: the
six `accel_*` fields (the assist clamps each axis of its command to them; all zero is the old single
`max_acceleration` in every direction), `max_acceleration` the weakest of right, left, up and down,
`boost_acceleration` that times the rules' `boost` (every axis scales by the same ratio with the boost held),
`orbit_thrust` the maneuvering nozzles' push along the nose (direct thrust coasting above the air), `yaw_rate`,
`pitch_rate`, and `drag_area` (the rules' drag coefficient times the hull's frontal area). Near the ground the assist
brakes a descent with at most 0.8 of what the lift leaves over gravity; a ship that cannot hover there falls under
full lift and its command says `underpowered`. The feel fields (`assist_tau`, `landing_tau`, `touchdown_speed`, the
governor) stay as set. Seed 1 at 1 g: a sleek fighter lifts 3.2 g and strafes at 27 m/s², a hauler lifts 1.8 g and
strafes at 5.5 m/s².

`Assembly` works without ships: any game registers its own part generators in `Assemblies::generators()` and sets
`Assembly { root, parts, paint, lod, colliders }` (a rover, a base module, furniture).

## The record

```json
{
  "format": 1,
  "type": "space:fighter",
  "style": { "family": "space:style.sleek@1", "seed": "77", "paint": { "accent": [0.9, 0.4, 0.1] } },
  "hull": { "generator": "space:hull.dart@1", "seed": "9481", "params": { "length_m": 12 }, "tier": "B" },
  "slots": [
    { "slot": "cockpit", "generator": "space:cockpit.canopy@1", "seed": "12", "params": {}, "tier": "A" },
    { "slot": "wing.l", "generator": "space:wing.swept@1", "seed": "4", "params": { "span_m": 6 }, "tier": "C" },
    { "slot": "wing.r", "mirror": "wing.l" },
    { "slot": "wing.l/tip", "generator": "space:fin.blade@1", "seed": "5", "params": {}, "tier": "C", "set": "space:set.kestrel" },
    { "slot": "wing.r/tip", "mirror": "wing.l/tip" },
    { "slot": "engine.main", "unique": "space:unique.ember_drive", "params": { "size": 3 } }
  ],
  "requires": [{ "mod": "space", "version": "0.1.0" }]
}
```

- Slots are paths through the socket tree: `wing.l` is a socket of the hull, `wing.l/tip` a socket of the wing.
- A socket pair is symmetric: fill one side and write `{"slot": "wing.r", "mirror": "wing.l"}` for the other.
- `params` override the generator's defaults; `size` is the part's size class and must equal its socket's
  (`space:ship@1` writes it; left out, it is the socket's).
- Tiers are `C`, `B`, `A`, `S`, or `U` for a unique part (`unique` names it; its generator, seed and parameters are
  fixed by the rules and may be left out). `set` marks a part as one of a set.
- Errors name the fix: `parts.unknown_socket`, `parts.socket_mismatch` (kind, size, or a broken pair),
  `parts.missing_part` (a required socket such as the cockpit or the main engines), `parts.part_overlap`,
  `parts.invalid_params`, `ship.invalid_record` ([errors](../reference/errors.md)).

## Types, styles and rules (data)

`space/ships/*.json`, compiled in:

| File | What |
|---|---|
| `types.json` | `space:shuttle`, `space:fighter`, `space:hauler`, `space:explorer`: hull generators, proportions of the length, engines, wing span and chord, cockpit length, cargo pods, fins, the least lift to weight (`hover_min`), the lift the thruster pods are sized for (`lift`) and their maneuvering nozzles' share of it (`rcs`) |
| `styles.json` | `space:style.industrial@1` (boxy chamfered profiles, slab wings, block nozzles, faceted canopies, dense greebles, bold satin paint (oranges, reds, olives, mints, gunmetal) with cream and dark color blocks, chipped and grimy, numbers and hazard bars) and `space:style.sleek@1` (rounded wedges, thin lens wings swept far back, chines, bell nozzles, bubble canopies, glossy metallic paint, a two-tone belly) |
| `rules.json` | thrust and mass per tier, thrust per m² of nozzle, the flight laws (`flight`: `boost`, `turn_k`, `turn_min`, `turn_max`, `drag_coefficient`, `reference_gravity`), unique parts (`space:unique.ember_drive`: thrust x1.15 and a colored trail), sets (`space:set.kestrel`: 2 parts lift +5 %, 4 parts thrust +10 %) |

A style's **shape language** (exponent, chamfer, top scale, wing profile, sweep and taper ranges, greebles, nozzle,
canopy and tip shapes) is written into each part's parameters when a ship is generated, so a part keeps its shape on
any ship; its **paint** is always the host's. Effects are `{"stat": "thrust", "mul": 1.1}` or a named hook
(`{"hook": "trail", "args": {...}}`; C++ hooks in `veach::space::effect_hooks()`).

### Paint and the hull material

A paint (`parts::Paint`, the record's `style.paint` overrides, a style's `paint` ranges and lists) is visual only:
it never changes a mesh key or a record hash. Colors are linear [r, g, b] (a linear 0.2 already reads as a light
grey in daylight: bold paint is dark and saturated in linear terms).

| Key | What |
|---|---|
| `base`, `secondary`, `accent` | the hull, its color blocks and trims, the accent parts, stripes and decals |
| `emissive`, `emissive_nits` | glowing parts, and small lit strips in a few grilles |
| `glass` | the canopy's tint; near black reads as glossy dark glass (smooth, read by its reflections) |
| `metallic`, `roughness` | the paint's finish; each panel varies its roughness a little |
| `wear`, `dirt` | 0 to 1: chips to primer and bare metal along seams and corners, scratches, a few bare brushed panels on worn hulls; grime under the hull and in seams |
| `panel_m` | panel size, 0.1 to 8 m |
| `pattern` | the secondary over the base: 0 none, 1 the belly, 2 scattered panels, 3 blocks of panels |
| `decals` | 0 to 3: how many panels carry a two-digit stencil number, a double chevron, a triangle insignia or a hazard bar (upright on flanks, read from behind on flat tops, the same way round on mirrored parts) |
| `stripes` | 0 to 3: how many panel rows carry an accent pinstripe pair |
| `livery` | 0 to 15: which panels the decals and stripes land on |

`ShipHull` (engine/parts/shaders/ship_hull.slang) draws all of this from the mesher's UVs (meters along and around
each section) and the part's own space; `parts::paint_materials` packs it into each region's material.

## Part generators

Every generator takes the shape language (`exponent`, `chamfer`, `top_scale`, `greebles`) and `size`; the
`parts_list` MCP tool lists every parameter with its range and doc.

| Generator | Fits | Main parameters |
|---|---|---|
| `space:hull.dart@1` | root | `length_m`, `width_m`, `height_m`, `nose`, `tail`, `droop`, `engines` (1, 2), `engine_radius_m`, `wing_z`, `wing_y`, `cockpit_z`, `cockpit_m`, `fins` (none, tail, twin), `spine`, `chines` |
| `space:hull.brick@1` | root | `length_m`, `width_m`, `height_m`, `cab`, `slope`, `pods`, `ribs`, `engines` (2, 4), `engine_radius_m`, `cockpit_m`, `fins` |
| `space:cockpit.canopy@1` | cockpit | `length_m`, `width_m`, `height_m`, `canopy` (bubble, faceted), `glass`, `droop` |
| `space:wing.swept@1` | wing | `span_m`, `root_chord_m`, `taper`, `sweep_deg`, `dihedral_deg`, `thickness`, `root_depth_m`, `tips` (raked, cut, pod), `accent`, `tip_size`; a `tip` socket for a fin |
| `space:fin.blade@1` | fin | as the wing, smaller |
| `space:engine.nozzle@1` | engine | `length_m`, `radius_m`, `nacelle`, `bell`, `nozzle` (bell, block), `glow` |
| `space:gear.strut@1` | gear | `length_m`, `width_m`, `foot` (pad, ski), `foot_m` |
| `space:hull.wedge@1` | root | a lifting body: a low narrow nose, a flat wedge widening to the tail, a raised cabin with a window band, 2 to 4 engines across the tail, intakes, a keel, cargo on its back or slung on its flanks (shuttles and haulers; `parts_list` lists every parameter) |
| `space:wing.dragonfly@1` | wing | `pairs`, `hub_length_m`, `hub_radius_m`, `spacing_m`, `blade_size`, `flap_up_deg`, `flap_down_deg`, `fold_deg`; jointed `blade.N` sockets |
| `space:blade.dragonfly@1` | blade | `length_m`, `chord_m`, `taper`, `sweep_deg`, `veins` |
| `space:thruster.rcs@1` | thruster | `length_m`, `height_m`, `depth_m`, `lift_m2` (the belly lift jets' area), `lift_jets` (1, 2), `rcs_m2` (each maneuvering nozzle's) |

Parts are generated in their own space: +Z out of the socket, +Y the socket's up. Hulls are the ship's space (+Y up,
-Z forward).

## In the slice

The slice flies a generated ship by default: `Slice { craft = "ship", ship_type, ship_style, ship_seed }` (the
industrial shuttle of seed 1 unless set; `apps/slice/scripts/slice_ship.luau`); `craft = "box"` is the first
slice's 20 t box. The ship is drawn by its parts; its collider is `veach::assembly_collider` (the compound of its
parts' convex hulls, each child naming its part); its mass and `FlightAssist` come from its parts. Low and slow over
the ground its up settles onto the slope under it, so it lands on all its feet (`space:ship@1` lengthens the gear
until only the feet touch ground 5° off the floor). The camera stands back by its size, the pilot gets out beside its
widest point. Landed, F4 swaps the main engines for the same nozzle a tier up with its bell flipped (a record edit in
the fixed step: the stats, the assist, the collider and the mass change for the next step, and a recording replays
it).

## Flying a ship

`FlightSteer` (Scriptable, on the craft next to `FlightAssist`; [ADR 0148](../adr/0148-steered-flight-any-attitude-toward-a-reticle.md))
is mouse-steered flight with any attitude: the mouse or the right stick moves an aim reticle (a direction in the
world, kept within `aim_limit` of the nose), and the nose turns toward it at `response` per radian, within the
ship's own `yaw_rate` and `pitch_rate` from its thrusters, easing over `turn_tau`; Q/E roll at `roll_rate` (0: twice
the yaw rate). Hold the reticle at its edge and the nose keeps coming round: loops, flying inverted. W/S move a
throttle lever and the assist flies the nose's way at that share of the governor's cap (coupled flight; at zero,
S held backs up at `reverse`); A/D slide (`roll_on_strafe`: roll), R/F push along the roof. Held, drift latches the
velocity and the assist holds it while the ship turns freely (W/S/R/F/A/D burn on it; the ship's per-axis authority
still limits everything). Under `level_height` plus `level_band` over the ground the assist levels the ship back
toward the local up (fully under `level_height`): the nose follows only the reticle's bearing, hover and landing
work as with the heading assist, and the landing limit brakes along gravity's up whatever the attitude. Landed, the
reticle is the view. `enabled = false` is the heading assist (always level, Q/E yaw), which the slice's autopilot
and benchmark fly.

The steering is canonical (`veach::space::steer`, `dmath` only): the attitude, turn rate, reticle, throttle and drift
are in the slice's state hash while steering, and a recording replays them bit for bit (ships.AC17). The slice's
chase camera follows the craft's roof (level near the ground), looks between the nose and the reticle, and stands
further back the faster it goes; the HUD draws the reticle `( )`, the nose `+` and the velocity `-o-`.
`VEACH_SLICE_DEMO=loop` flies a demonstration (lift off, climb, loop, roll, drift) from a ground start, with
`VEACH_SLICE_SHOTS=dir` taking screenshots along it.

## Articulated parts: the ornithopter

A socket can carry a **joint** (`parts::Joint`: a role, up to two axes in the socket's frame, a range for each,
[ADR 0144](../adr/0144-articulated-parts-turn-at-socket-joints-visual-only.md)). The part fitted there gets an
`AssemblyJoint` (Scriptable) on its entity: set `angle_deg` and `angle2_deg` and `AssemblyModule` turns it through
the socket, clamped. Only the drawing moves; the record, keys, stats and colliders keep the rest pose.

`space:wing.dragonfly@1` is a root hub with `pairs` blade sockets, each jointed (role `flap`: a beat about the
ship's fore-aft axis, a fold about the hub's up); `space:blade.dragonfly@1` is a long narrow blade (glass membrane,
spar, veins, pterostigma) that does not collide. `space:ornithopter` (`types.json`: `wings`, `blade_pairs`,
`blade_length`, `set`) puts a hub high on each flank with two pairs of blades, every part in `space:set.ornithopter`
(2 parts: lift area +10 %; 6: thrust +5 %). `ShipArticulation { mode = "hover" | "flight" | "landed", beat_hz,
beat_deg, fold_rate }` on the ship beats the blades in a hover (fore and aft pairs in counter phase), spreads them in
flight and folds them back along the hull landed. The slice sets it from the flight state (landed or on foot: folded;
engine on, under 25 m/s and 300 m: hover; else flight; `scripts/slice_ornithopter.luau`); the ship lab from a
specimen's `"pose"` (`ornithopter.json`, `scripts/shots/ornithopter*.luau`).

## MCP

`parts_list` (generators, parameters, types, styles), `ship_generate {type, style, seed}` (a record and its check, the
world unchanged), `ship_validate {record}` (errors, warnings, stats). To build one, `set_component` a `ShipGenerate` or
a `Ship` on an entity, then read `ShipInfo` and `AssemblyInfo`.

## The ship lab

`veach-ship-lab` (apps/ship-lab) lays out a specimens file in rows: `ships.json` (the 24-ship sheet) by default, or
`specimens/shuttles.json`, `fighters.json`, `haulers.json`, `explorers.json`. Each item is a `type`, `style`, `seed`
and `variants` for `space:ship@1`, or a whole `record`, with an optional `label`; the file also sets `gap_m`,
`row_gap_m` and the `ground` color. Save it and the rows rebuild; only changed parts regenerate.

Keys: arrows or left-drag orbit, Q/E or the wheel zoom, N/B next and previous ship, 0 the overview, L the next LOD,
R reload. On the focused ship: T next type, Y next style, S/A seed up and down, Tab next slot, X swap the slot's part
(its seed + 1), P next parameter, K/J tune it up and down by a tenth of its range. Its state is `ShipLab` (file, live,
hour, focus, lod, slot, param) and `ShipLabCamera` (yaw, pitch, distance); `ShipLabReadout` reports the focus, the
selected slot and parameter and the triangles drawn. Views for screenshots are in `apps/ship-lab/scripts/shots/`:

```sh
build/debug/apps/ship-lab/veach-ship-lab --rhi metal --headless --frames 30 --script scripts/shots/sheet.luau --screenshot sheet.png
```

## Adding a part generator

A generator is a `veach::parts::Generator`: an id with a version (`mygame:wing.delta@1`), what it fits, its
`ParamSpec`s (checked and described for you), and `generate(resolved, seed)` returning sections (lofts of superellipse
profiles at stations), sockets and physical quantities, canonically (only `+ - * /`, `sqrt`, `floor`,
`veach::dmath` and `veach::hash`). Register it before entities ask for it:

```cpp
veach::services(world).get<veach::Assemblies>().generators().add(my_generator);
```

Commit a hash of its default part in a test (as tests/ship_tests.cpp does) so Windows CI checks it. Changing what a
version generates breaks every saved ship that uses it: bump the version instead.
