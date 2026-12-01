# 0148: Steered flight: any attitude, the nose turning toward a reticle, coupled or drifting

Date: 2026-12-01

## Status

Accepted. Amends [0143](0143-ship-flight-from-nozzles-and-colliders-from-hulls.md) decision 3 ("the attitude stays
kinematic" with a level heading) for the player's craft; builds on [0059](0059-gravity-flight-travel.md)'s
assisted Newtonian model, which is unchanged.

## Context

The owner's playtest (2026-11-30, VCH-229): piloting was "annoying and not fun". The craft's up followed gravity and
Q/E yawed it, so it could never loop, roll, fly inverted or turn its nose away from its course (a dodge). Wanted:
steering that eases toward the mouse, loops, rotation while keeping the course. The flight is replay tier: recordings
must stay bit-identical, and the autopilot and every recorded test fly the old model.

## Decision

1. **The attitude is a full rotation, still kinematic.** `veach::space::steer` integrates a quaternion from an angular
   velocity that eases (`turn_tau`) toward a commanded one: toward an aim reticle (a world direction kept within
   `aim_limit` of the nose, moved by the mouse or stick), at `response` per radian, each component within the
   ship's own pitch and yaw rates from its thrusters (0143); roll from Q/E. No torques, no tumbling: the physics body
   keeps its rotation locked and is set each step, as before.
2. **The assist works in the craft's own axes.** The same `fly` runs with the heading replaced by the attitude's
   axes, so the per-axis authority (0143) applies to whatever way the ship points; the landing limit brakes along
   gravity's up (`FlightState::vertical`), not the roof.
3. **Coupled flight by a throttle lever, drift on demand.** W/S move a lever; the stick's target velocity is the nose
   at the lever's share of the governor's cap, so the course follows the nose as far as the thrusters bend it.
   Drift (`FlightControls::hold`) latches the velocity and the assist holds it while the ship turns; burns add to it.
4. **Near the ground the assist levels the craft.** Under `level_height` (blending out over `level_band`) a levelling
   rate turns the roof back to the local up and the nose follows only the reticle's bearing: hover, landing and the
   slope settling are the heading assist's.
5. **A component chooses it, the old model stays.** `FlightSteer` (Scriptable) on the craft, `enabled` by default
   for the player (`Slice::flight`); the heading assist (Q/E yaw, always level) is `enabled = false`, and the slice's
   autopilot, benchmark and recorded tests fly it. The steering state enters the state hash only while steering, so
   every committed hash of the heading assist is unchanged.

## Consequences

- Loops, rolls, inverted flight and drift dodges are possible and replay exactly (ships.AC17).
- Weak side thrusters make a heavy ship slide through turns: the course follows the nose slowly. That is the parts'
  authority speaking; aerodynamic lift from wings is not modelled.
- The chase camera must follow the craft's roof in flight (it rolls with it) and level near the ground.
- **Reopen if** ships need a physical attitude (torques, tumbling after a hit), or wings should carry lift.

## Alternatives considered

- **A virtual joystick (mouse offset sets a turn rate)**: no target to ease toward; the owner asked for the nose to
  follow the mouse. Held at the reticle's limit the chosen model behaves like it anyway (a loop).
- **Replacing the heading assist outright**: every recorded hash and the autopilot would change with it, for nothing
  the player sees.
- **Rotating the velocity with the nose kinematically (arcade grip)**: snappier turns, but authority from parts would
  stop meaning anything in a turn.
