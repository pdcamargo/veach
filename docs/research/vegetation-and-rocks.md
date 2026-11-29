# Procedural vegetation and rocks (VCH-152)

The owner asked for plants, trees, bushes, grass, alien flora and rocks generated from parameters (branching and its
curvature, leaf and frond shapes, bark and color, growth rules), Earth-like or alien, alongside handmade models placed
by the same rules; generated once from the seed and cached per galaxy (VCH-153); beautiful up close and cheap in bulk
under the GPU-driven renderer (ADR 0093) at 90-120 fps on the M5 Max (ADR 0105). This note surveys the techniques,
compares them, recommends one and describes the prototype that proves it. Decision:
[ADR 0117](../adr/0117-procedural-nature-parametric-skeletons.md). Spec: [procedural models](../specs/procedural-models/spec.md).
Guide: [procedural nature](../guides/procedural-nature.md). Screenshots and numbers: [findings](spikes/vegetation/README.md).

## 1. Survey

### Plants

- **L-systems** (Prusinkiewicz and Lindenmayer, *The Algorithmic Beauty of Plants*, 1990,
  algorithmicbotany.org/papers/abop/abop.pdf). Bracketed, stochastic and parametric rewriting grammars interpreted by a
  turtle. Very expressive (herbs, inflorescences, phyllotaxis), but each species is a grammar: a creator steers it by
  editing rules, not numbers, and the turtle still needs a mesher. Stochastic rules are canonical only if the rule
  choice is a counter-based hash, not a shared stream.
- **Weber-Penn parametric trees** (Weber and Penn, "Creation and Rendering of Realistic Trees", SIGGRAPH 1995,
  courses.cs.duke.edu/fall02/cps124/resources/p119-weber.pdf). Global parameters (shape, levels, ratio, flare, lobes,
  leaves, prune envelope, attraction up) and per-level ones (`nLength`, `nCurve`, `nCurveBack`, `nCurveV`, `nBranches`,
  `nDownAngle`, `nRotate`, `nSegSplits`, `nSplitAngle`, `nTaper`). Recursive stems, about 40 numbers per tree, 5,000
  to 100,000 facets; the paper rejects discrete LODs for "resolution waves" and degrades stems to lines and leaves to
  points instead. Implemented in Blender's Sapling add-on. Wind in the paper is time-varying curvature with a random
  phase per stem.
- **Space colonization** (Runions, Lane and Prusinkiewicz, Eurographics NPH 2007,
  algorithmicbotany.org/papers/colonization.egwnp2007.pdf). Attraction points fill a crown envelope; nodes grow toward
  the points that influence them; reached points die. Radius of influence, kill distance and node spacing set the
  character (12,000 points give smooth trees, 375 gnarly ones); radii from the pipe model. Seconds to minutes per tree
  in 2007. Obstacles by removing points: the natural way to grow around rocks and buildings.
- **Self-organizing trees** (Pałubicki et al., SIGGRAPH 2009). Buds compete for light (shadow propagation in a voxel
  grid) or space; resource allocation gives apical control. The most natural forms and environment response, about
  1,000 to 700,000 metamers, interactive with brushes; harder to art-direct to a target silhouette.
- **Inverse procedural modeling** (Stava et al., CGF 2014; later learned L-systems and TreePartNet). Fits a
  developmental model's 24 parameters to an example by MCMC. Useful to turn scans or photos into parameters; not a
  runtime technique.
- **Production tools.** SpeedTree (node generators per level, discrete plus "smooth" LODs, 360° billboards,
  vertex-shader wind with a simple far mode; commercial, Unity-owned). ez-tree (MIT, three.js): `branch.levels/angle/
  children/force/gnarliness/length/radius/sections/segments/start/taper/twist`, `leaves.type/billboard/angle/count/
  start/size/sizeVariance/tint`, LODs from one skeleton by striding sections and leaves. The Grove (growth simulation
  with light, gravity and pruning; twigs instanced). Houdini Labs tree tools (trunk, branch, placer and leaf nodes).
  Unreal's experimental Procedural Vegetation Editor (PCG graph: Grower, Graft, modifiers, mesh builder, exports
  Nanite Foliage and dynamic wind) and Nanite Foliage (assemblies of up to 65k part instances, skinned wind bones,
  far clusters as voxel bricks; 41 M triangles from 12 parts in a demo tree, 500,000 trees in the demo).

### Shipped games

- **No Man's Sky**: a code analysis found artist-made part kits combined by chance and layered textures for creatures
  and ships; that flora uses the same kits is reported but unverified. The lesson: alien variety comes from
  recombination and color more than from simulation.
- **Horizon Zero Dawn** (van Muijden, GDC 2017; Sanders, GDC 2018): all vegetation placed on the GPU at run time from
  density maps and rules (500+ asset types, 100k+ objects, about 250 µs), a global wind field, three motion levels
  (trunk, branches, leaves), grass tilted toward a camera looking down.
