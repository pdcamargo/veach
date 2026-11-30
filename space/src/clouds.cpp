// The clouds of the toolbox's bodies (docs/specs/clouds/spec.md, VCH-186): the renderer's CloudFrame from the
// canonical weather (ADR 0112) of the sky's body, so the drawn clouds are where the weather says there is cloud, rain
// falls from the darkest and thickest, and clear sky stays clear. Visual tier: the maps are the canonical channels at
// texel centers; the shapes inside a column are the renderer's.

#include "clouds_internal.hpp"

#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>
#include <veach/core/log.hpp>
#include <veach/ecs/interpolation.hpp>
#include <veach/platform/platform.hpp>
#include <veach/render/clouds.hpp>
#include <veach/render/ocean.hpp>
#include <veach/space/surface.hpp>
#include <veach/space/universe.hpp>
#include <veach/space/weather_module.hpp>
#include <veach/space/weather_override.hpp>
#include <veach/water/ocean.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace veach::space {

namespace {

constexpr double pi = 3.14159265358979323846;
/// Texels a side of the whole-body map (two per sim-cell column at level 5) and of the map around the camera, and the
/// weather samples averaged per texel a side (the weather's convective cells are finer than either: one sample each
/// would alias them into blocks).
constexpr std::uint32_t cube_size = 64;
constexpr std::uint32_t cube_sub = 2;
constexpr std::uint32_t local_size = 128;
constexpr std::uint32_t local_sub = 2;
/// The map around the camera reaches three times the clouds' horizon (hundreds of km on the ground at s = 0.1) but
/// its texels crowd toward the camera, five times finer there than even (render::cloud_square_warp): a thunderstorm
/// cell of the canonical weather, a few km wide at s = 0.1, is resolved overhead instead of averaged into the
/// broken cumulus around it (texels of about 440 m there at the ground at s = 0.1, 11 km at the rim). The wider
/// texels toward the rim average more samples (cloud_local_samples_across), or the weather's convective lattice
/// aliased into rings around the camera.
constexpr double local_focus = 4.0;
/// The map is rebuilt around the camera once it is this share of the map's side away from its center: within it,
/// the texels over the camera stay at least three times finer than even.
constexpr double local_recenter = 0.03;
/// How often the maps follow the weather: every 10 minutes of the universe's clock (the whole body), 2 (near the
/// camera). The weather's systems drift over hours; its convection cells change within an hour.
constexpr std::int64_t cube_every_ticks = 10 * 60 * 60;
constexpr std::int64_t local_every_ticks = 2 * 60 * 60;

/// v turned by `angle` (rad) about unit `axis` (counterclockwise seen from the axis' tip).
math::dvec3 turn(const math::dvec3& v, const math::dvec3& axis, double angle) {
    const double c = std::cos(angle);
    const double s = std::sin(angle);
    return v * c + math::cross(axis, v) * s + axis * (math::dot(axis, v) * (1.0 - c));
}

render::CloudColumn column_of(const WeatherSample& w) {
    render::CloudColumn c;
    // The weather's own cover: the towers keep their gaps; where it rains the renderer closes the deck under them
    // (cloud_drawn_cover, clouds.slang's rain_deck).
    c.cover = static_cast<float>(w.cloud_cover);
    c.kind = render::cloud_kind(c.cover, static_cast<float>(w.cloud_type));
    c.rain = render::cloud_rain(static_cast<float>(w.precipitation));
    c.storm = static_cast<float>(w.storm);
    return c;
}

/// Uniform runs of `per` samples: the starts sample() and average() take.
std::vector<std::uint32_t> uniform_runs(std::size_t count, std::uint32_t per) {
    std::vector<std::uint32_t> starts(count / per + 1);
    for (std::size_t g = 0; g < starts.size(); ++g) {
        starts[g] = static_cast<std::uint32_t>(g * per);
    }
    return starts;
}

/// The columns at body-fixed unit `directions`, at the weather's `tick`, on the job system. Where a column has no
/// cloud, its heights are the defaults' (the shell must still have a shape there). Directions come in runs (a texel's
/// samples, run g from starts[g] to starts[g + 1]): the ground is queried once per run, at its first.
std::vector<render::CloudColumn> sample(const WeatherModel& model, const WeatherTick& tick,
                                        const std::vector<math::dvec3>& directions, double radius,
                                        const render::CloudColumn& defaults, const PlanetTerrain* planet, double sea_m,
                                        double s_a, JobSystem* jobs, const std::vector<std::uint32_t>& starts) {
    std::vector<render::CloudColumn> out(directions.size());
    std::vector<double> grounds(starts.size() - 1);
    std::vector<std::uint32_t> run_of(directions.size());
    for (std::size_t g = 0; g + 1 < starts.size(); ++g) {
        std::fill(run_of.begin() + starts[g], run_of.begin() + starts[g + 1], static_cast<std::uint32_t>(g));
    }
    auto heights = [&](std::size_t begin, std::size_t end) {
        for (std::size_t g = begin; g < end; ++g) {
            double ground = sea_m;
            if (planet != nullptr) {
                ground = std::max(ground, planet->query(directions[starts[g]] * radius).height_m);
            } else {
                ground = std::max(ground, 0.0);
            }
            grounds[g] = ground;
        }
    };
    auto body = [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            // The weather the clouds over here show comes from up the systems' spirals (visual tier).
            const math::dvec3 source = cloud_weather_place(tick, directions[i]);
            const WeatherSample w = model.sample(tick, source * radius, 10.0);
            render::CloudColumn c = column_of(w);
            math::dvec3 east;
            math::dvec3 north;
            render::cloud_map_axes(directions[i], east, north);
            c.flow_east = static_cast<float>(math::dot(source - directions[i], east));
            c.flow_north = static_cast<float>(math::dot(source - directions[i], north));
            // The weather's heights are above the ground (or the sea over it); the renderer's are above the radius.
            const double ground = grounds[run_of[i]];
            c.ground_m = static_cast<float>(ground);
            if (w.cloud_cover > 0.02 && w.cloud_top > w.cloud_base) {
                c.base_m = static_cast<float>(ground + w.cloud_base);
                c.top_m = static_cast<float>(ground + cloud_drawn_top(w, s_a));
            } else {
                c.base_m = static_cast<float>(ground) + defaults.base_m;
                c.top_m = static_cast<float>(ground) + defaults.top_m;
            }
            out[i] = c;
        }
    };
    if (jobs != nullptr) {
        jobs->parallel_for("clouds: ground under the map", grounds.size(), 16, heights);
        jobs->parallel_for("clouds: weather map", directions.size(), 64, body);
    } else {
        heights(0, grounds.size());
        body(0, directions.size());
    }
    return out;
}

