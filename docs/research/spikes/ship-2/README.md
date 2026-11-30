# SP-ship-2 findings: stats from parts, flown in the slice (VCH-207), with looks round 2 (VCH-212) and dragonfly wings (VCH-211)

Plan and criteria: [synthesis](../../ships/00-synthesis.md#sp-ship-2-vch-207-stats-from-parts-flown-in-the-slice);
spec: [ships](../../../specs/ships/spec.md) (ships.AC10 to AC16); guide: [ships](../../../guides/ships.md); decisions:
[ADR 0143](../../../adr/0143-ship-flight-from-nozzles-and-colliders-from-hulls.md) (flight from nozzles, colliders
from hulls), [ADR 0144](../../../adr/0144-articulated-parts-turn-at-socket-joints-visual-only.md) (joints). The first
spike: [SP-ship-1](../ship-1/README.md).

## What exists

- **Nozzles in the parts**: every engine and thruster declares where it pushes, which way, with what exit area. The
  new part `space:thruster.rcs@1` (a pod with belly lift jets and nozzles up, out, fore and aft) sits in four
  sockets on every hull; `space:ship@1` sizes its lift jets for the type's thrust to weight once the ship's mass is
  known, and lengthens the gear until only the feet touch ground 5° off the floor.
- **The stat sheet**: thrust and acceleration along the six ship directions, mass, center of mass and inertia at the
  tiers, angular acceleration from the maneuvering nozzles' torque over the inertia, pitch and yaw rates through the
  rules (`boost`, `turn_k`, `turn_min`, `turn_max`, `reference_gravity`); "cannot hover" below 1.
- **Per-axis flight**: `FlightAssist::accel_*` and `pitch_rate`, the assist clamping each axis of its command, braking
  with what the lift leaves over gravity, `underpowered` in the command and the HUD when it cannot hover.
- **Colliders**: `Shape::convex_hull`, `Shape::compound`, `compound_child`, `PhysicsWorld::reshape`
  (physics.AC12); `veach::assembly_collider` (a compound of the parts' hulls whose children name their parts).
- **The slice** flies the generated industrial shuttle by default (the box with `craft = "box"`), settles onto the
  slope it lands on, frames the camera by the ship's size, and swaps its engines with F4 while landed (recorded,
  replayed).
- **Looks round 2** (VCH-212): a lifting-body hull `space:hull.wedge@1` (shuttles and haulers), nose shapes,
  intakes, keels, stepped decks, nacelles and 3-engine clusters on the dart, a hammerhead cab, bridge and radiators on
  the brick, cargo racks, glass that reads as glass, a wider industrial palette and paint mixed with the type.
- **Joints and dragonfly wings** (VCH-211): sockets with joints, `AssemblyJoint`, `ShipArticulation`;
  `space:wing.dragonfly@1` and `space:blade.dragonfly@1`, the `space:ornithopter` type in the ornithopter set.

## The criteria

| # | Criterion | Result |
|---|---|---|
| 1 | `ShipStats` hashes committed; mass the sum of parts; center and inertia within 1e-9 of an independent sum | ships.AC1 (records and parts, whose physics carries the stats' inputs) and ships.AC12 |
| 2 | A shuttle and a hauler fly slice.AC8's route at s = 0.1: acceleration per axis within 1 % of thrust over mass, the hauler slower to orbit, both land under 6 m/s, no errors | ships.AC11; numbers below |
| 3 | A landed ship rests on its gear on a 10° slope, no hull contact; it still meets slice.AC14's trunk | ships.AC13 (8 ships, 4 facings); slice.AC14 with the shuttle |
| 4 | An engine swap while landed changes `ShipStats` and `FlightAssist` on the next step and replays to the same hash every frame | ships.AC14 |
| 5 | A ship whose hover margin is below 1 gets the warning and the assist's reason | ships.AC15 |
| 6 | The slice's tests pass, hashes regenerated on purpose | slice.AC5, AC6 regenerated (the craft is now the ship); slice.AC13 and AC14 measure against the craft's own size and authority |

### How they fly (ships.AC11, s = 0.1, null RHI, whole keys)

From a still hover at 30 m, full stick along each axis; the acceleration measured from the readout's velocity over
half a second once the assist saturates (gravity added back on the vertical), against `ShipStats`:

| m/s² | right | left | up | down | forward | back |
|---|---|---|---|---|---|---|
| shuttle (industrial, seed 1), measured | 10.662 | 10.662 | 25.774 | 10.657 | 59.735 | 10.667 |
| shuttle, `ShipStats` | 10.666 | 10.666 | 25.780 | 10.666 | 59.827 | 10.666 |
| hauler (industrial, seed 1), measured | 6.634 | 6.634 | 17.261 | 6.632 | 24.223 | 6.635 |
| hauler, `ShipStats` | 6.635 | 6.635 | 17.262 | 6.635 | 24.233 | 6.635 |

Every axis within 0.16 % (the rest is the air's drag and the wind). The route:

| | climb to 2.5 x the atmosphere top (78 km) | down from orbit | fastest in the last 5 m | at the ground |
|---|---|---|---|---|
| shuttle | 59.4 s | 84.0 s | 7.4 m/s | 3.0 m/s |
| hauler | 70.3 s | 116.3 s | 6.2 m/s | 2.6 m/s |

How it feels (by the numbers; the owner plays it at the next playtest): the shuttle lifts at 2.6 g and runs forward
at 6 g on its main engines but strafes and sinks at about 1 g, so it handles like a heavy VTOL, not the box's 4 g in
every direction; the hauler lifts at 1.8 g and strafes at 0.7 g, climbs to orbit 18 % slower and takes 40 % longer
to come down, braking early. The swap (ships.AC14) moved the shuttle's forward authority from 59.8 to 65.6 m/s²
(the engines a tier up, the bells flipped) on the next step.

## The ships

The 24-ship sheet after looks round 2 (shuttles, fighters, haulers, explorers; industrial three seeds then sleek three
seeds): ![](looks_sheet.jpg)

Close-ups, seed 1 of each, front quarter, side and rear quarter:

| Industrial | Sleek |
|---|---|
| ![](looks_shuttle_industrial.jpg) | ![](looks_shuttle_sleek.jpg) |
| ![](looks_fighter_industrial.jpg) | ![](looks_fighter_sleek.jpg) |
| ![](looks_hauler_industrial.jpg) | ![](looks_hauler_sleek.jpg) |
| ![](looks_explorer_industrial.jpg) | ![](looks_explorer_sleek.jpg) |

Canopy glass: ![](looks_canopy_glass.jpg)

The look, honestly: every type in both styles now reads as a designed ship, and the 24 differ in silhouette (hull
family, nose, engine count and layout, cargo, fins) as well as in paint. Weaker: the sleek hauler is no longer a
train but is still long and low from the side; the three sleek shuttles share one silhouette family and differ mostly
in engines and fins; industrial fighters still sit close to "plane with slab wings"; the thruster pods read as round
blisters on sleek hulls; the sleek explorer is plain.

In the slice, the default shuttle landed on the first site's hillside, settled onto the slope:
![](slice_shuttle_landed.jpg)

## Dragonfly wings

The ornithopter set: hovering with the blades beating (front) and landed with them folded (back), industrial left,
sleek right: ![](ornithopter_set.jpg)

| Hovering (fore and aft pairs in counter phase) | Landed (folded back along the hull) |
|---|---|
| ![](ornithopter_hover.jpg) | ![](ornithopter_landed.jpg) |

In the slice (`scripts/slice_ornithopter.luau`), landed: ![](slice_ornithopter_landed.jpg)

The beat is 9 Hz at ±32°: at 60 frames a second it reads as a shimmer more than a blur; a motion-blurred blade
(or a blade impostor) would read better and is a renderer job. Blades never collide.

## Left

- A physical attitude (torques, tumbling after a hit) and gimballed main engines; the attitude stays kinematic with
  rates from the stats (VCH-220).
- The exhaust still blows from under the belly; it should come from the nozzles that fire (VCH-220).
- Joint chains (a jointed part's children following it) for gear legs and canopies (ADR 0144; VCH-220).
- The owner's look review of the new sheet (VCH-212).