- **Ghost of Tsushima** (Wohllaib, GDC 2021): grass blades generated in compute per tile (position, clump facing and
  color from a Voronoi clump pattern, height, tilt, bend), each a cubic Bézier with 15 vertices up close and 7 far,
  rounded normals, a far texture on the terrain.
- **Far Cry 5** (Carrier, GDC 2018): Houdini tools for biomes and cliff rocks; species compete for ground.
- **Starfield, Star Citizen**: biome maps per planet pick textures, grass, plants and rocks; flora chosen by planet
  conditions.

### Rocks

- **SDF and noise, meshed** (Quilez, "fBM detail in SDFs"): add octaves of detail as smooth unions and intersections
  of sphere grids so the field stays a distance; meshed by marching cubes or surface nets. Overhangs, arches, pillars,
  holes. A volume per rock; LODs from coarser grids do not nest.
- **Displaced spheres / star-shaped solids**: a radius per direction (an ellipsoid, chipped by planes, noise), meshed
  on a subdivided sphere or cube. No overhangs, but cheap, LODs nest (every vertex is a function of its direction) and
  the mesh is clean.
- **Offline pipelines** (Houdini: Voronoi fracture, Worley noise, VDB remesh, bake to low poly): minutes per rock, for
  hero assets.
- **Scanned meshes deformed**: Megascans rocks bent and rescaled; beautiful but finite and Earth-only.

### Textures, wind, LOD

- **Bark and leaves**: scanned atlases (Megascans, SpeedTree) dominate for Earth-like leaves; fully procedural leaf
  atlases tend to look procedural. Procedural bark (Substance-style) is practical. For alien flora there is nothing to
  scan.
- **Wind**: Crysis (GPU Gems 3 ch. 16): main bending of the whole plant plus detail bending from per-vertex stiffness
  and phase, with cheap triangle waves. Pivot Painter 2: per-element pivots and axes baked so a shader can rotate each
  branch about its own origin; Nanite Foliage moves this to skinned bones.
- **LOD and impostors**: discrete mesh LODs with leaves thinned and enlarged (SpeedTree, ez-tree), cross-faded; far
  trees as billboards or octahedral impostors (Brucks 2018: a hemi-octahedral atlas of views with depth, three frames
  blended; used for Fortnite's trees).

## 2. Comparison

| Technique | Quality up close | Generation cost | Runtime cost | Determinism | Creator control | Alien range |
|---|---|---|---|---|---|---|
| L-systems | high for herbs and flowers; trees need tuning | ms | mesher's | canonical with hashed rule choice | low: grammars | high but hard to aim |
| Weber-Penn parametric | good; regular without care | **1-30 ms** per tree | mesher's | **canonical, simple** | **high: ~40 intuitive numbers** | **high** (twist, tropism, bulges, leaf shapes) |
| Space colonization | very natural crowns, obstacle-aware | 0.1-several s | mesher's | canonical (fixed order) | medium: envelope and spacing | medium |
| Self-organizing growth | the most natural, environment-aware | s to min | mesher's | canonical with care | low-medium | medium |
| SpeedTree-style node graph | excellent (artist-driven) | ms | mesher's | depends | high, needs an editor | medium |
| SDF rocks | excellent, overhangs | 10-100 ms (volume) | mesh | canonical | high | **highest** |
| Star-shaped rocks | good boulders and chips | **2-15 ms** | mesh, nested LODs | **canonical** | high | medium (no overhangs) |
| Scanned meshes placed by rules | best (Earth only) | 0 | mesh | n/a | low | none |
| Scanned leaf/bark atlases | best for Earth-like | cook once | texture | visual tier | pick a set | none |
| Procedural leaf/bark materials | good stylized | 0 | shader ALU | visual tier | high | **high** |

Rendering is the same for every plant technique once a skeleton exists: generalized cylinders for stems,
alpha-tested cards for leaves, LODs, impostors, wind. That is why the mesher, not the growth model, is the investment.

## 3. Recommendation

**A skeleton-plus-mesher architecture with a Weber-Penn-style parametric growth model first; rocks as star-shaped
solids; ground cover as material-drawn card clumps; scanned atlases for Earth-like presets and procedural materials
for everything else.** ([ADR 0117](../adr/0117-procedural-nature-parametric-skeletons.md))

- It is fast enough to generate a galaxy's species at first visit (milliseconds per model; the cache then makes it
  free), canonical with ordinary care, and steered by numbers a creator (or an agent) understands.
- The same knobs reach alien forms: twist turns branches into helices, negative gravity weeps, bulges swell stems into
  succulents, leaf shape parameters give rings, fans, spikes and fronds, colors and glow do the rest.
