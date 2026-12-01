--!strict
-- World variety (docs/research/spikes/world-variety/README.md, VCH-227): the slice's planet at s = 0.1 around the meadow
-- bookmark, one view every 200 frames: the meadow at eye height, its flowers up close, the forest's floor, the forest's
-- edge from 50 m, the meadow from 50 m. VEACH_SCREENSHOT_FRAMES=1000 VEACH_SCREENSHOT_STEP=200 with --frames 1199
-- writes one image a view. variety_tour_alien.luau is the same on the palette-colored home.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
})
veach.spawn("lab"):set(c.PlanetLab, { hour = 10 })

type View = { latitude: number, longitude: number, altitude: number, heading: number, pitch: number }
local views: { View } = {
	{ latitude = -0.9, longitude = -121.2, altitude = 1.7, heading = 220, pitch = -4 },
	{ latitude = -0.9, longitude = -121.2, altitude = 1.2, heading = 300, pitch = -18 },
	{ latitude = -0.8975, longitude = -121.1975, altitude = 1.7, heading = 40, pitch = -12 },
	{ latitude = -0.9, longitude = -121.2, altitude = 50, heading = 40, pitch = -25 },
	{ latitude = -0.9, longitude = -121.2, altitude = 50, heading = 220, pitch = -25 },
	{ latitude = -0.9, longitude = -121.2, altitude = 1.7, heading = 130, pitch = -6 },
}
veach.spawn("camera"):set(c.PlanetCamera, views[1])

local frame = 0
veach.system("VarietyTour", "Simulation", veach.query(c.PlanetCamera), function(e, _cam)
	frame += 1
	local v = views[math.floor(frame / 200) + 1]
	if frame % 200 == 0 and v ~= nil then
		e:set(c.PlanetCamera, v)
	end
end)
