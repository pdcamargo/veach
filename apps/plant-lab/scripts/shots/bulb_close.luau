--!strict
-- Plant lab view: the alien bulbs up close: swollen stems, glowing pods. Specimens: specimens/alien.json (focus counts items in file order, variants included; 0 frames them all).
-- Run: veach-plant-lab --rhi metal --headless --frames 24 --script scripts/shots/bulb_close.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.PlantLab, { file = "specimens/alien.json", live = false, hour = 17.0, focus = 2, lod = 0, grass = true })
veach.spawn("camera"):set(c.PlantLabCamera, { yaw = -25, pitch = 0, distance = 5 })

veach.system("PlantLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1600, height = 900, mode = w.mode, vsync = w.vsync })
end)
