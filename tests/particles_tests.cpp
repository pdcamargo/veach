// Particles (docs/specs/particles/spec.md, ADR 0119): the components from C++, Luau and MCP; the CPU path's replay
// tier, forces and collision; the GPU path's counts, bursts and depth collision on Metal.

#include "support/gpu_device.hpp"
#include "support/test_support.hpp"
#include "test_shaders.hpp"
#include "test_shaders_materials.hpp"

#include <veach/physics/module.hpp>
#include <veach/render/scene_renderer.hpp>
#include <veach/runtime/mcp_tools.hpp>
#include <veach/script/script_functions.hpp>
#include <veach/veach.hpp>

#include <doctest/doctest.h>

#include <cstring>

using namespace veach;

namespace {

/// The engine on the null RHI (CPU emitters, components, tools), with physics.
struct CpuWorld {
    test::TempProject project{"particles"};
    std::unique_ptr<Engine> engine;
    explicit CpuWorld(std::string script = {}) {
        project.write("veach.project.json", R"({"name": "particles"})");
        if (!script.empty()) {
            project.write("main.luau", script);
        }
        engine = std::make_unique<Engine>(test::headless_config(project.path(), script.empty() ? "" : "main.luau", 0));
        engine->import<PhysicsModule>();
        REQUIRE(engine->init().has_value());
        if (!script.empty()) {
            REQUIRE(engine->start().has_value());
        }
    }
    World& world() { return engine->world(); }
    void frames(int n) {
        for (int i = 0; i < n; ++i) {
            REQUIRE(engine->frame());
        }
    }
    const CpuParticles* particles(Entity e) { return services(world()).get<ParticleSystem>().cpu_particles(e); }
};

std::uint64_t hash_of(const CpuParticles& p) {
    std::uint64_t h = 1469598103934665603ull;
    const auto* bytes = reinterpret_cast<const unsigned char*>(p.particles.data());
    for (std::size_t i = 0; i < p.particles.size() * sizeof(render::ParticleState); ++i) {
        h = (h ^ bytes[i]) * 1099511628211ull;
    }
    return h;
}

}  // namespace

TEST_CASE("[particles.AC1] the components are reflected and Scriptable: set from Luau, read from C++ and MCP") {
    CpuWorld w(R"(--!strict
local veach = require("@veach")
local c = veach.components
local e = veach.spawn("sparks")
e:set(c.Transform, { translation = veach.position(0, 2, 0), rotation = veach.quat.identity(), scale = vector.one })
e:set(c.ParticleEmitter, { enabled = true, simulation = "cpu", capacity = 64, rate = 0, shape = "sphere", axes = "up",
	extent = vector.create(0.5, 0.5, 0.5), velocity = vector.create(0, 3, 0), spread = 0.5, speed_jitter = 0.2,
	inherit_velocity = 0, lifetime = 5, lifetime_jitter = 0, wrap = false, seed = 9 })
e:set(c.ParticleLook, { blend = "additive", facing = "velocity", size_start = 0.05, size_mid = 0.05, size_end = 0.05,
	size_jitter = 0, color_start = vector.one, color_mid = vector.one, color_end = vector.one, alpha_start = 1,
	alpha_mid = 1, alpha_end = 0, mid = 0.5, emissive = 1000, lit = 0, shadows = false, softness = 0, stretch = 0.02,
	hardness = 1, sort = false })
e:set(c.ParticleBurst, { count = 40 })
)");
    const Entity e = w.world().lookup("sparks");
    REQUIRE(e);
    w.frames(3);
    const ParticleEmitter& emitter = e.get<ParticleEmitter>();
    CHECK(emitter.simulation == ParticleSimulation::cpu);
    CHECK(emitter.shape == ParticleShape::sphere);
    CHECK(emitter.axes == ParticleAxes::up);
    CHECK(e.get<ParticleLook>().blend == ParticleBlend::additive);
    CHECK_FALSE(e.has<ParticleBurst>());  // a one-shot: consumed
    REQUIRE(e.has<ParticleStats>());
    CHECK(e.get<ParticleStats>().alive == 40);
    CHECK(e.get<ParticleStats>().spawned == 40);

    // The same API for agents: the `particles` tool lists the emitter and its particles.
    auto& tools = services(w.world()).get<McpTools>();
    auto all = tools.call("particles", w.world(), nlohmann::json::object());
    REQUIRE(all.has_value());
    const nlohmann::json& listed = std::get<nlohmann::json>(*all);
    REQUIRE(listed["emitters"].size() == 1);
    CHECK(listed["emitters"][0]["simulation"] == "cpu");
    auto one = tools.call("particles", w.world(), {{"entity", "sparks"}});
    REQUIRE(one.has_value());
    CHECK(std::get<nlohmann::json>(*one)["particles"].size() == 40);
    // ...and scripts call the same function.
    auto& scripts = services(w.world()).get<ScriptFunctions>();
    auto called = scripts.call("particles", w.world(), {{"entity", "sparks"}, {"limit", 5}});
    REQUIRE(called.has_value());
    CHECK((*called)["particles"].size() == 5);
}

