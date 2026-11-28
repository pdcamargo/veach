# 0109: Amendments from VCH-166: the sky occlusion's walk never steps over a wall, and what it sees is lit only where the sun reaches it

Date: 2026-11-28

## Status

Accepted. Amends [0101](0101-large-scale-sky-occlusion.md) decisions 2 and 3. Backlog VCH-166,
[spec](../specs/sky-occlusion/spec.md) (`skyocc.AC7`),
[findings and screenshots](../research/sky-occlusion/README.md#vch-166-sp-14s-cave).

## Context

With the sky occlusion on, SP-14's cave, 20 m in, metered EV100 10.2 and looked sky-lit: an even blue-grey with bright
stripes on the back wall and the floor. The camera-wide `SkyVisibility` of 0.0003 that made it EV 3.1 without the
occlusion is the spike's stand-in, so the two numbers say nothing on their own. Measured against the path tracer on
the same cave (`skyocc.AC7`), main was more than a stop too bright. Four defects:

1. **The walk stepped over walls.** 12 steps growing by 1.6, each read at its middle from a mip about as long as the
   step: consecutive reads could land on both sides of a wall half a meter thick (a texel), and the sky behind it
   showed through in stripes.
2. **A wall in the point's own texel was never read.** A texel holds a wall thinner than itself where its center falls
   in the wall, so a point within a quarter meter of one starts in the wall's texel; the first step already lies past
   the wall.
3. **What the cascades do not cover read as sunlit.** The lit test returned "in the sun" for a point outside every
   cascade. The cascades cover what the camera sees, so the walls behind the camera, half of every point's azimuths,
   bounced sunlit ground into a cave whose roof alone was in the sun.
4. **The point in front of what hides the sky could lie above it.** It sat at the middle of the hidden arc, and an arc
   of wall plus ceiling put it over the cave's roof, in the sun. And a ceiling's underside faces down: no sun above the
   horizontal lights it, whatever lights the air below it.

## Decision

1. **The walk never steps over a texel.** 21 steps from 0.3 m growing by 1.35 (to about 160 m); each reads the mip
   whose texels are at least as long as the way to the next step's middle, so consecutive reads always share or touch
   a texel at that mip, and a texel reaches back at most 0.7 of the way to the point (the surface's own building
   stays out). A walk stops once the whole quarter-sphere is hidden behind a wall.
2. **A wall in the point's own texel hides the azimuths toward that texel's center** (the wall's side), from the
   horizon up to its top half a texel away.
3. **Where no cascade covers a point** (behind the camera, beyond the shadows' distance), **the height map's walk
   toward the sun says whether it is lit**, as for a sun no shadow map follows.
4. **The occluder's lit point lies on the face in sight:** at the first wall, at the middle of the elevations its face
   shows below any slab in front of it, under that slab and under the wall's top. **A slab's underside is never
   sunlit** by a sun above the horizontal: the hidden arc's share that is underside (bins only slabs hide) does not
   take the sunlit bounce, for a shadowed sun and for one the height map follows.

The bounce model of 0101 decision 3 stands. Shading shut-in surroundings (a chamber's walls and floor) with the sky the
point itself sees, a model tried here, left the same cave black at the exposure where the path tracer shows it
mid-grey: the walls interreflect the light from the opening, which half an upward face's sky light times the albedo
approximates within a stop.

## Consequences

- SP-14's cave meters EV100 9.6 instead of 10.2, without stripes; the mouth's walls and floor lose the sky that showed
  through the walls. A cave with a mouth 12 x 10 m, 20 m in, is that bright: the path tracer agrees within a stop on
  the same cave with its roof in the sun. SP-14's dark cave (EV 3.1) came from its `SkyVisibility` stand-in; a dark
  cave needs a narrower or deeper one, or a bend.
- Bistro: mean FLIP against photo mode at noon 0.455 to 0.410, at sunset 0.163 to 0.156; the sunset facade still reads
  as shadowed. Goldens regenerated: Bistro at noon (mean FLIP 0.112 against the old), at sunset (0.041), terrain
  materials (0.018). The slice's dug hole is unchanged to the eye.
- Cost on the M5 Max in Bistro at 1440p: trace and blur 0.29 to 0.31 ms before, 0.43 ms after, under the spec's
  0.5 ms. The steps are most of it (12 steps with the other changes: 0.33 ms); the walks for points outside the
  cascades 0.03 ms.
- Left: the cave's bounce takes the color of the sky (blue-grey) where the path tracer's is the opening's light, half of
  it sunlit ground (neutral); the side walls read a stop bright against the path tracer, lit through the 8 azimuths'
  45-degree sectors.