/// Each run of columns (starts as sample()'s) averaged into one texel: cover, kind, rain, storm, base, flow and ground
/// their means, the top their highest.
std::vector<render::CloudColumn> average(const std::vector<render::CloudColumn>& fine,
                                         const std::vector<std::uint32_t>& starts) {
    std::vector<render::CloudColumn> mean(starts.size() - 1);
    for (std::size_t n = 0; n < mean.size(); ++n) {
        render::CloudColumn m{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        const std::uint32_t per = starts[n + 1] - starts[n];
        for (std::uint32_t k = 0; k < per; ++k) {
            const render::CloudColumn& c = fine[starts[n] + k];
            m.cover += c.cover;
            m.kind += c.kind;
            m.rain += c.rain;
            m.storm += c.storm;
            m.base_m += c.base_m;
            m.top_m = std::max(m.top_m, c.top_m);
            m.flow_east += c.flow_east;
            m.flow_north += c.flow_north;
            m.ground_m += c.ground_m;
        }
        const float inv = 1.0f / static_cast<float>(per);
        m.cover *= inv;
        m.kind *= inv;
        m.rain *= inv;
        m.storm *= inv;
        m.base_m *= inv;
        m.flow_east *= inv;
        m.flow_north *= inv;
        m.ground_m *= inv;
        mean[n] = m;
    }
    return mean;
}

/// Smooths each square face of `size`² columns with a 3 × 3 binomial filter (edges clamped): cover, kind, rain,
/// storm and heights. A texel's few weather samples still hold a convective cell or two; unsmoothed, texels show as
/// squares from orbit once the clouds' structure sharpens them.
void smooth_faces(std::vector<render::CloudColumn>& columns, std::uint32_t size) {
    const std::vector<render::CloudColumn> in = columns;
    const std::size_t faces = columns.size() / (std::size_t{size} * size);
    const auto at = [&](std::size_t face, std::int64_t i, std::int64_t j) -> const render::CloudColumn& {
        const auto n = static_cast<std::int64_t>(size);
        i = std::clamp<std::int64_t>(i, 0, n - 1);
        j = std::clamp<std::int64_t>(j, 0, n - 1);
        return in[face * size * size + static_cast<std::size_t>(j * n + i)];
    };
    for (std::size_t face = 0; face < faces; ++face) {
        for (std::int64_t j = 0; j < static_cast<std::int64_t>(size); ++j) {
            for (std::int64_t i = 0; i < static_cast<std::int64_t>(size); ++i) {
                float cover = 0.0f;
                float kind = 0.0f;
                float rain = 0.0f;
                float storm = 0.0f;
                float base = 0.0f;
                float top = 0.0f;
                for (std::int64_t dj = -1; dj <= 1; ++dj) {
                    for (std::int64_t di = -1; di <= 1; ++di) {
                        const float w = static_cast<float>((2 - std::abs(di)) * (2 - std::abs(dj))) / 16.0f;
                        const render::CloudColumn& c = at(face, i + di, j + dj);
                        cover += c.cover * w;
                        kind += c.kind * w;
                        rain += c.rain * w;
                        storm += c.storm * w;
                        base += c.base_m * w;
                        top += c.top_m * w;
                    }
                }
                render::CloudColumn& out = columns[face * size * size + static_cast<std::size_t>(j * size + i)];
                out.cover = cover;
                out.kind = kind;
                out.rain = rain;
                out.storm = storm;
                out.base_m = base;
                out.top_m = top;
            }
        }
    }
}

/// What a map's columns are sampled from, held by value so a background job can build it while frames go on.
struct MapInputs {
    std::shared_ptr<const WeatherModel> model;
    WeatherTick weather;
    double radius = 0.0;
    render::CloudColumn uniform;
    std::shared_ptr<const PlanetTerrain> planet;
    double sea_m = 0.0;
    double s_a = 1.0;
};

/// The whole-body map: cube_size² texels on each of six faces, cube_sub² samples averaged per texel, smoothed.
std::vector<render::CloudColumn> cube_columns(const MapInputs& in, JobSystem* jobs) {
    std::vector<math::dvec3> directions;
    directions.reserve(std::size_t{6} * cube_size * cube_size * cube_sub * cube_sub);
    // Samples per texel, averaged: the weather's convective cells are finer than a texel, and one sample each would
    // alias them into blocks from orbit.
    constexpr std::uint32_t sub = cube_sub;
    for (std::uint32_t face = 0; face < 6; ++face) {
        for (std::uint32_t j = 0; j < cube_size; ++j) {
            for (std::uint32_t i = 0; i < cube_size; ++i) {
                for (std::uint32_t k = 0; k < sub * sub; ++k) {
                    const double s =
                        (static_cast<double>(i) + (static_cast<double>(k % sub) + 0.5) / sub) / cube_size * 2.0 - 1.0;
                    const double t =
                        (static_cast<double>(j) + (static_cast<double>(k / sub) + 0.5) / sub) / cube_size * 2.0 - 1.0;
                    directions.push_back(render::cloud_cube_direction(face, s, t));
                }
            }
        }
    }
    const std::vector<std::uint32_t> runs = uniform_runs(directions.size(), sub * sub);
    const std::vector<render::CloudColumn> fine =
        sample(*in.model, in.weather, directions, in.radius, in.uniform, in.planet.get(), in.sea_m, in.s_a, jobs, runs);
    std::vector<render::CloudColumn> mean = average(fine, runs);
    smooth_faces(mean, cube_size);
    return mean;
}

}  // namespace

