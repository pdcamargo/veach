# Water, sky and weather: a study of the owner's code (VCH-156)

Date: 2026-11-28. Feeds VCH-154 (weather) and VCH-155 (water). A study only: no engine code.

The owner wrote three Rust/Bevy projects (MIT or Apache-2.0) for a flat-world city game:

| Project | Path | Size |
|---|---|---|
| **Zelo Water** | `/Users/patrickdiascamargo/dev/rust/gta/oss/water` | ~4,300 lines: Rust, 5 WESL shaders |
| **Zelo Sky** | `/Users/patrickdiascamargo/dev/rust/gta/oss/sky` | ~5,300 lines, 1,590 of them in `sky.wesl` |
| **weather crate** | `/Users/patrickdiascamargo/dev/rust/gta/crates/weather` | ~870 lines |

They are **visual references and a record of the fixes the owner had to make**, not a design to port (owner,
2026-11-28). The code comments are unusually good at saying why something is done the way it is, and most of those
whys are pitfalls we would otherwise rediscover. This document mines them, says what carries over to Veach and what
has to change for spherical planets at any scale, splits each system into a canonical layer and a visual layer, and
ends with a phased plan.

Paths below are relative to each project (`water/`, `sky/`, `weather/`). Line numbers are as of 2026-11-28.

## Summary of the recommendation

1. **Water and wind each come in two layers.** A **canonical layer** that gameplay and physics read: the water's
   height, normal, velocity and current at a point (sea level, tides, the long waves, and wakes big enough to move a
   hull), and the wind at a point and altitude. It runs on the CPU in `veach::dmath` and counter-based hashes, is a pure
   function of the seed, the tick and replicated state, and is the same bits on Mac and Windows (ADR 0043), so the
   server and every client agree without sending it (ADR 0056). A **visual layer** on top: the short waves, foam,
   refraction, reflections, caustics, underwater fog, clouds, rain and dust, all on the GPU, visual tier.
2. **The two water layers are one wave function.** The GPU draws the long waves from the *same* seeded coefficients
   at the *same* tick-derived time on the *same* chart as the CPU, so where a floating ship sits and where the drawn
   sea is differ by float rounding, not by a model. The owner's code already proves the idea (`water/src/surface.rs`:
   a CPU replica of the long band that matches the GPU within 3 % of the wave height, with a test). Veach makes it
   canonical with one trick the owner's code already contains: angular frequencies quantized to a fixed period turn
   every wave's phase into an integer table lookup.
3. **Weather is a clock function per simulation cell** (ADR 0057 already names it so): the owner's "weather as a pure
   function of seed and time" (`weather/src/climate.rs`) generalized from one place to the 6,144 cells of a body,
   with wind bands from the body's rotation and moving pressure systems. The forecast is sampling the future; catch-up
   is free.
