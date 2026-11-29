# Seas and tides from generation (VCH-176)

Date: 2026-11-28. Decisions: [ADR 0115](../../../adr/0115-moons-by-formation-and-seas-by-cover.md); spec:
[seas and tides](../../../specs/seas-and-tides/spec.md). Follows the water spike's findings 3 and 4
([spikes/water](../water/README.md)).

## Tides (seas.AC1)

20,000 systems of the sample universe (seed 42, habitability bias 0.5), 17,619 potentially habitable planets. The tide
is the sum of the raisers' equilibrium amplitudes (spring tides), 1.5 (m/M) R⁴/d³; a star's bulge counts only on
planets it has not locked (a locked planet's stands still).

| | 10 % | 50 % | 90 % | 99 % | max |
|---|---|---|---|---|---|
| S1 v2, planets that turn (2,857): moons and star | 0.06 m | 0.53 m | 1.5 m | 4.1 m | 8.8 m |
| S1 v2, the star alone on them | 0.03 m | 0.29 m | 1.2 m | 3.5 m | 8.8 m |
| S1 v2, impact moons alone (837 planets) | 0.22 m | 0.49 m | 1.3 m | 3.3 m | 7.9 m |
| S1 v2, planets locked to their star (14,762): moons | 0 | 0 | 0 | 0 | < 1 cm |
| S1 v1, moons, the same planets | 0 | 0 | 91 m | 739 m | 2,140 m |

29 % of the habitable planets that turn have a giant-impact moon. The large outliers are young systems (moons not yet
pushed out) and close-in planets of K and M dwarfs (the star's own tide). The slice's home keeps its moon: 0.48 % of
its mass (v1: 0.46 %), now at 53 planet radii instead of 10.5, raising 0.31 m (v1: 39 m); the star adds 0.14 m.

## Oceans (seas.AC2-AC4)

| Body | Drawn cover | Ocean | Dry basins | Sea level |
|---|---|---|---|---|
| The slice's home, temperate, s = 0.1 | 56.4 % | 55.5 % | 2.1 % | 668 m (0.35 of the relief) |
| The same body as arid (48² mask) | 9.9 % | 7.5 % | | |
| The same body as cold | (frozen) | none: ice | | |

Temperate bodies draw a third to three quarters (the mean of two uniform draws: around half is common); see the
`seas.AC2` output for eight of them (drawn 40-58 %, oceans 39-57 %). The ocean is the drawn share less the hollows cut off from the open sea, which stay
dry (ADR 0106). Arid seas are small and its many dry basins below sea level get salt pans near the level; cold seas
are flat ice at the level.

## Screenshots

Debug build, `--rhi metal --headless`, 2560 × 1440. Planet lab: `scripts/planet_lab_oceans.luau` (s = 0.1, 11:00
local time under the camera); the cold and arid views force `PlanetLab.planet_type`.

| | |
|---|---|
| ![](01_temperate_from_2000km.png) 01: the slice's home from 2,000 km: the sea surface is not drawn this far yet (the visual ocean, VCH-155), the seabed shows | ![](04_slice_home_from_orbit.png) 04: the slice's start, its craft in orbit: oceans, continents, coasts |
| ![](02_coast_from_3km.png) 02: a coast from 3 km: beaches, green lowlands, the highlands | ![](03_coast_from_400m.png) 03: the same coast from 400 m |
| ![](05_cold_frozen_seas.png) 05: the same body as a cold world: frozen seas (pale), land (palette red) | ![](06_arid_small_seas.png) 06: as an arid world: small seas (dark), salt flats ringing them and the dry basins |

## Findings

1. **The star dominates on most habitable planets, and locks most of them.** 84 % of the sample's habitable planets
   orbit M and K dwarfs close enough to be locked; their tide stands still and their impact moons are lost. The
   variable tides the owner sees are on the 16 % that turn.
2. **A fixed level is steep.** On the temperate continents 0.28 of the relief covered 37 % and 0.02 nothing;
   the slice's home needed 0.40 for 55 % before the mountain chains (ranges@2) landed and 0.35 after. Drawing the cover
   and finding the level holds the share whatever the features are.
3. **Measuring altitude from the sea** keeps coasts at the waterline on every body; the highlands' and frozen peaks'
   windows moved down by about the level (0.42 to 0.12, 0.45 to 0.18 of the relief).
4. **The arid salt flats draw rings** around the basins deeper than their window (0.03 of the relief below the level),
   whose floors keep the playa's colors; the far terrain's dithered cross-fade shows on the white salt from orbit
   (06). A flats level per basin needs drainage (VCH-155's lakes).
