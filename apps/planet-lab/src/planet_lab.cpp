// The planet lab (planet_lab.hpp): switches, the camera, the sun held at an hour, live rebuilds.

#include "planet_lab.hpp"
#include "planet_lab_shaders.hpp"
#include "planet_lab_shaders_materials.hpp"
#include "weather_overlay.hpp"

#include <veach/core/dmath.hpp>
#include <veach/core/env.hpp>
#include <veach/physics/module.hpp>
#include <veach/render/scene_renderer.hpp>
#include <veach/space/biome_module.hpp>
#include <veach/space/clock.hpp>
#include <veach/space/mcp_tools.hpp>
#include <veach/space/orrery.hpp>
#include <veach/space/universe.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <sstream>

namespace planet_lab {

namespace {

namespace vs = veach::space;
namespace math = veach::math;
using math::dvec3;
namespace dmath = veach::dmath;

constexpr double pi = 3.141592653589793238462643383279502884;
constexpr double deg = pi / 180.0;
constexpr double step_s = 1.0 / 60.0;

dvec3 unit(const dvec3& v) {
    return v / std::sqrt(math::dot(v, v));
}

/// UniverseWorld::local_sun's convention: latitude from +Y, longitude atan2(-z, x).
dvec3 up_at(double lat_deg, double lon_deg) {
    const double lat = lat_deg * deg, lon = lon_deg * deg;
    return {dmath::cos(lat) * dmath::cos(lon), dmath::sin(lat), -dmath::cos(lat) * dmath::sin(lon)};
}
dvec3 north_at(double lat_deg, double lon_deg) {
    const double lat = lat_deg * deg, lon = lon_deg * deg;
    return {-dmath::sin(lat) * dmath::cos(lon), dmath::cos(lat), dmath::sin(lat) * dmath::sin(lon)};
}
dvec3 east_at(double lon_deg) {
    const double lon = lon_deg * deg;
    return {-dmath::sin(lon), 0.0, -dmath::cos(lon)};
}

std::set<std::string, std::less<>> split(const std::string& text) {
    std::set<std::string, std::less<>> out;
    std::string word;
    for (const char c : text + ",") {
        if (c == ',' || c == ' ' || c == ';' || c == '\n') {
            if (!word.empty()) {
                out.insert(word);
            }
            word.clear();
        } else {
            word += c;
        }
    }
    return out;
}

std::string join(const std::set<std::string, std::less<>>& words) {
    std::string out;
    for (const std::string& w : words) {
        out += (out.empty() ? "" : ",") + w;
    }
    return out;
}

void toggle(std::string& list, const std::string& id) {
    auto words = split(list);
    if (!words.erase(id)) {
        words.insert(id);
    }
    list = join(words);
}

template <class T>
veach::Entity first_with(veach::World& world) {
    veach::Entity found;
    world.each([&](veach::Entity e, const T&) {
        if (!found.is_valid() || e.id() < found.id()) {
            found = e;
        }
    });
    return found;
}

struct Lab {
    veach::Entity camera;
    WeatherOverlay overlay;
    std::string applied;  ///< the switches the terrain was last built with
    std::uint64_t generation = 0;
    std::string error;
    std::int64_t rebuilds = 0;
    double ground = 0.0;  ///< under the camera, smoothed
    double sea = 0.0;     ///< the sea's surface under the camera, above the radius (0: none)

    /// Every feature of the type and its biomes, enabled in the data, in lowering order.
    static std::vector<std::string> all_features(const vs::BiomeCatalog& c, const vs::PlanetTypeSpec& t) {
        std::vector<std::string> out;
        for (const vs::FeatureSpec& f : t.features) {
            out.push_back(t.id + "/" + f.id);
        }
        for (const std::string& id : t.biomes) {
            if (const vs::BiomeSpec* b = c.biome(id)) {
                for (const vs::FeatureSpec& f : b->features) {
                    out.push_back(b->id + "/" + f.id);
                }
            }
        }
        for (const vs::FeatureSpec& f : t.finish) {
            out.push_back(t.id + "/" + f.id);
        }
        return out;
    }

