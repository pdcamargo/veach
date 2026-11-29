#pragma once

// The clouds' GPU side (docs/specs/clouds/spec.md, shaders/clouds.slang): the noise volumes, the weather maps, the
// shadow map the sky's shading reads (before shading), and the march, resolve and composite on the image (after
// temporal AA and the space backdrop). The scene renderer drives it.

#include <veach/core/error.hpp>
#include <veach/render/clouds.hpp>
#include <veach/render/render_graph.hpp>
#include <veach/render/renderer.hpp>

#include <functional>
#include <memory>
#include <optional>

namespace veach::render {

/// What the composite needs from the real-time renderer.
struct CloudCompositeInputs {
    GraphResource image;  ///< rgba16_float, pre-exposed radiance after temporal AA and the backdrop (written in place)
    GraphResource depth;  ///< the frame's depth (reverse-Z)
    std::optional<GraphResource> exposure_state;
    rhi::BufferHandle sky;                       ///< SkyFrame
    std::function<void(PassBuilder&)> read_sky;  ///< declares it and the sky's tables
};

class CloudRenderer {
public:
    CloudRenderer();
    ~CloudRenderer();
    CloudRenderer(const CloudRenderer&) = delete;
    CloudRenderer& operator=(const CloudRenderer&) = delete;
    CloudRenderer(CloudRenderer&&) = delete;
    CloudRenderer& operator=(CloudRenderer&&) = delete;

    [[nodiscard]] Result<> prepare(rhi::Device& device);
    /// Before shading: the frame's cloud data, the noise (once), the weather maps (when they changed) and the shadow
    /// map. Returns what the SkyFrame's cloud block needs (inactive without clouds) and, in `shadow_read`, the read the
    /// sky's passes must declare.
    [[nodiscard]] CloudShadowInfo record_shadow(RenderGraph& graph, const FrameContext& frame, const RenderView& view,
                                                std::optional<GraphResource>& shadow_read);
    /// After temporal AA and the backdrop: march, resolve and composite onto `in.image`. Nothing without clouds.
    void record_composite(RenderGraph& graph, const CloudCompositeInputs& in);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace veach::render