TEST_CASE("[particles.AC2] a CPU emitter is replay tier: the same run gives the same particles, bit for bit") {
    const auto run = [] {
        CpuWorld w;
        World& world = w.world();
        const Entity e = world.entity("puffs")
                             .set(Transform{.translation = {1.0, 3.0, -2.0}})
                             .set(ParticleEmitter{.simulation = ParticleSimulation::cpu,
                                                  .capacity = 500,
                                                  .rate = 90.0f,
                                                  .shape = ParticleShape::box,
                                                  .extent = {1.0f, 0.5f, 1.0f},
                                                  .velocity = {0.0f, 2.0f, 0.0f},
                                                  .spread = 0.6f,
                                                  .speed_jitter = 0.3f,
                                                  .lifetime = 1.5f,
                                                  .lifetime_jitter = 0.2f,
                                                  .seed = 4})
                             .set(ParticleForces{.drag = 0.5f, .turbulence = 2.0f, .turbulence_scale = 1.5f});
        w.frames(100);
        const CpuParticles* p = w.particles(e);
        REQUIRE(p != nullptr);
        return std::pair{hash_of(*p), p->particles.size()};
    };
    const auto a = run();
    const auto b = run();
    CHECK(a.first == b.first);
    CHECK(a.second == b.second);
    // Steady state: rate x mean lifetime, within the jitter.
    CHECK(a.second > 110);
    CHECK(a.second < 160);
}

TEST_CASE("[particles.AC3] forces: gravity from the physics hook, drag toward the wind, the capacity caps") {
    CpuWorld w;
    World& world = w.world();
    // Without a gravity hook: 9.81 m/s² down veach::up.
    const Entity drop =
        world.entity("drop")
            .set(Transform{.translation = {0.0, 100.0, 0.0}})
            .set(ParticleEmitter{
                .simulation = ParticleSimulation::cpu, .capacity = 10, .rate = 0.0f, .lifetime = 100.0f, .seed = 1})
            .set(ParticleForces{.gravity = 1.0f})
            .set(ParticleBurst{.count = 1});
    // Drag toward a steady wind: the particles take the air's velocity (and fall at g / drag).
    services(world).get<ParticleSystem>().set_wind(std::make_shared<SteadyParticleWind>(math::dvec3(5.0, 0.0, 0.0)));
    const Entity blown =
        world.entity("blown")
            .set(Transform{.translation = {0.0, 100.0, 0.0}})
            .set(ParticleEmitter{
                .simulation = ParticleSimulation::cpu, .capacity = 10, .rate = 0.0f, .lifetime = 100.0f, .seed = 2})
            .set(ParticleForces{.gravity = 0.0f, .drag = 4.0f, .wind = 1.0f})
            .set(ParticleBurst{.count = 1});
    // The capacity caps a burst.
    const Entity capped =
        world.entity("capped")
            .set(Transform{})
            .set(ParticleEmitter{
                .simulation = ParticleSimulation::cpu, .capacity = 25, .rate = 0.0f, .lifetime = 100.0f, .seed = 3})
            .set(ParticleForces{.gravity = 0.0f})
            .set(ParticleBurst{.count = 1000});
    w.frames(61);  // the burst on the first step, then 60 steps: 1 s
    const CpuParticles* d = w.particles(drop);
    REQUIRE(d != nullptr);
    REQUIRE(d->particles.size() == 1);
    const render::ParticleState& p = d->particles[0];
    CHECK(p.velocity.y == doctest::Approx(-9.80665 * p.age).epsilon(0.02));
    CHECK(d->position(p).y == doctest::Approx(100.0 - 0.5 * 9.80665 * p.age * p.age).epsilon(0.02));
    const CpuParticles* b = w.particles(blown);
    REQUIRE(b != nullptr);
    REQUIRE(b->particles.size() == 1);
    CHECK(b->particles[0].velocity.x == doctest::Approx(5.0).epsilon(0.03));  // 1 - e^-4 of the way, near enough
    CHECK(w.particles(capped)->particles.size() == 25);

    // With physics, the gravity hook decides.
    physics_world(world).set_gravity([](const physics::GravityQuery&) { return math::dvec3(0.0, -1.62, 0.0); });
    CHECK(particle_gravity(world, Entity{}, math::dvec3(0.0)).y == doctest::Approx(-1.62));
}

