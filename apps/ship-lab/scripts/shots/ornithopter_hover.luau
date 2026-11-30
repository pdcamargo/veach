--!strict
-- Ship lab view: the sleek ornithopter (ornithopter.json, focus 2) hovering with its blades beating
-- (the fore and aft pairs in counter phase), from the front quarter.
-- Run: veach-ship-lab --rhi metal --headless --frames 40 --script scripts/shots/ornithopter_hover.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.ShipLab, { file = "ornithopter.json", live = false, hour = 15.0, focus = 2, lod = 0, slot = 0, param = 0 })
veach.spawn("camera"):set(c.ShipLabCamera, { yaw = 215, pitch = -14, distance = 0 })

veach.system("ShipLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1600, height = 900, mode = w.mode, vsync = w.vsync })
end)
