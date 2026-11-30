--!strict
-- The ship lab (docs/guides/ships.md): the rows of ships.json under an afternoon sun, seen from an overview. Edit
-- ships.json and the rows rebuild; set ShipLab, ShipLabCamera or any ship's Ship or ShipGenerate from MCP
-- (set_component) or here.
local veach = require("@veach")
local c = veach.components

veach.spawn("lab"):set(c.ShipLab, { file = "ships.json", live = true, hour = 15.0, focus = 0, lod = 0, slot = 0, param = 0 })
veach.spawn("camera"):set(c.ShipLabCamera, { yaw = 200, pitch = -24, distance = 0 })

veach.system("ShipLabSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1600, height = 900, mode = w.mode, vsync = w.vsync })
end)