std::uint32_t cloud_local_samples_across(std::uint32_t texel) {
    // The texel's width over the map's center texels' (1 + focus over the warp's slope there), times two.
    const double u = (static_cast<double>(texel) + 0.5) / local_size * 2.0 - 1.0;
    const double x = std::abs(render::cloud_square_unwarp(u, local_focus));
    const double slope = (1.0 + local_focus) / ((1.0 + local_focus * x) * (1.0 + local_focus * x));
    const double wide = (1.0 + local_focus) / slope;
    return static_cast<std::uint32_t>(std::clamp(std::ceil(local_sub * wide / (1.0 + local_focus) * 1.25), 2.0, 6.0));
}

CloudLocalSamples cloud_local_samples(const math::dvec3& center, const math::dvec3& e1, const math::dvec3& e2,
                                      double extent_m, double radius_m) {
    CloudLocalSamples out;
    out.starts.reserve(std::size_t{local_size} * local_size + 1);
    const double n = static_cast<double>(local_size);
    const double half = 0.5 * extent_m / radius_m;
    // Evenly over each texel in the map's own (warped) coordinates, then where those are on the body.
    const auto at = [&](std::uint32_t texel, std::uint32_t k, std::uint32_t across) {
        const double u = (static_cast<double>(texel) + (static_cast<double>(k) + 0.5) / across) / n * 2.0 - 1.0;
        return render::cloud_square_unwarp(u, local_focus) * half;
    };
    for (std::uint32_t j = 0; j < local_size; ++j) {
        const std::uint32_t nj = cloud_local_samples_across(j);
        for (std::uint32_t i = 0; i < local_size; ++i) {
            const std::uint32_t ni = cloud_local_samples_across(i);
            out.starts.push_back(static_cast<std::uint32_t>(out.directions.size()));
            for (std::uint32_t b = 0; b < nj; ++b) {
                for (std::uint32_t a = 0; a < ni; ++a) {
                    out.directions.push_back(math::normalize(center + e1 * at(i, a, ni) + e2 * at(j, b, nj)));
                }
            }
        }
    }
    out.starts.push_back(static_cast<std::uint32_t>(out.directions.size()));
    return out;
}

