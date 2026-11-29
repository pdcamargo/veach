--!strict
-- The scatter (docs/guides/scatter.md, VCH-159): the slice's planet at s = 0.1, the camera at eye height in a
-- grassland meadow at the edge of a forest, mid-morning: dense grass carpets, oaks, birches and spruces, bushes,
-- ferns and stones placed by the biome's scatter sets. Other views (docs/research/spikes/scatter/README.md): altitude
-- 200 or 2000 with pitch -15 to -25 for the forests from the air, 1200000 with pitch -89 for the planet; latitude 2.7,
-- longitude -75.98 for the desert's rocks and tufts. planet_lab_scatter_alien.luau is the same place in palette
-- colors, where the alien flora grows. Placement takes a few seconds of frames: step 150 before a screenshot.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
})
veach.spawn("lab"):set(c.PlanetLab, { hour = 10 })
veach.spawn("camera"):set(c.PlanetCamera, { latitude = -0.9, longitude = -121.2, altitude = 1.7, heading = 220, pitch = -4 })
