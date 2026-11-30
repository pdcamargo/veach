# 02: Modular part grammars and procedural parts

Part of the ships research ([synthesis](00-synthesis.md)). The question: how independently generated parts (hull,
cockpit, wings, engines...) join into a ship that is valid and looks designed; which shape technique generates each
part; and how LODs, collision and materials follow. Decided in [ADR 0134](../../adr/0134-ships-are-records-of-generated-parts-at-sockets.md)
(the record and sockets) and [ADR 0135](../../adr/0135-ship-parts-are-lofted-hard-surface-sections.md) (the geometry).

## 1. Survey

### Assembly: parts at slots

- **No Man's Sky's descriptors.** A scene is a tree of authored parts; its DESCRIPTOR mirrors the tree and picks one
  child per group by "chance" weights (equal when all are 0), then recurses, seeded per object
  ([Step Mods DESCRIPTOR guide](https://stepmodifications.org/wiki/NMS:Reference_Guides/DESCRIPTOR_Files), community).
  Ships and creatures are combined from authored geometry parts, each picked by a predefined chance, with textures
  composited through the descriptor ([Game Developer](https://gamedeveloper.com/programming/what-the-code-of-i-no-man-s-sky-i-says-about-procedural-generation)).
  The Interceptor parts guide shows exclusion rules between slots ("unavailable on Core body", "combinations are
  limited to the following groups"; [community guide](https://hackmd.io/@Nefilm/nms-interceptor-parts-guide)). The
  variety is authored; the generator only chooses.
- **Spore's rigblocks.** Authored parts (a hand, a mouth, a wheel, a jet engine) with parametric deforms driven by
  handles, composed additively and baked for runtime; artists worked from part sets plus example models that fixed the
  style (Choy et al., "Rigblocks: Player-deformable Objects", SIGGRAPH 2007 sketch,
  [PDF](https://www.cs.cmu.edu/~ajw/s2007/0248-Rigblocks.pdf)). Paint is procedural across the assembled parts,
  splatted into one texture sheet so the joined model reads as one paint job ("Player-Driven Procedural Texturing",
  SIGGRAPH 2007 sketch, [archive](https://history.siggraph.org/learning/player-driven-procedural-texturing-by-debry-goffin-hecker-quigley-shodhan-et-al/)).
  Spore's building editor defined slot types (roof, body, window, door, chimney) with interchangeable parts, aiming at
  "something cool in three clicks" (Gingold, [Game Developer, 2008](https://www.gamedeveloper.com/game-platforms/gingold-talks-i-spore-i-s-magic-crayon-approach)).
- **KSP's attach nodes.** Stack and surface nodes with a size; parts keep symmetry counterparts
  ([KSP API AttachNode](https://anatid.github.io/XML-Documentation-for-the-KSP-API/class_attach_node.html),
  [Part](https://anatid.github.io/XML-Documentation-for-the-KSP-API/class_part.html)). A tree, not a graph: every part
  has one parent.
- **Star Citizen item ports** take one type and one size ([Ship components](https://starcitizen.tools/Ship_components));
  ships are split into ten or more detachable parts with damage states ([Design Notes: New Damage System](https://starcitizen.tools/Comm-Link:Design_Notes_-_New_Damage_System)).
- **X4 station modules** snap where compatible connection points line up ([X4 manual](https://wiki.egosoft.com/download/X4%20Foundations%20Wiki/Manual%20and%20Guides/X4%3A%20Foundations%20Manual/WebHome/X4_%20Foundations%20Manual.pdf?rev=1.1),
  pp. 95-118); Starfield requires a fixed set of modules and refuses a design with "unattached modules" (3P:
  [gamepressure](https://www.gamepressure.com/starfield/how-to-build-ships/zb10ecb)).

### Grammars, synthesis and style

- **Shape grammars** (Stiny and Gips, 1972, [overview](https://en.wikipedia.org/wiki/Shape_grammar)), **split
  grammars** with a control grammar choosing a style (Wonka et al., "Instant Architecture", SIGGRAPH 2003,
  [project](https://www.cg.tuwien.ac.at/research/publications/2003/Wonka-2003-Ins/)) and **CGA shape**: a mass model of
  volumes first, then context-sensitive splits into components (Müller et al., SIGGRAPH 2006,
  [archive](https://history.siggraph.org/?p=113547)). The mass-then-components order is the ship's hull-then-parts.
- **Procedural extrusions**: profiles swept up from a footprint into watertight roofs and overhangs (Kelly and Wonka,
  SIGGRAPH 2011, [archive](https://history.siggraph.org/?p=114798)); FrankenGAN adds style-synchronized detail to
  coarse masses (Kelly et al., SIGGRAPH Asia 2018, [project](https://geometry.cs.ucl.ac.uk/projects/2018/frankengan)).
- **Model synthesis and WFC**: blocks on a grid that respect an example's adjacencies (Merrell, I3D 2007,
  [page](https://paulmerrell.org/model-synthesis/)); WaveFunctionCollapse's tiled model with adjacency lists and tile
  symmetry ([Gumin](https://github.com/mxgmn/WaveFunctionCollapse)); Bad North's tiles scanned for valid edge
  connections and Townscaper's corner modules ([Game Developer, How Townscaper Works](https://www.gamedeveloper.com/game-platforms/how-townscaper-works-a-story-four-games-in-the-making)).
  Good for interiors on a grid ([04](04-interiors.md)); a ship's exterior is a tree of a dozen parts, not a lattice.
- **Assembly-based modeling**: search parts, cut and composite (Funkhouser et al., "Modeling by Example", SIGGRAPH
  2004, [project](https://pixl.cs.princeton.edu/pubs/Funkhouser_2004_MBE/index.php)); suggest parts that fit
  semantically and stylistically (Chaudhuri et al., SIGGRAPH 2011, [project](https://www.cs.cornell.edu/~sidch/projects/assembly/));
  **a Bayesian network with latent style variables** keeps component choices compatible, 100 training airplanes giving
  1,267 new ones (Kalogerakis et al., SIGGRAPH 2012, [PDF](https://geometry.stanford.edu/lgl_2024/papers/kckk-pmcss-12/kckk-pmcss-12.pdf));
  recombination under contact and symmetry constraints (Jain et al., Eurographics 2012,
  [EG library](https://diglib.eg.org/items/bb90d6c9-1e28-4dd4-bfc7-83d7e576f733)). The lesson for Veach: one shared
  latent style, sampled first, conditions every part.
- **Avorion** generates NPC ships and stations "based on styles", ships of one style resembling each other
  ([avorion.net](https://avorion.net)); Starfield's manufacturers are style families (3P:
  [RPG Site](https://www.rpgsite.net/feature/14777-starfield-ship-manufacturers-shipyard-locations-and-all-unique-ship-parts)).

### Steering toward good results

- **Score and search**: MCMC over a grammar's derivations toward a target (Talton et al., "Metropolis Procedural
  Modeling", SIGGRAPH 2011, [archive](https://history.siggraph.org/?p=114793)); scoring partial models so poor branches
  die early (Ritchie et al., SIGGRAPH 2015, [archive](https://history.siggraph.org/?p=112746)); spaceships evolved under
  designer constraints, hull, weapons and thrusters encoded by CPPNs (Liapis, Yannakakis, Togelius, IEEE CIG 2011,
  [ITU](https://researcher.itu.dk/en/publications/neuroevolutionary-constrained-optimization-for-content-creation/)).
- **Kate Compton**: write down what "good" looks like and the hard constraints, then build an "artist in a box" from
  how a person makes the thing ([So you want to build a generator](http://www.galaxykate.com/buildagenerator-kcompton.pdf));
  beware "10,000 bowls of oatmeal", outputs that are unique but look the same
  ([Practical procedural generation](https://gamedeveloper.com/design/practical-procedural-generation-for-everyone-)).

### Shape techniques for hard-surface parts

- **Extrude-and-greeble**: start from a box, extrude front and rear faces with random transforms, add asymmetric
  extrusions, place engines, antennas and turrets by face orientation, mirror, bevel; greebles as a normal map
  (Davies, [SpaceshipGenerator](https://github.com/a1studmuffin/SpaceshipGenerator)). A Houdini equivalent slices along
  edge loops and extrudes to random heights, finer slices for greebles ([SideFX forum](https://www.sidefx.com/forum/topic/74535/)).
  Fast and recognizably "spaceship", but every output has the same blocky language and no part structure.
- **Lofts, sweeps and lathes**: cross-sections along a spine (hulls, nacelles, tanks), airfoil sections along a span
  (wings, fins), a profile revolved (engines, nozzles). Kelly's extrusions are the architectural cousin. Parameters map
  one-to-one to what a designer says (length, width, taper, sweep, dihedral); LODs come from sampling the same
  surfaces more coarsely, as ADR 0117's plant LODs come from the skeleton.
- **SDFs and meshing**: smooth unions, rounding, symmetry and repetition of primitives ([Quilez, distance
  functions](https://iquilezles.org/articles/distfunctions/)); Dreams sculptures are lists of SDF edits combined with
  soft min and max (Evans, "Learning from Failure", SIGGRAPH 2015,
  [slides](https://advances.realtimerendering.com/s2015/AlexEvans_SIGGRAPH-2015-sml.pdf)). Meshing loses hard edges
  unless the mesher keeps them: dual contouring keeps sharp features (Ju et al., SIGGRAPH 2002,
  [archive](https://history.siggraph.org/?p=118419)); surface nets bevel edges, marching cubes costs four times the
  vertices on Lysenko's demo ([0fps](https://0fps.net/2012/07/12/smooth-voxel-terrain-part-2/)). Right for organic
  (living) ships and blended joints, wrong as the default for panelled hulls.
- **CSG on meshes**: booleans on generated meshes are fragile (coplanar faces, slivers) and their output is hard to
  give clean UVs; nothing in the survey uses mesh booleans at runtime.
- **Kitbashing authored pieces**: NMS's and Spore's way, and the artist's default. Finite, but the pieces carry the
  quality; meshoptimizer gives LODs for authored meshes (`meshopt_simplify` with attributes, error metrics for LOD
  choice; [meshoptimizer](https://meshoptimizer.org/)).

### Surface detail

- **Trim sheets**: a standardized trim layout and normal-map structure with a UV script and a variation shader
  (Olsen, "The Ultimate Trim", GDC 2015, [GDC Vault](https://gdcvault.com/play/1022323/The-Ultimate-Trim-Texturing-Techniques)).
  Generated sections have natural UVs (u along the spine, v around the profile), which is what a trim sheet needs.
- **Mesh decals**: projected decals pasted as optimized geometry on Alien: Isolation ([Oakley](https://andyoakley-techart-portfolio.blogspot.com/2024/05/decal-tool-on-alien-isolation.html)).

## 2. Comparison for Veach

| Technique | Variety | Control by numbers | Canonical, cheap to regenerate | LODs | Collision | Fits sockets | Verdict |
|---|---|---|---|---|---|---|---|
| Authored part sets picked by seed (NMS) | finite, high quality | low (pick only) | yes (a pick) | authored or simplified | authored | yes | **supported** as kitbash generators |
| Extrude-and-greeble (Davies) | high, one language | medium | yes | hard (topology changes) | hull of the result | weak (no structure) | a detail generator at most |
| **Lofts, sweeps, lathes** | high, many languages by profile family | **high** | **yes, tiny inputs** | **from the same surfaces** | **convex per section** | **yes: sections end at sockets** | **default** |
| SDF + dual contouring / surface nets | very high, organic | high | yes (CPU), costly | nested resolutions | mesh or hull | yes | **organic family, later** |
| Mesh CSG | high | medium | fragile | hard | hard | yes | rejected |
| Grammars / WFC over modules | high on lattices | medium | yes | per module | per module | n/a | **interiors** ([04](04-interiors.md)) |

## 3. Recommendation

### The grammar: a socket tree

The dev lead's proposal holds, with these refinements:

1. **The hull is the root part, and sockets come from parts.** The hull generator emits sockets from its resolved
   parameters (a longer hull has its wing sockets further back); any part may have its own (a wing's tip and weapon
   sockets, an engine's exhaust). A ship is a tree, as KSP's vessels are; depth stays small (hull, part, sub-part).
2. **A socket** is `{name, kind, size, transform, mirror, required, envelope}`: `kind` from a small open set
   (`cockpit`, `wing`, `engine`, `thruster`, `utility`, `weapon`, `gear`, `door`, `hangar`; games add kinds), `size`
   an integer class whose characteristic length grows by √2 per class (class 1 about 1 m across, class 8 about 11 m),
   `transform` in the parent part's space with the part's +Z out of the socket, `mirror` the twin socket's name, and
   `envelope` the box a fitted part must stay inside.
3. **A part declares what it fits**: `fits: [{kind, sizes}]`. It is generated for the socket it sits in: the socket's
   size and envelope are inputs, so the same wing record becomes a size-3 or size-4 wing. Items keep their own size
   class; a size mismatch is a validation error with the fix ("this wing is size 3; the socket takes 4 to 5").
4. **Symmetry is a socket pair.** The record fills one side; the twin gets the same part, seed and parameters,
   mirrored across the parent's YZ plane (x to -x, winding flipped by the mesher). A record may fill the twin
   separately only where the hull marks the pair `asymmetric_allowed` (the review packet asks whether players can).
5. **Envelopes make most overlaps impossible by construction.** Each socket's envelope is disjoint from the hull's
   body and from its siblings' envelopes (the hull generator guarantees it); a part generator clamps its extents to
   the envelope. The validator still checks pairwise convex overlap of the generated sections, which is cheap at
   a dozen parts.
6. **Joints are collars, not booleans.** Every socket has a collar (a short flange, ring or fairing the parent's mesher
   builds around the opening) that the child overlaps; seams hide under it. No mesh CSG anywhere.

### Style: shape language travels with the part, paint stays with the ship

A ship has a **style**: a style family (a generator id, `space:style.industrial@1`) plus a style seed. Resolving it
gives two things, kept apart on purpose:

- **Shape language**: the profile family (superellipse exponent, chamfer ratio), angularity, panel density, greeble
  density and kinds, nozzle shapes, canopy shape. These are part parameters: when a part is generated for a ship, its
  style's shape values fill the part's defaults and are written into the part record. A salvaged wing keeps its
  shape on another ship, which is what an item should do.
- **Paint**: palette (base, secondary, accent, emissive), pattern, decals (insignia, numbers), wear and dirt. The
  host ship's, applied at draw time through material parameters (visual tier). A part moved to another ship takes
  that ship's paint, so a ship of mixed parts still reads as one.

This is Kalogerakis et al.'s latent style variable made explicit, with Spore's whole-model paint. The palette
generator picks colors in a perceptual space from harmony rules (analogous or complementary hues, one accent,
lightness contrast between base and secondary); faction and manufacturer looks are style families a game registers.

### Validity: rules with fixes

A ship record is valid when every required socket is filled (cockpit, at least one engine, and what the type
requires), every part fits its socket's kind and size, no two parts' convex sections overlap beyond tolerance, gear
contact points sit below the hull with clearance, thrust-to-weight for hovering exceeds the type's minimum at the
heaviest gravity the game allows, and power draw fits the reactor (when the game's rules use power). Each failure is
an `Error{code, message, hint}` (`ship.socket_mismatch`, `ship.part_overlap`, `ship.missing_part`,
`ship.underpowered`, codes added when the spike builds them); warnings (heavy, slow, unbalanced) do not block.
Starfield's flight check is the precedent; its random interior doors are the anti-precedent (everything the validator
decides is shown before it is applied).

### Looking good: types as envelopes, generated ships scored

- **Types bound proportions.** A ship type gives ranges for length, width to length, height to length and how much
  of the silhouette parts may add; the hull generator samples within them.
- **The ship generator scores candidates.** For NPC and found ships, the generator makes N candidate records from
  `hash(seed, i)` (N fixed per type, say 8), scores each canonically (silhouette ratios inside the type's sweet spot,
  center of thrust near the center of mass, part sizes in proportion to the hull, no tiny wings on huge hulls, enough
  difference from the previous candidate's silhouette class) and keeps the best, ties broken by index. Bounded,
  deterministic, and Compton's "what good looks like" written down as code. Search beyond best-of-N (Talton's MCMC,
  Ritchie's SMC) is not needed for a dozen discrete choices.
- **Against oatmeal**: variety comes from structure (which parts exist, how many engines, wing families), not only
  from continuous parameters; each type has several hull families and each socket kind several part generators.

### Shape generation

The default is **lofted hard-surface sections**, decided in [ADR 0135](../../adr/0135-ship-parts-are-lofted-hard-surface-sections.md):

- A part generator emits **sections**, the ship equivalent of ADR 0117's plant skeleton: lofts (profiles along a
  spine curve: hulls, pods, nacelles, tanks), wings (airfoil-like profiles along a span with sweep, dihedral, taper,
  twist), lathes (a profile revolved: nozzles, intakes, turrets, domes) and boxes with chamfers (plates, frames); plus
  sockets, collars, greeble anchors and material regions (hull, trim, glass, emissive, nozzle).
- One **hard-surface mesher** turns any sections into the LOD chain, with sharp creases where the profile has
  corners and smooth shading where it does not, UVs along and around each section, and per-vertex region and panel
  ids for the material.
- **Greebles** (vents, panels, antennas, radiators, pipes, lights) are small pieces placed on sections by rules
  (area, facing, the style's greeble density), drawn as instances of a small kit of generated or authored pieces.
- **Kitbash generators** return a cooked authored mesh with socket markers, for a game's handmade parts.
- **SDF parts** (organic hulls for living ships, blended joints) come later as a second family meshed by the voxel
  mesher, as ADR 0117 keeps SDF rocks for formations (VCH-182).

### LODs

Each part has four LODs from its sections (fewer profile and spine samples, greebles dropped then baked into the
material, collars simplified), with a screen-size hint each, as ADR 0117's models do. A ship far away merges its
parts' LOD 3 into one mesh per ship (one draw, one record), and a distant ship is a few dozen triangles or a lit
point. Kitbash pieces get LODs from meshoptimizer.

### Collision from parts

A ship's collider is a compound of convex hulls, one per section (a loft section's hull is its sampled profile rings
at LOD 2), built canonically from the same parameters, so every machine agrees on what a ship hits. The engine's
physics shapes are box, sphere, capsule, offset, mesh and height field today; convex hulls and static compounds are
an engine addition (Jolt has both), part of SP-ship-2. Landing gear adds contact points or small shapes per foot.

### Materials

One hull material (a Slang module like `NatureRock`) draws panel lines from the section UVs and panel ids, the
palette per region, decals from an atlas, edge wear by curvature and dirt by cavity (both baked per vertex by the
mesher), emissive lights and engine glow, glass with a fresnel. Paint parameters ride in the instance's material
data, so two ships of the same parts share meshes and differ only in paint.
