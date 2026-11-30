--!strict
-- Bookmark: on the moon (docs/guides/playing-the-slice.md, ADR 0146).
-- Landed on home's largest moon at s = 0.1, in daylight with the
-- home planet up in its sky: no air, a black sky, a hard sun, stars by
-- day. Walk and dig as at home; hold N to fly home.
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
	body = "moon",
	camera_pitch = 58,
})
