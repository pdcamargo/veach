--!strict
-- Particles at 100k (docs/specs/particles/spec.md, particles.AC9): the GPU cost of 100000 particles per emitter at
-- 2560 x 1440, in two emitters the timing log tells apart by their pass names ("particles <entity id hex>: ..."):
--   "lit"       alpha, lit by the sun and the sky with the sun's shadow, sorted back to front, colliding with the depth
--               buffer (the heaviest look: dust, smoke, snow)
--   "additive"  additive, unlit, streaks, no sort, no collision (sparks, exhaust, rain streaks)
-- Each spawns its count every 4 s and lives 4 s in a 40 x 16 x 40 m wrap box in front of the camera.
-- Run: VEACH_GPU_TIMINGS=120,300 tools/scripts/bench.sh build/release/apps/lab/veach-lab --rhi metal --headless \
--        --frames 430 --script scripts/particles_bench_100k.luau   (from apps/lab; docs/guides/particles.md)
local veach = require("@veach")
local c = veach.components

local count = 100000

local camera = veach.spawn("camera")
camera:set(c.Transform, {
	translation = veach.position(-3, 11, 21),
	rotation = veach.quat.look_rotation(vector.create(0, -0.15, -1)),
	scale = vector.one,
})
camera:set(c.Camera, { fov_y = math.rad(60), near_plane = 0.1, active = true, ev100 = 14 })
veach.spawn("sky"):set(c.Sky, { time_of_day = 15, latitude = 45, day_of_year = 172 })
veach.spawn("terrain"):set(c.TerrainMaterialsDemo, { palette = false, dig = false, dig_x = 0, dig_z = 0 })

local function emitter(name: string, x: number, seed: number)
	local e = veach.spawn(name)
	e:set(c.Transform, { translation = veach.position(x, 12, -8), rotation = veach.quat.identity(), scale = vector.one })
	e:set(c.ParticleEmitter, {
		enabled = true,
		simulation = "gpu",
		capacity = count,
		rate = count / 4,
		shape = "box",
		axes = "frame",
		extent = vector.create(20, 8, 20),
		velocity = vector.create(0, -0.5, 0),
		spread = 3.14,
		speed_jitter = 0.5,
		inherit_velocity = 0,
		lifetime = 4,
		lifetime_jitter = 0,
		wrap = true,
		seed = seed,
	})
	e:set(c.ParticleForces, {
		gravity = 0.05,
		acceleration = vector.zero,
		drag = 1,
		wind = 1,
		turbulence = 1,
		turbulence_scale = 4,
	})
	return e
end

local lit = emitter("lit", -10, 1)
lit:set(c.ParticleCollision, { mode = "bounce", restitution = 0.3, friction = 0.3, thickness = 0.5 })
lit:set(c.ParticleLook, {
	blend = "alpha",
	facing = "camera",
	size_start = 0.1,
	size_mid = 0.1,
	size_end = 0.1,
	size_jitter = 0.3,
	color_start = vector.create(0.8, 0.8, 0.8),
	color_mid = vector.create(0.8, 0.8, 0.8),
	color_end = vector.create(0.8, 0.8, 0.8),
	alpha_start = 0,
	alpha_mid = 0.7,
	alpha_end = 0,
	mid = 0.2,
	emissive = 0,
	lit = 1,
	shadows = true,
	softness = 0.3,
	stretch = 0,
	hardness = 0.3,
	sort = true,
})

local additive = emitter("additive", 10, 2)
additive:set(c.ParticleLook, {
	blend = "additive",
	facing = "velocity",
	size_start = 0.03,
	size_mid = 0.03,
	size_end = 0.03,
	size_jitter = 0.3,
	color_start = vector.create(1, 0.6, 0.3),
	color_mid = vector.create(1, 0.6, 0.3),
	color_end = vector.create(1, 0.6, 0.3),
	alpha_start = 1,
	alpha_mid = 1,
	alpha_end = 0,
	mid = 0.5,
	emissive = 20000,
	lit = 0,
	shadows = false,
	softness = 0,
	stretch = 0.05,
	hardness = 0.8,
	sort = false,
})

veach.system("ParticlesBenchSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 2560, height = 1440, mode = w.mode, vsync = w.vsync })
end)
