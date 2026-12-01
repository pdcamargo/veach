--!strict
-- Bookmark: a foggy dawn (docs/guides/playing-the-slice.md, ADR 0150).
-- The meadow at the forest's edge at 06:30 local, the sun just up: fog lying in the
-- low ground and along the forest, lifting through the morning (mostly gone by
-- 10:00).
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
	local_time = 6.5,
})
