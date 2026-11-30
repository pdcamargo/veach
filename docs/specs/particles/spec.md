# Particles: components on the GPU, a CPU path for gameplay

**Status:** Implemented
**Area:** render, runtime, space, apps
**Owner:** dev lead

## Summary

A reusable particle system ([ADR 0113](../../adr/0113-features-are-reusable-components.md)): a game makes an entity
emit by adding `ParticleEmitter` (and, if it wants, `ParticleForces`, `ParticleCollision`, `ParticleLook`), from C++,
Luau or MCP alike. Particles are simulated on the GPU by default (visual tier) and drawn in the real-time renderer's
transparent stage, lit by the sun, the sky and the air; an emitter can opt into a CPU simulation in the fixed step
(replay tier) when gameplay needs to read its particles. The toolbox drives them from the canonical weather (wind,
rain, snow, dust, ash), and the slice composes exhaust, speed streaks, weather, touchdown dust and dig debris.

## Motivation

Owner direction (2026-11-28, VCH-174): rain, snow, dust and ash from the weather channels, spray on water, engine
exhaust, digging debris and sparks and speed effects at atmospheric entry all need particles, and a second game must
reuse them by adding a component (ADR 0113). The weather core (ADR 0112), the transparent stage (ADR 0110) and
indirect GPU work (ADR 0089) are in place.

## Requirements

- MUST be components, reflected and Scriptable, registered in every app (the engine imports `ParticleModule` with the
  renderer): `ParticleEmitter` (spawn shape, axes, rate, capacity, lifetime, velocity and its spread, inherited
  velocity, wrap box, seed, GPU or CPU), `ParticleForces` (gravity scale, acceleration, drag toward the wind, wind
  scale, swirls), `ParticleCollision` (none, bounce, stick, die against the depth buffer; against physics on the CPU),
  `ParticleLook` (alpha or additive, camera-facing or streaked along motion, relative to the camera's by
  `camera_motion` (rain and snow: their own), three-key size,
  color and alpha curves, emission, lit share, shadows, softness, hardness, sort), `ParticleBurst` (a one-shot count)
  and `ParticleStats` (alive and spawned, written by the module).
- MUST simulate GPU emitters on the GPU each rendered frame: spawn from a dead list, update and compact into the
  next alive list, with indirect dispatch and draw arguments written by the GPU (no count buffers, ADR 0089), and
  sort alpha emitters back to front.
