// Weather on the ground (docs/specs/surface-weather/spec.md, VCH-187, ADR 0145): the state rain and snow leave, the
// look it gives, the components, the toolbox driving it from its weather, and the shading on the platform's GPU.

#include "slice.hpp"
#include "support/gpu_device.hpp"
#include "support/test_support.hpp"
#include "test_shaders.hpp"
#include "test_shaders_materials.hpp"

#include <veach/render/mesh_store.hpp>
#include <veach/render/renderer.hpp>
#include <veach/render/scene_renderer.hpp>
#include <veach/render/surface_weather.hpp>
#include <veach/space/lightning.hpp>
#include <veach/space/universe.hpp>
#include <veach/space/weather_override.hpp>

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace veach;
namespace vr = veach::render;
namespace vs = veach::space;

namespace {

constexpr double minute = 60.0;
constexpr double hour = 3600.0;

/// `seconds` of steady weather, a second at a time.
SurfaceWeatherState run(SurfaceWeatherState s, const SurfaceWeatherInput& in, double seconds) {
    for (double t = 0.0; t < seconds; t += 1.0) {
        s = step_surface_weather(s, in, 1.0);
    }
    return s;
}

}  // namespace

TEST_CASE("[surface_weather.AC1] rain wets the ground over minutes, fills puddles, and it dries over hours") {
    const SurfaceWeatherInput rain{.rain = 4.0f, .temperature = 15.0f};
    SurfaceWeatherState s = run({}, rain, 2.0 * minute);
    CHECK(s.wetness > 0.2f);
    CHECK(s.wetness < 0.4f);  // a couple of minutes: damp, not soaked
    CHECK(s.water_mm == 0.0f);
    s = run(s, rain, 8.0 * minute);
    CHECK(s.wetness == doctest::Approx(1.0f));  // soaked within about 7.5 minutes of 4 mm/h
    s = run(s, rain, 1.0 * hour);
    CHECK(s.water_mm > 1.5f);  // the puddles fill beyond the soaked surface
    // It stops: the puddles drain first, then the ground dries, faster when warm.
    const SurfaceWeatherInput dry_cool{.temperature = 5.0f};
    const SurfaceWeatherInput dry_warm{.temperature = 25.0f};
    const SurfaceWeatherState cool = run(s, dry_cool, 3.0 * hour);
    const SurfaceWeatherState warm = run(s, dry_warm, 3.0 * hour);
    CHECK(cool.water_mm < s.water_mm);
    CHECK(warm.water_mm < cool.water_mm);
    CHECK(run(s, dry_warm, 12.0 * hour).wetness == 0.0f);
    // One long step is the same as many short ones while nothing changes regime.
    const SurfaceWeatherState once = step_surface_weather({}, rain, 4.0 * minute);
    const SurfaceWeatherState often = run({}, rain, 4.0 * minute);
    CHECK(once.wetness == doctest::Approx(often.wetness).epsilon(0.01));
}

TEST_CASE(
    "[surface_weather.AC2] snow lies below freezing, melts above it into wet ground, and falls as rain when warm") {
    const SurfaceWeatherInput snowing{.snowfall = 2.0f, .temperature = -4.0f};
    SurfaceWeatherState s = run({}, snowing, 1.0 * hour);
    CHECK(s.snow_mm == doctest::Approx(2.0f).epsilon(0.01));
    CHECK(s.wetness == 0.0f);  // dry snow wets nothing
    CHECK(surface_weather_look(s).snow > 0.8f);
    CHECK(surface_weather_look(s).snow_depth_m == doctest::Approx(0.02f).epsilon(0.01));
    // A thaw: it melts at 0.2 mm/h per degree, the melt soaking the ground.
    const SurfaceWeatherState thaw = run(s, SurfaceWeatherInput{.temperature = 5.0f}, 1.0 * hour);
    CHECK(thaw.snow_mm == doctest::Approx(1.0f).epsilon(0.02));
    CHECK(thaw.wetness > 0.9f);
    // Snow falling on warm ground melts as it lands: it wets, nothing lies.
    const SurfaceWeatherState warm = run({}, SurfaceWeatherInput{.snowfall = 2.0f, .temperature = 6.0f}, 30.0 * minute);
    CHECK(warm.snow_mm == 0.0f);
    CHECK(warm.wetness > 0.9f);
}

