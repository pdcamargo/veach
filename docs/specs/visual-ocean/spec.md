# The visual ocean: shading, the shore, foam, detail where it is seen

**Status:** Implemented (phase 5 and the shore of phase 9 of the [plan](../../research/water-sky-weather-study.md#8-phased-plan-for-vch-154-and-vch-155); underwater is phase 6)
**Area:** render, water, space, runtime
**Owner:** dev lead

## Summary

What the sea looks like on top of the canonical waves ([water](../water/spec.md)): physically based water that reflects
the sky and the sun, shows what is under it through absorbing, scattering water whose color comes from where it is,
foams where waves fold and break, and meets the land without a line: depth fade, surf that follows the depth contours,
swash running up the beach and back, wet sand. Only what can be seen is drawn. Decisions:
[ADR 0116](../../adr/0116-visual-ocean.md), amended by [ADR 0120](../../adr/0120-ocean-look-amendments.md) (round 2:
the glint, ripples, whitecaps, the refracted path, caustics).

## Motivation

The first surface (ADR 0110) was a placeholder: a hard coastline, no beach, no foam, dead water. The owner's bar
(2026-11-28, Unreal's water as the reference): a very good transition between land and water, no straight lines, waves
going back and forth on beaches with foam, no dead water, the water's color from its surroundings; optimized, no detail
players cannot see; and the drawn surface never disagrees with the one ships float on (VCH-155).

## Requirements

- The long waves MUST stay the canonical band (water.AC10) wherever the water is deeper than the surf zone; the shore
  MAY change them only where the water is shallower than 1.6 × the local breaking depth (1.3 Hs), where waves break.
- The surface MUST reflect the sky by Fresnel (F0 = 0.02), mirror directions kept above the horizon, and the sun with
  Cox and Munk's Gaussian slope distribution (anisotropic along the wind) whose variance is what the drawn waves leave
  out (their total less the bands drawn at this pixel), so the glint widens with distance and from orbit and leaves
  dark water beside its path.
- Near the camera, where a pixel can show them, ripples shorter than the shortest band MUST carry most of that
  variance as drawn slopes, so the sun breaks into glints there, not a haze.
- The surface MUST show the opaque image behind it, refracted by its normal, attenuated by absorption and scattering
  along the water's refracted path and the bottom's depth, and add the water's own color (Gordon's R = 0.33 b_b / (a + b_b)
  of the light from above) as the path deepens; thin water at the shoreline is then transparent: no line where water
  meets land.
- The water's optics MUST come from where it is: the sea's temperature (clear blue warm seas, greener temperate, darker
  polar ones), sediment in the shallows and the surf.
- Short waves (λ 0.4 to 5.3 m) MUST be drawn from the same spectrum and draws as the canonical ones (visual tier), fade
  where a pixel is wider than they are, and become roughness.
- Foam MUST appear on the most compressed crests (the displacement's Jacobian), covering as much of the sea as
  whitecaps do at the wind (Monahan: none in a light air, about 1 % at 10 m/s, a tenth at 20 m/s), persist and decay
  over seconds, thinning into lace and, in strong winds, streaks along the wind, drift with the water, and be stable
  under temporal AA (it is in the waves' grid space, not screen space).
- Shallow water MUST show the sun focused on its bottom by the waves above (caustics).
- Over shallow ground the waves MUST shoal and break into surf whose crests follow the depth contours with along-shore
  variation, foam on breaking crests and in the whitewater behind them; on the beach the swash MUST run up and drain
  back with a foam edge, cover the sand with a thin sheet, and leave wet, darker, glossy sand; nowhere a straight edge.
- The swash MUST reach only near the shoreline (its excursion up the beach), not into hollows inland.
- The ground near the camera MUST come from the body's terrain (visual tier), baked off the frame's critical path, the
  first bake waiting so runs are deterministic.
- The GPU cost of all the water SHOULD stay within ~1.5 ms at 1440p on the M5 Max (ADR 0105).
- A game MUST be able to put a sea on a body and set its look with components (ADR 0113): `OceanBody`, `OceanLook`;
  in the toolbox the planet type's sea (ADR 0115) and the weather's wind (`WindStub` holds it).

## API sketch

```cpp
// engine/render: veach/render/ocean.hpp, veach/render/scene.hpp
struct OceanLook { float foam, foam_decay, surf, swash, clarity, sediment; vec3 tint; bool shore; };  // Scriptable
render::WaterOptics render::water_optics(float temperature_c);
render::OceanFrame::Shore;  // the ground near the camera: two squares, 1 km and 16 km
std::vector<float> render::ocean_shore_distance(std::span<const float> ground_m, double texel_m);

// engine/water: veach/water/waves.hpp (visual tier)
water::draw_visual_bands(settings, face, wind_speed, wind_angle);  // the short waves
water::slope_variance(band); water::total_slope_variance(wind_speed);

// engine/runtime: veach/runtime/ocean.hpp
struct OceanBody { double radius, wind_speed, wind_heading; std::int64_t seed; double gravity; };  // Scriptable
struct OceanModule;  // OceanBody's sea, drawn

// space: veach/space/ocean.hpp, weather_module.hpp, universe.hpp
space::ShoreMaps;   // bakes OceanFrame::shore from the planet terrain, on jobs
space::WeatherWind; // the weather's wind as water::WindField
```

```lua
veach.spawn("look"):set(c.OceanLook, { foam = 1.2, foam_decay = 4, surf = 1, swash = 1, clarity = 1,
                                       sediment = 1, tint = vector.one, shore = true })
sea:set(c.OceanBody, { radius = 50000, wind_speed = 11, wind_heading = 200, seed = 7, gravity = 9.81 })
```

## Acceptance criteria

- **visual_ocean.AC1** — The visual band holds the short waves the canonical band leaves out, from the same draws;
  the drawn slope variance stays under Cox and Munk's total; calm has none.
- **visual_ocean.AC2** — The shore map's distance to the shoreline is signed and within a texel.
- **visual_ocean.AC3** — The shore map's texels are where the GPU looks for them.
- **visual_ocean.AC4** — Water's optics from its temperature: warm seas bluer, cold ones greener.
- **visual_ocean.AC5** — The shore map holds the terrain's own surface around the camera (within 1 m), and none is
  drawn from high above.
- **visual_ocean.AC6** — A golden: a sea (`OceanBody`, `OceanLook`) over hills, deterministic with TAA off; it also
  renders on DX12 (WARP) without an error.
- **visual_ocean.AC7** — The canonical band is unchanged: water.AC10 still holds.
- **visual_ocean.AC8** — GPU time is measured at a beach and on open sea (2560 × 1440, M5 Max).
- **visual_ocean.AC9** — Home's sea reads the weather's wind 10 m up (`WeatherWind`), the same bits as the weather.
- **visual_ocean.AC10** — Whitecaps follow Monahan's coverage with the wind (none at 3 m/s, about 1 % at 10 m/s, a
  tenth at 20 m/s), placed by the compression's upper quantile in standard deviations.

## Out of scope

Underwater (fog, Snell's window, the waterline on the lens: phase 6), screen-space reflections of the land in the
water, sun shadow maps on the water, caustics from the long waves (only band 3 and the ripples focus light), spindrift
and spray (particles), wakes and iWave ripples, the hull clip mask, lakes and rivers (drainage),
the canonical layer knowing the shore (shoaling in queries: phase 4). All VCH-155.

## Links

- ADRs: [0116](../../adr/0116-visual-ocean.md), [0120](../../adr/0120-ocean-look-amendments.md), [0110](../../adr/0110-canonical-water-foundations.md),
  [0113](../../adr/0113-features-are-reusable-components.md), [0105](../../adr/0105-design-target-m5-max-120-fps.md)
- Spec: [water](../water/spec.md); guide: [water](../../guides/water.md); findings:
  [spikes/visual-ocean](../../research/spikes/visual-ocean/README.md)
- Backlog: VCH-155
