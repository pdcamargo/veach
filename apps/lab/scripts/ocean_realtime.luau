--!strict
-- The visual ocean (docs/specs/visual-ocean/spec.md, visual_ocean.AC6): a sea on a round body (OceanBody, the engine's
-- component; radius 50 km, so the horizon is curved) over the terrain-materials hills, in the afternoon with the sun
-- ahead: the canonical waves, the short visual band, the sun's glint, the sky in the water, refraction and depth fade
-- around the islands, whitecaps in a fresh breeze. OceanLook makes the foam a little stronger. TAA off in the golden.
-- Golden image: tests/golden/ocean_realtime.png (480x270).
-- Run: veach-lab --rhi metal --headless --frames 6 --script scripts/ocean_realtime.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

local camera = veach.spawn("camera")
camera:set(c.Transform, {
	translation = veach.position(0, 16, 40),
	rotation = veach.quat.look_rotation(vector.create(0.1, -0.3, -1)),
	scale = vector.one,
})
camera:set(c.Camera, { fov_y = math.rad(60), near_plane = 0.1, active = true, ev100 = 14 })
veach.spawn("sky"):set(c.Sky, { time_of_day = 16.5, latitude = 30, day_of_year = 172 })
-- After the camera: the scene streams around the entity named "camera".
veach.spawn("terrain"):set(c.TerrainMaterialsDemo, { palette = false, dig = false, dig_x = 0, dig_z = 0 })
-- The sea: a body of 50 km whose surface is 7 m above the demo's datum.
local radius = 50000
local sea = veach.spawn("sea")
sea:set(c.Transform, {
	translation = veach.position(0, 7 - radius, 0),
	-- Tilted, so the camera is at 50 degrees of latitude, not at the pole where north (the wind's heading) is undefined.
	rotation = veach.quat.from_axis_angle(vector.create(1, 0, 0), math.rad(40)),
	scale = vector.one,
})
sea:set(c.OceanBody, { radius = radius, wind_speed = 11, wind_heading = 200, seed = 7, gravity = 9.81 })
veach.spawn("look"):set(c.OceanLook, {
	foam = 1.2,
	foam_decay = 4,
	surf = 1,
	swash = 1,
	clarity = 1,
	sediment = 1,
	tint = vector.one,
	shore = true,
})

veach.system("OceanSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 480, height = 270, mode = w.mode, vsync = w.vsync })
end)