- Every later growth model (space colonization for natural crowns and obstacles, a Luau skeleton hook for grammars
  and creators' own rules, VCH-183) plugs into the same mesher and inherits LODs, wind data, impostors and caching.
- Rocks: chipped, noised, layered ellipsoids cover boulders, chips, strata and crystal-like clusters cheaply with
  nesting LODs; formations with overhangs get an SDF generator through the voxel mesher (VCH-182).

What would change it: if creators want specific real species more than variety, a node graph over the same parameters
(the editor, VCH-151) would be the next step, not a different core; if the toolbox needs trees that grow around
bases and rocks, space colonization moves up.

## 4. The data model for creators

A scatter item (ADR 0103) is either a handmade model or a **generator id plus parameters**; the same pair is a
component on any entity:

```json
{ "generator": "veach:plant@1", "params": { "height_m": 9, "levels": [ ... ], "leaves": { "shape": "fan" } }, "weight": 3, "size_m": [6, 14], "collides": true }
{ "preset": "veach:oak", "params": { "leaves": { "color": [0.3, 0.1, 0.4] } } }
```

```lua
e:set(c.ProceduralModel, { preset = "veach:alien_spiral", generator = "", params = '{"trunk": {"twist": 900}}', seed = "3", lod = 0 })
```

- **Generator ids carry their version** (`veach:plant@1`). A generator validates its parameters and fills defaults
  (`resolve`); errors name the path and the fix. Games register their own generators (C++ today; Luau skeleton
  generators with VCH-183).
- **Presets** are named parameter sets merged key by key (RFC 7386): a biome says "an oak, purple" without restating
  forty numbers. Arrays (branch levels) replace whole.
- **Species per planet**: the scatter engine (VCH-159) derives a species' seed from the planet and the item
  (`hash(planet seed, biome, scatter set, item)`), and may perturb parameters within ranges a biome declares (a
  later field of the scatter item: `vary: {"leaves.color": 0.1}`), so each planet's oaks differ but one planet's oaks
  match. Placement then picks a few seeds per species (variants) so a forest shares a handful of meshes.

### The scatter seam (ADR 0103, VCH-159)

`collides` items are placed canonically on the CPU (ids from cell and index, colliders from the model's LOD 0 or a
coarser collision LOD, harvestable), and their models must be canonical, which these are; visual items (grass,
pebbles) are placed on the GPU from the same rules and draw the model's LODs by distance (VCH-139). The scatter asks
`NatureModels` for a model by key and receives its meshes; it never generates per instance.

### The disk cache seam (VCH-153)

The cache key is `hash(id with version, canonical text of the resolved parameters, seed)` (`Generators::key`), so a
cache entry is valid for exactly one output. VCH-153 adds: serialization of a `Model` (its LODs, branches and materials:
plain arrays, a magic and a format version), a per-galaxy directory of entries keyed by that hash, generation on the
job system when a galaxy is first visited, eviction of galaxies left behind and regeneration on revisit (same key,
same bits: the committed preset hashes are the contract). Impostor atlases (VCH-180) are visual-tier entries keyed by
the model key plus the renderer's bake version.

## 5. The prototype

- `engine/nature` (canonical): `veach:plant@1`, `veach:rock@1`, `veach:grass@1`, 20 presets (7 Earth-like plants, 4
  alien plants, 6 rocks, 3 ground covers), parameter validation, model hash, cache key.
- `engine/nature/shaders/nature_materials.slang`: `NatureLeaf` (a leaf shape from 12 packed parameters, or an atlas
  sprite), `NatureBark` (furrows, plates, lichen, or a scan with its normal map), `NatureGrass` (blades, stalks,
  fronds, tendrils from UV), `NatureRock` (two colors, banding, grit, cavities and moss, or a triplanar scan).
- `engine/runtime` `NatureModule`: the `ProceduralModel` component, one model per key, the scans' BC7 cook and cache.
- `apps/plant-lab`: rows of specimens from a JSON file that rebuild on save, an orbit camera, ground and ground cover,
  sun shadows and TAA. The next task (VCH-163) grows it into the full tool.

Numbers and screenshots: [findings](spikes/vegetation/README.md). The short version (approximate, a loaded
machine): trees generate in 1 to 37 ms on one thread with 0.8k to 25k triangles at LOD 0 and 3 to 6 percent of that
at LOD 3; rocks in 3 to 13 ms at 19,200 triangles (the 64-resolution crystal 193 ms); a grass clump is 42 to 54
triangles and generates in under 0.1 ms.

## 6. Open items

- LOD selection and draw distances (VCH-139); octahedral impostors baked from LOD 0 (VCH-180); wind from the branch
  hierarchy in the visibility pass (VCH-181).
- SDF rock formations (VCH-182); space colonization and Luau skeleton generators (VCH-183).
- Generation on jobs, the disk cache, background generation (VCH-153); the scatter (VCH-159).
- Looks: leaf translucency (the BRDF has none), branch collars, crystal facets, grass blades as geometry up close
  (Ghost of Tsushima style) instead of cards; the owner's feedback on the screenshots decides the order.
