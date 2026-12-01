--!strict
-- Bookmark: a cave mouth in the grassland north of the meadow, 16:00 (VCH-235, ADR 0152; docs/guides/playing-the-slice.md).
-- The rock ahead is the cave: an entrance pit that leads into an arched passage under the hill; X gets out, walk in.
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
	latitude = -0.7688,
	longitude = -121.2063,
	local_time = 16.0,
	camera_yaw = 90,
})
