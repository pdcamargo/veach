--!strict
-- Digging debris and sparks (docs/specs/particles/spec.md, docs/guides/particles.md): a burst every second at a dig site: earth
-- clods that bounce off the depth buffer, a dust puff, and additive sparks streaked along their motion.
-- The particle components on plain entities over the terrain materials demo's hills, in afternoon sun.
-- Run: veach-lab --rhi metal --headless --frames 95 --script scripts/particles_sparks.luau --screenshot out.png
local veach = require("@veach")
local c = veach.components

local camera = veach.spawn("camera")
camera:set(c.Transform, {
	translation = veach.position(-1, 10.5, 17),
	rotation = veach.quat.look_rotation(vector.create(0.05, -0.35, -1)),
	scale = vector.one,
})
camera:set(c.Camera, { fov_y = math.rad(60), near_plane = 0.1, active = true, ev100 = 14 })
veach.spawn("sky"):set(c.Sky, { time_of_day = 15, latitude = 45, day_of_year = 172 })
veach.spawn("terrain"):set(c.TerrainMaterialsDemo, { palette = false, dig = true, dig_x = 2, dig_z = 10 })

local function place(e: veach.Entity, x: number, y: number, z: number)
	e:set(c.Transform, { translation = veach.position(x, y, z), rotation = veach.quat.identity(), scale = vector.one })
end

local function burst(name: string, seed: number): veach.Entity
	local e = veach.spawn(name)
	place(e, 0, 7.2, 8)
	return e
end
local debris = burst("debris", 3)
debris:set(c.ParticleEmitter, {
	enabled = false,
	capacity = 2000,
	shape = "sphere",
	axes = "up",
	extent = vector.create(0.6, 0.6, 0.6),
	velocity = vector.create(0, 5, 0),
	spread = 0.7,
	speed_jitter = 0.5,
	lifetime = 3,
	lifetime_jitter = 0.3,
	seed = 3,
})
debris:set(c.ParticleCollision, { mode = "bounce", restitution = 0.25, friction = 0.5, thickness = 0.4 })
debris:set(c.ParticleLook, {
	size_start = 0.09,
	size_mid = 0.09,
	size_end = 0.09,
	size_jitter = 0.6,
	color_start = vector.create(0.32, 0.24, 0.17),
	color_mid = vector.create(0.32, 0.24, 0.17),
	color_end = vector.create(0.32, 0.24, 0.17),
	alpha_start = 1,
	alpha_mid = 1,
	alpha_end = 0,
	mid = 0.85,
	softness = 0.05,
	hardness = 0.8,
})
local dust = burst("dust", 4)
dust:set(c.ParticleEmitter, {
	enabled = false,
	capacity = 1000,
	shape = "sphere",
	axes = "up",
	extent = vector.create(1, 1, 1),
	velocity = vector.create(0, 1.5, 0),
	spread = 0.8,
	speed_jitter = 0.5,
	lifetime = 3,
	lifetime_jitter = 0.3,
	seed = 4,
})
dust:set(c.ParticleForces, { gravity = 0.1, drag = 1, wind = 1, turbulence = 0.5, turbulence_scale = 3, acceleration = vector.zero })
dust:set(c.ParticleLook, {
	size_start = 0.3,
	size_mid = 0.8,
	size_end = 1.4,
	size_jitter = 0.4,
	color_start = vector.create(0.55, 0.47, 0.38),
	color_mid = vector.create(0.55, 0.47, 0.38),
	color_end = vector.create(0.5, 0.45, 0.4),
	alpha_start = 0,
	alpha_mid = 0.35,
	alpha_end = 0,
	mid = 0.15,
	softness = 1,
})
local sparks = burst("sparks", 5)
sparks:set(c.ParticleEmitter, {
	enabled = false,
	capacity = 1000,
	shape = "sphere",
	axes = "up",
	extent = vector.create(0.3, 0.3, 0.3),
	velocity = vector.create(0, 7, 0),
	spread = 0.9,
	speed_jitter = 0.5,
	lifetime = 1.2,
	lifetime_jitter = 0.4,
	seed = 5,
})
sparks:set(c.ParticleCollision, { mode = "bounce", restitution = 0.4, friction = 0.3, thickness = 0.4 })
sparks:set(c.ParticleLook, {
	blend = "additive",
	facing = "velocity",
	size_start = 0.03,
	size_mid = 0.025,
	size_end = 0.02,
	color_start = vector.create(1, 0.75, 0.4),
	color_mid = vector.create(1, 0.5, 0.2),
	color_end = vector.create(0.8, 0.25, 0.08),
	alpha_start = 1,
	alpha_mid = 1,
	alpha_end = 0,
	mid = 0.5,
	emissive = 40000,
	lit = 0,
	shadows = false,
	softness = 0,
	stretch = 0.03,
	hardness = 0.9,
	sort = false,
})
-- A dig every 60 frames: each emitter fires a one-shot burst.
veach.system("ParticlesSparksDig", "Simulation", veach.query(c.Camera), function(_, _)
	if veach.time.frame() % 60 == 1 then
		debris:set(c.ParticleBurst, { count = 260 })
		dust:set(c.ParticleBurst, { count = 160 })
		sparks:set(c.ParticleBurst, { count = 90 })
	end
end)

veach.system("ParticlesSparksSize", "Startup", veach.query(c.Window), function(e, w)
	e:set(c.Window, { title = w.title, width = 960, height = 540, mode = w.mode, vsync = w.vsync })
end)
