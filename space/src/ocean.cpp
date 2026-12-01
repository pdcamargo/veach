// veach: canonical
// A body's sea from generation (veach/space/ocean.hpp).

#include <veach/space/ocean.hpp>

#include <veach/core/jobs.hpp>
#include <veach/core/log.hpp>
#include <veach/procgen/stage.hpp>
#include <veach/space/clock.hpp>

#include <algorithm>
#include <cmath>

namespace veach::space {

namespace {

const ::space::gen::BodyRecord* record_of(const StarSystem& s, std::uint32_t index) {
    for (const ::space::gen::BodyRecord& b : s.record.bodies) {
        if (b.index == index) {
            return &b;
        }
    }
    return nullptr;
}

double physical_mass(const StarSystem& s, std::uint32_t index) {
    if (index == 0) {
        return s.record.star.mass_kg;
    }
    const auto* b = record_of(s, index);
    return b != nullptr ? b->mass_kg : 0.0;
}

/// The generated ground's height above the radius at body-fixed points (directions times the radius): the terrain's
/// height field is three-dimensional, so it is read at the datum, then twice again where that put the ground (the
/// planet lab's readout does it once); one pass at the datum can be off by tens of meters on a coast.
std::vector<float> surface_heights(const PlanetTerrain& terrain, std::span<const math::dvec3> at_radius, double radius,
                                   JobSystem* jobs) {
    std::vector<float> h = terrain.heights(at_radius, jobs);
    std::vector<math::dvec3> lifted(at_radius.size());
    for (int pass = 0; pass < 2; ++pass) {
        for (std::size_t i = 0; i < lifted.size(); ++i) {
            lifted[i] = at_radius[i] * ((radius + static_cast<double>(h[i])) / radius);
        }
        h = terrain.heights(lifted, jobs);
    }
    return h;
}

}  // namespace

std::optional<double> sea_level_radius(const RealizedBody& body, const PlanetTerrain& terrain) {
    const std::optional<double> above = terrain.sea_level_m();
    if (!above) {
        return std::nullopt;
    }
    return body.radius + *above;
}

OrbitalTide::OrbitalTide(std::shared_ptr<const StarSystem> system, std::uint32_t body, double multiplier)
    : system_(std::move(system)), body_(body), multiplier_(multiplier) {
    const StarSystem& s = *system_;
    const RealizedBody& b = s.bodies.at(body);
    radius_physical_ = b.radius / s.scale.s_p;
    const double mass = physical_mass(s, body);
    for (const RealizedBody& other : s.bodies) {
        const bool star = other.index == 0;
        const bool moon = other.index != 0 && other.parent == body;
        const bool planet = b.parent != 0 && other.index == b.parent;
        if (other.index == body || !(star || moon || planet) || mass <= 0.0) {
            continue;
        }
        raisers_.push_back({other.index, physical_mass(s, other.index) / mass, star ? s.scale.s_o : s.scale.s_p});
    }
}

std::vector<water::TideRaiser> OrbitalTide::raisers(std::int64_t tick) const {
    const StarSystem& s = *system_;
    const RealizedBody& b = s.bodies.at(body_);
    const math::dvec3 here = s.orbits.evaluate(b.node, tick).position;
    const Orientation axes = orientation(s.orbits.node(b.node).spin, tick);
    std::vector<water::TideRaiser> out;
    for (const Raiser& r : raisers_) {
        const math::dvec3 d = s.orbits.evaluate(s.bodies.at(r.body).node, tick).position - here;
        const double distance = std::sqrt(math::dot(d, d));
        if (distance <= 0.0) {
            continue;
        }
        // Where it is: the scaled orbits and spin. How high: the physical record (ADR 0106).
        out.push_back({axes.to_body(d / distance),
                       water::tide_amplitude(r.mass_ratio, radius_physical_, distance / r.scale) * multiplier_});
    }
    return out;
}

water::OceanMask ocean_mask(const PlanetTerrain& terrain, const RealizedBody& body, double sea_radius,
                            const SeaSettings& settings, JobSystem* jobs) {
    const std::uint32_t cells = std::max(settings.mask_cells, 2u);
    std::vector<math::dvec3> positions = water::ocean_mask_directions(cells);
    for (math::dvec3& p : positions) {
        p *= body.radius;
    }
    std::vector<float> ground = terrain.heights(positions, jobs);
    const auto above = static_cast<float>(sea_radius - body.radius);
    for (float& g : ground) {
        g -= above;
    }
    const auto total = static_cast<double>(positions.size());
    const auto min_cells = static_cast<std::uint32_t>(std::max(1.0, std::floor(settings.min_ocean_fraction * total)));
    return water::build_ocean_mask(cells, std::move(ground), min_cells);
}

std::shared_ptr<const water::Ocean> body_ocean(const std::shared_ptr<const StarSystem>& system,
                                               const RealizedBody& body, const PlanetTerrain& terrain,
                                               std::shared_ptr<const water::WindField> wind,
                                               const SeaSettings& settings, JobSystem* jobs) {
    const std::optional<double> radius = sea_level_radius(body, terrain);
    if (!radius || terrain.sea_frozen()) {
        return nullptr;
    }
    water::OceanDesc d;
    d.radius_m = *radius;
    d.waves.seed = procgen::stage_seed(system->config.seed, body.address, "space:body.water", 1);
    d.waves.gravity = body.surface_gravity;
    d.wind = std::move(wind);
    d.tide = std::make_shared<OrbitalTide>(system, body.index, settings.tide_multiplier);
    d.mask = std::make_shared<const water::OceanMask>(ocean_mask(terrain, body, *radius, settings, jobs));
    return std::make_shared<const water::Ocean>(std::move(d));
}

ShoreMaps::ShoreMaps() = default;

ShoreMaps::~ShoreMaps() {
    for (Level& level : levels_) {
        if (level.pending && level.pending->group) {
            level.pending->group->wait();
        }
    }
}

void ShoreMaps::update(const PlanetTerrain& terrain, const RealizedBody& body, double sea_radius,
                       const math::dvec3& camera_body_fixed, JobSystem* jobs, render::OceanFrame& frame) {
    const double distance = std::sqrt(math::dot(camera_body_fixed, camera_body_fixed));
    if (distance <= 0.0) {
        return;
    }
    if (&terrain != terrain_) {  // another body or a rebuilt terrain: start over
        for (Level& level : levels_) {
            if (level.pending && level.pending->group) {
                level.pending->group->wait();
            }
            level.pending.reset();
            level.shore = {};
        }
        terrain_ = &terrain;
    }
    const math::dvec3 n = camera_body_fixed / distance;
    const double height = distance - sea_radius;
    if (height > extents_m.back()) {
        return;  // too high for the shore's detail to show: the levels are kept, not drawn
    }
    const auto above = static_cast<float>(sea_radius - body.radius);
    const auto away = [&](const math::dvec3& center) {
        return std::acos(std::clamp(math::dot(center, n), -1.0, 1.0)) * sea_radius;
    };
    for (std::size_t i = 0; i < levels_.size(); ++i) {
        Level& level = levels_.at(i);
        const double extent = extents_m.at(i);
        render::OceanFrame::Shore& sh = level.shore;
        const auto install = [&](const math::dvec3& center, std::vector<float> ground) {
            sh.center = center;
            render::ocean_shore_axes(sh.center, sh.e1, sh.e2);
            sh.extent_m = extent;
            sh.ground_m = std::make_shared<const std::vector<float>>(std::move(ground));
            sh.key = ++serial_;
        };
        // A finished background bake swaps in.
        if (level.pending && level.pending->left.load(std::memory_order_acquire) == 0) {
            level.pending->group->wait();
            install(level.pending->center, std::move(level.pending->ground));
            level.pending.reset();
        }
        const double off = sh.ground_m ? away(sh.center) : 1e30;
        const bool outside = off > 0.35 * extent;  // the camera has (nearly) left the square: wait for a new one
        const bool drifted = off > 0.15 * extent;  // time to bake ahead
        if (!drifted || (level.pending && !outside && away(level.pending->center) < 0.15 * extent)) {
            continue;
        }
        if (level.pending) {
            // A stale bake: let it finish in the background, then bake where the camera is (a frame waits for it only
            // once the camera has left the square).
            if (level.pending->left.load(std::memory_order_acquire) != 0 && !outside) {
                continue;
            }
            level.pending->group->wait();
            level.pending.reset();
        }
        std::vector<math::dvec3> positions = render::ocean_shore_directions(n, extent, sea_radius);
        for (math::dvec3& p : positions) {
            p *= body.radius;
        }
        if (outside || jobs == nullptr) {
            // Wait: the frame needs it (and a run stays the same every time).
            std::vector<float> ground = surface_heights(terrain, positions, body.radius, jobs);
            for (float& g : ground) {
                g -= above;
            }
            install(n, std::move(ground));
            continue;
        }
        // In the background: bands of rows as jobs, each writing its own slots.
        auto bake = std::make_unique<Bake>();
        bake->center = n;
        bake->ground.assign(positions.size(), 0.0f);
        bake->group = std::make_unique<TaskGroup>(*jobs, JobPriority::soon);  // wanted within a second or two
        constexpr std::size_t rows_per_job = 16;
        const std::size_t job_count = (render::ocean_shore_size + rows_per_job - 1) / rows_per_job;
        bake->left.store(static_cast<std::uint32_t>(job_count), std::memory_order_release);
        auto shared = std::make_shared<const std::vector<math::dvec3>>(std::move(positions));
        Bake* target = bake.get();
        const PlanetTerrain* t = &terrain;
        for (std::size_t k = 0; k < job_count; ++k) {
            target->group->run("ocean: shore map", [target, t, shared, k, above, radius = body.radius] {
                const std::size_t first = k * rows_per_job * render::ocean_shore_size;
                const std::size_t count = std::min(rows_per_job * render::ocean_shore_size, shared->size() - first);
                const std::vector<float> g =
                    surface_heights(*t, std::span<const math::dvec3>(shared->data() + first, count), radius, nullptr);
                for (std::size_t j = 0; j < count; ++j) {
                    target->ground[first + j] = g[j] - above;
                }
                target->left.fetch_sub(1, std::memory_order_acq_rel);
            });
        }
        level.pending = std::move(bake);
    }
    for (std::size_t i = 0; i < levels_.size(); ++i) {
        frame.shore.at(i) = levels_.at(i).shore;
    }
}

InlandWaterPatch inland_water_patch(const procgen::FieldMap& map, double radius_m, double datum_m) {
    InlandWaterPatch out;
    out.key = map.hash();
    const procgen::MapChart& chart = map.chart();
    const std::ptrdiff_t water = map.find("water");
    const std::ptrdiff_t level = map.find("level");
    const std::ptrdiff_t weight = map.find("weight");
    const std::ptrdiff_t flow_e = map.find("flow_e");
    const std::ptrdiff_t flow_n = map.find("flow_n");
    if (water < 0 || level < 0 || weight < 0 || flow_e < 0 || flow_n < 0) {
        return out;
    }
    const std::uint32_t w = chart.width;
    const std::uint32_t h = chart.height;
    out.size_m = chart.cell * static_cast<double>(std::max(w, h) - 1) * radius_m;
    const auto& cw = map.channel(static_cast<std::size_t>(water)).values;
    const auto& cl = map.channel(static_cast<std::size_t>(level)).values;
    const auto& ct = map.channel(static_cast<std::size_t>(weight)).values;
    const auto& ce = map.channel(static_cast<std::size_t>(flow_e)).values;
    const auto& cn = map.channel(static_cast<std::size_t>(flow_n)).values;
    const auto at = [w](std::uint32_t i, std::uint32_t j) {
        return std::size_t{j} * w + i;
    };
    // Water where the region is itself (its weight over a quarter), then three nodes around it: under the banks the
    // terrain hides the surface, so the shoreline is where the drawn ground meets it.
    std::vector<std::uint8_t> wet(cw.size(), 0);
    for (std::size_t k = 0; k < cw.size(); ++k) {
        wet[k] = cw[k] > 0.0f && ct[k] > 0.25f ? 1 : 0;
    }
    constexpr int grow = 3;
    std::vector<std::uint8_t> near(cw.size(), 0);
    for (std::uint32_t j = 0; j < h; ++j) {
        for (std::uint32_t i = 0; i < w; ++i) {
            if (wet[at(i, j)] == 0) {
                continue;
            }
            for (int b = -grow; b <= grow; ++b) {
                for (int a = -grow; a <= grow; ++a) {
                    const auto x = static_cast<std::int64_t>(i) + a;
                    const auto y = static_cast<std::int64_t>(j) + b;
                    if (x >= 0 && y >= 0 && x < w && y < h &&
                        ct[at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y))] > 0.05f) {
                        near[at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y))] = 1;
                    }
                }
            }
        }
    }
    const math::dvec3 center{chart.center[0], chart.center[1], chart.center[2]};
    const math::dvec3 east{chart.east[0], chart.east[1], chart.east[2]};
    const math::dvec3 north{chart.north[0], chart.north[1], chart.north[2]};
    out.origin = center * (radius_m + datum_m);
    auto mesh = std::make_shared<render::InlandWaterMesh>();
    std::vector<std::uint32_t> index(cw.size(), ~0u);
    for (std::uint32_t j = 0; j < h; ++j) {
        for (std::uint32_t i = 0; i < w; ++i) {
            const std::size_t k = at(i, j);
            if (near[k] == 0) {
                continue;
            }
            const double t = static_cast<double>(ct[k]);
            const auto d = chart.node_direction(static_cast<double>(i), static_cast<double>(j));
            const math::dvec3 up{d[0], d[1], d[2]};
            const double surface = datum_m + static_cast<double>(cl[k]) / t;
            const math::dvec3 p = up * (radius_m + surface) - out.origin;
            math::dvec3 flow = (east * static_cast<double>(ce[k]) + north * static_cast<double>(cn[k])) / t;
            flow -= up * math::dot(flow, up);
            const double speed = math::length(flow);
            const math::dvec3 along = speed > 1e-6 ? flow / speed : math::dvec3{0.0};
            index[k] = static_cast<std::uint32_t>(mesh->vertices.size() / 3);
            mesh->vertices.emplace_back(math::vec3(p), static_cast<float>(static_cast<double>(cw[k]) / t));
            mesh->vertices.emplace_back(math::vec3(up), static_cast<float>(speed));
            mesh->vertices.emplace_back(math::vec3(along), speed > 0.05 ? 1.0f : 0.0f);
        }
    }
    for (std::uint32_t j = 0; j + 1 < h; ++j) {
        for (std::uint32_t i = 0; i + 1 < w; ++i) {
            const std::uint32_t a = index[at(i, j)];
            const std::uint32_t b = index[at(i + 1, j)];
            const std::uint32_t c = index[at(i + 1, j + 1)];
            const std::uint32_t d = index[at(i, j + 1)];
            if (a == ~0u || b == ~0u || c == ~0u || d == ~0u) {
                continue;
            }
            for (const std::uint32_t v : {a, b, c, a, c, d}) {
                mesh->indices.push_back(v);
            }
        }
    }
    if (!mesh->indices.empty()) {
        out.mesh = std::move(mesh);
    }
    return out;
}

std::shared_ptr<const water::Ocean> with_wind(const water::Ocean& ocean, std::shared_ptr<const water::WindField> wind) {
    water::OceanDesc d = ocean.desc();
    d.wind = std::move(wind);
    return std::make_shared<const water::Ocean>(std::move(d));
}

}  // namespace veach::space
