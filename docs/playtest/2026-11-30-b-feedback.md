# Owner feedback: 2026-11-30, second session

The owner's notes after playing [this session's build](2026-11-30-b.md), grouped by theme, each with its backlog item.
References: [NMS ship concepts](../research/references/ships/nms_ship_concepts.png),
[NMS world richness](../research/references/world/nms_world_rich.png).

The owner's direction for what comes next: **no more planets until the home planet looks interesting and alive.**
Prove it can be very good, then scale. Lakes and rivers: yes. Walkable freighters: yes, as the way into base building;
later autopilot, and the view from inside the ship and the cockpit for small craft.

## Shadows, light and stability (VCH-223): the pain point named in every session

- Foliage still flickers; "our foliage rendering isn't great". Grass is fine.
- Shadows get more flickery from about 18:00 on, even between the grass.
- In rain at 18:00-19:00, and in thunderstorms by day, foliage shows a flickering white outline, only when looking
  toward some directions. It doesn't happen under a clear sky, so it looks tied to the clouds in the background again.
- Under rain or snow, the shadows under trees and on leaves turn erratic. Running makes the darker parts flicker hard.
- Close to a bark with the camera moving, everything flickers, and the bark flips between white (snow) and its color.
  The grass around the tree flips between white, shadow and green.
- Palm shadows on the beach are very soft and flickery.
- Grass in the wind: light and shadow pop on the blades instead of the blades blending and hiding each other.

## Snow and wetness logic (VCH-224)

- Snow builds up where it can't: vertical bark goes white, and the character turns 100% white.

## Grass (VCH-225)

- It improved enormously, but it's uniform: full everywhere, barely any color or height variation, no bare areas, no
  wild tall patches.
- From some camera angles blades rotate, twist or disappear.
- The blade technique should allow grass much farther away.

## Trees and pop-in (VCH-226)

- The far merged trees look nothing like the trees they stand for. They're seeded, so they could be merged knowing
  which tree each one is (impostors per species and variant, VCH-180).
- Palms on the coast pop in: the right foliage looks very different from the LOD before it.

## A richer, more alive world (VCH-227)

- No volumetric fog.
- Not enough variety: foliage, plants, trees, rocks and biomes, with more color and more interesting things to look at.
  Compare how alive No Man's Sky looks.
- The coast doesn't read as looking at the ocean: the sea doesn't extend continuously, and there are small sandy islands
  instead of a shoreline.

## Lakes and rivers (VCH-155)

Approved as next.

## Sky, night and space (VCH-228)

- The space view is underwhelming. So is the night sky: no good transition between the stars and the sky, no wow.
- Speeding time to dusk or sunrise, a solid transition between the atmosphere and space shows, depending on where you
  look.

## Ship flight and looks (VCH-229, VCH-230)

- Piloting is annoying and not fun. Wanted: steering that eases toward the mouse; loops; rotating the ship while
  keeping the direction of travel (dodging a missile).
- Ship surfaces need more interest: metallic materials, color variation through masks, shiny black glass, like the
  NMS concept sheets.
- Later: autopilot; a first-person view from inside the ship and the cockpit.

## Character camera (VCH-231)

- Looking up at the sky, the camera moves inside the character.

## Digging and terrain tools (VCH-232)

- The first dig lags a lot.
- Can't keep digging more holes; unclear how it works.
- Hard to tell where the dig will land.
- Wanted eventually: smooth, flatten, add and remove terrain, and texture painting.

## Performance

- "Our performance isn't great yet. Do we have streaming for stuff?" Streaming exists for the terrain (chunks by LOD
  around the viewer), the scatter (cells around the viewer), the weather maps and the shore, behind the loading screen
  (ADR 0126, 0127). There is no texture streaming or virtual texturing; textures load whole. Continues in VCH-195 and
  VCH-214.
