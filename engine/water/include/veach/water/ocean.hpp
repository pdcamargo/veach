#pragma once

// veach: canonical
// The canonical sea of a round body (docs/specs/water/spec.md, ADR 0110): the water's height, normal and velocity at
// any point and tick, from a mean sea level, a tide, the wind and a mask of where water is. Gameplay, physics and the
// server read it; the visual layer draws the same waves (veach/render/ocean.hpp) and adds detail that never moves a
// body. Engine-generic: the toolbox fills the inputs from generation (sea level, mask, tides from the rails), a game
// may fill them by hand.
//
//   water::Ocean ocean({.radius_m = r, .waves = {.seed = s, .gravity = g}, .wind = wind, .tide = tide, .mask = mask});
//   if (auto w = ocean.sample(body_fixed_point, tick)) { /* w->height_m above r, w->velocity, w->normal */ }
//
// The waves live on a chart of the body's cube sphere (six faces, ADR 0050's): each face has its own field in arc
// meters (R × the face's angles), and along the twelve face edges a blend band of `blend_band_m` evaluates both faces
// and crossfades them. Height is along the radial, so curvature is exact. The sea state (which spectrum) comes from
// the wind at a coarse grid of cells per face, quantized into speed and direction buckets whose spectra share their
// random draws; a point's state is bilinear over the cells and the buckets, so it changes continuously in space and
// time and never pops. Nothing floods (ADR 0106): water exists only where the mask says ocean.

#include <veach/core/math.hpp>
#include <veach/water/waves.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace veach::water {

// ---- the chart: the body's cube sphere ----------------------------------------------------------------------------

inline constexpr std::uint32_t chart_faces = 6;

/// A face's frame: its center direction and the two axes its angles turn toward (s × t = normal). Faces in order
/// +X, -X, +Y, -Y, +Z, -Z of the body-fixed frame.
struct ChartFace {
    math::dvec3 normal{0.0};
    math::dvec3 s{0.0};
    math::dvec3 t{0.0};
};
[[nodiscard]] const ChartFace& chart_face(std::uint32_t face);
/// The face a direction falls on (its largest component; ties to the lower face).
[[nodiscard]] std::uint32_t face_of(const math::dvec3& direction);
/// A direction's angles on a face: (atan(d·s / d·n), atan(d·t / d·n)), radians, in (-π/2, π/2) wherever d·n > 0;
/// [-π/4, π/4] on the face itself. Chart meters are these × the sea's radius.
[[nodiscard]] math::dvec2 face_angles(std::uint32_t face, const math::dvec3& direction);
/// The unit direction at a face's angles.
[[nodiscard]] math::dvec3 face_direction(std::uint32_t face, math::dvec2 angles);
/// Unit tangents at `direction` along which a face's chart x and y grow (the face's axes in the tangent plane).
void chart_axes(std::uint32_t face, const math::dvec3& direction, math::dvec3& ex, math::dvec3& ey);

struct ChartWeight {
    std::uint32_t face = 0;
    double weight = 0.0;
    math::dvec2 angles{0.0};
};
struct ChartBlend {
    std::array<ChartWeight, 3> faces{};
    std::uint32_t count = 0;
};
/// The faces a direction's waves come from: its own and, within band_angle / 2 of an edge, the faces across it (up to
/// three at a corner). Each face weighs smoothstep(0.5 + δ / band_angle), δ the angle inside its edge (negative
/// outside); the weights are divided by √Σw²: the faces' fields are independent, so the sea keeps its variance across
/// the band instead of calming along every edge.
[[nodiscard]] ChartBlend chart_blend(const math::dvec3& direction, double band_angle);

// ---- inputs --------------------------------------------------------------------------------------------------------

/// The wind the sea reads: 10 m above the surface at a body-fixed point (meters; only its direction matters) and tick,
/// m/s, tangent to the surface, body-fixed axes. Canonical: a pure function of its inputs, the same bits everywhere.
/// The weather core (VCH-154) implements it; until then SteadyWind stands in.
class WindField {
public:
    virtual ~WindField() = default;
    [[nodiscard]] virtual math::dvec3 wind_at(const math::dvec3& body_fixed, std::int64_t tick) const = 0;
};

