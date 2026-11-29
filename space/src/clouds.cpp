// The clouds of the toolbox's bodies (docs/specs/clouds/spec.md, VCH-186): the renderer's CloudFrame from the
// canonical weather (ADR 0112) of the sky's body, so the drawn clouds are where the weather says there is cloud, rain
// falls from the darkest and thickest, and clear sky stays clear. Visual tier: the maps are the canonical channels at
// texel centers; the shapes inside a column are the renderer's.

#include "clouds_internal.hpp"

#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>
#include <veach/core/log.hpp>
#include <veach/render/clouds.hpp>
#include <veach/render/ocean.hpp>
#include <veach/space/surface.hpp>
#include <veach/space/universe.hpp>
#include <veach/space/weather_module.hpp>
#include <veach/water/ocean.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace veach::space {

namespace {

constexpr double pi = 3.14159265358979323846;
/// Texels a side of the whole-body map (one per sim-cell column at level 5: 32) and of the map around the camera.
constexpr std::uint32_t cube_size = 32;
constexpr std::uint32_t local_size = 64;
/// How often the maps follow the weather: every 10 minutes of the universe's clock (the whole body), 2 (near the
/// camera). The weather's systems drift over hours; its convection cells change within an hour.
constexpr std::int64_t cube_every_ticks = 10 * 60 * 60;
constexpr std::int64_t local_every_ticks = 2 * 60 * 60;

render::CloudColumn column_of(const WeatherSample& w) {
    render::CloudColumn c;
    c.cover = static_cast<float>(w.cloud_cover);
    c.kind = render::cloud_kind(c.cover, static_cast<float>(w.cloud_type));
    c.rain = render::cloud_rain(static_cast<float>(w.precipitation));
    c.storm = static_cast<float>(w.storm);
    return c;
}

/// The columns at body-fixed unit `directions`, at the weather's `tick`, on the job system. Where a column has no
/// cloud, its heights are the defaults' (the shell must still have a shape there).
std::vector<render::CloudColumn> sample(const WeatherModel& model, const WeatherTick& tick,
                                        const std::vector<math::dvec3>& directions, double radius,
                                        const render::CloudColumn& defaults, const PlanetTerrain* planet, double sea_m,
                                        double s_a, JobSystem* jobs) {
    std::vector<render::CloudColumn> out(directions.size());
    auto body = [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            const WeatherSample w = model.sample(tick, directions[i] * radius, 10.0);
            render::CloudColumn c = column_of(w);
            // The weather's heights are above the ground (or the sea over it); the renderer's are above the radius.
            double ground = sea_m;
            if (planet != nullptr) {
                ground = std::max(ground, planet->query(directions[i] * radius).height_m);
            } else {
                ground = std::max(ground, 0.0);
            }
            if (w.cloud_cover > 0.02 && w.cloud_top > w.cloud_base) {
                // Cumulus need room to dome: at least 2 km (times s_a) where the clouds are cumuliform, or the
                // formations' cells, a km or two wide, flatten into pancakes (visual tier: the weather's top is where
                // the air stops convecting, a deck's).
                const double cumuliform = std::clamp((static_cast<double>(c.kind) - 0.3) / 0.2, 0.0, 1.0);
                const double depth = std::max(w.cloud_top - w.cloud_base, 2000.0 * s_a * cumuliform);
                c.base_m = static_cast<float>(ground + w.cloud_base);
                c.top_m = static_cast<float>(ground + w.cloud_base + depth);
            } else {
                c.base_m = static_cast<float>(ground) + defaults.base_m;
                c.top_m = static_cast<float>(ground) + defaults.top_m;
            }
            out[i] = c;
        }
    };
    if (jobs != nullptr) {
        jobs->parallel_for("clouds: weather map", directions.size(), 64, body);
    } else {
        body(0, directions.size());
    }
    return out;
}

