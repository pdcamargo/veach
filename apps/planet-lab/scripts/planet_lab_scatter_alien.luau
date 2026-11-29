--!strict
-- The scatter on an alien-looking home (docs/guides/scatter.md, VCH-159): planet_lab_scatter.luau's place in palette
-- colors. Scatter sets with "colors": "palette" grow here instead of the Earth-like ones: spiral, tendril and fan trees,
-- glowing pods, violet and teal carpets, crystals on the heights.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
	surface_colors = "palette",
})
veach.spawn("lab"):set(c.PlanetLab, { hour = 10 })
veach.spawn("camera"):set(c.PlanetCamera, { latitude = -0.9, longitude = -121.2, altitude = 1.7, heading = 220, pitch = -4 })
