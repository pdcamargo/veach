# 03: Ship stats and gameplay from parts

Part of the ships research ([synthesis](00-synthesis.md)). The question: how thrust, mass, handling, cargo, fuel,
power and shields come from parts in shipped games; how swapping, upgrades and parts as items work; how this feeds
Veach's `FlightAssist`; and what determinism asks of it. Decided in
[ADR 0134](../../adr/0134-ships-are-records-of-generated-parts-at-sockets.md).

## 1. Survey

### Elite Dangerous: a mass curve and rated modules

The community builders EDSY and Coriolis implement the game's formulas from its data (3P, no official page fetched):

- **Mass** is hull plus every module; unladen adds fuel capacity, laden adds cargo
  ([EDSY source](https://raw.githubusercontent.com/taleden/EDSY/master/edsy.js)).
- **Speed and agility follow the thrusters' mass curve**: with the thrusters' minimum, optimal and maximum mass and
  multipliers, `x = min(1, (max_mass - mass) / (max_mass - min_mass))`, `mul = min_mul + x^k (max_mul - min_mul)`,
  `k` chosen so the curve passes through the optimal multiplier at the optimal mass; pitch, roll and yaw use the same
  curve ([Coriolis calculations](https://raw.githubusercontent.com/EDCD/coriolis/develop/src/app/shipyard/Calculations.js);
  worked example [edomh](http://math.edomh.nl/pages/mass-curve-multiplier)). Class 3 thrusters run from 40/80/120 t at
  rating E to 60/120/180 t at A ([thruster data](https://raw.githubusercontent.com/EDCD/coriolis-data/master/modules/standard/thrusters.json)).
- **Jump range** = `(min(fuel, max_fuel_per_jump) / fuel_mul)^(1 / fuel_power) × optimal_mass / (mass + fuel)`, the
  power by drive class and the multiplier by rating ([EDSY](https://raw.githubusercontent.com/taleden/EDSY/master/edsy.js),
  [FSD data](https://raw.githubusercontent.com/EDCD/coriolis-data/master/modules/standard/frame_shift_drive.json)).
- **Power**: a plant's output by class and rating (class 4: 10.4 MW at E to 15.6 MW at A,
  [plant data](https://raw.githubusercontent.com/EDCD/coriolis-data/master/modules/standard/power_plant.json));
  modules carry priorities 1 to 5 and whole priority groups switch off when output falls short
  ([PvE guide](https://sites.google.com/view/ed-pve-combat/outfitting/power-priorities)); the distributor's pips trade
  systems, engines and weapons.
- **Engineering**: grades 1 to 5 of random rolls on top of a module ([Alioth wiki](https://wiki.alioth.net/index.php/Elite_4/Engineers)).

Lesson: a few transparent formulas over a handful of per-module numbers give deep outfitting; the formulas are
public and players optimize against them.

### Starfield: required parts, reactor class, power to systems

- The reactor's power is split among engines, three weapon groups, shields and the grav drive; less power means
  slower fire and engines (official: [Xbox Wire](https://news.xbox.com/en-us/2023/09/04/starfield-starters-space-combat-101/)).
- Heavier ships jump shorter and turn worse; jump range depends on the grav drive, fuel and mass through a "grav jump
  thrust" stat (3P: [Escapist](https://www.escapistmagazine.com/what-do-grav-drives-do-on-your-ship-in-starfield-explained/),
  [Alphr](https://www.alphr.com/starfield-how-to-build-a-ship-from-scratch/)); landing gear has a lander thrust
  (3P: [Fextralife](https://starfield.wiki.fextralife.com/Landing+Gears)).
- Eight required parts, errors that block and warnings that don't, class from the reactor (3P:
  [Shacknews](https://shacknews.com/article/136884/build-ship-starfield),
  [RPG Site](https://www.rpgsite.net/feature/14804-starfield-ship-classes-guide-class-a-b-and-c-ships-explained)).

### KSP: physics as the stat sheet

- Delta-v from Tsiolkovsky, `Isp g₀ ln(m₀ / m_f)` ([Wikipedia](https://en.wikipedia.org/wiki/Tsiolkovsky_rocket_equation));
  an engine's Isp is a curve over pressure, key 0 vacuum, key 1 sea level
  ([Steam thread](https://steamcommunity.com/app/220200/discussions/0/35220315662179531)). Thrust-to-weight, centers of
  mass, thrust and lift are the design tools (the editor overlays themselves: unverified, the KSP wiki refused).

### No Man's Sky: two answers in one game

- In the **Starship Fabricator** the purchased reactor sets the new ship's stats and class; wings and thrusters set
  only the look (official: [Orbital](https://www.nomanssky.com/orbital-update/)).
- For **corvettes**, reactors, engines and shield generators set stats and manoeuvrability, some modules are "linked
  to technology upgrades", and heavier ships handle differently (official: [Voyagers](https://www.nomanssky.com/voyagers-update/)).
- Technology installs into slots, upgrades are limited to technology slots (official: [Beyond](https://www.nomanssky.com/beyond-update/),
  [Waypoint](https://www.nomanssky.com/waypoint-update/)); class upgrades cost nanites (official:
  [Synthesis](https://www.nomanssky.com/synthesis-update/)). Adjacency and supercharged-slot bonuses: unverified.

The newer design ties stats to the visible parts.

### Block builders

- **Space Engineers**: every thruster pushes one way, so ships need thrust in all six directions;
  acceleration = thrust / mass at the center of mass; large ion thrusters 345.6 kN, ion at 20 % in an atmosphere
  ([Thruster mechanics](https://spaceengineers.wiki.gg/wiki/Thruster_mechanics),
  [comparison](https://spaceengineers.wiki.gg/wiki/Thruster_Comparison)); gyroscopes give torque and heavier grids
  need more ([Gyroscope](https://spaceengineers.wiki.gg/wiki/Gyroscope)); reactors and batteries supply power
  ([Large Reactor](https://spaceengineers.wiki.gg/wiki/Large_Reactor)).
- **Cosmoteer**: 1 kN moves 1 t at 1 m/s²; doubling mass and thrust keeps the top speed; drag caps speed at about
  120 m/s ([Thrusters](https://cosmoteer.wiki.gg/wiki/Thrusters)).

### Star Citizen

Components fit ports of one type and size (0 to 4); three small items give about one medium's output; grades A to
D and classes trade durability, output, power draw and signature (wiki: [Ship components](https://starcitizen.tools/Ship_components));
power is allocated in segments that each need coolant (official comm-link, mirrored:
[20263](https://api.star-citizen.wiki/comm-links/20263)); "as your mass goes up, your ability to rapidly change direction
goes down" (official: [Engineering: Ship Components](https://robertsspaceindustries.com/comm-link/transmission/12936-Engineering-Ship-Components-Systems)).

## 2. What the survey says

1. **Mass is the master stat.** Every game derives acceleration, agility and range from mass, so every part must
   have one and swapping anything matters.
2. **Physical formulas with game tuning on top.** `a = F/m` (Space Engineers, Cosmoteer), a mass curve with
   optimal mass (Elite), Tsiolkovsky (KSP). The formula is simple; the tuning lives in per-part numbers by class and
   rating.
3. **Size class times quality grade** is the universal item axis: Elite's class 1-8 and A-E, Star Citizen's size 0-4
   and A-D, NMS's C-S, Starfield's A-C.
4. **Looks and stats tied together read better.** NMS moved from "reactor sets everything, looks are free" to
   "modules linked to technology"; Starfield, Elite and Star Citizen tie stats to what is fitted.

## 3. Recommendation

### Physical quantities from parameters, gameplay numbers from rules

Two layers, so a rebalance never changes a ship's shape and a generator fix never changes its numbers silently:

1. **Physical quantities, from the part generator (canonical).** Each part generator returns, with its sections:
   volume and mass (sections' analytic volume times a density by region), center of mass and inertia, and the
   quantities gameplay needs by kind: nozzle exit area and thrust axis (engines), planform area and span (wings),
   frontal area, cargo volume (holds), tank volume (fuel), seat and boarding point (cockpits), contact points (gear).
   They are computed from the resolved parameters with `+ - * /`, `sqrt` and `veach::dmath` (ADR 0043), never from
   the triangles, so a mesher change cannot move them and they cost nothing to recompute.
2. **Gameplay numbers, from ship rules (data, simulation role).** A rules file maps physical quantities, part kind,
   size class and tier to stats: thrust per square meter of nozzle per tier, fuel use, cargo per cubic meter, power
   output and draw, shield strength, jump range law. It is JSON or Luau data in the universe's epoch
   ([ADR 0055](../../adr/0055-universe-identity-and-versioning.md)): changing it is a new epoch and refreshes every
   ship's numbers (a balance patch), while the part records, which pin their generator versions, keep every shape.

### The stat sheet

`ShipStats` (written by the ship module, never by hand) aggregates the parts:

| Stat | From |
|---|---|
| `mass_dry`, `mass` | sum of part masses; plus fuel and cargo loaded |
| `center_of_mass`, `inertia` | parts' masses, centers and inertias, parallel-axis sum |
| `thrust[6]` | each engine and thruster's thrust along its socket axis, summed per ship axis (+X -X +Y -Y +Z -Z) |
| `acceleration[6]` | `thrust / mass` per axis (Space Engineers' rule) |
| `angular_rate[3]` | thrusters' torque about the center of mass over inertia, capped by the rules |
| `hover_margin` | upward acceleration over the heaviest surface gravity the game allows |
| `power_output`, `power_draw` | reactors; every powered part |
| `fuel_capacity`, `fuel_per_s` | tanks; engines at full thrust |
| `jump_range` | the rules' law, by default Elite's shape: `base_range × optimal_mass / mass` |
| `cargo_volume` | holds |
| `drag_area`, `lift_area` | frontal area of the assembled ship; wings' planform |
| `shield`, `hull` | rules from shield parts and hull mass, for games that fight |

### FlightAssist from the stat sheet

The slice's `FlightAssist` holds one authority for the assist plus boost, orbit thrust, yaw rate and drag area, and
the slice uses a constant 20,000 kg box. With a `Ship`, the ship module writes the authority fields every time the
record or the load changes:

| `FlightAssist` field | Derived as |
|---|---|
| `max_acceleration` | the smallest of `acceleration` on the four lateral and vertical axes (the assist's stick authority) |
| `boost_acceleration` | `acceleration[-Z]` with the main engines (the boost) |
| `orbit_thrust` | the maneuvering thrusters' `acceleration` along the nose |
| `yaw_rate` | `angular_rate` about +Y, capped |
| `drag_area` | `drag_area` |
| the body's mass and shape | `mass`; the compound of part convex hulls (02) |

Feel parameters (`assist_tau`, `landing_tau`, `touchdown_speed`, the governor's τ and floor) stay authored on
`FlightAssist`: they are how flying feels, not what the ship can do. A game that wants hand-tuned ships leaves
`Ship.derive_flight` off and sets `FlightAssist` itself. A ship that cannot hover on the current body is flyable
in space but holds the landing assist to a controlled fall and says why (the `limited_by` pattern of ADR 0125).

### Swapping, upgrades and parts as items

- **A swap is an edit of the record**, applied in the fixed step, validated first; it rebuilds only the changed part's
  mesh, collider piece and stats. Where a game allows swaps (landed, docked, at a workshop) is a game rule.
- **An upgrade is a new part record**: a higher tier of the same generator and parameters (same shape, better numbers),
  or a different part. Tiers are integers in the record; what they mean is the rules file's.
- **A part is an item**: its record `{generator, seed, params, tier, size}` is the item's identity, so a part
  salvaged from a derelict, bought or traded fits any socket of its kind and size and looks the same wherever it
  goes (the shape language rides in its parameters, [02](02-part-grammars.md)). Inventories hold part records; how
  parts are found, priced and traded is product ([review packet](review-packet.md)).

### Determinism

- **Canonical**: the ship generator (type and seed to record), every part's sections and physical quantities, the
  validation, the stat aggregation and the rules evaluation. All CPU, all `veach::dmath` and counter hashing, with
  committed hashes checked on Windows CI. Two machines with the same record get the same stats bit for bit, so the
  server never sends stats, only the record.
- **Replay**: flight. Physics consumes the stats; record edits are commands in the fixed step, like inputs, so a
  recording replays a swap mid-run. A recording names the ship records it starts with (or their hashes plus the
  records in the save).
- **Visual**: paint, decals, wear and everything drawn. The mesher itself is canonical, as ADR 0117's is, so a disk
  cache (VCH-153) regenerates the same bits; but gameplay reads only sections, physical quantities and the collider,
  never a render mesh.
