--!strict
-- Bookmark: rain (docs/guides/playing-the-slice.md).
-- Landed where rain falls hardest on land now (in daylight if it falls
-- anywhere lit): dark decks, rain shafts, rain particles and the wind.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 0.1,
	start_tick = 0,
})
veach.spawn("slice"):set(c.Slice, {
	start = "ground",
	site = "rain",
})
