// Volumetric clouds (docs/specs/clouds/spec.md, VCH-186): what the renderer reads from the weather, how the shapes
// drift, where the shadow map lies, and that the toolbox's clouds are the canonical weather's.

#include "slice.hpp"
#include "support/test_support.hpp"

#include <veach/render/clouds.hpp>
#include <veach/render/renderer.hpp>
#include <veach/space/clouds.hpp>
#include <veach/space/sun.hpp>
#include <veach/space/universe.hpp>
#include <veach/space/weather_module.hpp>
#include <veach/space/weather_override.hpp>
#include <veach/space/weather_particles.hpp>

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
    // A focused square: the warp and its inverse agree, the edges stay put, and the texels at the center are
    // 1 + focus times finer than even ones, those at the rim as much coarser.
    for (const double x : {-1.0, -0.6, -0.05, 0.0, 0.2, 0.9, 1.0}) {
        CHECK(vr::cloud_square_unwarp(vr::cloud_square_warp(x, 5.0), 5.0) == doctest::Approx(x).epsilon(1e-12));
    }
    CHECK(vr::cloud_square_warp(1.0, 5.0) == doctest::Approx(1.0));
    CHECK((vr::cloud_square_warp(1e-6, 5.0) / 1e-6) == doctest::Approx(6.0).epsilon(1e-4));
    CHECK(((1.0 - vr::cloud_square_warp(1.0 - 1e-6, 5.0)) / 1e-6) == doctest::Approx(1.0 / 6.0).epsilon(1e-3));
    vr::CloudWeatherMap focused{.size = 128, .faces = 1, .extent_m = 128000.0, .focus = 5.0};
    const double center_texel = math::length(vr::cloud_square_direction(focused, 1.0e6, 64, 64) -
                                             vr::cloud_square_direction(focused, 1.0e6, 63, 64)) *
                                1.0e6;
    CHECK(center_texel == doctest::Approx(1000.0 / 6.0).epsilon(0.02));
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
    // 2 x 2 to 6 x 6 samples (more where texels are wider) spread evenly over the texel of the focused square (its
    // texels crowd toward the camera), smoothed with its neighbors
    // (1 2 1 binomial), at the universe's tick (the map was built a frame or two earlier: the weather moved by a tick).
    REQUIRE(f->local.focus > 0.0);
    const auto model = weather.model(home.index);
    const vs::WeatherTick tick = model->at(universe.tick());
    const auto n = static_cast<std::int64_t>(f->local.size);
    const double half = 0.5 * f->local.extent_m / home.radius;
    const vs::CloudLocalSamples samples =
        vs::cloud_local_samples(f->local.center, f->local.e1, f->local.e2, f->local.extent_m, home.radius);
    REQUIRE(samples.starts.size() == std::size_t{f->local.size} * f->local.size + 1);
    CHECK(vs::cloud_local_samples_across(f->local.size / 2) == 2);  // fine texels over the camera
    CHECK(vs::cloud_local_samples_across(0) == 6);                  // wide ones at the rim
    const auto mean_at = [&](std::int64_t i, std::int64_t j) {
        i = std::clamp<std::int64_t>(i, 0, n - 1);
        j = std::clamp<std::int64_t>(j, 0, n - 1);
        const std::size_t texel = static_cast<std::size_t>(j * n + i);
        const std::uint32_t first = samples.starts[texel];
        const std::uint32_t count = samples.starts[texel + 1] - first;
        double cover = 0.0;
        double rain = 0.0;
        for (std::uint32_t k = 0; k < count; ++k) {
            const math::dvec3 d = samples.directions[first + k];
            // On the focused square: the sample lies inside its texel.
            const double x = math::dot(d, f->local.e1) / math::dot(d, f->local.center) / half;
            const double u = (vr::cloud_square_warp(x, f->local.focus) + 1.0) * 0.5 * static_cast<double>(n);
            CHECK(u >= static_cast<double>(i) - 1e-6);
            CHECK(u <= static_cast<double>(i + 1) + 1e-6);
            const vs::WeatherSample w = model->sample(tick, vs::cloud_weather_place(tick, d) * home.radius, 10.0);
            cover += w.cloud_cover / static_cast<double>(count);
            rain += vr::cloud_rain(static_cast<float>(w.precipitation)) / static_cast<double>(count);
        }
        return std::pair{cover, rain};
    };
    std::size_t raining = 0;
    std::size_t clear = 0;
    for (std::int64_t j = 0; j < n; j += 21) {
        for (std::int64_t i = 0; i < n; i += 21) {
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
                // Showers fall from scattered convective cells too: a wide texel holds them among clear sky.
                CHECK(c.cover > 0.5f * c.rain);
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

TEST_CASE("[clouds.AC10] where it rains the sky drawn over it is closed: a storm overhead, not towers in a blue sky") {
    vs::WeatherSample w;
    w.cloud_cover = 0.68;  // a thunderstorm cell of the canonical weather: 0.8 of its convection
    w.cloud_type = 0.85;
    w.precipitation = 10.0;
    CHECK(vs::cloud_drawn_cover(w) == doctest::Approx(1.0));
    w.precipitation = 0.1;  // a trace: the weather's own cover
    CHECK(vs::cloud_drawn_cover(w) == doctest::Approx(0.68));
    w.precipitation = 1.5;  // closing
    CHECK(vs::cloud_drawn_cover(w) > 0.75);
    CHECK(vs::cloud_drawn_cover(w) < 1.0);
    w.cloud_cover = 0.0;
    w.precipitation = 0.0;
    CHECK(vs::cloud_drawn_cover(w) == 0.0);  // clear stays clear

    // The slice's storm bookmark: the local map's texel over the camera holds the storm (raining hard enough for the
    // renderer's deck to close, cumulonimbus), as the weather at the camera does, not the cumulus around it.
    const std::vector<std::string> args{"--project", std::string(VEACH_SOURCE_DIR) + "/apps/slice", "--headless",
                                        "--script", "scripts/slice_storm.luau"};
    const std::vector<std::string_view> views(args.begin(), args.end());
    auto config = resolve_config({.name = "t", .default_project = {}}, views);
    REQUIRE(config.has_value());
    config->log_to_console = false;
    test::LogCapture logs;
    Engine engine(std::move(*config));
    slice::import_modules(engine);
    REQUIRE(engine.init().has_value());
    REQUIRE(engine.start().has_value());
    for (int k = 0; k < 3; ++k) {
        REQUIRE(engine.frame());
    }
    auto* renderer = engine.services().find<vr::Renderer>();
    if (renderer == nullptr) {
        MESSAGE("no renderer on this configuration");
        return;
    }
    const vr::CloudFrame* f = renderer->render_world().get<vr::CloudFrame>();
    REQUIRE(f != nullptr);
    REQUIRE(f->local.size > 0);
    const auto& universe = engine.services().get<vs::UniverseWorld>();
    auto& weather = engine.services().get<vs::Weather>();
    const math::dvec3 up = math::normalize(f->camera_body);
    const vs::WeatherSample here =
        vs::weather_under_clouds(engine.world(), weather, universe.home().index, up * universe.home().radius, 2.0,
                                 universe.tick(), universe.system().scale.s_a);
    REQUIRE(here.precipitation > 4.0);
    // The texel nearest the camera's footpoint (the map's center).
    const std::size_t mid = f->local.size / 2;
    const vr::CloudColumn& c = (*f->local.columns)[mid * f->local.size + mid];
    MESSAGE(std::format("over the storm: cover {:.2f} kind {:.2f} rain {:.2f}; at the camera {:.1f} mm/h", c.cover,
                        c.kind, c.rain, here.precipitation));
    CHECK(c.cover > 0.5f);
    CHECK(c.kind > 0.8f);
    CHECK(c.rain > 0.6f);  // above 0.63 the deck under the towers is closed (clouds.slang's rain_closure)
    engine.shutdown();
}

TEST_CASE("[clouds.AC11] forced weather draws over the maps: a WeatherOverride becomes a CloudForcing region") {
    CloudRun run;
    auto* renderer = run.engine->services().find<vr::Renderer>();
    if (renderer == nullptr) {
        MESSAGE("no renderer on this configuration");
        return;
    }
    World& world = run.engine->world();
    const vr::CloudFrame* before = renderer->render_world().get<vr::CloudFrame>();
    REQUIRE(before != nullptr);
    CHECK(before->forced.empty());
    world.entity("overcast")
        .set(vs::WeatherOverride{
            .condition = "overcast", .latitude = 30.0, .longitude = 10.0, .radius = 50000.0, .fade = 0.05f});
    for (int k = 0; k < 6; ++k) {
        REQUIRE(run.engine->frame());
    }
    const vr::CloudFrame* f = renderer->render_world().get<vr::CloudFrame>();
    REQUIRE(f != nullptr);
    REQUIRE(f->forced.size() == 1);
    const vr::CloudForcing& r = f->forced.front();
    CHECK(r.weight == 1.0f);
    CHECK(r.column.cover == doctest::Approx(1.0f));
    CHECK(r.column.kind < 0.3f);  // a closed deck: stratus
    CHECK(r.column.top_m > r.column.base_m);
    CHECK(r.radius_m == 50000.0);
    CHECK(r.edge_m == doctest::Approx(12500.0));
    CHECK(math::length(r.center - vs::local_frame(30.0 * 0.017453292519943295, 10.0 * 0.017453292519943295).up) <
          1e-12);
    // Rain and snow under it follow: a forced storm rains where the canonical weather is dry.
    world.entity("overcast").set(vs::WeatherOverride{.condition = "thunderstorm", .fade = 0.05f});
    for (int k = 0; k < 6; ++k) {
        REQUIRE(run.engine->frame());
    }
    const auto& universe = run.engine->services().get<vs::UniverseWorld>();
    auto& weather = run.engine->services().get<vs::Weather>();
    const vs::WeatherSample s = vs::weather_under_clouds(world, weather, universe.home().index,
                                                         vs::local_frame(0.3, 2.0).up * universe.home().radius, 2.0,
                                                         universe.tick(), universe.system().scale.s_a);
    CHECK(s.precipitation_kind != vs::Precipitation::none);
    CHECK(s.precipitation > 10.0);
}

TEST_CASE("[particles.AC11] rain and snow streak along their fall in the world, whatever the camera does") {
    // The slice's weather emitter on its camera, made to rain, then to snow: the look counts none of the camera's
    // motion (a chase camera swung around the craft turned the streaks sideways, the 2026-11-30 playtest).
    CloudRun run;
    World& world = run.engine->world();
    int found = 0;
    for (const char* kind : {"rain", "snow"}) {
        world.each([&](Entity e, vs::WeatherParticles& w) {
            w.override_mm_h = 6.0;
            w.override_kind = kind;
            e.modified<vs::WeatherParticles>();
        });
        REQUIRE(run.engine->frame());
        REQUIRE(run.engine->frame());
        world.each([&](Entity e, const vs::WeatherParticles& w) {
            REQUIRE(e.has<ParticleLook>());
            CHECK(w.kind == kind);
            CHECK(e.get<ParticleLook>().camera_motion == 0.0f);
            ++found;
        });
    }
    CHECK(found >= 2);
    // Every other look keeps the camera's motion by default (speed lines, sparks).
    CHECK(ParticleLook{}.camera_motion == 1.0f);
}
