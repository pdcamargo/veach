# 05: Ownership, persistence and multiplayer readiness

Part of the ships research ([synthesis](00-synthesis.md)). The question: who owns a ship or freighter, how ships and
their edits are saved and versioned ([ADR 0055](../../adr/0055-universe-identity-and-versioning.md)), how a server
will own them later ([ADR 0056](../../adr/0056-server-authoritative-multiplayer.md)), how ships are shared, and how mods
add parts. Decided in [ADR 0134](../../adr/0134-ships-are-records-of-generated-parts-at-sockets.md) (records, versions,
share codes) and [ADR 0136](../../adr/0136-capital-ships-are-frames-with-their-own-scene-and-a-build-grid.md)
(interiors, saves, ownership).

## 1. Survey

### Ships as files and codes

- **No Man's Sky** stores an owned ship as a scene resource name plus a 64-bit seed
  (`PlayerStateData → ShipOwnership[] → Resource{Filename, Seed}`; 3P:
  [save structure](https://github.com/dwmuller/NMSInventoryExplorer/blob/master/save-file.rkt)); save editors export
  and import ships ([NMSSaveEditor](https://github.com/goatfungus/NMSSaveEditor)), players trade seeds through such
  tools ([Steam thread](https://steamcommunity.com/app/275850/discussions/0/361798516963641374)) and share ships by
  their location ([Kotaku](https://kotaku.com/the-no-mans-sky-community-that-feels-like-a-car-show-1834176655)). No
  official share code (unverified negative).
- **KSP** `.craft` files are plain text trees of `PART {}` blocks naming each part (3P:
  [KML](https://github.com/my-th-os/KML), [save diff](https://gist.github.com/sofar/b40760dacbdfab58a4b5)); a craft
  with a missing modded part reportedly fails to load (unverified, forum snippets). KerbalX filters shared craft by
  the mods they need ([KerbalX](https://kerbalx.com/)).
- **Space Engineers** blueprints are `bp.sbc` XML; a reader reports "unknown blocks" without the mod
  ([BPSum](https://github.com/lasa01/BPSum)); on PC the game reportedly drops missing modded blocks and pastes the rest
  (user report, [Keen tracker](https://support.keenswh.com/spaceengineers/xbox/topic/xbox-blueprint-automatic-missing-block-removal)).
  Projectors show a blueprint as a ghost to weld up at normal cost ([Projector](https://spaceengineers.wiki.gg/wiki/Projector)).
- **Elite Dangerous** writes a `Loadout` journal event (ship, modules by slot, engineering) that community tools read
  ([journal docs](https://elite-journal.readthedocs.io/en/latest/Startup.html)).
- **EVE Online** fittings are text: `[Hull, Fit name]` then module lines per slot rack, plus a one-line DNA form of
  type ids for chat links (official: [fitting guide](https://developers.eveonline.com/docs/guides/fitting/)); CCP
  adopted the community format for import and export ([news](https://www.eveonline.com/news/view/import-export-fittings)).
- **Images that carry the design**: Cosmoteer (as Starwright) gzips the ship and hides it in the low bits of a
  screenshot's pixels because "many (if not most) image-sharing websites strip out the image metadata"
  ([devblog](https://blog.cosmoteer.net/2012/01/starwright-steganography.html)); Spore did the same with 128 × 128 PNG
  thumbnails carrying the model XML ([Archive Team](https://wiki.archiveteam.org/index.php/Spore),
  [pollen metadata](https://spore-community.github.io/docs/pollination/pollen_metadata)).
- **Barotrauma** `.sub` files are gzipped XML with a preview, identified by MD5
  ([SubmarineInfo.cs](https://raw.githubusercontent.com/FakeFishGames/Barotrauma/master/Barotrauma/BarotraumaShared/SharedSource/Map/SubmarineInfo.cs));
  servers send the sub to clients by name and hash ([FileSender.cs](https://raw.githubusercontent.com/FakeFishGames/Barotrauma/master/Barotrauma/BarotraumaServer/ServerSource/Networking/FileTransfer/FileSender.cs)).

### Ownership

- **No Man's Sky**: up to 12 owned starships (official: [Fractal](https://www.nomanssky.com/fractal-update/)), one
  freighter (3P: [Wikibooks](https://en.wikibooks.org/wiki/No_Man%27s_Sky/Freighter)), and friends can be invited aboard
  (official: [NEXT](https://www.nomanssky.com/next-update/)).
- **Elite fleet carriers**: owner-set docking permissions for everyone, friends or squadron, and weekly upkeep per
  installed service (Frontier community manager post, unverified: page refused).
- **Star Citizen**: ships bought or rented; insurance replaces a destroyed ship after a claim timer (wiki:
  [Purchasing ships](https://www.starcitizen.tools/Purchasing_ships), [Ship insurance](https://starcitizen.tools/Ship_insurance)).
- **EVE**: insurance pays a share of the hull's estimated value, not a ship; fitted modules and cargo are not covered
  ([EVE University](https://wiki.eveuniversity.org/Insurance)).
- **Starfield**: about ten owned ships (3P: [GGRecon](https://ggrecon.com/guides/starfield-how-many-ships-can-you-own));
  stolen ships must be registered before they can be modified (unverified).

### Authority for vehicles

- Server authority with client prediction and replay of stored moves on correction, best when each client clearly
  owns its objects (Fiedler, [Networked Physics 2004](https://gafferongames.com/post/networked_physics_2004/));
  separate authority and ownership per object with sequence numbers (Fiedler,
  [Networked Physics in VR](https://gafferongames.com/post/networked_physics_in_virtual_reality/)); a priority
  accumulator chooses what goes in each packet ([State Synchronization](https://gafferongames.com/post/state_synchronization/)).
- Space Engineers predicts hierarchically for players standing on ships and turns client prediction off when
  corrections pile up: "there is no way you can predict the outcome of another player's ship movement" (Hlousek,
  [80.lv](https://80.lv/articles/jan-hlousek-on-setting-up-in-game-physics-optimization/)).
- Star Citizen's server meshing transfers authority over entities between servers, and large ships "such as a Javelin
  could have their own dedicated server" (official Q&A, mirrored: [18397](https://api.star-citizen.wiki/comm-links/18397)).
- Rocket League's networked physics (Cone, [GDC 2018](https://www.gdcvault.com/play/1024972/It-IS-Rocket-Science-The))
  and Overwatch's prediction (Ford, [GDC 2017](https://www.gdcvault.com/play/1024001/-Overwatch-Gameplay-Architecture-and))
  are the standard references for predicted vehicles and characters.

### Mods adding parts

- KSP's ModuleManager patches part configs by name with `:NEEDS[...]` conditions and ordering
  ([syntax](https://github.com/sarbian/ModuleManager/wiki/Module-Manager-Syntax)); Space Engineers' modded blocks are
  definition entries by type and subtype ([CubeBlocks](https://spaceengineers.wiki.gg/wiki/Modding/Reference/SBC/CubeBlocks)).
  The failure mode in every game is the same: a design that names a part nobody has.

### Versioning

- NMS updates promise terrain and bases are kept (official: [Origins](https://www.nomanssky.com/origins-update/),
  [Worlds Part II](https://www.nomanssky.com/worlds-part-ii-update/)) after Atlas Rises "regenerated" the galaxy and
  moved bases (official: [Atlas Rises](https://www.nomanssky.com/atlas-rises-update/)); players still report changed
  planets ([Steam](https://steamcommunity.com/app/275850/discussions/0/601914519534519452/)). Whether owned ships kept
  their looks through those updates: unverified. A ship stored as "a generator plus a seed" changes when the generator
  changes, unless the generator's version is part of the record.

## 2. Design for Veach

### Identity and anchoring

- **A generated ship is not stored.** NPC traffic, ships for sale, derelicts and NPC freighters are regenerated from
  their address and seed (an `ObjectAddress`-derived id, [ADR 0050](../../adr/0050-universe-addresses-and-seeds.md))
  through the ship generator, like trees in the scatter.
- **A ship is anchored** when a player owns it, edits it, damages it or salvages from it (ADR 0055's anchoring, applied
  to a ship). From then on it is a persistent entity (VCH-103) whose record is saved.

### What is saved

The ship's components save with its entity in `entities/<frame-id>.jsonl` (ADR 0055's layout): `Ship` (the record),
`Owner`, the frame pose or the orbit it rides, and its state (fuel, cargo, damage). Interiors are bigger and change
on their own, so they get a file per ship, which ADR 0136 adds to the save layout:

```text
<name>.vsave/
  entities/<frame-id>.jsonl        the ship entity: Ship, Owner, pose or orbit, state
  ships/<ship-id>/interior.json    the materialized interior (rooms, objects), canonical JSON
  journal/                         interior ops since the last full save, like terrain ops
```

### Versions: looks pinned per part, numbers current

- **Every part record names its generator with its version** (`space:wing.swept@1`). The part registry keeps every
  released version runnable with committed golden hashes, as ADR 0055 requires of stages; a new look is a new version,
  and a ship built from `@1` parts looks the same forever. New ships and unanchored generated ones use the newest
  version through the ship generator (refreshable, in ADR 0055's terms).
- **Gameplay numbers come from the rules data in the current epoch** ([03](03-stats.md)): a balance change applies to
  every ship at once, and is part of the universe fingerprint, so a multiplayer client with other rules is refused
  with the fix.
- **Retiring a version** works as for stages: a bake migration rewrites the records that use it to a newer version
  (with a visible look change) or to an equivalent kitbash mesh.

### Sharing: the record is the share code

- A ship record is a few hundred bytes of canonical JSON (a dozen parts with seeds and parameter overrides). Its share
  code is `veach-ship:1:` plus base64url of the compressed canonical JSON and a checksum, short enough to paste in chat
  (EVE's text fittings are the precedent); the same JSON is a `.vship.json` file for tools and agents.
- **A code carries what it needs**: the generator ids with versions and the mods that provide them, so a recipient
  without them gets an error naming the mod and the fix, not a broken ship (KSP's failure, fixed). It never carries
  paint assets, meshes or stats: those are regenerated.
- **Images later**: a screenshot with the code in its pixels (Cosmoteer and Spore) is a UI feature on top.
- Whether shared ships are blueprints to build from collected parts or ready ships is product
  ([review packet](review-packet.md)); the data is the same either way.

### Ownership

- **`Owner`** names a player's persistent id and a small permission list per role (pilot, build, use storage,
  enter), with presets (private, friends, crew, public). Owner and permissions are generic (bases, items and vehicles
  share them), so the component belongs with networking in the engine when VCH-095 starts it; ships use it.
- **How many ships and freighters a player may own** is a game rule in the rules data. The data allows any number.

### Multiplayer readiness

Following ADR 0056's tiers:

| What | Tier | On the wire |
|---|---|---|
| Generated ships (NPC, derelict, for sale) and their interiors | regenerated | nothing: address and seed |
| A ship's record | replicated | a reliable event when it changes (rarely) |
| Its pose, velocity, fuel, damage | replicated | delta snapshots, in its frame |
| Its stats, meshes, colliders | regenerated from the record | nothing |
| Interior edits | replicated | ops ordered by the server per ship, like terrain ops |
| Crew and objects inside | replicated | positions in the ship's frame |
| Paint, wear, engine glow | cosmetic | nothing |

- **Interest follows frames** (ADR 0056): a client inside a freighter receives the freighter's frame chain and its
  scene's contents; a freighter far away is one roster line.
- **Prediction inside a ship is easy because positions are in the ship's frame.** A crew member's prediction never
  depends on the ship's motion; only the pilot predicts the ship. This is Space Engineers' "hierarchical prediction"
  given by construction.
- **Authority**: the server simulates every ship; a ship's scene is a natural unit to move to its own server process
  later (Star Citizen's large ships with their own server), which ADR 0056's separate `authority` field allows.

### Mods adding parts

- **A data mod** (JSON or Luau) adds presets, ship types, style families, rules and sockets, and **Luau part
  generators** that emit sections for the shared mesher, run in the generator sandbox
  ([ADR 0070](../../adr/0070-generator-sandbox-rules.md)), vendored into saves by hash as ADR 0055 requires. This is
  how an agent or a player designs a new part without C++.
- **A C++ module** adds a new generator family (a new mesher input kind, SDF hulls). Its ids and versions enter the
  manifest, and a save or share code that needs it says so when it is missing.
