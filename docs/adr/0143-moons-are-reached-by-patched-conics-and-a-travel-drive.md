# 0143: Moons are reached by patched conics between bodies with terrain and a travel drive

Date: 2026-11-30

## Status

Accepted. Amends [0059](0059-gravity-flight-travel.md) (the dominant body's gravity only: now the body whose sphere
of influence holds the craft) and [0080](0080-amendments-from-sp-13.md) decision 3 (the handoff bands are the
current body's). Spec: [moons](../specs/moons/spec.md); guides: [space realization](../guides/space-realization.md),
[playing the slice](../guides/playing-the-slice.md).

## Context

Since VCH-115 the universe gives home and each of its solid moons a terrain body, a surface, scatter (where its biomes
have any) and two frames on the rails, and the renderer draws every body. But the slice flew over home only: its
frames, terrain, colliders, bands, gravity and readout were home's, chosen once at the start, and the cruise drive's
cap (height / 7 s) made the 30,000 km to the moon at s = 0.1 a matter of steering by hand toward a dot. The owner's
direction for VCH-123: fly from home orbit to a moon, land, walk and dig there, at s = 0.1 and s = 1.

## Decision

1. **The body flown over changes at spheres of influence (patched conics).** `space::sphere_of_influence_body` names
   the body whose sphere (`RealizedBody::sphere_of_influence`, a (m / M)^0.4) holds a craft: a child of the current
   body whose sphere holds it takes it; past 1.05 times the current body's own sphere its parent does. Only bodies
   with terrain are candidates (home and its moons today). The check runs at the start of each step, only coasting
   or cruising in the inertial frame, and waits for the surface scene to be empty (colliders leave two ticks after
   the last probe), so a change never happens near the ground.
2. **A change of body is a frame handoff.** The craft moves into the new body's inertial frame at the tick boundary,
   its position and velocity converted in double through the two bodies' poses on the rails at that tick (the
   system-frame difference), its heading through both orientations. Everything the game reads from "the body"
   follows: the frames, the terrain and its collider sink, the bands (an airless body's top is 100 km × s_a), the
   sea, the site, gravity (the physics hook answers in each body's frames already), local time and the readout.
   The surface scene keeps its id: its frame becomes the new body-fixed frame and it is re-anchored on the new site's
   lattice point.
3. **The surface scene is re-anchored when a landing is far from it.** Entering the surface scene more than 4 km from
   its anchor, with nothing in it, re-anchors it on the lattice point under the craft (ADR 0077 decision 6 still
   holds: colliders stay exact). Landings near the anchor, as every committed slice run makes, are unchanged.
4. **A travel drive, held.** `TravelTarget` (Scriptable, on the craft) names where it goes: a body, `moon` or
   automatic (from a planet its largest moon with terrain, from a moon its planet); it is latched when travel is
   pressed. Under the band it climbs at the cap; above, the cruise drive flies `space::travel_velocity` toward the
   target's site 2 km up: min(cap, distance / `tau_travel`) (2.5 s, `FlightAssist::tau_travel`) under
   `space::travel_limit` (the cruise limit's law, so it still enters a band at the thrusters' entry speed), around a
   body in the way (along the great circle, never sinking); within the target's band the sticks become that velocity
   under the braking curve, and it settles over the site. Gameplay: one key (N, right shoulder) from a landed craft
   at home to over the moon's site.
5. **Sites per body at the start.** Each body with terrain gets its landing site when the slice starts, the same way
   (the flattest daylit candidate at 20° to 40° north); on a moon also with its planet at least 20° up, so the moon
   bookmark and a travel arrive in sunlight with home in the sky. `Slice.body` starts the slice on or over a moon.
6. **Far from a body, its ground is its radius plus its relief.** Beyond 1.5 radii over a body the flight's height is
   taken over the radius plus the relief instead of a 40-step search of the field each step (home's committed runs
   never go there: their hashes are unchanged).

## Consequences

- Canonical: the change of body, the conversion and the travel drive are + − × ÷ √ and `dmath` on the rails' poses,
  so a recorded moon flight replays to the same hash on every platform (`moons.AC3`, `moons.AC4`).
- Between bodies only the current body pulls (as ADR 0059 had it for one body): no three-body trajectories, no
  Lagrange points; a coast across a sphere's edge changes the central body abruptly. A real n-body coast is future
  work if a game needs it.
- Leaving a moon's sphere toward home, the automatic target flips to home; a game that wants other destinations sets
  `TravelTarget`.
- The renderer needed nothing new: on an airless moon the nearest atmosphere is home's, seen from outside, so the
  sky is black with stars, the sun hard and home with its air in the sky.
