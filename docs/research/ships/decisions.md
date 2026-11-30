# Ships: the owner's decisions (2026-11-30)

Answers to the [review packet](review-packet.md). The guiding rule from the owner: **the engine and toolbox provide
mechanisms; each game sets the rules as data.** Limits, tiers, loss and stat mappings are game rules, never engine
constraints.

| Question | Decision |
|---|---|
| Classes | **S + M + L**, built in the order S, then L, then M (packet 1B). |
| Exterior building | **Swap whole parts and tune each within ranges** (span, length, colors), like Spore's sliders (2B). |
| Asymmetry | **No at first**; a hull can opt in to different parts in mirrored sockets. |
| Freighters per player | **A per-game setting, not an engine rule.** The toolbox default is no cap; a game sets its own limit. Interiors load only while someone is inside or about to dock, so parked freighters cost only their exterior. |
| Building system | **One building mechanism for freighters, corvettes and planet bases, with catalogs separated by data.** Each buildable piece declares where it is allowed (freighter, corvette, base, any mix); an interior can start from a template with **core rooms** (a freighter's bridge, crew quarters, hangar...) that can be upgraded and decorated but not removed, and the player builds around them. |
| Parts as items | **Tiered items, C, B, A, S, plus Unique.** A unique part is a fixed seed and parameters (possibly hand-tuned) plus an effect hook: a Luau or C++ modifier on stats or behavior (e.g. a colored trail, a built-in scanner, cooler wings). Ships are repaired, not lost, in the owner's game; **permanent loss stays possible as a game rule** and the engine never forbids it. |
| Looks and stats | **Looks tied to stats by default, as per-game rules data** (the mapping from part parameters to gameplay numbers already lives in the rules stored with the universe version, ADR 0134). A unique part may override the mapping. |
| Sharing | What a share code grants (blueprint or ready ship) is **per game or mod**. **Ready ships exist too**: NPC ships, ships for sale, and wrecks are made whole by the whole-ship generator, but each is still a record of parts, so a bought or claimed ship can have parts swapped. |
| Style families | A shared design language that keeps independently generated parts coherent; families are data, so games and mods add their own. **The first two: industrial and sleek.** Living ships later. |
| Sets | **A set is a named collection of matching parts** (each an ordinary part preset: generator, params, seed range, style), e.g. an ornithopter set inspired by Dune's ornithopters. Parts still mix and match. **Set bonuses are rules data**: modifiers that apply when N parts of a set are fitted (e.g. 2 parts: +5% lift; the full set: +10% speed), using the same effect hook as unique parts. Per game. |
| Dragonfly wing | **A wing generator of its own**: several pairs of long, narrow blades on a root hub (count, length, sweep, taper as params), and **the first articulated part**: blades flap or blur when hovering and fold when landed. Brings joints between parts (later: landing gear, folding wings, canopies). Queued right after SP-ship-1. |

Consequences for the spikes: VCH-206 (SP-ship-1) builds tiers and the unique-part hook into the record and the
generator registry from the start (the hook may be a stub that modifies stats); VCH-209 (SP-ship-4) treats freighter
limits, loss and share-code grants as game-rule data.
