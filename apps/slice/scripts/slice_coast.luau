--!strict
-- Bookmark: the coast (docs/guides/playing-the-slice.md).
-- Landed 50 m inland of the shore nearest the default site, facing
-- the sea: the ocean's waves, surf, swash, wet sand and glint.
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
	site = "coast",
	camera_pitch = 15,
})
