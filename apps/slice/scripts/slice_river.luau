--!strict
-- Bookmark: a river (docs/guides/playing-the-slice.md).
-- Landed on the bank of the widest river of home's river country (ADR 0151),
-- facing the water: the current's ripples, wet green banks, the river running
-- down its valley to the sea.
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
	site = "river",
	latitude = -40.296,
	longitude = 131.706,
	local_time = 12.5,
})
