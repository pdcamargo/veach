#pragma once

// Grass blades (docs/specs/grass/spec.md, ADR 0137): what the GPU reads to turn a tile's blade data into blades this
// frame (shaders/veach/grass.slang), and the trample map bodies press into the field (shaders/grass_trample.slang).

#include <veach/core/error.hpp>
#include <veach/core/math.hpp>
#include <veach/render/render_graph.hpp>
#include <veach/render/renderer.hpp>
#include <veach/rhi/rhi.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace veach::render {

/// Mirrors GrassFrame in shaders/veach/grass.slang: one per frame, in an upload buffer every grass tile's record names.
struct GrassFrame {
    math::vec4 camera{0.0f};          ///< render space
    math::vec4 wind{0.0f};            ///< render space m/s; w: phase time (s, wrapped at wind_period_s)
    math::vec4 wind_before{0.0f};     ///< last frame's
    math::vec4 world{0.0f};           ///< xyz: render space's origin in its frame, wrapped (grass_world_period_m)
    math::vec4 ground_center{0.0f};   ///< the ground map (as BatchExpandParams); w: half its width
    math::vec4 ground_up{0.0f};       ///< w: the height of depth 1
    math::vec4 ground_e1{0.0f};       ///< w: the depth range
    math::vec4 ground_e2{0.0f};       ///< w: 0 no map, 1 the map, 2 the map and its albedo
    math::vec4 trample_center{0.0f};  ///< render space; w: half its width (m)
    math::vec4 trample_e1{0.0f};      ///< w: 1 when the map exists
    math::vec4 trample_e2{0.0f};
    rhi::DescriptorHandle ground;
    rhi::DescriptorHandle albedo;
    rhi::DescriptorHandle trample;
    rhi::DescriptorHandle sampler;
};
static_assert(sizeof(GrassFrame) == 208);
static_assert(offsetof(GrassFrame, ground) == 176);

/// Render space's origin is wrapped at this period before it reaches the GPU's noise (the gusts' lattices divide it:
/// 4,200 m is 600 s of gust fronts at 7 m/s, shaders/veach/grass.slang).
inline constexpr double grass_world_period_m = 4200.0;

/// The trample map: texels over trample_half_m on each side of a center on a grid anchored near the camera.
inline constexpr std::uint32_t trample_texels = 256;
inline constexpr float trample_half_m = 32.0f;

/// Mirrors TrampleParams in shaders/grass_trample.slang.
struct alignas(16) TrampleParams {
    math::vec4 center{0.0f};         ///< render space: this frame's map center; w: half its width (m)
    math::vec4 e1{0.0f};             ///< w: what last frame's push keeps this frame (exp(-dt / recovery))
    math::vec4 e2{0.0f};             ///< w: texels the grid moved since last frame along e1 ...
    math::vec4 up{0.0f};             ///< w: ... and along e2
    math::vec4 ground_center{0.0f};  ///< the ground map, to tell how high a body is
    math::vec4 ground_up{0.0f};
    math::vec4 ground_e1{0.0f};
    math::vec4 ground_e2{0.0f};  ///< w: 1 when the map exists
    /// Two float4s per body: render-space position and radius (m); strength, reach above the ground (m), 1 for a
    /// craft's downwash.
    rhi::DescriptorHandle bodies;
    rhi::DescriptorHandle previous;
    rhi::DescriptorHandle next;
    rhi::DescriptorHandle ground;
    rhi::DescriptorHandle sampler;
    std::uint32_t body_count = 0;
    std::uint32_t valid = 0;  ///< 1: `previous` holds last frame's map
};
static_assert(sizeof(TrampleParams) <= 240);

/// The trample map: two textures written in turn (last frame's is read), kept across frames.
class GrassTrample {
public:
    GrassTrample() = default;
    ~GrassTrample();
    GrassTrample(const GrassTrample&) = delete;
    GrassTrample& operator=(const GrassTrample&) = delete;
    GrassTrample(GrassTrample&&) = delete;
    GrassTrample& operator=(GrassTrample&&) = delete;

    [[nodiscard]] Result<> prepare(rhi::Device& device);
    static constexpr std::size_t max_bodies = 64;
    /// The bodies as the map's pass reads them (TrampleParams::bodies): two float4s each, at most max_bodies.
    [[nodiscard]] static std::vector<math::vec4> pack(std::span<const GrassInteraction> bodies);
    /// Records this frame's map: last frame's moved onto this frame's grid and recovered by `dt_s`, the bodies
    /// (`body_buffer`: pack()'s, `body_count` of them) pressed in. Returns the map and fills `frame`'s trample fields
    /// (its ground fields must be set); nothing once no body has pressed for a while and the map has recovered.
    std::optional<GraphResource> record(RenderGraph& graph, GrassFrame& frame, rhi::BufferHandle body_buffer,
                                        std::uint32_t body_count, const math::vec3& camera, const math::vec3& up,
                                        const math::dvec3& origin, float dt_s, std::optional<GraphResource> ground_map,
                                        rhi::SamplerHandle sampler);
    void reset() { valid_ = false; }

private:
    rhi::Device* device_ = nullptr;
    rhi::PipelineHandle pipeline_;
    std::array<rhi::TextureHandle, 2> maps_{};
    std::uint32_t current_ = 0;
    bool valid_ = false;
    bool has_anchor_ = false;
    std::array<std::int64_t, 2> anchor_{};  ///< last frame's center, in whole texels of the frame's grid
    std::uint32_t quiet_frames_ = 0;        ///< frames since a body last pressed
};

}  // namespace veach::render
