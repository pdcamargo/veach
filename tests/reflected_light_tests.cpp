// Moonlight and planetshine (docs/specs/reflected-light/spec.md, ADR 0102): the phase law and the per-receiver light
// on the CPU, the frame's choice of bodies, the space toolbox's bodies through the slice on the null RHI, and the
// real-time shading on the platform's GPU (Metal in the pre-push gate, DX12/WARP in hosted CI).

#include <veach/render/atmosphere.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/render/reflected_light.hpp>
#include <veach/render/renderer.hpp>
#include <veach/render/scene_renderer.hpp>
#include <veach/space/atmosphere.hpp>
#include <veach/space/universe.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <ostream>  // doctest prints string operands (MSVC needs it declared)
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "slice.hpp"
#include "support/gpu_device.hpp"
#include "support/test_support.hpp"
#include "test_shaders.hpp"
#include "test_shaders_materials.hpp"

using namespace veach;

namespace {

constexpr float pi = std::numbers::pi_v<float>;

float luminance(math::vec3 c) {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

/// Our Moon seen from the Earth (km), the sun along +X at 128,000 lux; the receiver at the origin.
render::ReflectedBody moon_at_phase(float phase) {
    render::ReflectedBody b;
    b.center = math::vec3(0.0f, 384'400.0f, 0.0f);
    b.radius = 1737.4f;
    b.albedo = math::vec3(0.12f);
    // The phase angle is between the moon's directions to the sun and to the receiver (-Y).
    b.sun_direction = math::vec3(std::sin(phase), -std::cos(phase), 0.0f);
    b.sun_illuminance = math::vec3(128'000.0f);
    return b;
}

}  // namespace

TEST_CASE("[reflected.AC1] the Lambert phase law and the lit fraction") {
    CHECK(render::lambert_phase(0.0f) == doctest::Approx(1.0f));
    CHECK(render::lambert_phase(0.5f * pi) == doctest::Approx(1.0f / pi));
    CHECK(render::lambert_phase(pi) == doctest::Approx(0.0f).epsilon(1e-6));
    CHECK(render::lit_fraction(0.0f) == doctest::Approx(1.0f));
    CHECK(render::lit_fraction(0.5f * pi) == doctest::Approx(0.5f));
    CHECK(render::lit_fraction(pi) == doctest::Approx(0.0f).epsilon(1e-6));
    // Monotonic from full to new.
    float last = 2.0f;
    for (int i = 0; i <= 36; ++i) {
        const float phi = render::lambert_phase(static_cast<float>(i) * pi / 36.0f);
        CHECK(phi <= last);
        last = phi;
    }
}

TEST_CASE("[reflected.AC1] the full Moon gives a fifth of a lux, the full Earth on the Moon a few lux") {
    const render::ReflectedSample full = render::reflected_light(moon_at_phase(0.0f), math::vec3(0.0f));
    // (2/3) 0.12 x 128,000 x (1737.4 / 384,400)^2 = 0.209 lux: the measured full Moon is 0.1 to 0.3.
    CHECK(full.illuminance.x == doctest::Approx(0.2092f).epsilon(0.01));
    CHECK(full.phase_angle == doctest::Approx(0.0f).epsilon(1e-3));
    CHECK(full.angular_radius == doctest::Approx(1737.4f / 384'400.0f).epsilon(1e-3));
    CHECK(full.direction.y == doctest::Approx(1.0f));
    // A quarter: 1 / pi of full; a crescent at 135 degrees: 0.0849 of full; new: nothing.
    const float quarter = render::reflected_light(moon_at_phase(0.5f * pi), math::vec3(0.0f)).illuminance.x;
    CHECK(quarter / full.illuminance.x == doctest::Approx(1.0f / pi).epsilon(1e-3));
    const float crescent = render::reflected_light(moon_at_phase(0.75f * pi), math::vec3(0.0f)).illuminance.x;
    CHECK(crescent / full.illuminance.x == doctest::Approx(render::lambert_phase(0.75f * pi)).epsilon(1e-3));
    CHECK(render::reflected_light(moon_at_phase(pi), math::vec3(0.0f)).illuminance.x < 1e-6f);

    // The Earth (albedo 0.3) seen full from the Moon: 7.1 lux.
    render::ReflectedBody earth;
    earth.center = math::vec3(0.0f, -384'400.0f, 0.0f);
    earth.radius = 6371.0f;
    earth.albedo = math::vec3(0.3f);
    earth.sun_direction = math::vec3(0.0f, 1.0f, 0.0f);
    earth.sun_illuminance = math::vec3(128'000.0f);
    CHECK(render::reflected_light(earth, math::vec3(0.0f)).illuminance.x == doctest::Approx(7.06f).epsilon(0.01));
}

TEST_CASE("[reflected.AC1] a body does not light itself, and the sky's planet lights only above its air") {
    render::ReflectedBody moon = moon_at_phase(0.0f);
    // On the moon's surface: nothing; it fades in over 5 % of its radius above it.
    const math::vec3 surface = moon.center - math::vec3(0.0f, moon.radius * 0.999f, 0.0f);  // a valley
    CHECK(luminance(render::reflected_light(moon, surface).illuminance) == 0.0f);
    CHECK(render::reflected_fade(moon, moon.radius * 1.025f) == doctest::Approx(0.5f));
    CHECK(render::reflected_fade(moon, moon.radius * 1.2f) == 1.0f);
    render::ReflectedBody planet;
    planet.radius = 6360.0f;
    planet.sky_planet = true;
    planet.air_top = 6460.0f;
    CHECK(render::reflected_fade(planet, 6400.0f) == 0.0f);
    CHECK(render::reflected_fade(planet, 6460.0f * 1.5f) == doctest::Approx(0.5f));
    CHECK(render::reflected_fade(planet, 6460.0f * 3.0f) == 1.0f);
}

TEST_CASE(
    "[reflected.AC3] the frame lights with the sky's planet and the brightest other body, and scatters moonlight "
    "in a night sky only") {
    render::RenderWorld w;
    w.sky.mode = SkyMode::physical;
    render::PlanetSky sky;
    sky.medium = render::atmosphere_params(Sky{});
    sky.center = math::vec3(0.0f, -6360.1f, 0.0f);  // the camera 100 m up
    sky.altitude = 0.1f;
    sky.suns.at(0) = {.direction = math::vec3(0.0f, -1.0f, 0.0f), .illuminance = math::vec3(128'000.0f)};
    sky.sun_count = 1;
    w.sky.planet = sky;
    // The sun is down at the camera: nothing reaches it.
    render::RenderLight sun{.kind = LightKind::directional, .direction = math::vec3(0.0f, 1.0f, 0.0f)};
    sun.sky_sun = 0;
    w.lights.push_back(sun);

    render::ReflectedBody planet;
    planet.center = sky.center;
    planet.radius = 6360.0f;
    planet.albedo = math::vec3(0.3f);
    planet.sun_direction = math::vec3(0.0f, -1.0f, 0.0f);
    planet.sun_illuminance = math::vec3(128'000.0f);
    planet.sky_planet = true;
    planet.air_top = 6460.0f;
    render::ReflectedBody full = moon_at_phase(0.0f);  // overhead, full
    full.sun_direction = math::vec3(0.0f, -1.0f, 0.0f);
    render::ReflectedBody dim = full;
    dim.center = math::vec3(384'400.0f, 0.0f, 0.0f);  // on the horizon, new
    dim.sun_direction = math::vec3(1.0f, 0.0f, 0.0f);
    render::ReflectedBody small = full;
    small.radius = 100.0f;
    w.sky.reflectors = {small, dim, planet, full};
    render::resolve_reflected_light(w);

    REQUIRE(w.sky.reflected.size() == render::max_reflected_lights);
    CHECK(w.sky.reflected.at(0).sky_planet);  // the planet first, wherever the camera is
    CHECK(w.sky.reflected.at(1).radius == full.radius);
    REQUIRE(w.lights.size() == 3);
    CHECK(w.lights.at(1).reflected == 0);
    CHECK(luminance(w.lights.at(1).radiance) == 0.0f);  // the planet does not light the camera in its own air
    CHECK(w.lights.at(2).reflected == 1);
    CHECK(w.lights.at(2).kind == LightKind::directional);
    CHECK(w.lights.at(2).direction.y == doctest::Approx(-1.0f));
    CHECK(w.lights.at(2).size == doctest::Approx(full.radius / 384'400.0f).epsilon(1e-3));
    // Through the air overhead: a little less than above it.
    const float at_camera = luminance(w.lights.at(2).radiance);
    CHECK(at_camera > 0.8f * 0.2092f);
    CHECK(at_camera < 0.2092f);
    // The full moon's light joins the night sky as a sun without a disk.
    REQUIRE(w.sky.planet->sun_count == 2);
    CHECK(w.sky.planet->suns.at(1).reflected);
    CHECK(w.sky.planet->suns.at(1).direction.y == doctest::Approx(1.0f));

    // In daylight in the air the sun outshines it a million times: no reflected light at all, nor in the sky.
    render::RenderWorld day = w;
    day.lights.resize(1);
    day.lights.at(0).radiance = math::vec3(100'000.0f);
    day.sky.planet->sun_count = 1;
    render::resolve_reflected_light(day);
    CHECK(day.lights.size() == 1);
    CHECK(day.sky.reflected.empty());
    CHECK(day.sky.planet->sun_count == 1);
    // Deep in twilight, 100 lux of sunlight at the camera: the moon (0.2 lux) lights the scene and the sky.
    render::RenderWorld dusk = w;
    dusk.lights.resize(1);
    dusk.lights.at(0).radiance = math::vec3(100.0f);
    dusk.sky.planet->sun_count = 1;
    render::resolve_reflected_light(dusk);
    CHECK(dusk.lights.size() == 3);
    CHECK(dusk.sky.planet->sun_count == 2);
}

TEST_CASE("[reflected.AC3] a body below the horizon does not light the camera") {
    render::RenderWorld w;
    w.sky.mode = SkyMode::physical;
    render::PlanetSky sky;
    sky.medium = render::atmosphere_params(Sky{});
    sky.center = math::vec3(0.0f, -6360.1f, 0.0f);
    sky.altitude = 0.1f;
    w.sky.planet = sky;
    render::ReflectedBody moon = moon_at_phase(0.0f);
    moon.center = -moon.center;  // straight down, through the planet
    moon.sun_direction = math::vec3(0.0f, 1.0f, 0.0f);
    w.sky.reflectors = {moon};
    render::resolve_reflected_light(w);
    REQUIRE(w.lights.size() == 1);
    CHECK(luminance(w.lights.at(0).radiance) == 0.0f);
}

TEST_CASE("[reflected.AC4] a planet's albedo from its air: an Earth-like one over 0.3 ground is about 0.3 and bluer") {
    const veach::space::AtmosphereRecord earth = veach::space::atmosphere_from(veach::space::earth_air());
    const math::dvec3 a = veach::space::planet_albedo(earth);
    CHECK(a.y > 0.2);
    CHECK(a.y < 0.4);
    CHECK(a.z > a.x);  // blue over red: the air scatters blue back to space
    // No air: the ground alone.
    veach::space::AtmosphereRecord bare = earth;
    bare.rayleigh = bare.mie_scattering = bare.mie_absorption = bare.absorption = math::dvec3(0.0);
    CHECK(veach::space::planet_albedo(bare).y == doctest::Approx(0.3));
}

TEST_CASE("[reflected.AC5] the slice on the null RHI gives the renderer every body as a reflector, lit per receiver") {
    std::vector<std::string> args{"--project", std::string(VEACH_SOURCE_DIR) + "/apps/slice", "--headless", "--script",
                                  "scripts/slice_s0.01.luau"};
    const std::vector<std::string_view> views(args.begin(), args.end());
    auto config = resolve_config({.name = "t", .default_project = {}}, views);
    REQUIRE(config.has_value());
    config->log_to_console = false;
    test::LogCapture logs;
    Engine engine(std::move(*config));
    slice::import_modules(engine);
    REQUIRE(engine.init().has_value());
    REQUIRE(engine.start().has_value());
    for (int i = 0; i < 3; ++i) {
        static_cast<void>(engine.frame());
    }
    CHECK_MESSAGE(logs.errors().empty(), logs.errors());
    const auto& u = engine.services().get<veach::space::UniverseWorld>();
    const render::RenderWorld& w = engine.services().get<render::Renderer>().render_world();
    // Every body but the star, the home planet (whose air the sky is) marked.
    REQUIRE(w.sky.reflectors.size() == u.system().bodies.size() - 1);
    CHECK(std::ranges::count_if(w.sky.reflectors, [](const auto& b) { return b.sky_planet; }) == 1);
    std::size_t dark = 0;
    for (const render::ReflectedBody& b : w.sky.reflectors) {
        CHECK(b.radius > 0.0f);
        CHECK(luminance(b.albedo) > 0.0f);
        CHECK(luminance(b.sun_illuminance) >= 0.0f);
        dark += luminance(b.sun_illuminance) > 0.0f ? 0u : 1u;
        CHECK(std::abs(math::length(b.sun_direction) - 1.0f) < 1e-4f);
    }
    // A moon in its planet's shadow is dark (the ice giant's inner moons, close and in its orbital plane, often are:
    // S1 v2, ADR 0115); every other body is lit.
    CHECK(dark <= 1);
    REQUIRE(w.sky.reflected.size() == render::max_reflected_lights);
    CHECK(w.sky.reflected.front().sky_planet);
    // The sun is the sky's sun 0, lit per receiver; one light per reflected body.
    const auto sun = std::ranges::find_if(w.lights, [](const render::RenderLight& l) { return l.sky_sun == 0; });
    CHECK(sun != w.lights.end());
    CHECK(std::ranges::count_if(w.lights, [](const render::RenderLight& l) { return l.reflected >= 0; }) == 2);
    // An airless moon's albedo is its Bond albedo, grey.
    for (const veach::space::RealizedBody& b : u.system().bodies) {
        if (b.index != 0 && !b.atmosphere) {
            const math::dvec3 a = u.albedo(b.index);
            CHECK(a.x == a.z);
            CHECK(a.x > 0.0);
        }
    }
}

namespace {

/// A unit cube, flat-shaded (as tests/ambient_light_tests.cpp's).
render::MeshData cube() {
    render::MeshData data;
    const std::array<math::vec3, 6> normals{math::vec3(1, 0, 0),  math::vec3(-1, 0, 0), math::vec3(0, 1, 0),
                                            math::vec3(0, -1, 0), math::vec3(0, 0, 1),  math::vec3(0, 0, -1)};
    for (const math::vec3& n : normals) {
        const math::vec3 u = std::abs(n.y) > 0.5f ? math::vec3(1, 0, 0) : math::vec3(0, 1, 0);
        const math::vec3 v = math::cross(n, u);
        const auto base = static_cast<std::uint32_t>(data.vertices.size());
        for (const auto& [a, b] :
             {std::pair{-1.0f, -1.0f}, std::pair{1.0f, -1.0f}, std::pair{1.0f, 1.0f}, std::pair{-1.0f, 1.0f}}) {
            const math::vec3 p = 0.5f * (n + a * u + b * v);
            MeshVertex vertex;
            vertex.position = {p.x, p.y, p.z};
            vertex.normal = {n.x, n.y, n.z};
            data.vertices.push_back(vertex);
        }
        const bool flip = math::dot(math::cross(u, v), n) < 0.0f;
        const std::array<std::uint32_t, 6> quad =
            flip ? std::array<std::uint32_t, 6>{0, 2, 1, 0, 3, 2} : std::array<std::uint32_t, 6>{0, 1, 2, 0, 2, 3};
        for (const std::uint32_t i : quad) {
            data.indices.push_back(base + i);
        }
    }
    return data;
}

/// A grey box and a camera, the sky and lights from `sky_of` (an extractor), no ambient occlusion or bloom.
struct Scene {
    test::TempProject project{"reflected-light"};
    std::unique_ptr<rhi::Device> device;
    World world;
    AssetServer assets{world, project.path()};
    std::unique_ptr<render::Renderer> renderer;
    Entity camera;
    AssetId grey;

    explicit Scene(std::unique_ptr<rhi::Device> d) : device(std::move(d)) {
        world.import<CoreModule>();
        world.component<Camera>();
        world.component<RuntimeMeshInstance>();
        world.component<AmbientOcclusion>();
        world.component<Bloom>();
        world.component<SunShadows>();
        renderer = std::make_unique<render::Renderer>(*device);
        renderer->add_feature(std::make_unique<render::SceneRenderer>(
            render::SceneShaders{test_shaders::path_tracer(), test_shaders::realtime_visibility(),
                                 test_shaders::realtime_shade_bins()},
            test_shaders::material_kinds, assets));
        render::MeshData data = cube();
        data.materials = {renderer->meshes().add_material(
            {.name = "grey", .base_color = {0.5f, 0.5f, 0.5f, 1.0f}, .metallic = 0.0f, .roughness = 0.9f})};
        grey = *renderer->meshes().add(data);
        camera = world.entity("camera")
                     .set(Camera{.fov_y = math::radians(40.0f), .near_plane = 1.0f, .ev100 = 0.0f})
                     .set(AmbientOcclusion{.enabled = false})
                     .set(Bloom{.intensity = 0.0f})
                     .set(SunShadows{.suns = 0});
    }
    void look(math::dvec3 eye, math::dvec3 target) {
        const math::vec3 f = math::normalize(math::vec3(target - eye));
        const math::vec3 side = std::abs(f.y) > 0.9f ? math::vec3(1.0f, 0.0f, 0.0f) : math::vec3(0.0f, 1.0f, 0.0f);
        const math::vec3 r = math::normalize(math::cross(f, side));
        const math::vec3 u = math::cross(r, f);
        camera.set(Transform{eye, math::quat_cast(math::mat3(r, u, -f)), math::vec3(1.0f)});
    }
    /// The mean display value (0..1) of the middle 9 x 9 pixels.
    float center() {
        render::Image out;
        renderer->request_capture([&](Result<render::Image> image) {
            REQUIRE(image.has_value());
            out = std::move(*image);
        });
        propagate_transforms(world);
        renderer->extract(world);
        renderer->render();
        float sum = 0.0f;
        for (std::uint32_t y = out.height / 2 - 4; y <= out.height / 2 + 4; ++y) {
            for (std::uint32_t x = out.width / 2 - 4; x <= out.width / 2 + 4; ++x) {
                const std::size_t i = (static_cast<std::size_t>(y) * out.width + x) * 4;
                sum += static_cast<float>(out.rgba[i + 1]) / 255.0f;
            }
        }
        return sum / 81.0f;
    }
};

}  // namespace

TEST_CASE("[reflected.AC2] a body in the sun is lit while the camera is in the planet's night (VCH-150)" *
          doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    Scene f(std::move(device));
    // The camera 10 m over the planet's night side, the sun straight below it. A box of 2,000 km 20,000 km up and
    // 10,000 km aside, out of the planet's shadow, facing the sun with the face the camera sees. Before VCH-150 the
    // sun's light was what reached the camera (none), so the box was black.
    bool per_receiver = true;
    math::vec3 sun_direction(0.0f, -1.0f, 0.0f);  // toward the sun
    f.renderer->add_extractor("night", [&](const World&, render::RenderWorld& out) {
        out.sky.mode = SkyMode::physical;
        render::PlanetSky p;
        p.medium = render::atmosphere_params(Sky{});
        p.center = math::vec3(0.0f, -6360.01f, 0.0f);
        p.altitude = 0.01f;
        p.suns.at(0) = {.direction = sun_direction, .illuminance = math::vec3(128'000.0f)};
        p.sun_count = 1;
        out.sky.planet = p;
        std::erase_if(out.lights, [](const render::RenderLight& l) { return l.kind == LightKind::directional; });
        render::RenderLight sun{.kind = LightKind::directional, .direction = -sun_direction};
        sun.size = 0.0046f;
        sun.sky_sun = per_receiver ? 0 : -1;
        out.lights.push_back(sun);
        for (render::RenderView& v : out.views) {
            v.auto_exposure.reset();
        }
    });
    const math::dvec3 box(1e7, 2e7, 0.0);
    f.world.entity("box")
        .set(Transform{box, math::quat(1.0f, 0.0f, 0.0f, 0.0f), math::vec3(2e6f)})
        .set(RuntimeMeshInstance{f.grey});
    f.camera.set(Camera{.fov_y = math::radians(20.0f), .near_plane = 1.0f, .ev100 = 12.0f});
    f.look({0.0, 0.0, 0.0}, box);
    const float lit = f.center();
    per_receiver = false;
    const float camera_only = f.center();
    CHECK(lit > 0.3f);
    CHECK(camera_only < 0.02f);

    // The sun 30 degrees below the horizon toward +X: the far box still in the sun, a box on the night-side ground with
    // its face toward the sun stays dark (the planet is in the way of that face, not the camera's view of it).
    per_receiver = true;
    sun_direction = math::normalize(math::vec3(1.0f, -std::tan(math::radians(30.0f)), 0.0f));
    f.world.entity("ground box")
        .set(Transform{math::dvec3(0.0, 1.0, -30.0), math::quat(1.0f, 0.0f, 0.0f, 0.0f), math::vec3(2.0f)})
        .set(RuntimeMeshInstance{f.grey});
    CHECK(f.center() > 0.3f);
    f.camera.set(Camera{.fov_y = math::radians(20.0f), .near_plane = 0.1f, .ev100 = 12.0f});
    f.look({15.0, 1.5, -30.0}, {1.0, 1.0, -30.0});
    CHECK(f.center() < 0.02f);
}

TEST_CASE("[reflected.AC2] reflected light follows the phase seen from the receiver and never lights its own body" *
          doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    Scene f(std::move(device));
    // No sky; one moon overhead lights a box 10 m in front of the camera; the box's top faces it. Its phase is set by
    // where its sun is.
    float phase = 0.0f;
    math::vec3 moon_center(0.0f, 384'400.0f, 0.0f);
    f.renderer->add_extractor("moon", [&](const World&, render::RenderWorld& out) {
        out.sky.mode = SkyMode::none;
        render::ReflectedBody b;
        b.center = moon_center - math::vec3(out.views.front().position) * 0.001f;
        b.radius = 1737.4f;
        b.albedo = math::vec3(0.12f);
        b.sun_direction = math::vec3(std::sin(phase), -std::cos(phase), 0.0f);
        b.sun_illuminance = math::vec3(128'000.0f);
        out.sky.reflectors = {b};
        for (render::RenderView& v : out.views) {
            v.auto_exposure.reset();
        }
    });
    f.world.entity("box")
        .set(Transform{math::dvec3(0.0, 0.0, -10.0), math::quat(1.0f, 0.0f, 0.0f, 0.0f), math::vec3(2.0f)})
        .set(RuntimeMeshInstance{f.grey});
    // EV100 -3: a 0.5 grey under the full moon's 0.21 lux is about mid grey.
    f.camera.set(Camera{.fov_y = math::radians(20.0f), .near_plane = 0.1f, .ev100 = -3.0f});
    f.look({0.0, 6.0, -9.0}, {0.0, 1.0, -10.0});  // down onto the top face
    const float full = f.center();
    phase = 0.75f * pi;
    const float crescent = f.center();
    phase = pi;
    const float none = f.center();
    CHECK(full > 0.25f);
    CHECK(crescent > 0.02f);
    CHECK(crescent < 0.6f * full);
    CHECK(none < 0.01f);
    // The camera and the box on the moon's own surface: it does not light them.
    phase = 0.0f;
    moon_center = math::vec3(0.0f, -1737.4f, 0.0f);
    CHECK(f.center() < 0.01f);
}
