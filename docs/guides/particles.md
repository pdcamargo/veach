# Particles

Make an entity emit particles by adding components to it, from C++, Luau or MCP: the same API for people and agents
([spec](../specs/particles/spec.md), [ADR 0119](../adr/0119-particles.md)). Every app has them: the engine imports
`ParticleModule` with the renderer.

## The components

| Component | What it is |
|---|---|
| `ParticleEmitter` | Required. Where and how many: `rate` per second, `capacity` (the most alive), `shape` (`point`, `sphere`, `box`, `disc`) and its `extent`, `axes` (`entity`, `frame`, `up`), birth `velocity` with `spread` (cone, radians) and `speed_jitter`, `inherit_velocity` (of the emitter's own), `lifetime` and `lifetime_jitter`, `wrap` (a box that follows the emitter and keeps its particles), `seed`, and `simulation` (`gpu`, or `cpu` for gameplay). `enabled = false` stops spawning. |
| `ParticleForces` | `gravity` (x the gravity at the emitter), `acceleration` (m/s², the frame's axes), `drag` (1/s toward the air's velocity), `wind` (x the wind), `turbulence` and `turbulence_scale` (swirls). Default: gravity only. |
| `ParticleCollision` | Against the depth buffer (GPU) or the physics scene (CPU): `mode` (`none`, `bounce`, `stick`, `die`), `restitution`, `friction`, `thickness`. |
| `ParticleLook` | `blend` (`alpha`, sorted; `additive`), `facing` (`camera`; `velocity`: streaks `stretch` seconds of motion long, relative to the camera by `camera_motion`: 1 counts all of the camera's motion (speed lines, sparks), 0 none (rain and snow, which the weather sets: their streaks stay along their fall however the camera swings)), three keys of `size_*`, `color_*` and `alpha_*` at birth, `mid` and death, `emissive` (nits), `lit` (0 emission only, 1 sun, sky and air), `shadows`, `softness` (m), `hardness` (soft puff to hard spark), `sort`. |
| `ParticleBurst` | A one-shot: `count` particles on the next step, then it is removed. |
| `ParticleStats` | Written by the module: `alive` (GPU counts a few frames late) and `spawned`. |

Shapes: `point`, `sphere`, `box`, `disc`, and `surface`: on the surfaces the camera sees inside the box (`extent`
half extents), facing up by at least half; each try is a point of the box carried along the camera's ray onto the
depth buffer, and only those that land in the box become particles (a few percent around a chase camera: give it a
rate of tries). GPU only; a CPU emitter spawns in the box.

`axes` decides what "local" means: `entity` follows the entity's rotation (an exhaust follows its nozzle), `frame`
uses its reference frame's axes (a box that does not turn with the camera), `up` puts +Y along `veach::up` at the
emitter with X and Z level (rain falls down anywhere on a planet).

## Luau

```lua
local dust = veach.spawn("dust")
dust:set(c.Transform, { translation = veach.position(-6, 9.5, 10), rotation = veach.quat.identity(), scale = vector.one })
dust:set(c.ParticleEmitter, { rate = 250, capacity = 3000, shape = "disc", axes = "up",
	extent = vector.create(1.5, 1.5, 1.5), velocity = vector.create(0, 2.5, 0), spread = 0.9, lifetime = 4 })
dust:set(c.ParticleForces, { gravity = 0.15, drag = 0.6, wind = 1, turbulence = 1.5, turbulence_scale = 3 })
dust:set(c.ParticleLook, { size_start = 0.5, size_mid = 1.4, size_end = 2.4, alpha_mid = 0.45, mid = 0.15, softness = 1 })
-- A dig: a burst of debris.
debris:set(c.ParticleBurst, { count = 260 })
-- Rain around the camera: a wrap box that follows it.
local rain = veach.spawn({ name = "rain", parent = camera } :: veach.SpawnOptions)
```

The lab's demos are complete examples: `apps/lab/scripts/particles_{puffs,sparks,rain,snow,spray}.luau`.

## MCP and `veach.call`

`set_component` and `spawn_entity` take the components like any other. `particles {}` lists every emitter with its
simulation, capacity and counts; `particles { entity = "dust" }` adds, for a CPU emitter, its particles' positions
(m, in its frame), velocities and ages. Scripts call the same function: `veach.call("particles", { entity = "dust" })`.

## C++

```cpp
world.entity("exhaust").child_of(craft)
    .set(veach::Transform{.translation = {0.0, -1.0, 0.0}})
    .set(veach::ParticleEmitter{.rate = 1200.0f, .shape = veach::ParticleShape::disc, .extent = math::vec3(0.6f),
                                .velocity = {0.0f, -45.0f, 0.0f}, .spread = 0.12f, .inherit_velocity = 1.0f,
                                .lifetime = 0.45f})
    .set(veach::ParticleLook{.blend = veach::ParticleBlend::additive, .emissive = 30000.0f, .lit = 0.0f});
```

`apps/slice/src/slice.cpp` (`effects`, `make_effects`) composes exhaust, speed streaks, weather, touchdown dust and dig
debris this way.

## Particles and the clouds

Particles draw after the sky's clouds are composited into the scene and before temporal AA (ADR 0132): an exhaust over
a deck below is drawn over it, and a particle farther than the clouds at its pixel fades by their opacity. A feature
of your own that blends without writing depth gets the same by returning a `transparent_order()` of
`render::transparent_order_after_sky` (50) or more and reading `TransparentStage::clouds`.

## Forces: gravity and wind

Gravity is the physics gravity hook at the emitter (`PhysicsWorld::gravity`), else 9.81 m/s² down `veach::up`. The
wind comes from a `veach::WindSampler` on the `ParticleSystem` service; the toolbox sets one from the canonical
weather (ADR 0112), and a game or test may set its own (`SteadyParticleWind`). Both are evaluated once per emitter per
frame at the emitter. Drag pulls a particle toward the wind: a terminal speed of g / drag (rain 1.4/s: 7 m/s; snow
8/s: 1.2 m/s); `gravity = 0` with a high drag makes particles hang in the air (speed streaks).

## Weather (the toolbox)

Put `veach::space::WeatherParticles` on an entity with a `ParticleEmitter`, usually a child of the camera: each step
the weather at the entity picks rain, snow, dust or ash, the rate from the precipitation (mm/h) or the airborne share,
and the look and forces of what falls. Give the emitter a capacity for rate x lifetime and a `die` collision.
`override_mm_h` and `override_kind` replace the weather (demos, tests); the slice reads `VEACH_SLICE_WEATHER=rain:6`.

Put `veach::space::WeatherSplashes` on another emitter (a child of the camera too) for the rain's splashes: it makes
the emitter a `surface` one `radius` m around (18 by default; 1.5 times as tall), droplets that leap from where drops
land on the ground, rocks and the craft, `rate` tries per second per mm/h of rain; none in snow or dry weather.
`override_mm_h` replaces the rain. The sea's rings and the puddles' are drawn by the shading
([weather on the ground](weather.md#on-the-ground)).

## GPU or CPU

GPU emitters are visual (ADR 0043): nothing reads them into the simulation, and they collide with the opaque scene as
this frame drew it (off-screen geometry and water are not collided with). A CPU emitter (`simulation = "cpu"`) runs in
the fixed step after the poses (replay tier: the same run gives the same particles), collides with the physics scene by
ray casts (bounce normal: `up`), and its particles are readable (`ParticleSystem::cpu_particles`, `particles`). Keep CPU
emitters small: every particle is a ray cast a step when it collides.

## Cost

Every emitter runs a few passes a frame; an idle one (disabled, its particles dead) runs none. Lit, sorted particles
cost more than additive streaks. Measure with `scripts/particles_bench_{10k,100k,1m}.luau` (VEACH_GPU_TIMINGS through
`tools/scripts/bench.sh`); the M5 Max's numbers are in [the findings](../research/spikes/particles/README.md).
