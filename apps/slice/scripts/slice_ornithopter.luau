--!strict
-- Bookmark: an ornithopter (docs/guides/playing-the-slice.md, docs/guides/ships.md; VCH-211).
-- Landed on the first slice's site in a dragonfly-winged ship of the ornithopter set: its blades lie folded along
-- the hull; with the engine on they beat while it hovers low and slow, and spread in flight.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
})
veach.spawn("slice"):set(c.Slice, {
	start = "ground",
	camera_yaw = 140,
	craft = "ship",
	ship_type = "space:ornithopter",
	ship_style = "space:style.sleek@1",
	ship_seed = "1",
})
