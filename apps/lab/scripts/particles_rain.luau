--!strict
-- Rain around the camera (docs/specs/particles/spec.md, docs/guides/particles.md): a wrap box that follows the camera, so it rains
-- everywhere the camera goes; streaks along the drops' motion, killed where they meet the ground.
-- The particle components on plain entities over the terrain materials demo's hills, in afternoon sun.
-- Run: veach-lab --rhi metal --headless --frames 120 --script scripts/particles_rain.luau --screenshot out.png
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


local rain = veach.spawn({ name = "rain", parent = camera } :: veach.SpawnOptions)
-- Ahead of the camera, where it looks: the drops behind it would never be seen.
rain:set(c.Transform, { translation = veach.position(0, 0, -10), rotation = veach.quat.identity(), scale = vector.one })
rain:set(c.ParticleEmitter, {
	capacity = 50000,
	rate = 18000,
	shape = "box",
	axes = "up",
	extent = vector.create(14, 9, 14),
	velocity = vector.create(0, -7, 0),
	speed_jitter = 0.15,
	lifetime = 2.6,
	wrap = true,
	seed = 6,
})
rain:set(c.ParticleForces, { gravity = 1, drag = 1.4, wind = 1, turbulence = 0, turbulence_scale = 1, acceleration = vector.create(2.0, 0, 0) })
rain:set(c.ParticleCollision, { mode = "die", restitution = 0, friction = 0, thickness = 0.5 })
rain:set(c.ParticleLook, {
	facing = "velocity",
	size_start = 0.01,
	size_mid = 0.01,
	size_end = 0.01,
	color_start = vector.create(0.7, 0.75, 0.8),
	color_mid = vector.create(0.7, 0.75, 0.8),
	color_end = vector.create(0.7, 0.75, 0.8),
	alpha_start = 0.5,
	alpha_mid = 0.5,
	alpha_end = 0.5,
	softness = 0,
	stretch = 0.03,
	sort = false,
})

veach.system("ParticlesRainSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 960, height = 540, mode = w.mode, vsync = w.vsync })
end)
