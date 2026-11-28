--!strict
-- A switch, from a script (CTest: biomes.AC10): the slice planet at s = 0.01, its volcanoes turned off on the first
-- step. Agents do the same with set_component over MCP; people with F1-F9 in a window.
local veach = require("@veach")
local c = veach.components

veach.spawn("universe"):set(c.Universe, { seed = "42", system = "S:1000400100008000", scale = 0.01, start_tick = 0 })
veach.spawn("lab"):set(c.PlanetLab, { hour = 10 })
veach.spawn("camera"):set(c.PlanetCamera, { latitude = 20, longitude = 0, altitude = 3000, heading = 0, pitch = -20 })

veach.system("PlanetLabSwitch", "Input", veach.query(c.PlanetLab), function(e, lab)
	if lab.disabled_features == "" then
		e:set(c.PlanetLab, { hour = 10, disabled_features = "space:temperate/volcanoes" })
	end
end)
