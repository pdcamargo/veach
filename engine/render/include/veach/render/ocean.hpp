#pragma once

// The ocean's GPU side (docs/specs/water/spec.md, docs/specs/visual-ocean/spec.md; ADR 0110, ADR 0111): the canonical
// band of veach::water's waves evaluated on the GPU from the same coefficients, the same chart and the same integer
// phases, the visual band's short waves on top (normals and roughness), and the surface drawn in the transparent stage
// (TransparentStage) with depth, motion and a surface id: Fresnel reflection of the sky and the sun's glint, refraction
// of the opaque image through absorbing, scattering water, foam from the waves' folding, and the shore: shoaling,
// surf, swash running up the beach and back, wet sand.
//
// The renderer never sees veach::water: a module's extractor fills an OceanFrame (veach/runtime/ocean.hpp does it from
// a water::Ocean) and the OceanSurface feature draws it.
//
//   renderer.add_feature(std::make_unique<veach::render::OceanSurface>());
//   renderer.add_extractor("ocean", [](const World& w, RenderWorld& out) { out.emplace<OceanFrame>(...); });
//
// Precision (ADR 0045): every position the GPU sees is relative to the camera. The chart's coordinates of the camera
// are taken modulo each band's patch in double here, and each vertex adds its offset from the camera computed in a
// form without cancellation, so the waves keep their phase on a 10,000 km chart.

#include <veach/core/math.hpp>
#include <veach/render/renderer.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace veach::render {

/// The most sea states (water::SeaKey) drawn at once; more are dropped, smallest weight first, with a warning.
inline constexpr std::uint32_t ocean_max_slots = 8;
inline constexpr std::uint32_t ocean_max_raisers = 4;
inline constexpr std::uint32_t ocean_max_probes = 256;
/// The bands as the GPU evaluates them: water::canonical_bands, then water::visual_bands (veach/runtime/ocean.hpp
/// checks they agree).
inline constexpr std::array<std::uint32_t, 4> ocean_band_grid{128, 64, 128, 128};
inline constexpr std::array<std::int32_t, 4> ocean_band_radius{36, 16, 40, 32};
inline constexpr std::array<double, 4> ocean_band_size_m{500.0, 85.0, 85.0, 13.0};
/// Texels a side of each level of the shore map (OceanFrame::Shore).
inline constexpr std::uint32_t ocean_shore_size = 256;
inline constexpr std::uint32_t ocean_shore_levels = 2;

/// How far the surface's rings reach from the footpoint, m: past the horizon from `height_m` above mean sea level.
[[nodiscard]] inline double ocean_ring_reach(double radius_m, double height_m) {
    const double h = height_m > 1.0 ? height_m : 1.0;
    const double horizon = std::sqrt(2.0 * radius_m * h + h * h);
    const double reach = 1.5 * horizon + 100.0;
    return reach < 300.0 ? 300.0 : (reach > 1.5 * radius_m ? 1.5 * radius_m : reach);
}

/// One wave of a band (OceanWave in shaders/ocean.slang): h0 (xy) and conj(h0(-k)) (zw), ω = m × 2π / 1000 s.
struct OceanWave {
    math::vec4 h0{0.0f};
    std::int32_t m = 0;
    std::array<std::uint32_t, 3> pad{};
};
static_assert(sizeof(OceanWave) == 32);

/// What the ocean looks like this frame, from a module's extractor (RenderWorld::emplace<OceanFrame>).
/// How the water absorbs and scatters light (per meter, linear rgb), from where it is: the sea's own (clear tropical
/// water is blue, temperate water greener, polar water dark) and the sediment near coasts.
struct WaterOptics {
    math::vec3 absorption{0.45f, 0.065f, 0.018f};       ///< pure water plus what is dissolved in it
    math::vec3 backscatter{0.0006f, 0.0011f, 0.0024f};  ///< what scatters back up (particles, molecules)
    float scatter_ratio = 25.0f;                        ///< all scattering over the backscatter: how far one sees
    math::vec3 sediment{0.012f, 0.011f, 0.007f};        ///< backscatter of suspended sediment in the shallows
    float sediment_depth_m = 18.0f;                     ///< water shallower than this carries sediment, more nearer
};

/// Water optics by the sea's surface temperature: clear blue warm seas, greener temperate ones, dark polar ones.
[[nodiscard]] WaterOptics water_optics(float temperature_c);

/// The share of the sea whitecaps cover at a wind speed 10 m up (Monahan and O'Muircheartaigh 1980): about 1 % at
/// 10 m/s, a tenth at 20 m/s, none in a light air. The foam's coverage follows it.
[[nodiscard]] float ocean_whitecap_coverage(float wind_speed);
/// z such that a standard normal variable exceeds it with probability `fraction` (at most 0.5): where the surface's
/// compression must reach, in standard deviations, for that share of it to break.
[[nodiscard]] float ocean_upper_quantile(float fraction);