4. **Clouds and weather visuals layer onto the existing atmosphere**, they don't replace it: the cloud march takes the
   sun's transmittance, the planet's shadow and eclipses from `veach/atmosphere.slang`, applies `aerial_perspective`
   at the cloud's distance, and writes back into the sky's light (the sun's shadow map and a cloud-dimmed ambient).
5. **Order:** engine prerequisites (forward transparent stage, camera medium) and the canonical weather first; a
   spike for canonical waves on a sphere next, because water is gameplay-critical and that is the riskiest decision;
   then canonical water, the visual ocean and underwater; clouds and precipitation in parallel from the weather core.
   Real oceans wait for the biome system's sea level; everything before that runs on a per-body sea-level radius
   field.

## 1. Zelo Water

The owner's screenshots (outside the repo): `water/media/storm.png` (a 22 m/s sea: Jacobian whitecaps, the foam
pattern's large patches), `water/media/floating.png` (crates bobbing, a boat's wake and impact rings),
`water/media/noon.png` and `water/media/sunset.png` (the sun's glitter path).

### 1.1 Techniques

| Technique | Where | What it does |
|---|---|---|
| JONSWAP spectrum with Hasselmann spreading and Horvath's swell term | `src/spectrum.rs` (`Jonswap`, `amplitude`) | Wind speed, fetch, swell and spread give a seeded h₀(k) per cascade. Fetch-limited peak, never below a fully developed sea. Capillary suppression `exp(-k² 1e-4)`. |
| Three FFT cascades, 256² each, patches of 500, 85 and 13 m | `src/settings.rs:697-702`, `src/shaders/ocean_fft.wesl` | Incommensurate patch sizes so the sum never visibly tiles. Each cascade owns a band of k (`cascade_band`), overlap factor 6. Four compute passes: `evolve`, `fft_rows`, `fft_columns`, `assemble`; workgroup-memory radix-2, two real fields packed per complex number. |
| Quantized dispersion | `spectrum.rs:20-28`, `ocean_fft.wesl` `OMEGA_QUANTUM` | ω = ⌊√(gk) / q⌋·q with q = 2π / 1000 s, so every wave repeats on a 1,000 s period: the clock wraps without a jump and f32 never holds a large time. |
| Choppy waves, Jacobian whitecaps | `ocean_fft.wesl` `assemble` | Horizontal displacement D = iλk̂h; foam where the Jacobian folds below a bias, decaying per frame (`foam_keep`). |
| One wave function on CPU and GPU | `src/surface.rs` (`OceanReplica`, `BandGrid`), `src/fft.rs`, `spectrum.rs` `CPU_BANDS` | The CPU inverse-FFTs the long band of the same coefficients (cascade 0 whole, cascade 1 to λ ≥ 5.3 m) on 128² and 64² grids each fixed step, with velocity; Catmull-Rom sampling; displacement inverted by 4 fixed-point steps. Test `replica_matches_the_exact_sum`. |
| Geometry clipmap anchored on the camera | `src/bodies.rs:653-815`, `surface.wesl` `vertex` (line 45) | 9 levels of 128² quads from 0.25 m, snapped to twice their spacing, CDLOD morph, stitching strips, a skirt to 1,000 km. Curvature as a per-vertex drop d²/2R around the camera. |
| Detail only where it can be seen | `waves.wesl` `detail_at` (line 158), `surface.wesl:336-340` | A cascade moves vertices only while the grid is dense enough to draw it; in the fragment shader a cascade fades as its texels shrink under a pixel, and its slope variance moves into the roughness instead (LEAN-like). |
| Shading | `surface.wesl` `fragment` | Fresnel with water's F0 = 0.02; Bevy's PBR for sun, sky and shadows; a 24-step SSR march with a 5-step refine (`screen_reflection`, line 134); a "far reflection" that reads the scene at infinity for skylines and clouds (`far_reflection`, line 286); refraction offset by the normal with Beer-Lambert absorption and single-scatter in-scattering; light through thin crests. |
| Shore surf and swash | `surface.wesl` `swash_at` (209), `surf` (236) | Depth-limited breaking (η / depth ≳ 0.39); residue from crests that passed; a swash front that runs up and drains on the local peak period, following lines of equal depth. |
| Water mask | `src/mask.rs` | A grid the game provides: signed shore distance, openness (open sea → bay), level, inland flag; spread a few cells into land so bilinear sampling near a shore reads water's values. Bays get a short wind sea, inland water only ripples. GPU and CPU read the same grid. |
| Interactive ripples (iWave) | `src/shaders/ripples.wesl`, `gpu.rs` `ripple_kernel` | Tessendorf's iWave on 512² cells of 0.25 m around the camera: a 13×13 kernel for the vertical-derivative operator (deep-water dispersion, so moving sources leave Kelvin wakes), damping, edge absorption, two substeps. Splats from impacts and hulls. |
| Wakes | `src/interaction.rs` `emit_wakes` | A hull sliding through the water is a moving dipole (push down here, let go where it was a frame ago); heave sends rings; churn foam at the stern, a bow wave. Driven by velocity *relative to the water*. |
| Spray | `interaction.rs` `react_to_impacts`, `animate_spray` | Seeded drops with gravity and drag, a camera-facing quad mesh rebuilt each frame. |
| Buoyancy | `src/buoyancy.rs` | Sample points over a hull, Archimedes per point by its submerged fraction, quadratic and linear drag in the body's frame against the water's velocity, angular damping. Engine-free: adapters for avian and rapier read motion before and apply forces after (`BuoyancySystems`). |
| Lakes and rivers | `bodies.rs`, `surface.rs` `river_at`, `waves.wesl` `flowing_detail` | A lake is a rectangle at its level with the short cascades; a river is a ribbon along a Catmull-Rom path carrying its flow velocity in UV, with two-phase flow-map detail. |
| Underwater | `src/shaders/underwater.wesl`, `surface.wesl` (eye below branch) | Two full-screen layers (multiply transmittance, add in-scattering with a refracted-sun HG lobe); the waterline across the lens with a meniscus; Snell's window and total internal reflection seen from below. |

### 1.2 Lessons and pitfalls in the code

- **Time precision.** Quantizing ω to a 1,000 s period keeps time small and the phase exact, and is the key to making
  waves canonical (§4.2).
- **Choppy waves move the surface sideways**, so the height over a point needs the displacement inverted (3-4
  fixed-point steps, `surface_height` and `OceanReplica::surface`). Any height query that skips it is wrong by up to
  the choppiness times the amplitude.
- **Incommensurate cascades** (500, 85, 13 m) hide tiling; equal ratios show it.
- **Ripples displacing vertices** are slope-limited (`surface.wesl:342-346`): a steep short ripple sampled on the grid
  stands up as a sawtooth.
- **Splats are added to the current and the previous height alike** (`ripples.wesl`): moving sources push water aside
  without pumping energy in. Edge absorption and a clamp keep a blow-up from spreading.
- **Mirror directions below the horizon are clamped** (`surface.wesl:396`): they would reflect the environment map's
  dark ground, which a sea never shows.
- **Unresolved slope variance widens the highlight, but capped** (roughness ≤ 0.38, line 343): rough split-sum
  lighting at grazing angles loses Fresnel and darkens the horizon.
- **Discard land fragments before any shading**, or the GPU can't reject them by depth first.
- **Surf follows depth, not crests:** drawn crests arrive along the wind at an angle and print lines across a beach; the
  swash front follows lines of equal depth by construction. Inland beds (flattened to the water level) never surf.
- **Whitecaps belong to the long waves**; short cascades only add speckle.
- **Foam texture:** a cellular network read as a net; fBm patches plus bubble holes read as foam (`textures.rs`).
- **Buoyancy drag is capped** so one step can at most stop a point's motion relative to the water: stiff quadratic drag
  on a light body otherwise launches it (`buoyancy.rs:234-238`).
- **The physics pose can be newer than the transform** when the engine steps more than once per frame
  (`BuoyancyMotion::pose`).
- **Render-only curvature leaks:** with the sea curved by d²/2R and nothing else, terrain far away must drop by the same
  amount or the sea sinks under it, and queries and buoyancy stay flat (`settings.rs:752-756`). Veach has a real sphere
  and must not repeat this: one geometry for drawing and for queries.
- **No TAA:** the water is not in the depth or motion prepass, so TAA smears it (README, `material.rs:30-36`). Veach has
  TAA on by default (ADR 0097), so water must write depth, motion and a surface id (§4.4).
- **Distant sea:** a hand-made haze toward the horizon (`surface.wesl:497`). Veach's aerial perspective covers it.
- **Wind changes redraw the spectrum** (`lib.rs` `refresh_spectrum`, a few ms): the sea changes at once. Fine for a
  settings slider; wrong for weather, where the sea must grow and calm over time (§4.2).
- **f32 world coordinates:** the README asks to keep play within tens of km of the origin. At s = 1 a planet is
  thousands of km across; wave phases must be taken modulo each cascade's period in double (§4.3).

### 1.3 What carries over

Almost every visual technique: the JONSWAP spectrum and spreading, three incommensurate FFT cascades with the
Jacobian foam, the footprint-based fade into roughness, the reflection stack (sky and sun from the atmosphere, SSR, far
reflection), refraction and absorption, swash and surf, the foam pattern, iWave ripples driven by splats, the
underwater lens and Snell's window, river flow detail. In Slang they become compute passes and one forward material.
The CPU replica idea carries over and becomes the canonical layer. The buoyancy core (per-point Archimedes and drag,
the drag cap, read-motion / compute / apply ordering) maps onto `engine/physics` and Jolt's fixed step.

What doesn't: the flat clipmap with a curvature hack (§4.3), the rectangle lakes and the game-provided mask (sea level
and lakes come from generation, ADR 0054), the mesh-rebuilt spray (a particle system later), Bevy's material plumbing.

