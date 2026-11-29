--!strict
-- Plant lab view: a chipped rock up close (scan or procedural). Specimens: specimens/rocks.json (focus counts items in file order, variants included; 0 frames them all).
-- Run: veach-plant-lab --rhi metal --headless --frames 24 --script scripts/shots/rocks_close.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.PlantLab, { file = "specimens/rocks.json", live = false, hour = 15.5, focus = 3, lod = 0, grass = true })
veach.spawn("camera"):set(c.PlantLabCamera, { yaw = 25, pitch = -18, distance = 3.2 })

veach.system("PlantLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1600, height = 900, mode = w.mode, vsync = w.vsync })
end)