TEST_CASE("[particles.AC4] a CPU emitter collides with the physics scene: die, stick, bounce") {
    CpuWorld w;
    World& world = w.world();
    world.entity("slab")
        .set(Transform{.translation = {0.0, -0.5, 0.0}})
        .set(RigidBody{.motion = physics::MotionType::static_body, .half_extents = math::vec3(50.0f, 0.5f, 50.0f)});
    const auto emitter = [&](const char* name, ParticleCollide mode) {
        return world.entity(name)
            .set(Transform{.translation = {0.0, 2.0, 0.0}})
            .set(ParticleEmitter{.simulation = ParticleSimulation::cpu,
                                 .capacity = 50,
                                 .rate = 0.0f,
                                 .shape = ParticleShape::disc,
                                 .extent = math::vec3(3.0f),
                                 .lifetime = 100.0f,
                                 .seed = 5})
            .set(ParticleCollision{.mode = mode, .restitution = 0.5f, .friction = 0.0f})
            .set(ParticleBurst{.count = 20});
    };
    const Entity die = emitter("die", ParticleCollide::die);
    const Entity stick = emitter("stick", ParticleCollide::stick);
    const Entity bounce = emitter("bounce", ParticleCollide::bounce);
    w.frames(90);  // 1.5 s: everything has reached the slab's top at y = 0
    CHECK(w.particles(die)->particles.empty());
    REQUIRE(w.particles(stick)->particles.size() == 20);
    for (const render::ParticleState& p : w.particles(stick)->particles) {
        CHECK(std::abs(w.particles(stick)->position(p).y - 0.01) < 0.005);
        CHECK(math::length(p.velocity) == 0.0f);
    }
    REQUIRE(w.particles(bounce)->particles.size() == 20);
    for (const render::ParticleState& p : w.particles(bounce)->particles) {
        CHECK(w.particles(bounce)->position(p).y > -0.05);  // never through the slab
    }
}

namespace {

/// The real-time renderer with the tests' materials, for an engine on the GPU.
struct TestSceneModule {
    explicit TestSceneModule(World& world) {
        world.module<TestSceneModule>();
        Services& registry = services(world);
        registry.get<render::Renderer>().add_feature(std::make_unique<render::SceneRenderer>(
            render::SceneShaders{test_shaders::path_tracer(), test_shaders::realtime_visibility(),
                                 test_shaders::realtime_shade_bins()},
            test_shaders::material_kinds, registry.get<AssetServer>()));
    }
};

render::MeshData ground_mesh(float half) {
    render::MeshData data;
    for (const auto& [x, z] :
         {std::pair{-1.0f, -1.0f}, std::pair{1.0f, -1.0f}, std::pair{1.0f, 1.0f}, std::pair{-1.0f, 1.0f}}) {
        MeshVertex v;
        v.position = {x * half, 0.0f, z * half};
        v.normal = {0.0f, 1.0f, 0.0f};
        data.vertices.push_back(v);
    }
    data.indices = {0, 2, 1, 0, 3, 2};
    return data;
}

}  // namespace

