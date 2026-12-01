--!strict
-- Bookmark: the coast (docs/guides/playing-the-slice.md).
-- Landed 50 m inland of the shore nearest the default site, facing
-- the sea: one continuous shoreline (ADR 0151), the open sea to the
-- horizon, its waves, surf, swash, wet sand and glint, under a partly
-- cloudy afternoon sky with a sea breeze.
local veach = require("@veach")
local c = veach.components

local universe = veach.spawn("universe")
universe:set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
})
universe:set(c.WindStub, { speed = 7, heading = 250 })
veach.spawn("weather"):set(c.WeatherOverride, { condition = "partly_cloudy", fade = 0 })
veach.spawn("slice"):set(c.Slice, {
	start = "ground",
	site = "coast",
	camera_pitch = 8,
})
