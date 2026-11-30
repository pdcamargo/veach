#pragma once

// The clouds' GPU side (docs/specs/clouds/spec.md, shaders/clouds.slang): the noise volumes, the weather maps, the
// shadow map the sky's shading reads (before shading), and the march, resolve and composite into the scene's radiance
// (before temporal AA, ADR 0132). The scene renderer drives it.

#include <veach/core/error.hpp>
#include <veach/render/clouds.hpp>
#include <veach/render/render_graph.hpp>
#include <veach/render/renderer.hpp>

#include <functional>
#include <memory>
#include <optional>

namespace veach::render {

/// What the composite needs from the real-time renderer (ADR 0132: before temporal AA, at the internal resolution).
struct CloudCompositeInputs {
    GraphResource image;   ///< rgba16_float, the pre-exposed radiance (written in place): alpha 1 + backdrop share
    GraphResource depth;   ///< the frame's depth (reverse-Z): opaque and the forward surfaces that write it
    GraphResource motion;  ///< rg16_float motion vectors: the clouds' own over the sky (written in place)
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
    /// Before temporal AA, after the forward surfaces that write depth: march, resolve and composite into `in.image`.
    /// Returns the resolved clouds for what draws after them (TransparentStage::clouds); nothing without clouds.
    [[nodiscard]] std::optional<CloudLayer> record_composite(RenderGraph& graph, const CloudCompositeInputs& in);
    /// After temporal AA and the space backdrop, on the output's `image`: the aurora's light leaves the metered share
    /// (alpha). Nothing without an aurora.
    void record_aurora_share(RenderGraph& graph, GraphResource image, std::uint32_t width, std::uint32_t height);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace veach::render
