#pragma once

// The canonical sea in the renderer (docs/specs/water/spec.md, ADR 0110): turns a water::Ocean seen by a camera into
// the render::OceanFrame the OceanSurface feature draws (the same spectra, chart and tick, so the drawn long waves are
// the canonical ones), and decides the camera's medium from the canonical surface. An extractor calls it each frame.
//
//   veach::OceanFrames frames;  // keeps what does not change between frames (the mask's upload)
//   out.emplace<render::OceanFrame>(frames.build(ocean, {.camera_body_fixed = p, .render_from_body = r, ...}));

#include <veach/ecs/flecs.hpp>
#include <veach/render/ocean.hpp>
#include <veach/water/ocean.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace veach {

/// A sea on a round body, as a component (ADR 0113): on an entity whose FrameTransform is the body's center, a sphere
/// of water of `radius` with canonical waves under a steady wind (water::Ocean, ADR 0110), drawn by OceanSurface and
/// deciding the camera's medium. For a game without the space toolbox (which gives its bodies seas from their planet
/// types); OceanLook sets how it looks. Scriptable.
struct OceanBody {
    double radius = 6371000.0;   ///< mean sea level from the center, m
    double wind_speed = 8.0;     ///< m/s, 10 m above the surface
    double wind_heading = 90.0;  ///< degrees from north (+Y at the body's top) toward east: where the wind blows to
    std::int64_t seed = 1;       ///< the waves' random draws
    double gravity = 9.81;       ///< m/s² at sea level
};

/// Registers OceanBody, and draws the sea of every OceanBody the camera is near: the extractor and the OceanSurface
/// feature (when there is a renderer). The space toolbox's UniverseModule draws its own bodies' seas the same way.
struct OceanModule {
    explicit OceanModule(World& world);
};

/// Where the camera is, for the ocean of one body.
struct OceanView {
    math::dvec3 camera_body_fixed{0.0};  ///< the camera in the body-fixed frame, m
    math::dmat3 render_from_body{1.0};   ///< rotation: body-fixed axes into render space's
    math::vec3 camera_render{0.0f};      ///< the camera in render space
    std::int64_t tick = 0;
    float fraction = 0.0f;
    std::uint64_t surface = 0;        ///< a stable key for this body's sea (its frame entity)
    std::vector<math::dvec3> probes;  ///< body-fixed unit directions for the GPU to evaluate (tests)
};

class OceanFrames {
public:
    /// The frame for `ocean` seen from `view`: the sea states of every face and cell the rings can reach, with their
    /// spectra and per-cell weights, the tide raisers and the mask.
    [[nodiscard]] render::OceanFrame build(const water::Ocean& ocean, const OceanView& view);

private:
    std::shared_ptr<const std::vector<std::uint32_t>> mask_;
    std::uint64_t mask_hash_ = 0;
    std::shared_ptr<const water::OceanMask> mask_source_;  ///< the mask mask_ was made from: immutable, hashed once
    /// The visual band of each sea state drawn lately (by the slot's key), and its bands' slope variances.
    struct Visual {
        std::shared_ptr<const std::array<std::vector<render::OceanWave>, 2>> waves;
        std::array<float, 5> variance{};
        std::uint64_t frame = 0;
    };
    std::map<std::uint64_t, Visual> visual_;
    std::uint64_t frame_ = 0;
};

/// Whether the mask has water anywhere the surface's rings would reach from the camera (sampled on rings around the
/// footpoint): when not, there is nothing to draw.
[[nodiscard]] bool water_in_reach(const water::Ocean& ocean, const math::dvec3& camera_body_fixed);

/// The camera's medium by the canonical surface: water (with its depth below the surface) when the camera is under
/// the sea over it, else unchanged. A sealed interior stays one (ADR 0106).
void apply_camera_medium(const water::Ocean& ocean, const math::dvec3& camera_body_fixed, std::int64_t tick,
                         std::uint64_t body_frame, render::RenderView::CameraMedium& medium);

}  // namespace veach