struct OceanFrame {
    std::uint64_t surface = 0;  ///< a stable key: the surface id (temporal AA), and a new key restarts motion
    double radius_m = 0.0;      ///< mean sea level from the body's center
    /// The mean-sea-level point under the camera, in render space (camera-relative precision).
    math::vec3 footpoint{0.0f};
    math::mat3 render_from_body{1.0f};            ///< rotation: body-fixed axes into render space's
    math::dvec3 camera_direction{0.0, 1.0, 0.0};  ///< body-fixed unit direction of the footpoint
    double camera_height_m = 2.0;                 ///< above mean sea level (how far the rings reach)
    std::int64_t tick = 0;                        ///< the universe tick the waves are at
    double gravity = 9.81;                        ///< m/s² at sea level (the surf's speed)
    float fraction = 0.0f;  ///< of a tick past it (render interpolation; 0 until the clock has one)
    float choppiness = 0.9f;
    double blend_band_m = 1500.0;
    std::uint32_t sea_cells = 8;
    /// The chart's faces, body-fixed (water::chart_face): normal, s, t.
    std::array<std::array<math::dvec3, 3>, 6> faces{};
    struct Slot {
        std::uint64_t key = 0;  ///< identifies its spectrum: a changed key re-uploads the waves
        std::uint32_t face = 0;
        std::array<std::vector<OceanWave>, 2> waves;  ///< per band, dense over |ix|, |iy| <= radius, (iy, ix) order
        std::vector<float> weights;                   ///< its weight at each sea-state cell of its face (cells²)
        /// The visual band (water::visual_bands), like `waves`; null: none (calm, or a test).
        std::shared_ptr<const std::array<std::vector<OceanWave>, 2>> visual;
        float wind_speed = 0.0f;  ///< m/s
        float wind_angle = 0.0f;  ///< radians in its face's chart axes: where the wind blows to
        float significant_height_m = 0.0f;
        float peak_wavelength_m = 0.0f;
        /// Mean square slope of each band: the canonical two, the visual two, and the rest (Cox and Munk's total less
        /// the drawn bands): what becomes roughness where a band is too small to draw.
        std::array<float, 5> slope_variance{};
    };
    std::vector<Slot> slots;
    std::vector<math::vec4> raisers;  ///< tide raisers: body-fixed direction, amplitude (m)
    /// 1 where water reaches, per mask cell (face, row, column), then the ground above mean sea level at each cell's
    /// center (float bits, the same order; optional): far away, where the terrain is coarser than its coasts, the
    /// coastline follows it. Null: water everywhere.
    std::shared_ptr<const std::vector<std::uint32_t>> mask;
    std::uint32_t mask_cells = 0;
    std::uint64_t mask_key = 0;  ///< a changed key re-uploads the mask
    /// Body-fixed unit directions whose displacement the GPU evaluates and reads back (OceanSurface::probes()).
    std::vector<math::dvec3> probes;
    WaterOptics optics;
    OceanLook look;  ///< the OceanLook component's, when a world has one
    /// The ground near the camera (visual tier): heights above mean sea level on a square in the tangent plane at
    /// `center`, for shoaling, surf and swash. Two levels, fine then coarse; a level with no heights is not used (the
    /// sea is deep there as far as the shore effects go).
    struct Shore {
        math::dvec3 center{0.0, 1.0, 0.0};  ///< body-fixed unit direction of the square's center
        math::dvec3 e1{1.0, 0.0, 0.0};      ///< body-fixed tangent axes: texel (i, j) is at (i + 0.5 - n/2) e1 ...
        math::dvec3 e2{0.0, 0.0, 1.0};
        double extent_m = 0.0;                               ///< the square's side
        std::shared_ptr<const std::vector<float>> ground_m;  ///< ocean_shore_size², row j then column i
        std::uint64_t key = 0;                               ///< a changed key re-uploads it
    };
    std::array<Shore, ocean_shore_levels> shore;
};

/// The signed distance to the shoreline (mean sea level) of a shore level's ground, m: positive on land, negative in
/// the water (two chamfer passes; within a texel of the exact distance). The swash reaches only so far up a beach.
[[nodiscard]] std::vector<float> ocean_shore_distance(std::span<const float> ground_m, double texel_m);
/// The tangent axes the shore map uses at a center direction (OceanFrame::Shore::e1, e2).
void ocean_shore_axes(const math::dvec3& center, math::dvec3& e1, math::dvec3& e2);
/// The body-fixed points (on the unit sphere) of a shore level's texels, in its order: what to sample the ground at.
[[nodiscard]] std::vector<math::dvec3> ocean_shore_directions(const math::dvec3& center, double extent_m,
                                                              double radius_m);

/// What the GPU computed at a probe direction: the forward displacement of the chart point there.
struct OceanProbe {
    math::dvec3 direction{0.0};   ///< the probe, as given
    math::dvec3 horizontal{0.0};  ///< tangent offset, body-fixed, m
    double height_m = 0.0;        ///< the waves above the still level
    double tide_m = 0.0;
    bool water = false;  ///< the mask has water there
};

class OceanSurface final : public RenderFeature {
public:
    OceanSurface();
    ~OceanSurface() override;
    OceanSurface(const OceanSurface&) = delete;
    OceanSurface& operator=(const OceanSurface&) = delete;
    OceanSurface(OceanSurface&&) = delete;
    OceanSurface& operator=(OceanSurface&&) = delete;

    [[nodiscard]] std::string_view name() const override { return "veach.ocean"; }
    [[nodiscard]] Result<> prepare(rhi::Device& device) override;
    /// With probes to read back: the waves' grids (if the transparent stage has not made them this frame) and the
    /// probes.
    void record(RenderGraph& graph, const FrameContext& frame) override;
    /// The waves' grids, then the surface.
    void record_transparent(RenderGraph& graph, const FrameContext& frame, const TransparentStage& stage) override;
    /// The water refracts the opaque image and fades into the ground by its depth.
    [[nodiscard]] bool reads_opaque_copy() const override { return true; }

    /// The last probes the GPU read back (frames in flight frames late; Renderer::readbacks().flush() delivers now),
    /// and the tick they were for.
    [[nodiscard]] const std::vector<OceanProbe>& probes() const;
    [[nodiscard]] std::int64_t probe_tick() const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace veach::render
