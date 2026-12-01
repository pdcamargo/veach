--!strict
-- Plant lab tour: each world-variety specimen (specimens/variety.json) up close, 40 frames each. With
-- VEACH_SCREENSHOT_FRAMES=39,79,... it writes one image a specimen.
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.PlantLab, { file = "specimens/variety.json", live = false, hour = 15.5, focus = 1, lod = 0, grass = false })
veach.spawn("camera"):set(c.PlantLabCamera, { yaw = 30, pitch = -20, distance = 3 })

veach.system("PlantLabShotSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1280, height = 720, mode = w.mode, vsync = w.vsync })
end)

local frame = 0
veach.system("VarietyTour", "Simulation", veach.query(c.PlantLab), function(e, lab)
	frame += 1
	if frame % 40 == 0 then
		e:set(c.PlantLab, {
			file = lab.file,
			live = lab.live,
			hour = lab.hour,
			focus = lab.focus + 1,
			lod = lab.lod,
			grass = lab.grass,
		})
	end
end)