TEST_CASE("[particles.AC5] GPU emitters: counts by rate and lifetime, bursts, and the depth buffer kills on contact" *
          doctest::test_suite("gpu")) {
    if (!test::gpu_device()) {
        return;
    }
    test::TempProject project("particles-gpu");
    project.write("veach.project.json", R"({"name": "particles-gpu"})");
    EngineConfig config = test::headless_config(project.path(), {}, 0);
#if defined(__APPLE__)
    config.project.rhi = rhi::Backend::metal;
#elif defined(_WIN32)
    config.project.rhi = rhi::Backend::dx12;
#endif
    Engine engine(config);
    engine.import<TestSceneModule>();
    REQUIRE(engine.init().has_value());
    World& world = engine.world();
    render::MeshStore& meshes = services(world).get<render::MeshStore>();
    render::MeshData ground = ground_mesh(200.0f);
    ground.materials = {meshes.add_material({.name = "ground", .base_color = {0.5f, 0.5f, 0.5f, 1.0f}})};
    world.entity("ground").set(Transform{}).set(RuntimeMeshInstance{*meshes.add(ground)});
    world.entity("camera")
        .set(Transform{.translation = {0.0, 6.0, 12.0},
                       .rotation = math::quatLookAt(math::normalize(math::vec3(0.0f, -0.4f, -1.0f)),
                                                    math::vec3(0.0f, 1.0f, 0.0f))})
        .set(Camera{.fov_y = 1.0f, .near_plane = 0.1f, .ev100 = 12.0f});
    world.entity("sun")
        .set(Transform{.rotation = math::quatLookAt(math::normalize(math::vec3(0.3f, -1.0f, -0.2f)),
                                                    math::vec3(0.0f, 0.0f, 1.0f))})
        .set(DirectionalLight{.illuminance = 50000.0f});

    // A steady stream: rate x lifetime alive. No gravity, in view, above the ground.
    const Entity stream = world.entity("stream")
                              .set(Transform{.translation = {-3.0, 3.0, 0.0}})
                              .set(ParticleEmitter{.capacity = 2000,
                                                   .rate = 600.0f,
                                                   .shape = ParticleShape::sphere,
                                                   .extent = math::vec3(1.0f),
                                                   .lifetime = 1.0f,
                                                   .seed = 1})
                              .set(ParticleForces{.gravity = 0.0f});
    // A burst, with no rate: exactly its count.
    const Entity burst = world.entity("burst")
                             .set(Transform{.translation = {3.0, 3.0, 0.0}})
                             .set(ParticleEmitter{.capacity = 1000,
                                                  .rate = 0.0f,
                                                  .shape = ParticleShape::sphere,
                                                  .extent = math::vec3(1.0f),
                                                  .lifetime = 30.0f,
                                                  .seed = 2})
                             .set(ParticleForces{.gravity = 0.0f})
                             .set(ParticleBurst{.count = 300});
    // Falling onto the ground in view: the depth buffer kills them.
    const auto rain = [&](const char* name, std::optional<ParticleCollide> mode) {
        Entity e = world.entity(name)
                       .set(Transform{.translation = {0.0, 2.0, 0.0}})
                       .set(ParticleEmitter{.capacity = 2000,
                                            .rate = 0.0f,
                                            .shape = ParticleShape::box,
                                            .extent = {2.0f, 0.5f, 2.0f},
                                            .lifetime = 30.0f,
                                            .seed = 3})
                       .set(ParticleBurst{.count = 500});
        if (mode) {
            e.set(ParticleCollision{.mode = *mode});
        }
        return e;
    };
    const Entity dies = rain("dies", ParticleCollide::die);
    const Entity passes = rain("passes", std::nullopt);
    for (int i = 0; i < 150; ++i) {
        REQUIRE(engine.frame());
    }
    services(world).get<render::Renderer>().readbacks().flush();
    REQUIRE(engine.frame());
    const auto alive = [](Entity e) {
        return e.get<ParticleStats>().alive;
    };
    MESSAGE("stream ", alive(stream), ", burst ", alive(burst), ", dies ", alive(dies), ", passes ", alive(passes));
    CHECK(alive(stream) >= 570);
    CHECK(alive(stream) <= 630);
    CHECK(alive(burst) == 300);
    CHECK(alive(passes) == 500);  // through the ground: nothing stops them
    CHECK(alive(dies) < 25);      // the few that fell outside the view keep falling
    engine.shutdown();
}

