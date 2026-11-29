--!strict
-- Bookmark: night (docs/guides/playing-the-slice.md).
-- Land at 40 degrees south (in its winter at the start) where the sun is 25
-- degrees down: the night sky, moonlight and the moons, the camera looking up.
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
	site = "near",
	latitude = -40,
	sun_elevation = -25,
	camera_pitch = 25,
})
