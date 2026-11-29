// Volumetric clouds (docs/specs/clouds/spec.md, VCH-186): what the renderer reads from the weather, how the shapes
// drift, where the shadow map lies, and that the toolbox's clouds are the canonical weather's.

#include "slice.hpp"
#include "support/test_support.hpp"

#include <veach/render/clouds.hpp>
#include <veach/render/renderer.hpp>
#include <veach/space/universe.hpp>
#include <veach/space/weather_module.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <format>
#include <memory>
#include <ostream>  // doctest prints string_view and string operands (MSVC needs it declared)
#include <string>
#include <vector>

using namespace veach;
namespace vr = veach::render;
namespace vs = veach::space;

TEST_CASE("[clouds.AC1] the weather's cover, type and rain become the clouds' kind and darkness") {
    // A broken sky without convection reads as cumulus, a closed deck as stratus, convection as towers.
    CHECK(vr::cloud_kind(0.3f, 0.0f) == doctest::Approx(0.5f));
    CHECK(vr::cloud_kind(1.0f, 0.0f) == doctest::Approx(0.12f));
    CHECK(vr::cloud_kind(0.9f, 1.0f) == doctest::Approx(1.0f));
    CHECK(vr::cloud_kind(0.5f, 0.5f) > 0.7f);
    // No rain is no darkness; heavy rain saturates.
    CHECK(vr::cloud_rain(0.0f) == 0.0f);
    CHECK(vr::cloud_rain(3.0f) == doctest::Approx(1.0f - std::exp(-1.0f)));
    CHECK(vr::cloud_rain(40.0f) > 0.99f);
    CHECK(vr::cloud_rain(-1.0f) == 0.0f);
}

TEST_CASE("[clouds.AC2] the weather maps' texels: the cube's faces in the RHI's order, the square around its center") {
    const auto near = [](const math::dvec3& a, const math::dvec3& b) {
        return math::length(a - b) < 1e-12;
    };
    CHECK(near(vr::cloud_cube_direction(0, 0.0, 0.0), {1.0, 0.0, 0.0}));
    CHECK(near(vr::cloud_cube_direction(1, 0.0, 0.0), {-1.0, 0.0, 0.0}));
    CHECK(near(vr::cloud_cube_direction(2, 0.0, 0.0), {0.0, 1.0, 0.0}));
    CHECK(near(vr::cloud_cube_direction(3, 0.0, 0.0), {0.0, -1.0, 0.0}));
    CHECK(near(vr::cloud_cube_direction(4, 0.0, 0.0), {0.0, 0.0, 1.0}));
    CHECK(near(vr::cloud_cube_direction(5, 0.0, 0.0), {0.0, 0.0, -1.0}));
    // Neighboring faces meet: +X's right edge (s = 1) is -Z's left edge (s = -1).
    CHECK(near(vr::cloud_cube_direction(0, 1.0, 0.3), vr::cloud_cube_direction(5, -1.0, 0.3)));
    vr::CloudWeatherMap map{.size = 4, .faces = 1, .extent_m = 4000.0};
    const math::dvec3 a = vr::cloud_square_direction(map, 1.0e6, 1, 1);
    const math::dvec3 b = vr::cloud_square_direction(map, 1.0e6, 2, 2);
    CHECK(near(math::normalize(a + b), map.center));  // symmetric about the center
    CHECK(math::length(a - b) * 1.0e6 == doctest::Approx(std::sqrt(2.0) * 1000.0).epsilon(1e-3));
}

TEST_CASE("[clouds.AC3] the wind carries the shapes deterministically, tick by tick") {
    vr::CloudDrift a;
    vr::CloudDrift b;
    const math::dvec3 wind{6.0, 0.0, -2.0};
    a.advance(100, wind);
    a.advance(160, wind);
    a.advance(220, wind);
    b.advance(100, wind);
    b.advance(220, wind);
    CHECK(a.drift() == b.drift());  // the same ticks give the same drift, however the frames fall
    CHECK(a.drift().x == doctest::Approx(12.0));
    CHECK(a.drift().z == doctest::Approx(-4.0));
    // A jump of more than an hour (a cut, a load) starts over rather than sweeping the sky.
    a.advance(220 + 2 * 3600 * 60, wind);
    CHECK(a.drift() == math::dvec3(0.0));
    // The component's wind: heading 90 blows east (+X), 0 north (-Z).
    Clouds look;
    CHECK_FALSE(vr::cloud_component_wind(look).has_value());
    look.wind_speed = 5.0f;
    look.wind_heading = 90.0f;
    CHECK(vr::cloud_component_wind(look)->x == doctest::Approx(5.0));
    look.wind_heading = 0.0f;
    CHECK(vr::cloud_component_wind(look)->z == doctest::Approx(-5.0));
}

TEST_CASE("[clouds.AC4] the shadow map covers what the camera sees: tens of km near the ground, the disk from orbit") {
    const double earth = 6.371e6;
    const double ground = vr::cloud_shadow_extent(earth, 2.0, 3500.0, 1.0);
    CHECK(ground == doctest::Approx(1.5 * std::sqrt(2.0 * earth * 3502.0 + 3502.0 * 3502.0)));
    CHECK(vr::cloud_shadow_near_extent(ground, 1.0) == doctest::Approx(50000.0));
    // At s_a = 0.1 the near level shrinks with the clouds.
    CHECK(vr::cloud_shadow_near_extent(ground, 0.1) == doctest::Approx(5000.0));
    // From far away the far level is the whole body at most.
    CHECK(vr::cloud_shadow_extent(earth, 1.0e9, 3500.0, 1.0) == doctest::Approx(2.0 * earth));
}

