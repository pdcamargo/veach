--!strict
-- The planet lab's weather overlay (docs/specs/weather/spec.md): the slice's planet at s = 0.1 seen from orbit with
-- the canonical weather drawn over it: wind arrows, precipitation and storms, and the systems' centers. V cycles the
-- overlay's modes; N and M move the weather shown 6 hours back and ahead (or set PlanetLab.weather_hours).
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
})
veach.spawn("lab"):set(c.PlanetLab, { hour = 11, weather = "all" })
veach.spawn("camera"):set(c.PlanetCamera, { latitude = 30, longitude = 0, altitude = 1600000, heading = 0, pitch = -90 })
