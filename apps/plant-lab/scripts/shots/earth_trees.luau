--!strict
-- Plant lab view: the Earth-like trees (focus: the spruce). Specimens: specimens/earth.json (focus counts items in file order, variants included; 0 frames them all).
-- Run: veach-plant-lab --rhi metal --headless --frames 24 --script scripts/shots/earth_trees.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.PlantLab, { file = "specimens/earth.json", live = false, hour = 15.5, focus = 3, lod = 0, grass = true })
veach.spawn("camera"):set(c.PlantLabCamera, { yaw = 8, pitch = -3, distance = 34 })

veach.system("PlantLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1600, height = 900, mode = w.mode, vsync = w.vsync })
end)
