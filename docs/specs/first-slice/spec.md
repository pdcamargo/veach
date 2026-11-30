# The first slice: the realization layer and the slice app

**Status:** Implemented
**Area:** space, apps
**Owner:** dev lead (the done criterion is the owner's, VCH-091)

## Summary

A universe seed and the creator's scale settings become a star system to fly in: `space/`'s realization layer runs
the generation stages, applies the scale factors and builds the system as reference frames on rails, with an
atmosphere and a voxel terrain per body, gravity, the handoff bands and the travel governor. `veach-slice`, the first
app shaped like a game, spawns a craft in orbit of the generated planet, flies it down without a loading screen,
lands, lets the pilot out and digs a hole, with the same code at s = 0.01 and s = 1. ([ADR 0049](../../adr/0049-scale-model.md),
[0059](../../adr/0059-gravity-flight-travel.md), [0080](../../adr/0080-amendments-from-sp-13.md),
[0088](../../adr/0088-the-realization-layer-and-the-first-slice.md))

## Motivation

VCH-091 (SP-15) is the milestone the research phase pointed at: "A seed-generated star system with a rotating, tilted
planet seen from orbit, an atmosphere from its composition and the correct local time where you stand; done when you
fly down with no loading screen, land and dig a hole, with the same code at s = 0.01 and s = 1 switched by
configuration." Its parts exist on their own: frames (VCH-111), procgen (VCH-112), physics (VCH-113), voxel terrain
(VCH-114), SP-04's orbits, SP-05's stages, SP-10's atmosphere, SP-14's exposure and starfield. VCH-115 assembles them.
Backlog: VCH-115, VCH-091.

## Requirements

**Realization (`veach::space::realize`, `space/include/veach/space/realization.hpp`)**

- MUST take a `UniverseConfig` (seed, system address, s_p, s_o, the atmosphere and relief exponents, gravity and day
  multipliers, habitability bias) and refuse out-of-range settings with `universe.settings_invalid` (s_p in
  [0.01, 1], s_o in [s_p, 1], [ADR 0068](../../adr/0068-amendments-from-sp-05.md)) and a bad address with
  `universe.system_invalid`.
- MUST run the stages G0, S1, B1 and `space:body.atmosphere` on `veach::procgen`'s stage runtime with no scale input,
  so their record hashes are the same at every s (ADR 0049), and apply the scale only afterwards: radii and moon
  orbits × s_p, planet orbits and the star × s_o, atmosphere heights × s_a = s_p^0.5 (coefficients × 1/s_a), relief ×
  s_p^0.5, every GM = g R², periods from those GMs, sidereal days physical (a tidally locked body's day is its
  orbit).
- MUST build the system as an orbit tree (`space::System`, ADR 0048) and check each day length (ADR 0049's 30 % warn
  and 70 % refuse ratios).
- MUST derive each body's atmosphere record from its composition (`space::atmosphere_from`), and each solid body's
  terrain density from a field program with the planetary band in planet meters and the meter band unscaled.
- MUST be canonical (`+ − × ÷ √`, `veach::dmath`, hash streams) wherever it feeds simulation.

**The universe in a world (`veach::space::UniverseModule`, `universe.hpp`)**

- MUST realize the system when a `Universe` component is set (from a startup script or MCP), once; a later set with
  other settings is `universe.settings_invalid` and changes nothing (scale is genesis, ADR 0055).
- MUST build a frame tree: an inertial system frame; per body an inertial center frame on rails and a rotating,
  radial-up body-fixed child with its spin and axial tilt; and write every frame's pose for the end of each fixed step
  in PostSimulation from the int64 tick (ADR 0085 rules 4 and 5), advancing a `UniverseClock` one tick per step.
- MUST answer the physics gravity hook for both frames of every body with that body's g R² (ADR 0059's dominant
  body).
- MUST give the home planet and its moons a voxel `TerrainBody` in their body-fixed frames (TerrainModule streams and
  draws them).
- MUST give the renderer the sky of the nearest body with an atmosphere (`ResolvedSky::planet`), the star from the
  orbit tree at its physical illuminance (illuminance uses physical distance, ADR 0049), through the atmosphere's
  transmittance as the directional light, the starfield and auto-exposure (ADR 0063, 0082).

**Flight policy (`space/include/veach/space/flight.hpp`)**

- MUST cap speed with ADR 0059's governor, `max(v_floor, d / τ)`, τ = 5 s near bodies and 7 s in cruise, v_floor =
  100 m/s, d the height above the ground, identical at every scale.
