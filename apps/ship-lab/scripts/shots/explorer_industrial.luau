--!strict
-- Ship lab view: a industrial explorer up close (ships.json, focus 19: seed 1), from the front quarter.
-- Run: veach-ship-lab --rhi metal --headless --frames 30 --script scripts/shots/explorer_industrial.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.ShipLab, { file = "ships.json", live = false, hour = 15.0, focus = 19, lod = 0, slot = 0, param = 0 })
veach.spawn("camera"):set(c.ShipLabCamera, { yaw = 218, pitch = -18, distance = 0 })

veach.system("ShipLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1600, height = 900, mode = w.mode, vsync = w.vsync })
end)