    void controls(veach::World& world, PlanetLab& lab, PlanetCamera& cam, const vs::UniverseWorld& u) {
        const auto down = [&](std::string_view a) {
            return veach::action_down(world, a);
        };
        const double alt = std::max(cam.altitude, 2.0);
        const double speed = std::clamp(alt * 0.8, 5.0, 2.0e6) * step_s;  // m per step
        const double radius = u.home().radius;
        double fwd = (down("lab_forward") ? 1.0 : 0.0) - (down("lab_back") ? 1.0 : 0.0);
        double side = (down("lab_right") ? 1.0 : 0.0) - (down("lab_left") ? 1.0 : 0.0);
        if (fwd != 0.0 || side != 0.0) {
            const double h = cam.heading * deg;
            const double north = (fwd * dmath::cos(h) - side * dmath::sin(h)) * speed / radius / deg;
            const double east = (fwd * dmath::sin(h) + side * dmath::cos(h)) * speed / radius / deg;
            cam.latitude = std::clamp(cam.latitude + north, -89.5, 89.5);
            cam.longitude += east / std::max(dmath::cos(cam.latitude * deg), 0.05);
            cam.longitude = cam.longitude > 180.0 ? cam.longitude - 360.0 : cam.longitude;
            cam.longitude = cam.longitude < -180.0 ? cam.longitude + 360.0 : cam.longitude;
        }
        if (down("lab_up")) {
            cam.altitude = std::min(cam.altitude * 1.03 + 0.5, 4.0 * radius);
        }
        if (down("lab_down")) {
            cam.altitude = std::max(cam.altitude / 1.03 - 0.5, 1.5);
        }
        cam.heading += ((down("lab_turn_right") ? 1.0 : 0.0) - (down("lab_turn_left") ? 1.0 : 0.0)) * 1.5;
        cam.pitch = std::clamp(
            cam.pitch + ((down("lab_pitch_up") ? 1.0 : 0.0) - (down("lab_pitch_down") ? 1.0 : 0.0)) * 1.0, -90.0, 45.0);
        if (veach::action_pressed(world, "lab_weather")) {
            lab.weather = next_weather_mode(lab.weather);
            veach::log::info("planet-lab", "weather overlay: {}", lab.weather.empty() ? "off" : lab.weather);
        }
        if (veach::action_pressed(world, "lab_weather_back")) {
            lab.weather_hours -= 6.0;
        }
        if (veach::action_pressed(world, "lab_weather_ahead")) {
            lab.weather_hours += 6.0;
        }
        if (veach::action_pressed(world, "lab_orbit")) {
            cam.altitude = 2.2 * radius;
            cam.pitch = -90.0;
        }
        // 1-9: the type's biomes in blend order; F1-F9: its features.
        const auto planet = u.planet(u.home().index);
        const auto* biomes = veach::services(world).find<vs::Biomes>();
        if (planet == nullptr || biomes == nullptr || biomes->catalog() == nullptr) {
            return;
        }
        const vs::PlanetTypeSpec* type = biomes->catalog()->planet_type(planet->type().id);
        if (type == nullptr) {
            return;
        }
        std::vector<const vs::BiomeSpec*> order;
        for (const std::string& id : type->biomes) {
            if (const vs::BiomeSpec* b = biomes->catalog()->biome(id)) {
                order.push_back(b);
            }
        }
        std::stable_sort(order.begin(), order.end(), [](const vs::BiomeSpec* a, const vs::BiomeSpec* b) {
            return a->envelope.priority != b->envelope.priority ? a->envelope.priority < b->envelope.priority
                                                                : a->id < b->id;
        });
        const std::vector<std::string> features = all_features(*biomes->catalog(), *type);
        for (std::size_t i = 0; i < 9; ++i) {
            if (i < order.size() && veach::action_pressed(world, std::format("lab_biome_{}", i + 1))) {
                toggle(lab.disabled_biomes, order[i]->id);
                veach::log::info("planet-lab", "biome {} {}", order[i]->id,
                                 split(lab.disabled_biomes).contains(order[i]->id) ? "off" : "on");
            }
            if (i < features.size() && veach::action_pressed(world, std::format("lab_feature_{}", i + 1))) {
                toggle(lab.disabled_features, features[i]);
                veach::log::info("planet-lab", "feature {} {}", features[i],
                                 split(lab.disabled_features).contains(features[i]) ? "off" : "on");
            }
        }
    }

