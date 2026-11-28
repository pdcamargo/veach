#pragma once

// The canonical sea in the renderer (docs/specs/water/spec.md, ADR 0110): turns a water::Ocean seen by a camera into
// the render::OceanFrame the OceanSurface feature draws (the same spectra, chart and tick, so the drawn long waves are
// the canonical ones), and decides the camera's medium from the canonical surface. An extractor calls it each frame.
//
//   veach::OceanFrames frames;  // keeps what does not change between frames (the mask's upload)
//   out.emplace<render::OceanFrame>(frames.build(ocean, {.camera_body_fixed = p, .render_from_body = r, ...}));

#include <veach/render/ocean.hpp>
#include <veach/water/ocean.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace veach {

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
};

/// Whether the mask has water anywhere the surface's rings would reach from the camera (sampled on rings around the
/// footpoint): when not, there is nothing to draw.
[[nodiscard]] bool water_in_reach(const water::Ocean& ocean, const math::dvec3& camera_body_fixed);

/// The camera's medium by the canonical surface: water (with its depth below the surface) when the camera is under
/// the sea over it, else unchanged. A sealed interior stays one (ADR 0106).
void apply_camera_medium(const water::Ocean& ocean, const math::dvec3& camera_body_fixed, std::int64_t tick,
                         std::uint64_t body_frame, render::RenderView::CameraMedium& medium);

}  // namespace veach