/// The spike's stub: the same speed and heading everywhere (heading: radians from local north toward east, where the
/// wind blows to), north being `pole`. Calm within a few meters of the poles, where north is undefined.
class SteadyWind final : public WindField {
public:
    SteadyWind(double speed, double heading, math::dvec3 pole = {0.0, 1.0, 0.0});
    [[nodiscard]] math::dvec3 wind_at(const math::dvec3& body_fixed, std::int64_t tick) const override;

private:
    double speed_ = 0.0;
    double sin_heading_ = 0.0;
    double cos_heading_ = 1.0;
    math::dvec3 pole_{0.0, 1.0, 0.0};
};

/// A body raising a tide: its direction from the planet's center (body-fixed, unit) and its equilibrium amplitude.
struct TideRaiser {
    math::dvec3 direction{0.0, 1.0, 0.0};
    double amplitude_m = 0.0;  ///< (3/2) (GM_raiser / GM_planet) R⁴ / d³, × the creator's multiplier
};
/// The equilibrium tide's amplitude from physical values: (3/2) gm_ratio radius⁴ / distance³, meters.
[[nodiscard]] double tide_amplitude(double gm_ratio, double radius_m, double distance_m);
/// The equilibrium tide at a unit direction: Σ A P₂(cos θ), P₂(c) = (3c² - 1) / 2. Its mean over the sphere is 0.
[[nodiscard]] double equilibrium_tide(std::span<const TideRaiser> raisers, const math::dvec3& direction);

/// The tide raisers at a tick. Canonical (the toolbox evaluates the rails, ADR 0048).
class TideField {
public:
    virtual ~TideField() = default;
    [[nodiscard]] virtual std::vector<TideRaiser> raisers(std::int64_t tick) const = 0;
};

/// Where water is, on a coarse grid of the same cube sphere: `cells` per face edge, cells uniform in the face's
/// angles. Built once per body from canonical ground heights (build_ocean_mask). ADR 0054's ocean mask.
struct OceanMask {
    enum Kind : std::uint8_t { land = 0, ocean = 1, basin = 2 };
    std::uint32_t cells = 0;
    std::vector<float> ground_m;     ///< the ground's height above mean sea level at each cell's center
    std::vector<std::uint8_t> kind;  ///< land, ocean, or basin: below sea level but cut off (dry until lakes)
    /// 1 where queries find water: ocean cells and the cells touching them, so a coast's partial cells are covered
    /// and the terrain itself (drawn, collided) decides the exact shoreline.
    std::vector<std::uint8_t> reach;
    std::uint32_t ocean_cells = 0;
    std::uint32_t basin_cells = 0;

    [[nodiscard]] std::size_t index(std::uint32_t face, std::uint32_t i, std::uint32_t j) const {
        return (static_cast<std::size_t>(face) * cells + j) * cells + i;
    }
    /// The center direction of cell (i along s, j along t) of a face.
    [[nodiscard]] math::dvec3 cell_direction(std::uint32_t face, std::uint32_t i, std::uint32_t j) const;
    /// The cell a direction falls in.
    [[nodiscard]] std::size_t cell_of(const math::dvec3& direction) const;
    /// The ground's height above sea level, bilinear over cell centers on the direction's face.
    [[nodiscard]] double ground_at(const math::dvec3& direction) const;
    /// Hash of every field (cells, heights' bits, kinds): the mask's identity.
    [[nodiscard]] std::uint64_t hash() const;
};

/// The order build_ocean_mask reads ground heights in: every cell's center direction, face by face, row by row.
[[nodiscard]] std::vector<math::dvec3> ocean_mask_directions(std::uint32_t cells);
/// Classifies ground heights (meters above mean sea level, in ocean_mask_directions order): cells below 0 form
/// regions connected across face edges; a region of at least `min_ocean_cells` is ocean, a smaller one a basin.
[[nodiscard]] OceanMask build_ocean_mask(std::uint32_t cells, std::vector<float> ground_m,
                                         std::uint32_t min_ocean_cells);

// ---- the sea state --------------------------------------------------------------------------------------------------

/// How the wind becomes spectra (ADR 0110): buckets of speed and direction, sampled on cells per face.
struct SeaStateSettings {
    double speed_step = 1.0;  ///< m/s between speed buckets; bucket 0 is calm
    double max_speed = 40.0;  ///< m/s, winds above it are clamped
    std::uint32_t directions = 16;
    std::uint32_t cells = 8;  ///< per face edge; the wind is read at their centers each tick
};

/// One spectrum: a chart face, a speed bucket and a direction bucket (in the face's axes).
struct SeaKey {
    std::uint32_t face = 0;
    std::uint32_t speed = 0;
    std::uint32_t direction = 0;
    auto operator<=>(const SeaKey&) const = default;
};
struct KeyWeight {
    SeaKey key;
    double weight = 0.0;
};

