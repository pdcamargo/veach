# Landing on the moons

**Status:** Implemented
**Area:** space, apps
**Owner:** dev lead (the owner set the direction: fly from home orbit to a moon, land, walk and dig)

## Summary

The slice flies between home and its moons: from home's orbit the travel drive takes the craft through the moon's
sphere of influence to its orbit and over its landing site; it lands, the pilot walks and digs, as on home, at
s = 0.1 and s = 1. Gravity, local time, the bands and the readout follow the body flown over. Airless moons draw
with no air: a black sky, a hard sun, stars by day and home in the sky.

## Motivation

VCH-123 (the slice, continued): landing on the moon was the first item left out of the first slice. The universe had
given home's moons terrain, surfaces and frames since VCH-115, but the game flew over home only. ADR 0143.

## Requirements

- The body flown over MUST be the one whose sphere of influence holds the craft, among the bodies with terrain: a
  moon's sphere takes it from its planet, past 1.05 times the moon's sphere the planet takes it back. The change MUST
  happen only in free flight in the inertial frame, with the surface scene empty.
- A change of body MUST convert the craft's position and velocity in double through the two bodies' poses on the rails
  at that tick (no jump in the system frame beyond rounding), and MUST make the frames, terrain, colliders, bands, sea,
  site, gravity and local time the new body's.
- The surface scene MUST be re-anchored on the lattice point under a landing more than 4 km from its anchor (when it
  holds nothing), and on the new body's site at a change of body. A landing near its anchor MUST change nothing:
  home's committed slice hashes stay as they were.
- `TravelTarget` (Scriptable, on the craft) MUST name where travel goes: a body's name, `moon`, or empty (automatic:
  a planet's largest moon with terrain, a moon's planet). The target MUST be latched while travel is held.
- Travel (held) MUST climb out of the air at the cap, cruise toward the target's site 2 km up at
  min(cap, distance / tau_travel) under the travel limit (the thrusters' entry speed at a band's top), go around a
  body in the way, and within the target's band fly to that point under the braking curve and stop there.
- Every body with terrain MUST get its landing site at the start: the flattest daylit candidate at 20° to 40° north;
  on a moon also with its planet at least 20° up if any candidate has both.
- `Slice.body` MUST start the slice on or over that body (`moon`: home's largest moon).
- The readout MUST carry the body flown over, the gravity there, the travel target and its distance; local time, the
  sun, the altitude, the orbit (periapsis, apoapsis, circular speed) and the weather MUST be the current body's.
- An airless moon MUST draw no air of its own: the sky black, the sun hard, the stars visible by day.
- Everything simulated MUST stay canonical: a recorded moon flight replays to the same hashes on macOS and Windows.

## API sketch

```cpp
// veach/space/flight.hpp
struct TravelTarget { std::string body; };      // Scriptable, on the craft
FlightAssist::tau_travel;                        // 2.5 s; Governor::tau_travel
std::uint32_t sphere_of_influence_body(const StarSystem&, std::uint32_t current, const math::dvec3& offset,
                                       std::int64_t tick, std::span<const std::uint32_t> reachable,
                                       double exit_margin = 1.05);
math::dvec3 travel_velocity(const math::dvec3& position, const math::dvec3& aim, double cap, double tau,
                            double clear_radius, double braking = 0.0, double lag = 0.0);
double travel_limit(const Governor&, const CraftParams&, double altitude, double height, double top);
```

```lua
veach.spawn("slice"):set(c.Slice, { start = "ground", body = "moon" })   -- scripts/slice_moon.luau
craft:set(c.TravelTarget, { body = "b9" })
```

Controls: N (keyboard) or the right shoulder (gamepad) held: travel. `SliceReadout.body`, `target`,
`target_distance`, `gravity`. `VEACH_SLICE_AUTOPILOT=moon`: the demo flight to the moon.

## Acceptance criteria

- **moons.AC1** — `sphere_of_influence_body`: near home, home; inside the largest moon's sphere, the moon (home
  without the moon among the reachable bodies otherwise); from the moon, the moon until 1.05 times its sphere, then
  home; at s = 0.1 and s = 1 (`tests/space_realization_tests.cpp`).
- **moons.AC2** — `travel_velocity`: distance / tau within the cap; no faster than the braking curve; around a body in
  the way, never sinking above its clearance; nothing at the aim (`tests/space_realization_tests.cpp`).
- **moons.AC3** — The slice at s = 0.1, recorded and replayed through the engine on the null RHI: from home's orbit on
  the travel drive into the moon's sphere of influence, a circular orbit around the moon and a coast in a bound orbit
  over its ground, down onto its site (under 1.5 m/s, within 10 m), out, three digs and standing in the hole; the
  readout's body, gravity (the moon's surface gravity), local solar time and weather (vacuum) are the moon's; the
  landing and dig hashes are committed (`tests/slice_tests.cpp`).
- **moons.AC4** — The same at s = 1.
- **moons.AC5** — `slice_moon.luau` starts landed on home's largest moon, in daylight with home above the horizon;
  the scatter's loading check settles there (a body with nothing tall waits for no far canopy); home's committed
  slice hashes (`slice.AC5`, `slice.AC6`) are unchanged (`tests/slice_tests.cpp`).

## Out of scope

- Other planets and their moons: only home and its moons have terrain (the universe's rule); n-body coasting, Lagrange
  points (ADR 0143 consequences).
- Moons with air or seas of their own: none in the slice's system; the code takes them as it takes home's.
- A destination picker on screen (the travel target cycles only through `TravelTarget`).

## Open questions

None.

## Links

- ADRs: [0143](../../adr/0143-moons-are-reached-by-patched-conics-and-a-travel-drive.md), [0059](../../adr/0059-gravity-flight-travel.md), [0080](../../adr/0080-amendments-from-sp-13.md)
- Backlog: VCH-123
- Guides: [space realization](../../guides/space-realization.md), [playing the slice](../../guides/playing-the-slice.md)