TEST_CASE("[surface_weather.AC6] a surface emitter spawns on the surfaces the camera sees in its box, none elsewhere" *
          doctest::test_suite("gpu")) {
    if (!test::gpu_device()) {
        return;
    }
    test::TempProject project("particles-surface");
    project.write("veach.project.json", R"({"name": "particles-surface"})");
    EngineConfig config = test::headless_config(project.path(), {}, 0);
#if defined(__APPLE__)
    config.project.rhi = rhi::Backend::metal;
#elif defined(_WIN32)
    config.project.rhi = rhi::Backend::dx12;
#endif
    Engine engine(config);
    engine.import<TestSceneModule>();
    REQUIRE(engine.init().has_value());
    World& world = engine.world();
    render::MeshStore& meshes = services(world).get<render::MeshStore>();
    render::MeshData ground = ground_mesh(200.0f);
    ground.materials = {meshes.add_material({.name = "ground", .base_color = {0.5f, 0.5f, 0.5f, 1.0f}})};
    world.entity("ground").set(Transform{}).set(RuntimeMeshInstance{*meshes.add(ground)});
    world.entity("camera")
        .set(Transform{.translation = {0.0, 6.0, 12.0},
                       .rotation = math::quatLookAt(math::normalize(math::vec3(0.0f, -0.4f, -1.0f)),
                                                    math::vec3(0.0f, 1.0f, 0.0f))})
        .set(Camera{.fov_y = 1.0f, .near_plane = 0.1f, .ev100 = 12.0f});
    const auto emitter = [&](const char* name, math::dvec3 at) {
        return world.entity(name)
            .set(Transform{.translation = at})
            .set(ParticleEmitter{.capacity = 4000,
                                 .rate = 3000.0f,
                                 .shape = ParticleShape::surface,
                                 .axes = ParticleAxes::up,
                                 .extent = {4.0f, 3.0f, 4.0f},
                                 .lifetime = 0.5f,
                                 .seed = 5})
            .set(ParticleForces{.gravity = 0.0f});
    };
    const Entity seen = emitter("seen", {0.0, 1.0, 0.0});       // the ground in view, inside its box
    const Entity sky = emitter("sky", {0.0, 40.0, -10.0});      // nothing but sky in its box
    const Entity behind = emitter("behind", {0.0, 1.0, 40.0});  // ground behind the camera: unseen
    for (int i = 0; i < 90; ++i) {
        REQUIRE(engine.frame());
    }
    services(world).get<render::Renderer>().readbacks().flush();
    REQUIRE(engine.frame());
    const auto alive = [](Entity e) {
        return e.get<ParticleStats>().alive;
    };
    MESSAGE("seen ", alive(seen), ", sky ", alive(sky), ", behind ", alive(behind));
    CHECK(alive(seen) > 50);    // a share of the box's points land on the ground it holds
    CHECK(alive(seen) < 1500);  // rate x lifetime is the most
    CHECK(alive(sky) == 0);
    CHECK(alive(behind) == 0);
    engine.shutdown();
}

