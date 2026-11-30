--!strict
-- Grass measurements (docs/research/spikes/grass/README.md): the craft flies itself down from orbit onto the meadow
-- bookmark's site, (1300 m over the radius: about 500 m over the ground there) hovers at 50 m, lands, and the pilot gets out and walks. Run with --frames and
-- VEACH_SCREENSHOT_FRAMES / VEACH_SCREENSHOT_STEP for a sequence: the field from altitude, the downwash, the walk.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
})
veach.spawn("slice"):set(c.Slice, {
	start = "orbit",
	orbit_altitude = 1300,
	site = "place",
	latitude = -0.9,
	longitude = -121.2,
	autopilot = true,
	hud = false,
})
