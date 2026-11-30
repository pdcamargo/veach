--!strict
-- Bookmark: an alien world (docs/guides/playing-the-slice.md). Home drawn in its palette colors (the opt-in
-- procedural albedo, docs/specs/terrain-materials/spec.md): landed in the equatorial grassland at 10:00 local, where
-- the palette sets grow violet and teal carpets, spiral, tendril and fan trees, glowing pods and crystals.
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
})
