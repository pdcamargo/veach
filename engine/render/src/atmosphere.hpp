#pragma once

// The physical atmosphere's lookup tables and aerial-perspective volume (ADR 0038, 0063, 0076, 0091), built by compute
// passes each frame for both renderers; the shade pass applies them through aerial_perspective() and
// sky_ambient_radiance() in shaders/veach/atmosphere.slang. The CPU side (the sun, transmittance, the sphere helpers,
// PlanetSky) is public: <veach/render/atmosphere.hpp>.

#include <veach/core/error.hpp>
#include <veach/render/atmosphere.hpp>
#include <veach/render/clouds.hpp>
#include <veach/render/render_graph.hpp>
#include <veach/render/renderer.hpp>
#include <veach/render/scene.hpp>

#include <functional>
#include <memory>

namespace veach::render {

/// What the frame's passes read about the sky: one structured-buffer element and the LUTs.
struct SkyResources {
    rhi::BufferHandle frame;                 ///< one SkyFrame
    std::function<void(PassBuilder&)> read;  ///< declares the buffer and the LUTs
};

class AtmosphereRenderer {
public:
    AtmosphereRenderer();
    ~AtmosphereRenderer();
    AtmosphereRenderer(const AtmosphereRenderer&) = delete;
    AtmosphereRenderer& operator=(const AtmosphereRenderer&) = delete;
    AtmosphereRenderer(AtmosphereRenderer&&) = delete;
    AtmosphereRenderer& operator=(AtmosphereRenderer&&) = delete;

    [[nodiscard]] Result<> prepare(rhi::Device& device);
    /// Builds this frame's tables for `view` (the physical sky only) and uploads its SkyFrame.
    /// `clouds`: the clouds' shadow map for the SkyFrame's cloud block (none: no clouds); `cloud_shadow` its read,
    /// for the aerial-perspective volume (the air under the clouds is in their shade). `world`: the frame's weather on
    /// the ground and lightning (SurfaceWeatherFrame, LightningFrame) for the SkyFrame's weather block.
    [[nodiscard]] SkyResources record(RenderGraph& graph, const ResolvedSky& sky, const RenderView& view,
                                      const CloudShadowInfo* clouds = nullptr,
                                      std::optional<GraphResource> cloud_shadow = std::nullopt,
                                      const RenderWorld* world = nullptr);
    /// Media whose transmittance and multiple-scattering tables were built so far (AtmosphereLutCache::builds).
    [[nodiscard]] std::uint64_t medium_builds() const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace veach::render