## 2. Zelo Sky

The owner's screenshots (outside the repo): `sky/media/day.png` (formation cumulus at noon), `sky/media/golden.png`
(golden hour, cirrus, a soft overhead deck), `sky/media/storm.png` (a storm deck over the sea: note the flat-topped,
vertical-sided cells stacked toward the horizon, §2.2), `sky/media/night.png` (city glow, clouds in silhouette).

### 2.1 Techniques

| Technique | Where | What it does |
|---|---|---|
| Weather inputs as continuous channels | `src/conditions.rs` `SkyWeather` | Coverage, cloud type (stratus 0 → cumulus 0.5 → cumulonimbus 1), base, thickness, density, cirrus, precipitation, storm, fog, haze, ground and cloud-level wind, drift, seed. Every field blends (`lerp`), presets are points in that space. |
| Weather map around the camera | `sky.wesl` `weather_map` (928), `weather_at` | Coverage, type and rain per column from periodic fBm, clustered at low cover, a closed deck at high cover; storm cells with a 90-minute life cycle (`storm_cells`, 431); falls back to the global values at the map's edge. |
| Two cloud models | `sky.wesl` `procedural_density` (495), `formation_density` (583) | Nubis-style Perlin-Worley remapped by coverage with a height-dependent threshold (domes, not pancakes), or **formations**: a 2048² 2D field of cumulus outlines with natural statistics (power-law sizes, clusters, streets, lone towers; `noise.wesl` `formation`), stretched along the trade wind, given height by a profile by type and by depth inside the formation, eroded by 3D noise; two fields crossfade over hours so the sky never repeats. |
| Noise volumes baked on the GPU | `noise.wesl` | 128³ shape (Perlin-Worley + Worley fBm), 32³ detail, tileable. |
| March | `march_clouds` (704) | Shell intersections around a sphere (`shell`, stable quadratic), coarse steps through empty space and fine steps after a hit, stride growing with distance from the eye and in the layer, half resolution per axis, IGN + R2 jitter, early out at 1 % transmittance. |
| Lighting | `light_depths` (662), 806-853 | 6 doubling light steps plus one far sample; droplet phase (Jendersie & d'Eon 2023: HG + Draine by droplet size); multiple scattering as 1 / (1 + 0.08 τ) with a two-lobe phase; Beer-powder only away from the sun; sky light occluded by the cloud above (two short samples up: dark bases, lit rims); horizon light under decks; ground bounce including city light; lightning lighting clouds from inside. |
| Cirrus and rain shafts | 868-917 | A wind-stretched 2D sheet; grey curtains marched under raining columns. |
| Temporal resolve | `resolve` (1076), `checker_offset` (1030) | Reprojection by the cloud's opacity-weighted distance and the wind's drift, 3×3 variance clipping, 10 % blend; an optional checkerboard march of one pixel in four per frame with a per-block phase. |
| Cloud shadows | `shadow_map` (948), `lights.rs` | A 512² light-space transmittance map texel-snapped to the camera, applied as the sun's light texture or as a global dimming. |
| Composite | `composite` (1286) | Clouds over the scene with a depth test, analytic height fog, humid haze over geometry, sun shafts from a screen-space march toward the sun (`sun_shafts`), rain streaks on five cylinders around the eye slanted by the wind (`rain_layer`, 1163), city glow. |
| Environment | `environment` (988) | Sky-view LUT plus clouds into a cube for ambient and reflections, one face per frame. |
| Astronomy, night sky, exposure | `astronomy.rs`, `background` (1567), `exposure.rs` | Almanac sun and Meeus moon, procedural stars and Milky Way, moon phase; exposure from the light the sky knows falls on the ground (an incident meter) with partial adaptation at dusk, in storms and at night. |

### 2.2 Lessons and pitfalls in the code

- **Downward rays through the transmittance table must be taken backwards** (`segment_transmittance`, 383): the table
  holds only rays that reach the top of the atmosphere, and the forward formula from altitude integrated through the
  planet; clouds seen from above were far too hazy.
- **Structured dithers draw combs along cloud edges;** white noise plus an R2 sequence for the sub-pixel offset and
  animated IGN for the march start resolve to fine noise (`jitter`, `interleaved_gradient`).
- **The step must grow with distance from the eye and from the layer's entry, never with the whole ray's length:** a
  span-based floor gave 300-800 m steps a kilometre away, which flying cameras saw as bands (781-786).
- **The start offset must span a whole coarse step,** or neighbouring pixels sample the layer at the same heights and
  tall clouds seen at a grazing angle band horizontally (762-765).
- **A checkerboard march needs a per-block phase,** or rows refreshed on different frames lag differently and read as
  horizontal lines in flight; and its quarter-resolution distance must take the nearest of 2×2 texels, or cloud edges
  step in 4×4 blocks (1026-1029, 1307-1319).
- **The coverage threshold must rise with height** so cells narrow into domes and towers instead of being cut into
  pancakes (516-518). The storm screenshots still show flat-topped, vertical-sided cells stacked to the horizon: the
  formation model is a 2D outline extruded by a height profile, and at storm coverage the extrusion shows. Hero storm
  clouds need real 3D structure (Nubis Cubed-style voxel clouds, 08-renderer §2.6) or more erosion.
- **Light needs a little depth to build up** (Beer-powder), but only with the sun behind the viewer; toward the sun the
  edges glow (819-820).
- **Sky light reaching a point is what the cloud above lets through** (837-840): without it bases are as bright as tops.
- **Cumulus fields have statistics** (sizes, clusters, streets), and uniform noise thresholded by coverage doesn't have
  them; the formation field is the owner's answer and it reads better in `day.png` than Nubis-style noise would.
- **TAA smears anything not in the motion prepass:** the clouds keep their own reprojected history and the README asks
  for no TAA. Veach composites them after its TAA resolve (§5.4).
- **Rain streaks nearly vanish against bright sky,** as real rain does, and fade toward the zenith where the cylinder
  bends them (1420-1433). Heavy rain thins visibility to about 5 km.
- **Storms should feel dark:** the exposure adapts only part of the way below a threshold EV (`ExposureSettings`).
- **The planet is kept under the camera** with d²/2R approximations (`altitude`, `up_at`) because Bevy's atmosphere is
  a fixed planet; Veach's atmosphere is a real sphere around the body's center and needs none of this.
- **Bevy 0.20's Earth medium swaps Mie scattering and absorption** (`lights.rs:82-84`): a reminder to check media
  against photo mode, which Veach does.
- **Cost:** the README says the checkerboard march "saves up to 5 ms in open views at Retina sizes", so the default
  march (half resolution per axis, 96 steps, 6 light steps with detail on the first two, two sky-occlusion samples per
  hit) costs more than 5 ms there. Veach's budget needs fewer pixels per frame by default (§6).

### 2.3 What carries over

The weather channels and presets as a vocabulary; the formation field and its crossfade; the height-profiled density;
the march's stepping rules and jitter; the lighting model (droplet phase, multiple-scattering approximation, powder,
sky occlusion from above, horizon and ground light, lightning); cirrus as a sheet; rain shafts; the temporal resolve
with drift-aware reprojection and the checkerboard with per-block phases; the light-space cloud shadow map; the rain
streak composite; the incident-meter idea as a compensation for storms.

