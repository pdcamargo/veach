--!strict
-- The first slice at s = 0.1, the playtest's start (docs/guides/playing-the-slice.md).
-- Landed on the flattest daylit land at 20 to 40 degrees north,
-- engine off: take off, fly to orbit and back. slice_orbit.luau starts in orbit instead; the other
-- slice_*.luau scripts are bookmarks. The scale is the only difference from slice_s0.01.luau and
-- slice_s1.luau (ADR 0049); the universe's settings are genesis: set once, before the first step.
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
})