TEST_CASE("[clouds.AC15] a lightning stroke draws its channel to the ground and lights the scene" *
          doctest::test_suite("gpu")) {
    if (!test::gpu_device()) {
        return;
    }
    test::TempProject project("lightning-gpu");
    project.write("veach.project.json", R"({"name": "lightning-gpu"})");
    EngineConfig config = test::headless_config(project.path(), {}, 0);
#if defined(__APPLE__)
    config.project.rhi = rhi::Backend::metal;
#elif defined(_WIN32)
    config.project.rhi = rhi::Backend::dx12;
#endif
    Engine engine(config);
    engine.import<TestSceneModule>();
    REQUIRE(engine.init().has_value());
    World& world = engine.world();
    render::MeshStore& meshes = services(world).get<render::MeshStore>();
    render::MeshData ground = ground_mesh(400.0f);
    ground.materials = {meshes.add_material({.name = "ground", .base_color = {0.3f, 0.3f, 0.3f, 1.0f}})};
    world.entity("ground").set(Transform{}).set(RuntimeMeshInstance{*meshes.add(ground)});
    world.entity("camera")
        .set(Transform{.translation = {0.0, 2.0, 0.0},
                       .rotation = math::quatLookAt(math::normalize(math::vec3(0.0f, 0.15f, -1.0f)),
                                                    math::vec3(0.0f, 1.0f, 0.0f))})
        .set(Camera{.fov_y = 1.0f, .near_plane = 0.1f, .ev100 = 12.0f})
        .set(AntiAliasing{.temporal = false});
    world.entity("sky").set(Sky{.mode = SkyMode::constant, .color = math::vec3(20.0f)});
    world.entity("window").add<PrimaryWindow>().set(Window{.width = 320, .height = 180});
    auto& renderer = services(world).get<render::Renderer>();
    const auto capture = [&] {
        render::Image image;
        renderer.request_capture([&](Result<render::Image> captured) {
            REQUIRE(captured.has_value());
            image = std::move(*captured);
        });
        REQUIRE(engine.frame());
        renderer.readbacks().flush();
        REQUIRE(engine.frame());
        return image;
    };
    const auto brightest = [](const render::Image& image) {
        int best = 0;
        for (std::size_t i = 0; i < image.rgba.size(); i += 4) {
            best = std::max(best, int{image.rgba[i]} + image.rgba[i + 1] + image.rgba[i + 2]);
        }
        return best;
    };
    const auto mean = [](const render::Image& image) {
        double sum = 0.0;
        for (std::size_t i = 0; i < image.rgba.size(); i += 4) {
            sum += image.rgba[i + 1];
        }
        return sum / static_cast<double>(image.rgba.size() / 4);
    };
    for (int i = 0; i < 10; ++i) {
        REQUIRE(engine.frame());
    }
    const render::Image dark = capture();
    // A stroke 300 m ahead, its first return stroke under way, kept (no removal) while the test looks.
    world.entity("stroke")
        .set(Transform{.translation = {0.0, 0.0, -300.0}})
        .set(Lightning{
            .height_m = 150.0f, .intensity = 1.0f, .duration = 30.0f, .age = 0.06f, .remove = false, .seed = 7});
    const render::Image lit = capture();
    MESSAGE("brightest ", brightest(dark), " -> ", brightest(lit), ", mean ", mean(dark), " -> ", mean(lit));
    CHECK(brightest(lit) > brightest(dark) + 150);  // the channel: near white
    CHECK(mean(lit) > mean(dark) + 2.0);            // and the ground lit by it
    // Its brightness: a leader, return strokes, an afterglow, nothing after it ends.
    CHECK(lightning_brightness(-0.1f, 0.7f, 1) == 0.0f);
    CHECK(lightning_brightness(0.03f, 0.7f, 1) < 0.2f);
    float peak = 0.0f;
    for (float t = 0.05f; t < 0.15f; t += 0.002f) {
        peak = std::max(peak, lightning_brightness(t, 0.7f, 1));
    }
    CHECK(peak > 0.9f);  // the first return stroke
    CHECK(lightning_brightness(0.8f, 0.7f, 1) == 0.0f);
    // Its channel: the same pieces for the same seed, from the top to the ground, with branches.
    const auto a = lightning_channel({0.0f, 100.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 3);
    const auto b = lightning_channel({0.0f, 100.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 3);
    REQUIRE(a.size() == b.size());
    CHECK(a.size() > 128);
    CHECK(a.front().a == math::vec3(0.0f, 100.0f, 0.0f));
    CHECK(a[127].b == math::vec3(0.0f, 0.0f, 0.0f));
    CHECK(a[40].b == b[40].b);
    engine.shutdown();
}

TEST_CASE(
    "[clouds.AC12] [particles.AC10] the clouds are composited before temporal AA: particles in front of them "
    "show, particles beyond them are hidden" *
    doctest::test_suite("gpu")) {
    if (!test::gpu_device()) {
        return;
    }
    test::TempProject project("particles-clouds");
    project.write("veach.project.json", R"({"name": "particles-clouds"})");
    EngineConfig config = test::headless_config(project.path(), {}, 0);
#if defined(__APPLE__)
    config.project.rhi = rhi::Backend::metal;
#elif defined(_WIN32)
    config.project.rhi = rhi::Backend::dx12;
#endif
    Engine engine(config);
    engine.import<TestSceneModule>();
    REQUIRE(engine.init().has_value());
    World& world = engine.world();
    render::MeshStore& meshes = services(world).get<render::MeshStore>();
    render::MeshData ground = ground_mesh(5000.0f);
    ground.materials = {meshes.add_material({.name = "ground", .base_color = {0.3f, 0.3f, 0.3f, 1.0f}})};
    world.entity("ground").set(Transform{}).set(RuntimeMeshInstance{*meshes.add(ground)});
    // Looking up into a closed deck between 300 and 900 m, with temporal AA upsampling from 75% (ADR 0130).
    const math::dvec3 eye{0.0, 20.0, 0.0};
    const math::vec3 forward = math::normalize(math::vec3(0.0f, 0.5f, -1.0f));
    world.entity("camera")
        .set(Transform{.translation = eye, .rotation = math::quatLookAt(forward, math::vec3(0.0f, 1.0f, 0.0f))})
        .set(Camera{.fov_y = 1.0f, .near_plane = 0.1f, .ev100 = 13.0f})
        .set(RenderScale{.scale = 0.75f});
    world.entity("sky").set(Sky{.time_of_day = 12.0f});
    world.entity("clouds").set(
        Clouds{.coverage = 1.0f, .kind = 0.0f, .base = 300.0f, .thickness = 600.0f, .density = 3.0f, .cirrus = 0.0f});
    // A red glow 15 m in front of the camera, to the left (far in front of the clouds), and a green one 3 km away to
    // the right, beyond the deck: both bright, additive, emission only.
    const auto along = [&](float yaw, double distance) {
        const math::vec3 d = math::angleAxis(yaw, math::vec3(0.0f, 1.0f, 0.0f)) * forward;
        return eye + math::dvec3(d) * distance;
    };
    const auto glow = [&](const char* name, math::dvec3 at, math::vec3 color, float size, float extent) {
        world.entity(name)
            .set(Transform{.translation = at})
            .set(ParticleEmitter{.capacity = 400,
                                 .rate = 400.0f,
                                 .shape = ParticleShape::sphere,
                                 .extent = math::vec3(extent),
                                 .velocity = math::vec3(0.0f),
                                 .lifetime = 1.0f,
                                 .seed = 9})
            .set(ParticleForces{.gravity = 0.0f})
            .set(ParticleLook{.blend = ParticleBlend::additive,
                              .size_start = size,
                              .size_mid = size,
                              .size_end = size,
                              .color_start = color,
                              .color_mid = color,
                              .color_end = color,
                              .alpha_start = 1.0f,
                              .alpha_mid = 1.0f,
                              .alpha_end = 1.0f,
                              .emissive = 50000.0f,
                              .lit = 0.0f,
                              .softness = 0.0f});
    };
    glow("near", along(0.3f, 15.0), {1.0f, 0.0f, 0.0f}, 0.4f, 0.8f);
    glow("far", along(-0.3f, 3000.0), {0.0f, 1.0f, 0.0f}, 80.0f, 160.0f);
    world.entity("window").add<PrimaryWindow>().set(Window{.width = 320, .height = 180});
    for (int i = 0; i < 60; ++i) {
        REQUIRE(engine.frame());
    }
    auto& renderer = services(world).get<render::Renderer>();
    render::Image image;
    renderer.request_capture([&](Result<render::Image> captured) {
        REQUIRE(captured.has_value());
        image = std::move(*captured);
    });
    REQUIRE(engine.frame());
    renderer.readbacks().flush();
    REQUIRE(engine.frame());
    REQUIRE(image.width == 320);

    // The order (ADR 0132): the clouds' composite, then the particles' draws, then temporal AA.
    const std::string& graph = renderer.last_graph();
    const std::size_t composite = graph.find("clouds: composite");
    const std::size_t draw = graph.find(": draw", graph.find("particles "));
    const std::size_t taa = graph.find("taa");
    REQUIRE(composite != std::string::npos);
    REQUIRE(draw != std::string::npos);
    REQUIRE(taa != std::string::npos);
    CHECK(composite < draw);
    CHECK(draw < taa);

    // How much more of one channel than the others the most saturated pixel of a half of the image shows.
    const auto excess = [&](std::size_t channel, bool left) {
        int best = 0;
        for (std::uint32_t y = 0; y < image.height; ++y) {
            for (std::uint32_t x = left ? 0u : image.width / 2; x < (left ? image.width / 2 : image.width); ++x) {
                const std::uint8_t* p = &image.rgba[(std::size_t{y} * image.width + x) * 4];
                const int others = std::max(int{p[(channel + 1) % 3]}, int{p[(channel + 2) % 3]});
                best = std::max(best, int{p[channel]} - others);
            }
        }
        return best;
    };
    const int red = excess(0, true);
    const int green = excess(1, false);
    MESSAGE("red in front of the clouds: ", red, ", green beyond them: ", green);
    CHECK(red > 80);    // in front: drawn over the clouds (the composite used to paint them over it)
    CHECK(green < 30);  // beyond the deck: hidden by it (blended after the composite, it used to show through)
    engine.shutdown();
}
