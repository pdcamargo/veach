--!strict
-- The sea (docs/specs/water/spec.md, docs/specs/visual-ocean/spec.md, VCH-155): the slice's planet at s = 0.1 with the
-- built-in temperate type's seas, the camera 20 m over the water off a sandy beach before noon: surf on the shallows,
-- swash running up the sand and back, wet sand, the sun's glitter. The wind is held at 10 m/s by WindStub; remove it
-- to let the weather's wind drive the sea. Other views (docs/research/spikes/visual-ocean/README.md): pitch -1 at
-- altitude 2 for the beach at eye height, altitude 200 at latitude -34.087, or altitude 2000000 to see the planet.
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
veach.spawn("lab"):set(c.PlanetLab, { hour = 11 })
veach.spawn("camera"):set(c.PlanetCamera, { latitude = -34.081, longitude = 43.8, altitude = 20, heading = 0, pitch = -5 })
