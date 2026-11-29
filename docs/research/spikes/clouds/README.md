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