TEST_CASE("[surface_weather.AC3] the look: dry and bare is nothing, the component forces it, off is nothing") {
    const SurfaceWeatherLook dry = surface_weather_look({});
    CHECK(dry.wetness == 0.0f);
    CHECK(dry.puddles == 0.0f);
    CHECK(dry.snow == 0.0f);
    CHECK(dry.rain == 0.0f);
    SurfaceWeatherState full;
    full.wetness = 1.0f;
    full.water_mm = 5.0f;
    full.rain = 8.0f;
    const SurfaceWeatherLook wet = surface_weather_look(full);
    CHECK(wet.puddles == 1.0f);
    CHECK(wet.rain == doctest::Approx(1.0f - std::exp(-2.0f)));

    World world;
    world.component<SurfaceWeather>();
    world.component<SurfaceWeatherState>();
    const vr::Extractor extract = vr::surface_weather_extractor();
    vr::RenderWorld out;
    extract(world, out);
    CHECK(out.get<vr::SurfaceWeatherFrame>() == nullptr);  // no component: nothing
    Entity e = world.entity("ground").set(SurfaceWeather{});
    extract(world, out);
    CHECK(out.get<vr::SurfaceWeatherFrame>() == nullptr);  // dry and bare: the shading skips it
    e.set(full);
    vr::RenderWorld wet_out;
    extract(world, wet_out);
    REQUIRE(wet_out.get<vr::SurfaceWeatherFrame>() != nullptr);
    CHECK(wet_out.get<vr::SurfaceWeatherFrame>()->look.wetness == 1.0f);
    e.set(SurfaceWeather{.snow = 0.5f});  // forced over the state
    vr::RenderWorld forced;
    extract(world, forced);
    REQUIRE(forced.get<vr::SurfaceWeatherFrame>() != nullptr);
    CHECK(forced.get<vr::SurfaceWeatherFrame>()->look.snow == 0.5f);
    CHECK(forced.get<vr::SurfaceWeatherFrame>()->look.wetness == 1.0f);
    e.set(SurfaceWeather{.enabled = false});
    vr::RenderWorld off;
    extract(world, off);
    CHECK(off.get<vr::SurfaceWeatherFrame>() == nullptr);
}

