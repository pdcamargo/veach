// Particles in a world (veach/runtime/particles.hpp, ADR 0119).

#include <veach/runtime/particles.hpp>

#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/core/time.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/frames.hpp>
#include <veach/ecs/interpolation.hpp>
#include <veach/ecs/phases.hpp>
#include <veach/ecs/services.hpp>
#include <veach/ecs/transform.hpp>
#include <veach/physics/module.hpp>
#include <veach/runtime/mcp_tools.hpp>
#include <veach/script/script_functions.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <unordered_set>

namespace veach {

namespace {

using render::ParticleState;
using json = nlohmann::json;

constexpr double standard_gravity = 9.80665;
constexpr double rebase_distance = 1000.0;  ///< m: the anchor follows an emitter that moved this far from it
constexpr float pi = std::numbers::pi_v<float>;
constexpr std::uint32_t particle_stuck = 2u;

/// The shader's hash (shaders/veach/random.slang), so CPU and GPU emitters spread their particles alike.
std::uint32_t pcg(std::uint32_t v) {
    const std::uint32_t state = v * 747796405u + 2891336453u;
    const std::uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
float random(std::uint32_t seed, std::uint32_t k) {
    return static_cast<float>(pcg(seed + k * 0x9E3779B9u) >> 8) * (1.0f / 16777216.0f);
}

math::vec3 in_cone(const math::vec3& axis, float spread, float u, float v) {
    if (spread <= 0.0f) {
        return axis;
    }
    const float cos_max = std::cos(std::min(spread, pi));
    const float z = 1.0f + (cos_max - 1.0f) * u;
    const float r = std::sqrt(std::max(1.0f - z * z, 0.0f));
    const float phi = 2.0f * pi * v;
    const math::vec3 helper = std::abs(axis.y) < 0.99f ? math::vec3(0.0f, 1.0f, 0.0f) : math::vec3(1.0f, 0.0f, 0.0f);
    const math::vec3 t = math::normalize(math::cross(helper, axis));
    const math::vec3 b = math::cross(axis, t);
    return t * (r * std::cos(phi)) + b * (r * std::sin(phi)) + axis * z;
}

math::vec3 swirl(const math::vec3& p, float scale, float time, std::uint32_t seed) {
    const float k = 2.0f * pi / std::max(scale, 1e-3f);
    const math::vec3 phase = math::vec3(random(seed, 1), random(seed, 2), random(seed, 3)) * (2.0f * pi);
    const math::vec3 a(std::sin(p.y * k + time * 1.3f + phase.x), std::sin(p.z * k + time * 1.1f + phase.y),
                       std::sin(p.x * k + time * 0.9f + phase.z));
    const math::vec3 b(std::sin(p.z * k * 2.1f - time * 1.7f + phase.y),
                       std::sin(p.x * k * 2.3f - time * 1.5f + phase.z),
                       std::sin(p.y * k * 1.9f - time * 1.9f + phase.x));
    return a + 0.5f * b;
}

/// A newborn particle `serial` of an emitter, at fraction `t` of the step between two poses (sim space).
ParticleState spawn_particle(const ParticleEmitter& e, std::uint32_t serial, std::uint32_t index, std::uint32_t count,
                             const math::mat4& previous, const math::mat4& current, const math::vec3& emitter_velocity,
                             float size_jitter, float dt, float& t_out) {
    const std::uint32_t seed = pcg(e.seed ^ pcg(serial));
    const float t = (static_cast<float>(index) + random(seed, 0)) / static_cast<float>(count);
    t_out = t;
    const math::mat4 m = previous * (1.0f - t) + current * t;
    math::vec3 local(0.0f);
    const math::vec3 u(random(seed, 1), random(seed, 2), random(seed, 3));
    switch (e.shape) {
        case ParticleShape::sphere:
            local = in_cone({0.0f, 1.0f, 0.0f}, pi, u.x, u.y) * (e.extent.x * std::cbrt(u.z));
            break;
        case ParticleShape::box:
        case ParticleShape::surface: local = (u * 2.0f - 1.0f) * e.extent; break;
        case ParticleShape::disc: {
            const float r = e.extent.x * std::sqrt(u.x);
            local = {r * std::cos(2.0f * pi * u.y), 0.0f, r * std::sin(2.0f * pi * u.y)};
            break;
        }
        case ParticleShape::point: break;
    }
    const float base = math::length(e.velocity);
    const float speed = base * (1.0f + e.speed_jitter * (random(seed, 4) * 2.0f - 1.0f));
    const math::vec3 axis = base > 0.0f ? e.velocity / base : math::vec3(0.0f, 1.0f, 0.0f);
    const math::vec3 v = in_cone(axis, e.spread, random(seed, 5), random(seed, 6)) * speed;
    ParticleState p;
    p.position = math::vec3(m * math::vec4(local, 1.0f));
    p.velocity = math::vec3(m * math::vec4(v, 0.0f)) + emitter_velocity * e.inherit_velocity;
    p.lifetime = std::max(e.lifetime * (1.0f + e.lifetime_jitter * (random(seed, 7) * 2.0f - 1.0f)), 1e-3f);
    p.seed = seed;
    p.size = std::max(1.0f + size_jitter * (random(seed, 8) * 2.0f - 1.0f), 0.0f);
    p.step = (1.0f - t) * dt;
    return p;
}

/// The physics scene of a frame entity (its PhysicsSceneId; the root world's default scene), if physics runs.
std::optional<physics::SceneId> scene_of_frame(const World& world, Entity frame) {
    if (find_physics_world(world) == nullptr) {
        return std::nullopt;
    }
    if (!frame) {
        return default_scene;
    }
    if (const auto* id = frame.try_get<PhysicsSceneId>()) {
        return physics::SceneId{id->id};
    }
    return std::nullopt;
}

Entity frame_entity(const World& world, std::uint64_t frame);

/// The emitter's local space in simulation space: its axes (ParticleAxes) at its position relative to the anchor.
math::mat4 pose_matrix(const World& world, const FrameTransform& pose, ParticleAxes axes, const math::dvec3& anchor) {
    math::mat4 m(1.0f);
    if (axes == ParticleAxes::entity) {
        m = math::mat4(pose.basis);
    } else if (axes == ParticleAxes::up) {
        const math::vec3 u(up(world, frame_entity(world, pose.frame), pose.translation));
        const math::vec3 ref = std::abs(u.x) < 0.9f ? math::vec3(1.0f, 0.0f, 0.0f) : math::vec3(0.0f, 0.0f, 1.0f);
        const math::vec3 z = math::normalize(math::cross(ref, u));
        const math::vec3 x = math::cross(u, z);
        m = math::mat4(math::mat3(x, u, z));
    }
    m[3] = math::vec4(math::vec3(pose.translation - anchor), 1.0f);
    return m;
}

Entity frame_entity(const World& world, std::uint64_t frame) {
    return frame != 0 ? Entity(world, frame) : Entity{};  // never world.entity(): extraction's world is read-only
}

/// One fixed step of a CPU emitter (replay tier: deterministic for a binary and its inputs).
void step_cpu(World& world, ParticleSystem& system, Entity e, ParticleSystem::EmitterState& s,
              const ParticleEmitter& emitter, const FrameTransform& pose, float dt) {
    const ParticleForces forces = e.has<ParticleForces>() ? e.get<ParticleForces>() : ParticleForces{};
    const std::optional<ParticleCollision> collision =
        e.has<ParticleCollision>() ? std::optional(e.get<ParticleCollision>()) : std::nullopt;
    CpuParticles& cpu = s.cpu;
    const Entity frame = frame_entity(world, pose.frame);
    if (!s.cpu_started || cpu.frame != pose.frame) {
        cpu = {.frame = pose.frame, .anchor = pose.translation, .particles = {}};
        s.cpu_previous = pose.translation;
        s.cpu_started = true;
    }
    math::vec3 rebase(0.0f);
    if (math::length(pose.translation - cpu.anchor) > rebase_distance) {
        rebase = math::vec3(cpu.anchor - pose.translation);
        cpu.anchor = pose.translation;
    }
    const math::dvec3 g = particle_gravity(world, frame, pose.translation) * static_cast<double>(forces.gravity) +
                          math::dvec3(forces.acceleration);
    const math::dvec3 w = system.wind() != nullptr ? system.wind()->wind_at(world, frame, pose.translation) *
                                                         static_cast<double>(forces.wind)
                                                   : math::dvec3(0.0);
    const math::vec3 gravity(g);
    const math::vec3 wind(w);
    const float drag = std::max(forces.drag, 0.0f);
    const std::optional<physics::SceneId> scene =
        collision && collision->mode != ParticleCollide::none ? scene_of_frame(world, frame) : std::nullopt;
    physics::PhysicsWorld* physics = scene ? find_physics_world(world) : nullptr;
    const math::dvec3 scene_origin = physics != nullptr ? physics->origin_at(*scene) : math::dvec3(0.0);
    const math::mat4 current = pose_matrix(world, pose, emitter.axes, cpu.anchor);
    const math::mat4 local_from_sim = math::inverse(current);
    const bool wrap = emitter.wrap && emitter.shape == ParticleShape::box;
    const float time = static_cast<float>(s.time);
    const float size_jitter = e.has<ParticleLook>() ? e.get<ParticleLook>().size_jitter : ParticleLook{}.size_jitter;

    const auto move = [&](ParticleState& p, float step) -> bool {
        if ((p.flags & particle_stuck) != 0 || step <= 0.0f) {
            return true;
        }
        math::vec3 push = gravity + drag * wind;
        if (forces.turbulence > 0.0f) {
            push += forces.turbulence * swirl(p.position, forces.turbulence_scale, time, emitter.seed);
        }
        p.velocity = (p.velocity + push * step) / (1.0f + drag * step);
        const math::vec3 before = p.position;
        p.position += p.velocity * step;
        if (physics != nullptr) {
            const math::dvec3 from = cpu.anchor + math::dvec3(before) - scene_origin;
            const math::vec3 along = p.position - before;
            if (math::length(along) > 0.0f) {
                if (auto hit = physics->cast_ray(*scene, from, along, physics::RayFilter::static_only)) {
                    if (collision->mode == ParticleCollide::die) {
                        return false;
                    }
                    const math::vec3 at = before + along * static_cast<float>(hit->fraction);
                    const math::vec3 n(up(world, frame, cpu.anchor + math::dvec3(at)));
                    if (collision->mode == ParticleCollide::stick) {
                        p.position = at + n * 0.01f;
                        p.velocity = math::vec3(0.0f);
                        p.flags |= particle_stuck;
                    } else {
                        const float vn = math::dot(p.velocity, n);
                        if (vn < 0.0f) {
                            p.velocity =
                                (p.velocity - vn * n) * (1.0f - collision->friction) - collision->restitution * vn * n;
                        }
                        p.position = at + n * 0.02f;
                    }
                }
            }
        }
        if (wrap) {
            const math::vec3 h = math::max(emitter.extent, math::vec3(1e-3f));
            math::vec3 q = math::vec3(local_from_sim * math::vec4(p.position, 1.0f)) + h;
            q = q - math::floor(q / (2.0f * h)) * (2.0f * h) - h;
            p.position = math::vec3(current * math::vec4(q, 1.0f));
        }
        return true;
    };

    // The living move; the dead go (in order: the particles keep their order).
    std::vector<ParticleState> kept;
    kept.reserve(cpu.particles.size());
    for (ParticleState p : cpu.particles) {
        p.position += rebase;
        p.age += dt;
        if (p.age >= p.lifetime || !move(p, dt)) {
            continue;
        }
        kept.push_back(p);
    }
    // Births along the emitter's path this step.
    const math::vec3 emitter_velocity =
        dt > 0.0f ? math::vec3((pose.translation - s.cpu_previous) / double{dt}) : math::vec3(0.0f);
    math::mat4 previous = pose_matrix(world, pose, emitter.axes, cpu.anchor);
    previous[3] = math::vec4(math::vec3(s.cpu_previous - cpu.anchor), 1.0f);
    double want = s.cpu_carry + (emitter.enabled ? static_cast<double>(std::max(emitter.rate, 0.0f)) * dt : 0.0);
    want += s.pending_burst;
    s.pending_burst = 0;
    auto count = static_cast<std::uint32_t>(std::floor(want));
    s.cpu_carry = want - count;
    const std::uint32_t room =
        emitter.capacity > kept.size() ? emitter.capacity - static_cast<std::uint32_t>(kept.size()) : 0u;
    count = std::min(count, room);
    for (std::uint32_t i = 0; i < count; ++i) {
        float t = 0.0f;
        ParticleState p = spawn_particle(emitter, static_cast<std::uint32_t>(s.cpu_spawned + i), i, count, previous,
                                         current, emitter_velocity, size_jitter, dt, t);
        p.age = p.step;
        if (move(p, p.step)) {
            p.step = 0.0f;
            kept.push_back(p);
        }
    }
    s.cpu_spawned += count;
    s.spawned += count;
    cpu.particles = std::move(kept);
    s.cpu_previous = pose.translation;
    s.time += dt;
}

/// Restarts an emitter's state when what its particles depend on changed.
void check_generation(ParticleSystem& system, ParticleSystem::EmitterState& s, const ParticleEmitter& e,
                      std::uint64_t frame) {
    if (s.generation != 0 && s.capacity == e.capacity && s.simulation == e.simulation && s.seed == e.seed &&
        s.frame == frame) {
        return;
    }
    const std::uint32_t burst = s.pending_burst;
    s = {};
    s.pending_burst = burst;
    s.generation = system.next_generation++;
    s.capacity = e.capacity;
    s.simulation = e.simulation;
    s.seed = e.seed;
    s.frame = frame;
}

json particles_json(const World& world, ParticleSystem& system, Entity e, bool with_particles, std::size_t limit) {
    const ParticleEmitter& emitter = e.get<ParticleEmitter>();
    json out{{"entity", e.id()},
             {"name", e.name().c_str() != nullptr ? e.name().c_str() : ""},
             {"simulation", emitter.simulation == ParticleSimulation::cpu ? "cpu" : "gpu"},
             {"enabled", emitter.enabled},
             {"capacity", emitter.capacity}};
    if (const auto* stats = e.try_get<ParticleStats>()) {
        out["alive"] = stats->alive;
        out["spawned"] = stats->spawned;
    }
    if (with_particles) {
        if (const CpuParticles* cpu = system.cpu_particles(e)) {
            json list = json::array();
            for (std::size_t i = 0; i < cpu->particles.size() && i < limit; ++i) {
                const ParticleState& p = cpu->particles[i];
                const math::dvec3 at = cpu->position(p);
                list.push_back({{"position", {at.x, at.y, at.z}},
                                {"velocity", {p.velocity.x, p.velocity.y, p.velocity.z}},
                                {"age", p.age},
                                {"stuck", (p.flags & particle_stuck) != 0}});
            }
            out["frame"] = cpu->frame;
            out["particles"] = std::move(list);
        }
    }
    (void)world;
    return out;
}

}  // namespace

const CpuParticles* ParticleSystem::cpu_particles(Entity emitter) const {
    const auto it = emitters.find(emitter.id());
    if (it == emitters.end() || it->second.simulation != ParticleSimulation::cpu || !it->second.cpu_started) {
        return nullptr;
    }
    return &it->second.cpu;
}

math::dvec3 particle_gravity(const World& world, Entity frame, const math::dvec3& position) {
    if (const physics::PhysicsWorld* physics = find_physics_world(world)) {
        if (auto g = physics->gravity({.scene = {}, .frame = frame ? frame.id() : 0, .position = position})) {
            return *g;
        }
    }
    return -standard_gravity * up(world, frame, position);
}

ParticleModule::ParticleModule(World& world) {
    world.module<ParticleModule>("veach::particles");
    world.component<ParticleShape>();
    world.component<ParticleAxes>();
    world.component<ParticleSimulation>();
    world.component<ParticleCollide>();
    world.component<ParticleBlend>();
    world.component<ParticleFacing>();
    world.component<ParticleEmitter>()
        .member(&ParticleEmitter::enabled, "enabled")
        .member(&ParticleEmitter::simulation, "simulation")
        .member(&ParticleEmitter::capacity, "capacity")
        .member(&ParticleEmitter::rate, "rate")
        .member(&ParticleEmitter::shape, "shape")
        .member(&ParticleEmitter::axes, "axes")
        .member(&ParticleEmitter::extent, "extent")
        .member(&ParticleEmitter::velocity, "velocity")
        .member(&ParticleEmitter::spread, "spread")
        .member(&ParticleEmitter::speed_jitter, "speed_jitter")
        .member(&ParticleEmitter::inherit_velocity, "inherit_velocity")
        .member(&ParticleEmitter::lifetime, "lifetime")
        .member(&ParticleEmitter::lifetime_jitter, "lifetime_jitter")
        .member(&ParticleEmitter::wrap, "wrap")
        .member(&ParticleEmitter::seed, "seed")
        .add<Scriptable>();
    world.component<ParticleForces>()
        .member(&ParticleForces::gravity, "gravity")
        .member(&ParticleForces::acceleration, "acceleration")
        .member(&ParticleForces::drag, "drag")
        .member(&ParticleForces::wind, "wind")
        .member(&ParticleForces::turbulence, "turbulence")
        .member(&ParticleForces::turbulence_scale, "turbulence_scale")
        .add<Scriptable>();
    world.component<ParticleCollision>()
        .member(&ParticleCollision::mode, "mode")
        .member(&ParticleCollision::restitution, "restitution")
        .member(&ParticleCollision::friction, "friction")
        .member(&ParticleCollision::thickness, "thickness")
        .add<Scriptable>();
    world.component<ParticleLook>()
        .member(&ParticleLook::blend, "blend")
        .member(&ParticleLook::facing, "facing")
        .member(&ParticleLook::size_start, "size_start")
        .member(&ParticleLook::size_mid, "size_mid")
        .member(&ParticleLook::size_end, "size_end")
        .member(&ParticleLook::size_jitter, "size_jitter")
        .member(&ParticleLook::color_start, "color_start")
        .member(&ParticleLook::color_mid, "color_mid")
        .member(&ParticleLook::color_end, "color_end")
        .member(&ParticleLook::alpha_start, "alpha_start")
        .member(&ParticleLook::alpha_mid, "alpha_mid")
        .member(&ParticleLook::alpha_end, "alpha_end")
        .member(&ParticleLook::mid, "mid")
        .member(&ParticleLook::emissive, "emissive")
        .member(&ParticleLook::lit, "lit")
        .member(&ParticleLook::shadows, "shadows")
        .member(&ParticleLook::softness, "softness")
        .member(&ParticleLook::stretch, "stretch")
        .member(&ParticleLook::camera_motion, "camera_motion")
        .member(&ParticleLook::hardness, "hardness")
        .member(&ParticleLook::sort, "sort")
        .add<Scriptable>();
    world.component<ParticleBurst>().member(&ParticleBurst::count, "count").add<Scriptable>();
    world.component<ParticleStats>()
        .member(&ParticleStats::alive, "alive")
        .member(&ParticleStats::spawned, "spawned")
        .add<Scriptable>();

    auto system = std::make_shared<ParticleSystem>();
    services(world).provide<ParticleSystem>(*system);

    // Bursts: queued for the next spawn, then the one-shot component goes.
    world.system<const ParticleBurst>("ParticleBursts")
        .kind<phase::PostSimulation>()
        .each([system](Entity e, const ParticleBurst& burst) {
            if (const auto* emitter = e.try_get<ParticleEmitter>()) {
                ParticleSystem::EmitterState& s = system->emitters[e.id()];
                const std::uint64_t frame = e.has<FrameTransform>() ? e.get<FrameTransform>().frame : 0;
                check_generation(*system, s, *emitter, frame);
                s.pending_burst += burst.count;
            }
            e.remove<ParticleBurst>();
        });

    // CPU emitters, every fixed step, at the end of the step's poses (after the propagation).
    world.system<const ParticleEmitter, const FrameTransform>("ParticleCpuStep")
        .kind<phase::TransformPropagation>()
        .each([system](Iter& it, std::size_t row, const ParticleEmitter& emitter, const FrameTransform& pose) {
            if (emitter.simulation != ParticleSimulation::cpu) {
                return;
            }
            VEACH_ZONE("particles: cpu step");
            Entity e = it.entity(row);
            ParticleSystem::EmitterState& s = system->emitters[e.id()];
            check_generation(*system, s, emitter, pose.frame);
            World w = it.world();
            step_cpu(w, *system, e, s, emitter, pose, static_cast<float>(it.delta_time()));
        });

    // The stats: CPU counts now, GPU counts as the renderer reads them back.
    world.system<const ParticleEmitter>("ParticleStatsUpdate")
        .kind<phase::TransformPropagation>()
        .each([system](Iter& it, std::size_t row, const ParticleEmitter& emitter) {
            Entity e = it.entity(row);
            const auto found = system->emitters.find(e.id());
            ParticleStats stats;
            if (found != system->emitters.end()) {
                stats.spawned = static_cast<std::uint32_t>(found->second.spawned);
                if (emitter.simulation == ParticleSimulation::cpu) {
                    stats.alive = static_cast<std::uint32_t>(found->second.cpu.particles.size());
                } else if (auto* renderer = services(it.world()).find<render::Renderer>()) {
                    if (auto* feature = renderer->feature<render::ParticleRenderer>()) {
                        if (auto counts = feature->counts(e.id())) {
                            stats.alive = counts->alive;
                        }
                    }
                }
            }
            const auto* old = e.try_get<ParticleStats>();
            if (old == nullptr || old->alive != stats.alive || old->spawned != stats.spawned) {
                e.set<ParticleStats>(stats);
            }
        });

    // The renderer: the feature, and the extractor that turns emitters into the frame's ParticleFrame.
    if (auto* renderer = services(world).find<render::Renderer>()) {
        renderer->add_feature(std::make_unique<render::ParticleRenderer>());
        struct Clock {
            double elapsed = -1.0;
            std::uint64_t camera_frame = 0;
            math::dvec3 camera{0.0};
            bool has_camera = false;
        };
        auto clock = std::make_shared<Clock>();
        renderer->add_extractor("particles", [system, clock](const World& w, render::RenderWorld& out) {
            VEACH_ZONE("particles: extract");
            if (out.views.empty()) {
                return;
            }
            const double elapsed = render_elapsed(w);  // the moment the frame shows (RenderTime)
            const double dt =
                clock->elapsed < 0.0 ? fixed_delta_seconds : std::clamp(elapsed - clock->elapsed, 0.0, 0.1);
            clock->elapsed = elapsed;
            const render::RenderView& view = out.views.front();
            // The camera's velocity in render space's axes, from its absolute position in the render frame.
            const math::dvec3 camera = out.space.origin + math::dvec3(view.position);
            math::vec3 camera_velocity(0.0f);
            if (clock->has_camera && clock->camera_frame == out.space.frame && dt > 0.0) {
                camera_velocity = math::vec3((camera - clock->camera) / dt);
            }
            clock->camera = camera;
            clock->camera_frame = out.space.frame;
            clock->has_camera = true;

            render::RenderSpaceMap space(w, out.space);
            render::ParticleFrame frame;
            std::vector<float> distances;
            std::unordered_set<std::uint64_t> seen;
            w.each([&](Entity e, const ParticleEmitter& emitter, const FrameTransform& pose) {
                seen.insert(e.id());
                ParticleSystem::EmitterState& s = system->emitters[e.id()];
                check_generation(*system, s, emitter, pose.frame);
                const bool cpu = emitter.simulation == ParticleSimulation::cpu;
                // An emitter that stopped and whose particles have all died costs nothing until it spawns again.
                const bool spawning = (emitter.enabled && emitter.rate > 0.0f) || s.pending_burst > 0;
                const double longest =
                    static_cast<double>(emitter.lifetime) * (1.0 + std::abs(emitter.lifetime_jitter));
                if (!cpu && s.started && !spawning && s.time - s.last_spawn > longest + 0.25) {
                    s.time += dt;
                    return;
                }
                if (!cpu) {
                    if (!s.started) {
                        s.anchor = pose.translation;
                        s.previous_position = pose.translation;
                        s.previous_sim_from_local = pose_matrix(w, pose, emitter.axes, s.anchor);
                        s.started = true;
                    }
                }
                const math::dvec3 anchor = cpu ? s.cpu.anchor : s.anchor;
                const std::optional<math::vec3> origin = space.point(pose.frame, anchor);
                const std::optional<math::dmat3> rotation = space.rotation(pose.frame);
                if (!origin || !rotation) {
                    return;  // its frame is gone
                }
                render::ParticleEmitterFrame f;
                f.key = e.id();
                f.generation = s.generation;
                f.emitter = emitter;
                f.forces = e.has<ParticleForces>() ? e.get<ParticleForces>() : ParticleForces{};
                if (e.has<ParticleCollision>()) {
                    f.collision = e.get<ParticleCollision>();
                }
                f.look = e.has<ParticleLook>() ? e.get<ParticleLook>() : ParticleLook{};
                f.render_from_sim = math::mat4(math::mat3(*rotation));
                f.render_from_sim[3] = math::vec4(*origin, 1.0f);
                f.camera_velocity = camera_velocity;
                f.dt = static_cast<float>(dt);
                const Entity frame_entity_ = frame_entity(w, pose.frame);
                if (cpu) {
                    if (!s.cpu_started) {
                        return;  // not stepped yet
                    }
                    f.cpu = true;
                    f.cpu_particles = std::make_shared<const std::vector<ParticleState>>(s.cpu.particles);
                    f.sim_from_local = pose_matrix(w, pose, emitter.axes, anchor);
                    f.previous_sim_from_local = f.sim_from_local;
                } else {
                    // The anchor follows the emitter: every particle moves by the difference this frame.
                    if (math::length(pose.translation - s.anchor) > rebase_distance) {
                        const math::dvec3 moved = pose.translation - s.anchor;
                        f.rebase = math::vec3(-moved);
                        s.anchor = pose.translation;
                        s.previous_sim_from_local[3] -= math::vec4(math::vec3(moved), 0.0f);
                        f.render_from_sim[3] = math::vec4(space.point(pose.frame, s.anchor).value_or(*origin), 1.0f);
                    }
                    f.sim_from_local = pose_matrix(w, pose, emitter.axes, s.anchor);
                    f.previous_sim_from_local = s.previous_sim_from_local;
                    f.emitter_velocity =
                        dt > 0.0 ? math::vec3((pose.translation - s.previous_position) / dt) : math::vec3(0.0f);
                    double want = s.spawn_carry +
                                  (emitter.enabled ? static_cast<double>(std::max(emitter.rate, 0.0f)) * dt : 0.0);
                    want += s.pending_burst;
                    s.pending_burst = 0;
                    const double whole = std::floor(want);
                    s.spawn_carry = std::min(want - whole, 1.0);
                    f.spawn = static_cast<std::uint32_t>(std::min(whole, static_cast<double>(emitter.capacity)));
                    f.spawned = s.spawned;
                    s.spawned += f.spawn;
                    s.time += dt;
                    if (f.spawn > 0) {
                        s.last_spawn = s.time;
                    }
                    f.time = static_cast<float>(s.time);
                    s.previous_position = pose.translation;
                    s.previous_sim_from_local = f.sim_from_local;
                }
                const math::dvec3 g =
                    particle_gravity(w, frame_entity_, pose.translation) * static_cast<double>(f.forces.gravity) +
                    math::dvec3(f.forces.acceleration);
                f.gravity = math::vec3(g);
                if (const WindSampler* wind = system->wind()) {
                    f.wind = math::vec3(wind->wind_at(w, frame_entity_, pose.translation) *
                                        static_cast<double>(f.forces.wind));
                }
                const math::vec3 at = math::vec3(f.render_from_sim * f.sim_from_local[3]);
                distances.push_back(math::length(at - view.position));
                frame.emitters.push_back(std::move(f));
            });
            // Emitters that are gone lose their state.
            std::erase_if(system->emitters, [&](const auto& entry) { return !seen.contains(entry.first); });
            // Far first: nearer emitters blend over farther ones.
            std::vector<std::size_t> order(frame.emitters.size());
            for (std::size_t i = 0; i < order.size(); ++i) {
                order[i] = i;
            }
            std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) { return distances[a] > distances[b]; });
            render::ParticleFrame sorted;
            for (const std::size_t i : order) {
                sorted.emitters.push_back(std::move(frame.emitters[i]));
            }
            if (!sorted.emitters.empty()) {
                out.emplace<render::ParticleFrame>(std::move(sorted));
            }
        });
    }

