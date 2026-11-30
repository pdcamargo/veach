--!strict
-- Bookmark: a generated ship (docs/guides/playing-the-slice.md, docs/guides/ships.md).
-- Landed on the first slice's site (flat land at 40°N) in an industrial shuttle that space:ship@1 made from seed 1 instead of the box: its collider
-- is the box around its parts, its mass and its FlightAssist's authority come from its parts. Change ship_type
-- (space:shuttle, space:fighter, space:hauler, space:explorer), ship_style (space:style.industrial@1,
-- space:style.sleek@1) or ship_seed to fly another; craft = "box" is the first slice's craft.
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
	ship_type = "space:shuttle",
	ship_style = "space:style.industrial@1",
	ship_seed = "1",
})
