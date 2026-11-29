--!strict
-- Oceans (ADR 0112): the slice's planet at s = 0.1 with the built-in temperate type's seas (about half the surface,
-- drawn per body), seen from 2,000 km over the morning side. Move PlanetCamera down to a coast (try latitude -34.76,
-- longitude 43.945, altitude 400, heading 45, pitch -10) to see the beaches and the shallow shelves.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
})
veach.spawn("lab"):set(c.PlanetLab, { hour = 11 })
veach.spawn("camera"):set(c.PlanetCamera, { latitude = 30, longitude = -60, altitude = 2000000, heading = 0, pitch = -90 })
