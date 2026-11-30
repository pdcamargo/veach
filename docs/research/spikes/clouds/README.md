# Volumetric clouds and the aurora (VCH-186)

Date: 2026-11-29. Decisions: [ADR 0121](../../../adr/0121-volumetric-clouds-and-aurora.md); spec:
[clouds](../../../specs/clouds/spec.md); guide: [clouds](../../../guides/clouds.md).

## Question

Can the owner's flat-world clouds (formation fields, the owner's march and lighting) become clouds on spherical
planets at any scale, driven by the canonical weather, that hold up from the ground, inside, above a cloud sea, from
orbit and from far away, against Ultra Dynamic Sky's look?

## Findings

1. **The SkyFrame's planet block is enough geometry.** The Sky's flat world is a sphere under the camera there, so the
   same march serves the engine's scenes and the toolbox's planets; the clouds need the body's axes only to stay on the
   ground as it turns.
2. **Heights from the weather are above the local ground.** Read above the radius, a sea 670 m above it put every cloud
   under the water at s = 0.1. The toolbox adds the ground (or the sea) under each texel.
3. **Periodic noise shows its lattice from orbit.** A coverage field from a tiled volume printed a grid over the whole
   planet; the large-scale fields are aperiodic value noise, the periodic volumes only shape cells.
4. **One weather sample per whole-body texel aliases.** The weather's convective cells (40 km physical) are finer than a
   cube texel (300 km): single samples drew blocks from orbit; 3 × 3 samples averaged per texel draw weather systems.
5. **Canonical depths flatten cumulus.** Without convection the weather's layer is 800 m (times s_a) deep: the
   formations' 1-2 km cells became pancakes. Cumuliform columns get at least 2 km × s_a (visual tier).
6. **Thick clouds toward the sun must be dark.** The multiple-scattering forward lobe made a thick cloud next to the sun a
   white blob; fading it with optical depth leaves bright rims around darker cores.
7. **Ground and horizon light under a deck.** The ambient table's sunlit ground lit overcast bases brighter than the sky;
   the ground and horizon terms are dimmed by the cover over the point.
8. **The shadow map needs two levels.** One map sized for the view from altitude smeared cumulus shadows over kilometers;
   a near level (50 km × s_a) and a far one (the visible disk) keep them crisp near the camera (09).

## Screenshots

