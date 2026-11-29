--!strict
-- Bookmark: canyon country (docs/guides/playing-the-slice.md).
-- Landed in the eroded canyon region (ADR 0118, ADR 0122): rock
-- beds, side canyons, mesas.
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
	site = "canyon",
})
