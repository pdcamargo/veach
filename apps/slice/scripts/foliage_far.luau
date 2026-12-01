--!strict
-- Far-tree measurements (docs/research/spikes/impostors/README.md): the default landing site without the HUD, the
-- view turning slowly over open hills with spruce out to the far tier (consecutive frames: --frames N with
-- VEACH_SCREENSHOT_FRAMES).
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
	hud = false,
	camera_turn = 1.5,
})