// ---- the ocean
// -------------------------------------------------------------------------------------------------------

struct OceanDesc {
    double radius_m = 0.0;  ///< mean sea level, from the body's center
    WaveSettings waves;
    SeaStateSettings sea_state;
    double blend_band_m = 1500.0;           ///< width of the face-edge blend band (3 × the longest patch)
    std::shared_ptr<const WindField> wind;  ///< null: calm
    std::shared_ptr<const TideField> tide;  ///< null: no tide
    std::shared_ptr<const OceanMask> mask;  ///< null: water everywhere
};

/// The water at a point.
struct WaterSample {
    double level_m = 0.0;   ///< the still water above radius_m here: the tide
    double height_m = 0.0;  ///< the surface above radius_m: the tide and the waves
    math::dvec3 normal{0.0};
    math::dvec3 velocity{0.0};  ///< of the water at the surface (the waves' orbital motion), m/s, body-fixed
    double depth_m = 0.0;       ///< from the still water down to the mask's ground (0 without a mask's heights)
};

/// The waves' forward displacement of the chart point under a direction: what the GPU draws there.
struct Displacement {
    math::dvec3 horizontal{0.0};  ///< tangent offset, m, body-fixed
    double height_m = 0.0;        ///< waves only, above the still level
    math::dvec3 velocity{0.0};
};

class Ocean {
public:
    explicit Ocean(OceanDesc desc);
    [[nodiscard]] const OceanDesc& desc() const { return desc_; }

    /// The water over or under a body-fixed point (meters; only its direction matters), at a tick. nullopt where the
    /// mask has no water. Inverts the waves' horizontal displacement (4 fixed-point steps), so `height_m` is the
    /// surface right above the point, not the one displaced from it.
    [[nodiscard]] std::optional<WaterSample> sample(const math::dvec3& body_fixed, std::int64_t tick) const;
    /// The surface's height above radius_m over a point (sample's height_m), without the normal.
    [[nodiscard]] std::optional<double> height_at(const math::dvec3& body_fixed, std::int64_t tick) const;
    [[nodiscard]] bool has_water(const math::dvec3& direction) const;
    /// The tide at a unit direction.
    [[nodiscard]] double tide_at(const math::dvec3& direction, std::int64_t tick) const;
    [[nodiscard]] std::vector<TideRaiser> tide_raisers(std::int64_t tick) const;
    /// The forward displacement of the chart point at a unit direction (no inversion).
    [[nodiscard]] Displacement displacement(const math::dvec3& direction, std::int64_t tick) const;

    /// The sea state on a face at a tick: per cell (cells × cells, row j then column i), up to 4 keys and weights.
    [[nodiscard]] std::shared_ptr<const std::vector<std::array<KeyWeight, 4>>> face_sea_state(std::uint32_t face,
                                                                                              std::int64_t tick) const;
    /// A point's keys and weights (bilinear over the face's cell centers), merged, weights summing to 1.
    [[nodiscard]] std::vector<KeyWeight> sea_state(std::uint32_t face, math::dvec2 angles, std::int64_t tick) const;
    /// The bucket values of a key.
    [[nodiscard]] double key_speed(const SeaKey& key) const;
    [[nodiscard]] double key_angle(const SeaKey& key) const;
    [[nodiscard]] std::shared_ptr<const Spectrum> spectrum(const SeaKey& key) const;
    [[nodiscard]] std::shared_ptr<const WaveGrids> grids(const SeaKey& key, std::int64_t tick) const;

private:
    [[nodiscard]] WaveSample face_waves(std::uint32_t face, math::dvec2 angles, std::int64_t tick) const;

    OceanDesc desc_;
    mutable std::recursive_mutex mutex_;
    mutable std::map<SeaKey, std::shared_ptr<const Spectrum>> spectra_;
    mutable std::vector<SeaKey> spectrum_order_;  ///< oldest first, for eviction
    mutable std::map<std::pair<SeaKey, std::int64_t>, std::shared_ptr<const WaveGrids>> grids_;
    mutable std::map<std::pair<std::uint32_t, std::int64_t>,
                     std::shared_ptr<const std::vector<std::array<KeyWeight, 4>>>>
        states_;
    mutable std::map<std::int64_t, std::vector<TideRaiser>> raisers_;
};

}  // namespace veach::water
