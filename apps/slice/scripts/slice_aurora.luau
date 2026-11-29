--!strict
-- Bookmark: the aurora (docs/guides/playing-the-slice.md).
-- Landed at 70 degrees on the pole that is in night, at local midnight:
-- the aurora, the stars, the moons if they are up.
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
	site = "aurora",
	camera_pitch = 30,
})