- MUST hand off frames and scenes at ADR 0080's bands: body-fixed below the atmosphere top (100 km × s_a for airless
  bodies), inertial above 1.1 × it; the surface physics scene below 500 m above the ground, free flight above 750 m;
  and slow a craft entering the surface scene to at most 150 m/s (no continuous collision detection yet).
- MUST fly the assisted Newtonian model (stick input becomes a target velocity within the cap, the thrusters close on
  it within 40 m/s² and counter gravity) below the atmosphere top, and a kinematic cruise drive above it whose limit
  falls to the speed the thrusters can brake from over the atmosphere's depth (ADR 0088).
- MUST take the craft's horizontal axes from its own parallel-transported heading, never from north or the spin axis
  (the seams sweep's 0/0 at the pole).

**The slice (`apps/slice`, `veach-slice`)**

- MUST spawn a craft in a circular orbit one radius above a landing site on the home planet, chosen as the flattest
  of a fixed set of candidate points that have the sun at least 20° up at the start (any, if none has), in the
  planet's inertial frame.
- MUST read every control from analog actions and buttons in the fixed step, so `--record` and `--replay` repeat a
  run exactly; MUST stream nothing during the flight that the simulation waits for (no loading screen).
- MUST let the pilot get out of the landed craft as a character in the surface scene, walk with a transported
  heading, and dig with brush ops whose colliders are swapped under the pilot (ADR 0077's install at t + 2).
- MUST publish a `SliceReadout` (mode, frame, scene, altitude, height, speed, cap, local solar time and the sun's
  elevation where the subject is, latitude, longitude, scale, the canonical state hash) every step and log it.
- MUST switch scale by configuration only: `scripts/slice_s0.01.luau`, `scripts/slice_orbit.luau` (0.1) and
  `scripts/slice_s1.luau` differ in the `scale` they set.

**Playable (VCH-193, the owner's playtest; [guide](../../guides/playing-the-slice.md))**

- MUST start where `Slice` says: `start` "orbit" (the tests' default) or "ground" (landed, engine off;
  `scripts/slice.luau`, the playtest's default); `site` "auto" (the tests'), "near", "coast", "rain", "snow",
  "canyon" or "aurora", with `latitude`, `longitude` and `local_time` (the longitude moves to where that is the
  solar time). The bookmark scripts `scripts/slice_*.luau` use them.
- MUST let a player with whole keys (and a gamepad) take off, climb out of the atmosphere, enter orbit and come back
  down and land at s = 0.1 and s = 1: the craft's `FlightAssist` component (space, Scriptable) holds the tunables;
  a boost (`boost_acceleration`, held) for the climb, an orbit drive (held above the atmosphere: the cruise drive
  flies a circular orbit's speed along the heading, release to coast) and a landing limit near the ground (a full
  stick down asks for at most min(√(2 a h) − a τ, h / `landing_tau`), at least `touchdown_speed`). The limit changed
  the autopilot's descent, so the committed hashes were regenerated on purpose.
- MUST let the pilot get back into the landed craft with the exit button within the craft's `Boardable` reach; the
  controls and the camera hand over both ways.

**Controls by mode (VCH-199, after the playtest)**

- On foot MUST be a standard third-person character (`space::walk`, `CharacterControl` on the pilot, Scriptable):
  W/S and A/D (the left stick) walk along and across the camera's heading, the pilot turning to face where it
  walks; the mouse (and Q/E, the right stick) turn the view around it, which the walk follows, so the view's heading
  is canonical state read in the fixed step (`Controls::look`, the mouse's x quantized); Shift runs, Space (the
  pad's east button) jumps from the ground. In a window the cursor is captured for mouse look.
- Coasting above the atmosphere top with the engine off, the flight controls MUST work as direct thrust
  (`FlightAssist::orbit_thrust`: the box's 10 m/s², a ship's maneuvering thrusters along its nose; the boost
  `boost_acceleration / max_acceleration` times it): W/S prograde and retrograde along the nose, R/F
  radial out and in, A/D sideways, Q/E turn, T/G pitch the nose (the assist levels it again once the engine or the
  air takes over); a burn holds the warp at 1. Space and F (the engine with the stick down) still descend. The
  camera orbits the craft there (mouse look); V shows the wide view of the planet.
- The bottom hint and the F1 list MUST show the controls of the current mode (on foot, in orbit, flying).

**Collisions with the scatter (VCH-199, [scatter](../scatter/spec.md))**

- The craft and the pilot MUST collide with trunks, boulders and large rocks (the biomes' `collides` items) in the
  surface scene, at every scale: each step their positions and velocities are probes of
  `ScatterBodies::update_colliders` on the body's frame (`ScatterCollision`: 30 m around each probe's path over the
  next second), so a craft at 100 m/s meets a trunk promoted 100 m ahead. Grass and small plants never collide.
  A craft still for a second with the engine off counts as landed on a boulder too (less than 8 m over the ground).

- MUST speed up the game clock with keys on the ladder 1, 10, 100, 1,000, 10,000 ([ADR 0125](../../adr/0125-rails-warp-in-play.md)):
  `TimeWarp` on the universe; the slice allows it at rest (landed, or settled in the surface scene with the engine
  off), on foot and coasting in a bound orbit above the air (on rails), holds it at 1 otherwise and says why.
- MUST let the player look around the subject (mouse, I/J/K/L; C resets; display only) and keep the chase camera out
  of the ground (pulled in along its line to the subject, then lifted).
- Bookmarks that need a time of day at a fixed place (the canyon at 10:00) or weather that falls later (snow, rain)
  skip the universe clock forward before the first step (ADR 0047's skip).
- MUST show a readout on screen ([text overlay](../text-overlay/spec.md)): altitude above the sea and the ground,
  surface and orbital speed (with the circular speed, apoapsis and periapsis), the mode, local solar time and the
  sun, the warp, the weather where the subject is (condition, temperature, wind, rain rate), the scale and the frame
  time; a one-line controls hint and a next-step hint; F1 the full controls list, F2 hides the readout; Esc quits.

## API sketch

```lua
-- scripts/slice_s0.01.luau
veach.spawn("universe"):set(c.Universe, { seed = "42", system = "S:1000400100008000", scale = 0.01, start_tick = 0 })
```

```cpp
auto system = veach::space::realize({.seed = 42, .system = address, .scale = 0.01});  // Result<StarSystem>
const veach::space::RealizedBody& home = *system->home();
auto density = veach::space::terrain_density(*system, home);

auto& universe = veach::services(world).get<veach::space::UniverseWorld>();
veach::Entity planet = universe.fixed_frame(home.index);       // the body-fixed frame entity
auto sun = universe.local_sun(home.index, position, universe.tick());   // local solar time, sun elevation

veach::space::FlightCommand cmd = veach::space::fly(governor, params, controls, state, top);
```

```sh
build/debug/apps/slice/veach-slice --script scripts/slice_s0.01.luau --window             # fly it yourself
VEACH_SLICE_AUTOPILOT=1 VEACH_SLICE_SHOTS=out veach-slice --script scripts/slice_s1.luau --rhi metal --headless \
  --frames 20000                                                                           # the demo, screenshots
```

## Acceptance criteria

- **slice.AC1** — The stage hashes (G0, S1, B1, atmosphere) of the slice's system are the committed values at
  s = 1, 0.1 and 0.01; radii, GMs, relief, atmosphere tops and orbital periods follow ADR 0049's rules between them;
  days don't scale.
- **slice.AC2** — The home planet is solid, rotates, is tilted (38.6°), passes the day-length check, has a temperate
  N2/O2 atmosphere from the atmosphere stage with the √s top, and a moon.
- **slice.AC3** — Local solar time is 12:00 at the subsolar point and advances with the spin and the orbit; the
  slice's readout reports it where the pilot is.
- **slice.AC4** — The governor and the handoff bands are the same in meters at both scales; a heading carried over
  the pole stays continuous; out-of-range settings are refused with the fix.
- **slice.AC5** — Through the engine on the null RHI, with gamepad events recorded by `--record`: from orbit through
  the cruise drive, the atmosphere-top handoff and the surface scene, a hover at 50 m and a landing near the site,
  at s = 0.01 and s = 1; `--replay` repeats it to the same state hash every frame; the landing hashes are committed.
- **slice.AC6** — In the same runs the pilot gets out, digs three times and stands more than 2 m below the undug
  ground; the final hashes are committed.
- **slice.AC7** — Screenshots of both scales (orbit, descent, near the ground, landed, the hole) and frame times at
  1440p on the M5 Max are in [docs/research/spikes/sp-15](../../research/spikes/sp-15-first-slice.md).
- **slice.AC8** — Through the engine on the null RHI, with whole-key controls only, at s = 0.1 and s = 1: landed at
  the start, a boosted climb into the cruise drive and the inertial frame, the orbit drive into a circular orbit
  (orbital speed within 2 % of the circular one, periapsis above the air), then full stick down to a landing that
  is under 10 m/s in the last 5 m and under 6 m/s at the ground, landed again; no error logged.
- **slice.AC9** — In the same runs the pilot gets out, gets back in with the same button, gets out, walks 14 m away
  where the button does nothing, walks back and gets in, and the craft takes off again.
- **slice.AC10** — The warp ladder and rate (`warp_step`, `warp_rate`); landed, four rungs up advance 10,000 ticks a
  step and the engine holds it at 1 ("flying"); in orbit at 100x the craft rides its ellipse (periapsis kept within
  1 %); `propagate_two_body` is periodic, keeps energy and angular momentum, and its bits are committed.
- **slice.AC11** — The readout and the hints are `ScreenText` blocks (`hud`, `hud_hint`, `hud_help`): landed, the
  readout says so; F1 shows the controls list in place of the hint and hides it again; screenshots of the readout
  from the ground and from orbit are in the [guide](../../guides/playing-the-slice.md).

- **slice.AC12** — On foot at s = 0.1 through the engine on the null RHI: D walks at 5 m/s across the view with the
  pilot turned 90° to face it, A and S likewise, E for a second turns the view 1.5 rad and W then walks along it,
  Shift runs over 9 m/s, a jump leaves the ground by more than 0.5 m and lands; the hint and F1 list are the on-foot
  ones.
- **slice.AC13** — Coasting in orbit at s = 0.1: the camera is 35 m from the craft (2.6 lengths and 8 m for a craft
  longer than 10 m) and V swaps in the wide view; W for a second adds the craft's orbit thrust in orbital speed (mode
  `thrust`) and raises the apoapsis, S takes it back, Shift with W adds half a second of it times the boost ratio; R
  raises the vertical speed, Q turns the heading by the craft's yaw rate in a second, T pitches the nose by its pitch
  rate and W then climbs; Space and F take the craft down in the cruise drive with the nose levelled; the hint and F1 list
  are the orbit ones.
- **slice.AC14** — At s = 0.1 the pilot walking at a tree (one whose way does not pass the craft) stops at its bark and walks through it with
  `ScatterCollision.enabled` off; the craft flown at a tall tree at up to 85 m/s has its trunk's collider 60 m ahead
  of it or more, meets it and never passes through it.
- **slice.AC15** — At s = 0.1 the pilot walking at the nearest boulder of 2 m or more stops at it or climbs onto it,
  never closer than 0.3 of its size to its center, and walks into it with `ScatterCollision.enabled` off
  ([ADR 0141](../../adr/0141-scatter-footing-and-rock-colliders.md)).

Tests: `[slice.AC1]` to `[slice.AC4]` in `tests/space_realization_tests.cpp`, `[slice.AC5] [slice.AC6]` and
`[slice.AC8]` to `[slice.AC15]` in `tests/slice_tests.cpp` (one case per scale), `[slice.AC10]`'s warp and
two-body cases in `tests/space_tests.cpp`, all in `veach-tests`.

## Out of scope

- Other bodies than home and its moons drawn (they are frames on rails with no terrain), the moon as a landing
  target: follow-ups in the backlog (VCH-123).
- Entry heating (ADR 0059). Drag against the canonical wind is modeled since VCH-154
  ([weather](../weather/spec.md)); the assist closes on its target against it.
- SOI handoffs between bodies (gravity answers per body frame); physics warp (several steps per frame); rails warp
  while flying under power.
- universe.json (ADR 0055): the `Universe` component stands in for the genesis file.
- Measurements on M1 and M3 Pro hardware (SP-21, VCH-097).

## Open questions

None.

## Links

- ADRs: [0049](../../adr/0049-scale-model.md), [0059](../../adr/0059-gravity-flight-travel.md),
  [0080](../../adr/0080-amendments-from-sp-13.md), [0085](../../adr/0085-amendments-from-vch-111.md),
  [0088](../../adr/0088-the-realization-layer-and-the-first-slice.md)
- Backlog: VCH-115, VCH-091
- Findings: [SP-15](../../research/spikes/sp-15-first-slice.md)
- Guides: [the space toolbox](../../guides/space-realization.md)