namespace {

/// The map around `center` (axes e1, e2), `extent_m` a side: local_size² texels of local_sub² samples, smoothed.
std::vector<render::CloudColumn> local_columns(const MapInputs& in, const math::dvec3& center, const math::dvec3& e1,
                                               const math::dvec3& e2, double extent_m, JobSystem* jobs) {
    const CloudLocalSamples samples = cloud_local_samples(center, e1, e2, extent_m, in.radius);
    const std::vector<render::CloudColumn> fine =
        sample(*in.model, in.weather, samples.directions, in.radius, in.uniform, in.planet.get(), in.sea_m, in.s_a,
               jobs, samples.starts);
    std::vector<render::CloudColumn> mean = average(fine, samples.starts);
    smooth_faces(mean, local_size);
    return mean;
}

/// Extractions between launching a map's rebuild and installing it: the build (a few tens of ms of jobs) runs in the
/// background meanwhile. Fixed, so a headless run installs it on the same frame every time.
constexpr std::uint64_t map_build_frames = 6;

/// Builds on a background job: `build` fills the map's columns.
template <typename Build>
std::unique_ptr<CloudMapBuild> launch_map(JobSystem& jobs, std::uint64_t now, std::int64_t tick, Build build) {
    auto b = std::make_unique<CloudMapBuild>();
    b->tick = tick;
    b->ready_at = now + map_build_frames;
    b->group = std::make_unique<TaskGroup>(jobs, JobPriority::background);
    CloudMapBuild* out = b.get();
    b->group->run("clouds: weather map", [out, build = std::move(build), &jobs] { out->columns = build(&jobs); });
    return b;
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

double cloud_drawn_cover(const WeatherSample& w) {
    // Rain falls from a closed sky: from 0.3 mm/h the cover closes, overcast from 3 mm/h (a thunderstorm's cell is a
    // cumulonimbus overhead with its anvil, not towers in a blue sky).
    const double t = std::clamp((w.precipitation - 0.3) / 2.7, 0.0, 1.0);
    const double wet = t * t * (3.0 - 2.0 * t);
    return w.cloud_cover + (1.0 - w.cloud_cover) * wet;
}

double cloud_drawn_top(const WeatherSample& w, double s_a) {
    if (!(w.cloud_cover > 0.02 && w.cloud_top > w.cloud_base)) {
        return 0.0;
    }
    // Cumulus need room to dome: at least 2 km (times s_a) where the clouds are cumuliform, or the formations' cells, a
    // km or two wide, flatten into pancakes (visual tier: the weather's top is where the air stops convecting, a
    // deck's).
    const double kind = render::cloud_kind(static_cast<float>(cloud_drawn_cover(w)), static_cast<float>(w.cloud_type));
    const double cumuliform = std::clamp((kind - 0.3) / 0.2, 0.0, 1.0);
    return w.cloud_base + std::max(w.cloud_top - w.cloud_base, 2000.0 * s_a * cumuliform);
}

WeatherSample weather_under_clouds(const World& world, Weather& weather, std::uint32_t body,
                                   const math::dvec3& position, double height, std::int64_t tick, double s_a) {
    const double r = math::length(position);
    const math::dvec3 up = r > 0.0 ? position / r : math::dvec3(0.0, 1.0, 0.0);
    WeatherSample s = weather.sample(body, cloud_weather_place(weather.at(body, tick), up) * r, height, tick);
    // Forced weather, here (the clouds blend it over the swirled weather where it is drawn).
    if (const auto* universe = services(world).find<UniverseWorld>(); universe != nullptr && universe->ready()) {
        const std::vector<ActiveWeatherOverride> overrides = weather_overrides(world, *universe, body);
        if (!overrides.empty()) {
            apply_weather_overrides(overrides, position, universe->system().bodies.at(body).radius, s_a, s);
        }
    }
    const bool falls = s.precipitation_kind != Precipitation::none;
    if (falls && height > cloud_drawn_top(s, s_a)) {
        // Above the clouds nothing falls from them.
        s.precipitation = 0.0;
        s.precipitation_kind = Precipitation::none;
    }
    std::optional<Clouds> look;
    world.each([&](const Clouds& c) {
        if (!look) {
            look = c;
        }
    });
    if (look && falls) {
        if (!look->enabled || look->coverage == 0.0f) {
            s.precipitation = 0.0;
            s.precipitation_kind = Precipitation::none;
        } else if (look->precipitation >= 0.0f) {
            const double rain = std::clamp(static_cast<double>(look->precipitation), 0.0, 0.99);
            s.precipitation = -3.0 * std::log(1.0 - rain);
            if (s.precipitation < 0.05) {
                s.precipitation = 0.0;
                s.precipitation_kind = Precipitation::none;
            }
        }
    }
    return s;
}

math::dvec3 cloud_weather_place(const WeatherTick& w, const math::dvec3& up) {
    math::dvec3 source = up;
    for (const PressureSystem& s : w.systems) {
        if (s.intensity < 0.02 || s.radius <= 0.0) {
            continue;
        }
        const math::dvec3 d = source - s.center;
        const double q = math::dot(d, d) / (s.radius * s.radius);
        if (q >= 1.0) {
            continue;
        }
        // Cyclonic: counterclockwise seen from above in the north, clockwise in the south; highs the other way and
        // gently. Turned most at the center, nothing at the rim: bands wind into spirals, a shield into a comma. The
        // core turns almost as one (the turn is flat at the center): a turn that kept changing toward the center wound
        // the cover into tight rings there, which the map around the camera resolves.
        const double hemisphere = s.center.y / std::sqrt(s.center.y * s.center.y + 0.01);
        const double wind = s.kind == PressureKind::tropical ? 3.6 : (s.kind == PressureKind::low ? 2.8 : 0.7);
        const double fall = 1.0 - q;
        const double angle = s.sense * hemisphere * wind * s.intensity * fall * fall;
        source = turn(source, s.center, -angle);
    }
    return math::normalize(source);
}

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
    const std::pair<std::int64_t, double> shown = shown_tick(world, u);  // the moment the frame shows
    f.time_s = (static_cast<double>(shown.first) + shown.second) / 60.0;
    if (const RenderTime* r = world.try_get<RenderTime>()) {
        f.frame_s = static_cast<float>(r->delta);
    }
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

    // The maps are rebuilt on background jobs and installed a few extractions later (VCH-170: a whole-body map is
    // about 100,000 weather samples, and time warp makes it due every few frames); a map that does not exist yet is
    // built now.
    ++x.extractions;
    const auto inputs_now = [&] {
        return MapInputs{.model = model,
                         .weather = model->at(tick),
                         .radius = radius,
                         .uniform = f.uniform,
                         .planet = planet,
                         .sea_m = sea_m,
                         .s_a = s_a};
    };
    // Headless runs wait for a late build (frame-exact images); windowed ones keep the old map until it is done.
    const Platform* platform = services(world).find<Platform>();
    const bool exact = platform == nullptr || platform->backend() == PlatformBackend::headless;
    const auto installs = [&](std::unique_ptr<CloudMapBuild>& b) {
        if (!b || x.extractions < b->ready_at) {
            return false;
        }
        if (!exact && !b->group->done()) {
            return false;
        }
        b->group->wait();  // done long ago, unless the machine is swamped
        return true;
    };

    // ---- the whole body, every 10 minutes.
    if (installs(x.cube_build)) {
        x.cube = std::make_shared<const std::vector<render::CloudColumn>>(std::move(x.cube_build->columns));
        x.cube_tick = x.cube_build->tick;
        ++x.serial;
        x.cube_key = x.serial;
        x.cube_build.reset();
    }
    if (!x.cube_build && (!x.cube || tick - x.cube_tick >= cube_every_ticks || tick < x.cube_tick)) {
        if (!x.cube || jobs == nullptr) {
            x.cube = std::make_shared<const std::vector<render::CloudColumn>>(cube_columns(inputs_now(), jobs));
            x.cube_tick = tick;
            ++x.serial;
            x.cube_key = x.serial;
        } else {
            x.cube_build = launch_map(*jobs, x.extractions, tick,
                                      [inputs = inputs_now()](JobSystem* j) { return cube_columns(inputs, j); });
        }
    }
    f.cube = render::CloudWeatherMap{.size = cube_size, .faces = 6, .columns = x.cube, .key = x.cube_key};

    // ---- around the camera, every 2 minutes or when the camera nears its edge: three times the clouds' horizon.
    const double top = 3500.0 * s_a;
    const double height = std::max(math::length(f.camera_body) - radius, 0.0);
    const double horizon = std::sqrt(2.0 * radius * (height + top)) + std::sqrt(2.0 * radius * top);
    const double extent = std::clamp(3.0 * horizon, 40000.0 * s_a, 0.5 * radius);
    if (installs(x.local_build)) {
        const CloudMapBuild& b = *x.local_build;
        x.local = std::make_shared<const std::vector<render::CloudColumn>>(std::move(x.local_build->columns));
        x.local_tick = b.tick;
        x.local_center = b.center;
        x.local_extent = b.extent;
        x.local_e1 = b.e1;
        x.local_e2 = b.e2;
        ++x.serial;
        x.local_key = x.serial;
        x.local_build.reset();
    }
    const double away = x.local ? std::acos(std::clamp(math::dot(up, x.local_center), -1.0, 1.0)) * radius : 1e30;
    if (!x.local_build &&
        (!x.local || tick - x.local_tick >= local_every_ticks || tick < x.local_tick ||
         away > local_recenter * x.local_extent || extent > 1.5 * x.local_extent || extent < 0.5 * x.local_extent)) {
        math::dvec3 e1;
        math::dvec3 e2;
        render::ocean_shore_axes(up, e1, e2);
        if (!x.local || jobs == nullptr) {
            x.local = std::make_shared<const std::vector<render::CloudColumn>>(
                local_columns(inputs_now(), up, e1, e2, extent, jobs));
            x.local_tick = tick;
            x.local_center = up;
            x.local_extent = extent;
            x.local_e1 = e1;
            x.local_e2 = e2;
            ++x.serial;
            x.local_key = x.serial;
        } else {
            x.local_build =
                launch_map(*jobs, x.extractions, tick, [inputs = inputs_now(), up, e1, e2, extent](JobSystem* j) {
                    return local_columns(inputs, up, e1, e2, extent, j);
                });
            x.local_build->center = up;
            x.local_build->e1 = e1;
            x.local_build->e2 = e2;
            x.local_build->extent = extent;
        }
    }
    f.local = render::CloudWeatherMap{.size = local_size,
                                      .faces = 1,
                                      .columns = x.local,
                                      .key = x.local_key,
                                      .center = x.local_center,
                                      .e1 = x.local_e1,
                                      .e2 = x.local_e2,
                                      .extent_m = x.local_extent,
                                      .focus = local_focus};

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
    // ---- forced weather (WeatherOverride): blended over the maps by the renderer, every frame, so a fade is smooth.
    for (const ActiveWeatherOverride& o : weather_overrides(world, u, body.index)) {
        if (f.forced.size() >= render::max_cloud_forcings) {
            break;
        }
        WeatherSample forced;
        forced.cloud_cover = o.weather.cover;
        forced.cloud_type = o.weather.type;
        forced.precipitation = o.weather.precipitation;
        forced.cloud_base = o.weather.base_m * s_a;
        forced.cloud_top = o.weather.top_m * s_a;
        render::CloudColumn c = column_of(forced);
        c.base_m = static_cast<float>(forced.cloud_base);
        c.top_m = static_cast<float>(cloud_drawn_top(forced, s_a));
        if (!(c.top_m > c.base_m)) {
            c.top_m = static_cast<float>(forced.cloud_top);
        }
        f.forced.push_back(render::CloudForcing{.column = c,
                                                .center = o.center,
                                                .radius_m = o.radius,
                                                .edge_m = o.edge,
                                                .weight = static_cast<float>(o.weight)});
    }
    out.emplace<render::CloudFrame>(std::move(f));
}

}  // namespace veach::space
