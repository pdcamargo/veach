# 0143: Ship flight from nozzles: authority per axis, thruster pods, colliders from the parts' hulls

Date: 2026-11-30

## Status

Accepted. Builds on [0134](0134-ships-are-records-of-generated-parts-at-sockets.md) decisions 7 and 8 (stats from
physical quantities through rules; `FlightAssist` derived) and [0135](0135-ship-parts-are-lofted-hard-surface-sections.md)
(a convex hull per section), as SP-ship-2 (VCH-207) built and measured them.

## Context

SP-ship-1 derived `FlightAssist` from the main engines alone: the boost was their thrust over the mass, the assist a
fixed quarter of it in every direction, the yaw rate a law of that over the length, the collider a box. VCH-207 asks
for thrust per axis and turn rates from thruster torque, a collider from the parts with gear contacts, a ship that
lands on a slope on its gear, an engine swap while landed that replays exactly, and a generated ship as the slice's
default craft. Nothing in the parts said where a ship could push sideways or up, and the slice's craft has a
kinematic attitude (rotation locked, set from its heading each step).

## Decision

1. **Parts declare nozzles.** `parts::Physical::nozzles` lists each nozzle's origin, push direction, exit area and
   whether it is a main engine's. The stat sheet turns each into a force (rules: thrust per m² at the tier's factor;
   thrust effects scale the main engines) and sums them along the six ship directions (`ShipAxis`); thrust over mass
   per axis is what the assist has. Mass, center of mass and inertia come from the parts at their tiers' mass factors
   (`parts::aggregate` with a scale per part). The maneuvering nozzles' torque about the center of mass over the
   inertia, the weaker sense, is the angular acceleration per axis; the rules turn it into a rate
   (`turn_k √α` within `[turn_min, turn_max]`). Main engines are fixed along the nose: they never steer.
2. **Maneuvering thrusters are parts.** `space:thruster.rcs@1` is a pod with belly lift jets and nozzles up, out (two)
   fore and aft. Every hull has four `thruster` sockets (a fore and an aft mirrored pair). `space:ship@1` sizes the
   lift jets after choosing a candidate so the ship lifts the type's thrust to weight (`types.json` `lift`), and
   each maneuvering nozzle at a share of a pod's lift (`rcs`). What holds a ship up is visible and swappable; a weak
   pod is a "cannot hover" warning.
3. **The assist's authority is per axis.** `FlightAssist` carries `accel_right` ... `accel_back` (all zero: the old
   single authority, so the box craft flies as before) and `pitch_rate`. `fly` clamps each axis of its command, in the
   heading's frame, to them; the boost multiplies every axis by `boost_acceleration / max_acceleration` (rules:
   `boost`, every nozzle in overdrive). Near the ground it brakes with at most 0.8 of what the lift leaves over
   gravity (and enters from cruise at that), so a heavy ship's landing curve is one it can fly; when the lift is below
   gravity the command says `underpowered` and the readout says why it falls. The attitude stays kinematic.
4. **Colliders are the compound of the parts' hulls.** `engine/physics` gains `Shape::convex_hull`,
   `Shape::compound` (with `compound_child` naming the child a contact touched) and `PhysicsWorld::reshape` (new
   shape and mass, pose and velocity kept). `veach::assembly_collider` (engine/runtime) builds an assembly's compound
   centered on its hulls' box and maps children to parts, so a contact names a gear leg; any assembly gets one.
5. **A landed ship settles onto the slope.** Low and slow over the ground, the slice's craft up blends from gravity's
   to the ground's normal under its footprint, so it stands on all its feet on a hillside. `space:ship@1` lengthens
   the gear until only the feet touch ground tilted 5° from the ship's floor (bumps and what the settling leaves),
   not the full slope: legs stay short.
6. **A part swap is a record edit in the fixed step.** The slice's F4, read in the fixed step and recorded like any
   input, edits the record (the main engines a tier up, the bell flipped), re-checks it, reshapes the body and writes
   the new `ShipStats` and `FlightAssist` for the next step; the state hash includes the record's hash.
7. **The ship generators are amended in place while nothing pins them.** No save, item or share code holds a
   `@1` part yet (pre-release, SP-ship-4 builds those), so SP-ship-2 and the looks round change `@1` outputs and
   regenerate the committed hashes on purpose; from the first saved ship on, a changed output is a new version
   (0134 decision 6).

## Consequences

- Swapping a thruster pod or an engine changes how the ship flies on each axis, its turn rates and whether it
  hovers; designers balance with rules data (`thrust_per_m2`, tiers, `boost`, the turn law) without touching shapes.
- The assist is the same canonical function for the box and ships; the box's bits are unchanged when its per-axis
  fields are zero.
- A ship with a tall or long overhang settles on a slope instead of growing stilts; ships on bumpy ground can still
  touch a pod if the bump exceeds what 5° covers.
- **Reopen if** ships need a physical attitude (torques, tumbling after a collision), gimballed main engines, or
  hover on bodies whose gravity is far above the reference 9.81 m/s² (the lift sizing then belongs per body).

## Alternatives considered

- **RCS implicit in the hull** (authority from the hull's size): nothing to swap, nothing to see; parts as items
  lose a whole class.
- **Main engines vectored for lift**: one engine set would do both jobs, but a ship would need its nose up to climb
  and the slice's level, heading-driven flight would have to change with it.
- **A level landed ship with gear for 12° in any direction**: measured in this spike: legs grew to stilts under every
  winged ship (a wing tip 5 m out needs a meter more leg); it read badly in the lab.
- **A box collider**: lands on its corners, not its feet, and collides with trees and rocks where the ship has no
  hull.
