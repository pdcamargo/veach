--!strict
-- Bookmark: the meadow at a low sun, 17:00, long shadows over the grass (VCH-223, VCH-224; docs/guides/playing-the-slice.md).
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
	site = "place",
	latitude = -0.9,
	longitude = -121.2,
	local_time = 17.0,
	camera_yaw = 90,
})
