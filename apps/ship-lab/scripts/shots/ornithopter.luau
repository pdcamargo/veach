--!strict
-- Ship lab view: the ornithopter set (ornithopter.json): dragonfly-winged ships hovering with their blades beating
-- (front) and landed with them folded (back), industrial left, sleek right; from the front quarter, a little above.
-- Run: veach-ship-lab --rhi metal --headless --frames 40 --script scripts/shots/ornithopter.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.ShipLab, { file = "ornithopter.json", live = false, hour = 15.0, focus = 0, lod = 0, slot = 0, param = 0 })
veach.spawn("camera"):set(c.ShipLabCamera, { yaw = 208, pitch = -24, distance = 0 })

veach.system("ShipLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1600, height = 900, mode = w.mode, vsync = w.vsync })
end)
