// The universe in a world (universe.hpp): frames on rails, terrain, gravity and the sky.

#include <veach/space/universe.hpp>
#include <veach/space/weather_module.hpp>
#include <veach/space/weather_override.hpp>
#include <veach/space/weather_particles.hpp>

#include "clouds_internal.hpp"

#include <veach/asset/asset_server.hpp>
#include <veach/core/dmath.hpp>
#include <veach/core/jobs.hpp>
#include <veach/ecs/frames.hpp>
#include <veach/ecs/interpolation.hpp>
#include <veach/physics/module.hpp>
#include <veach/platform/clock.hpp>
#include <veach/platform/platform.hpp>
#include <veach/runtime/loading.hpp>
#include <veach/runtime/scatter.hpp>
#include <veach/runtime/terrain.hpp>
#include <veach/space/atmosphere.hpp>
#include <veach/space/backdrop.hpp>
#include <veach/space/biome_module.hpp>
#include <veach/space/clock.hpp>
#include <veach/space/flight.hpp>
#include <veach/space/gen/address.hpp>
#include <veach/space/ocean.hpp>
#include <veach/space/orrery.hpp>
#include <veach/space/scatter.hpp>
#include <veach/space/sun.hpp>
#include <veach/space/surface.hpp>
#include <veach/space/walk.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <vector>

