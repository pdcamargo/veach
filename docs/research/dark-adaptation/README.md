# Dark adaptation and a tight glare: findings

VCH-165 ([spec](../../specs/dark-adaptation/spec.md), [ADR 0107](../../adr/0107-limited-dark-adaptation-and-tight-glare.md)).
The owner's decision (2026-11-28): how darkness looks is a creator setting whose default is an eye's limited
adaptation; and the glow around the sun and the moon was "a gigantic light ring". "Before" is main at `c99751d`
(full adaptation, ADR 0099's bloom), "after" the same tree with this change and the defaults (`DarkAdaptation`
limited, `Bloom { falloff = 1, source_max_stops = 8 }`). Release, Metal on the M5 Max; the slice at s = 1 (seed 42,
system `S:1000400100008000`) at 2560 x 1440 and SP-14 at 1920 x 1080, all shown at half size, each the frame after
900 (slice) or 120 (SP-14) frames of adaptation. Reproduce:

```sh
# The slice: one tour view from its start (start_tick 0: full moon; 6,000,000: crescent; 4,180,000: planetshine)
VEACH_EXPOSURE_REPORT=1 VEACH_SLICE_TOUR=10 VEACH_SLICE_SHOTS=out build/release/apps/slice/veach-slice \
  --script <slice_s1.luau with start_tick> --rhi metal --headless --frames 905            # from apps/slice
# SP-14: the cave (650), its mouth (950), the sun from orbit (1430), deep space (1940)
VEACH_DISABLE_SKY_OCCLUSION=1 VEACH_SP14=exposure VEACH_SP14_FROM=650 VEACH_SP14_HOLD=1 VEACH_SP14_SIZE=1920x1080 \
  build/release/apps/lab/veach-lab --rhi metal --headless --frames 120 --screenshot cave.png   # from apps/lab
```

`VEACH_EXPOSURE_REPORT=1` logs each frame's adapted, target and metered EV100. A camera gets the old look back with
`DarkAdaptation { mode = "full" }` and `Bloom { falloff = 0, source_max_stops = 0 }`.

## The numbers

Adapted EV100 after (before, full adaptation, is the metered value less the 1-stop compensation, or the highlight's
pull where it binds):

| View | Metered | Before | After | Darker by |
|---|---|---|---|---|
| Night side, full moon 40 degrees up (8.5 lux) | 1.39 | 0.39 | 3.43 | 3.0 stops |
| Night side, crescent (about 0.4 lux) | -3.08 | -4 | 0.50 | 4.5 (the cap) |
| Night, sun 18 degrees down, the moon in view | 1.13 | 0.13 | 3.28 | 3.1 |
| Twilight, sun 6 degrees down | 3.69 | 2.69 | 4.82 | 2.1 |
| Sunset, 300 m | 13.64 | 12.64 | 12.64 | 0 |
| Day, 200 m in haze | 14.94 | 13.94 | 13.94 | 0 |
| The moon's planet-lit side from orbit | 5.84 | 4.84 | 6.84 | 2.0 (its crescent: the highlight) |
| The moon's night ground under the planet (229 lux) | 5.19 | 4.19 | 5.71 | 1.5 |
| SP-14's cave, headlamp | 3.11 | 2.11 | 4.46 | 2.4 |
| SP-14's cave mouth | 4.02 | 5.02 | 5.02 | 0 (the highlight already pulls more) |
| SP-14, the sun from orbit | -6.48 | -4 | 0.50 | 4.5 |
| SP-14, deep space | below the meter | -4 | -4 | 0 (darkness keeps the floor) |

Mean FLIP after against before: day 0.011 and sunset 0.061 (the glare only), deep space 0.008; the night views 0.81 to
0.92, the cave 0.65, the twilight 0.68, planetshine 0.30 to 0.39, the cave mouth 0.28.

## The night side

Before, the full moon's night is a day under a blue sky with a ring of light a quarter of the frame wide around the
moon. After, a night: a dark blue sky, the moon a small bright disk with a tight glow, the ground dim and grey-green
(at about 0.3 nits the rods take a third of each pixel). Under a crescent the ground is near black and the
Milky Way shows faintly.

| | Before | After |
|---|---|---|
| Full moon | ![](night_full_moon_before.png) | ![](night_full_moon_after.png) |
| Crescent | ![](night_crescent_before.png) | ![](night_crescent_after.png) |
| Sun 18 degrees down | ![](night_sun_-18_before.png) | ![](night_sun_-18_after.png) |

## Twilight, sunset, day

At the end of civil twilight the sky goes from a bright lilac day to a dusky violet with the first stars. The sunset
and the day keep their exposure; the sun's disk loses the wide glow.

| | Before | After |
|---|---|---|
| Twilight, sun 6 degrees down | ![](twilight_sun_-6_before.png) | ![](twilight_sun_-6_after.png) |
| Sunset | ![](sunset_before.png) | ![](sunset_after.png) |
| Day | ![](day_haze_before.png) | ![](day_haze_after.png) |

