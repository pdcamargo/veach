# 0127: Scatter colliders follow the simulated bodies, canonically, in the fixed step

Date: 2026-11-29

## Status

Accepted. Amends [0124](0124-scatter-as-data-in-tiers.md) decision 3 (entities on demand) for collision. Spec:
[scatter](../specs/scatter/spec.md) (`scatter.AC8`), [first slice](../specs/first-slice/spec.md) (`slice.AC14`);
backlog VCH-197.

## Context

The owner's playtest: trees have no collision, and a measurement of the playable game without it is wrong. ADR 0124
promoted `collides` instances within 30 m of a *viewer* (a `TerrainViewer`, the camera) to entities with a static
collider "where the frame has physics". In the slice that never produced a collider: the body-fixed frame has no
`PhysicsScene` (the slice makes its scenes through the physics API, on a lattice). Fixing only that would still be
wrong for a simulation:

- The camera decides, not the bodies. The chase camera is 28 m behind the craft; a craft at 100 m/s covers 30 m in
  under a third of a second, so a trunk ahead of it would be promoted late or never.
- Promotion runs in PreExtract, once a frame, after placement jobs that a windowed run collects when they finish
  (ADR 0126). Whether a trunk exists in the physics step would depend on the frame rate and on job timing: a run
  could not replay, and two machines would disagree (ADR 0043).

## Decision

1. **Probes, like the terrain's colliders.** `ScatterBodies::update_colliders(frame, physics, scene, probes)` is
   called by the game in the fixed step, before the physics step, with its bodies' positions and velocities in the
   body frame. Every `collides` instance within `radius_m` of a probe's path (from it to where its velocity takes it
   in `lookahead_s`) gets a static body in that scene; one farther than `radius_m + keep_m` from every path loses
   it. Settings: `ScatterCollision` on the body's frame entity (Scriptable; 30 m, 1 s, 10 m).
2. **Canonical.** The cells a path needs that are not placed yet are placed on the calling thread (placement is a
   pure function); new colliders are added in instance-id order; shapes come from the instance's canonical size and
   rotation and its model's first branch (a trunk capsule to `trunk_height` of the size, 0.7; a sphere for a rock).
   Nothing depends on the camera, the frame rate or job timing. Harvested instances lose theirs.
3. **The viewers' promotion stays visual where probes exist.** A frame with a `ScatterCollision` gets no colliders
   from ADR 0124's viewer promotion (its entities and models stay: they draw the near trees); a frame without one
   keeps ADR 0124's behavior.

## Consequences

- The slice's state hash includes the collider ids, and its committed replay hashes changed (the colliders are
  bodies in the surface scene, and the body ids Jolt orders contacts by moved).
- A probe near the ground costs a few cell placements when it reaches new ground (64 m cells; measured in the
  performance findings) and a model generation the first time an item variant gets a collider (VCH-196's hitch).
- Crowns and branches do not collide; trunks reach 0.7 of a tree's height, so a craft flying through a forest's
  canopy meets the trunks only.
- ADR 0126's note that a windowed recording may collide differently with a late-placed instance no longer applies
  to probe-driven colliders.
