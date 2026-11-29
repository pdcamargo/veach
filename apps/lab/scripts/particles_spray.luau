--!strict
-- Water spray (docs/specs/particles/spec.md, docs/guides/particles.md): droplets thrown up and falling back (killed by the
-- depth buffer), and a fine mist the wind carries: the effect a breaking wave or a hull will emit when the ocean
-- drives it (VCH-155; this demo stands in with a fixed emitter).
-- The particle components on plain entities over the terrain materials demo's hills, in afternoon sun.
-- Run: veach-lab --rhi metal --headless --frames 150 --script scripts/particles_spray.luau --screenshot out.png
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

local function place(e: veach.Entity, x: number, y: number, z: number)
	e:set(c.Transform, { translation = veach.position(x, y, z), rotation = veach.quat.identity(), scale = vector.one })
end

local drops = veach.spawn("spray")
place(drops, -2, 9.8, 12)
drops:set(c.ParticleEmitter, {
	capacity = 6000,
	rate = 1500,
	shape = "disc",
	axes = "up",
	extent = vector.create(1.2, 1.2, 1.2),
	velocity = vector.create(0, 7, 0),
	spread = 0.45,
	speed_jitter = 0.4,
	lifetime = 2,
	lifetime_jitter = 0.3,
	seed = 8,
})
drops:set(c.ParticleForces, { gravity = 1, drag = 0.3, wind = 1, turbulence = 0, turbulence_scale = 1, acceleration = vector.create(1.5, 0, 0) })
drops:set(c.ParticleCollision, { mode = "die", restitution = 0, friction = 0, thickness = 0.5 })
drops:set(c.ParticleLook, {
	facing = "velocity",
	size_start = 0.05,
	size_mid = 0.05,
	size_end = 0.05,
	size_jitter = 0.5,
	color_start = vector.create(0.85, 0.9, 0.95),
	color_mid = vector.create(0.85, 0.9, 0.95),
	color_end = vector.create(0.85, 0.9, 0.95),
	alpha_start = 0.9,
	alpha_mid = 0.8,
	alpha_end = 0.5,
	softness = 0,
	stretch = 0.01,
	hardness = 0.5,
	sort = false,
})
local mist = veach.spawn("mist")
place(mist, -2, 10.5, 12)
mist:set(c.ParticleEmitter, {
	capacity = 3000,
	rate = 300,
	shape = "sphere",
	axes = "up",
	extent = vector.create(1.5, 1.5, 1.5),
	velocity = vector.create(0, 2.5, 0),
	spread = 0.8,
	speed_jitter = 0.4,
	lifetime = 3,
	lifetime_jitter = 0.3,
	seed = 9,
})
mist:set(c.ParticleForces, { gravity = 0.05, drag = 1, wind = 1, turbulence = 1, turbulence_scale = 3, acceleration = vector.create(1.5, 0, 0) })
mist:set(c.ParticleLook, {
	size_start = 0.6,
	size_mid = 1.6,
	size_end = 2.6,
	size_jitter = 0.4,
	color_start = vector.create(0.9, 0.92, 0.95),
	color_mid = vector.create(0.9, 0.92, 0.95),
	color_end = vector.create(0.9, 0.92, 0.95),
	alpha_start = 0,
	alpha_mid = 0.12,
	alpha_end = 0,
	mid = 0.2,
	softness = 1,
})

veach.system("ParticlesSpraySize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 960, height = 540, mode = w.mode, vsync = w.vsync })
end)
