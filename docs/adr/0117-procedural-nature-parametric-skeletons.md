# 0117: Procedural plants grow parametric skeletons; rocks are star-shaped solids; both are canonical models cached per key

Date: 2026-11-29

## Status

Accepted. Decides VCH-152 ([research](../research/vegetation-and-rocks.md), [spec](../specs/procedural-models/spec.md),
[guide](../guides/procedural-nature.md)). Feeds the scatter engine (VCH-159, ADR 0103's scatter seam) and the disk
cache (VCH-153). The plant lab (VCH-163) is its tool.

## Context

The owner wants plants, trees, bushes, grass, alien flora and rocks generated from parameters (branching and its
curvature, leaf and frond shapes, bark and color, growth rules), Earth-like or alien, beside handmade models placed by
the same rules; generated once from the seed and cached per galaxy; beautiful up close and cheap in bulk under the
GPU-driven renderer (ADR 0093) at the M5 Max target (ADR 0105). Generation is canonical data (a collider must be the
same for every player, a cache must regenerate the same bits); drawing is visual (ADR 0043).

The survey ([research](../research/vegetation-and-rocks.md)) compared L-systems, Weber-Penn parametric trees, space
colonization, self-organizing growth, SpeedTree-style node generators and inverse modeling for plants; SDF meshing,
displaced spheres and scanned-mesh deformation for rocks; procedural textures against scanned atlases; vertex-hierarchy
wind; LODs and impostors.

## Decision

1. **Plants are a skeleton, then a mesher.** A generator emits stems (polylines with radii, a parent and a level) and
   leaf cards (a frame, a size, an atlas cell); one shared mesher turns any skeleton into the LOD chain, the wind
   hierarchy and the materials. The first growth model, `veach:plant@1`, is parametric in the spirit of Weber and Penn
   (1995): a trunk and up to three branch levels with count, start, length, down angle, phyllotaxis (rotate), curve,
   wiggle, twist, gravity (tropism), taper and bulges, a crown shape, and leaves or fronds along stems, at their tips
   or in whorls. It is milliseconds per tree, steerable by intuitive numbers, and reaches alien forms with the same
   knobs (helices, coils, weeping, swollen stems, rings, fans, glow). Space colonization (Runions et al. 2007) and a
   Luau skeleton hook are later growth models on the same mesher (VCH-183); grammars (L-systems) can be written in
   that hook rather than built in.
2. **Rocks are star-shaped solids `r(direction)`.** `veach:rock@1` chips an ellipsoid with random planes
   (smooth-minimum'd, so `roundness` wears the edges), adds fractal or ridged noise and fine detail, strata and crystal
   spikes, and flattens a base, meshed on a spherified cube at four resolutions from one function (LODs nest,
   vertices are pure functions of their direction). Overhangs, arches and formations need a volume (an SDF through the
   voxel mesher) and are a later generator (VCH-182).
3. **Ground cover is clumps of bent cards** (`veach:grass@1`) whose blades, stalks, fronds or tendrils are drawn by the
   material from UV, so one small mesh is drawn hundreds of thousands of times by the scatter (VCH-159).
4. **Generators are data.** A generator is an id with a version in it (`veach:plant@1`), a `resolve` that validates
   parameters (unknown keys and out-of-range values are `nature.invalid_params` errors with the fix) and fills
   defaults, and a `generate(resolved, seed)`. Presets are named parameter sets a creator overrides key by key (RFC 7386
   merge). Games register their own generators. The cache key is a canonical hash of the id, the resolved parameters'
   canonical text and the seed (VCH-153's key). A new output for the same key is a new version.
5. **Canonical generation, visual drawing.** Generators use only `+ - * /`, `sqrt`, `floor`, `veach::dmath` and
   counter-based hashing keyed by stem paths (ADR 0043, 0044); each preset's model hash is committed in a test that
   runs on the macOS gate and on Windows CI. The materials (`NatureBark`, `NatureLeaf`, `NatureGrass`, `NatureRock`,
   engine/nature/shaders/nature_materials.slang) are visual: procedural looks from packed parameters, or a scan's
   textures when the material names one.
6. **Scanned atlases where they exist, procedural where they don't.** A material may name a scan (a folder under the
   local assets); it is cooked once to BC7 with coverage-preserving mips and cached. Without it the same parameters
   draw a procedural leaf, bark or rock. Alien flora is procedural by default; Earth-like presets name the owner's
   Quixel sets, which are never committed.
7. **LODs come from the skeleton; wind data is emitted now.** Each model has four LODs (fewer sides and segments,
   twigs dropped, leaves thinned and enlarged to keep the area) with a screen-size hint each, and per-vertex branch
   indices into a branch hierarchy (origin, axis, length, parent: Pivot Painter-style data). The renderer picks LODs
   with VCH-139 and bends with VCH-181; far trees become octahedral impostors baked from LOD 0 (VCH-180).
8. **A component is the feature** (ADR 0113): `ProceduralModel { preset, generator, params, seed, lod }` on an entity
   draws the model through the MeshStore (ADR 0072), one model per key shared by every entity, with
   `ProceduralModelInfo` reporting its key, triangles and errors. The engine owns it (`engine/nature`, canonical, no
   render or ECS dependency; `NatureModule` in runtime), since any game wants plants and rocks (ADR 0042).

## Consequences

- One mesher serves every growth model, so LOD, wind, impostors and caching are built once.
- Creators steer the look from JSON or Luau tables with immediate error messages; the plant lab shows a change on
  save. Parameters are a public API: changing what one does is a generator version bump.
- Leaves and grass are alpha-tested cards: cheap in triangles but they cost masked fragments in the visibility buffer
  (SP-16 measured it). Bulk scenes depend on LOD selection (VCH-139) and impostors (VCH-180).
- Generation runs on the calling thread today (1 to 37 ms per tree, 3 to 13 ms per rock at the default resolution); the scatter needs it on
  jobs and on disk (VCH-153).
- Rocks cannot overhang until VCH-182; crystal clusters are bumps on the solid, not facetted prisms.
- Presets that name scans look different on machines without them; tests hash the generated meshes, not the textures.

## Alternatives considered

- **L-systems as the core:** expressive and well studied, but creators steer them poorly (a grammar per species),
  geometry comes from turtle interpretation that still needs this mesher, and stochastic rules need care to stay
  canonical. Available through the Luau skeleton hook (VCH-183).
- **Space colonization or self-organizing growth as the core:** the most natural crowns and obstacle-aware growth,
  but seconds per tree at quality, less direct control, and harder alien extremes. Planned as a second growth model.
- **A SpeedTree-style node graph:** the best authoring for artists, but an editor-scale project; our parameters can
  become nodes later (VCH-151's editor applies).
- **SDF plus surface nets for every rock:** handles overhangs, but costs a volume per rock, makes LODs not nest and
  breaks the "vertex is a function of its direction" property; kept for formations (VCH-182).
- **Only scanned meshes (Megascans) placed by rules:** beautiful but finite, Earth-only, and not ours to commit; kept
  as the handmade-model path of ADR 0103's scatter items.
- **Nanite-style foliage (voxelized far clusters, skinned assemblies):** needs mesh-shader-class hardware and the
  ADR 0060 renderer; revisit when that renderer exists.