    void rebuild(veach::World& world, const PlanetLab& lab, vs::UniverseWorld& u) {
        const auto* biomes = veach::services(world).find<vs::Biomes>();
        const std::uint64_t now = biomes != nullptr ? biomes->generation() : 0;
        const std::string key = std::format("{}|{}|{}", lab.planet_type, lab.disabled_biomes, lab.disabled_features);
        if (applied.empty()) {
            applied = "||";  // the universe built it with no switches, from this catalog
            generation = now;
        }
        if (key == applied && (!lab.live || now == generation)) {
            return;
        }
        applied = key;
        generation = now;
        const vs::TerrainOptions* built = u.terrain_options(u.home().index);
        vs::TerrainOptions options{
            .disabled_biomes = split(lab.disabled_biomes),
            .disabled_features = split(lab.disabled_features),
            .planet_type = lab.planet_type.empty() && built != nullptr ? built->planet_type : lab.planet_type};
        if (auto ok = u.rebuild_terrain(world, u.home().index, options); !ok) {
            error = ok.error().message;
            veach::log::error("planet-lab", ok.error());
            return;
        }
        error.clear();
        ++rebuilds;
        veach::log::info("planet-lab", "rebuilt {} ({} rebuilds): terrain hash {:016x}", u.home().name, rebuilds,
                         u.planet(u.home().index) ? u.planet(u.home().index)->terrain_hash() : 0);
    }

    /// Holds the sun at `hour` local solar time over the camera: the clock is set so the next step's poses have it.
    static void hold_sun(veach::World& world, const PlanetLab& lab, const PlanetCamera& cam, vs::UniverseWorld& u) {
        if (lab.hour < 0.0) {
            return;
        }
        veach::Entity universe = first_with<vs::Universe>(world);
        if (!universe.is_valid() || universe.try_get<vs::UniverseClock>() == nullptr) {
            return;
        }
        const vs::RealizedBody& home = u.home();
        const dvec3 p = up_at(cam.latitude, cam.longitude) * home.radius;
        const double day = vs::seconds_from_period_q(u.system().orbits.node(home.node).spin.period_q);
        std::int64_t tick = universe.get<vs::UniverseClock>().tick;
        for (int i = 0; i < 3; ++i) {
            const double now = u.local_sun(home.index, p, tick).local_solar_time;
            double delta = lab.hour - now;
            delta -= 24.0 * std::round(delta / 24.0);
            tick += static_cast<std::int64_t>(std::llround(delta / 24.0 * day * 60.0));
        }
        if (tick < 1) {
            tick += static_cast<std::int64_t>(std::llround(day * 60.0));
        }
        universe.get_mut<vs::UniverseClock>().tick = tick - 1;  // UniversePoses steps it to `tick`
    }