The first twilight build showed the whole Milky Way here: the space backdrop's boost (ADR 0091) fades where the sky's
exposed luminance outshines it, and a darker exposure let it back in. The boost now follows the exposure full
adaptation would pick (`state[4]` carries the difference), and the backdrop then dims with the rest of the image.

## Planetshine

The slice's planetshine is strong (229 lux, 30 times the full Earth's on our Moon), so physically the dark side is a
dim grey, not black. Before, it was mid grey beside a clipped crescent, and the sun wore a halo a third of the frame
wide. After: limited adaptation counts the crescent (the brightest 0.05 % of the metered pixels; ADR 0099's 1 % never
saw it) and exposes 2 stops toward it, so the disk is a faint ashen grey and the crescent a thin bright line; the sun
is a small disk with a tight glow.

| | Before | After |
|---|---|---|
| From orbit | ![](planetshine_orbit_before.png) | ![](planetshine_orbit_after.png) |
| On the moon's night ground | ![](planetshine_ground_before.png) | ![](planetshine_ground_after.png) |

## Caves and the sun from orbit (SP-14)

The headlamp-lit cave is dark but readable: the lit back wall, the floor's spot. Its mouth reads as light, the glow
now hugging the opening (the interior keeps the exposure of before: the highlight's pull is already darker than the
curve). The sun from orbit is a small disk; SP-14's spike starfield (metered and exposed physically, unlike the
toolbox's backdrop) is lost beside it, as in a photograph. Deep space with nothing metered keeps the floor.

| | Before | After |
|---|---|---|
| Cave | ![](cave_before.png) | ![](cave_after.png) |
| Cave mouth | ![](cave_mouth_before.png) | ![](cave_mouth_after.png) |
| Sun from orbit | ![](sun_from_orbit_before.png) | ![](sun_from_orbit_after.png) |
| Deep space | ![](deep_space_sp14_before.png) | ![](deep_space_sp14_after.png) |

## The cave and the sky occlusion

The cave shots above run with `VEACH_DISABLE_SKY_OCCLUSION=1`. With the large-scale sky occlusion (ADR 0101) on, as
shipped, SP-14's chamber 20 m in meters EV100 10.2 instead of 3.1 and looks sky-lit (below, after this change): the
occlusion replaces the hidden sky with the surroundings' bounce, and the occluder here, the cave's roof, is sunlit on
top, so the chamber gets sunlit-ground bounce, while the camera's `SkyVisibility` only applies where the occlusion
fades out. Not this change's: VCH-166.

VCH-166 fixed the trace's defects behind the stripes and the roof's sunlight
([findings](../sky-occlusion/README.md#vch-166-sp-14s-cave)): the cave now meters 9.6, evenly lit. That much light is
right for a mouth 12 x 10 m (the path tracer agrees within a stop on the same cave); the dark cave above comes from
SP-14's `SkyVisibility` stand-in, and a dark cave with the occlusion on needs a narrower, deeper or bent one.

![](cave_with_sky_occlusion.png)

## The glare

ADR 0099's chain spread equal energy over every octave out to 12 % of the image height (a 1/r² glare, the eye's at
wide angles) from every pixel however bright. The display shows 16.5 stops (AgX), and the sun, clipped to the fp16
maximum at a night or space exposure, stands about 12 stops over white, so even the widest octave's share of 4 %
showed: a disk of light a fifth to a third of the frame wide. Tuned on SP-14's sun from orbit and cave mouth (falloff
0, 1, 1.5 against a source limit of none, 8 and 5 stops), then checked on the slice:

- **Falloff 1** (each octave half the glow of the one inside it, the eye's 1/r³ glare core): three quarters of the
  glow within 4 pixels of 1080. 1.5 shrank the sun to a star; 0 is the ring.
- **A source limit of 8 stops over white**: 5 shrank the sun to a point; with no limit its wider octaves still showed
  as a soft disk at falloff 1.
- The radius stays 0.12; at falloff 1 its widest octave carries under 1 % of the glow (a seventh with falloff 0).

Real-time goldens regenerated for the glare (mean FLIP against main's): cornell box (real time) 0.039, terrain
materials 0.022, bistro noon 0.019, runtime mesh (real time) 0.015, temporal AA in motion 0.015, thin triangles
0.011, space backdrop 0.011, bistro sunset 0.010, planet twilight 0.009 (s = 1) and 0.007 (s = 0.01), flight helmet
(real time) 0.008. Each is the same image with a smaller glow around its brightest areas. No golden uses auto-exposure,
so dark adaptation changes none; photo-mode goldens are untouched.

## Cost

No new pass: the curve is one thread's arithmetic in the exposure resolve, the rods' look a few ALU per pixel in the
display pass, the source limit one scale per tap in the first downsample. Single-frame timings on the shared GPU
moved within their noise (display 0.13 to 0.23 ms, exposure resolve 0.02 to 0.03 ms at 1440p either way).
