# 0144: Articulated parts turn at socket joints, driven by a component, visual only

Date: 2026-11-30

## Status

Accepted. Extends [0134](0134-ships-are-records-of-generated-parts-at-sockets.md) (sockets) for the owner's dragonfly
wing ([decisions](../research/ships/decisions.md)), built in VCH-211.

## Context

The owner asked for a dragonfly wing generator (several pairs of long, narrow blades on a root hub) as the first
articulated part: blades that beat or blur in a hover and fold when landed, with the same joints later carrying
landing gear, folding wings and canopies. Parts are generated canonically and drawn as flat child entities of their
assembly, one per part, at their socket's pose; records, keys, overlaps and colliders are computed from the rest pose.

## Decision

1. **A joint belongs to a socket.** `parts::Socket::joint` (`parts::Joint`): a role (what drives it: "flap", "gear",
   "canopy"), up to two axes in the socket's frame (the second applied first) and a range for each. The part fitted
   there turns through the socket's origin. A generator declares it with the socket, so it is part of the parent
   part's canonical output (its hash covers it); the assembly copies it onto the placed part.
2. **Angles are drawn state, not record state.** `AssemblyModule` gives each jointed part entity an `AssemblyJoint`
   (role, angles, limits, axes in the drawn frame, the rest rotation; a mirrored twin turns about the reflected axis
   the other way) and sets its rotation to rest x turn(axis, angle) x turn(axis2, angle2), clamped, each step. Records,
   part keys, stats, overlaps and colliders use the rest pose. `AssemblyJoint` is `DisplayOnly`: it never enters the
   replayed state hash, though it is a function of the simulation's clock, so a replay draws the same wings.
3. **A component of the vehicle drives its joints by role.** For ships, `ShipArticulation { mode: hover | flight |
   landed }` turns every "flap" joint of the ship's parts: beating in a hover (fore and aft pairs in counter phase),
   spread with a flutter in flight, folded at the second axis's limit landed. Whatever knows the state sets the mode
   (the slice from its flight state, the ship lab from a specimen's pose, a script, MCP).
4. **The dragonfly wing is two generators.** `space:wing.dragonfly@1` (a hub on a stub, blade sockets with a flap and
   a fold axis) fits wing sockets; `space:blade.dragonfly@1` (membrane in the glass material, a leading-edge spar,
   veins, a pterostigma) fits blade sockets and does not collide. `space:ornithopter` is a ship type whose wings are
   these, every part in `space:set.ornithopter`.

## Consequences

- Any assembly can articulate (a rover's arm, a base's door) with a socket joint and a component that sets angles; no
  part needs regenerating to move.
- One level of joints: a jointed part's own children do not follow it (the blades have none). Chains (a gear leg's
  knee and foot) need the children placed relative to their jointed parent; reopen then.
- Blades never collide: a hovering ornithopter's colliders are its hull, hub and pods.

## Alternatives considered

- **Joint angles in the record**: a pose is not an item's identity; every wing beat would change the record hash.
- **Skinned meshes or vertex animation**: the renderer's runtime meshes are rigid instances; moving whole parts is
  free and reads as mechanical, which a ship's parts are.
- **A blade as a section of the hub, animated in a shader**: no per-blade fold, and the joints would not serve gear
  or canopies.