Release build, 1280 × 720. 01 to 09: `apps/lab` (the Sky's flat world, s_a = 1), the Clouds component's weather, 3 pm
unless said, ev100 14. 10 to 16: the planet lab, the slice's home at s = 0.1 under its canonical weather, auto-exposure.
`side_by_side.png`: Ultra Dynamic Sky's references (left) and ours (right).

| | |
|---|---|
| ![](f01_cumulus_ground.png) 01: scattered cumulus (coverage 0.45) | ![](f02_toward_sun.png) 02: toward the late sun (17:30) |
| ![](f03_sunset.png) 03: sunset (19:36) | ![](f04_overcast.png) 04: overcast stratus (0.97, kind 0.12) |
| ![](f05_before_rain.png) 05: before rain (1, precipitation 0.75) | ![](f06_storm.png) 06: a cumulonimbus (kind 1, 11 km) |
| ![](f07_cloud_sea.png) 07: above a sea of clouds, from 3.5 km | ![](f08_cloud_level.png) 08: at cloud level, 1.6 km |
| ![](f09_shadows_from_9km.png) 09: the clouds' shadows from 9 km | ![](f10_planet_cumulus_s0.1.png) 10: the planet's weather: cumulus and shadows (30° N, 0°) |
| ![](f11_planet_aurora.png) 11: the aurora (62° S, midnight; intensity 1.5, activity 0.6) | ![](f12_orbit_1600km.png) 12: the weather from 1,600 km |
| ![](f13_orbit_150km.png) 13: from 150 km | ![](f16_orbit_terminator.png) 16: from 2,500 km at dusk |
| ![](f15_far_space.png) 15: from 12,000 km | ![](side_by_side.png) the references and ours |

## Against the references

The structure matches: domed cumulus with flat bases, a sea of clouds to the horizon, decks that darken before rain,
towers, warm sunset light, a cloud layer wrapping the planet with weather systems, curtains of aurora. Ultra Dynamic Sky
is more dramatic: darker, bluer undersides against brighter tops, golden rims toward the sun, wide stratocumulus sheets,
crisper billows close by, saturated aurora. The next rounds, by eye against `side_by_side.png`:

- Contrast between lit tops and shaded bases (the multiple-scattering weight and the ambient's occlusion), golden rims.
- Detail close up: the march's half resolution and the erosion's strength on near clouds.
- Stratocumulus sheets at mid coverage (the formation threshold's spread by kind).
- A night scene with a moon in view (the moon lights clouds as the second light; not yet shot), the aurora's saturation
  under limited dark adaptation (ADR 0107's mesopic shift greys it).
- Cirrus: fibrous patches read as straight streaks seen low.

## Not yet

Rain shafts and lightning, clouds in the sea's mirror, god rays, a cloudy sky-view table, the checkerboard march, and
the maps' rebuild in the background (it is synchronous on the job system). GPU cost was not measured (looks first;
VCH-170).

## Round 2 (VCH-190)

Date: 2026-11-29. Decisions: [ADR 0123](../../../adr/0123-clouds-look-round-2.md). The dev lead's review of round 1:
pixelated patches from orbit, cartoon puffs with bright bases, flat grey decks before rain, a greyed aurora, no night
scene, rain particles unrelated to the clouds.

### What it showed

1. **The pixelated patches from orbit were the composite, not the weather.** Seen from above, clouds over the sea are
   only a few percent nearer than the sea; the composite's test (cloud distance against the scene's, with filtered
   distances that blend a cloud's with the sky's 10⁸ m) dropped them pixel by pixel. Tested by turning it off; now
   geometric (the layer's entry along the ray). Aliased weather texels added squares on top: the convective cells are
   finer than a texel; more samples per texel and a 1-2-1 smoothing removed them.
2. **Far clouds were thinner than the march's steps.** Weak, blurred cells got tops a few hundred meters up and the
   coarse steps skipped them: far columns now hold a slab as thick as their cover.
3. **Structure comes from the systems.** The canonical shields are round bumps; winding the weather about each system
   (most at the center, nothing at the rim) turns them into commas and spiral arms (01, 02); the tropical cyclone at
   26° N 20° E at s = 1 (found with `weather_systems`) reads from 1,600 km. Swirling only the noise left round blobs.
4. **Crisp masses need a threshold, not a veil.** The weather's cover is smooth; drawn as a share of the area it
   read as grey haze from orbit. Thresholding the structure by the cover keeps the mean and draws masses with edges as
   soft as the pixel does not resolve (03, 05).
5. **Bright bases came from the multiple-scattering term.** 1 / (1 + 0.08 τ) left interiors at half the tops'
   brightness; measured against UDS, our bases were 189/189/191 (sRGB) beside tops of 189, UDS's 117/135/159 beside
   200. Octaves (Wrenninge) with isotropic higher orders give blue-grey bases and bright tops, and tops seen from above
   stay white.
6. **The aurora was greyed by the display's mesopic shift** (alpha is the metered share); its luminance now rides in the
   distance texture's free channel and is subtracted from the metered share.

6. **The first version flattened the deck from above** (the coordinator's review): bisected by turning each change
   off. Neither the closure over rain nor the soft far tops nor the out-of-steps fill did it; the bounded steps did.
   Main's long empty steps land inside a cloud at a random depth, and the march then shows the light from a hundred
   meters in: the cells and their relief, and, where a step crossed a whole thin deck, a hole. Bounding every step
   found each surface exactly and showed only its sunlit skin (a flat sheet); a view extinction saturating at the
   diffusion depth gave some relief back but greyed the deck. Kept in the end: main's steps, plus one landing in the
   middle of any thin deck a step would cross (three look rounds, compared by eye with main at 5, 10, 21 and 30 km).

### Screenshots

Release build, 1280 × 720. Lab shots: the Sky's flat world (s_a = 1) with a `Clouds` component. Planet shots: the
planet lab on the slice's home, s = 0.1 or 1 as named, the canonical weather unless said. `side_by_side_r2.png`:
UDS (left) and ours (right): above the tops, the aurora, dusk, overcast, moonlit, toward the low sun.

| | |
|---|---|
| ![](r2_01_cyclone_1600km_s1.png) 01: the tropical cyclone, 1,600 km, s = 1 | ![](r2_02_frontal_low_2500km_s1.png) 02: a storm low's comma, 2,500 km, s = 1 |
| ![](r2_03_orbit_2000km_s1.png) 03: cloud masses and their shadows, 2,000 km, s = 1, 17:20 | ![](r2_04_far_space_s1.png) 04: 16,000 km, s = 1 |
| ![](r2_05_terminator_s0.1.png) 05: the terminator, 1,600 km, s = 0.1 | ![](r2_06_orbit_400km_s0.1.png) 06: 400 km, s = 0.1 |
| ![](r2_07_orbit_150km_s0.1.png) 07: 150 km, s = 0.1 | ![](r2_08_orbit_150km_s1.png) 08: 150 km, s = 1, inside the cyclone's shield |
| ![](r2_09_cloud_deck_40km_s1.png) 09: a deck from 40 km, s = 1 (was pixelated) | ![](r2_10_above_the_tops.png) 10: just above the tops, 2.2 km |
| ![](r2_11_cloud_sea.png) 11: a sea of clouds from 3.5 km | ![](r2_12_cloud_level.png) 12: at cloud level |
| ![](r2_13_shadows_from_9km.png) 13: shadows from 9 km | ![](r2_14_cumulus_ground.png) 14: cumulus from the ground |
| ![](r2_15_toward_the_low_sun.png) 15: toward the low sun, 18:48 | ![](r2_16_dusk.png) 16: dusk, 20:06 |
| ![](r2_17_overcast.png) 17: overcast | ![](r2_18_before_rain.png) 18: before rain |
| ![](r2_19_towers_anvils_rain.png) 19: cumulonimbus, anvils overhead, a rain shaft | ![](r2_20_planet_ground_s0.1.png) 20: the planet's weather from the ground, s = 0.1 |
| ![](r2_21_under_the_cyclone_s1.png) 21: under the cyclone's outer bands, s = 1 | ![](r2_22_night_moon_s0.1.png) 22: night, the moon behind a cloud (silver lining) |
| ![](r2_23_aurora_s0.1.png) 23: the aurora, 62° S | ![](side_by_side_r2.png) the references and ours |

### Against the references, still

Closer: shaded blue-grey bases under bright tops, silver linings toward the sun and the moon, layered textured
overcast, dark decks before rain, dusk silhouettes in UDS's palette, a saturated aurora with curtains and rays, and
from orbit weather systems that read like satellite views. Still short of UDS: cirrus are straight streaks; moonlit
nights read dark brown-grey where UDS is blue (the night sky and dark adaptation set most of it); the aurora is more
saturated and curtain-like than UDS's soft glow (closer to photographs, less to UDS); overcast is neutral grey without
the sun glowing through thin parts; cloud tops close by look cottony; the cyclone's arms are sheared into streaks and
it has no eye. These are round 3 (VCH-190).

### Not yet

Lightning, clouds in the sea's mirror, god rays, the maps' rebuild in the background. GPU cost was not measured (looks
first; VCH-170); the whole-body map's rebuild took 25 ms on the job system on an idle machine, 340 ms under load
(approximate).

## Round 3: the playtest's storm, the limb and forced weather

Date: 2026-11-29. Decisions: [ADR 0131](../../../adr/0131-storms-as-they-rain-forced-weather-and-the-cloud-limb.md).
The owner's playtest of the slice: a hard, solid line along the horizon climbing through 21 km at s = 0.1 and a
dotted pattern on the clouds below; "thunderstorm 10.2 mm/h" under bright cumulus and blue gaps at the storm bookmark;
no way to pick the weather.

### What it showed

1. **The line is the clouds', not the air's.** With the clouds turned off the limb fades smoothly from the horizon to
   black (measured column by column). With them, rays grazing just over the ground's horizon cross a hundred km of a
   cloud layer whose tops all stand at one height: a hard edge above the planet's rim. The aerial-perspective volume's
   cells, a screen cell wide, mixed rays that meet the ground with rays that pass over it, so those clouds were nearly
   unveiled (white). Marching the air per pixel there turns them orange and dim, as the physics says; a soft silhouette
   (a ray meets cloud the more often the lower it passes) and slabs that thin toward their tops make the rest.
2. **The dots were holes**: thin decks (a stratus 70 to 220 m deep at s = 0.1) skipped by empty strides of up to
   480 m at 24 km. With strides bounded by the thinnest cloud a column can hold, near its base, the holes and the
   dither went (tested with half strides first: gone).
3. **The storm was averaged away.** Diagnosed at the bookmark: the weather at the camera had cover 0.68, type 0.85,
   10.1 mm/h, a storm; the map texel over it (4.4 km texels, 3 × 3 samples, smoothed) cover 0.57, kind 0.6, rain
   0.23. A thunderstorm cell there is about 2.5 km wide. With the drawn cover closing over rain and the focused map
   (texels of about 440 m over the camera): cover 1.00, kind 0.93, rain 0.97.
4. **Three more things under a storm, found on the way**: the haze under an overcast scattered full sunlight (distant
   hills glowed blue under a black sky); the shadow map's 20 steps over the whole layer skipped thin raining decks
   (hard sun shadows under rain); long rays under a deck ran out of steps before meeting it (a band of clear sky
   between the hills and the overcast). And a march stopped at a tree's depth for the whole half-resolution texel
   left clear sky around every silhouette.
5. **A focused map shows what the coarse one hid.** Its wide rim texels take more samples (2 × 2 over the camera, up
   to 6 × 6 at the rim). And each low's swirl, whose turn kept steepening toward its center, wound the cover into
   tight target rings once resolved; the core now turns almost as one (the turn flat at the center).

### Screenshots

Before (the playtest's build) on the left, after on the right; 1280 × 720 halved, release, Metal, headless.

- `r3_climb_s0.1.png`: the climb at s = 0.1 looking toward the horizon: 5, 10, 21, 31 km (the top of the air), 60 km
  and one radius up (the orbit view).
- `r3_climb_chase_s0.1.png`: the same in the chase camera the owner saw (looking down): 5, 10, 21, 31 km.
- `r3_climb_s1.png`: s = 1 at 5, 15, 40, 66 and 99 km (the top of its air).
- `r3_storm.png`: the storm bookmark looking up (top) and as it starts (bottom).
- `r3_forced.png`: each forced weather at the default start: clear, partly cloudy, overcast, rain, thunderstorm, snow.
- `r3_limb.png`: the limb at 10, 21 and 31 km at s = 0.1, cropped and zoomed 2x: the hard white line, then without it.

![climb](r3_climb_s0.1.png)
![storm](r3_storm.png)
![forced](r3_forced.png)

### Still

Fewer but still some sparkles in foliage under an overcast (the composite now replaces the clear sky temporal AA
mixed into silhouettes; with temporal upsampling some leaf pixels hold sky the composite cannot tell from leaf), a storm's rain haze (the weather's visibility is not drawn), an even grey storm base, snow that builds up
over seconds, and lightning: VCH-202 and VCH-190 round 4. GPU cost not measured (looks first; VCH-170).

## The frame's order: clouds before temporal AA (VCH-203)

[ADR 0132](../../../adr/0132-clouds-and-transparents-before-temporal-aa.md). From the owner's playtest (release, a
Retina window, dynamic render scale near 75%): an outline on leaves against the clouds, the exhaust drawn behind
clouds kilometers below the craft, a blue trail behind the craft moving over clouds, rain turning sideways when the
camera swings.

### What it showed

Reproduced headless in the slice at 1920 x 1080, 75% (the slice's start), release, Metal, driven over MCP (F3 for
the weather, the look keys, take-off with boost):

- **The exhaust behind the clouds** (`po_exhaust_before.png`): at 6.9 km over cumulus 3 to 5 km below, the clouds'
  composite, after temporal AA, drew over the plume wherever the depth buffer said sky (particles write none).
- **The trail** (`po_craft_side_before.png`): moving sideways at 390 m/s over clouds, the clouds next to the craft end
  along its silhouette: the clouds' own history kept the empty texels the craft had covered (its march stops at the
  craft) and reprojected them into the uncovered side, where the 3x3 clip could not catch them (the craft's empty
  texels are in the neighborhood).
- **Leaves**: temporal AA had already mixed the clear sky into silhouettes; ADR 0131's swap patched most of it.
- **Rain** (`po_rain_turning_before.png`): turning the chase camera, the near streaks lean with its motion (tens of
  m/s around the craft against 7 m/s of fall).
- **Cloud edges** were a speckled, stepped line (`po_climb_before.png`): one marched texel per two output pixels
  composited after temporal AA, so nothing filtered them.

### After

Clouds composited into the radiance at the internal resolution before the particles and temporal AA, with their own
motion vectors; the clouds' history rejecting what the scene hid and starting fresh texels from like neighbors:

- `po_exhaust_after.png`, `po_climb_after.png`: the plume over the clouds; cloud edges smooth (a little softer: the
  march follows the render scale).
- `po_craft_side_after.png`: the clouds continue around the craft.
- `po_crowns_before.png` / `po_crowns_after.png` (still), `po_crowns_turning_after.png` (turning, 6 frames in): crowns
  against a mostly cloudy sky with no outline; turning, no speckled trail (a first version that started fresh texels
  from their one sample left one, gone with the neighbor mean).
- `po_rain_turning_after.png`: the streaks along their fall while the camera turns.

| | before | after |
|---|---|---|
| exhaust | ![](po_exhaust_before.png) | ![](po_exhaust_after.png) |
| craft moving | ![](po_craft_side_before.png) | ![](po_craft_side_after.png) |
| crowns | ![](po_crowns_before.png) | ![](po_crowns_after.png) |
| rain, turning | ![](po_rain_turning_before.png) | ![](po_rain_turning_after.png) |

GPU at the meadow under a forced mostly cloudy sky, 2560 x 1440 at 75%, release, M5 Max, median of six frames,
through `tools/scripts/bench.sh` with another engineer building (load 13 to 18: approximate):

| | before | after |
|---|---|---|
| clouds: march | 7.0 ms (8.7 in a noisier run) | 4.0 to 4.8 ms |
| clouds: resolve + composite | 0.23 ms | 0.17 ms |
| clouds: aurora share | | 0.05 ms |
| the frame | 28.8 ms | 24.7 to 27.9 ms |

The march now runs at half the internal resolution (at 75%, 56% of the rays); the shadow map (3.4 ms, every other
frame) is unchanged. The clouds golden moved by a mean FLIP of 0.02 (fresh texels start from their neighbors' mean;
regenerated on purpose, the same image by eye).

