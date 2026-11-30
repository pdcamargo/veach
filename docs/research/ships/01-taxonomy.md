# 01: Ship taxonomy across the genre

Part of the ships research ([synthesis](00-synthesis.md)). The question: which ship roles and size classes the
genre uses, how shipped games assemble and customize ships, and which list Veach should start from, with what is
generated, hand-authored and player-built.

Source quality is marked as in the other research docs: **(official)** is the developer's own page or patch notes;
**(wiki)** a maintained community wiki; **(3P)** a third-party guide or community data file; **(unverified)** a claim no
fetched page confirmed. Most fandom, UESP and KSP wiki pages refused automated fetches, so several facts rest on
official patch notes, community tool data or secondary guides instead.

## 1. Survey

### No Man's Sky (the reference)

- **Small ships, by type.** Shuttle (balanced), Fighter (damage bonus), Hauler (shield bonus, most cargo), Explorer
  (hyperdrive range) (3P: [gamepressure](https://www.gamepressure.com/nomanssky/starships/zcb2f2)). Exotic ships are
  always S class, one per system (same). Solar ships (Outlaws, 2022) are "a new high-tech starship class" with
  "procedurally-generated variations" and a pulse engine of their own (official: [Outlaws](https://www.nomanssky.com/outlaws-update/)).
  Interceptors are Sentinel ships found crashed on corrupted worlds, with their own core technology and a hover flight
  model, "procedurally generated from a wide variety of parts" (official: [Interceptor](https://www.nomanssky.com/interceptor-update/)).
  Living ships hatch from a Void Egg and carry organic technology that "cannot be upgraded by conventional means"
  (official: [Living Ship](https://www.nomanssky.com/living-ship-update/)). Which races' systems favour which types
  is data ([nms.miraheze](https://nms.miraheze.org/wiki/Starship), wiki, dated 2023).
- **Class ranks C, B, A, S** set slot counts and stat bonuses (C at most about 20 %, S 50 % or more, S "often, not
  always" at the maximum slots; 3P: gamepressure above). Synthesis (2019) lets a player raise a ship's class with
  nanites (official: [Synthesis](https://www.nomanssky.com/synthesis-update/)). Waypoint (2022) split cargo from
  technology inventories, up to 120 cargo and 60 technology slots (official: [Waypoint](https://www.nomanssky.com/waypoint-update/)).
- **How ships are assembled.** The game's scenes are trees of authored parts; a DESCRIPTOR file mirrors the scene and
  picks one entry per descriptor group, by "chance" weights that sum to 1, then recurses into the chosen child; the
  seed picks (wiki: [Step Mods DESCRIPTOR guide](https://stepmodifications.org/wiki/NMS:Reference_Guides/DESCRIPTOR_Files);
  Game Developer's summary of a code analysis: [What the code of No Man's Sky says](https://gamedeveloper.com/programming/what-the-code-of-i-no-man-s-sky-i-says-about-procedural-generation)).
  A community parts guide for Interceptors lists its slots (body, head, eyes, jaw, skirt, top and bottom structures,
  attachments) and exclusion rules ("unavailable on Core body"; 3P: [Interceptor parts](https://hackmd.io/@Nefilm/nms-interceptor-parts-guide)).
  An owned ship in a save is a resource file name plus a 64-bit seed, e.g. `MODELS/COMMON/SPACECRAFT/SHUTTLE/SHUTTLE_PROC.SCENE.MBIN`
  with its seed (3P: [save structure](https://github.com/dwmuller/NMSInventoryExplorer/blob/master/save-file.rkt)):
  a generator id and a seed.
- **Customization from parts (Orbital, 2024).** Ships are disassembled at the Starship Outfitting station into
  reusable modules, salvage can target specific parts ("reclaiming the wings or thruster array"), and the Starship
  Fabricator builds "your own custom fighter, hauler or explorer"; the reactor bought for it sets the new ship's stats
  and class, the other parts its look (official: [Orbital](https://www.nomanssky.com/orbital-update/)).
- **Corvettes (Voyagers, 2025): player-built ships with interiors.** Assembled "piece by piece" at a Corvette Workshop
  from "snappable structural and decorative modules" (habs, hulls, wings, engines, windows, accessways, weapons,
  reactors, shield generators), found by salvage, from pirates and derelict freighters; some modules are "linked to
  technology upgrades" and heavier ships "handle differently". Interiors are "fully-traversable", three hab families
  get doorways automatically where habs meet, stairways make several storeys, a crew can fly together, and the update
  "added support for multiple physics worlds" so players walk around in fast-moving corvettes (official:
  [Voyagers](https://www.nomanssky.com/voyagers-update/)). This is the closest shipped precedent to the owner's
  direction.
- **Capital ships.** Freighters (Atlas Rises: freighter classes and capital freighters, official:
  [Atlas Rises](https://www.nomanssky.com/atlas-rises-update/)); NEXT made the freighter "a truly custom capital ship"
  with base building inside and added frigates for combat, exploration, trade, industry or support sent on fleet
  missions (official: [NEXT](https://www.nomanssky.com/next-update/)); Endurance (2022) reworked freighter bases into
  themed or empty prefab rooms joined by a bending corridor that adds doors to rooms it meets (official:
  [Endurance](https://www.nomanssky.com/endurance-update/)). One freighter per player, up to 12 owned ships (official:
  [Fractal](https://www.nomanssky.com/fractal-update/)) and up to 30 frigates (3P: gamepressure above).

### Starfield

- **A module builder.** Categories: cockpits, dockers, structural, weapons, cargo, bays, engines, fuel tanks, landing
  gear, grav drives, habs, reactors, shield generators (3P: [Fextralife](https://starfield.wiki.fextralife.com/Ship+Modules)).
  Eight parts are required (cockpit, docker, engine, grav drive, landing bay, reactor, fuel tank, landing gear); a
  design with errors cannot be finished, one with warnings can (3P: [Shacknews](https://shacknews.com/article/136884/build-ship-starfield),
  [gamepressure](https://www.gamepressure.com/starfield/how-to-build-ships/zb10ecb)).
- **Class A, B, C** comes from the reactor; every part must be at or below the ship's class; piloting skill unlocks
  B and C (3P: [RPG Site](https://www.rpgsite.net/feature/14804-starfield-ship-classes-guide-class-a-b-and-c-ships-explained)).
- **Manufacturers are style families** (Deimos militaristic, HopeTech, Nova Galactic, Stroud-Eklund, Taiyo), but the
  five share three interior styles (3P: [RPG Site, manufacturers](https://www.rpgsite.net/feature/14777-starfield-ship-manufacturers-shipyard-locations-and-all-unique-ship-parts),
  [RPG Site, habs](https://www.rpgsite.net/feature/14778-starfield-ship-habs-guide-interiors-stations-and-what-every-hab-adds-to-your-ship)).
- **Habs are the walkable interior**; doorways and ladders are placed by the game after the design is finished and a
  station is dropped if a ladder lands on it (3P: RPG Site habs). Players fight that randomness with companionways
  ([TechRadar](https://www.techradar.com/gaming/consoles-pc/starfields-ship-builder-makes-me-feel-like-a-kid-again)).
  Lesson: generated interiors from player-placed modules must be predictable and previewable.

### Elite Dangerous

- **Landing pad size is the size class** (small, medium, large); hulls come with fixed slots: core internals (power
  plant, thrusters, frame shift drive, life support, power distributor, sensors, fuel tank), optional internals,
  hardpoints of class 1 to 4 and utility mounts; modules are rated A to E (3P: community schema
  [EDDN outfitting](https://gist.github.com/Marginal/a14d40d20d65750716ac); Coriolis data, e.g.
  [Anaconda](https://raw.githubusercontent.com/EDCD/coriolis-data/master/ships/anaconda.json): 400 t hull, core slots
  of class 8, 7, 6, 5, 8, 8, 5). Which ship needs which pad: (unverified).
- **No walkable ship interiors**: Odyssey's commanders leave ships through a transport ring (3P:
  [GameGrin](https://www.gamegrin.com/previews/elite-dangerous-odyssey-preview/)). **Fleet carriers** are player-owned
  capital ships with 16 pads (8 large, 4 medium, 4 small), 500 ly jumps on tritium, weekly upkeep for installed
  services, one per commander (3P: [PCGamesN](https://www.pcgamesn.com/elite-dangerous/fleet-carriers-update-patch-notes));
  walkable carrier concourses came later (3P: [Gamespress](https://gamespress.com/Elite-Dangerous-Odyssey-adds-spectacular-Fleet-Carrier-interiors-in-Up)).

### Star Citizen

- **Sizes:** snub (needs a carrier), small (to about 25 m), medium (25 to 50 m), large (50 to 150 m), capital (often
  over 150 m), "not absolutes" (wiki: [Ship](https://starcitizen.tools/Ship)).
- **Components** fit item ports restricted "to a single type and size", sizes 0 to 4, grades A to D, classes civilian
  to stealth (wiki: [Ship components](https://starcitizen.tools/Ship_components)).
- **Walkable interiors in flight** from "ship-local physics grids" (official: [Monthly Report May 2015](https://robertsspaceindustries.com/en/comm-link/transmission/14758-Monthly-Studio-Report-May-2015));
  each ship's design blocks out an "internal local grid mesh" (official: [The Shipyard: Ship Mass](https://www.robertsspaceindustries.com/comm-link/engineering/16170-The-Shipyard-Ship-Mass)).

### Block builders: Space Engineers, Avorion, Empyrion

- **Space Engineers**: blocks on a 0.5 m small grid or a 2.5 m large grid; stations are large grids that cannot fly
  (wiki: [Blocks](https://spaceengineers.wiki.gg/wiki/Blocks), [Station](https://spaceengineers.wiki.gg/wiki/Station));
  every block costs PCU against a per-player budget (wiki: [PCU](https://spaceengineers.wiki.gg/wiki/PCU)). Subgrids
  (rotors, pistons, hinges) are the source of "clang" (wiki: [Clang](https://spaceengineers.wiki.gg/wiki/Clang)).
- **Avorion**: freely scalable blocks, no size limit, and NPC ships and stations "procedurally generated, based on
  styles", ships of a style resembling each other (official: [avorion.net](https://avorion.net)).
- **Empyrion**: hover vessels (ground only), small vessels (atmosphere and space, no warp), capital vessels (warp) and
  bases, with CPU budgets per class (official dev post, 2019: [Alpha 11](https://empyriononline.com/goto/post?id=370226));
  "there is no walking in moving ships" (official community manager, 2023:
  [forum](https://empyriononline.com/threads/players-clipping-through-walls-in-a-moving-ship.101299)).

### Kerbal Space Program

- A vessel is a tree of parts; a part attaches to the end of its parent (stack) or its side (surface); attach nodes
  have a type (stack, surface, dock), a size, a breaking force and a crossfeed flag; parts keep their symmetry
  counterparts (3P: [kRPC parts](https://raw.githubusercontent.com/krpc/krpc/main/doc/src/user-guide/parts.rst),
  [KSP API AttachNode](https://anatid.github.io/XML-Documentation-for-the-KSP-API/class_attach_node.html),
  [Part](https://anatid.github.io/XML-Documentation-for-the-KSP-API/class_part.html)). Physics is per part.

### Everspace 2 and X4: Foundations

- **Everspace 2**: nine flyable classes in three weights (light: scout, vanguard, stinger; medium: interceptor,
  sentinel, striker; heavy: gunship, bomber, vindicator), slot counts per class, modular equipment and perks; no
  flyable capital ships (official: [store page](https://store.steampowered.com/app/1128920/EVERSPACE_2/),
  [FAQ](https://everspace-game.com/faq/); 3P: [GamingBolt loadouts](https://gamingbolt.com/everspace-2-guide-all-ships-and-their-complete-loadouts)).
- **X4**: S, M, L, XL decide "where and how many can dock" (S fighters and small traders, M corvettes and frigates,
  L destroyers, XL carriers and builders); wharfs build S and M, shipyards L and XL; stations are "constructed from
  multiple interconnected modules" whose connection points "turn green and form a line with compatible connection
  points" (official: [X4 manual](https://wiki.egosoft.com/download/X4%20Foundations%20Wiki/Manual%20and%20Guides/X4%3A%20Foundations%20Manual/WebHome/X4_%20Foundations%20Manual.pdf?rev=1.1),
  pp. 65-67, 92, 95-118).

## 2. What the survey says

| Game | Size classes | Built how | Walk inside | Generated |
|---|---|---|---|---|
| No Man's Sky | small ships; corvettes; freighters; frigates (not flown) | authored part sets per type, picked by seed; fabricator and corvette workshop from salvaged parts | corvettes, freighters | every ship, from part sets |
| Starfield | class A/B/C by reactor | snap modules, required set, flight check | habs | interior doors and ladders |
| Elite | pad size S/M/L, fleet carriers | fixed hulls, sized and rated modules | carriers only | no |
| Star Citizen | snub to capital | fixed hulls, sized item ports | every ship | no |
| Space Engineers, Avorion, Empyrion | grid size or class with budgets | free block building | SE and Avorion partly; Empyrion no | Avorion NPC ships by style |
| KSP | none (mass and part size) | part tree, attach nodes, symmetry | no | no |
| Everspace 2, X4 | light/medium/heavy; S/M/L/XL | fixed hulls with equipment | no | no |

1. **Size class is about where a ship can go and what docks where**, not just length: Elite's pads, X4's docking
   sizes, Star Citizen's snubs that need carriers, NMS's freighters that never land.
2. **Roles are stat biases on the same machinery.** NMS's four core types differ by a stat bonus and inventory;
   Everspace's classes by slot counts and perks. A role is data.
3. **Interiors split ships into two kinds**: cockpit-only small craft, and ships you walk in. Every game with walkable
   ships treats the inside as its own space (NMS's "multiple physics worlds", Star Citizen's local grids); Empyrion,
   which does not, cannot let players walk in a moving ship.
4. **Players build two ways.** Swap parts at fixed slots (NMS fabricator, Elite, Star Citizen, Everspace) or snap
   modules into a hull shape (NMS corvettes, Starfield, X4 stations); free block building (Space Engineers, Avorion)
   is a different game whose ships look like what the player made, not like a generator's style.
5. **NMS already stores a ship as a generator id plus a seed**, which is what Veach's records do (ADR 0117's
   `id@version` plus seed), generalized from one seed per ship to one per part.

## 3. Recommendation for Veach

### Size classes

Ships are never scaled ([ADR 0049](../../adr/0049-scale-model.md)): every number below is meters at every s.

| Class | Length | Lands | Interior | Physics | Examples |
|---|---|---|---|---|---|
| **S, small craft** | 8 to 30 m | anywhere flat enough, on pads, in hangars | cockpit only | one rigid body in the surface or free-flight scene | NMS starships, Elite small and medium |
| **M, corvette** | 30 to 80 m | flat ground and large pads | walkable, a few rooms, crew of 1 to 4 | exterior body in the outside scene plus an interior scene | NMS corvettes, Starfield ships |
| **L, capital** | 150 m to 2 km | never: orbit and deep space only | walkable, editable, hangars for S craft | one ship scene covering the interior and a bubble around the hull | NMS freighters, Elite fleet carriers |

Stations are not a ship class: a station is a base in an orbit frame, built with the same interior grid as an L ship
([04](04-interiors.md)). Frigates and fleets (ships the player commands but never flies) are L or M records in
simulation LOD ([ADR 0057](../../adr/0057-simulation-lod.md)), later.

### Types

A type is data: a hull family, its sockets, which slots are required, stat biases and the defaults the ship generator
uses. The toolbox ships these, and games add their own:

| Type | Class | What it is for | Bias |
|---|---|---|---|
| `shuttle` | S | the starter, all-round | balanced, cheap |
| `fighter` | S | combat | agility, weapon sockets |
| `hauler` | S | cargo | cargo, hull, mass |
| `explorer` | S | range and scanning | fuel, jump range, scanner socket |
| `corvette` | M | a small crewed home that flies and lands | interior rooms, landing gear, modest cargo |
| `freighter` | L | a capital ship in orbit: base, storage, hangar | interior volume, hangar, no atmosphere |

NMS's exotic, solar, living and Sentinel ships are, in these terms, **style families and generators**, not new
machinery: an organic hull generator (SDFs, [02](02-part-grammars.md)), a solar-sail part, a crashed-ship variant. They
come after the six types work.

### Generated, hand-authored, player-built

- **Generated:** every part, and every ship nobody built (NPC traffic, ships for sale, crashed and derelict ships,
  NPC freighters and their interiors). A whole NPC ship comes from a ship generator that outputs a modular record
  (type and seed in, one part record per slot out), so even generated ships are made of parts that can be salvaged.
- **Hand-authored:** a game's special ships and parts. An authored part is a part generator whose output is a cooked
  glTF mesh with socket markers (a "kitbash" generator, [02](02-part-grammars.md)); it plugs into the same sockets,
  stats and records.
- **Player-built:** S and M exteriors by choosing a part per socket (and tuning its parameters within ranges, a
  product question in the [review packet](review-packet.md)); M and L interiors on a room grid. Free block building of
  hulls is not recommended (§2 item 4).
