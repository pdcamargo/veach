# Moonlight and planetshine: findings

VCH-157 and VCH-150 ([spec](../../specs/reflected-light/spec.md), [ADR 0102](../../adr/0102-reflected-light.md)).
Every image is the slice at s = 1 (seed 42, system `S:1000400100008000`), release, Metal on the M5 Max, 2560 x 1440
(shown at half size), auto-exposure; "before" is the same tour view built from main before this change. Reproduce:

```sh
# start_tick 0: the moon nearly full from the planet (phase angle 17 degrees); 6,000,000: a crescent (131 degrees,
# 17 % lit); 4,180,000: nearly new (167 degrees), so the planet seen from the moon is nearly full.
VEACH_SLICE_TOUR=10 VEACH_SLICE_SHOTS=out veach-slice --script <slice_s1.luau with start_tick> --rhi metal \
  --headless --frames 4000
```

## The numbers

The slice's moon is big and close (1,254 km at 66,000 km, R/d = 1/53; the sun gives 131,800 lux): full, it gives its
planet 8.5 lux, 40 times our Moon's 0.21; the full planet (albedo 0.28 with its air) gives the moon 229 lux.

| | Albedo | R/d | Full (lux) |
|---|---|---|---|
| Our Moon on Earth | 0.12 | 1/221 | 0.21 |
| The Earth on the Moon | 0.30 | 1/60 | 7.1 |
| The slice's moon on its planet | 0.27 (B1 Bond) | 1/53 | 8.5 |
| The slice's planet on its moon | 0.28 (`planet_albedo`) | 1/10.3 | 229 |

## The full moon from the night side (VCH-150)

Before, the sun light was what reached the camera, none on the night side, so the full moon was a black disc in
front of the stars. After, its sun is evaluated at the moon: a bright disc, its glow, the moonlit sky. Crops at full
resolution:

| Before | After |
|---|---|
| ![](moon_from_night_side_before.png) | ![](moon_from_night_side_after.png) |

## Moonlight on the night side

The night side 100 m over the ground, the moon 40 degrees up (full) or 25 degrees up with the sun 25 degrees down
(crescent). Before: black ground, black sky, stars. After: the ground lit from the moon's direction, the sky blue with
scattered moonlight (its stars dimmed by it), the moon blown out as the sun is in a day image. Auto-exposure adapts
to it (moonlit ground of albedo 0.3 is about 0.8 nits under the full moon, EV100 2.6), so the image reads like dusk: see the decision below.

| | Before | After |
|---|---|---|
| Full | ![](night_full_moon_before.png) | ![](night_full_moon_after.png) |
| Crescent | ![](night_crescent_before.png) | ![](night_crescent_after.png) |

## Planetshine on the moon

From four moon radii, between the planet and the moon's night side, the moon nearly new seen from the planet (so the
planet nearly full seen from the moon), the sun beside it. Before: a black disc with a lit rim. After:
the dark side lit by the planet, exposed for it, the sunlit crescent clipped as in a photograph of earthshine.

| Before | After |
|---|---|
| ![](planetshine_orbit_before.png) | ![](planetshine_orbit_after.png) |

On the moon's ground, its night side, the planet 25 degrees up behind the camera: lit by the planet alone.

| Before | After |
|---|---|
| ![](planetshine_ground_before.png) | ![](planetshine_ground_after.png) |

## Shadows from reflected light: tried, left out

The first build handed the sun's cascades to the brightest light at the camera, which at night is the moon and on the
moon's night side the planet. On the moon's ground everything was black but the far horizon: the planet's own
terrain chunks, between its light and the moon, were drawn as casters and flattened onto the cascades' near plane.
A cascade would need its caster range to end at the reflecting body's surface; reflected light now casts no shadow map
(ADR 0102 decision 6, `[reflected.AC6]`).

## GPU cost

No new pass. The shade pass carries the work: per lit point and per tagged light, one transmittance read, one disk
test against the planet and, for a sun, one per occluder, all without trigonometry. Release, `VEACH_GPU_TIMINGS`
medians over 120 frames after 400, 2560 x 1440, the GPU shared with other work, so each figure is a range over
runs:

| View | Shade before (ms) | Shade after (ms) | Note |
|---|---|---|---|
| Night side under the full moon (view 10) | 0.70 to 0.90 | 0.91 to 1.0 | moonlight, the moon in the sky's tables |
| Day, 200 m over the ground (view 2) | 1.24 to 1.89 | 1.76 to 2.29 | the sun per receiver; no reflected light by day |
| Planetshine from orbit (view 11) | 0.35 to 0.42 | 0.49 to 0.63 | a small moon on screen |
| The moon's night ground (view 12) | 1.12 to 1.48 | 1.87 to 2.67 | a full screen of lit ground (black before) |

The sky view and aerial perspective did not move (0.05 to 0.19 ms either way). By day the shade pass costs 0.25 to
0.45 ms more on a screen of terrain, and it is not the work: compiling the per-receiver code out brings it back to the
build before, while leaving it in but never running it (a condition false at run time) costs the same as running it.
The light loop is where the shading kernel's register pressure peaks, so the extra temporaries lower its occupancy.
A first version with the sky's exact disk-overlap test (asin, acos, sin) and dynamic indices into the sky's arrays
cost 0.5 to 0.8 ms; the shipped one uses linear disk fractions, a polynomial acos and constant indices. At night the
sun's shadow maps are not drawn (it is below the horizon at the camera), which saves more than this costs.

## Decisions to confirm

- **Night exposure.** Auto-exposure (ADR 0082) brings a moonlit night up to a dusk-like image, as a long exposure
  would; the eye sees it darker and bluer. A low-light exposure bias (night stays a few stops under mid grey) would be
  a look decision, not physics. Recommendation: keep the physical adaptation until the toolbox's look pass, then
  decide with the owner on side-by-side images.
- **The moon's albedo.** Its light uses B1's Bond albedo (0.27) while its regolith renders near 0.12, so it lights its
  planet about twice as brightly as its look implies; one source for both is a VCH-157 follow-up.