What doesn't: Bevy's atmosphere and the planet-under-camera geometry (Veach has its own, ADR 0063/0092/0094), the
astronomy and night sky (Veach has bodies on rails and a space backdrop, ADR 0048/0091), the exposure meter (Veach
has a GPU histogram, ADR 0063), the environment cube (Veach has an SH ambient table per medium, ADR 0096).

## 3. The weather crate

### 3.1 Techniques

- **The natural weather is a pure function of seed, place and time** (`climate.rs` `weather_at`, line 97): three smooth
  seeded 1D fields in time (moisture, instability, a frontal regime) with day-scale correlation, a season, a diurnal
  convection curve (sea-breeze cumulus from late morning, towers in the afternoon) and a dawn fog term give every
  channel continuously. Transitions are smooth by construction; **the forecast is sampling the future**
  (`forecast`, line 177).
- **Wind with an analytic integral** (`wind.rs`): the steering flow at cloud level is a mean trade wind plus three
  slow sinusoids, so how far the clouds have drifted (`cloud_drift_unwrapped`) is exact at any time, forward or back,
  with nothing remembered. Surface wind is the steering direction turned 20° by friction, the weather's mean speed, and
  gusts from value noise.
- **Washout:** haze looks back four samples (45 min apart) for recent rain; the air is clearest after a shower.
- **Overrides blend:** the lab or a director forces a kind or exact channels; the blend restarts from what is showing.
- **Classification** into named kinds (clear to thunderstorm) for display and forecasts; visibility from fog, haze and
  rain; oktas.

### 3.2 Lessons

- A weather that is a function of time needs no save state, catches up for free and gives a forecast for free; the only
  state is the override. This is ADR 0057's "clock function" exactly.
- Analytic integrals of the wind are worth designing for: cloud drift, and anything else advected, never accumulates
  error.
- It is one place on Earth: no space, no latitude bands, a subtropical temperature formula. On a planet the fields
  need a spatial dimension and the climate must come from the body.

### 3.3 What carries over

The structure (slow seeded fields → channels → classification, overrides as the only state, forecast by sampling),
the analytic drift, the washout idea, the channel set. In Veach it becomes canonical: `veach::dmath` for every
transcendental, `veach::hash` (ADR 0044) for every seeded value, the universe tick for time (ADR 0047).

## 4. Water in Veach

### 4.1 Two layers

| | Canonical layer | Visual layer |
|---|---|---|
| What | Sea-level sphere and lake levels; tide; the long waves (λ ≳ 5 m); current (wind drift, tidal, river); gameplay wakes; queries: height, normal, velocity, current, density, depth, which body | The short waves; foam, whitecaps, surf and swash; reflection, refraction, absorption; ripples and spray; underwater fog, Snell's window, the waterline on the lens; caustics |
| Who reads it | Physics (buoyancy, drag, hull contact), gameplay (diving depth, pressure, oxygen, base placement, docking), AI, the server | Only the renderer |
| Tier (ADR 0043) | Canonical: CPU, `dmath`, `veach::hash`, strict FP, the tick | Visual: GPU, fast math |
| Inputs | Seed, tick, body record, canonical wind state, replicated ship tracks | The canonical inputs plus the camera |
| Network (ADR 0056) | Nothing sent: every peer evaluates the same function; buoyant bodies replicate like any physics body | Nothing |

