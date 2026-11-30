# 04: Capital ships with interiors

Part of the ships research ([synthesis](00-synthesis.md)). The owner: always-in-orbit ships such as cargo ships with
interiors for base building, which a player can own and change. The question: how interiors are generated, how
people walk inside a ship that moves, rotates and orbits, how interiors are edited, how they perform, and how this
maps to Veach's frames ([ADR 0045](../../adr/0045-large-world-positions-and-reference-frames.md)) and physics scenes
([ADR 0058](../../adr/0058-physics-jolt.md)). Decided in [ADR 0136](../../adr/0136-capital-ships-are-frames-with-their-own-scene-and-a-build-grid.md).

## 1. Survey

### Interiors in shipped games

- **No Man's Sky freighters.** NEXT overhauled base building inside freighters (official:
  [NEXT](https://www.nomanssky.com/next-update/)); Endurance replaced it with prefab rooms, themed or empty, joined by
  one bending corridor piece that adds doors to the rooms it meets, plus windows, doors and catwalks, and crew who walk
  the base (official: [Endurance](https://www.nomanssky.com/endurance-update/)). Limits are a "complexity" budget
  (official: [Synthesis](https://www.nomanssky.com/synthesis-update)).
- **No Man's Sky corvettes.** Habs placed in the builder get doorways automatically where they meet, stairways make
  storeys, the interior is walkable in flight, and the update "added support for multiple physics worlds" so players
  walk around fast-moving corvettes (official: [Voyagers](https://www.nomanssky.com/voyagers-update/)).
- **Starfield habs.** Doorways and ladders are placed by the game after the design is finished; a station is removed
  if one lands on it; interiors cannot be previewed; five manufacturers share three interior styles (3P:
  [RPG Site](https://www.rpgsite.net/feature/14778-starfield-ship-habs-guide-interiors-stations-and-what-every-hab-adds-to-your-ship)).
- **Star Citizen.** "Ship-local physics grids (so players can walk around in moving ships)" (official:
  [May 2015 report](https://robertsspaceindustries.com/en/comm-link/transmission/14758-Monthly-Studio-Report-May-2015));
  a "sparse and fixed hierarchy of nested 3D grid cells" with a small, medium or large interior grid per ship
  (wiki mirror of the [March 2017 report](https://starcitizen.tools/Comm-Link:Monthly_Report_-_March_2017)); the
  interior's "internal local grid mesh" is blocked out with the ship, a little larger than the playable space
  (official: [Ship Mass](https://www.robertsspaceindustries.com/comm-link/engineering/16170-The-Shipyard-Ship-Mass)).
  The zone system is one spatial partition for rendering, updates and networking: a ship moves as a master item and
  "you just update the master, not the children" (Roberts at PAX East 2015,
  [Gamers Nexus](https://gamersnexus.net/gg/1854-chris-roberts-pax-east-instancing-and-zoning)).
- **Space Engineers.** Gravity generators are a box field 1 to 150 m per side, -1 g to 1 g (wiki:
  [Gravity Generator](https://spaceengineers.wiki.gg/wiki/Gravity_Generator)); the 2013 design picked a one-direction
  field and rejected a spherical one for mother ships (official: [Rosa](https://blog.marekrosa.org/2013/09/artificial-gravity-in-space-engineers/)).
  Ships are moving platforms in one world, which gives "clang" (wiki: [Clang](https://spaceengineers.wiki.gg/wiki/Clang))
  and characters that lose a grid's speed when they jump (official tracker, SE2:
  [46408](https://support.keenswh.com/spaceengineers2/pc/topic/46408-when-jumping-on-a-moving-grid-character-flies-back)).
- **Empyrion**: "there is no walking in moving ships"; players clip through walls (official:
  [forum](https://empyriononline.com/threads/players-clipping-through-walls-in-a-moving-ship.101299)).
- **Barotrauma**: "neither the submarine or the level actually move": an invisible sub-shaped body moves, the
  interior is simulated where it is, and entity positions are relative to their sub (official:
  [devblog](https://barotraumagame.com/uncategorized/some-new-pics/); source:
  [Submarine.cs](https://github.com/FakeFishGames/Barotrauma/blob/master/Barotrauma/BarotraumaShared/SharedSource/Map/Submarine.cs),
  [SubmarineBody.cs](https://github.com/FakeFishGames/Barotrauma/blob/master/Barotrauma/BarotraumaShared/SharedSource/Map/SubmarineBody.cs)).
  Hulls (rooms) and gaps (doors, breaches) form a graph that carries water and oxygen
  ([Hull.cs](https://github.com/FakeFishGames/Barotrauma/blob/master/Barotrauma/BarotraumaShared/SharedSource/Map/Hull.cs),
  [Gap.cs](https://github.com/FakeFishGames/Barotrauma/blob/master/Barotrauma/BarotraumaShared/SharedSource/Map/Gap.cs)).
- **FTL**: a ship is a room graph; doors link two rooms or a room and outside; systems live in rooms
  ([ShipLayout.java](https://github.com/Vhati/ftl-profile-editor/blob/master/src/main/java/net/blerf/ftl/model/shiplayout/ShipLayout.java),
  [ship editing tutorial](https://www.toothycat.net/~hologram/FTL/ShipEditingTutorial.html)).

### Generating layouts

- **Floor plans**: a Bayesian network gives a room-adjacency program, then optimization lays out rooms (Merrell,
  Schkufza, Koltun, SIGGRAPH Asia 2010, [PDF](https://www.cs.princeton.edu/courses/archive/spring11/cos598A/pdfs/Merrell10a.pdf));
  squarified treemaps split an outline into rooms (Marson and Musse, IJCGT 2010, [DOI](https://doi.org/10.1155/2010/624817)).
- **Graph then space**: a graph grammar makes the mission, a shape grammar the space (Dormans, PCG workshop 2010,
  [PDF](https://pcgworkshop.com/archive/dormans2010adventures.pdf)); cyclic generation in Unexplored
  ([Boris the Brave](https://www.boristhebrave.com/2021/04/10/dungeon-generation-in-unexplored/)); a solution path
  through a grid of rooms, then fillers (Spelunky, [Kazemi](https://tinysubversions.com/spelunkyGen/)); survey in
  van der Linden et al. 2014 ([DOI](https://doi.org/10.1109/TCIAIG.2013.2290371)) and the PCG book's chapter 5
  ([PDF](https://pcgbook.com/chapter05.pdf)).
- **Tiles on a lattice**: WFC and its edge-matched modules (Bad North, Townscaper;
  [Game Developer](https://www.gamedeveloper.com/game-platforms/how-townscaper-works-a-story-four-games-in-the-making)).

### Seeing only what is visible

- Cells and portals with a precomputed potentially visible set (Teller and Séquin, SIGGRAPH 1991,
  [PDF](https://www.cs.princeton.edu/courses/archive/spr01/cs598b/papers/teller91.pdf)); portals clipped to screen
  rectangles at run time with no preprocessing (Luebke and Georges, I3D 1995, [DOI](https://doi.org/10.1145/199404.199422));
  Doom 3's visportals split a map into areas walked with screen rectangles, doors closing portals
  ([id docs](https://iddevnet.dhewm3.org/doom3/visportals.html)).

### Physics guidance

- Jolt: for space simulations, "split the universe into multiple PhysicsSystems and keep objects in each
  PhysicsSystem close to the origin"; systems can run side by side if they share no bodies; moving between them is
  destroy and recreate ([Architecture.md](https://raw.githubusercontent.com/jrouwe/JoltPhysics/master/Docs/Architecture.md),
  [discussion 999](https://github.com/jrouwe/JoltPhysics/discussions/999)). `CharacterVirtual` supports moving
  platforms through the ground velocity ([CharacterVirtual.h](https://raw.githubusercontent.com/jrouwe/JoltPhysics/master/Jolt/Physics/Character/CharacterVirtual.h)),
  which is the moving-platform approach Veach does not use for ships.

### Veach already has

- Frames: `ReferenceFrame` entities in a tree, poses composed in double through the lowest common ancestor, handoff by
  re-parenting with pose and velocity converted ([ADR 0045](../../adr/0045-large-world-positions-and-reference-frames.md),
  `engine/ecs/include/veach/ecs/frames.hpp`); the tree's planned levels already end in "base or ship → ship interior".
- Physics: one scene per active frame, of kind `surface`, `interior` (the ship's acceleration not applied: inertial
  dampers) or `free_flight`; `transfer` moves a body between scenes at a tick boundary
  (`engine/physics/include/veach/physics/physics.hpp`, ADR 0058). Gravity is a hook the toolbox answers per scene's
  frame, and ADR 0059 planned artificial volumes that override natural gravity. No spike has walked in a moving ship
  yet (research 09's S4 was never run).
- Rails: an uncontrolled ship can leave physics and ride its orbit ([ADR 0048](../../adr/0048-bodies-on-rails.md),
  [ADR 0125](../../adr/0125-rails-warp-in-play.md)'s two-body propagation).

## 2. Design for Veach

### A ship is a frame; an L ship has its own scene

- **Every ship with an interior is a `ReferenceFrame`** (kind inertial, up `axis_y`), a child of the frame it flies or
  orbits in. The interior lives in that frame: walls, rooms, furniture, crew and cargo have small, slow positions in
  it, wherever the ship is. This is Barotrauma's "positions relative to the sub" with Veach's double frames, and Star
  Citizen's local grid.
- **An L ship (freighter) owns one physics scene of kind `interior` in its frame**, covering the inside and a
  **bubble** around the hull (radius about the hull's length plus a margin). Gravity in that scene comes from the
  ship: inside the hull's gravity volumes, the ship's artificial gravity (-Y of the ship frame, 1 g by default);
  outside the hull but in the bubble, none. That is physically right, not a shortcut: a ship in orbit is in free fall,
  so what floats near it feels no net pull relative to it (the residual tide over a kilometer is negligible); and it
  is what ADR 0058's interior scene already does with the ship's own acceleration.
- **Small craft enter the bubble before they touch the hull.** A craft flying toward a freighter is transferred from
  its free-flight scene into the freighter's scene at the tick it crosses the bubble (pose and velocity into the
  ship's frame, ADR 0058's transfer), then flies into the hangar, through a hangar portal with gravity, lands on the
  deck, and the pilot gets out into the same scene. Leaving reverses it. Nothing ever collides across two scenes.
- **The freighter itself rides rails** while nobody flies it (owner: always in orbit). Its frame's pose comes from a
  parked orbit (a Kepler motion model, ADR 0048), so it costs nothing while empty and keeps pace with rails warp
  (ADR 0125). Moving it (a "summon", a jump to another system) is an event that sets a new orbit at a tick, never a
  physics flight. L ships never enter an atmosphere: no drag, no terrain contact, no surface scene.
- **An M ship (corvette) flies and lands.** Its exterior is one rigid body in the outside scene (surface or free
  flight) as an S craft is; its interior is a second scene of kind `interior` in its frame, so crew walk at rest while
  the ship accelerates (inertial dampers). Getting out down a ramp is a transfer from its interior scene to the
  surface scene. This needs the frame's pose to follow the physics body every step; it is the hardest case and has its
  own spike (SP-ship-5).
- **Doors between scenes are `FramePortal`s**: a volume in a frame with the scene on each side; a body whose center
  crosses it is transferred at the next tick boundary. Airlocks, ramps, hangar mouths and bubbles are all portals.
- **Spinning habitats** (a rotating ship frame with radial gravity) are possible with the same parts (a rotating
  frame, a cylindrical gravity volume) but out of scope: ADR 0058 has no fictitious forces, and a spin habitat's
  gameplay would need them.

### What the interior is: a build grid in the ship's frame

- **A deck lattice**: rooms occupy whole cells of a lattice in the ship frame (working default 4 m × 4 m cells, 4 m
  between decks, set by SP-ship-3), so rooms always line up and doors can only be where two rooms share a cell face,
  which makes doors predictable (the lesson of Starfield's random ladders) and the room graph exact.
- **Rooms are generated pieces**: a room generator (`space:room.corridor@1`, `space:room.hangar@1`, ...) takes a cell
  footprint, the ship's style and a seed and returns walls, floor, ceiling, doors at the faces the layout opens,
  lights and anchors for props, like part generators ([02](02-part-grammars.md)). NMS's prefab rooms and auto-door
  corridor are this, generated.
- **Objects** (storage, terminals, beds, plants, machines, decorations) are placed inside rooms at fixed-point
  positions in the ship frame (millimeters) with yaw in fixed steps, snapped to the room's anchors or free on its
  floor.
- **The hull gives the envelope and fixed rooms.** The freighter hull generator returns the interior envelope (which
  cells exist on which deck) and fixed rooms at sockets: bridge, hangar, airlocks, engine room. A layout generator
  fills the rest from the seed: a corridor spine from the hangar to the bridge (Spelunky's solution path), rooms along
  it by a small room-adjacency grammar (Dormans, Merrell 2010), fillers last. NPC freighters are generated like this
  and never stored.
- **The same grid is base building.** A base on a planet is the same lattice in a body-fixed frame, with natural
  gravity; the vision lists base building and ship building separately, but this is one feature. The building system
  should be generic (engine), with ships and bases as two users (ADR 0136; base-building research should confirm).

### Editing an interior

- **Edits are operations** in the fixed step, validated first: `place_room`, `remove_room`, `place_object`,
  `move_object`, `remove_object`, `set_door`, each with integer cell or fixed-point coordinates and a version, as terrain
  edits are ([ADR 0054](../../adr/0054-terrain-edits-and-water.md)). In multiplayer the server orders them per ship and
  clients predict their own ([05](05-ownership-persistence.md)).
- **At rest an edited interior is stored whole.** The first edit materializes the generated layout into the save
  (rooms and objects as absolute records), and later edits change that record. An interior is hundreds of rooms and
  thousands of objects, kilobytes, unlike a planet's terrain; storing it absolute means generator updates never move a
  wall in a player's freighter, and no `base_hash` is needed. Generated rooms keep their generator id@version and seed
  in the record, so the room's look is regenerated from it, and pinned.
- **Limits are budgets**, as NMS's complexity limit and Space Engineers' PCU: a per-ship cap on rooms, objects and
  lights from the rules data, so a freighter's cost is bounded.

### Performance

- **An interior exists only while someone is near.** The scene, colliders and drawn rooms of a freighter are built
  when a viewer enters its bubble and dropped (records kept) when the last one leaves; an empty freighter in orbit is a
  frame on rails and one far mesh.
- **Rooms are data, not entities**, as scatter trees are ([ADR 0124](../../adr/0124-scatter-as-data-in-tiers.md)): each
  room's walls and props are instance batches; only interactive objects (doors, storage, terminals) and what a player
  holds become entities on demand.
- **Portals from the room graph.** The layout is a cell and portal graph by construction: rooms are cells, open doors,
  windows and the hangar mouth are portals. When the camera is inside, the visible rooms are found by walking portals
  with screen rectangles (Luebke and Georges), and only their batches enter the GPU scene; the outside world is drawn
  only when a window or the hangar portal is visible. When the camera is outside, interior rooms are drawn only through
  openings. The GPU-driven renderer's occlusion culling ([ADR 0093](../../adr/0093-gpu-driven-core.md)) does the rest.
- **Lighting is a renderer dependency.** Interiors need many local lights (clustered lights, planned in
  [ADR 0060](../../adr/0060-gpu-driven-visibility-buffer.md), not built) and an ambient term that is not the open sky's
  (today's ambient is sky SH plus GTAO, [ADR 0062](../../adr/0062-shadows-ambient-reflections.md)): per-room ambient or
  probes (VCH-141 lists local probes). SP-ship-3 measures how far the current renderer gets and files what it lacks.

### Frames, step by step: walking in an orbiting freighter

```text
system (inertial)
└─ planet orbit frame (inertial, on rails)
   ├─ planet body-fixed frame (rotating): terrain, the surface scene
   └─ freighter frame (inertial, on a parked Kepler orbit, 7.9 km/s at s = 1)
      └─ the freighter's scene (interior kind): hull and room colliders, the pilot (a character),
         a landed shuttle, crates; gravity -Y inside, zero in the bubble
```

The pilot's position is meters from the freighter's origin and its velocity is walking speed; the freighter's 7.9 km/s
lives only in its frame's pose, composed in double at extraction. Rails warp moves the frame faster; the scene still
steps at 1/60 s, so a pilot can walk while the warp runs, as on foot on a planet (ADR 0125).
