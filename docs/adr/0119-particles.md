# 0119: Particles are components simulated per emitter on the GPU, with a CPU path in the fixed step

Date: 2026-11-29

## Status

Accepted. Implements VCH-174 under [0113](0113-features-are-reusable-components.md) (features are components). Builds
on [0089](0089-indirect-work-and-fixed-latency-readback.md) (indirect work, readback),
[0110](0110-canonical-water-foundations.md) (the transparent stage), [0112](0112-canonical-weather.md) (the weather),
[0045](0045-large-world-positions-and-reference-frames.md) and [0085](0085-amendments-from-vch-111.md) (frames and
camera-relative rendering). Spec: [particles](../specs/particles/spec.md); findings:
[spikes/particles](../research/spikes/particles/README.md).

## Context

Rain, snow, dust and ash from the weather, spray, exhaust, digging debris and sparks, and speed streaks at entry all
need particles; a game must reuse them by adding a component (0113). Most particles are visual and many (rain around
the camera) number tens of thousands, so they belong on the GPU; a few may matter to gameplay (embers that ignite,
debris a player can see the server agree on) and must then be deterministic and readable on the CPU. The renderer has
a transparent stage before temporal AA, indirect arguments without count buffers, and readback at a fixed latency.

## Decision

1. **Components, registered by the engine.** `ParticleEmitter`, `ParticleForces`, `ParticleCollision`,
   `ParticleLook`, `ParticleBurst` (a one-shot the module removes) and `ParticleStats` (written by the module) are
   reflected and Scriptable; the engine imports `ParticleModule` in its render step, so every app, script and agent
   has them. The module owns the per-emitter state (spawn carry, anchor, last pose) and the CPU particles, never the
   components.
2. **One GPU state per emitter, compacted lists, indirect arguments.** Each emitter has its particle buffer, a dead
   list and two alive lists. Per frame, in the transparent stage: a one-thread pass clamps the spawn to the dead
   list and writes the spawn's and the update's dispatch arguments; the spawn pops dead indices onto the alive list;
   the update moves every alive particle, pushes the dead back and appends the living to the other list with a draw
   record; a finish pass writes the draw's arguments. No count buffers (0089): the GPU writes `instance_count`.
3. **Positions in the emitter's frame, from an anchor.** Particles are float offsets from an anchor in the emitter's
   reference frame that follows the emitter (re-anchored past 1 km by shifting every particle in the update); one
   camera-relative matrix per emitter, computed in double, takes them to render space. A puff stays on a turning
   planet's ground while the render origin moves; a frame handoff restarts the emitter.
4. **Births along the path.** Spawned particles are placed between the emitter's last and current pose at their
   fraction of the frame and moved only the rest of it, with the emitter's velocity inherited on request: a craft at
   orbital speed leaves a continuous trail, not puffs.
5. **Forces from seams, once per emitter.** Gravity is the physics gravity hook at the emitter (else 9.81 m/s² down
   `veach::up`); the wind is a `WindSampler` the toolbox sets on the `ParticleSystem` service (the canonical weather,
   with the air turning with its body in inertial frames; the engine never names `space/`, 0042). Drag pulls toward
   the wind semi-implicitly (stable at any drag); swirls are a divergence-free sum of sines.
6. **Collision against this frame's opaque depth.** The update projects each particle into the stage's depth copy and
   bounces (normal from the depth's neighbors), sticks or dies within a thickness behind it. Off-screen geometry and
   forward surfaces are not collided with.
7. **Lit once per particle, drawn in the transparent stage after surfaces.** The update computes each particle's
   radiance: the stage's lights through a forward-leaning phase (sun irradiance through the air), one comparison
   tap of the sun's cascade, the sky table's mean radiance, aerial perspective, emission; pre-exposed. The draw is a
   quad per particle (camera-facing, or a streak along motion relative to the camera), depth-tested without writing,
   soft against the opaque depth, premultiplied or additive, never thinner than 1.5 px (a thinner one keeps its light
   as coverage: no sub-pixel twinkle for TAA and bloom to amplify). Its motion is blended into the motion target by
   its coverage. `RenderFeature::transparent_order` puts it (100) after surfaces that write depth (water, 0).
8. **Sorting by counting, per emitter.** Alpha emitters sort back to front by a 4,096-bucket log-depth key (5 cm to
   100 km): the update counts, a 64-thread pass scans, a scatter places; order inside a bucket is not kept. Emitters
   blend far to near by their distance. Additive emitters are not sorted.
9. **A CPU path in the fixed step.** `simulation = cpu` runs the same spawn hash and forces in the module after the
   step's propagation (replay tier, 0043), collides with the physics scene by ray casts, exposes its particles
   (`ParticleSystem::cpu_particles`, the `particles` MCP tool and Luau function) and is drawn by uploading its states
   to the same pipeline. GPU particles never feed the simulation.

## Consequences

- Any game adds particles with a component; the toolbox's `WeatherParticles` turns the weather's precipitation and
  airborne channels into rain, snow, dust or ash around the camera; the slice composes exhaust, speed streaks,
  weather, touchdown dust and dig debris without particle code of its own.
- Every emitter costs a handful of passes a frame (begin, spawn, update, finish, sort, draw, a 32-byte readback):
  hundreds of small emitters would want shared pools. An idle emitter (disabled, all its particles dead) costs nothing.
- Order inside a depth bucket varies between runs (atomics): images of overlapping alpha particles differ by a few
  thousandths of FLIP; the golden tolerates it.
- The motion target receives a float4 for its blend: verified on Metal; DX12 is CI-only (WARP) and must accept it.
- Photo mode draws no particles (no transparent stage).

## Alternatives considered

- **One global pool for every emitter:** fewer passes, but per-particle emitter lookups, a global sort and capacity
  shared by unrelated effects; per-emitter state is simpler while emitters number tens.
- **Bitonic or radix sort:** exact order at log² n or several passes; for soft, similar particles the counting sort's
  bucket order is invisible and costs three small passes.
- **Lighting per vertex or per pixel:** six vertices per quad repeat the work; per pixel is the cost of a full-screen
  pass under heavy overdraw. Once per particle in the update is the cheapest that still gets the sun's shadow.
- **Writing depth or a surface id for particles:** TAA would reject history under every speck; blending the motion by
  coverage keeps the background's history and moves it with what covers it.
- **Particles as entities:** thousands of entities per effect, and the GPU could not own them.
