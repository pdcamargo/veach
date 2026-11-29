--!strict
-- Plant lab view: the alien spiral up close: ring leaves, twisted stems. Specimens: specimens/alien.json (focus counts items in file order, variants included; 0 frames them all).
-- Run: veach-plant-lab --rhi metal --headless --frames 24 --script scripts/shots/alien_close.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.PlantLab, { file = "specimens/alien.json", live = false, hour = 17.0, focus = 1, lod = 0, grass = true })
veach.spawn("camera"):set(c.PlantLabCamera, { yaw = 20, pitch = -5, distance = 7 })

veach.system("PlantLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1600, height = 900, mode = w.mode, vsync = w.vsync })
end)
