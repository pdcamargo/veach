--!strict
-- Bookmark: sunset (docs/guides/playing-the-slice.md).
-- The default site's latitude where the sun is setting, 3 degrees up:
-- sunset light, long shadows, the sky turning.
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
	site = "auto",
	sun_elevation = 3,
	camera_pitch = 10,
})
