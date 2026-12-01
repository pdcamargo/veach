--!strict
-- World variety stability (docs/research/spikes/world-variety/README.md): the meadow from 50 m, still, where flowers,
-- pebbles and mushrooms are a few pixels: consecutive frames (VEACH_SCREENSHOT_FRAMES=4) compared with
-- `veach imgdiff` show whether the new small things sparkle.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
})
veach.spawn("lab"):set(c.PlanetLab, { hour = 10 })
veach.spawn("camera"):set(c.PlanetCamera, { latitude = -0.9, longitude = -121.2, altitude = 50, heading = 220, pitch = -25 })
