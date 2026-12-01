# Playing the slice

The first slice (`veach-slice`) is a small game on the engine and the space toolbox: a seed-generated star system,
a craft on a planet you can fly to orbit and back, a pilot who gets out, walks and digs. This guide is for playing it:
how to start it, every control, the places you can jump to, and what to look at.
Design: [first slice spec](../specs/first-slice/spec.md), [ADR 0125](../adr/0125-rails-warp-in-play.md) (time warp),
[text overlay](../specs/text-overlay/spec.md) (the readout).

![Landed at the start, with the readout](../research/spikes/slice-playtest/ground_hud.jpg)

## Start it

Build once in release (a smooth frame rate), then run it in a window. It opens at 2560 x 1440 on Metal.

```sh
cmake --preset release && cmake --build --preset release --target veach-slice
build/release/apps/slice/veach-slice --window                                     # landed, s = 0.1
build/release/apps/slice/veach-slice --window --script scripts/slice_coast.luau   # a bookmark (below)
```

A loading screen covers the start ([spec](../specs/loading-screen/spec.md)): the title, where you land, a bar and what
is still loading (the planet, the ground, trees and rocks, the clouds, the landing pad). Nothing moves behind it: the
craft is held on the spot until the ground around it is in, then the cover fades and the far ground keeps sharpening
for a few seconds. The first start of a seed builds its planet and erodes its canyon regions, and the first start at a
place works out where its ground is; both are cached under `apps/slice/.veach/cache` afterwards, so later starts are
quicker ([times per bookmark](../research/spikes/loading/README.md)). The window keeps responding the whole time; Shift+Esc
or closing the window quits. The rock, bark and leaf scans come from
`local-assets/` next to the repository; without it the ground and trees use their procedural looks.

`s` is the scale. At s = 0.1 the planet is a tenth of a real one (a 637 km radius, 31 km of air): quick to fly
around. `slice_s1_ground.luau` is the real size (6,371 km, 99 km of air).

## Controls

The readout (top left) says where you are; the lines at the bottom show the keys for what you are doing now (flying,
coasting in orbit, on foot) and, under them, what to do next. **F1** shows the full list for that mode on screen. In
the window the cursor is captured for mouse look; Esc frees it (a click in the window takes it back), Shift+Esc or Cmd+Q quits.

