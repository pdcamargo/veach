# 0133: Foliage that holds still and reads green: filtered alpha tests, band-limited grass, leaves lit through, stable inputs

Date: 2026-11-29

## Status

Accepted. Builds on [0124](0124-scatter-as-data-in-tiers.md) (the scatter, the ground map), [0129](0129-stable-foliage-shadow-grid-and-taa-history.md)
(the first round of foliage flicker), [0130](0130-render-scale-and-dynamic-resolution.md) (render scale) and
[0117](0117-procedural-nature-parametric-skeletons.md) (the nature materials). Extends [0035](0035-material-model.md)
(a material may say how much light a thin sheet lets through) and [0096](0096-ambient-light-and-occlusion.md) (the ambient
light through it). Amends [0097](0097-temporal-aa-as-built.md) decision 3 (where the blend's weight reaches its moving
value) and [0101](0101-large-scale-sky-occlusion.md) (its sunlit tests). Backlog VCH-204; specs:
[procedural models](../specs/procedural-models/spec.md) (`nature.AC6`, `nature.AC7`), [scatter](../specs/scatter/spec.md)
(`scatter.AC9`, `scatter.AC10`), [temporal AA](../specs/temporal-aa/spec.md); findings and images:
[foliage](../research/spikes/foliage/README.md).

## Context

The owner's playtest of the slice (release, Retina window, dynamic render scale near 75%), after ADR 0129:

1. "The grass and tree leaves still flicker a bit with the dot pixels; that one annoys the crap out of me."
2. "Vegetation (especially the tree foliage) looks a bit pale."
3. About 40 fps near dense forest and grass, where the canyon holds 60.

Measured at the meadow bookmark and a forest view beside it (frame 600, 2560 x 1440, 75%), each suspect taken out on
its own (findings):

- **The alpha tests read mip 0.** The visibility and shadow passes tested a leaf atlas's coverage at its finest mip
  whatever the distance (the material saw no UV gradients there), and a grass card's forty procedural blades at the
  pixel's center: sub-pixel blades and leaf edges, sampled at a new point each frame of jitter, drew a moiré that
  changed every frame, in stripes wider than temporal AA's 3 x 3 neighborhood, so the history could not hold it. The
  coverage-preserving mips the scans were cooked with were never used for coverage.
