--!strict
-- Plant lab view: the world-variety specimens (specimens/variety.json): flowers, shrubs, forest-floor clutter,
-- mushrooms, tinted rocks and alien blooms; focus picks one (items in file order, variants included).
-- Run: veach-plant-lab --rhi metal --headless --frames 24 --script scripts/shots/variety.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.PlantLab, { file = "specimens/variety.json", live = false, hour = 15.5, focus = 0, lod = 0, grass = false })
veach.spawn("camera"):set(c.PlantLabCamera, { yaw = 20, pitch = -30, distance = 16 })

veach.system("PlantLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1600, height = 900, mode = w.mode, vsync = w.vsync })
end)