    void place_camera(veach::World& world, const PlanetCamera& cam, const vs::UniverseWorld& u) {
        const vs::RealizedBody& home = u.home();
        veach::Entity frame = u.fixed_frame(home.index);
        if (!camera.is_valid()) {
            camera = world.entity("lab_camera").child_of(frame).set(veach::Camera{.near_plane = 0.3f, .active = true});
            if (veach::services(world).find<veach::render::Renderer>() != nullptr) {
                camera.add<veach::TerrainViewer>();
            }
        }
        const dvec3 up = up_at(cam.latitude, cam.longitude);
        const auto planet = u.planet(home.index);
        double ground_m = 0.0;
        if (planet != nullptr) {
            const vs::TerrainPoint below = planet->query(up * home.radius);
            ground_m = planet->query(up * (home.radius + below.height_m)).height_m;
        } else if (const auto density = u.density(home.index)) {
            ground_m = vs::surface_radius(*density, up) - home.radius;
        }
        ground = ground_m;
        // Over a sea, above its still level (the tide; the waves move under a steady camera, ADR 0110).
        sea = 0.0;
        if (const auto ocean = u.ocean(home.index)) {
            const std::int64_t tick = u.tick();
            if (const auto h = ocean->height_at(up * home.radius, tick)) {
                sea = ocean->desc().radius_m - home.radius + *h;
                ground_m = std::max(ground_m, ocean->desc().radius_m - home.radius + ocean->tide_at(up, tick));
            }
        }
        const double h = cam.heading * deg, p = cam.pitch * deg;
        const dvec3 forward =
            north_at(cam.latitude, cam.longitude) * dmath::cos(h) + east_at(cam.longitude) * dmath::sin(h);
        const dvec3 look = forward * dmath::cos(p) + up * dmath::sin(p);
        const dvec3 cam_up = up * dmath::cos(p) - forward * dmath::sin(p);
        const dvec3 eye = up * (home.radius + std::max(ground_m, 0.0) + cam.altitude);
        const dvec3 z = -unit(look);
        const dvec3 x = unit(math::cross(cam_up, z));
        const dvec3 y = math::cross(z, x);
        camera.set(veach::Transform{.translation = eye,
                                    .rotation = math::quat(math::normalize(math::quat_cast(math::dmat3(x, y, z))))});
    }

    /// The tick of the weather shown: the universe's, plus the lab's offset.
    static std::int64_t weather_tick(const PlanetLab& lab, const vs::UniverseWorld& u) {
        const auto offset = static_cast<std::int64_t>(std::llround(lab.weather_hours * 3600.0 * 60.0));
        return std::clamp<std::int64_t>(u.tick() + offset, 0, vs::tick_limit - 1);
    }