    // One function for agents and scripts.
    const auto handler = [system](World& w, const json& args) -> Result<json> {
        const std::size_t limit = args.is_object() && args.contains("limit") && args["limit"].is_number_integer() &&
                                          args["limit"].get<std::int64_t>() >= 0
                                      ? args["limit"].get<std::size_t>()
                                      : 1000;
        if (args.is_object() && args.contains("entity")) {
            const json& ref = args["entity"];
            Entity e;
            if (ref.is_number_integer() && ecs_is_alive(w.c_ptr(), ref.get<std::uint64_t>())) {
                e = w.entity(ref.get<std::uint64_t>());
            } else if (ref.is_string()) {
                e = w.lookup(ref.get<std::string>().c_str());
            }
            if (!e || !e.has<ParticleEmitter>()) {
                return make_error(ErrorCode::ecs_unknown_entity, std::format("no particle emitter '{}'", ref.dump()),
                                  "Pass the emitter's id or path; `particles {}` lists every emitter.");
            }
            return particles_json(w, *system, e, true, limit);
        }
        json list = json::array();
        w.each([&](Entity e, const ParticleEmitter&) { list.push_back(particles_json(w, *system, e, false, 0)); });
        return json{{"emitters", std::move(list)}};
    };
    const char* description =
        "Particle emitters (docs/specs/particles/spec.md): every emitter with its simulation (gpu or cpu), capacity "
        "and counts; with `entity` (an id or path), that emitter and, for a CPU emitter, its particles' positions "
        "(m, in its reference frame), velocities and ages (at most `limit`, default 1000). Read-only. Emitters are "
        "set with the ParticleEmitter, ParticleForces, ParticleCollision, ParticleLook and ParticleBurst components.";
    Services& registry = services(world);
    if (auto* tools = registry.find<McpTools>()) {
        auto added = tools->add({.name = "particles",
                                 .description = description,
                                 .input_schema = {{"type", "object"},
                                                  {"properties",
                                                   {{"entity", {{"type", {"integer", "string"}}}},
                                                    {"limit", {{"type", "integer"}, {"minimum", 0}}}}}},
                                 .handler = [handler](World& w, const json& args) -> Result<McpToolOutput> {
                                     auto r = handler(w, args);
                                     if (!r) {
                                         return std::unexpected(r.error());
                                     }
                                     return McpToolOutput{std::move(*r)};
                                 }});
        if (!added) {
            log::error("particles", added.error());
        }
    }
    if (auto* scripts = registry.find<ScriptFunctions>()) {
        if (auto added = scripts->add({.name = "particles", .description = description, .handler = handler}); !added) {
            log::error("particles", added.error());
        }
    }
}

}  // namespace veach