namespace {

/// The slice headless on the null RHI: the toolbox's weather drives the ground.
struct GroundRun {
    GroundRun() {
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
    [[nodiscard]] SurfaceWeatherState state() const {
        SurfaceWeatherState out;
        engine->world().each([&](const SurfaceWeatherState& s) { out = s; });
        return out;
    }
    test::LogCapture logs;
    std::unique_ptr<Engine> engine;
};

}  // namespace

TEST_CASE("[surface_weather.AC4] the toolbox drives the ground from its weather, forced rain wets it within seconds") {
    GroundRun run;
    const SurfaceWeatherState start = run.state();
    CHECK(start.started);  // set from the weather's recent history on the first step
    World& world = run.engine->world();
    world.entity("weather_override").set(vs::WeatherOverride{.condition = "heavy_rain", .fade = 0.5f});
    for (int i = 0; i < 360 && run.engine->frame(); ++i) {  // 6 s of fixed steps at 60x: 6 minutes of rain
    }
    const SurfaceWeatherState wet = run.state();
    CHECK(wet.rain > 5.0f);
    CHECK(wet.wetness > 0.8f);
    // Forced snow, then back to the natural weather: the snow lies while it is cold.
    world.entity("weather_override").set(vs::WeatherOverride{.condition = "snow", .fade = 0.5f});
    for (int i = 0; i < 600 && run.engine->frame(); ++i) {
    }
    CHECK(run.state().snow_mm > 0.1f);
    CHECK(run.state().temperature < 0.0f);
}

TEST_CASE("[clouds.AC16] storms strike around the camera, each stroke with its thunder's delay and loudness") {
    GroundRun run;
    World& world = run.engine->world();
    world.entity("weather_override").set(vs::WeatherOverride{.condition = "thunderstorm", .fade = 0.2f});
    world.entity("lightning").set(vs::StormLightning{.rate = 50.0, .radius = 8000.0, .ground_share = 0.5});
    for (int i = 0; i < 240 && run.engine->frame(); ++i) {
    }
    int strokes = 0;
    int heard = 0;
    world.each([&](const Lightning& l, const vs::Thunder& t) {
        ++strokes;
        CHECK(l.height_m > 0.0f);
        CHECK(t.distance_m < 80000.0);  // within the radius of the ground under the camera (in orbit, 64 km up)
        CHECK(t.delay_s == doctest::Approx(t.distance_m / 343.0));
        CHECK(t.loudness >= 0.0);
        CHECK(t.loudness <= 1.0);
        heard += t.heard ? 1 : 0;
    });
    MESSAGE(strokes, " strokes, ", heard, " heard");
    CHECK(strokes > 3);
    // Off: no new strokes; the old ones go once their thunder has passed (from orbit, minutes later).
    world.entity("lightning").set(vs::StormLightning{.enabled = false});
    for (int i = 0; i < 120 && run.engine->frame(); ++i) {
    }
    int left = 0;
    world.each([&](const vs::Thunder&) { ++left; });
    CHECK(left <= strokes);
}

namespace {

/// A unit cube centered on the origin, flat-shaded, one material slot.
vr::MeshData cube() {
    vr::MeshData data;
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

/// A rough grey ground under a physical sky and a sun, with a roof over part of it.
struct GroundScene {
    test::TempProject project{"surface-weather"};
    std::unique_ptr<rhi::Device> device;
    World world;
    AssetServer assets{world, project.path()};
    std::unique_ptr<vr::Renderer> renderer;
    Entity camera;
    Entity weather;
    AssetId grey;

    explicit GroundScene(std::unique_ptr<rhi::Device> d) : device(std::move(d)) {
        world.import<CoreModule>();
        world.component<Camera>();
        world.component<RuntimeMeshInstance>();
        world.component<DirectionalLight>();
        world.component<Sky>();
        world.component<AmbientOcclusion>();
        world.component<AntiAliasing>();
        world.component<SurfaceWeather>();
        world.component<SurfaceWeatherState>();
        renderer = std::make_unique<vr::Renderer>(*device);
        renderer->add_feature(std::make_unique<vr::SceneRenderer>(
            vr::SceneShaders{test_shaders::path_tracer(), test_shaders::realtime_visibility(),
                             test_shaders::realtime_shade_bins()},
            test_shaders::material_kinds, assets));
        vr::MeshStore& meshes = renderer->meshes();
        vr::MeshData data = cube();
        data.materials = {meshes.add_material(
            {.name = "soil", .base_color = {0.5f, 0.4f, 0.3f, 1.0f}, .metallic = 0.0f, .roughness = 0.9f})};
        grey = *meshes.add(data);
        camera = world.entity("camera").set(Camera{.fov_y = math::radians(60.0f), .near_plane = 0.1f, .ev100 = 14.0f});
        camera.set(AntiAliasing{.temporal = false});
        place("ground", {0.0, -0.5, 0.0}, {400.0f, 1.0f, 400.0f});
        place("roof", {3.0, 4.1, -12.0}, {6.0f, 0.2f, 8.0f});  // over x 0..6
        // The slab is drawn as the ground (as terrain chunks are): snow settles on the ground, plants and rocks, never
        // on other meshes such as characters and craft (VCH-224).
        const std::uint64_t ground = world.lookup("ground").id();
        renderer->add_extractor("ground", [ground](const World&, vr::RenderWorld& out) {
            for (vr::MeshDraw& draw : out.meshes) {
                draw.ground = draw.ground || draw.entity == ground;
            }
        });
        world.entity("sky").set(Sky{.mode = SkyMode::physical, .time_of_day = 11.0f, .aerial_perspective = false});
        weather = world.entity("weather");
        const math::vec3 eye(0.0f, 3.0f, 0.0f);
        const math::vec3 f = math::normalize(math::vec3(0.0f, 0.5f, -12.0f) - eye);
        const math::vec3 r = math::normalize(math::cross(f, math::vec3(0.0f, 1.0f, 0.0f)));
        camera.set(
            Transform{math::dvec3(eye), math::quat_cast(math::mat3(r, math::cross(r, f), -f)), math::vec3(1.0f)});
    }
    void place(const char* name, math::dvec3 at, math::vec3 scale) {
        world.entity(name).set(Transform{at, math::quat(1.0f, 0.0f, 0.0f, 0.0f), scale}).set(RuntimeMeshInstance{grey});
    }
    vr::Image capture(const SurfaceWeather& w) {
        weather.set(w);
        vr::Image out;
        renderer->request_capture([&](Result<vr::Image> image) {
            REQUIRE(image.has_value());
            out = std::move(*image);
        });
        propagate_transforms(world);
        renderer->extract(world);
        renderer->render();
        return out;
    }
    /// Mean luminance-ish (green, 0..1) of the pixels around where `p` lands.
    float mean_at(const vr::Image& image, math::vec3 p, int radius = 4) {
        const math::mat4& vp = renderer->render_world().views.front().view_projection;
        const math::vec4 clip = vp * math::vec4(p - math::vec3(renderer->render_world().space.origin), 1.0f);
        const int cx = static_cast<int>((0.5f + 0.5f * clip.x / clip.w) * static_cast<float>(image.width));
        const int cy = static_cast<int>((0.5f - 0.5f * clip.y / clip.w) * static_cast<float>(image.height));
        float sum = 0.0f;
        int n = 0;
        for (int y = cy - radius; y <= cy + radius; ++y) {
            for (int x = cx - radius; x <= cx + radius; ++x) {
                REQUIRE(x >= 0);
                REQUIRE(y >= 0);
                REQUIRE(x < static_cast<int>(image.width));
                REQUIRE(y < static_cast<int>(image.height));
                sum +=
                    static_cast<float>(
                        image.rgba[(static_cast<std::size_t>(y) * image.width + static_cast<std::size_t>(x)) * 4 + 1]) /
                    255.0f;
                ++n;
            }
        }
        return sum / static_cast<float>(n);
    }
};

}  // namespace

TEST_CASE("[surface_weather.AC5] wet ground darkens and snow whitens it in the open, not under a roof" *
          doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    GroundScene f(std::move(device));
    const math::vec3 open(-3.0f, 0.0f, -10.0f);
    const math::vec3 covered(3.0f, 0.0f, -11.0f);
    const vr::Image dry = f.capture(SurfaceWeather{.enabled = false});
    const vr::Image wet = f.capture(SurfaceWeather{.wetness = 1.0f, .puddles = 0.0f});
    const vr::Image snow = f.capture(SurfaceWeather{.snow = 1.0f});
    CHECK(f.mean_at(wet, open) < 0.85f * f.mean_at(dry, open));
    CHECK(f.mean_at(snow, open) > 1.1f * f.mean_at(dry, open));  // display-encoded: AgX compresses the doubled albedo
    // Under the roof, the ground stays as it was.
    CHECK(f.mean_at(wet, covered) == doctest::Approx(f.mean_at(dry, covered)).epsilon(0.05));
    CHECK(f.mean_at(snow, covered) == doctest::Approx(f.mean_at(dry, covered)).epsilon(0.05));
}
