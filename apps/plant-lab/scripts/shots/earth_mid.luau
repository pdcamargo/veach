--!strict
-- Plant lab view: the Earth-like set at mid distance. Specimens: specimens/earth.json (focus counts items in file order, variants included; 0 frames them all).
-- Run: veach-plant-lab --rhi metal --headless --frames 24 --script scripts/shots/earth_mid.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.PlantLab, { file = "specimens/earth.json", live = false, hour = 15.5, focus = 0, lod = 0, grass = true })
veach.spawn("camera"):set(c.PlantLabCamera, { yaw = 12, pitch = -9, distance = 0 })

veach.system("PlantLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1600, height = 900, mode = w.mode, vsync = w.vsync })
end)
