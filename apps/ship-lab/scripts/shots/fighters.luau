--!strict
-- Ship lab view: the six fighters of the sheet (specimens/fighters.json) from the front quarter.
-- Run: veach-ship-lab --rhi metal --headless --frames 30 --script scripts/shots/fighters.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.ShipLab, { file = "specimens/fighters.json", live = false, hour = 15.0, focus = 0, lod = 0, slot = 0, param = 0 })
veach.spawn("camera"):set(c.ShipLabCamera, { yaw = 205, pitch = -22, distance = 0 })

veach.system("ShipLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 2400, height = 1350, mode = w.mode, vsync = w.vsync })
end)
