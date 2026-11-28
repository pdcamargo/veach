#pragma once

// The ocean's GPU side, first version (docs/specs/water/spec.md, ADR 0110): the canonical band of veach::water's waves
// evaluated on the GPU from the same coefficients, the same chart and the same integer phases, and a plain shaded
// sea-level surface displaced by it, drawn in the transparent stage (TransparentStage) so it has depth, motion and a
// surface id. Not the final look: no short waves, foam, refraction or reflections yet (VCH-155 phase 5); the owner's
// bar for that look is in the spec.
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
#include <string_view>
#include <vector>

namespace veach::render {

/// The most sea states (water::SeaKey) drawn at once; more are dropped, smallest weight first, with a warning.
inline constexpr std::uint32_t ocean_max_slots = 8;
inline constexpr std::uint32_t ocean_max_raisers = 4;
inline constexpr std::uint32_t ocean_max_probes = 256;
/// The canonical bands as the GPU evaluates them: water::canonical_bands (veach/runtime/ocean.hpp checks they agree).
inline constexpr std::array<std::uint32_t, 2> ocean_band_grid{128, 64};
inline constexpr std::array<std::int32_t, 2> ocean_band_radius{36, 16};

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
struct OceanFrame {
    std::uint64_t surface = 0;  ///< a stable key: the surface id (temporal AA), and a new key restarts motion
    double radius_m = 0.0;      ///< mean sea level from the body's center
    /// The mean-sea-level point under the camera, in render space (camera-relative precision).
    math::vec3 footpoint{0.0f};
    math::mat3 render_from_body{1.0f};            ///< rotation: body-fixed axes into render space's
    math::dvec3 camera_direction{0.0, 1.0, 0.0};  ///< body-fixed unit direction of the footpoint
    double camera_height_m = 2.0;                 ///< above mean sea level (how far the rings reach)
    std::int64_t tick = 0;                        ///< the universe tick the waves are at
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
    };
    std::vector<Slot> slots;
    std::vector<math::vec4> raisers;                         ///< tide raisers: body-fixed direction, amplitude (m)
    std::shared_ptr<const std::vector<std::uint32_t>> mask;  ///< 1 where water reaches, per mask cell; null: everywhere
    std::uint32_t mask_cells = 0;
    std::uint64_t mask_key = 0;  ///< a changed key re-uploads the mask
    /// Body-fixed unit directions whose displacement the GPU evaluates and reads back (OceanSurface::probes()).
    std::vector<math::dvec3> probes;
    math::vec3 color{0.006f, 0.03f, 0.045f};  ///< the plain surface's diffuse color (deep water)
    float roughness = 0.08f;
};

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
    /// The waves' grids (if the transparent stage has not made them this frame) and the probes.
    void record(RenderGraph& graph, const FrameContext& frame) override;
    /// The waves' grids, then the surface.
    void record_transparent(RenderGraph& graph, const FrameContext& frame, const TransparentStage& stage) override;

    /// The last probes the GPU read back (frames in flight frames late; Renderer::readbacks().flush() delivers now),
    /// and the tick they were for.
    [[nodiscard]] const std::vector<OceanProbe>& probes() const;
    [[nodiscard]] std::int64_t probe_tick() const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace veach::render
