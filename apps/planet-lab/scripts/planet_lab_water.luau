--!strict
-- The water spike (docs/specs/water/spec.md, VCH-155): the planet lab's planet at s = 0.1 with its sea level raised
-- (biomes/seas.planet.json), the canonical waves under a 10 m/s stub wind, the camera a few meters over the sea near
-- a coast in the late afternoon. Change WindStub on the universe entity to see the sea follow the wind.
local veach = require("@veach")
local c = veach.components

local universe = veach.spawn("universe")
universe:set(c.WindStub, { speed = 10, heading = 60 })
universe:set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
})
veach.spawn("lab"):set(c.PlanetLab, { planet_type = "lab:seas", hour = 16 })
veach.spawn("camera"):set(c.PlanetCamera, { latitude = -24.19, longitude = -34.1, altitude = 6, heading = 90, pitch = -6 })
