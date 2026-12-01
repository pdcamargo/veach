--!strict
-- Bookmark: a lake (docs/guides/playing-the-slice.md).
-- Landed on the shore of the deepest lake of home's river country (ADR 0149),
-- facing the water: a calm surface mirroring the far bank, the shore following
-- the valley's contours, the river running in at one end and out over the dam.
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
	site = "lake",
	local_time = 12,
	camera_yaw = -35,
})
