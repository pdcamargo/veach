// Volumetric clouds (docs/specs/clouds/spec.md, VCH-186): what the renderer reads from the weather, how the shapes
// drift, where the shadow map lies, and that the toolbox's clouds are the canonical weather's.

#include "slice.hpp"
#include "support/test_support.hpp"

#include <veach/render/clouds.hpp>
#include <veach/render/renderer.hpp>
#include <veach/space/clouds.hpp>
#include <veach/space/universe.hpp>
#include <veach/space/weather_module.hpp>

#include <doctest/doctest.h>

#include <algorithm>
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
    REQUIRE(f->cube.size == 64);
    REQUIRE(f->cube.columns->size() == 6u * 64 * 64);
    REQUIRE(f->local.size > 0);
    REQUIRE(f->local.columns->size() == std::size_t{f->local.size} * f->local.size);
    // Every local texel is the canonical weather where the systems wind it from (cloud_weather_place): the mean of
    // 3 x 3 samples over the texel, smoothed with its neighbors (1 2 1 binomial), at the universe's tick (the map was
    // built a frame or two earlier: the weather moved by a tick).
    const auto model = weather.model(home.index);
    const vs::WeatherTick tick = model->at(universe.tick());
    const auto n = static_cast<std::int64_t>(f->local.size);
    const auto mean_at = [&](std::int64_t i, std::int64_t j) {
        i = std::clamp<std::int64_t>(i, 0, n - 1);
        j = std::clamp<std::int64_t>(j, 0, n - 1);
        double cover = 0.0;
        double rain = 0.0;
        for (int k = 0; k < 9; ++k) {
            const double su = ((static_cast<double>(i) + (k % 3 + 0.5) / 3.0) / static_cast<double>(n) - 0.5) *
                              f->local.extent_m / home.radius;
            const double sv = ((static_cast<double>(j) + (k / 3 + 0.5) / 3.0) / static_cast<double>(n) - 0.5) *
                              f->local.extent_m / home.radius;
            const math::dvec3 d = math::normalize(f->local.center + f->local.e1 * su + f->local.e2 * sv);
            const vs::WeatherSample w = model->sample(tick, vs::cloud_weather_place(tick, d) * home.radius, 10.0);
            cover += w.cloud_cover / 9.0;
            rain += vr::cloud_rain(static_cast<float>(w.precipitation)) / 9.0;
        }
        return std::pair{cover, rain};
    };
    std::size_t raining = 0;
    std::size_t clear = 0;
    for (std::int64_t j = 0; j < n; j += 13) {
        for (std::int64_t i = 0; i < n; i += 13) {
            double cover = 0.0;
            double rain = 0.0;
            for (std::int64_t dj = -1; dj <= 1; ++dj) {
                for (std::int64_t di = -1; di <= 1; ++di) {
                    const double w = static_cast<double>((2 - std::abs(di)) * (2 - std::abs(dj))) / 16.0;
                    const auto [c, r] = mean_at(i + di, j + dj);
                    cover += c * w;
                    rain += r * w;
                }
            }
            const vr::CloudColumn& c = (*f->local.columns)[static_cast<std::size_t>(j * n + i)];
            CHECK(c.cover == doctest::Approx(cover).epsilon(2e-3));  // a tick or two apart
            CHECK(c.rain == doctest::Approx(rain).epsilon(2e-3));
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

TEST_CASE("[clouds.AC8] the weather's systems wind the clouds' weather into spirals") {
    vs::WeatherTick w;
    vs::PressureSystem low;
    low.kind = vs::PressureKind::low;
    low.center = math::normalize(math::dvec3(0.0, 0.8, 0.6));  // northern hemisphere
    low.radius = 0.3;
    low.intensity = 1.0;
    low.sense = 1.0;
    w.systems.push_back(low);
    // Outside every system: where it is.
    const math::dvec3 far = math::normalize(math::dvec3(0.0, -0.5, 1.0));
    CHECK(math::length(vs::cloud_weather_place(w, far) - far) < 1e-12);
    // Inside: on the sphere, turned about the center, more near the center than near the rim.
    const math::dvec3 east = math::normalize(math::cross(math::dvec3(0.0, 1.0, 0.0), low.center));
    const auto turned = [&](double r) {
        const math::dvec3 p = math::normalize(low.center + east * r);
        const math::dvec3 s = vs::cloud_weather_place(w, p);
        CHECK(math::length(s) == doctest::Approx(1.0));
        // The angle about the center, signed counterclockwise seen from above it.
        const math::dvec3 a = p - low.center * math::dot(p, low.center);
        const math::dvec3 b = s - low.center * math::dot(s, low.center);
        return std::atan2(math::dot(math::cross(a, b), low.center), math::dot(a, b));
    };
    const double inner = turned(0.05);
    const double outer = turned(0.25);
    // A northern low turns counterclockwise: the weather a place shows comes from clockwise of it.
    CHECK(inner < 0.0);
    CHECK(std::abs(inner) > std::abs(outer));
    CHECK(std::abs(turned(0.35)) < 1e-12);  // past the rim (the chord to it is 0.33)
    // A tropical cyclone winds tighter than a low.
    w.systems.front().kind = vs::PressureKind::tropical;
    CHECK(std::abs(turned(0.05)) > std::abs(inner));
    // In the south the sense flips.
    w.systems.front().kind = vs::PressureKind::low;
    w.systems.front().center = math::normalize(math::dvec3(0.0, -0.8, 0.6));
    low.center = w.systems.front().center;
    const math::dvec3 east_s = math::normalize(math::cross(math::dvec3(0.0, 1.0, 0.0), low.center));
    const math::dvec3 p = math::normalize(low.center + east_s * 0.05);
    const math::dvec3 s = vs::cloud_weather_place(w, p);
    const math::dvec3 a = p - low.center * math::dot(p, low.center);
    const math::dvec3 b = s - low.center * math::dot(s, low.center);
    CHECK(std::atan2(math::dot(math::cross(a, b), low.center), math::dot(a, b)) > 0.0);
}

TEST_CASE("[clouds.AC9] rain and snow fall only under the clouds drawn raining") {
    CloudRun run;
    const auto& universe = run.engine->services().get<vs::UniverseWorld>();
    auto& weather = run.engine->services().get<vs::Weather>();
    const vs::RealizedBody& home = universe.home();
    const double s_a = universe.system().scale.s_a;
    const std::int64_t tick = universe.tick();
    World& world = run.engine->world();
    // Places where something falls under the clouds.
    std::vector<math::dvec3> wet;
    for (int k = 0; k < 400 && wet.size() < 4; ++k) {
        const double lat = -1.2 + 2.4 * ((k * 37) % 400) / 400.0;
        const double lon = 6.283185307179586 * ((k * 91) % 400) / 400.0;
        const math::dvec3 d(std::cos(lat) * std::cos(lon), std::sin(lat), std::cos(lat) * std::sin(lon));
        const vs::WeatherSample s =
            vs::weather_under_clouds(world, weather, home.index, d * home.radius, 10.0, tick, s_a);
        if (s.precipitation_kind != vs::Precipitation::none) {
            wet.push_back(d);
        }
    }
    REQUIRE(!wet.empty());
    for (const math::dvec3& d : wet) {
        const vs::WeatherSample below =
            vs::weather_under_clouds(world, weather, home.index, d * home.radius, 10.0, tick, s_a);
        // It is the weather at the clouds' place.
        const vs::WeatherSample there = weather.sample(
            home.index, vs::cloud_weather_place(weather.at(home.index, tick), d) * home.radius, 10.0, tick);
        CHECK(below.precipitation == doctest::Approx(there.precipitation));
        // Above the drawn tops nothing falls.
        const double top = vs::cloud_drawn_top(below, s_a);
        CHECK(top > below.cloud_base);
        const vs::WeatherSample above =
            vs::weather_under_clouds(world, weather, home.index, d * home.radius, top + 100.0, tick, s_a);
        CHECK(above.precipitation_kind == vs::Precipitation::none);
    }
    // The Clouds component overrides: its precipitation replaces the rate; turned off, nothing falls.
    Entity clouds = world.entity("clouds_override").set(Clouds{.precipitation = 0.5f});
    const vs::WeatherSample set =
        vs::weather_under_clouds(world, weather, home.index, wet.front() * home.radius, 10.0, tick, s_a);
    CHECK(set.precipitation == doctest::Approx(-3.0 * std::log(0.5)));
    clouds.set(Clouds{.enabled = false});
    const vs::WeatherSample off =
        vs::weather_under_clouds(world, weather, home.index, wet.front() * home.radius, 10.0, tick, s_a);
    CHECK(off.precipitation_kind == vs::Precipitation::none);
    CHECK(off.precipitation == 0.0);
}