/// The aurora's data from the records (a first rule; the Aurora component overrides it): a dynamo field on bodies
/// with a large molten core that spin fast enough (rocky and gas planets alike), the star's activity from its
/// temperature (cool stars flare more) on an 11-year cycle, and the stellar wind thinning with the square root of the
/// light the body gets (Earth: 1).
struct AuroraData {
    float intensity = 0.0f;
    float activity = 0.4f;
    math::dvec3 pole{0.0, 1.0, 0.0};
};

AuroraData aurora_data(const StarSystem& system, const RealizedBody& body, double day_s, double illuminance_lux,
                       double time_s) {
    AuroraData a;
    if (!body.atmosphere) {
        return a;
    }
    const double physical = system.scale.s_p > 0.0 ? body.radius / system.scale.s_p : body.radius;
    const double size = std::clamp((physical / 6.371e6 - 0.3) / 0.7, 0.0, 3.0);  // Mars-sized and below: none
    const double spin = 1.0 / (1.0 + std::abs(day_s) / (60.0 * 3600.0));         // Venus-slow: weak
    const double field = std::min(size * spin * 1.4, 2.0);
    const double wind = std::clamp(std::sqrt(std::max(illuminance_lux, 0.0) / 128000.0), 0.1, 3.0);
    const double star = std::clamp(1.0 + (5800.0 - system.star_temperature) / 4000.0, 0.6, 1.8);
    const std::uint64_t h = hash(system.config.seed, hash_id("space:aurora"), body.address);
    const double phase = static_cast<double>(h & 0xFFFFu) / 65536.0;
    const double cycle = 0.5 + 0.5 * std::sin(2.0 * pi * (time_s / (11.0 * 365.25 * 86400.0) + phase));
    a.activity = static_cast<float>(std::clamp(0.25 + 0.35 * cycle * star, 0.0, 1.0));
    a.intensity = static_cast<float>(field * wind * star);
    // The magnetic pole: 10 degrees off the spin axis (+Y), at a seeded longitude.
    const double longitude = 2.0 * pi * static_cast<double>((h >> 16) & 0xFFFFu) / 65536.0;
    const double tilt = 10.0 * pi / 180.0;
    a.pole = math::dvec3(std::sin(tilt) * std::cos(longitude), std::cos(tilt), std::sin(tilt) * std::sin(longitude));
    return a;
}

}  // namespace

