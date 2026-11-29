--!strict
-- Snow around the camera (docs/specs/particles/spec.md, docs/guides/particles.md): a wrap box of slow flakes the drag holds near
-- their terminal speed while swirls push them about.
-- The particle components on plain entities over the terrain materials demo's hills, in afternoon sun.
-- Run: veach-lab --rhi metal --headless --frames 240 --script scripts/particles_snow.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

local camera = veach.spawn("camera")
camera:set(c.Transform, {
	translation = veach.position(-3, 11, 21),
	rotation = veach.quat.look_rotation(vector.create(0, -0.15, -1)),
	scale = vector.one,
})
camera:set(c.Camera, { fov_y = math.rad(60), near_plane = 0.1, active = true, ev100 = 14 })
veach.spawn("sky"):set(c.Sky, { time_of_day = 15, latitude = 45, day_of_year = 172 })
veach.spawn("terrain"):set(c.TerrainMaterialsDemo, { palette = false, dig = true, dig_x = 2, dig_z = 10 })


local snow = veach.spawn({ name = "snow", parent = camera } :: veach.SpawnOptions)
snow:set(c.Transform, { translation = veach.position(0, 0, -10), rotation = veach.quat.identity(), scale = vector.one })
snow:set(c.ParticleEmitter, {
	capacity = 100000,
	rate = 9000,
	shape = "box",
	axes = "up",
	extent = vector.create(14, 9, 14),
	velocity = vector.create(0, -1.2, 0),
	speed_jitter = 0.3,
	lifetime = 10,
	wrap = true,
	seed = 7,
})
snow:set(c.ParticleForces, { gravity = 1, drag = 8, wind = 1, turbulence = 1.5, turbulence_scale = 3, acceleration = vector.create(4, 0, 0) })
snow:set(c.ParticleCollision, { mode = "die", restitution = 0, friction = 0, thickness = 0.5 })
snow:set(c.ParticleLook, {
	size_start = 0.025,
	size_mid = 0.025,
	size_end = 0.025,
	size_jitter = 0.4,
	color_start = vector.create(0.9, 0.92, 0.95),
	color_mid = vector.create(0.9, 0.92, 0.95),
	color_end = vector.create(0.9, 0.92, 0.95),
	alpha_start = 0,
	alpha_mid = 0.85,
	alpha_end = 0.85,
	mid = 0.05,
	softness = 0,
	hardness = 0.4,
	sort = false,
})

veach.system("ParticlesSnowSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 960, height = 540, mode = w.mode, vsync = w.vsync })
end)
