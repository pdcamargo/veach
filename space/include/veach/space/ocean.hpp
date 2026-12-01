#pragma once

// veach: canonical
// A body's sea from generation (docs/specs/water/spec.md, ADR 0110): the engine's canonical sea (veach/water/ocean.hpp)
// filled from the toolbox's records. Mean sea level from the planet type (ADR 0103's `sea_level`: a fraction of the
// relief above the radius, or a share of the surface below it drawn per body, ADR 0115), the ocean mask from the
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
#include <veach/render/inland_water.hpp>
#include <veach/render/ocean.hpp>
#include <veach/space/biomes.hpp>
#include <veach/space/realization.hpp>
#include <veach/water/ocean.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace veach {
class JobSystem;
class TaskGroup;
}  // namespace veach

namespace veach::space {

struct SeaSettings {
    double tide_multiplier = 1.0;       ///< ADR 0106: the creator's multiplier on real tide heights
    std::uint32_t mask_cells = 128;     ///< the ocean mask's cells per cube-face edge
    double min_ocean_fraction = 0.002;  ///< a region below sea level smaller than this share of the sphere is a basin
};

/// Mean sea level from the body's center (radius + the terrain's sea level, ADR 0115); nullopt when the planet type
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
/// Lakes and rivers drawn (ADR 0151): the surface of one water map (PlanetTerrain::water_maps) as a mesh around its
/// center, built once. Visual tier.
struct InlandWaterPatch {
    std::shared_ptr<const render::InlandWaterMesh> mesh;  ///< null: no water in the map
    math::dvec3 origin{0.0};  ///< body-fixed: the map's center at the datum, the mesh's origin
    double size_m = 0.0;      ///< the map's side
    std::uint64_t key = 0;    ///< the map's hash
};
[[nodiscard]] InlandWaterPatch inland_water_patch(const procgen::FieldMap& map, double radius_m, double datum_m);

/// The same sea with another wind (the mask and the rest shared).
[[nodiscard]] std::shared_ptr<const water::Ocean> with_wind(const water::Ocean& ocean,
                                                            std::shared_ptr<const water::WindField> wind);

/// The shore map the visual ocean reads (render::OceanFrame::shore, visual tier): the generated ground around the
/// camera on two squares, 1 km and 16 km across, baked on the job system. The first bake, and one for a camera that
/// left a square, waits for its result (a run is the same every time); later ones, as the camera moves on, finish in
/// the background and swap in. Nothing is baked from higher than the far square is wide.
class ShoreMaps {
public:
    ShoreMaps();
    ~ShoreMaps();
    ShoreMaps(const ShoreMaps&) = delete;
    ShoreMaps& operator=(const ShoreMaps&) = delete;
    ShoreMaps(ShoreMaps&&) = delete;
    ShoreMaps& operator=(ShoreMaps&&) = delete;

    /// Fills `frame.shore` for a camera at `camera_body_fixed` over `body`'s terrain, with mean sea level at
    /// `sea_radius` (m from the center). `jobs` may be null (bakes on the calling thread).
    void update(const PlanetTerrain& terrain, const RealizedBody& body, double sea_radius,
                const math::dvec3& camera_body_fixed, JobSystem* jobs, render::OceanFrame& frame);

    static constexpr std::array<double, render::ocean_shore_levels> extents_m{1024.0, 16384.0};
    /// A bake runs in the background (a loading screen waits for it, ADR 0127).
    [[nodiscard]] bool baking() const {
        return std::ranges::any_of(levels_, [](const Level& l) { return l.pending != nullptr; });
    }

private:
    struct Bake {
        math::dvec3 center{0.0};
        std::vector<float> ground;
        std::unique_ptr<TaskGroup> group;
        std::atomic<std::uint32_t> left{0};
    };
    struct Level {
        render::OceanFrame::Shore shore;
        std::unique_ptr<Bake> pending;
    };
    std::array<Level, render::ocean_shore_levels> levels_;
    const PlanetTerrain* terrain_ = nullptr;
    std::uint64_t serial_ = 0;
};

}  // namespace veach::space
