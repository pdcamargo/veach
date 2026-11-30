# Grass research: how games draw dense, natural, moving grass

Date: 2026-11-30. Why: the owner's playtest of the slice: "our grass sucks visually and it also sparkles way more than
the trees ... too separated, doesn't look natural like a unit ... basically rectangles of grass blades spread in a
bunch", pointing at SimonDev's video on Ghost of Tsushima's technique and at No Man's Sky
([references](../references/grass/)). Decision: [ADR 0137](../../adr/0137-grass-is-geometric-blades-on-world-tiles.md);
findings and screenshots of what was built: [spike](../spikes/grass/README.md).

Talk recordings (GDC Vault, YouTube) could not be watched; facts below come from slides, papers and code that were
read. "Unverified" marks what only a secondary write-up states.

## What we had

Each cover set placed clumps (`veach:grass@1`): 16 bent cards around a center, each card drawing up to 18 blades in
the `NatureGrass` material's alpha test, 1.6 clumps a square meter out to 110 m, thinned in three tiers by id. From
the meadow bookmark it reads as tufts with ground between them (the owner's "rectangles"), and sub-pixel blades in an
alpha test are the classic sparkle source even after ADR 0133's band-limiting.

## Sources and what each contributes

**Ghost of Tsushima, "Procedural Grass in Ghost of Tsushima"** (Eric Wohllaib, Sucker Punch, GDC 2021;
[session](https://gdcvault.com/play/1027214), slide text:
[draft deck](https://archive.thedatadungeon.com/ghost_of_tsushima_2020/documents/gdc_2021/gdc_2021_procedural_grass_in_got.pdf),
[annotated re-presentation](https://origami.projet.liris.cnrs.fr/topics/gdl/gdl_talk_49/GDL26.03_2025.pdf)).
- Cards rejected for "overdraw, low density feeling". Budget: "1M grass blades / 83k rendered / 2.5 ms (PS4)".
- Tiles with height, ground-texture, grass-type and grass-height maps. A compute pass, one lane per blade: lane id to a
  jittered grid position, distance and frustum cull, read type and height, drop lanes with no grass, occlusion cull;
  writes per-blade data (position, facing, wind strength, hash, type, clump facing and color, height, width, tilt,
  bend, side curve) for an indirect draw.
- Blade: a cubic Bézier, midpoints from tilt and bend, end from tilt, facing and length; normals from the curve's
  derivative crossed with the width direction; 15 vertices near, 7 far, blades removed before the LOD transition,
  geometry interpolated across it.
- Rounded normals ("side curve"); edge-on blades shifted in view space so the field doesn't look empty at glancing
  views; specular anti-aliasing by lerping the normal to the clump's (ground's) normal and lowering gloss with
  distance; translucency and AO constants; color from a texture of colors and alternates.
- Wind: Perlin noise for intensity scrolled along the wind, curl noise on direction. Clumping by Voronoi cells
  (height, direction and color per clump). Far grass is a texture on the terrain. No motion vectors ("we don't have
  velocity"). Shadows: an imposter (terrain deformed to grass height, dithered) plus screen-space shadows.

**SimonDev, Quick_Grass** (three.js, 2023; [code](https://github.com/simondevyoutube/Quick_Grass)): 10 m patches of
3,072 instanced blades each, high LOD (6 segments, 14 vertices a side) within 15 m and 1 segment beyond, nothing past
100 m; blades **fade by shrinking**, not by alpha; per-blade hash of world XZ for angle, height, lean and shade; wind
from two value-noise lookups (direction, strength); player push with a smoothstep falloff; two normals rotated about
the blade's axis blended across its width; view-space thickening
`x += easeOut(1 - dot(N, V), 4) * side * width`; normals bent toward up with distance; base-to-tip gradient; AO
`mix(0.25, 1, h^2)`; wrap diffuse and a fake back-scatter.

**Serious Sam 4, "4 Million Acres"** (Croteam, GDC 2019;
[slides](https://gpuopen.com/gdc-presentations/2019/gdc-2019-agtd2-4-million-acres-serious-sam-4.pdf)): true geometry,
about 7 triangles a blade, pre-batched in grids of several densities; the vertex shader samples the splatted ground
**color**, so blades take the floor's albedo and the field matches the terrain.

**Outerra** ([2012](https://outerra.blogspot.com/2012/05/procedural-grass-rendering.html)): 3-segment strips (7
vertices), each LOD level halves the blades and doubles their width; 400k+ blades to 45 m; far terrain shaded as the
grass canopy's envelope.

**Jahrmann and Wimmer, "Responsive Real-Time Grass Rendering for General 3D Scenes"** (I3D 2017;
[paper](https://www.cg.tuwien.ac.at/research/publications/2017/JAHRMANN-2017-RRTG/JAHRMANN-2017-RRTG-draft.pdf)):
Bézier blades simulated in compute (gravity, recovery, wind, sphere collisions); blades narrower than about 3 pixels
are forced to quads against aliasing; orientation, frustum, distance (by id) and occlusion culling: 43k of 398k blades
drawn, 2.1 ms of drawing on a GTX 780M; distance culling by id pops without a fade.

**Horizon Zero Dawn / Forbidden West** (Guerrilla:
[procedural placement, GDC 2017](https://www.guerrilla-games.com/media/News/Files/GDC2017_VanMuijden_GPUBasedProceduralPlacementInHorizonZeroDawn.pdf),
[deferred texturing, GDC 2022](https://www.guerrilla-games.com/read/adventures-with-deferred-texturing-in-horizon-forbidden-west)):
placement from density maps of 0.5 to 2 m texels by dithered thresholds on the GPU (100,000+ objects, about 0.25 ms);
grass is placed meshes. Forbidden West moved foliage to a **visibility buffer** because alpha-tested foliage's
depth-prepass and quad overdraw were the cost (tall grass at 4K on PS5: pixel waves 330k to 86k). That is Veach's
renderer already (ADR 0093): geometric blades go through it without an alpha test.

**Unreal**: Landscape Grass Types (density per variety, cull distances fading through a per-instance fade;
[docs](https://dev.epicgames.com/documentation/unreal-engine/open-world-tools-property-reference-in-unreal-engine));
experimental Nanite Foliage voxelizes distant clusters and skins wind
([docs](https://dev.epicgames.com/documentation/en-us/unreal-engine/nanite-foliage)): a heavier route than we need.

**No Man's Sky, Zelda: Breath of the Wild, Far Cry 5, Frostbite**: no technical source found. From the owner's NMS
screenshots: a continuous carpet of wide, soft blades in one hue with a gradient toward the tips, ground hidden,
the far field merging into the terrain's color; reacts to the player. Far Cry 5's grass follows a wind vector map
and the terrain's humidity ([PlayStation blog](https://blog.playstation.com/2018/03/22/the-procedural-world-generation-of-far-cry-5/)).

**Specular anti-aliasing**: Kaplanyan, Hill, Patney and Lefohn, "Filtering Distributions of Normals for Shading
Antialiasing" (HPG 2016; [paper](https://research.nvidia.com/publication/2016-06_filtering-distributions-normals-shading-antialiasing)),
after Toksvig and Hill: widen roughness by the normal's variance over the pixel. For grass the cheap equivalent is
GoT's: lerp blade normals toward the ground's and raise roughness with distance.

**Why cards sparkle and blades don't (as much)**: an alpha-tested card's edges are texels, not triangle edges, so its
coverage changes discretely as the sample point moves and recedes into nothing with distance (Wyman and McGuire,
"Hashed Alpha Testing", I3D 2017, [paper](https://research.nvidia.com/labs/rtr/publication/wyman2017hashed)); temporal AA
cannot hold sub-pixel patterns wider than its neighborhood (ADR 0133's finding). A geometric blade's edges are triangle
edges that the jitter samples consistently, so temporal AA resolves them; what still aliases is geometry thinner
than a pixel (so far blades must thin out and widen, GoT, Outerra, Jahrmann) and glossy normals (so the specular
fades toward the ground's).

**Interaction**: per-blade simulation (Jahrmann) or, in production, a top-down interaction texture around the player
that bodies stamp and that recovers over time (Uncharted 4's technique as reused in Slime Rancher 2,
[article](https://gamedeveloper.com/design/slime-rancher-2-snow-particle-effects); unverified for GoT and Horizon).

## Numbers

| technique | platform | blades | vertices a blade | GPU |
|---|---|---|---|---|
| Ghost of Tsushima | PS4 | 1M placed, 83k drawn | 15 near / 7 far | 2.5 ms |
| Jahrmann and Wimmer | GTX 780M, 1024 x 768 | 398k, 43k drawn | tessellated | 2.1 ms drawing |
| Outerra | PC | 400k+ to 45 m | 7 | - |
| Serious Sam 4 | PC | grids | about 9 (7 triangles) | - |
| SimonDev | WebGL | 3,072 per 10 m patch | 28 near / 8 far | - |

## What this means for Veach

1. **Blades are geometry, not cards**, through the visibility buffer (no alpha test: no overdraw cost, no texel
   sparkle), opaque and double-sided, with motion vectors (GoT had none; our temporal AA needs them).
2. **The field is continuous**: blades on a jittered grid over world-anchored square tiles that abut; density varies
   per blade (by a rank in the grid), never by dropping whole tiles or clumps.
3. **Distance thins and widens blades smoothly** (keep about the same blades per pixel; survivors widen), they shrink
   to nothing at the end of the range, and the LOD meshes only drop blades the thinning has already removed: no
   dither, no pop.
4. **Ground and grass are one unit**: blades take the ground's albedo at their root (Serious Sam 4, GoT's ground
   texture) and converge to it with distance, normals converge to the ground's, so where grass ends the terrain looks
   the same.
5. **Shape**: a cubic Bézier per blade (lean, bend from wind and trampling), tapered, two rotated normals for
   roundness, view-space thickening at glancing angles, base-to-tip gradient, AO low on the blade and in dense spots,
   diffuse transmission (ADR 0133).
6. **Wind** from the weather's canonical wind (direction and strength) with gust fronts that travel downwind across
   the field (a scrolling noise in the wind's frame); **interaction** from a trample map around the camera that bodies
   stamp and that recovers over time.
7. **Cost**: GoT draws about 83k blades in 2.5 ms on a PS4. Our budget is the cover cards' cost or less on an M5 Max.
