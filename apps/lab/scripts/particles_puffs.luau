--!strict
-- Dust and ash puffs (docs/specs/particles/spec.md, docs/guides/particles.md): a lit, soft dust plume and a dark ash plume
-- drifting in a steady wind, sorted back to front, soft against the ground, shadowed by the sun.
-- The particle components on plain entities over the terrain materials demo's hills, in afternoon sun.
-- Run: veach-lab --rhi metal --headless --frames 150 --script scripts/particles_puffs.luau --screenshot out.png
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

local dust = veach.spawn("dust")
place(dust, -6, 9.5, 10)
dust:set(c.ParticleEmitter, {
	rate = 250,
	capacity = 3000,
	shape = "disc",
	axes = "up",
	extent = vector.create(1.5, 1.5, 1.5),
	velocity = vector.create(0, 2.5, 0),
	spread = 0.9,
	speed_jitter = 0.5,
	lifetime = 4,
	lifetime_jitter = 0.3,
	seed = 1,
})
dust:set(c.ParticleForces, { gravity = 0.15, drag = 0.6, wind = 1, turbulence = 1.5, turbulence_scale = 3, acceleration = vector.create(1.2, 0, 0) })
dust:set(c.ParticleLook, {
	blend = "alpha",
	size_start = 0.5,
	size_mid = 1.4,
	size_end = 2.4,
	size_jitter = 0.4,
	color_start = vector.create(0.62, 0.5, 0.37),
	color_mid = vector.create(0.6, 0.5, 0.38),
	color_end = vector.create(0.55, 0.5, 0.45),
	alpha_start = 0,
	alpha_mid = 0.45,
	alpha_end = 0,
	mid = 0.15,
	softness = 1,
})

local ash = veach.spawn("ash")
place(ash, 3, 9.5, 6)
ash:set(c.ParticleEmitter, {
	rate = 200,
	capacity = 3000,
	shape = "sphere",
	axes = "up",
	extent = vector.create(0.6, 0.6, 0.6),
	velocity = vector.create(0, 4, 0),
	spread = 0.35,
	speed_jitter = 0.3,
	lifetime = 5,
	lifetime_jitter = 0.2,
	seed = 2,
})
ash:set(c.ParticleForces, { gravity = -0.05, drag = 0.4, wind = 1, turbulence = 1.2, turbulence_scale = 4, acceleration = vector.create(1.0, 0, 0) })
ash:set(c.ParticleLook, {
	blend = "alpha",
	size_start = 0.6,
	size_mid = 1.8,
	size_end = 3.2,
	size_jitter = 0.4,
	color_start = vector.create(0.09, 0.085, 0.08),
	color_mid = vector.create(0.12, 0.115, 0.11),
	color_end = vector.create(0.2, 0.2, 0.2),
	alpha_start = 0,
	alpha_mid = 0.7,
	alpha_end = 0,
	mid = 0.1,
	softness = 1,
})

veach.system("ParticlesPuffsSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 960, height = 540, mode = w.mode, vsync = w.vsync })
end)
