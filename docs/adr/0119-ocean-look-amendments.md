# 0119: Amendments to the visual ocean: Cox and Munk's Gaussian glint, ripples near the camera, whitecaps by coverage, a refracted path and caustics

Date: 2026-11-29

## Status

Accepted. Amends decisions 1, 2 and 4 of [0116](0116-visual-ocean.md) (the rest of 0116 stands). Spec:
[visual-ocean](../specs/visual-ocean/spec.md); findings: [spikes/visual-ocean, round 2](../research/spikes/visual-ocean/README.md#round-2-the-look-after-review).

## Context

The dev lead's review of 0116's screenshots (VCH-155): in a gale the whole sea turned grey-white and mottled like snow;
at eye height near a beach the water in front of the camera looked milky instead of clear. Splitting the water's light
into its terms showed that neither was foam or fog:

- The sun's glint was a GGX lobe with α = √(2σ²), σ² the slope variance no band draws (0.034 at 10 m/s, 0.08 at
  20 m/s). GGX's tail falls as the fourth power of the facet's slope, Cox and Munk's measured distribution as a
  Gaussian: at three standard deviations GGX is about a thousand times brighter. With the sun 30° up that tail lit
  every wave face in a gale and a broad, smooth haze over the shallows.
- Near the camera that variance (most of Cox and Munk's total sits in waves under 0.4 m, which no band draws) was all
  roughness, so the glitter path near the camera was a smooth lobe, not glints.
- The light through shallow water was attenuated along the unrefracted view ray: from 2 m up, a few times the true
  path, so a meter of clear water looked like several.
- The whitecaps' threshold on the Jacobian (below 0.55, 0.35) was never reached by the canonical bands even at
  20 m/s (their compression's standard deviation is 0.06 to 0.11): there was no foam at all.

## Decision

1. **The glint is Cox and Munk's.** The sun's lobe is the Gaussian slope distribution, anisotropic (0.62 of the
   variance along the wind, 0.38 across), around the drawn normal, with Smith masking for Gaussian slopes (Walter et
   al.'s rational Λ) and Fresnel at the half vector (`glint_brdf` in `shaders/ocean.slang`). The sky's reflection
   keeps 0116's pre-filtered blend.
2. **Ripples near the camera.** Where a pixel is small enough, band 3 sampled again at two integer rotations and
   scales ((3, 2) and (12, -5): the chart still wraps with the 13 m patch) stands in for the waves under 0.4 m, scaled
   to carry 0.4 and 0.35 of the variance no band draws; that much leaves the glint's roughness there (a floor of 0.15
   of it stays). Visual tier: the canonical band is untouched (water.AC10).
3. **Whitecaps by coverage.** Fresh foam where the surface's compression (1 - the Jacobian) is beyond the quantile that
   leaves half of Monahan and O'Muircheartaigh's whitecap coverage, W = 3.84e-6 U^3.41 (about 1 % at 10 m/s, a tenth
   at 20 m/s, none in a light air), counted in standard deviations of the compression, which the renderer sums from
   the canonical bands' coefficients (`compression_variance`, `ocean_whitecap_coverage`, `ocean_upper_quantile` in
   `render/ocean.hpp`); band 1 half as often. `OceanLook.foam` scales the coverage. The grids keep 1 for fresh foam,
   decaying by `foam_decay`. Drawn: a fresh cap is dense, grained, lit by the sun on its face; aging foam thins into
   lace and, from 7 to 15 m/s, into streaks along the wind (a noise on a lattice turned to the wind's nearest integer
   direction, so it wraps). The grids are read through a meter-scale warp so patches never show the bilinear texels.
4. **The path through the water is refracted.** The light from the bottom travels its depth under the surface over the
   refracted ray's cosine (Snell, n = 1.333), not the view ray's length.
5. **Caustics.** On a bottom less than 12 m down, the sun's share of the bottom's light is multiplied by
   1 / |1 - d (n - 1) κ / n| (κ = -∇²h of band 3 and its first ripple octave, at the point the sun's refracted ray
   crossed the surface), clamped to [0, 3]: the waves' lenses focusing light into a moving net.

## Consequences

- The gale is dark blue water with sparse caps and streaks, the glitter path has dark water beside it, shallow water
  is clear to the sand with caustics; from orbit the glint is a soft patch about as bright as land, as a Gaussian of
  0.05 variance gives (screenshots in the findings).
- Calm seas toward the sun are darker: the glint's peak is higher and the exposure meters it.
- The fragment shader reads band 3 two more times for ripples, up to eight more for caustics in shallow water, and the
  foam grids twice more through the warp: the performance pass (VCH-170) measures it.
- Foam coverage follows a statistic of the compression assumed Gaussian; real compression is skewed, so the visible
  coverage is near, not at, Monahan's.
- Not done: spindrift and spray (the particle system), whitecaps shaped as crest lines rather than patches (the 500 m
  band's 3.9 m texels set their size), surf foam's own look.

## Alternatives considered

- **Keep GGX and clamp α lower**: the tail's shape, not its width, lit the far waves; any clamp that hides it makes the
  near glitter too narrow.
- **Foam from a fixed Jacobian threshold, tuned**: a threshold right for one wind is wrong for another, since the
  compression's spread grows with the sea; coverage by wind is what is measured.
- **Screen-space caustics or a caustics texture**: they do not follow the waves above; the Laplacian of the drawn
  waves does, and costs reads only where a bottom is seen.