TEST_CASE("[clouds.AC5] without a module, a Clouds component gives the same weather everywhere, moved by its wind") {
    World world;
    world.component<Clouds>();
    world.component<Aurora>();
    world.entity("clouds").set(Clouds{.coverage = 0.6f, .wind_speed = 10.0f, .wind_heading = 90.0f});
    world.entity("aurora").set(Aurora{.intensity = 0.5f});
    const vr::Extractor extract = vr::cloud_extractor();
    vr::RenderWorld out;
    extract(world, out);
    CHECK(out.get<vr::CloudFrame>() == nullptr);  // no camera: nothing to draw
    out.views.emplace_back();
    out.views.front().position = math::vec3(100.0f, 50.0f, -20.0f);
    extract(world, out);
    const vr::CloudFrame* f = out.get<vr::CloudFrame>();
    REQUIRE(f != nullptr);
    CHECK(f->look.coverage == 0.6f);
    CHECK(f->cube.size == 0);  // no maps: the uniform weather and the component's overrides
    CHECK(f->wind.x == doctest::Approx(10.0f));
    CHECK(f->camera_body.y == doctest::Approx(6360050.0));
    CHECK(f->aurora_intensity == 0.5f);
    // Turned off: no frame.
    world.entity("clouds").set(Clouds{.enabled = false});
    vr::RenderWorld off;
    off.views.emplace_back();
    extract(world, off);
    CHECK(off.get<vr::CloudFrame>() == nullptr);
}

namespace {

/// The slice app headless on the null RHI: a realized universe with a terrain-built home planet and a renderer.
struct CloudRun {
    CloudRun() {
        const std::vector<std::string> args{"--project", std::string(VEACH_SOURCE_DIR) + "/apps/slice", "--headless",
                                            "--script", "scripts/slice_s0.01.luau"};
        const std::vector<std::string_view> views(args.begin(), args.end());
        auto config = resolve_config({.name = "t", .default_project = {}}, views);
        REQUIRE(config.has_value());
        config->log_to_console = false;
        engine = std::make_unique<Engine>(std::move(*config));
        slice::import_modules(*engine);
        REQUIRE(engine->init().has_value());
        REQUIRE(engine->start().has_value());
        REQUIRE(engine->frame());
        REQUIRE(engine->frame());
        REQUIRE(engine->services().get<vs::UniverseWorld>().ready());
    }
    test::LogCapture logs;
    std::unique_ptr<Engine> engine;
};

}  // namespace

TEST_CASE("[clouds.AC6] the toolbox's clouds are its canonical weather's: cover, rain and heights per place") {
    CloudRun run;
    auto* renderer = run.engine->services().find<vr::Renderer>();
    if (renderer == nullptr) {
        MESSAGE("no renderer on this configuration");
        return;
    }
    const vr::CloudFrame* f = renderer->render_world().get<vr::CloudFrame>();
    REQUIRE(f != nullptr);
    const auto& universe = run.engine->services().get<vs::UniverseWorld>();
    auto& weather = run.engine->services().get<vs::Weather>();
    const vs::RealizedBody& home = universe.home();
    CHECK(f->scale == doctest::Approx(universe.system().scale.s_a));
    REQUIRE(f->cube.size == 32);
    REQUIRE(f->cube.columns->size() == 6u * 32 * 32);
    REQUIRE(f->local.size > 0);
    REQUIRE(f->local.columns->size() == std::size_t{f->local.size} * f->local.size);
    // Every local texel is the canonical weather at its center, at the universe's tick (the map was built a frame
    // or two earlier: the weather moved by a tick).
    const auto model = weather.model(home.index);
    const vs::WeatherTick tick = model->at(universe.tick());
    std::size_t raining = 0;
    std::size_t clear = 0;
    for (std::uint32_t j = 0; j < f->local.size; j += 7) {
        for (std::uint32_t i = 0; i < f->local.size; i += 7) {
            const math::dvec3 d = vr::cloud_square_direction(f->local, home.radius, i, j);
            const vs::WeatherSample w = model->sample(tick, d * home.radius, 10.0);
            const vr::CloudColumn& c = (*f->local.columns)[std::size_t{j} * f->local.size + i];
            CHECK(c.cover == doctest::Approx(w.cloud_cover).epsilon(1e-3));  // a tick or two apart
            CHECK(c.rain == doctest::Approx(vr::cloud_rain(static_cast<float>(w.precipitation))).epsilon(1e-3));
            CHECK(c.top_m > c.base_m);
            // Where it rains there is cloud; where the weather is clear there is none to draw.
            if (c.rain > 0.1f) {
                ++raining;
                CHECK(c.cover > 0.2f);  // showers fall from scattered convective cells too
            }
            clear += c.cover == 0.0f ? 1 : 0;
        }
    }
    MESSAGE(std::format("local map: {} texels sampled raining, {} clear", raining, clear));
    // The wind carries the shapes: the drift follows the weather's wind at the clouds' height.
    CHECK(math::length(math::dvec3(f->wind)) > 0.0);
}
