--!strict
-- Foliage measurements (docs/research/spikes/foliage/README.md): the meadow bookmark without the HUD, the camera
-- turning 1.5 degrees a second (slow motion).
-- Landed in the equatorial grassland at a forest's edge, 10:00 local (the
-- clock skips ahead): dense grass, broadleaf and pine forest, undergrowth.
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
	hud = false,
	camera_turn = 1.5,
})
