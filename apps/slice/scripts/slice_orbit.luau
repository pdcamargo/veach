--!strict
-- The first slice at s = 0.1, in orbit (docs/guides/playing-the-slice.md).
-- The craft coasts in a circular orbit one radius up
-- over the landing site, as the tests start (slice_s0.01.luau, slice_s1.luau).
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
})
