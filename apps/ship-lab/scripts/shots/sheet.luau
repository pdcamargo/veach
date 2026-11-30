--!strict
-- Ship lab view: the 24-ship sheet (ships.json: shuttles, fighters, haulers, explorers from front to back; industrial
-- left, sleek right; seeds 1 to 3) from the front, a little above.
-- Run: veach-ship-lab --rhi metal --headless --frames 30 --script scripts/shots/sheet.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.ShipLab, { file = "ships.json", live = false, hour = 15.0, focus = 0, lod = 0, slot = 0, param = 0 })
veach.spawn("camera"):set(c.ShipLabCamera, { yaw = 188, pitch = -60, distance = 140 })

veach.system("ShipLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 2400, height = 1350, mode = w.mode, vsync = w.vsync })
end)