**Buoyancy forces** are computed inside the physics step from the canonical surface. Physics is replay tier (ADR 0058),
built cross-platform deterministic as insurance; the server corrects clients as for any body. So the *surface* is
canonical like terrain density, and the *forces* are physics like terrain contact.

### 4.2 Canonical waves

The owner's CPU replica is the starting point. What has to change to make it canonical:

- **Spectrum.** Drawn on the CPU from the canonical sea state with `dmath` (`pow`, `exp`, `log`, a ln Γ in our source)
  and Gaussian draws from `veach::hash(seed, hash_id("water:spectrum"), cell, wave index)`. One drawing gives the GPU's
  h₀ for every cascade and the CPU's long band, as today.
- **Time without transcendentals per step.** With ω_k = m_k·q (the owner's quantization) and q = 2π / P, the phase at
  tick n is 2π·(m_k·n mod 60P) / 60P (60 Hz ticks, ADR 0047). A table of cis(2πj / 60P) built once with `dmath` turns
  every phase into an integer modulo and a lookup: exact, platform-free, no drift at any tick. P = 1,000 s gives a
  60,000-entry table.
- **FFT.** A fixed-order radix-2 transform with twiddles from `dmath` is canonical under strict FP (only + − ×, order
  fixed). The owner's grids (128² for cascade 0, 64² for the band of cascade 1) are the right size: three complex
  fields each, a few million flops per tick. Run lazily (only on ticks a query needs) on the job system with indexed
  output; the server does the same.
- **The sea state changes over time without popping.** A new spectrum per wind change makes the sea jump. Instead the
  canonical sea state is quantized (wind speed and direction buckets, fetch from the ocean mask) and the amplitudes
  crossfade between two drawn spectra by a tick-derived weight; a linear blend of two h₀ sets is still a valid sea. The
  owner's `swell` and `spread` come from the weather's history: a swell is the spectrum of a storm some hours upwind,
  which a clock function can sample.
- **Queries.** `height_at`, `sample` (normal, velocity, current, density, body kind), `raycast`, `depth_at`, with the
  displacement inverted as the owner does. Point queries are Catmull-Rom on the grids; a direct sum over the band
  (`displacement_at`) stays as the reference for tests.

### 4.3 What spheres change

- **A chart for the wave field.** A periodic wave patch can't tile a sphere without seams. The field is defined on the
  six faces of the body's cube sphere (the same faces as terrain and sim cells, ADR 0050), in arc-length meters on each
  face, with a blend band a few patch lengths wide along the twelve face edges where both faces' fields are evaluated
  and crossfaded. Height is along the radial, so curvature is exact, not d²/2R. The alternative is a tangent-plane chart
  per sim cell (6,144 charts, more seams, smaller distortion). The spike decides by eye at s = 0.01 and 1; both layers
  use the same chart, so the choice never makes them disagree.
- **Precision.** At s = 1 a face is about 10,000 km across; f32 holds 0.5 m there, and a 10 cm wave's phase is noise.
  The CPU works in double and takes each cascade's coordinate modulo its patch (fmod is exact); the GPU gets the
  camera's position modulo each patch, computed in double at extraction, and camera-relative float offsets
  (ADR 0045's rule for everything the GPU sees).
- **Geometry.** Crest-style concentric rings (the owner's clipmap) laid in the tangent plane at the camera's
  footpoint and projected onto the sea-level sphere, displaced along the local up, camera-relative. The rings end at
  the horizon distance √(2Rh) (5 km from 2 m up at s = 1, 505 m at s = 0.01; 357 km from 10 km up at s = 1); beyond it
  the ocean is part of the planet as drawn from afar: the far terrain and the analytic impostor of ADR 0063 with the
  ocean's BRDF (sun glint, filtered roughness, Bruneton et al. 2010). The owner's footprint fade into roughness is the
  bridge: the same variance terms feed the far BRDF, so ring geometry hands over to shading without a seam.
- **Sea level and the mask.** ADR 0054: an optional sea-level sphere per body and lake levels per basin, masked in 2D
  on the coarse cube map, all canonical. The owner's mask fields (signed shore distance, openness, level, inland) are
  exactly what that mask should hold; openness becomes fetch, which feeds the spectrum. Until the biome system lands,
  a per-body sea-level radius field is enough for every phase but real coastlines.
- **Tides from orbits.** The equilibrium tide is a closed form of the moon's (and sun's) direction and distance from
  the rails (ADR 0048), canonical: h = (3/2)·(GM_m / GM_p)·(R⁴ / d³)·P₂(cos θ), plus a creator multiplier and an optional
  lag. Two consequences of the scale model (ADR 0049): **amplitude scales with s_p** (GM ∝ s², R and d ∝ s), so the Moon's
  ~0.5 m equilibrium bulge on Earth becomes ~5 mm at s = 0.01; and the period follows the moon's month, which goes as √s while the
  day does not (a semi-diurnal tide of 12.4 h at s = 1 becomes about 19 h at s = 0.01). The recommendation is to
  compute the tide's shape and timing from the scaled orbits and its amplitude from the physical records, so tides stay
  in meters at every scale (a question for the owner, §9). A tide makes sea level time-varying: ADR 0054's static level
  becomes "sea-level sphere plus tide(t)" (an amendment), and the intertidal band is where the shoreline moves.
- **Currents.** Canonical: wind drift (a few percent of the wind at the surface), the tidal current (the tide's time
  derivative over the shelf, from the mask's depth), and river flow from the drainage stage later. The visual flow-map
  detail (`flowing_detail`) reads the same current.

### 4.4 Keeping the layers consistent

A floating ship must sit in the water players see. Rules:

1. **One wave function.** The GPU's long band uses the same h₀, the same chart, the same tick-derived phase and the same
   tide as the CPU. The GPU's fast math differs by float rounding: micrometers, invisible.
2. **The visual-only band is short and bounded.** Only wavelengths below the canonical cutoff (~5 m) are visual. Their
   amplitude is centimetres to a few decimetres in a gale, and they are removed inside hulls by a **hull clip mask**
   (hulls draw their interior volume into a mask the water reads, Crest's "clip surface"), with a thin foam contact line
   where hull and water meet (the owner's steep-face contact foam).
3. **Same time.** The water is drawn at the render time the physics poses are interpolated to (tick plus the same
   fraction).
4. **Gameplay wakes are drawn.** The canonical wake (§4.5) displaces the drawn surface too; the visual iWave ripples add
   detail on top and never move a body.
5. **A test pins it.** A CI test reads back the GPU's displacement at fixed points and compares with the canonical CPU
   height at the same tick: within 1 cm plus 1 % of the significant wave height (the owner's own test allows 3 %).

### 4.5 Wakes, interaction, buoyancy

- **Wakes that push** are canonical: a closed-form Kelvin wake per moving hull (a trough under the hull, the 19.5° wedge
  of transverse and divergent waves, decaying with distance), evaluated from the hull's replicated path samples over
  the last tens of seconds. Coarse by design: enough to rock a dinghy behind a ship. The owner's iWave (stateful, on the
  GPU) is the visual layer, driven by the same sources as splats.
- **Buoyancy** is an opt-in component per body, and a game turns the system off by not adding it (the owner's direction
  for VCH-155). The owner's per-point model goes into `engine/physics` against Jolt; Jolt's own
  `Body::ApplyBuoyancyImpulse` (one plane per body) is the cheap option for small debris. Points sample the canonical
  surface, including tides, waves and wakes, at the step's tick, in the body-fixed surface scene (ADR 0058, no
  fictitious forces there).
- **Partly submerged and underwater bases** need the camera medium (08-renderer §2.7): extraction decides whether the
  camera is in air, water or vacuum from the canonical query; sealed interiors are their own medium, so a base below
  the sea is dry inside. ADR 0054's "dug holes do not flood" stays (question in §9).

### 4.6 The visual ocean in Veach's renderer

- **Where:** ADR 0060's forward transparent stage, which isn't built yet. The water is near-opaque with refraction, so
  it reads a copy of the opaque `hdr_color` and the depth for refraction and shore effects (the owner's transmissive
  pass), and **writes depth, motion and a surface id** (motion from last frame's displacement textures, kept
  ping-pong) so TAA treats it as a surface.
- **Lighting:** the sun and its cascades (ADR 0095), ambient from `ambient_light` (ADR 0096) with sky occlusion
  (ADR 0101), reflections from the sky radiance (`sky_radiance_any`) plus SSR (an M3 Pro option in ADR 0062) plus the
  owner's far reflection; aerial perspective from `aerial_perspective` replaces the hand-made horizon haze.
- **Compute:** FFT evolve/rows/columns/assemble as four passes over a 2D array (3D textures and arrays exist,
  ADR 0090); iWave as one pass per substep; all declared in the render graph.
- **Underwater:** a camera-medium feature: absorption and in-scattering along the view ray to the scene or the surface,
  the refracted sun, the waterline across the lens from the canonical height at the near plane; Snell's window from
  below. Caustics later.

## 5. Weather and clouds in Veach

### 5.1 Two layers

| | Canonical layer | Visual layer |
|---|---|---|
| What | Per sim cell: wind (vector at 10 m, steering at cloud level, gusts), coverage, cloud type, base and thickness, precipitation rate and kind, storm activity, fog, haze, temperature, visibility; lightning strike times and places; the forecast | Cloud shapes (formations, noise), the cloud march and shadows, rain and snow streaks, dust walls, fog and haze over geometry, lightning glow, wet and snowy surfaces, foliage and particle sway |
| Who reads it | Flight and sails (ADR 0059 already lists wind as an input), the sea state, gameplay (visibility, acid exposure, snow, fire), AI, the HUD's forecast | Only the renderer |
| Tier | Canonical clock function (ADR 0057): seed + tick, `dmath`, `veach::hash` | Visual |

The drawn clouds take their coverage, type and rain from the canonical channels, so it can't rain on a player under a
clear sky; only the shapes inside a column are visual. Cloud drift is the analytic integral of the canonical steering
wind (the owner's `cloud_drift_unwrapped`), evaluated in double.

### 5.2 Weather on a sphere

The owner's three smooth fields in time become fields in space and time over the body's 6,144 sim cells (ADR 0057;
a cell is about 290 km across at s = 1, 29 km at 0.1, 2.9 km at 0.01):

- **Climate means from the body:** temperature and moisture from the biome stage's climate fields (they exist:
  `space/include/veach/space/surface.hpp`), season from the axial tilt and the orbit (rails), the diurnal cycle from the
  local solar time (the owner's convection curve).
- **Prevailing wind from rotation:** latitude bands (trade easterlies, westerlies, polar easterlies on an Earth-like
  rotator; fewer, wider bands on slow rotators), the rain belt at the convergence. A closed form of latitude and the
  body's rotation.
- **Moving weather systems:** seeded pressure highs and lows, each with a start tick, lifetime and track along its band
  (closed form), wind around them from the pressure gradient turned by the hemisphere's rotation sense (cyclones turn
  the right way), fronts and precipitation along their edges, storm cells inside them (the owner's 90-minute cells).
  The owner's 1D value noise becomes 3D value noise on the unit sphere (smooth in space) times slow noise in time.
- **Wind at a point** is interpolated between cells, profiled with altitude (a log profile near the ground, the
  steering wind at cloud level), plus gusts from hashed noise in the tick. Flight reads it; foliage and particles add
  visual turbulence on top.
- **Precipitation kind from composition.** Rain, snow or sleet from the condensable (water) and the temperature at
  altitude; methane rain where methane condenses; acidic rain where sulfur compounds are in the composition; dust storms
  from dry regolith, wind above a lifting threshold and low moisture; ash from the eruption schedule (also a clock
  function). The `Composition` record has no condensables yet (`space/include/veach/space/atmosphere.hpp`): it gains a
  hydrosphere and trace species from the generation stages.
- **Overrides** (the owner's only state) are replicated server state: a director or a scripted moment.

### 5.3 Clouds on a sphere

- **A shell around the body's center**, intersected with `sphere_span` (the stable form the atmosphere already uses);
  the owner's planet-under-the-camera geometry is unnecessary. Ground, inside the layer and above it are the owner's
  three march cases.
- **Weather map in two levels:** a per-body cube map of the canonical channels (coarse, rebuilt as the clock moves) for
  the whole planet and the view from orbit, and a local map around the camera (the owner's 512²) that adds the formation
  field's detail. The formation field (visual) is sampled per cube face like the waves, with blends at face edges.
- **From orbit:** coverage drawn on the shell as a 2D layer, lit with the atmosphere's transmittance, in the
  per-pixel atmosphere march and on the analytic impostor (ADR 0063); the volumetric march runs only near and inside the
  layer, with a crossfade by altitude above the tops.
- **Scale.** ADR 0063 and 08-renderer §4 put cloud-layer heights on s_a (they live in the air, and the air follows s_a):
  at s = 0.01 the 10 km atmosphere holds a cumulus base near 100 m and a storm top near 1.1 km. Horizontal formation
  sizes must follow s_a too, or km-wide cells over a few hundred meters of height read as pancakes, while billow
  detail stays in meters. Weather systems follow s_p (body UV). The cloud spike judges this by eye at both scales.
- **Lighting from the existing atmosphere:** the sun's transmittance and the planet's shadow (`planet_sun_transmittance`,
  `sphere_shadow_span`), eclipses (`planet_sun_visible`), the sky's ambient from the SH table (ADR 0096) instead of the
  owner's five sky-view taps, `aerial_perspective` at the cloud's opacity-weighted distance. N suns: the light march for
  the brightest, the rest through the ambient and a single transmittance tap.
- **Clouds light the world back:** the cloud shadow map (light space, texel-snapped) multiplies the sun in shading and
  in the aerial-perspective volume; under broken and overcast skies the sky's ambient is dimmed by the coverage overhead
  (the owner's `sun_cloud_factor`); a cloudy sky-view table for reflections (192×108 rays, few steps) is cheap.

### 5.4 Where it goes in the frame

- **Clouds:** march and temporal resolve with their own history (drift-aware reprojection, the owner's rules), then
  composited **after** TAA and before bloom, as the space backdrop is (ADR 0097 decision 4): TAA would filter twice and
  smear the drift. The composite depth-tests against the scene by the cloud's distance, so a craft inside a cloud is
  handled.
- **Rain, snow and dust streaks** are a post pass after TAA too (thin streaks don't survive a temporal filter);
  fog and haze over geometry go into the aerial-perspective volume as extra extinction near the ground where possible,
  so every surface gets them through one function.
- **Lightning** is a short-lived light (directional for now; a clustered point light once ADR 0060's light grid exists)
  plus in-cloud glow; strike times are canonical (a seeded sequence per storm cell), the flash is visual.
- **Exposure:** keep Veach's histogram; borrow the owner's partial adaptation as a compensation curve so storms and
  dusk feel dark.

## 6. Costs on the M3 Pro target (1440p60)

Estimates, not measurements. They start from 08-renderer's per-feature table (which scaled published costs and our M5
Max measurements to an M3 Pro) and from the owner's settings. The spikes measure on the M5 Max; VCH-097 brings
M1-class numbers.

| Item | Estimate, M3 Pro 1440p | Basis |
|---|---|---|
| Canonical weather (CPU) | well under 0.1 ms CPU per frame | 6,144 cells, closed forms, evaluated as the tick moves |
| Canonical waves (CPU) | a fraction of a ms per evaluated tick, on a worker | two FFT grids (128², 64²), three fields; lazily |
| Ocean FFT, 3 × 256² | 0.1 to 0.2 ms | Atlas: 4 bands 0.5 ms on an RTX 2080 |
| iWave ripples, 512², 2 substeps | 0.2 to 0.3 ms | 169-tap kernel over 262k cells, twice |
| Ocean surface: rings + shading, water filling the screen | 0.7 to 1.2 ms | SSR 24 + 5 steps, refraction, 3 cascades, foam |
| Underwater lens | ~0.1 ms | two full-screen layers |
| **Water total, worst case** | **~1.2 to 1.8 ms** | 08-renderer budgeted 0.9 ms; SSR is the lever |
| Cloud march + resolve, a quarter of the pixels | 1.2 to 1.8 ms | 08-renderer's estimate; the owner's defaults are heavier |
| ... with the checkerboard (1/16 of the pixels per frame) | 0.6 to 1.0 ms | the owner's "up to 5 ms saved at Retina sizes" |
| Cloud shadow map, weather maps, cloudy sky view | ~0.1 ms | small targets, few steps, amortized |
| Weather composite (streaks, shafts, fog) | 0.2 to 0.3 ms | full-resolution post pass |
| **Weather and clouds total** | **~1.0 to 2.2 ms** | |

08-renderer's full-feature estimate at 1440p on an M3 Pro is about 11.9 ms with clouds at 1.8 ms and the ocean at
0.9 ms, leaving about 4.5 ms; these totals fit if the cloud march defaults to the checkerboard and SSR stays an option.
The M1 tier needs 2D cloud layers and fewer ocean bands (08-renderer §6).

## 7. Engine and toolbox (ADR 0042)

- **Engine** (generic, any game, flat or spherical): the water surface function (spectrum, cascades, canonical band,
  charts, queries) given a level function and a sea state; buoyancy in `engine/physics`; the water, underwater and
  cloud render features (a shell around any center with a weather map); a wind field service that physics, flight
  models, foliage and particles read; the precipitation composite; the forward stage and the camera medium.
- **Toolbox** (`space/`): sea level, lakes and the mask from generation; tides from the rails; the weather clock on the
  body's sim cells; precipitation kinds from composition; cloud-layer scale rules; filling the engine's records.

## 8. Phased plan for VCH-154 and VCH-155

Spikes before features (AGENTS.md). Each phase lists what it depends on.

Status (2026-11-29): phase 7's clouds are built ([ADR 0121](../adr/0121-volumetric-clouds-and-aurora.md),
[spec](../specs/clouds/spec.md), [findings](spikes/clouds/README.md)). Phase 5 and the shore of phase 9 are built ([ADR 0116](../adr/0116-visual-ocean.md),
[spec](../specs/visual-ocean/spec.md), [findings](spikes/visual-ocean/README.md)). Phases 0, 2 and 3 are built
([ADR 0110](../adr/0110-canonical-water-foundations.md),
[spec](../specs/water/spec.md), [findings](spikes/water/README.md)); the cube-face chart was chosen over per-cell charts.

| Phase | What | Depends on |
|---|---|---|
| **0. Engine prerequisites** | ADR 0060's forward transparent stage (reads a copy of `hdr_color` and depth; geometry in it writes depth, motion and id); the camera medium on the frame blackboard (air of body X, water, vacuum, sealed interior). | Blend state (done, ADR 0090) |
| **1. Canonical weather core** (VCH-154) | The weather clock per sim cell (§5.2) with wind at a point and altitude, channels, forecast, overrides; MCP and Luau access; flight reads wind. Tests: a cross-platform hash of channels over a range of ticks (macOS gate and Windows CI), catch-up equivalence (ADR 0057). An ADR: weather as a canonical clock function. | Sim cells (ADR 0057), dmath, the hash, the body's climate fields |
| **2. Spike: canonical waves on a sphere** (VCH-155) | The canonical band from §4.2 on a test planet with a sea-level radius field: cross-platform hash of heights at fixed points and ticks; CPU cost per tick; the GPU's long band against the CPU (§4.4 rule 5); the cube-face chart vs per-cell charts by eye at s = 0.01 and 1; tides from the rails. An ADR: water in two layers, amending ADR 0054 for tides. | Phase 1 for wind (or a fixed sea state) |
| **3. Sea level, mask, tides** | The sea-level sphere and lake levels from generation, the coarse mask (shore distance, openness, level, inland), the tide closed form. | **The biome system's sea level** and the topography stage's drainage (ADR 0054). Phases 2, 4 and 5 run on a per-body sea-level radius until this lands. |
| **4. Canonical water** | The query API, currents, canonical wakes, buoyancy as an opt-in component against Jolt, camera-medium decisions from queries. Tests: a recorded boat ride replays; two clients agree; buoyant crates settle. | Phases 2 and 3 (or the radius stand-in), `engine/physics` |
| **5. Visual ocean** | GPU cascades from the same coefficients, rings on the sphere to the horizon, shading, foam and whitecaps, aerial perspective, TAA integration, the hull clip mask, the far BRDF from orbit, the consistency test in CI, goldens at s = 0.01 and 1. | Phases 0 and 4 |
| **6. Underwater** | Fog and absorption, Snell's window, the waterline on the lens, the sun's refracted lobe; caustics later. | Phases 0, 4, 5 |
| **7. Spike, then clouds** (VCH-154) | 08-renderer's S6: a shell march with formations at a quarter of the pixels with reprojection, ground to orbit at s = 0.01 and 1, measured; the scale rule judged by eye. Then the feature: weather maps from the canonical channels, shadows, the cloudy sky view, 2D from orbit. An ADR for the technique. | Phase 1; parallel to 2-6 |
| **8. Precipitation and weather visuals** | Rain, snow, dust and ash streaks and fog by kind and wind; rain shafts; lightning; wet and snow-covered surfaces (an overlay, not a seventh terrain layer, VCH-146); precipitation kinds from composition. | Phases 1 and 7; composition's condensables |
| **9. Interaction visuals, lakes and rivers** | iWave ripples and spray from the canonical wake sources, shore surf and swash, lakes and rivers from drainage with flow. | Phases 3 and 5 |

The first two items to put in the backlog are phase 0 (the forward stage and camera medium are blockers for water,
glass and particles alike) and phases 1 and 2 together, because both water and clouds hang off the canonical wind and
the wave spike carries the most risk.

## 9. Questions for the owner

These touch the product; everything else above is engineering and stays with the dev lead.

1. **Tides at compressed scale.** Physical tides shrink with s_p (about 5 mm at s = 0.01). Recommendation: tide amplitude
   in meters from the physical records, timing from the scaled orbits, a creator multiplier. Yes or no?
2. **Flooding.** ADR 0054 keeps water static: dug holes and caves below sea level stay dry. With water bases and
   underwater exploration: is "a base's interior is dry because it is sealed, and nothing floods" right for now, with
   flooding as a later gameplay module?
3. **Weather in gameplay by default.** Wind on flight and sails is in. Should precipitation and storms also have default
   gameplay effects in the toolbox (visibility for AI, acid exposure, snow slowing movement), or only expose the
   canonical channels for games to use?