- MUST draw in the transparent stage after forward surfaces that write depth (water), depth-tested, soft against the
  opaque depth, with pre-exposed radiance and motion so temporal AA reprojects them, lit per particle by the stage's
  lights (the sun through the air and the planet's shadow), the sun's shadow maps, the sky's ambient light and aerial
  perspective, with emission for sparks and exhaust.
- MUST keep particles in their emitter's reference frame as float offsets from an anchor that follows the emitter,
  reaching render space through one camera-relative matrix per emitter (ADR 0045, 0085).
- MUST evaluate gravity from the physics gravity hook (else 9.81 m/s² down `veach::up`) and the wind from a
  `WindSampler` the toolbox sets (the engine never names `space/`, ADR 0042), once per emitter per frame.
- MUST simulate a CPU emitter in the fixed step after the poses are propagated, identically on every run of the same
  binary and inputs, collide it with the physics scene, and draw it with the same pipeline.
- MUST never draw a particle thinner than 1.5 pixels: a thinner one keeps its light as coverage (stable under TAA and
  bloom).
- SHOULD cost under 1 ms of GPU at 1440p on the M5 Max for 100k lit, sorted particles in view (measured 0.80 ms,
  [findings](../../research/spikes/particles/README.md#cost)).
- The toolbox MUST offer `WeatherParticles`: a wrap box driven by the weather's precipitation and airborne channels at
  the entity.

## API sketch

```cpp
world.entity("exhaust").child_of(craft)
    .set(veach::Transform{.translation = {0.0, -1.0, 0.0}})
    .set(veach::ParticleEmitter{.rate = 1200.0f, .shape = veach::ParticleShape::disc, .extent = math::vec3(0.6f),
                                .velocity = {0.0f, -45.0f, 0.0f}, .spread = 0.12f, .inherit_velocity = 1.0f,
                                .lifetime = 0.45f})
    .set(veach::ParticleForces{.gravity = 0.0f, .drag = 2.0f})
    .set(veach::ParticleLook{.blend = veach::ParticleBlend::additive, .emissive = 30000.0f, .lit = 0.0f});
dig_site.set(veach::ParticleBurst{.count = 260});                    // a one-shot
services(world).get<veach::ParticleSystem>().set_wind(sampler);      // the toolbox's wind
const veach::CpuParticles* p = system.cpu_particles(emitter);        // a CPU emitter's particles, for gameplay
camera_child.set(veach::space::WeatherParticles{});                  // rain, snow, dust or ash from the weather
```

```lua
e:set(c.ParticleEmitter, { rate = 250, shape = "disc", axes = "up", velocity = vector.create(0, 2.5, 0), lifetime = 4 })
e:set(c.ParticleBurst, { count = 200 })
local listed = veach.call("particles", { entity = "dust" })  -- also the MCP tool `particles`
```

## Acceptance criteria

- **particles.AC1** — The components are set from Luau and read from C++; a burst spawns exactly its count and is
  removed; `ParticleStats` reports it; the `particles` MCP tool and `veach.call("particles")` list the emitter and a
  CPU emitter's particles.
- **particles.AC2** — A CPU emitter gives the same particles, bit for bit, on two runs; its steady count is rate x
  mean lifetime.
- **particles.AC3** — A CPU particle falls at 9.81 m/s² without a gravity hook and at the hook's value with one; drag
  brings it to the wind's velocity; the capacity caps a burst.
- **particles.AC4** — A CPU emitter dies on, sticks to or bounces off a static physics body, never passing through.
- **particles.AC5** — On the GPU: a stream holds rate x lifetime alive (counts read back), a burst exactly its count,
  and particles falling onto the ground in view die with `die` and pass without collision.
- **particles.AC6** — Golden: lit, sorted, soft dust and ash plumes over the terrain-materials hills.
- **particles.AC7** — The lab's demos (puffs, sparks, rain, snow, spray) and the slice's (exhaust, speed streaks,
  weather, touchdown dust, dig debris and sparks) run with exit code 0; screenshots in
  [the findings](../../research/spikes/particles/README.md).
- **particles.AC8** — The slice's landing and dig hashes are unchanged (particles are visual).
- **particles.AC9** — GPU ms at 2560 x 1440 on the M5 Max for 10k, 100k and 1M particles per emitter, measured
  through `tools/scripts/bench.sh` with `scripts/particles_bench_*.luau`, in the findings.
- **particles.AC10** — Particles are depth-tested against the clouds composited before them (ADR 0132): one in front of
  the clouds shows over them, one beyond a closed deck is hidden (with clouds.AC12).
- **particles.AC11** — `ParticleLook.camera_motion` is the share of the camera's motion a velocity streak counts
  (default 1); the weather's rain and snow set 0, so their streaks stay along their fall in the world however the
  camera moves or swings around.

## Out of scope

- Sprite textures and flipbooks (the disc's soft-to-hard edge only); lit normals across a sprite; light emitted by
  particles onto the scene.
- Batching emitters into shared pools (each emitter runs its own few dispatches); a sort that keeps order inside a
  depth bucket.
- Particles in photo mode (it has no transparent stage).
- The ocean driving spray and foam bursts (VCH-155 phase 4); the lab's spray demo stands in with a fixed emitter.
- Collision with forward surfaces (the water) and off-screen geometry; CPU collision normals beyond `up`.

## Open questions

None.

## Links

- ADRs: [0119](../../adr/0119-particles.md), [0113](../../adr/0113-features-are-reusable-components.md),
  [0110](../../adr/0110-canonical-water-foundations.md), [0089](../../adr/0089-indirect-work-and-fixed-latency-readback.md),
  [0112](../../adr/0112-canonical-weather.md)
- Backlog: VCH-174
- Guides: [particles.md](../../guides/particles.md)
