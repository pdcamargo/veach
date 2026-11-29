--!strict
-- Volumetric clouds without a weather module (docs/specs/clouds/spec.md, clouds.AC7): the Sky's flat world under
-- scattered cumulus in the late afternoon, looking toward the sun: domed tops lit from behind with bright rims, darker
-- bases, a sea of smaller clouds toward the horizon, high cirrus, and the clouds' shadows on the ground. The Clouds
-- component sets the same weather everywhere; a module that knows the weather (the space toolbox) varies it by place.
-- Golden image: tests/golden/clouds_realtime.png (480x270).
-- Run: veach-lab --rhi metal --headless --frames 8 --script scripts/clouds_realtime.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

local ground = veach.spawn("ground")
ground:set(c.Transform, { translation = veach.position(0, 0, 0), rotation = veach.quat.identity(), scale = vector.one })
ground:set(c.RuntimeMeshDemo, { size = 40000, cells = 64, height = 0, rock_above = 0.9 })

local camera = veach.spawn("camera")
camera:set(c.Transform, {
	translation = veach.position(0, 400, 0),
	rotation = veach.quat.look_rotation(vector.create(-1, 0.12, 0.25)),
	scale = vector.one,
})
camera:set(c.Camera, { fov_y = math.rad(70), near_plane = 0.1, active = true, ev100 = 14 })
veach.spawn("sky"):set(c.Sky, { time_of_day = 17.5, latitude = 45, day_of_year = 172 })
veach.spawn("clouds"):set(c.Clouds, { coverage = 0.45, cirrus = 0.6, wind_speed = 8, wind_heading = 90 })

veach.system("CloudsSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 480, height = 270, mode = w.mode, vsync = w.vsync })
end)
