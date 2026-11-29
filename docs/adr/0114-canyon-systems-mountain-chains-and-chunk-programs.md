# 0114: Canyon systems from a drainage network, mountain chains from a valley network, chunks sample a program specialized to their box

Date: 2026-11-28

## Status

Accepted. Amends [0108](0108-landforms-on-the-sphere-and-local-box-ranges.md) (landforms; local box ranges) and
[0103](0103-biomes-and-terrain-features.md) (feature kinds). Builds on [0052](0052-procgen-runtime.md) and
[0071](0071-field-graph-precision-rules.md) (field programs), [0053](0053-terrain-density-field.md) (chunk sampling),
[0055](0055-universe-identity-and-versioning.md) (versioned kinds), [0043](0043-determinism-tiers-and-strict-floating-point.md).
VCH-160 phase 3, VCH-168, [spec](../specs/biomes/spec.md),
[findings](../research/spikes/biomes/README.md#phase-3-canyon-systems-mountain-chains-pruned-chunks).

## Context

The dev lead's review of phase 2 against the owner's Grand Canyon references: the canyon walls were smooth and
plastic with wavy bands instead of crisp, broken rock layers; from the air the gorge was a narrow straight trench, not
a wide branching system with amphitheaters, side canyons, buttes and an irregular rim; mountain ranges read from orbit
as a pale band, not a chain of peaks, and were mostly buried in snow. Every feature had also made a sample four to
six times dearer (VCH-168).

## Decision

1. **`space:canyons@3`: a canyon system from a drainage network.** A potential e in [0, 1] is the max of the main
   canyon's profile (1 - (x + x^2) / 2 from the river to the rim: never flat, so cliffs spread over the whole wall),
   side canyons (another noise's zero lines, their floors rising from the main floor to the plateau `reach` half
   widths out, so they eat back into the plateau and end in amphitheaters) and their forks (the same again off the
   side canyons), plus chutes on walls already cut; a noise scales the erosion by 1 ± `rim` (ragged rims, no pits on
   the plateau) and stops it short where buttes and temples stand (a wide ramp, so they are stepped, not sheer). The
   width is 50 km planet_m and the depth 0.3 of the relief (5 km by 570 m at s = 0.1, 50 km by 1.8 km at s = 1); the
   course has four octaves so it meanders within a view.
2. **Formations over beds.** The cut surface's height runs through two `veach:strata@1` maps in turn: beds (a tenth
   of the depth, cliff shares 0.1 to 0.4 so cliffs are sheer, benches at 0.2 of the cut's slope) and formations over
   the bedded surface (a third of the depth). Both maps are monotone, so their composition is: layers never fold, and
   they stay horizontal over absolute height (0108 decision 3).
3. **Joints: `veach:cells@1`,** a new node: F2 - F1 of a cubic lattice's points (one anywhere in each cell), 0 on
   the Voronoi walls. It notches the cut surface along the walls (two sizes), so cliff lines break into angular
   blocks and buttresses and faces into vertical slots. Exact: the 27 cells around a sample first, the 125 when the
   second nearest found is farther than any point outside them can be; F1 and F2 are then the true distances, so the
   node is continuous and 2-Lipschitz per cell, as its bounds claim.
4. **`space:ranges@2`: a chain from a valley network.** A belt (a low noise's zero line) lifts the ground as a bell
   with massifs and passes along it; the coarse octaves carve it with min(|n|, |m|) of two noises (V valleys along
   either noise's zero lines, joined into one network as drainage is, a sharp divide where the two meet), the finer
   ones are ridged, each weighted by the octave above. The ridged multifractal of phase 2 and of the first try here
   made a net of crests around closed pits: a plateau of craters from above.
5. **Snow** stays the climate's (temperature below freezing) and holds on slopes up to 0.2 to 0.32: the steeper
   ranges show rock on their faces; snow covers whole ranges only where the climate is polar.
6. **Chunks sample a specialized program (VCH-168).** `procgen::specialize(program, lattice, center, radius)`
   folds every op whose evaluated value is provably one constant over the box (from `lattice_range`'s spans: a
   window past its ramps, a clamp past a limit, a product with a zero, any op of constants, computed by the
   interpreter itself), turns ops that provably pass an input through into that input (a sum with a zero, a product
   with a one, a blend by 0, a min or max of disjoint ranges), drops what no output needs and allocates registers
   anew. `ProgramDensity::sample` specializes to each chunk's box (about 0.01 ms); the samples are the same bit for
   bit (a float zero may lose its sign before quantization, which nothing sees). The folded constant is a new opcode,
   `Op::constant` (19), with no node type.
7. **Strata's local range** uses that x + strata(x) never falls: over [lo, hi] the offset lies in
   [phi(lo) - hi, phi(hi) - lo], tight where a box sits on a bench of a steep cliff's layer.
8. **Versions** (0055): `space:canyons@3` and `space:ranges@2` are new kinds; `@2` and `@1` stay for saved
   universes. The desert (v3) uses canyons@3 and drops its escarpments (inside a canyon system they stood as smooth
   blocks; buttes and temples are the canyon's own now), with sparser caves (pocked walls); the temperate planet (v3)
   uses ranges@2; the snowfields are v2.

## Consequences

- The slice planet's terrain and density hashes change once, on purpose; the slice's landing and dig hashes follow.
- Both kinds are biome data, usable from C++, Luau and MCP like every feature (ADR 0113); nothing lives in the lab.
- A sample in a canyon system costs more (two cells nodes, forks, formations); away from one, and away from a belt,
  a chunk evaluates only what its box can see. Numbers per scale and place are in the findings.
- The arid planet's badlands keep canyons@2 (the slice does not show them); moving them to @3 is a follow-up.
- Colors are still two slots per desert (cliff against bench, VCH-146); formations do not get their own colors yet.
- At s = 1 the canyon is 50 km wide and 1.8 km deep, flatter than the Grand Canyon (the relief exponent); its walls
  read from the air, its broad floor dominates from inside.

## Alternatives considered

- **A real erosion simulation or flow accumulation:** not a pure function of position; it needs a grid per region,
  a cache and a canonical solver. The drainage network from noise lines is local and canonical.
- **Terracing the potential instead of the height:** sharper cliffs, but beds follow the potential, not the height,
  and stop matching across buttes (0108).
- **Cells with a small jitter and only 27 cells:** exact too, but the joints read as a square grid near the axes;
  full jitter with the adaptive search costs the 125-cell scan only near cell faces.
- **Caching specialized programs by box:** specializing costs 0.01 ms against tens of ms of sampling; not needed.
