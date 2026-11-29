# 0125: Rails warp in play: a TimeWarp component, real time for the player's bodies, coasting craft on their ellipse

Date: 2026-11-29

## Status

Accepted. Implements [0047](0047-universe-clock.md)'s rails warp for single player and narrows how it is done. Spec:
[first slice](../specs/first-slice/spec.md) (`slice.AC10`); guide: [playing the slice](../guides/playing-the-slice.md).

## Context

The owner's playtest wants the game clock sped up (day and night, the weather's systems, tides, the moons) with keys,
1x to 10,000x. ADR 0047 set the policy: physics warp up to 4x, rails warp up to 100,000x with `UniverseClock.rate`,
"only while every player-controlled body is landed and at rest, docked, or coasting", stepped systems suspended and
caught up from the tick delta on exit. Until now the universe forced `rate = 1` every step ("no warp while the universe
has physics in it"), and nothing suspended or caught up anything.

What the slice has that steps: Jolt (the craft, the character, terrain colliders), particles (visual) and nothing
else. The weather, tides, sky, clouds, orbits and spins are functions of the tick (ADR 0112, 0110): they need no
catch-up at all. A craft at rest on the ground stepped at 1/60 s is the same as one suspended. A craft coasting in
orbit is not: stepped at 1/60 s while the planet and moons run 1,000 times faster, it would hang in the sky.

## Decision

1. **`space::TimeWarp`** (reflected, Scriptable, on the universe's entity next to its `UniverseClock`): `requested`
   (what the player asked), `limit` (what the game allows this step), `limited_by` (why, for a display) and `rate`
   (what the clock ran at, written by the universe). The universe advances its clock by
   `warp_rate() = min(requested, limit)` in [1, `max_warp` = 100,000] ticks per fixed step; without a `TimeWarp` it
   stays at 1, as before. `warp_step` walks the ladder 1, 10, 100, ... Reading input stays the game's job: a key
   changes `requested` in the fixed step, so recordings replay warp like any control.
2. **Physics keeps stepping at 1/60 s; nothing is suspended.** The game sets `limit` from its player's state (ADR
   0047's rule): at rest (landed, or on foot) and coasting in a bound orbit whose periapsis is above the air may warp
   to the ladder's top; anything else (the engine on, falling, an orbit that dips into the air, an escape) holds it
   at 1 and says why. A pilot on foot walks in real time while the world runs fast: the character is stepped, not
   warped; that is the one widening of 0047's "landed and at rest".
3. **A coasting craft rides its two-body ellipse.** Each warped step the game moves it `(rate − 1) / 60` s along the
   ellipse about its body (`space::propagate_two_body`: Kepler's equation through `solve_kepler`, Lagrange's f and g,
   `veach::dmath`, canonical), then the physics step adds the last 1/60 s under the gravity hook. So the craft keeps
   pace with the rails, and its orbit is the same at every warp.

## Consequences

- Rails warp works today without the sim-LOD catch-up machinery (VCH-093), because every stepped system the slice
  has is at rest, visual, or on rails while it warps. A future stepped system that must not run at 1/60 s under warp
  (a vehicle on another body, a simulated settlement) adds its own limit or its own catch-up then.
- `UniverseClock.rate` now means what 0047 said; the orrery-only path already honored it.
- Physics warp (up to 4x, several steps per frame) is still not built; flying under power is always real time.
- The game decides the limit, so another game may choose differently (warp while flying, say) without engine changes.
- A two-body ellipse ignores the moons' pull and the planet's oblateness while warping; the gravity hook adds them
  back at 1x. Above the air that error is visual-tier small over the warps a player uses.

## Alternatives considered

- **Suspend the player's physics and catch up on exit** (0047 as written): no stepped state here needs it, and a
  coasting craft would still need the same ellipse to catch up along.
- **Physics warp only (several steps per frame)**: 4x at most within the engine's 8-step cap; no use for day and
  night.
- **Warp everything including flight** (the craft at 1/60 s, the world at W): the planet would spin under a hovering
  craft in the inertial frame and the craft would hang in orbit; rejected for anything but rest and coasting.