namespace veach::space {

namespace sg = ::space::gen;

namespace {

constexpr double pi = 3.141592653589793238462643383279502884;
/// Lux per W/m² of sunlight (128,000 lux at the solar constant's 1361 W/m², ADR 0038's sun).
constexpr double lux_per_watt = 128'000.0 / 1361.0;

math::dquat quat_of(const Orientation& o) {
    return math::normalize(math::quat_cast(math::dmat3(o.x, o.y, o.z)));  // columns: the body's axes
}

std::string key_of(const Universe& u) {
    return std::format("{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}", u.seed, u.system,
                       u.scale, u.orbit_scale, u.atmosphere_exponent, u.relief_exponent, u.gravity, u.day,
                       u.habitability_bias, u.home, u.start_tick, u.surface_colors, u.terrain, u.planet_type, u.tide,
                       u.moon_impact_chance, u.moon_small_impact_chance, u.moon_impact_mass_ratio, u.moon_tidal_q_min,
                       u.moon_tidal_q_max, u.moon_small_chance, u.moon_gas_giant_satellites,
                       u.moon_ice_giant_satellites);
}

Result<UniverseConfig> config_of(const Universe& u) {
    UniverseConfig c;
    const char* end = u.seed.data() + u.seed.size();
    if (u.seed.empty() || std::from_chars(u.seed.data(), end, c.seed).ptr != end) {
        return std::unexpected(Error{ErrorCode::universe_settings_invalid,
                                     std::format("Universe.seed '{}' is not a decimal 64-bit integer", u.seed),
                                     "Write the seed as a string of digits, e.g. seed = \"42\" (ADR 0046)."});
    }
    const auto address = sg::parse_system_address(u.system);
    if (!address) {
        return std::unexpected(Error{ErrorCode::universe_system_invalid,
                                     std::format("Universe.system '{}' is not a system address", u.system),
                                     "Give it as S:<16 hex digits>, e.g. \"S:1000400100008000\" (ADR 0050)."});
    }
    c.system = address->value;
    c.scale = u.scale;
    c.orbit_scale = u.orbit_scale;
    c.atmosphere_exponent = u.atmosphere_exponent;
    c.relief_exponent = u.relief_exponent;
    c.gravity_multiplier = u.gravity;
    c.day_multiplier = u.day;
    c.habitability_bias = u.habitability_bias;
    c.moons = {.impact_chance = u.moon_impact_chance,
               .small_impact_chance = u.moon_small_impact_chance,
               .impact_mass_ratio = u.moon_impact_mass_ratio,
               .tidal_q_min = u.moon_tidal_q_min,
               .tidal_q_max = u.moon_tidal_q_max,
               .small_moon_chance = u.moon_small_chance,
               .gas_giant_satellites = u.moon_gas_giant_satellites,
               .ice_giant_satellites = u.moon_ice_giant_satellites};
    if (auto ok = sg::check_moon_settings(c.moons); !ok) {
        return std::unexpected(
            Error{ErrorCode::universe_settings_invalid, "Universe: " + ok.error().message, ok.error().hint});
    }
    return c;
}

void write_poses(World& world, UniverseWorld& u, std::int64_t tick) {
    const StarSystem& s = u.system();
    u.tick_ = tick;
    s.orbits.evaluate(tick, u.poses_);
    for (const RealizedBody& b : s.bodies) {
        const UniverseWorld::Frames& f = u.frames_.at(b.index);
        const Pose& p = u.poses_.at(static_cast<std::size_t>(b.node));
        Entity(world, f.orbit)
            .set(ReferenceFrame{.kind = FrameKind::inertial,
                                .up = FrameUp::radial,
                                .position = p.position,
                                .linear_velocity = p.velocity});
        const Orientation o = orientation(s.orbits.node(b.node).spin, tick);
        Entity(world, f.fixed)
            .set(ReferenceFrame{.kind = FrameKind::rotating,
                                .up = FrameUp::radial,
                                .orientation = quat_of(o),
                                .angular_velocity = o.y * u.spin_rate(b.index)});
    }
}

/// The world's biome catalog, or the built-ins'.
std::shared_ptr<const BiomeCatalog> catalog_of(const World& world) {
    if (const auto* biomes = services(world).find<Biomes>(); biomes != nullptr && biomes->catalog()) {
        return biomes->catalog();
    }
    static const std::shared_ptr<const BiomeCatalog> builtin = [] {
        auto made = build_biome_catalog({});
        if (!made) {
            log::error("space", made.error());
            return std::shared_ptr<const BiomeCatalog>{};
        }
        return std::make_shared<const BiomeCatalog>(std::move(*made));
    }();
    return builtin;
}

/// The options with the world's jobs and the project's erosion cache (ADR 0118) filled in.
TerrainOptions with_world(const World& world, const TerrainOptions& options) {
    // Erosion regions (ADR 0118) run on the world's jobs and are cached in the project's generated-data cache:
    // generated once per seed and generator version, read back on every later run.
    TerrainOptions with = options;
    if (with.jobs == nullptr) {
        with.jobs = services(world).find<JobSystem>();
    }
    if (with.erosion_cache.empty()) {
        if (const auto* assets = services(world).find<AssetServer>()) {
            with.erosion_cache = assets->root() / ".veach" / "cache" / "erosion";
        }
    }
    return with;
}

/// A body's terrain (legacy graphs or its biomes), its TerrainBody, and its surface when there is a renderer.
/// `generated`: its planet terrain generated already (genesis on jobs), else it is generated here.
Result<> make_terrain(World& world, UniverseWorld& u, const RealizedBody& b, const TerrainOptions& options,
                      std::shared_ptr<const PlanetTerrain> generated = nullptr) {
    const StarSystem& system = u.system();
    std::shared_ptr<const voxel::ProgramDensity> density;
    std::shared_ptr<const PlanetTerrain> planet;
    if (u.legacy_terrain_) {
        auto made = terrain_density(system, b);
        if (!made) {
            return std::unexpected(made.error());
        }
        density = *made;
    } else {
        const auto catalog = catalog_of(world);
        if (catalog == nullptr) {
            return make_error(ErrorCode::biome_invalid, "the built-in biomes did not load",
                              "this is a toolbox bug: the log has the built-in catalog's error");
        }
        if (generated != nullptr) {
            planet = std::move(generated);
        } else {
            auto made = planet_terrain(system, b, *catalog, with_world(world, options));
            if (!made) {
                return std::unexpected(made.error());
            }
            planet = *made;
        }
        density = planet->density();
    }
    TerrainLook look;
    auto* store = services(world).find<render::MeshStore>();
    if (u.library_ != nullptr && store != nullptr) {
        Result<TerrainSurfaceDesc> desc = std::unexpected(Error{});
        if (planet != nullptr) {
            const bool palette = u.colors_ == SurfaceColors::palette ||
                                 (u.colors_ == SurfaceColors::automatic && planet->palette_by_default());
            desc = planet->surface(*u.library_, palette);
        } else {
            desc = surface_desc(system, b, *u.library_, u.colors_);
        }
        auto surface = desc ? TerrainSurface::make(u.library_, std::move(*desc))
                            : Result<std::shared_ptr<const TerrainSurface>>(std::unexpected(desc.error()));
        auto material = surface ? (*surface)->material(*store) : Result<AssetId>(std::unexpected(surface.error()));
        if (!material) {
            return std::unexpected(material.error());
        }
        look = {.materials = {*material}, .surface = *surface};
        log::info("space", "{}: terrain surface {}", b.name, (*surface)->desc().name);
    }
    if (planet != nullptr) {
        log::info("space", "{}: planet type {}, {} biomes, {} features, terrain hash {:016x}", b.name,
                  planet->type().id, planet->biomes().size(), planet->features().size(), planet->terrain_hash());
    }
    u.densities_[b.index] = density;
    u.planets_[b.index] = planet;
    // The body's sea, when its planet type has a sea level (ocean.hpp): the mask from this terrain.
    u.oceans_.erase(b.index);
    if (planet != nullptr && planet->sea_level_m() && planet->sea_frozen()) {
        log::info("space", "{}: sea level {:.1f} m above the radius, frozen (no liquid sea){}", b.name,
                  *planet->sea_level_m(),
                  planet->sea_cover() ? std::format(", drawn to cover {:.1f} %", 100.0 * *planet->sea_cover()) : "");
    }
    if (planet != nullptr && planet->sea_level_m() && !planet->sea_frozen()) {
        const auto wind = u.winds_.find(b.index);
        auto ocean = body_ocean(u.system_, b, *planet, wind != u.winds_.end() ? wind->second : nullptr,
                                {.tide_multiplier = u.tide_multiplier_}, services(world).find<JobSystem>());
        if (ocean != nullptr) {
            const water::OceanMask& mask = *ocean->desc().mask;
            std::vector<float> ground = mask.ground_m;
            std::ranges::sort(ground);
            const auto percentile = [&](double p) {
                return ground.empty()
                           ? 0.0
                           : static_cast<double>(
                                 ground[static_cast<std::size_t>(p * static_cast<double>(ground.size() - 1))]);
            };
            log::info(
                "space",
                "{}: sea level {:.1f} m above the radius{}, ocean {:.1f} % of the surface ({} cells), {} basin "
                "cells stay dry; the ground's 10th, 50th and 90th percentiles {:.0f}, {:.0f}, {:.0f} m above sea "
                "level; mask {:016x}",
                b.name, ocean->desc().radius_m - b.radius,
                planet->sea_cover() ? std::format(" (drawn to cover {:.1f} %)", 100.0 * *planet->sea_cover()) : "",
                100.0 * mask.ocean_cells / static_cast<double>(mask.kind.size()), mask.ocean_cells, mask.basin_cells,
                percentile(0.1), percentile(0.5), percentile(0.9), mask.hash());
            // A few coasts (an ocean cell beside land) for the planet lab's camera, at debug level.
            int coasts = 0;
            for (std::size_t c = 0; c < mask.kind.size() && coasts < 4; c += 997) {
                for (std::size_t k = c; k < std::min(c + 997, mask.kind.size()); ++k) {
                    const std::size_t cells = mask.cells;
                    const std::size_t i = k % cells;
                    if (mask.kind[k] != water::OceanMask::ocean || i + 1 >= cells ||
                        mask.kind[k + 1] != water::OceanMask::land) {
                        continue;
                    }
                    const math::dvec3 d = mask.cell_direction(static_cast<std::uint32_t>(k / (cells * cells)),
                                                              static_cast<std::uint32_t>(i),
                                                              static_cast<std::uint32_t>((k / cells) % cells));
                    log::debug("space", "{}: a coast near latitude {:.3f}, longitude {:.3f}", b.name,
                               std::asin(d.y) * 180.0 / pi, std::atan2(-d.z, d.x) * 180.0 / pi);
                    ++coasts;
                    break;
                }
            }
            // And open sea on a cube-face edge (the waves' chart blends faces there, ADR 0110).
            for (std::size_t k = 0; k < mask.kind.size(); k += 7) {
                const std::size_t cells = mask.cells;
                const std::size_t i = k % cells;
                const std::size_t j = (k / cells) % cells;
                if (i + 1 != cells || j < cells / 4 || j > 3 * cells / 4 || mask.kind[k] != water::OceanMask::ocean ||
                    mask.kind[k - 3] != water::OceanMask::ocean) {
                    continue;
                }
                const math::dvec3 d = mask.cell_direction(static_cast<std::uint32_t>(k / (cells * cells)),
                                                          static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(j));
                log::debug("space", "{}: open sea on a face edge near latitude {:.3f}, longitude {:.3f}", b.name,
                           std::asin(d.y) * 180.0 / pi, std::atan2(-d.z, d.x) * 180.0 / pi);
                break;
            }
            if (mask.ocean_cells > 0) {
                u.oceans_[b.index] = std::move(ocean);  // a sea level under all the ground is no sea
            }
        }
    }
    u.options_[b.index] = options;
    voxel::TerrainSettings ts;
    ts.octree = voxel::OctreeBounds::around_origin(density->max_extent() + 16.0);
    ts.lambda = 4.0;
    // A window keeps the ground's box classes in the project's generated-data cache (ADR 0127): a start at a place
    // visited before skips the classification (seconds over steep, eroded ground). Keyed by the terrain and how it is
    // classified; headless runs (tests, goldens) never read it.
    const Platform* platform = services(world).find<Platform>();
    const auto* assets = services(world).find<AssetServer>();
    if (planet != nullptr && assets != nullptr && platform != nullptr &&
        platform->backend() != PlatformBackend::headless) {
        const voxel::ProgramDensitySettings& d = density->settings();
        ts.class_cache_key =
            hash(planet->terrain_hash(), hash_id("veach:voxel.classes@1"), static_cast<std::uint64_t>(d.classify_depth),
                 static_cast<std::uint64_t>(d.classify_budget));
        ts.class_cache =
            assets->root() / ".veach" / "cache" / "classes" / std::format("{}-{:016x}.bin", b.name, ts.class_cache_key);
    }
    auto terrain = std::make_shared<voxel::TerrainBody>(density, ts);
    u.terrains_[b.index] = terrain;
    if (auto* bodies = services(world).find<TerrainBodies>()) {
        bodies->add(u.fixed_frame(b.index), terrain, std::move(look));
    }
    // Its biomes' scatter sets on the same ground (VCH-159), where the app scatters.
    if (auto* scatter = services(world).find<ScatterBodies>(); scatter != nullptr && planet) {
        const bool palette = u.colors_ == SurfaceColors::palette ||
                             (u.colors_ == SurfaceColors::automatic && planet->palette_by_default());
        scatter->add(u.fixed_frame(b.index), std::make_shared<PlanetScatter>(planet, b.terrain_seed, palette));
    }
    return {};
}

/// The bodies that get terrain: home and its solid moons.
bool gets_terrain(const RealizedBody& b, const RealizedBody& home) {
    return b.solid && (b.index == home.index || b.parent == home.index);
}

/// The options a body's terrain is built with at genesis.
TerrainOptions genesis_options(const RealizedBody& b, const RealizedBody& home, const Universe& settings) {
    TerrainOptions options;
    if (b.index == home.index) {
        options.planet_type = settings.planet_type;
    }
    return options;
}

}  // namespace

struct UniverseWorld::Genesis {
    Entity universe;
    Universe settings;
    std::string key;
    std::shared_ptr<const StarSystem> system;
    const RealizedBody* home = nullptr;
    SurfaceColors colors = SurfaceColors::automatic;
    std::vector<std::uint32_t> bodies;  ///< the bodies being generated, and their results in the same slots
    std::vector<Result<std::shared_ptr<const PlanetTerrain>>> made;
    double started = 0.0;
    std::unique_ptr<TaskGroup> group;  ///< last: destroyed (waited for) first
};

namespace {

void finish_build(World& world, Entity e, UniverseWorld& u, const Universe& settings, const std::string& key,
                  SurfaceColors colors, std::shared_ptr<const StarSystem> system, const RealizedBody* home,
                  const UniverseWorld::Genesis* genesis);

void build(World& world, Entity e, UniverseWorld& u, const Universe& settings) {
    const std::string key = key_of(settings);
    if (u.genesis_ && u.genesis_->key == key) {
        return;  // set again while its genesis runs
    }
    if (u.ready()) {
        if (u.key_ != key) {
            log::error("space", Error{ErrorCode::universe_settings_invalid,
                                      "the Universe was set again with other settings; the realized system stays",
                                      "Set Universe once, before the first step: scale and seed are genesis (ADR "
                                      "0055), changing them is a new universe."});
        }
        return;
    }
    const auto parsed_colors = parse_surface_colors(settings.surface_colors);
    if (!parsed_colors) {
        log::error("space", parsed_colors.error());
        return;
    }
    if (!settings.terrain.empty() && settings.terrain != "legacy") {
        log::error("space", Error{ErrorCode::universe_settings_invalid,
                                  std::format("Universe.terrain '{}' is not a terrain generator", settings.terrain),
                                  "Use \"\" (the biomes) or \"legacy\" (the first slice's fixed graphs)."});
        return;
    }
    auto config = config_of(settings);
    auto realized = config ? realize(*config) : Result<StarSystem>(std::unexpected(config.error()));
    if (!realized) {
        log::error("space", realized.error());
        return;
    }
    auto system = std::make_shared<const StarSystem>(std::move(*realized));
    const RealizedBody* home = settings.home.empty() ? system->home() : system->find(settings.home);
    if (home == nullptr || home->index == 0) {
        log::error("space", Error{ErrorCode::universe_system_invalid,
                                  std::format("the system has no body '{}' to be home", settings.home),
                                  "Name a planet or moon of the system (b1, b2, ...), or leave home empty for the "
                                  "first potentially habitable planet."});
        return;
    }
    // A window keeps drawing (and pumping events) while the bodies' terrains generate on jobs: a cold start erodes
    // canyon regions for tens of seconds (ADR 0127). Headless runs, servers and tests build here, as before.
    const Platform* platform = services(world).find<Platform>();
    auto* jobs = services(world).find<JobSystem>();
    auto* holds = services(world).find<SimulationHolds>();
    const bool windowed = platform != nullptr && platform->backend() != PlatformBackend::headless;
    if (windowed && jobs != nullptr && holds != nullptr && settings.terrain != "legacy") {
        const auto catalog = catalog_of(world);
        if (catalog != nullptr) {
            auto g = std::make_shared<UniverseWorld::Genesis>();
            g->universe = e;
            g->settings = settings;
            g->key = key;
            g->system = system;
            g->home = home;
            g->colors = *parsed_colors;
            for (const RealizedBody& b : system->bodies) {
                if (gets_terrain(b, *home)) {
                    g->bodies.push_back(b.index);
                }
            }
            g->made.assign(g->bodies.size(), std::unexpected(Error{}));
            g->started = clock::now_seconds();
            g->group = std::make_unique<TaskGroup>(*jobs, JobPriority::background);
            UniverseWorld::Genesis* raw = g.get();
            for (std::size_t i = 0; i < raw->bodies.size(); ++i) {
                const RealizedBody& b = raw->system->bodies.at(raw->bodies[i]);
                TerrainOptions options = with_world(world, genesis_options(b, *home, settings));
                raw->group->run("universe: genesis", [raw, i, &b, catalog, options = std::move(options)] {
                    raw->made[i] = planet_terrain(*raw->system, b, *catalog, options);
                });
            }
            u.genesis_ = std::move(g);
            holds->hold("universe genesis");
            log::info("space", "universe {} system {}: generating {} bod{} on jobs", settings.seed, settings.system,
                      u.genesis_->bodies.size(), u.genesis_->bodies.size() == 1 ? "y" : "ies");
            return;
        }
    }
    finish_build(world, e, u, settings, key, *parsed_colors, system, home, nullptr);
}

/// The rest of the build, from the realized system: entities, frames, terrain (generated here, or by `genesis`),
/// gravity.
void finish_build(World& world, Entity e, UniverseWorld& u, const Universe& settings, const std::string& key,
                  SurfaceColors colors, std::shared_ptr<const StarSystem> system, const RealizedBody* home,
                  const UniverseWorld::Genesis* genesis) {
    u.system_ = system;
    u.tide_multiplier_ = settings.tide;
    // A WindStub holds home's sea steady; without one the weather's wind takes over (WeatherModule) and the sea is calm
    // until then.
    u.winds_.erase(home->index);
    if (const WindStub* stub = e.try_get<WindStub>()) {
        u.winds_[home->index] = std::make_shared<water::SteadyWind>(stub->speed, stub->heading * pi / 180.0);
    }
    u.backdrop_ = system_backdrop(system->config);
    u.home_ = home->index;
    u.key_ = key;
    u.poses_.assign(system->orbits.nodes().size(), Pose{});
    u.albedos_.assign(system->bodies.size(), math::dvec3(0.0));
    for (const RealizedBody& b : system->bodies) {
        if (b.atmosphere) {
            u.albedos_.at(b.index) = planet_albedo(*b.atmosphere);
            continue;
        }
        for (const sg::BodyPhysics& p : system->physics) {
            if (p.index == b.index) {
                u.albedos_.at(b.index) = math::dvec3(p.bond_albedo);
            }
        }
    }
    u.frames_.assign(system->bodies.size(), {});

    u.system_frame_ = world.entity().child_of(e).set_name("system").set(ReferenceFrame{});
    for (const RealizedBody& b : system->bodies) {
        const Entity orbit = world.entity()
                                 .child_of(u.system_frame_)
                                 .set_name(b.name.c_str())
                                 .set(CelestialFrame{.body = b.name, .index = b.index, .radius = b.radius});
        const Entity fixed = world.entity().child_of(orbit).set_name("fixed").set(
            CelestialFrame{.body = b.name, .index = b.index, .body_fixed = true, .radius = b.radius});
        u.frames_.at(b.index) = {orbit.id(), fixed.id()};
        u.body_by_frame_[orbit.id()] = b.index;
        u.body_by_frame_[fixed.id()] = b.index;
    }
    write_poses(world, u, settings.start_tick);
    e.set(UniverseClock{.tick = settings.start_tick, .rate = 1});

    // Terrain on home and its moons, in their body-fixed frames, each with its surface (surface.hpp, biomes.hpp): the
    // game's layer library (the TerrainLayers service) or the toolbox's procedural one. Only with a renderer: a
    // server streams the shapes alone.
    u.colors_ = colors;
    u.legacy_terrain_ = settings.terrain == "legacy";
    if (services(world).find<render::MeshStore>() != nullptr) {
        if (const auto* layers = services(world).find<TerrainLayers>(); layers != nullptr && layers->library) {
            u.library_ = layers->library;
        } else if (auto made = load_terrain_library(surface_layers(), {}, services(world).get<JobSystem>())) {
            u.library_ = *made;
        } else {
            log::error("space", made.error());
        }
    }
    for (const RealizedBody& b : system->bodies) {
        if (!gets_terrain(b, *home)) {
            continue;
        }
        std::shared_ptr<const PlanetTerrain> generated;
        if (genesis != nullptr) {
            for (std::size_t i = 0; i < genesis->bodies.size(); ++i) {
                if (genesis->bodies[i] != b.index) {
                    continue;
                }
                if (!genesis->made[i]) {
                    log::error("space", genesis->made[i].error());
                } else {
                    generated = *genesis->made[i];
                }
            }
            if (generated == nullptr) {
                continue;  // its error is logged
            }
        }
        if (auto made = make_terrain(world, u, b, genesis_options(b, *home, settings), generated); !made) {
            log::error("space", made.error());
        }
    }

    // Gravity: each body frame gets its own body's g R² (ADR 0059's dominant body, in that body's frame).
    if (physics::PhysicsWorld* physics = find_physics_world(world)) {
        const UniverseWorld* state = &u;
        physics->set_gravity([state](const physics::GravityQuery& q) {
            const RealizedBody* b = state->body_of_frame(q.frame);
            return b != nullptr ? gravity(*b, q.position) : math::dvec3(0.0);
        });
    }

    for (const RealizedBody& b : system->bodies) {
        if (b.day != DayCheck::ok) {
            log::warn("space",
                      "{}: the equator turns at {:.0f} % of the surface orbital speed (ADR 0049 {} above {} %)", b.name,
                      100.0 * b.equatorial_speed_ratio, b.day == DayCheck::refuse ? "refuses" : "warns",
                      b.day == DayCheck::refuse ? 70 : 30);
        }
    }
    const RealizedBody& h = *home;
    log::info("space",
              "universe {} system {}: s_p = {}, s_o = {}, s_a = {:.4f}; {} bodies; home {} ({}): R = {:.1f} km, g = "
              "{:.2f} m/s², day {:.2f} h, tilt {:.1f}°, atmosphere top {:.1f} km; stage hashes {:016x} {:016x} "
              "{:016x} {:016x}",
              settings.seed, settings.system, system->scale.s_p, system->scale.s_o, system->scale.s_a,
              system->bodies.size() - 1, h.name, h.kind, h.radius * 1e-3, h.surface_gravity,
              seconds_from_period_q(system->orbits.node(h.node).spin.period_q) / 3600.0,
              system->orbits.node(h.node).spin.obliquity * 180.0 / pi, h.atmosphere_top * 1e-3, system->hashes.universe,
              system->hashes.system, system->hashes.body_physics, system->hashes.atmosphere);
}

/// Every body but the star as a reflector of the star's light (ADR 0102): where it is, its albedo, and the starlight
/// on it with what eclipses the star there (the planet's shadow on its moon). The renderer picks which to light with.
template <class PositionOf>
void extract_reflectors(const UniverseWorld& u, const PositionOf& position_of, const math::dvec3& camera,
                        const RealizedBody* sky_planet, render::ResolvedSky& sky) {
    const StarSystem& s = u.system();
    const auto star = position_of(u.frames_.at(0).orbit);
    if (!star) {
        return;
    }
    std::vector<std::optional<math::dvec3>> centers(s.bodies.size());
    for (const RealizedBody& b : s.bodies) {
        if (b.index != 0) {
            centers.at(b.index) = position_of(u.frames_.at(b.index).orbit);
        }
    }
    for (const RealizedBody& b : s.bodies) {
        const auto& c = centers.at(b.index);
        if (b.index == 0 || !c || b.radius <= 0.0) {
            continue;
        }
        const math::dvec3 to_star = *star - *c;
        const double distance = math::length(to_star);
        const math::dvec3 l = to_star / distance;
        const double physical = s.physical_distance(distance);
        double lux = s.star_luminosity / (4.0 * pi * physical * physical) * lux_per_watt;
        const double star_radius = s.bodies.front().radius / distance;
        for (const RealizedBody& o : s.bodies) {
            const auto& oc = centers.at(o.index);
            if (o.index == 0 || o.index == b.index || !oc) {
                continue;
            }
            const math::dvec3 to = *oc - *c;
            const double d = math::length(to);
            if (d <= o.radius || math::dot(to, l) <= 0.0 || d >= distance) {
                continue;
            }
            const double separation = std::acos(std::clamp(math::dot(to / d, l), -1.0, 1.0));
            lux *= disk_visible_fraction(star_radius, std::asin(o.radius / d), separation);
        }
        render::ReflectedBody r;
        r.center = math::vec3((*c - camera) * 1e-3);
        r.radius = static_cast<float>(b.radius * 1e-3);
        r.albedo = math::vec3(u.albedo(b.index));
        r.sun_direction = math::vec3(l);
        r.sun_illuminance = math::vec3(static_cast<float>(lux));
        r.sky_planet = &b == sky_planet;
        r.air_top = r.sky_planet && b.atmosphere ? static_cast<float>(b.atmosphere->top * 1e-3) : 0.0f;
        sky.reflectors.push_back(r);
    }
}

}  // namespace

std::pair<std::int64_t, double> shown_tick(const World& world, const UniverseWorld& u) {
    const RenderTime* shown = world.try_get<RenderTime>();
    std::int64_t rate = 0;
    world.each([&](const UniverseClock& clock) { rate = clock.rate; });
    if (shown == nullptr || shown->alpha >= 1.0 || rate != 1 || u.tick() <= 0) {
        return {u.tick(), 0.0};
    }
    return {u.tick() - 1, std::clamp(shown->alpha, 0.0, 1.0)};
}

namespace {

/// What the ocean's extractor keeps between frames.
struct OceanExtraction {
    OceanFrames frames;
    ShoreMaps shores;
    const PlanetTerrain* optics_planet = nullptr;
    math::dvec3 optics_at{0.0};
    render::WaterOptics optics;
};

/// The sky: the body with an atmosphere nearest the camera (relative to its radius), the sun from the orbit tree.
/// The sea of the body whose fixed frame the camera is in (ADR 0110): the OceanFrame of its canonical waves, and the
/// camera's medium from its surface.
void extract_ocean(const World& world, const UniverseWorld& u, OceanExtraction& x, render::RenderWorld& out) {
    OceanFrames& frames = x.frames;
    if (!u.ready() || out.views.empty()) {
        return;
    }
    render::RenderView& view = out.views.front();
    for (const auto& [index, ocean] : u.oceans_) {
        const Entity fixed(world, u.frames_.at(index).fixed);
        const Entity render_frame = out.space.frame != 0 ? Entity(world, out.space.frame) : Entity{};
        const auto pose = frame_pose(world, fixed, render_frame);
        if (!pose) {
            continue;
        }
        // The camera in the body-fixed frame, in double: the render frame's camera, moved by the inverse pose.
        const math::dvec3 camera = out.space.origin + math::dvec3(view.position);
        const math::dvec3 body_fixed = math::transpose(pose->rotation) * (camera - pose->position);
        if (math::length(body_fixed) > 64.0 * ocean->desc().radius_m || !water_in_reach(*ocean, body_fixed)) {
            continue;  // far away, or no water the rings could reach
        }
        apply_camera_medium(*ocean, body_fixed, u.tick(), fixed.id(), view.medium);
        const std::pair<std::int64_t, double> shown = shown_tick(world, u);  // the waves when the frame shows
        render::OceanFrame frame = frames.build(*ocean, {.camera_body_fixed = body_fixed,
                                                         .render_from_body = pose->rotation,
                                                         .camera_render = view.position,
                                                         .tick = shown.first,
                                                         .fraction = static_cast<float>(shown.second),
                                                         .surface = fixed.id()});
        // The look a game set (OceanLook on any entity), else the defaults.
        world.each([&](const OceanLook& look) { frame.look = look; });
        // What only the drawn sea needs (visual tier): the ground near the camera for the shore, and the water's
        // color from the climate where the camera is (the sea's temperature there, looked up again every 2 km).
        const auto planet = u.planets_.find(index);
        if (planet != u.planets_.end() && planet->second != nullptr) {
            const RealizedBody& body = u.system().bodies.at(index);
            if (frame.look.shore) {
                x.shores.update(*planet->second, body, ocean->desc().radius_m, body_fixed,
                                services(world).find<JobSystem>(), frame);
            }
            const math::dvec3 n = math::normalize(body_fixed);
            if (x.optics_planet != planet->second.get() ||
                math::length(n - x.optics_at) * ocean->desc().radius_m > 2000.0) {
                x.optics_planet = planet->second.get();
                x.optics_at = n;
                x.optics =
                    render::water_optics(static_cast<float>(planet->second->query(n * body.radius).temperature_c));
            }
            frame.optics = x.optics;
        }
        out.emplace<render::OceanFrame>(std::move(frame));
        return;
    }
}

/// What the lakes and rivers' extractor keeps: each water map's mesh, built the first time the camera comes near.
struct InlandExtraction {
    std::map<std::uint64_t, InlandWaterPatch> patches;  ///< by map hash
};

/// Lakes and rivers (ADR 0148): the water maps of the body whose fixed frame the camera is in, those within reach of
/// the camera, for render::InlandWaterSurface.
void extract_inland_water(const World& world, const UniverseWorld& u, InlandExtraction& x, render::RenderWorld& out) {
    if (!u.ready() || out.views.empty()) {
        return;
    }
    const render::RenderView& view = out.views.front();
    for (const auto& [index, planet] : u.planets_) {
        if (planet == nullptr || !planet->has_inland_water()) {
            continue;
        }
        const Entity fixed(world, u.frames_.at(index).fixed);
        const Entity render_frame = out.space.frame != 0 ? Entity(world, out.space.frame) : Entity{};
        const auto pose = frame_pose(world, fixed, render_frame);
        if (!pose) {
            continue;
        }
        const math::dvec3 camera = out.space.origin + math::dvec3(view.position);
        const math::dvec3 body_fixed = math::transpose(pose->rotation) * (camera - pose->position);
        const double radius = planet->radius_m();
        if (math::length(body_fixed) - radius > 60000.0) {
            continue;  // too high for a lake to be more than a pixel or two
        }
        render::InlandWaterFrame frame;
        frame.surface = hash(fixed.id(), hash_id("inland water"));
        for (const PlanetTerrain::WaterMap& m : planet->water_maps()) {
            auto it = x.patches.find(m.map->hash());
            if (it == x.patches.end()) {
                it = x.patches.emplace(m.map->hash(), inland_water_patch(*m.map, radius, m.datum_m)).first;
                log::info("space", "inland water: {} triangles over a {:.0f} m square",
                          it->second.mesh ? it->second.mesh->indices.size() / 3 : 0, it->second.size_m);
                if (it->second.mesh) {  // DEBUG(remove)
                    std::size_t lakes = 0;
                    float lo = 1e9f, hi = -1e9f;
                    for (std::size_t v = 0; v < it->second.mesh->vertices.size(); v += 3) {
                        if (it->second.mesh->vertices[v + 2].w == 0.0f && it->second.mesh->vertices[v].w > 0.0f) {
                            ++lakes;
                            lo = std::min(lo, it->second.mesh->vertices[v].w);
                            hi = std::max(hi, it->second.mesh->vertices[v].w);
                        }
                    }
                    log::info("space", "DEBUG lake vertices {} depth {} .. {}", lakes, lo, hi);
                    double rlo = 1e30, rhi = -1e30;
                    for (std::size_t v = 0; v < it->second.mesh->vertices.size(); v += 3) {
                        const double r = math::length(it->second.origin + math::dvec3(math::vec3(it->second.mesh->vertices[v]))) - radius;
                        rlo = std::min(rlo, r);
                        rhi = std::max(rhi, r);
                    }
                    log::info("space", "DEBUG surface heights {} .. {}", rlo, rhi);
                    const auto& mv = it->second.mesh->vertices;
                    const auto& mi = it->second.mesh->indices;
                    double worst = 0.0;
                    std::size_t bad = 0;
                    for (std::size_t t = 0; t < mi.size(); t += 3) {
                        float hl = 1e9f, hh = -1e9f;
                        for (std::size_t q = 0; q < 3; ++q) {
                            const math::vec3 pv = math::vec3(mv[mi[t + q] * 3]);
                            const math::vec3 up = math::vec3(mv[mi[t + q] * 3 + 1]);
                            const float hgt = math::dot(pv, up);
                            hl = std::min(hl, hgt);
                            hh = std::max(hh, hgt);
                        }
                        worst = std::max(worst, double(hh - hl));
                        bad += hh - hl > 20.0f ? 1 : 0;
                    }
                    log::info("space", "DEBUG worst triangle span {} m, {} over 20 m", worst, bad);
                }
            }
            const InlandWaterPatch& patch = it->second;
            if (patch.mesh == nullptr || math::length(body_fixed - patch.origin) > patch.size_m + 40000.0) {
                continue;
            }
            frame.patches.push_back({.key = patch.key,
                                     .mesh = patch.mesh,
                                     .origin = math::vec3(pose->rotation * (patch.origin - body_fixed)),
                                     .render_from_body = math::mat3(pose->rotation)});
        }
        if (frame.patches.empty()) {
            continue;
        }
        const std::pair<std::int64_t, double> shown = shown_tick(world, u);
        frame.seconds = (static_cast<double>(shown.first % (1000 * ticks_per_second)) + shown.second) /
                        static_cast<double>(ticks_per_second);
        world.each([&](const InlandWaterLook& look) { frame.look = look; });
        if (const auto ocean = u.oceans_.find(index); ocean != u.oceans_.end() && ocean->second->desc().wind) {
            frame.wind = math::vec3(ocean->second->desc().wind->wind_at(body_fixed, shown.first));
        }
        out.emplace<render::InlandWaterFrame>(std::move(frame));
        return;
    }
}

void extract_sky(const World& world, const UniverseWorld& u, render::RenderWorld& out) {
    if (!u.ready() || out.views.empty()) {
        return;
    }
    const StarSystem& s = u.system();
    render::RenderView& view = out.views.front();
    const Entity render_frame = out.space.frame != 0 ? Entity(world, out.space.frame) : Entity{};
    const math::dvec3 camera = out.space.origin + math::dvec3(view.position);  // in the render frame
    const auto position_of = [&](std::uint64_t frame) -> std::optional<math::dvec3> {
        auto pose = frame_pose(world, Entity(world, frame), render_frame);
        if (!pose) {
            return std::nullopt;
        }
        return pose->position;
    };

    const RealizedBody* best = nullptr;
    math::dvec3 center{0.0};
    double best_score = std::numeric_limits<double>::infinity();
    for (const RealizedBody& b : s.bodies) {
        if (!b.atmosphere) {
            continue;
        }
        const auto p = position_of(u.frames_.at(b.index).orbit);
        if (!p) {
            continue;
        }
        const double score = (math::length(*p - camera) - b.radius) / b.radius;
        if (score < best_score) {
            best_score = score;
            best = &b;
            center = *p - camera;
        }
    }
    const auto star = position_of(u.frames_.at(0).orbit);
    if (!star) {
        return;
    }
    const math::dvec3 to_star = *star - camera;
    const double distance = math::length(to_star);
    const math::dvec3 sun = to_star / distance;
    const double physical = s.physical_distance(distance);
    const double lux = s.star_luminosity / (4.0 * pi * physical * physical) * lux_per_watt;
    const auto angular_radius = static_cast<float>(s.bodies.front().radius / distance);

    // The bodies that can eclipse the sun, for the sky to test per sample (ADR 0076 decision 2): the largest seen
    // from the camera, not the atmosphere's own body (the sky shades its night side) and not the star.
    struct Candidate {
        math::dvec3 center;  ///< camera-relative, m
        double radius = 0.0;
        double size = 0.0;  ///< angular radius
    };
    std::vector<Candidate> candidates;
    for (const RealizedBody& b : s.bodies) {
        if (b.index == 0 || &b == best || b.radius <= 0.0) {
            continue;
        }
        const auto p = position_of(u.frames_.at(b.index).orbit);
        if (!p) {
            continue;
        }
        const math::dvec3 c = *p - camera;
        const double d = math::length(c);
        if (d <= b.radius) {
            continue;
        }
        candidates.push_back({c, b.radius, b.radius / d});
    }
    std::ranges::sort(candidates, [](const Candidate& a, const Candidate& b) { return a.size > b.size; });
    if (candidates.size() > render::PlanetSky::max_occluders) {
        candidates.resize(render::PlanetSky::max_occluders);
    }
    // The sun's visible fraction at the camera: the input for lighting surfaces near it.
    double visible = 1.0;
    for (const Candidate& c : candidates) {
        if (math::dot(c.center, sun) <= 0.0) {
            continue;
        }
        const double separation = std::acos(std::clamp(math::dot(math::normalize(c.center), sun), -1.0, 1.0));
        visible *= disk_visible_fraction(static_cast<double>(angular_radius), std::asin(c.size), separation);
    }

    // The rotation of render space into the axes the renderer works in is the identity: render space has the camera
    // frame's axes, and the sky is camera-relative.
    out.sky.mode = SkyMode::physical;
    // The system's backdrop (ADR 0091), its galactic frame turned from the system frame's axes into render space's.
    render::RenderSpaceMap map(world, out.space);
    if (const auto rotation = map.rotation(u.system_frame().id())) {
        render::Backdrop backdrop = u.backdrop_;
        backdrop.orientation = math::mat3(*rotation) * backdrop.orientation;
        out.sky.backdrop = backdrop;
    }
    std::erase_if(out.lights, [](const render::RenderLight& l) { return l.kind == LightKind::directional; });
    math::vec3 transmittance(1.0f);
    if (best != nullptr) {
        const AtmosphereRecord& r = *best->atmosphere;
        render::PlanetSky p;
        p.medium = render_medium(r);
        p.center = math::vec3(center * 1e-3);
        const double altitude = math::length(center) - r.radius;
        p.altitude = static_cast<float>(altitude * 1e-3);
        p.ground_albedo = math::vec3(r.ground_albedo);
        p.suns.at(0) = {.direction = math::vec3(sun),
                        .illuminance = math::vec3(static_cast<float>(lux)),
                        .angular_radius = angular_radius};
        p.sun_count = 1;
        for (const Candidate& c : candidates) {
            p.occluders.at(p.occluder_count++) = {.center = math::vec3(c.center * 1e-3),
                                                  .radius = static_cast<float>(c.radius * 1e-3)};
        }
        out.sky.planet = p;
        // Through the air to the camera, in the local frame of atmosphere_transmittance (+Y up).
        const math::dvec3 up = -center / math::length(center);
        const double y = std::clamp(math::dot(sun, up), -1.0, 1.0);
        transmittance = render::atmosphere_transmittance(
            p.medium, std::max(p.altitude, 0.0f),
            math::vec3(static_cast<float>(std::sqrt(1.0 - y * y)), static_cast<float>(y), 0.0f));
    }
    // What reaches the camera, for photo mode and for choosing the shadowed lights; the real-time shading lights each
    // point by the sky's sun 0 there (sky_sun, ADR 0102), so a moon in the sun is lit from the night side (VCH-150).
    render::RenderLight light{.kind = LightKind::directional,
                              .direction = math::vec3(-sun),
                              .radiance = math::vec3(static_cast<float>(lux * visible)) * transmittance};
    light.size = angular_radius;
    light.sky_sun = best != nullptr ? 0 : -1;
    out.lights.push_back(light);
    extract_reflectors(u, position_of, camera, best, out.sky);
    render::AutoExposureSettings exposure;
    exposure.reset = out.frame <= 1;
    // The eye adapts in wall-clock time: the frame's (120 frames a second adapt no faster than 60).
    if (const Time* time = world.try_get<Time>(); time != nullptr && time->delta > 0.0) {
        exposure.delta_time = static_cast<float>(time->delta);
    }
    view.auto_exposure = exposure;
}

}  // namespace

Entity UniverseWorld::orbit_frame(std::uint32_t body) const {
    return body < frames_.size() ? Entity(system_frame_.world(), frames_[body].orbit) : Entity{};
}

Entity UniverseWorld::fixed_frame(std::uint32_t body) const {
    return body < frames_.size() ? Entity(system_frame_.world(), frames_[body].fixed) : Entity{};
}

const RealizedBody* UniverseWorld::body_of_frame(std::uint64_t frame) const {
    const auto it = body_by_frame_.find(frame);
    return it == body_by_frame_.end() ? nullptr : system_->body(it->second);
}

bool UniverseWorld::is_fixed_frame(std::uint64_t frame) const {
    const RealizedBody* b = body_of_frame(frame);
    return b != nullptr && frames_.at(b->index).fixed == frame;
}

Orientation UniverseWorld::orientation(std::uint32_t body, std::int64_t tick) const {
    return space::orientation(system_->orbits.node(system_->bodies.at(body).node).spin, tick);
}

math::dvec3 UniverseWorld::albedo(std::uint32_t body) const {
    return body < albedos_.size() ? albedos_[body] : math::dvec3(0.0);
}

double UniverseWorld::spin_rate(std::uint32_t body) const {
    const Spin& spin = system_->orbits.node(system_->bodies.at(body).node).spin;
    return spin.period_q > 0 ? 2.0 * pi / seconds_from_period_q(spin.period_q) : 0.0;
}

std::shared_ptr<const voxel::ProgramDensity> UniverseWorld::density(std::uint32_t body) const {
    const auto it = densities_.find(body);
    return it == densities_.end() ? nullptr : it->second;
}

std::shared_ptr<const water::Ocean> UniverseWorld::ocean(std::uint32_t body) const {
    const auto it = oceans_.find(body);
    return it != oceans_.end() ? it->second : nullptr;
}

void UniverseWorld::set_wind(std::uint32_t body, std::shared_ptr<const water::WindField> wind) {
    winds_[body] = wind;
    if (const auto it = oceans_.find(body); it != oceans_.end()) {
        it->second = with_wind(*it->second, std::move(wind));
    }
}

std::shared_ptr<const water::WindField> UniverseWorld::wind(std::uint32_t body) const {
    const auto it = winds_.find(body);
    return it != winds_.end() ? it->second : nullptr;
}

std::shared_ptr<const PlanetTerrain> UniverseWorld::planet(std::uint32_t body) const {
    const auto it = planets_.find(body);
    return it == planets_.end() ? nullptr : it->second;
}

const TerrainOptions* UniverseWorld::terrain_options(std::uint32_t body) const {
    const auto it = options_.find(body);
    return it == options_.end() ? nullptr : &it->second;
}

Result<> UniverseWorld::rebuild_terrain(World& world, std::uint32_t body, const TerrainOptions& options) {
    if (!ready() || !terrains_.contains(body)) {
        return make_error(ErrorCode::universe_system_invalid, std::format("body {} has no terrain", body),
                          "terrain exists on home and its moons");
    }
    // Keep the old terrain if the new one fails: make_terrain replaces only on success.
    UniverseWorld& u = *this;
    return make_terrain(world, u, system_->bodies.at(body), options);
}

voxel::TerrainBody* UniverseWorld::terrain(std::uint32_t body) const {
    const auto it = terrains_.find(body);
    return it == terrains_.end() ? nullptr : it->second.get();
}

UniverseWorld::LocalSun UniverseWorld::local_sun(std::uint32_t body, const math::dvec3& p, std::int64_t tick) const {
    LocalSun out;
    const double r = math::length(p);
    out.latitude = dmath::asin(std::clamp(p.y / r, -1.0, 1.0));
    out.longitude = dmath::atan2(-p.z, p.x);
    const SunSample s = sun_local(system_->orbits, system_->bodies.at(body).node, system_->bodies.front().node,
                                  out.latitude, out.longitude, tick);
    out.local_solar_time = s.local_solar_time;
    out.elevation = s.elevation;
    return out;
}

render::AtmosphereParams render_medium(const AtmosphereRecord& r) {
    const auto km = [](double m) {
        return static_cast<float>(m * 1e-3);
    };
    const auto per_km = [](math::dvec3 v) {
        return math::vec3(v * 1e3);
    };
    render::AtmosphereParams m;
    m.rayleigh = math::vec4(per_km(r.rayleigh), km(r.rayleigh_height));
    m.mie = math::vec4(per_km(r.mie_scattering), km(r.mie_height));
    m.mie_absorption = math::vec4(per_km(r.mie_absorption), static_cast<float>(r.mie_g));
    m.ozone = math::vec4(per_km(r.absorption), km(r.absorption_center));
    m.planet =
        math::vec4(km(r.radius), km(r.top), static_cast<float>(math::dot(r.ground_albedo, math::dvec3(1.0 / 3.0))),
                   km(r.absorption_half_width));
    return m;
}

UniverseModule::UniverseModule(World& world) {
    world.module<UniverseModule>();
    world.import<OrreryModule>();  // UniverseClock's reflection
    world.import<BiomeModule>();   // the biome catalog (built-ins and the project's biomes/)
    world.component<Universe>()
        .member(&Universe::seed, "seed")
        .member(&Universe::system, "system")
        .member(&Universe::scale, "scale")
        .member(&Universe::orbit_scale, "orbit_scale")
        .member(&Universe::atmosphere_exponent, "atmosphere_exponent")
        .member(&Universe::relief_exponent, "relief_exponent")
        .member(&Universe::gravity, "gravity")
        .member(&Universe::day, "day")
        .member(&Universe::habitability_bias, "habitability_bias")
        .member(&Universe::home, "home")
        .member(&Universe::surface_colors, "surface_colors")
        .member(&Universe::start_tick, "start_tick")
        .member(&Universe::terrain, "terrain")
        .member(&Universe::planet_type, "planet_type")
        .member(&Universe::tide, "tide")
        .member(&Universe::moon_impact_chance, "moon_impact_chance")
        .member(&Universe::moon_small_impact_chance, "moon_small_impact_chance")
        .member(&Universe::moon_impact_mass_ratio, "moon_impact_mass_ratio")
        .member(&Universe::moon_tidal_q_min, "moon_tidal_q_min")
        .member(&Universe::moon_tidal_q_max, "moon_tidal_q_max")
        .member(&Universe::moon_small_chance, "moon_small_chance")
        .member(&Universe::moon_gas_giant_satellites, "moon_gas_giant_satellites")
        .member(&Universe::moon_ice_giant_satellites, "moon_ice_giant_satellites")
        .add<Scriptable>();
    world.component<WindStub>()
        .member(&WindStub::speed, "speed")
        .member(&WindStub::heading, "heading")
        .add<Scriptable>();
    // Flight's components (flight.hpp): what flies a craft reads them each step.
    world.component<FlightAssist>()
        .member(&FlightAssist::max_acceleration, "max_acceleration")
        .member(&FlightAssist::boost_acceleration, "boost_acceleration")
        .member(&FlightAssist::assist_tau, "assist_tau")
        .member(&FlightAssist::yaw_rate, "yaw_rate")
        .member(&FlightAssist::entry_braking, "entry_braking")
        .member(&FlightAssist::drag_area, "drag_area")
        .member(&FlightAssist::landing_braking, "landing_braking")
        .member(&FlightAssist::touchdown_speed, "touchdown_speed")
        .member(&FlightAssist::landing_tau, "landing_tau")
        .member(&FlightAssist::tau_near, "tau_near")
        .member(&FlightAssist::tau_cruise, "tau_cruise")
        .member(&FlightAssist::v_floor, "v_floor")
        .member(&FlightAssist::orbit_thrust, "orbit_thrust")
        .member(&FlightAssist::tau_travel, "tau_travel")
        .member(&FlightAssist::accel_right, "accel_right")
        .member(&FlightAssist::accel_left, "accel_left")
        .member(&FlightAssist::accel_up, "accel_up")
        .member(&FlightAssist::accel_down, "accel_down")
        .member(&FlightAssist::accel_forward, "accel_forward")
        .member(&FlightAssist::accel_back, "accel_back")
        .member(&FlightAssist::pitch_rate, "pitch_rate")
        .add<Scriptable>();
    world.component<CharacterControl>()
        .member(&CharacterControl::walk_speed, "walk_speed")
        .member(&CharacterControl::run_speed, "run_speed")
        .member(&CharacterControl::turn_rate, "turn_rate")
        .member(&CharacterControl::face_rate, "face_rate")
        .member(&CharacterControl::jump_speed, "jump_speed")
        .member(&CharacterControl::camera_distance, "camera_distance")
        .member(&CharacterControl::camera_height, "camera_height")
        .add<Scriptable>();
    world.component<TravelTarget>().member(&TravelTarget::body, "body").add<Scriptable>();
    world.component<Boardable>()
        .member(&Boardable::reach, "reach")
        .member(&Boardable::occupied, "occupied")
        .add<Scriptable>();
    world.component<CelestialFrame>()
        .member(&CelestialFrame::body, "body")
        .member(&CelestialFrame::index, "index")
        .member(&CelestialFrame::body_fixed, "body_fixed")
        .member(&CelestialFrame::radius, "radius")
        .add<Scriptable>();

    auto state = std::make_shared<UniverseWorld>();
    services(world).provide<UniverseWorld>(*state);
    world.import<WeatherModule>();           // the canonical weather of its bodies (VCH-154)
    world.import<WeatherParticlesModule>();  // its wind and precipitation in the particles (ADR 0119)
    world.import<WeatherOverrideModule>();   // forced weather over the canonical one (ADR 0131)

    world.observer<const Universe>("UniverseSet").event(OnSet).each([state](Entity e, const Universe& u) {
        World w = e.world();
        build(w, e, *state, u);
    });
    // A genesis on jobs (windowed runs): the rest of the build once its bodies are generated, before any step.
    world.system("UniverseGenesis").kind<phase::Input>().immediate().run([state](Iter& it) {
        if (!state->genesis_ || !state->genesis_->group->done()) {
            return;
        }
        World w = it.world();
        std::shared_ptr<UniverseWorld::Genesis> g = std::move(state->genesis_);
        g->group->wait();
        log::info("space", "universe {} system {}: generated in {:.1f} s", g->settings.seed, g->settings.system,
                  clock::now_seconds() - g->started);
        if (g->universe.is_alive()) {
            finish_build(w, g->universe, *state, g->settings, g->key, g->colors, g->system, g->home, g.get());
        }
        if (auto* holds = services(w).find<SimulationHolds>()) {
            holds->release("universe genesis");
        }
    });
    if (auto* checks = services(world).find<LoadingChecks>()) {
        checks->add("universe", "Planet", [state](World&) {
            LoadingProgress p;
            if (state->building()) {
                p.ready = false;
                p.fraction = 0.0;
                p.detail = "generating the ground (the first start of a seed erodes its canyons; cached after)";
            }
            return p;
        });
    }

    // The pose source (ADR 0085 decision 5): one tick per fixed step, or the rails warp's rate with a TimeWarp
    // (ADR 0047, ADR 0125: the game holds its warp's limit at 1 while its player's bodies need real time), every body
    // frame written for the end of it.
    world.system<UniverseClock>("UniversePoses")
        .kind<phase::PostSimulation>()
        .with<Universe>()
        .each([state](Entity e, UniverseClock& clock) {
            if (!state->ready()) {
                return;
            }
            TimeWarp* warp = e.try_get_mut<TimeWarp>();
            const std::int64_t rate = warp != nullptr ? warp_rate(*warp) : 1;
            if (clock.tick + rate >= tick_limit) {
                return;
            }
            clock.tick += rate;
            clock.rate = rate;
            if (warp != nullptr && warp->rate != rate) {
                warp->rate = rate;
                e.modified<TimeWarp>();
            }
            World w = e.world();
            write_poses(w, *state, clock.tick);
        });

    // The wind the scatter's plants bend in (VCH-181): the canonical weather's mean wind near the ground at the first
    // viewer, in each scattered body's frame. Visual: nothing simulated reads it from here.
    auto viewers = world.query_builder<const FrameTransform>().with<TerrainViewer>().build();
    world.system("ScatterWind").kind<phase::PreExtract>().immediate().run([state, viewers](Iter& it) {
        World w = it.world();
        auto* scatter = services(w).find<ScatterBodies>();
        if (!state->ready() || scatter == nullptr) {
            return;
        }
        for (const RealizedBody& b : state->system().bodies) {
            const Entity frame = state->fixed_frame(b.index);
            if (!frame.is_valid() || !scatter->bodies().contains(frame.id())) {
                continue;
            }
            std::optional<math::dvec3> at;
            viewers.each([&](Entity, const FrameTransform& pose) {
                if (at) {
                    return;
                }
                const Entity from = pose.frame != 0 ? w.entity(pose.frame) : Entity{};
                if (Result<FramePose> p = frame_pose(w, from, frame)) {
                    at = p->point(pose.translation);
                }
            });
            const auto field = state->wind(b.index);
            Scatter settings = frame.try_get<Scatter>() ? *frame.try_get<Scatter>() : Scatter{};
            const math::dvec3 wind = at && field ? field->wind_at(*at, state->tick()) : math::dvec3(0.0);
            settings.wind = math::vec3(wind);
            frame.set(settings);
        }
    });

    // A steady wind over home's sea in place of the weather's: a changed WindStub turns the waves to it.
    world.observer<const WindStub>("WindStubSet").event(OnSet).each([state](Entity, const WindStub& stub) {
        if (state->ready()) {
            state->set_wind(state->home().index,
                            std::make_shared<water::SteadyWind>(stub.speed, stub.heading * pi / 180.0));
        }
    });

    if (auto* renderer = services(world).find<render::Renderer>()) {
        renderer->add_extractor("universe_sky",
                                [state](const World& w, render::RenderWorld& out) { extract_sky(w, *state, out); });
        // The sea under the camera (ADR 0110): its canonical waves for the OceanSurface feature, and the medium.
        auto extraction = std::make_shared<OceanExtraction>();
        renderer->add_extractor("universe_ocean", [state, extraction](const World& w, render::RenderWorld& out) {
            extract_ocean(w, *state, *extraction, out);
        });
        renderer->add_feature(std::make_unique<render::OceanSurface>());
        // Lakes and rivers (ADR 0148): the eroded regions' water, drawn after the sea.
        auto inland = std::make_shared<InlandExtraction>();
        renderer->add_extractor("universe_inland_water", [state, inland](const World& w, render::RenderWorld& out) {
            extract_inland_water(w, *state, *inland, out);
        });
        renderer->add_feature(std::make_unique<render::InlandWaterSurface>());
        // The clouds of the sky's body from its canonical weather (VCH-186).
        auto clouds = std::make_shared<CloudExtraction>();
        renderer->add_extractor("universe_clouds", [state, clouds](const World& w, render::RenderWorld& out) {
            extract_clouds(w, *state, *clouds, out);
        });
        // A loading screen waits for the weather maps and the shore around the camera (ADR 0127).
        if (auto* checks = services(world).find<LoadingChecks>()) {
            checks->add("clouds", "Clouds", [clouds](World&) {
                LoadingProgress p;
                if (clouds->cube_build || clouds->local_build) {
                    p.ready = false;
                    p.fraction = 0.5;
                    p.detail = "the weather maps";
                }
                return p;
            });
            checks->add("shore", "Shore", [extraction](World&) {
                LoadingProgress p;
                if (extraction->shores.baking()) {
                    p.ready = false;
                    p.fraction = 0.5;
                    p.detail = "the ground under the sea";
                }
                return p;
            });
        }
    }
}

}  // namespace veach::space
