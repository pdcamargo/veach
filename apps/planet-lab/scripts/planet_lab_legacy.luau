--!strict
-- The planet lab on the first slice's legacy terrain (Universe.terrain = "legacy": the fixed graphs before biomes), for
-- before/after comparisons with scripts/planet_lab.luau. Same seed, scale and camera.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
	terrain = "legacy",
})
veach.spawn("lab"):set(c.PlanetLab, { hour = 10 })
veach.spawn("camera"):set(c.PlanetCamera, { latitude = 20, longitude = 0, altitude = 3000, heading = 0, pitch = -20 })