- **The large-scale sky occlusion's sunlit tests** read one 2 x 2 comparison of the nearest cascade (centimeter
  texels) at three points in the air per azimuth: whether that point fell behind a leaf, which the sun's turning, the
  wind and the jitter (which surface a cell's pixel shows) changed every frame: blobs of a cell's size blinking.
- **The ground map** snapping batches sit on was centered on the camera itself: every move slid its texel grid under
  the ground and every clump's bilinear height changed by millimeters to centimeters, so the carpet crawled in motion.
- **Pale leaves were the bent normals seen from the wrong side.** Leaf cards' vertex normals lean out of the crown so a
  canopy shades like a volume; a double-sided card seen from behind turned its whole normal, crown lean included, so
  half the leaves had normals facing away from the camera; the shading bent them to grazing, where the sky's
  reflection at grazing Fresnel was 30 to 50% of a leaf's light: whole canopies grey-white. Nothing let light through
  a leaf either: backlit foliage was as dark as bark.
- **The frame was 21 to 23 ms of GPU at 75% in the forest and the meadow, and 18 to 19 at 50%,** dynamic
  resolution's floor: the visibility pass (3.6 to 4.6 ms) and the shadow casters (4 to 5 ms) are vertex work that no
  pixel count lowers, and the batches drew the LOD the camera sees into every cascade.

## Decision

1. **Alpha tests are filtered by the pixel's footprint.** The visibility and shadow passes give the material the UV's
   screen derivatives (times the render scale in the visibility pass, as the shading's), so a texture's alpha comes
   from the mip its color does and a procedural pattern can band-limit itself. A texture tested that way must keep
   its coverage in every mip: the scans always did; glTF base colors of masked materials now do too
   (`TextureCookSettings::coverage_cutoff`, glTF cooker version 4), or Bistro's trees cast thinner shadows from afar.
2. **Grass blades merge in pairs as they shrink** (`NatureGrass`): when a blade and its gap span fewer than four
   pixels, each pair slides together and widens into one blade as wide as both (levels of 1, 2, 4 ... blades a cell,
   continuous between levels), so a card far away keeps its coverage in fewer, wider blades; fronds' leaflets fade
   into their average width. Photo mode (no footprint) draws every blade.
3. **Leaves face the viewer from either side** (`NatureLeaf`): the part of a vertex normal across the card follows the
   side seen, the crown's lean along it stays the crown's. Materials see which side of a triangle faces the viewer
   (`SurfaceInput::side`).
4. **Thin sheets let light through.** `SurfaceSample::transmission` (`IMaterial::evalTransmission`, 0 by default) is a
   diffuse transmittance: a light behind a double-sided surface reaches the viewer through it (Lambert's, through the
   sun's shadow seen from the far side), and so does the sky's diffuse light on the far side (`AmbientSurface::
   transmission`, under the same occlusion). Leaves transmit 0.4 of their color, grass 0.3, deepened in hue (a leaf's
   transmittance is its reflectance's spectrum, more saturated); 0.8 made forests seen from the air paler than the
   meadows around them. The far tier's solid canopies are 1.5 times the leaves' color (1.25), to meet the trees it
   follows. Photo mode does not transmit yet.
5. **The ground map's texels are on a grid anchored near the camera** (`render::fit_ground_map`): the render origin
   rounded to 256 m, in double, as the shadow cascades' (ADR 0129).
6. **The sky occlusion's sunlit tests read a coarser, filtered sun**: the first cascade from the point's own with
   texels of 15 cm or more, four 2 x 2 comparisons a texel apart; the point still moves toward the light by two texels
   of its own cascade.
7. **An instance smaller than 2.5 texels of a cascade casts nothing into it** (its whole sphere; meshlets keep the 0.35
   texel test), so grass and pebbles drop out of the far cascades.
8. **Temporal AA's blend reaches its moving weight at 4 pixels a frame** (it was 1): a slowly moving camera kept
   about a third of each frame's raw foliage (0.29 at half a pixel a frame), so slow pans shimmered as much as the
   jitter alone did; the clip still tightens as before with the motion. Disocclusion, edge and trail handling are
   unchanged.
9. **Shadows cost what the cascades can show.** A batch instance past `Scatter::shadow_lod_m` (60 m) casts from its next
   coarser LOD, past four times that from its coarsest, as a second record drawn by the shadow maps alone (the slot
   that held the next LOD while crossing over: `instance_camera_only`, `instance_shadow_only`); cascades with texels of
   10 cm or more draw their casters without the wind's sway.
10. **LODs by rendered pixels.** Batches hand their LODs over sooner by the render scale, so a model the same size in the
    image's pixels draws the same LOD at any scale and dynamic resolution lowers the vertex work along with the pixels.
    Ground cover keeps its fine LODs three times farther than its size asks (six before).

## Consequences

- Two consecutive frames at 75% (meadow, forest, backlit): mean FLIP 0.049 / 0.051 / 0.042 → 0.030 / 0.031 / 0.028,
  pixels above 0.5 3,038 / 2,321 / 1,160 → 91 / 109 / 37; at native 1,637 → 56. Turning slowly, the flicker pixels
  halve (99,302 → 42,769); the rest is the history's resampling with sub-pixel motion.
- Leaves and grass read green under sun, backlight and rain; forests from the air stay darker than meadows.
- GPU at 2560 x 1440 (approximate: another engineer's builds ran): forest 21.3 → 19.3 ms at 75%, 18.3 → 15.6 at 50%;
  meadow 22.5 → 20.8 and 19.0 → 16.6. Dynamic resolution holds 60 fps in the forest at its floor and just about in the
  meadow; the fixed rest of the frame (clouds' shadow map, the ocean's passes with no sea in view, the batch
  expansion) is the next work, outside foliage.
- Goldens: the terrain materials and particles goldens change slightly (the sunlit tests: mean FLIP 0.019 and 0.014
  against the old ones), the temporal golden (the moving weight: 0.013) and Bistro's (its trees' and hedges' alpha
  tested at their mips: 0.055 at noon, 0.027 at sunset, the facade still in shade at sunset), regenerated and
  inspected; the others are unchanged. Every glTF scene is cooked again once (cooker version 4).
- The visibility pass's masked fragments sample a filtered mip (cheaper for distant atlases) and evaluate up to two
  blades per grass fragment; the shading evaluates transmission for double-sided materials, its sky part inside the
  one ambient call.
- Goldens without nature materials are unchanged (no double-sided material transmits; StandardMaterial alpha tests
  sample the mip their footprint asks for, which for the goldens' near alpha cards is mip 0 or 1).
- Revisit if: grass reads too chunky up close (lower the four pixels a blade), leaves' transmission is wanted per
  species (a `translucency` parameter needs a new generator version: models are hashed with their materials), or the
  slow-motion shimmer left in temporal AA's reprojection (a resampling phase that alternates with sub-pixel motion)
  needs a sharper history filter.

## Alternatives considered

- **Hashed or dithered alpha testing** (a per-pixel threshold resolved by temporal AA): converges to the right
  coverage but adds noise every frame where the owner wants none; the band-limited pattern is stable at rest.
- **A per-frame temporal filter on the sky occlusion:** the cells' representative pixels change with jitter, so a
  history would be rejected where foliage is; the sunlit tests were the noise.
- **Dropping the crown lean from leaf normals:** canopies would shade as flat cards again (ADR 0117 chose the lean).
- **Lowering leaf roughness or specular:** the reflection was right for a leaf facing the sky; the wrong normals were
  not.
