#pragma once

// veach: canonical
// A body's sea from generation (docs/specs/water/spec.md, ADR 0110): the engine's canonical sea (veach/water/ocean.hpp)
// filled from the toolbox's records. Mean sea level from the planet type (ADR 0103's `sea_level`: a fraction of the
// relief above the radius, or a share of the surface below it drawn per body, ADR 0114), the ocean mask from the
// terrain below it, and tides from the rails with real heights in meters at every scale (ADR 0106): the raisers'
// directions and timing come from the scaled orbits and spin, their amplitude from the physical masses, radius and
// distances, times the creator's multiplier.
//
//   auto ocean = veach::space::body_ocean(system, *home, *planet, wind, {.tide_multiplier = 1.0}, &jobs);
//   if (ocean) { auto w = (*ocean)->sample(body_fixed_point, tick); }
//
// Nothing floods (ADR 0106): a cut-off basin below sea level stays dry (lakes come with drainage, VCH-155), dug holes
// do not fill, sealed interiors are dry. Flooding is VCH-164; its seam is the mask (a basin can become water) and the
// level per region.

#include <veach/core/error.hpp>
#include <veach/space/biomes.hpp>
#include <veach/space/realization.hpp>
#include <veach/water/ocean.hpp>

#include <cstdint>
#include <memory>
#include <optional>

namespace veach {
class JobSystem;
}

namespace veach::space {

struct SeaSettings {
    double tide_multiplier = 1.0;       ///< ADR 0106: the creator's multiplier on real tide heights
    std::uint32_t mask_cells = 128;     ///< the ocean mask's cells per cube-face edge
    double min_ocean_fraction = 0.002;  ///< a region below sea level smaller than this share of the sphere is a basin
};

/// Mean sea level from the body's center (radius + the terrain's sea level, ADR 0114); nullopt when the planet type
/// has none. A frozen sea has a level too (the biomes' ice lies on it).
[[nodiscard]] std::optional<double> sea_level_radius(const RealizedBody& body, const PlanetTerrain& terrain);

/// The tide raisers of a body from the rails (canonical): the star and the body's moons (a moon: the star and its
/// planet), each with its direction in the body-fixed frame at the tick and its physical equilibrium amplitude.
class OrbitalTide final : public water::TideField {
public:
    OrbitalTide(std::shared_ptr<const StarSystem> system, std::uint32_t body, double multiplier);
    [[nodiscard]] std::vector<water::TideRaiser> raisers(std::int64_t tick) const override;

private:
    struct Raiser {
        std::uint32_t body = 0;
        double mass_ratio = 0.0;  ///< physical: the raiser's mass over the body's
        double scale = 1.0;       ///< realized distance / physical distance (s_o from the star, s_p otherwise)
    };
    std::shared_ptr<const StarSystem> system_;
    std::uint32_t body_ = 0;
    double radius_physical_ = 0.0;
    double multiplier_ = 1.0;
    std::vector<Raiser> raisers_;
};

/// The ocean mask of a body: its generated ground at each cell's center (PlanetTerrain::heights), relative to sea
/// level, classified by water::build_ocean_mask.
[[nodiscard]] water::OceanMask ocean_mask(const PlanetTerrain& terrain, const RealizedBody& body, double sea_radius,
                                          const SeaSettings& settings, JobSystem* jobs = nullptr);

/// The body's sea, or null when its planet type gives no sea level or a frozen one. `wind` may be null (calm).
[[nodiscard]] std::shared_ptr<const water::Ocean> body_ocean(const std::shared_ptr<const StarSystem>& system,
                                                             const RealizedBody& body, const PlanetTerrain& terrain,
                                                             std::shared_ptr<const water::WindField> wind,
                                                             const SeaSettings& settings, JobSystem* jobs = nullptr);
/// The same sea with another wind (the mask and the rest shared).
[[nodiscard]] std::shared_ptr<const water::Ocean> with_wind(const water::Ocean& ocean,
                                                            std::shared_ptr<const water::WindField> wind);

}  // namespace veach::space
