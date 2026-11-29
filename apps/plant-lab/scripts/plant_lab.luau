--!strict
-- The plant lab (docs/guides/procedural-nature.md): the rows of specimens.json under an afternoon sun, seen from an
-- overview. Edit specimens.json and the rows rebuild; set PlantLab, PlantLabCamera or any specimen's ProceduralModel
-- from MCP (set_component) or here.
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.PlantLab, { file = "specimens.json", live = true, hour = 15.5, focus = 0, lod = 0, grass = true })
veach.spawn("camera"):set(c.PlantLabCamera, { yaw = 15, pitch = -14, distance = 0 })

veach.system("PlantLabSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1600, height = 900, mode = w.mode, vsync = w.vsync })
end)
