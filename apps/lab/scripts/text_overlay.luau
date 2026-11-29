--!strict
-- The screen-space text overlay (docs/specs/text-overlay/spec.md, VCH-192) over a real scene: clouds_realtime's
-- late-afternoon sky, with a HUD's worth of ScreenText blocks at four anchors. Any entity with a ScreenText draws; the
-- text sits over the finished, tone-mapped frame, on a dark panel (background) with a drop shadow under every glyph.
-- Run: veach-lab --rhi metal --headless --frames 30 --script scripts/text_overlay.luau --screenshot out.png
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

-- Only the fields that differ from ScreenText's defaults need setting.
veach.spawn("flight"):set(c.ScreenText, { text = "SPD  312 m/s\nALT  1.24 km\nHDG  274°" })
veach.spawn("weather"):set(c.ScreenText, {
	text = "-12 °C\nWIND 8 m/s",
	anchor = "top_right",
	color = vector.create(0.55, 0.85, 1.0),
})
veach.spawn("hint"):set(c.ScreenText, {
	text = "[F] land    [Tab] map",
	anchor = "bottom",
	offset = { x = 0, y = 24 },
	background = 0,
})
veach.spawn("alert"):set(c.ScreenText, {
	text = "STALL",
	anchor = "center",
	offset = { x = 0, y = -80 },
	scale = 4,
	color = vector.create(1.0, 0.35, 0.25),
	opacity = 0.9,
})

veach.system("TextOverlaySize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 1920, height = 1080, mode = w.mode, vsync = w.vsync })
end)