    void publish(veach::World& world, veach::Entity at, const PlanetLab& lab, const PlanetCamera& cam,
                 const vs::UniverseWorld& u) {
        PlanetLabReadout r;
        if (auto* weather = veach::services(world).find<vs::Weather>()) {
            const std::int64_t tick = weather_tick(lab, u);
            const dvec3 up = up_at(cam.latitude, cam.longitude);
            const vs::WeatherSample s =
                weather->sample(u.home().index, up * (u.home().radius + ground + 10.0), 10.0, tick);
            r.weather = std::string(vs::condition(s));
            r.wind = std::sqrt(math::dot(s.wind_10m, s.wind_10m));
            r.precipitation = s.precipitation;
            r.weather_tick = std::to_string(tick);
        }
        const auto* biomes = veach::services(world).find<vs::Biomes>();
        r.generation = biomes != nullptr ? static_cast<std::int64_t>(biomes->generation()) : 0;
        r.error = error.empty() && biomes != nullptr && biomes->error() ? biomes->error()->message : error;
        r.rebuilds = rebuilds;
        r.ground_m = ground;
        r.sea_m = sea;
        if (const auto planet = u.planet(u.home().index)) {
            const vs::TerrainPoint p = planet->query(up_at(cam.latitude, cam.longitude) * (u.home().radius + ground));
            r.planet_type = planet->type().id;
            r.biome = p.biome;
            r.temperature_c = p.temperature_c;
            r.moisture = p.moisture;
            r.terrain_hash = std::format("{:016x}", planet->terrain_hash());
            for (const vs::TerrainPoint::Contribution& c : p.features) {
                if (std::fabs(c.meters) > std::fabs(r.feature_m) && !c.feature.ends_with("/continents") &&
                    !c.feature.ends_with("/basins") && !c.feature.ends_with("/detail")) {
                    r.feature = c.feature;
                    r.feature_m = c.meters;
                }
            }
        }
        at.set(r);
    }
};

/// The lab's terrain layers: the slice's scans if they are there (terrain_layers.json, local-assets/), else the
/// toolbox's procedural ones.
void load_terrain_layers(veach::World& world) {
    veach::Services& registry = veach::services(world);
    const std::filesystem::path project = registry.get<veach::AssetServer>().root();
    std::ifstream in(project / "terrain_layers.json", std::ios::binary);
    if (!in) {
        return;
    }
    const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::filesystem::path local = veach::env("VEACH_LOCAL_ASSETS")
                                            .transform([](const std::string& p) { return std::filesystem::path(p); })
                                            .value_or(project / ".." / ".." / "local-assets");
    auto config = veach::read_terrain_library_config(json, local, vs::surface_layers());
    if (!config) {
        veach::log::error("planet-lab", config.error());
        return;
    }
    auto library = veach::load_terrain_library(config->layers, config->settings, registry.get<veach::JobSystem>());
    if (!library) {
        veach::log::error("planet-lab", library.error());
        return;
    }
    static std::shared_ptr<veach::TerrainLayers> held;
    held = std::make_shared<veach::TerrainLayers>(veach::TerrainLayers{*library});
    registry.provide<veach::TerrainLayers>(*held);
}

}  // namespace

PlanetLabModule::PlanetLabModule(veach::World& world) {
    world.module<PlanetLabModule>();
    world.component<PlanetLab>()
        .member(&PlanetLab::planet_type, "planet_type")
        .member(&PlanetLab::disabled_biomes, "disabled_biomes")
        .member(&PlanetLab::disabled_features, "disabled_features")
        .member(&PlanetLab::live, "live")
        .member(&PlanetLab::hour, "hour")
        .member(&PlanetLab::weather, "weather")
        .member(&PlanetLab::weather_hours, "weather_hours")
        .add<veach::Scriptable>();
    world.component<PlanetCamera>()
        .member(&PlanetCamera::latitude, "latitude")
        .member(&PlanetCamera::longitude, "longitude")
        .member(&PlanetCamera::altitude, "altitude")
        .member(&PlanetCamera::heading, "heading")
        .member(&PlanetCamera::pitch, "pitch")
        .add<veach::Scriptable>();
    world.component<PlanetLabReadout>()
        .member(&PlanetLabReadout::planet_type, "planet_type")
        .member(&PlanetLabReadout::biome, "biome")
        .member(&PlanetLabReadout::feature, "feature")
        .member(&PlanetLabReadout::feature_m, "feature_m")
        .member(&PlanetLabReadout::ground_m, "ground_m")
        .member(&PlanetLabReadout::sea_m, "sea_m")
        .member(&PlanetLabReadout::temperature_c, "temperature_c")
        .member(&PlanetLabReadout::moisture, "moisture")
        .member(&PlanetLabReadout::weather, "weather")
        .member(&PlanetLabReadout::wind, "wind")
        .member(&PlanetLabReadout::precipitation, "precipitation")
        .member(&PlanetLabReadout::weather_tick, "weather_tick")
        .member(&PlanetLabReadout::terrain_hash, "terrain_hash")
        .member(&PlanetLabReadout::generation, "generation")
        .member(&PlanetLabReadout::error, "error")
        .member(&PlanetLabReadout::rebuilds, "rebuilds")
        .add<veach::Scriptable>();

    using K = veach::Key;
    for (const auto& [name, key] : std::initializer_list<std::pair<std::string_view, K>>{{"lab_forward", K::w},
                                                                                         {"lab_back", K::s},
                                                                                         {"lab_left", K::a},
                                                                                         {"lab_right", K::d},
                                                                                         {"lab_turn_left", K::q},
                                                                                         {"lab_turn_right", K::e},
                                                                                         {"lab_up", K::r},
                                                                                         {"lab_down", K::f},
                                                                                         {"lab_pitch_up", K::up},
                                                                                         {"lab_pitch_down", K::down},
                                                                                         {"lab_orbit", K::o},
                                                                                         {"lab_weather", K::v},
                                                                                         {"lab_weather_back", K::n},
                                                                                         {"lab_weather_ahead", K::m}}) {
        veach::bind_action(world, name, key);
    }
    constexpr std::array<K, 9> digits{K::digit1, K::digit2, K::digit3, K::digit4, K::digit5,
                                      K::digit6, K::digit7, K::digit8, K::digit9};
    constexpr std::array<K, 9> fkeys{K::f1, K::f2, K::f3, K::f4, K::f5, K::f6, K::f7, K::f8, K::f9};
    for (std::size_t i = 0; i < 9; ++i) {
        veach::bind_action(world, std::format("lab_biome_{}", i + 1), digits.at(i));
        veach::bind_action(world, std::format("lab_feature_{}", i + 1), fkeys.at(i));
    }

    if (auto* renderer = veach::services(world).find<veach::render::Renderer>()) {
        renderer->add_feature(std::make_unique<veach::render::SceneRenderer>(
            veach::render::SceneShaders{planet_lab_shaders::path_tracer(), planet_lab_shaders::realtime_visibility(),
                                        planet_lab_shaders::realtime_shade_bins()},
            planet_lab_shaders::material_kinds, veach::services(world).get<veach::AssetServer>()));
        load_terrain_layers(world);
    }

    auto lab = std::make_shared<Lab>();
    world.system("PlanetLabStep").kind<veach::phase::Simulation>().immediate().run([lab](veach::Iter& it) {
        veach::World w = it.world();
        auto* u = veach::services(w).find<vs::UniverseWorld>();
        if (u == nullptr || !u->ready()) {
            return;
        }
        veach::Entity lab_entity = first_with<PlanetLab>(w);
        if (!lab_entity.is_valid()) {
            lab_entity = w.entity("lab").set(PlanetLab{});
        }
        veach::Entity cam_entity = first_with<PlanetCamera>(w);
        if (!cam_entity.is_valid()) {
            cam_entity = w.entity("camera").set(PlanetCamera{});
        }
        PlanetLab settings = lab_entity.get<PlanetLab>();
        PlanetCamera cam = cam_entity.get<PlanetCamera>();
        const PlanetLab before = settings;
        const PlanetCamera cam_before = cam;
        lab->controls(w, settings, cam, *u);
        if (settings.disabled_biomes != before.disabled_biomes ||
            settings.disabled_features != before.disabled_features || settings.weather != before.weather ||
            settings.weather_hours != before.weather_hours) {
            lab_entity.set(settings);
        }
        if (std::memcmp(&cam, &cam_before, sizeof(PlanetCamera)) != 0) {
            cam_entity.set(cam);
        }
        lab->rebuild(w, settings, *u);
        Lab::hold_sun(w, settings, cam, *u);
        lab->place_camera(w, cam, *u);
        if (auto* weather = veach::services(w).find<vs::Weather>()) {
            lab->overlay.update(w, settings.weather, Lab::weather_tick(settings, *u), *u, *weather);
        }
        lab->publish(w, lab_entity, settings, cam, *u);
    });
}

void import_modules(veach::Engine& engine) {
    engine.import<veach::PhysicsModule>();          // UniverseModule's gravity hook
    engine.import<veach::TerrainModule>();          // the planet's voxel terrain, streamed and drawn
    engine.import<veach::NatureModule>();           // procedural plants and rocks (ADR 0117)
    engine.import<veach::ScatterModule>();          // biomes' scatter sets on the ground (VCH-159)
    engine.import<veach::space::UniverseModule>();  // the realized universe, its biomes and the planet MCP tools
    engine.import<veach::space::SpaceMcpModule>();  // orrery_state and generate_system
    engine.import<PlanetLabModule>();
}

}  // namespace planet_lab
