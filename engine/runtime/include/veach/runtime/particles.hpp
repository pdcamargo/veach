#pragma once

// Particles in a world (docs/specs/particles/spec.md, ADR 0119, guide: docs/guides/particles.md). The ParticleModule
// registers the particle components (veach/render/particles.hpp: ParticleEmitter, ParticleForces, ParticleCollision,
// ParticleLook, ParticleBurst, ParticleStats), adds the ParticleRenderer feature and its extractor, and runs CPU
// emitters in the fixed step. The engine imports it with the renderer, so every app has particles.
//
//   auto rain = world.entity("rain").child_of(camera).set(veach::Transform{});
//   rain.set(veach::ParticleEmitter{.capacity = 20000, .rate = 4000.0f, .shape = veach::ParticleShape::box,
//                                   .extent = {15.0f, 10.0f, 15.0f}, .lifetime = 3.0f, .wrap = true});
//
// Forces come from two seams the engine leaves to whoever knows the world (ADR 0042): gravity from the physics
// gravity hook (PhysicsWorld::gravity; without physics or a hook, 9.81 m/s² down `veach::up`), and the wind from a
// WindSampler set on the ParticleSystem service (the toolbox's canonical weather, ADR 0112; without one, calm air).
// Both are evaluated once per emitter per frame at the emitter, in its frame.
//
// One function serves agents and scripts (MCP tool and `veach.call`): `particles { entity? }`, every emitter (or one)
// with its counts and, for CPU emitters, its particles' positions in the emitter's frame.

#include <veach/core/math.hpp>
#include <veach/ecs/flecs.hpp>
#include <veach/render/particles.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace veach {

/// The wind particles feel: the air's velocity at a point of a reference frame, in that frame's axes, m/s (zero where
/// there is no air). Called on the main thread, once per emitter per frame. The toolbox implements it from its
/// canonical weather; tests and games may set their own.
class WindSampler {
public:
    virtual ~WindSampler() = default;
    [[nodiscard]] virtual math::dvec3 wind_at(const World& world, Entity frame, const math::dvec3& position) const = 0;
};

/// The same wind everywhere, in every frame's axes.
class SteadyParticleWind final : public WindSampler {
public:
    explicit SteadyParticleWind(const math::dvec3& wind) : wind_(wind) {}
    [[nodiscard]] math::dvec3 wind_at(const World&, Entity, const math::dvec3&) const override { return wind_; }

private:
    math::dvec3 wind_;
};

/// A CPU emitter's particles (ParticleSimulation::cpu): replay tier, readable by gameplay.
struct CpuParticles {
    std::uint64_t frame = 0;  ///< the ReferenceFrame entity they live in (0: the root world)
    math::dvec3 anchor{0.0};  ///< in that frame, m: positions are relative to it
    std::vector<render::ParticleState> particles;
    /// A particle's position in the frame, in double.
    [[nodiscard]] math::dvec3 position(const render::ParticleState& p) const {
        return anchor + math::dvec3(p.position);
    }
};

/// The ParticleModule's service.
class ParticleSystem {
public:
    void set_wind(std::shared_ptr<const WindSampler> wind) { wind_ = std::move(wind); }
    [[nodiscard]] const WindSampler* wind() const { return wind_.get(); }
    /// A CPU emitter's particles after the last fixed step; null for GPU emitters and entities without one.
    [[nodiscard]] const CpuParticles* cpu_particles(Entity emitter) const;

    /// Per emitter, kept by the module (spawn accumulators, the anchor, last frame's pose). Internal.
    struct EmitterState {
        std::uint64_t generation = 0;
        std::uint32_t capacity = 0;
        ParticleSimulation simulation = ParticleSimulation::gpu;
        std::uint32_t seed = 0;
        std::uint64_t frame = 0;  ///< the frame the anchor is in
        bool started = false;
        math::dvec3 anchor{0.0};
        math::dvec3 previous_position{0.0};  ///< the emitter, in the frame
        math::mat4 previous_sim_from_local{1.0f};
        double spawn_carry = 0.0;  ///< fractional particles left from earlier frames
        std::uint32_t pending_burst = 0;
        std::uint64_t spawned = 0;
        double time = 0.0;
        double last_spawn = 0.0;  ///< `time` when it last spawned
        CpuParticles cpu;
        double cpu_carry = 0.0;
        std::uint64_t cpu_spawned = 0;
        math::dvec3 cpu_previous{0.0};
        bool cpu_started = false;
    };
    std::map<std::uint64_t, EmitterState> emitters;
    std::uint64_t next_generation = 1;

private:
    std::shared_ptr<const WindSampler> wind_;
};

/// Imported by the engine in its render step (after RenderModule).
struct ParticleModule {
    explicit ParticleModule(World& world);
};

/// The gravity particles of an emitter in `frame` at `position` feel: the physics gravity hook if there is one, else
/// 9.81 m/s² down `veach::up`. In the frame's axes.
[[nodiscard]] math::dvec3 particle_gravity(const World& world, Entity frame, const math::dvec3& position);

}  // namespace veach
