--!strict
-- The first slice at s = 1, landed (docs/guides/playing-the-slice.md).
-- The real-size planet: the same site as slice.luau,
-- a hundred times the area and ten times the atmosphere's depth.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, {
	seed = "42",
	system = "S:1000400100008000",
	scale = 1,
	start_tick = 0,
})
veach.spawn("slice"):set(c.Slice, {
	start = "ground",
})
