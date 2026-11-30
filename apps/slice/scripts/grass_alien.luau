--!strict
-- Grass measurements (docs/research/spikes/grass/README.md): the meadow bookmark on a palette body, where the
-- grassland grows the alien carpet (wide, soft violet blades with teal drifts) and glowing stalks.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
	surface_colors = "palette",
})
veach.spawn("slice"):set(c.Slice, {
	start = "ground",
	site = "place",
	latitude = -0.9,
	longitude = -121.2,
	hud = false,
})
