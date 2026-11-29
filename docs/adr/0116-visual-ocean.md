# 0116: The visual ocean: optics from where the water is, the shore from the terrain near the camera, surf and swash on depth, detail by footprint

Date: 2026-11-28

## Status

Accepted. Builds phase 5 and the shore of phase 9 of the water plan ([study](../research/water-sky-weather-study.md)
section 8) for VCH-155, on [0110](0110-canonical-water-foundations.md)'s canonical sea and transparent stage. Spec:
[visual-ocean](../specs/visual-ocean/spec.md); findings: [spikes/visual-ocean](../research/spikes/visual-ocean/README.md).

## Context

ADR 0110's surface was a plain shaded sphere of water displaced by the canonical band: hard coastlines, no beach, no
foam, glassy long waves. The owner's bar asks for the opposite, within the M5 Max budget (ADR 0105), without the drawn
sea disagreeing with the canonical one ships will float on. The renderer is raster (ADR 0039): no ray tracing, the
opaque image and depth are what the water can see through.

## Decision

1. **Shading.** Fresnel (F0 = 0.02) reflection of the sky's radiance in the mirror direction, clamped above the
   horizon, blending into the sky's pre-filtered light as the lobe widens; the sun through GGX with α = √(2σ²), σ² the
   slope variance no band draws at this pixel: Cox and Munk's total (0.003 + 5.12e-3 U) less the bands drawn, plus
   each band's own variance where the pixel (or, for vertex slopes, the grid) is too coarse for it. One rule gives the
   sharp glints near the camera and the wide glitter path from orbit.
2. **The water's inside, from where it is.** The opaque copy is refracted (an offset from the normal's tilt, at most
   2 % of the view, never toward what is in front of the water), its aerial perspective taken off and applied once,
   attenuated by e^{-c (path + bottom depth)} with c = a + b, and the water's own radiance R∞ = 0.33 b_b / (a + b_b) of
   the light from above (Gordon) added as the path deepens. a and b_b come from `render::water_optics(temperature)`
   (the space toolbox reads the climate at the camera); sediment adds backscatter in the shallows and the surf. Water
   is then transparent where it is thin: the coastline needs no special edge.
3. **Short waves are the same spectrum, drawn only where seen.** `water::draw_visual_bands` draws cascade 1 past the
   canonical square and cascade 2 (13 m patch, λ to 0.4 m) with the canonical draws; they are evolved once per frame
   for the local sea (the slots' spectra as weighted at the camera, same draws per face, so they blend) by the same
   row/column sums, and sampled in the fragment shader in the camera face's chart. Each band fades by the pixel's
   footprint against its shortest wavelength and becomes roughness. The vertex shader reads vertices from one compute
   pass (`ocean_displace`), not six evaluations per quad: more rings for the same cost. Where the rings are too far
   apart for the canonical bands' slopes (far away, from altitude) the vertices drop them and the fragment shader
   samples them from the local sea's grids instead, while a pixel is small enough; past that they are roughness. The
   sea never goes glassy from a plane or a hill.
4. **Foam in the waves' grid space.** The Jacobian of the displacement comes from the same sums (three more fields);
   foam is accumulated in the local sea's band grids, decaying (4 s) and advected by the orbital velocity and 3 % of
   the wind. Being world-anchored, TAA keeps it; a procedural foam pattern (patches with holes) breaks it up.
5. **The shore from the terrain near the camera.** The canonical mask (7.8 km cells at s = 0.1) cannot draw a beach.
   `render::OceanFrame::Shore` carries the ground above mean sea level on two squares in the tangent plane (1 km and
   16 km, 256² each); the toolbox bakes them from the planet terrain's height field, evaluated three times (at the
   datum, then where the ground is: the field is 3D and one pass is tens of meters off on coasts), on the job system
   in the background, the first bake and a camera that left its square waiting (deterministic runs). The renderer
   derives a signed distance to the shoreline (two chamfer passes) on upload.
