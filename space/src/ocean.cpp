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

std::shared_ptr<const water::Ocean> with_wind(const water::Ocean& ocean, std::shared_ptr<const water::WindField> wind) {
    water::OceanDesc d = ocean.desc();
    d.wind = std::move(wind);
    return std::make_shared<const water::Ocean>(std::move(d));
}

}  // namespace veach::space
