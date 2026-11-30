# Landing on the moons (VCH-123)

[ADR 0146](../../../adr/0146-moons-are-reached-by-patched-conics-and-a-travel-drive.md),
[spec](../../../specs/moons/spec.md), [playing guide](../../../guides/playing-the-slice.md#to-the-moon-and-back).

The slice's system (seed 42, `S:1000400100008000`) gives home (b1) one solid moon, b9: airless (`space:airless`:
regolith, maria, dust highlands; craters and rilles), at s = 0.1 a radius of about 130 km, 1.16 m/s² at the ground, its
sphere of influence 3,976 km, 34,000 km from home. Its site: 35°N 60°W, 09:13 local, the sun 37° up, home 48° up.

## The demo flight (s = 0.1)

`VEACH_SLICE_AUTOPILOT=moon VEACH_SLICE_SHOTS=out veach-slice --script scripts/slice_orbit.luau --rhi metal
--headless`: from home's orbit (637 km up) the travel drive (N held) climbs away, crosses into b9's sphere of influence
25 s later at 1,560 km/s and comes down to 63 km over the moon by 40 s; the orbit drive circles the moon (316 m/s,
apoapsis and periapsis 63 km), it coasts 2 s, flies over the site holding its height, and comes down at the assist's
braking curve (the band of an airless body is 100 km × s_a = 31.6 km), hovers at 50 m, lands, and the pilot walks
8 m and digs. 10,856 steps (181 s of simulation); the same landing and dig hashes in release and debug and on replay.

| Leaving home on the travel drive | Approaching the moon (63 km up, 13.9 km/s) |
|---|---|
| ![](leaving_home.jpg) | ![](approaching.jpg) |

| In the moon's orbit | Landed |
|---|---|
| ![](moon_orbit.jpg) | ![](landed.jpg) |

| Dug in (the dust falls back on ballistic arcs) | The sun by day: black sky, stars, a hard disk |
|---|---|
| ![](dug.jpg) | ![](sun_by_day.jpg) |

`slice_moon.luau`: landed at the site, facing home, the camera raised to it (home 48° up, half lit, its clouds):

![Home in the moon's sky](home_in_the_sky.jpg)

## At s = 1

The same moon at its real size (`Slice.body = "moon"` with `scale = 1`): 339,000 km from home, 1.17 m/s², the site at
30°N 60°W with home 52° up. `moons.AC4` flies from home's orbit to a dug hole on it in 13,678 steps.

![Landed at s = 1](landed_s1.jpg)

## Findings

- **The renderer needed nothing.** The sky picks the nearest body with air, home, seen from outside: the moon's sky
  is black, the backdrop's stars and the galaxy show by day (its boost applies under a dark sky), the sun is a hard
  disk with a short glare, and home draws as its own far terrain with its clouds and air.
- **Patched conics are enough for the slice.** The handoff into the moon's frame moves the craft by the difference of
  the two bodies' poses on the rails at that tick; nothing jumps, and the physics hook answers in the moon's frames
  with the moon's pull. Coasting is two-body about whichever body holds the craft.
- **Debug runs pay for headless streaming and the ocean.** Headless runs wait for the terrain each step (ADR 0126),
  so the travel past home at hundreds of km/s costs 90 ms a step in release headless (none of it in a window), and
  in a Debug build `OceanFrames::build` draws a new sea state's visual bands almost every frame while the camera
  races over home's sea (two thirds of the main thread in Debug). The recorded moon flights take about 10 min
  (s = 0.1) under load in Debug; they are named like the other slice runs, so they get the slice runs' 1,800 s and
  stay out of the sanitizer presets.
- **The flight's height far out** is over the radius plus the relief beyond 1.5 radii (a 40-step search of the field
  a step otherwise, in a Debug build tens of milliseconds); home's runs never go that far, so their hashes held.