6. **Surf on depth, not on crests.** Below 1.6 × the breaking depth (1.3 Hs) the canonical waves shoal away and surf
   takes over: crests at the phase 2√d / (β0 √g T) (β0 = 0.05), so they follow the depth contours, slow and bunch up
   as the water shallows, with along-shore noise in phase and height; a skewed, sharpened profile; breaking foam on
   the face and whitewater trailing behind, in sections that come and go. This is the one place the drawn long waves
   differ from the canonical ones, where waves break anyway (decision for phase 4: give queries the same depth factor).
7. **Swash on a sheet.** On the beach (the 1 km shore level only) the surface becomes a sheet 0.3 m above the ground
   (the shore map: room for its error against the drawn terrain); per pixel the opaque depth gives the true ground,
   and the swash front (run-up 0.3 Hs + 0.12 m, limited by its excursion up the slope) runs up fast and drains slower,
   out of phase along the shore. Below the front: thin water with lace and a foam edge half a meter wide; above it
   wet sand (darker, glossy at grazing views) up to the last run-up; past it dry sand, the opaque image as it is. Every
   factor that decides where the sheet is depends on the ground, never on the waves, and the beach shading is blended
   in by the vertices' factor (never discarded per triangle), so no edge follows the grid. The shoreline's signed
   distance keeps swash out of hollows inland. The last 12 cm of any water fade into the wet ground behind them, so
   the sea meets flat shores without the terrain's facets showing. No terrain-material change is needed: wetness
   follows the tide and the swash, which the static terrain material could not.
8. **From orbit.** The rings reach 1.5 R from any height and the sea is drawn up to 64 radii away. Where a pixel
   covers more than 200 m, the coastline follows the mask's ground interpolated between its cells (the drawn terrain
   is coarser than its coasts there and sinks under the water), not the cells' edges.
9. **Components.** `OceanLook` (engine, Scriptable) sets foam, surf, swash, clarity, sediment, tint and whether the
   shore is baked; `OceanBody` + `OceanModule` (engine runtime) put a sea on a round body without the toolbox (in
   the toolbox the planet type's sea decides it, ADR 0115). Home's sea follows the weather's wind (`WeatherWind`,
   ADR 0112) unless a `WindStub` holds it steady.

## Consequences

- Measured on the M5 Max at 2560 × 1440: see the findings (GPU ms per pass at a beach and on open sea).
- The beach looks right where the terrain has beaches: the built-in coast biome (ADR 0115) pulls the ground toward
  the sea level into sandy beaches and shallow shelves.
- Large tides move the shoreline by up to kilometers on flat coasts; wetness and swash follow them, the
  beach biome does not.
- The weather's wind varies over each face, so a point can blend up to 16 sea states and every one has its spectra and
  grids. The drawn sea takes its sea states only from cells within 8 km or a camera height of the footpoint (from
  higher than 30 km, the footpoint's alone, for the glint's roughness); up to 8 are drawn, the heaviest kept with a
  warning. The camera's medium skips the canonical query 30 m above the still level and higher. The canonical query's
  cost per sea state (ADR 0110: about 1 ms a tick each, in release) is phase 4's to parallelize.
- Underwater rendering (phase 6), sun shadows on forward surfaces, SSR of the land in the water, caustics and wakes are
  not built.

## Alternatives considered

- **A terrain-material water line** (the terrain darkens below a level): static, it cannot follow tides or swash, and
  it needs per-frame data the shade pass does not have. The water's own pass over the opaque copy does it per frame.
- **Shore distance from the canonical mask**: kilometers per cell; a beach is meters.
- **The rendered terrain's depth from above** (a top-down depth pass) for the shore map: exact to the drawn mesh, but a
  second pass over the terrain per bake and only what is streamed; the height field is canonical and everywhere.
- **Surf from the canonical crests** (shoaling them): crests arrive along the wind and print lines across beaches (the
  owner's own finding); depth contours never do.
- **Screen-space foam**: smears under TAA and pops at edges; grid-space foam is world-anchored.
