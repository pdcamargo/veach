--!strict
-- Bookmark: the forest's edge in a thunderstorm by day (VCH-223, VCH-224; docs/guides/playing-the-slice.md).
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
	local_time = 13.0,
	camera_yaw = 270,
})
-- F3 cycles the forced weather from here.
veach.spawn("forced weather"):set(c.WeatherOverride, { condition = "thunderstorm", fade = 1, ground_speed = 2000 })
