// veach: canonical
// A body's sea from generation (veach/space/ocean.hpp).

#include <veach/space/ocean.hpp>

#include <veach/core/jobs.hpp>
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

}  // namespace

std::optional<double> sea_level_radius(const RealizedBody& body, const PlanetTypeSpec& type) {
    if (!type.sea_level) {
        return std::nullopt;
    }
    // biome_terrain.cpp's relief: what altitude fractions are of.
    return body.radius + *type.sea_level * std::max(body.relief, 1.0);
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
    const std::optional<double> radius = sea_level_radius(body, terrain.type());
    if (!radius) {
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

std::shared_ptr<const water::Ocean> with_wind(const water::Ocean& ocean, std::shared_ptr<const water::WindField> wind) {
    water::OceanDesc d = ocean.desc();
    d.wind = std::move(wind);
    return std::make_shared<const water::Ocean>(std::move(d));
}

}  // namespace veach::space
