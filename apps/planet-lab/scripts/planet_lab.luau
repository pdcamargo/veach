--!strict
-- The planet lab (docs/guides/biomes.md): the slice's planet at s = 0.1, the sun held at mid-morning over the camera,
-- the camera 3 km over a volcano field. Edit biomes/ and the planet rebuilds; set PlanetLab and PlanetCamera from MCP
-- (set_component) or here.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
})
veach.spawn("lab"):set(c.PlanetLab, { hour = 10 })
veach.spawn("camera"):set(c.PlanetCamera, { latitude = 20, longitude = 0, altitude = 3000, heading = 0, pitch = -20 })