**Flying** (steered, the default: the mouse aims and the ship's nose follows, any attitude):

| What | Keyboard | Gamepad |
|---|---|---|
| Aim (the reticle; the nose turns toward it) | mouse | right stick |
| Throttle up / down (a lever: it stays where you leave it) | W / S | left stick up / down |
| Roll left / right | Q / E | left stick left / right |
| Slide left / right | A / D | |
| Up / down along the roof | R / F | right / left trigger |
| Drift (hold): the ship turns, the course holds | Left Ctrl | east button (B / circle) |
| Boost (hold) | Left Shift | left shoulder |
| Engine on / off (R or W also start it; it stops by itself once landed) | Space | right stick click |
| Orbit drive (hold, above the air) | O | north button (Y / triangle) |
| Travel to the moon, or home from it (hold) | N | right shoulder |
| Get out (landed) | X | south button (A / cross) |
| Time faster / slower | Up / Down arrows | d-pad up / down |

The reticle `( )` is where the nose is going, `+` where it points now, the green `-o-` where the ship is actually
moving. Hold the mouse up and the ship loops; roll with Q/E; hold Ctrl and swing the nose round to dodge while the
course holds, then release to burn the new way (the ship's side thrusters bend the course back to the nose, slowly on
a heavy ship). Below about 50 m over the ground the assist levels the ship again (it hovers and lands as before): S
brings the lever to zero and the ship stops in the air (held at zero, S backs up), F takes it down, and on the ground
the engine stops. Landed, the mouse looks around. `Slice { flight = "assist" }` (or `FlightSteer.enabled = false` on
the craft) flies the old way below.

**Flying, heading assist** (`flight = "assist"`: always level, the autopilot's):

| What | Keyboard | Gamepad |
|---|---|---|
| Engine on (hold) | Space | right trigger |
| Up / down | R / F | right stick up / down |
| Forward / back | W / S | left stick up / down |
| Slide left / right | A / D | left stick left / right |
| Turn left / right | Q / E | right stick left / right |
| Boost (hold, with the engine) | Left Shift | left shoulder |
| Orbit drive (hold, above the air) | O | north button (Y / triangle) |
| Travel to the moon, or home from it (hold) | N | right shoulder |
| Get out (landed) | X | south button (A / cross) |
| Time faster / slower | Up / Down arrows | d-pad up / down |
| Look around | mouse, or I / J / K / L | |
| Look straight again | C | right stick click |

**In orbit** (above the air with the engine off: the stick burns directly, Newtonian):

| What | Keyboard | Gamepad |
|---|---|---|
| Burn prograde / retrograde (along the nose) | W / S | left stick up / down |
| Burn radial out / in | R / F | right stick up / down |
| Burn sideways | A / D | left stick left / right |
| Turn left / right | Q / E | right stick left / right |
| Pitch the nose up / down | T / G | d-pad right / left |
| Boost the burn (hold, 4x) | Left Shift | left shoulder |
| Circular orbit drive (hold) | O | north button (Y / triangle) |
| Travel to the moon, or home from it (hold) | N | right shoulder |
| Stop and go down | Space + F | right trigger + right stick down |
| Look around the craft | mouse, or I / J / K / L | |
| Wide view of the planet | V | left stick click |
| Time faster / slower | Up / Down arrows | d-pad up / down |

**On foot** (third person: you walk where the camera looks):

| What | Keyboard | Gamepad |
|---|---|---|
| Walk forward / back | W / S | left stick up / down |
| Step left / right | A / D | left stick left / right |
| Look around (the walk follows the view) | mouse | right stick |
| Turn left / right | Q / E | right stick left / right |
| Run (hold) | Left Shift | left shoulder |
| Jump | Space | east button (B / circle) |
| Dig | G | west button (X / square) |
| Get back in (by the craft) | X | south button (A / cross) |
| Time faster / slower | Up / Down arrows | d-pad up / down |

Everywhere: F1 the controls list (view / back on the pad), F2 the readout on or off, F3 forces the weather (clear,
partly cloudy, overcast, rain, thunderstorm, snow, then the natural weather again), Esc frees the mouse, Shift+Esc quits. Landed in a ship, F4
swaps its main engines for the same nozzle a tier up (its numbers change at once: the HUD's speeds, the climb).

The craft is a generated ship (an industrial shuttle; `ship_type`, `ship_style`, `ship_seed` on `Slice` pick
another, `craft = "box"` the first slice's box): its thrusters push differently along each axis (strong forward on
its main engines, weaker sideways and down), and it settles onto the slope it lands on.

How the heading assist flies: with the engine on, the assist holds the craft still; the keys ask for a speed up, forward or
sideways, and it closes on it (it allows more speed the higher you are). Release Space and the craft falls, or
coasts in space, where the same keys burn the thrusters directly (10 m/s², 40 with the boost): W speeds up along the
orbit and raises its far side, S slows and lowers it. The pilot walks like a third-person character: W goes where
the camera looks and the pilot turns to face the way it walks; the mouse swings the camera around a point over the right shoulder (looking up, it drops behind the shoulder and tilts to the sky; a slope behind pushes it over the shoulders, never into the pilot, `CharacterControl` sets the distances). Trees, boulders
and big rocks are solid for the pilot and the craft; grass and small plants are not.

## Ground to orbit and back

1. **Take off:** hold Space and R. Add Left Shift (boost) for the climb.
2. **Leave the air:** keep climbing. Past the top of the atmosphere the cruise drive takes over and you climb much
   faster. From the ground to two and a half times the top takes about 45 s at s = 0.1 and 70 s at s = 1.
3. **Orbit:** turn (Q/E) to face where you want to go, hold O for a moment, then release O and Space. You coast in a
   circular orbit: the readout shows the orbital speed next to the circular one, and the apoapsis and periapsis (the
   highest and lowest points of the orbit). Coasting, the camera stays around the craft with the planet below; move
   the mouse to look around, V for the wide view of the whole planet. Burn with W/S (prograde, retrograde) and R/F
   (radial) to change the orbit; the readout's apoapsis and periapsis follow.
4. **Speed up time:** Up arrow, one step per press: 10x, 100x, 1,000x, 10,000x. The craft follows its orbit at that
   speed while the planet turns under it, day and night pass and the clouds move.
5. **Come down:** Down arrow back to 1x, then hold Space and F (the hint line says so in orbit). The craft drops into the air, slows at the top and
   descends; keep F held and the assist brakes near the ground by itself (about 3.5 m/s at touchdown). From orbit to
   the ground takes about 70 s at s = 0.1 and 2 minutes at s = 1. Release Space once you are down: the readout says
   "landed".
6. **Get out:** X. Walk with W/A/S/D where the camera looks (the mouse turns it), run with Shift, jump with Space;
   dig with G (three digs make a hole you can step into; more than 3 m from the last hole starts a new one). Walk back
   within about 7 m of the craft and press X to get back in.

Time warp works on the ground, on foot (you walk in real time while the world runs fast) and coasting in an orbit
above the air. While you fly under power or fall through the air it stays at 1x and the readout says why, for
example "time x1 (x1000 held: flying)"; it picks the warp up again once you land or coast in orbit.

![In orbit at s = 0.1](../research/spikes/slice-playtest/orbit_hud.jpg)

## To the moon and back

Hold N (the right shoulder on a pad), from the ground or from orbit: the craft climbs out of the air, the travel
drive takes it across (around the planet if it is in the way), into the moon's sphere of influence, and down to 2 km
over a landing site in daylight with home in the sky, where it stops. Release N and land as at home (Space and F).
The readout's BODY line says which body you are on, its gravity, and where N goes from here: on the moon, N flies
home the same way. From home's orbit to over the moon's site takes about 40 s at s = 0.1. On the moon there is no air
(no weather, no drag, dust falls straight back), gravity is about an eighth of home's (you jump higher), and the clock
on the TIME line is the moon's local time ([ADR 0146](../adr/0146-moons-are-reached-by-patched-conics-and-a-travel-drive.md), [spec](../specs/moons/spec.md)).

## Bookmarks

Each is a startup script in `apps/slice/scripts/`; run it with `--window --script scripts/<name>`. The place is
picked when it starts, from the planet and the weather at that moment, so it is the same every run.

| Script | Where you start | What to look at |
|---|---|---|
| `slice.luau` | Landed on flat land at 40°N, morning | pines, rocks and hills; take off from here |
| `slice_orbit.luau` | Coasting in orbit, one planet radius up | the planet, its clouds and seas from space (V: the wide view), the galaxy; burn with W/S, F with Space to go down |
| `slice_s1_ground.luau` | Landed at s = 1 | the real-size planet: a flatter horizon, a longer climb |
| `slice_meadow.luau` | In the equatorial grassland at a forest's edge, 10:00 local (the clock skips ahead) | dense grass under oaks and pines; hop up a few meters to see the meadows and forests |
| `slice_meadow_open.luau` | Out in the same grassland, 10:00 local | grass in patches: bare openings, short and wild, dry and lush, flowering |
| `slice_ship.luau` | Landed on flat land at 40°N in the default generated industrial shuttle | edit `ship_type` (a hauler climbs and brakes far slower, a fighter strafes and turns fast), `ship_style` and `ship_seed` in the script for another ([ships](ships.md)); F4 swaps its engines |
| `slice_alien.luau` | Home drawn in its alien palette, landed in the equatorial grassland at 10:00 local | violet and teal carpets, spiral and tendril trees, glowing pods, orange ground |
| `slice_coast.luau` | 50 m inland of the nearest shore, facing the open sea, partly cloudy with a sea breeze | one continuous beach, palms, waves and glint to the horizon; fly out over the sea |
| `slice_river.luau` | On a river's bank in home's river country, facing downstream, 12:30 local | the river winding through wooded hills to the sea, its current's ripples; fly low along it |
| `slice_lake.luau` | On a lake's shore in home's river country, 12:00 local | a lake filling a valley behind a dam, the far shore mirrored; walk down to the water |
| `slice_cave.luau` | At a cave mouth in the grassland north of the meadow, 16:00 local | an entrance pit leading into an arched passage under the hill (caves follow the ground, ADR 0152); X, then walk in |
| `slice_storm.luau` | Where rain falls hardest on land now, in daylight (a thunderstorm) | a dark storm base overhead, heavy rain around you, brighter clouds past the storm's edge |
| `slice_snow.luau` | Where snow or sleet falls on land, in daylight (the clock skips ahead a day and a half to find it) | snow-covered ground in the far north |
| `slice_canyon.luau` | In the eroded canyon country, 10:00 local (the clock skips ahead) | banded cliffs and mesas; fly low along the canyons |
| `slice_aurora.luau` | 70° on the dark pole at midnight, looking up | the aurora's green and red curtains, the stars |
| `slice_night.luau` | 40°S with the sun 25° down, looking up | the night sky, the moons when they are up |
| `slice_dusk.luau` | 40°N where the sun is setting, 3° up | low sunlight and long shadows; speed up time to see dusk |
| `slice_moon.luau` | Landed on home's largest moon, in daylight with home in the sky | no air: a black sky, a hard sun, stars by day, grey regolith; walk and dig at an eighth of home's gravity; hold N to fly home |

`foliage_meadow.luau`, `foliage_forest.luau`, `foliage_backlit.luau` and `foliage_turn.luau` are the meadow without the
HUD (facing the oaks, the forest, the sun, and turning 1.5 degrees a second) for measurements
([foliage findings](../research/spikes/foliage/README.md)). `Slice` also takes `camera_yaw` (degrees: where the camera
starts around the craft) and `camera_turn` (degrees a second it keeps turning), display only.

![Rain](../research/spikes/slice-playtest/storm.jpg)
![The coast](../research/spikes/slice-playtest/coast.jpg)
![Canyon country](../research/spikes/slice-playtest/canyon.jpg)
![The aurora](../research/spikes/slice-playtest/aurora.jpg)

## What to look at

- **Terrain:** hills and mountains; the canyon region's cliffs with their colored beds. Fly low over them.
- **Scatter:** pine and broadleaf forests, undergrowth, rocks and boulders, dense grass in the equatorial grassland
  (`slice_meadow.luau`; the default start's highlands have pines and scree, no grass), desert scrub.
- **Ocean:** from the coast bookmark, then fly out over the sea; waves follow the wind.
- **Clouds:** from below, flying up through them, and from orbit (fronts and storms over the seas).
- **Weather:** the readout's WEATHER line, and under it NEXT, the next nine hours where you are; rain or snow falls
  around you where the drawn clouds rain, and the sky over hard rain is a dark, closed base. F3 forces the weather
  (it turns over a few seconds; "(forced, F3)" on the WEATHER line), F3 past snow brings the natural weather back.
- **Day and night:** speed up time on the ground: sunset, twilight, the night sky, the aurora near the poles.
- **Moons and space:** from orbit and at night; the stars and the galaxy behind them.
- **Particles:** the engine's exhaust, speed streaks low and fast in the air, dust at touchdown, the dig's debris.

## Known limits

- The pilot is a small orange box. The ship's attitude is not physical: it turns at its thrusters' rate but never
  tumbles, and its exhaust still blows from under its belly.
- Only trunks collide, up to 0.7 of a tree's height: a craft flying through a forest's crowns meets the trunks only.
- Time warp never applies while flying under power (ADR 0125): there is no physics warp yet.
- Only home and its moons have terrain; other planets are points of light.
- Frame rates (performance passes VCH-170 and VCH-195, [findings](../research/spikes/perf/README.md)): frames blend
  between the 60 Hz simulation steps and follow the display, so orbit runs at 120 fps on a 120 Hz MacBook; on the
  ground in the Retina window, an even 60 in the forest, at the canyon and the coast, and in the meadow once the ground
  around you has streamed in (about 50 fps in its first 20 s); flying low and fast past canyon walls still stutters
  now and then.
- Render resolution ([render scale](../specs/render-scale/spec.md)): the slice shades the scene below the window's
  resolution and temporal AA upsamples it; the readout's text stays sharp. It starts at 75% and adjusts between 50%
  and 100% to keep the GPU at 15 ms a frame (60 fps with a tenth to spare); the readout's `render NN%` shows where
  it is. On a Retina screen it never goes above 75% (1.5 rendered pixels per point): the 2560 x 1440 point window is
  3024 x 1834 pixels there, and 75% of that is less than 1440p. To try a fixed scale, start it with `VEACH_RENDER_SCALE=1` (native)
  or `VEACH_RENDER_SCALE=0.75`. At 75% the finest grass and fern detail is a little softer than native.
