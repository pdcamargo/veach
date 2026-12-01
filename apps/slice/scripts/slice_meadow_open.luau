--!strict
-- Bookmark: the open meadow (docs/guides/playing-the-slice.md, docs/guides/grass.md). Landed a few hundred meters
-- from the meadow bookmark, out in the grassland at 10:00 local: grass in patches (bare openings, short and wild,
-- dry and lush, flowering), a forest edge around it.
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
	site = "place",
	latitude = -0.9035,
	longitude = -121.2,
})
