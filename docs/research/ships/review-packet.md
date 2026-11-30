## Review packet: ships, from classes and building to freighter interiors and parts as items

- **Decision needed:** which ship classes the toolbox starts with, how far players can build ships, how far freighter
  interiors and ownership go, and whether ship parts are items in an economy.
- **Context:** Veach is a toolbox for No Man's Sky-style planet games; today the player's ship is a box. The owner
  decided that ships are procedural and modular: each part (hull, cockpit, wings, engines) is generated from its own
  seed and attaches at a socket (a mounting point with a kind and a size class), players combine parts, and big ships
  stay in orbit with interiors players can own and build in. The engineering is settled (ADRs 0134 to 0136): a ship
  is a short record listing its parts, stats come from the parts, a walkable ship has its own coordinate frame and
  physics (so walking inside one at 7.9 km/s works), and interiors are rooms on a grid. The questions below change
  the game itself.
- **Options:**
  1. *Classes.* **A:** Small craft (S, cockpit only) and freighters (L, never land, walkable). No Man's Sky before
     2025 worked this way; it covers what the owner asked for. **B:** A plus corvettes (M, 30 to 80 m, walkable, fly
     and land), as No Man's Sky's 2025 update has. M is the hardest case (walking inside a ship that accelerates and
     lands) and gets its own spike. **C:** S only for now. The data supports all three.
  2. *Exterior building.* **A:** Swap whole parts at sockets (NMS's fabricator, Elite). **B:** A plus tuning each
     part's parameters within ranges (span, length, colors), like Spore's sliders; generators already take
     parameters, so it costs almost nothing extra. **C:** Free block building (Space Engineers, Avorion). Ships then
     look like what players placed rather than like a style, and moving block ships are known for physics glitches.
  3. *Asymmetry.* Can players fill mirrored sockets (left and right wing) differently?
  4. *Freighters and ownership.* Rooms on a grid in the ship, edited like No Man's Sky's freighter bases; the owner
     edits, and visitors get permissions (friends, crew, public). Open: how many freighters per player (NMS: one),
     how many small ships (NMS: 12), and whether planet bases use the same building system.
  5. *Parts as items.* **A:** Parts are items with quality tiers (like NMS's C/B/A/S), found, salvaged, bought and
     traded; ships are repaired, never lost for good. **B:** A plus permanent loss on destruction (EVE). **C:** Every
     part unlocked (creative only).
  6. *Looks and stats.* Either a part's look shows what it does (a bigger nozzle means more thrust, as on NMS
     corvettes), or looks are free and stats come from a separate rating (NMS's fabricator).
  7. *Sharing.* A ship's record becomes a short text code. Does a shared code give a ready ship, or a blueprint you
     fill with parts you own?
  8. *Style families.* How many visual families to start with (two are planned, industrial and sleek), and when
     organic "living" ships come.
- **Recommendation:** 1B, built in the order S, then L, then M once the freighter works. 2B. 3: no at first, with
  hulls allowed to opt in. 4: one freighter per player by default, small ships capped per game (default 12), and one
  building system for freighters and planet bases. 5A. 6: looks tied to stats. 7: blueprints in survival, ready ships
  in creative. 8: two families, living ships after the first six types work. If SP-ship-1's screenshots show
  generated parts can't look like one designed ship, I'd fall back to authored part sets per style (NMS's approach).
- **Risks and reversibility:** two things get expensive to undo once saves and shared codes exist: the record
  format, and the rule that a part keeps its shape when it moves while its paint comes from the host ship. Classes,
  limits, tiers and prices are data and cheap to change. Free building added later needs its own hull generator and
  retrofitted interiors.
- **Evidence:** no measurements yet; SP-ship-1 produces the first screenshots and timings. Precedents: No Man's Sky's
  [Orbital](https://www.nomanssky.com/orbital-update/) (ships built from salvaged parts) and
  [Voyagers](https://www.nomanssky.com/voyagers-update/) (modular corvettes with interiors, "multiple physics
  worlds") updates; Starfield's module builder; Elite's rated modules. Files: `docs/research/ships/`, ADRs
  0134 to 0136, backlog VCH-205 to VCH-210.
- **Questions for the owner:**
  1. Classes: A, B or C? (B recommended, built S, then L, then M.)
  2. Exterior building: A, B or C? (B recommended.)
  3. Asymmetric builds allowed: yes or no?
  4. One freighter per player, and one building system for freighters and planet bases: yes or no to each?
  5. Parts as items: A, B or C?
  6. Looks tied to stats: yes or no?
  7. Shared codes: blueprint, ready ship, or depends on the game mode?
  8. Start with two style families: yes, or name the ones you want?