void extract_clouds(const World& world, const UniverseWorld& u, CloudExtraction& x, render::RenderWorld& out) {
    if (!u.ready() || out.views.empty() || !out.sky.planet) {
        return;
    }
    std::optional<Clouds> look;
    world.each([&](const Clouds& c) {
        if (!look) {
            look = c;
        }
    });
    if (look && !look->enabled) {
        out.emplace<render::CloudFrame>(render::CloudFrame{.look = *look});  // off: an explicit frame with none
        return;
    }
    auto* weather = services(world).find<Weather>();
    if (weather == nullptr) {
        return;
    }
    const StarSystem& system = u.system();
    const render::RenderView& view = out.views.front();
    const math::dvec3 camera = out.space.origin + math::dvec3(view.position);
    const Entity render_frame = out.space.frame != 0 ? Entity(world, out.space.frame) : Entity{};
    // The sky's body: the one whose air the sky is (the nearest with air, as extract_sky chose it).
    const RealizedBody* best = nullptr;
    double best_score = std::numeric_limits<double>::infinity();
    std::optional<FramePose> best_pose;
    for (const RealizedBody& b : system.bodies) {
        if (!b.atmosphere || b.index >= u.frames_.size()) {
            continue;
        }
        const Entity fixed(world, u.frames_.at(b.index).fixed);
        const auto pose = frame_pose(world, fixed, render_frame);
        if (!pose) {
            continue;
        }
        const double score = (math::length(pose->position - camera) - b.radius) / b.radius;
        if (score < best_score) {
            best_score = score;
            best = &b;
            best_pose = *pose;
        }
    }
    if (best == nullptr) {
        return;
    }
    const std::shared_ptr<const WeatherModel> model = weather->model(best->index);
    if (!model || !model->atmosphere()) {
        return;
    }
    const RealizedBody& body = *best;
    const double radius = body.radius;
    const double s_a = system.scale.s_a;
    render::CloudFrame f;
    f.look = look.value_or(Clouds{});
    f.render_from_body = best_pose->rotation;
    f.camera_body = math::transpose(best_pose->rotation) * (camera - best_pose->position);
    f.scale = static_cast<float>(s_a);
    f.time_s = static_cast<double>(u.tick()) / 60.0;
    f.uniform = render::CloudColumn{.cover = 0.0f,
                                    .kind = 0.5f,
                                    .rain = 0.0f,
                                    .storm = 0.0f,
                                    .base_m = static_cast<float>(1000.0 * s_a),
                                    .top_m = static_cast<float>(3500.0 * s_a)};
    if (x.body != body.index || x.system != &system) {
        x = CloudExtraction{};
        x.body = body.index;
        x.system = &system;
    }
    JobSystem* jobs = services(world).find<JobSystem>();
    const std::shared_ptr<const PlanetTerrain> planet = u.planet(body.index);
    const std::shared_ptr<const water::Ocean> ocean = u.ocean(body.index);
    const double sea_m = ocean ? ocean->desc().radius_m - radius : -1.0e9;
    const std::int64_t tick = u.tick();
    const math::dvec3 up = math::normalize(f.camera_body);

    // ---- the whole body, every 10 minutes.
    if (!x.cube || tick - x.cube_tick >= cube_every_ticks || tick < x.cube_tick) {
        const WeatherTick w = model->at(tick);
        std::vector<math::dvec3> directions;
        directions.reserve(std::size_t{6} * cube_size * cube_size * 9);
        // 3 x 3 samples per texel, averaged: the weather's convective cells are finer than a texel, and one sample
        // each would alias them into blocks from orbit.
        constexpr std::uint32_t sub = 3;
        for (std::uint32_t face = 0; face < 6; ++face) {
            for (std::uint32_t j = 0; j < cube_size; ++j) {
                for (std::uint32_t i = 0; i < cube_size; ++i) {
                    for (std::uint32_t k = 0; k < sub * sub; ++k) {
                        const double s =
                            (static_cast<double>(i) + (static_cast<double>(k % sub) + 0.5) / sub) / cube_size * 2.0 -
                            1.0;
                        const double t =
                            (static_cast<double>(j) + (static_cast<double>(k / sub) + 0.5) / sub) / cube_size * 2.0 -
                            1.0;
                        directions.push_back(render::cloud_cube_direction(face, s, t));
                    }
                }
            }
        }
        const std::vector<render::CloudColumn> fine =
            sample(*model, w, directions, radius, f.uniform, planet.get(), sea_m, s_a, jobs);
        std::vector<render::CloudColumn> mean(fine.size() / (sub * sub));
        for (std::size_t n = 0; n < mean.size(); ++n) {
            render::CloudColumn m{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
            for (std::uint32_t k = 0; k < sub * sub; ++k) {
                const render::CloudColumn& c = fine[n * sub * sub + k];
                m.cover += c.cover;
                m.kind += c.kind;
                m.rain += c.rain;
                m.storm += c.storm;
                m.base_m += c.base_m;
                m.top_m = std::max(m.top_m, c.top_m);
            }
            const float inv = 1.0f / static_cast<float>(sub * sub);
            m.cover *= inv;
            m.kind *= inv;
            m.rain *= inv;
            m.storm *= inv;
            m.base_m *= inv;
            mean[n] = m;
        }
        x.cube = std::make_shared<const std::vector<render::CloudColumn>>(std::move(mean));
        x.cube_tick = tick;
        ++x.serial;
        x.cube_key = x.serial;
    }
    f.cube = render::CloudWeatherMap{.size = cube_size, .faces = 6, .columns = x.cube, .key = x.cube_key};

    // ---- around the camera, every 2 minutes or when the camera nears its edge: three times the clouds' horizon.
    const double top = 3500.0 * s_a;
    const double height = std::max(math::length(f.camera_body) - radius, 0.0);
    const double horizon = std::sqrt(2.0 * radius * (height + top)) + std::sqrt(2.0 * radius * top);
    const double extent = std::clamp(3.0 * horizon, 40000.0 * s_a, 0.5 * radius);
    const double away = x.local ? std::acos(std::clamp(math::dot(up, x.local_center), -1.0, 1.0)) * radius : 1e30;
    if (!x.local || tick - x.local_tick >= local_every_ticks || tick < x.local_tick || away > 0.2 * x.local_extent ||
        extent > 1.5 * x.local_extent || extent < 0.5 * x.local_extent) {
        render::CloudWeatherMap m;
        m.size = local_size;
        m.faces = 1;
        m.center = up;
        render::ocean_shore_axes(up, m.e1, m.e2);
        m.extent_m = extent;
        const WeatherTick w = model->at(tick);
        std::vector<math::dvec3> directions;
        directions.reserve(std::size_t{local_size} * local_size);
        for (std::uint32_t j = 0; j < local_size; ++j) {
            for (std::uint32_t i = 0; i < local_size; ++i) {
                directions.push_back(render::cloud_square_direction(m, radius, i, j));
            }
        }
        x.local = std::make_shared<const std::vector<render::CloudColumn>>(
            sample(*model, w, directions, radius, f.uniform, planet.get(), sea_m, s_a, jobs));
        x.local_tick = tick;
        x.local_center = up;
        x.local_extent = extent;
        x.local_e1 = m.e1;
        x.local_e2 = m.e2;
        ++x.serial;
        x.local_key = x.serial;
    }
    f.local = render::CloudWeatherMap{.size = local_size,
                                      .faces = 1,
                                      .columns = x.local,
                                      .key = x.local_key,
                                      .center = x.local_center,
                                      .e1 = x.local_e1,
                                      .e2 = x.local_e2,
                                      .extent_m = x.local_extent};

    // ---- the wind at the clouds' height over the camera carries their shapes (the Clouds component's, if it sets
    // one, in the local north-east frame).
    const WeatherTick& w_now = weather->at(body.index, tick);
    const WeatherModel::Air air = model->air(w_now, up * radius, 0.5 * (1000.0 + 3500.0) * s_a);
    math::dvec3 wind = air.wind;
    if (const auto own = render::cloud_component_wind(f.look)) {
        // North along the body's +Y projected on the tangent plane, east = north x up... as the Sky's frame: x east,
        // -z north.
        math::dvec3 north = math::dvec3(0.0, 1.0, 0.0) - up * up.y;
        north = math::length(north) > 1e-9 ? math::normalize(north) : math::dvec3(0.0, 0.0, -1.0);
        const math::dvec3 east = math::cross(north, up);
        wind = east * own->x - north * own->z;
    }
    f.wind = math::vec3(wind);
    f.drift_m = x.drift.advance(tick, wind);

    // ---- the aurora.
    const render::PlanetSun& sun = out.sky.planet->suns.at(0);
    const double lux = static_cast<double>(std::max({sun.illuminance.x, sun.illuminance.y, sun.illuminance.z}));
    const AuroraData a = aurora_data(system, body, model->body().day_s, lux, f.time_s);
    f.magnetic_pole = a.pole;
    f.aurora_intensity = a.intensity;
    f.aurora_activity = a.activity;
    world.each([&](const Aurora& c) {
        f.aurora = c;
        if (!c.enabled) {
            f.aurora_intensity = 0.0f;
        } else if (c.intensity >= 0.0f) {
            f.aurora_intensity = c.intensity;
        }
        if (c.activity >= 0.0f) {
            f.aurora_activity = c.activity;
        }
    });
    if (!look) {
        // Without a Clouds component the toolbox's bodies still have their weather's clouds.
        f.look = Clouds{};
    }
    out.emplace<render::CloudFrame>(std::move(f));
}

}  // namespace veach::space
