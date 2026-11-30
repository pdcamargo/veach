#pragma once

// Instance batches on the GPU (render::InstanceBatch, VCH-159): each batch's instances in a buffer of their own,
// uploaded once, and the compute pass that turns them into GPU-scene records every frame
// (shaders/instance_batches.slang). The scene renderer builds the per-frame headers and templates.

#include <veach/core/error.hpp>
#include <veach/render/render_graph.hpp>
#include <veach/render/renderer.hpp>
#include <veach/rhi/shader.hpp>

#include "veach_render_shaders.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace veach::render {

/// Mirrors BatchHeader in shaders/instance_batches.slang: one per batch per frame.
struct BatchHeader {
    std::array<math::vec4, 3> world{};     ///< rows: render space from batch space
    std::array<math::vec4, 3> previous{};  ///< last frame's, in this frame's render space
    rhi::DescriptorHandle instances;
    std::uint32_t count = 0;
    std::uint32_t record_base = 0;  ///< first record in the GPU scene; two per instance
    std::uint32_t first_group = 0;
    std::uint32_t lod_template = 0;
    std::uint32_t lod_first = 0;
    std::uint32_t lod_last = 0;
    math::vec4 lod_end_lo{0.0f};
    math::vec4 lod_end_hi{0.0f};
    float visible_from = 0.0f;
    float visible_to = 0.0f;
    float band = 0.0f;
    float wind_response = 0.0f;
    float wind_reach = 0.0f;
    float wind_phase = 0.0f;
    float blend_m = 0.0f;
    std::uint32_t flags = 0;       ///< batch_snaps, batch_grounds
    float shadow_lod_from = 0.0f;  ///< InstanceBatch::shadow_lod_m (0: none)
    float grass_density = 1.0f;    ///< InstanceBatch::grass_density
    std::uint32_t pad1 = 0;
    std::uint32_t pad2 = 0;
};
constexpr std::uint32_t batch_snaps = 1u;  ///< BatchHeader::flags: instances sit on the drawn ground
constexpr std::uint32_t batch_grounds =
    2u;  ///< BatchHeader::flags: instances follow the drawn ground (InstanceBatch::ground)
static_assert(sizeof(BatchHeader) == 208);
static_assert(offsetof(BatchHeader, instances) == 96);
static_assert(offsetof(BatchHeader, lod_end_lo) == 128);

/// Mirrors BatchExpandParams.
struct alignas(16) BatchExpandParams {
    rhi::DescriptorHandle headers;
    rhi::DescriptorHandle group_batch;
    rhi::DescriptorHandle templates;
    rhi::DescriptorHandle records;
    math::vec4 camera{0.0f};
    math::vec4 wind{0.0f};
    math::vec4 wind_before{0.0f};
    std::uint32_t group_count = 0;
    std::uint32_t pad0 = 0;
    std::uint32_t pad1 = 0;
    std::uint32_t pad2 = 0;
    rhi::DescriptorHandle ground;          ///< the ground map (depth32, reverse-Z from above)
    rhi::DescriptorHandle ground_sampler;  ///< linear, clamped
    math::vec4 ground_center{0.0f};        ///< render space; w: half its width (m)
    math::vec4 ground_up{0.0f};            ///< w: the height along up of depth 1
    math::vec4 ground_e1{0.0f};            ///< w: the depth range (m)
    math::vec4 ground_e2{0.0f};            ///< w: 1 when the map exists
    rhi::DescriptorHandle grass;           ///< this frame's GrassFrame (grass tiles' records)
    std::uint32_t pad3 = 0;
    std::uint32_t pad4 = 0;
};
static_assert(rhi::parameters_match<BatchExpandParams>(
    veach_render_shaders::layout::instance_batches,
    {VEACH_PARAM(BatchExpandParams, headers),        VEACH_PARAM(BatchExpandParams, group_batch),
     VEACH_PARAM(BatchExpandParams, templates),      VEACH_PARAM(BatchExpandParams, records),
     VEACH_PARAM(BatchExpandParams, camera),         VEACH_PARAM(BatchExpandParams, wind),
     VEACH_PARAM(BatchExpandParams, wind_before),    VEACH_PARAM(BatchExpandParams, group_count),
     VEACH_PARAM(BatchExpandParams, pad0),           VEACH_PARAM(BatchExpandParams, pad1),
     VEACH_PARAM(BatchExpandParams, pad2),           VEACH_PARAM(BatchExpandParams, ground),
     VEACH_PARAM(BatchExpandParams, ground_sampler), VEACH_PARAM(BatchExpandParams, ground_center),
     VEACH_PARAM(BatchExpandParams, ground_up),      VEACH_PARAM(BatchExpandParams, ground_e1),
     VEACH_PARAM(BatchExpandParams, ground_e2),      VEACH_PARAM(BatchExpandParams, grass),
     VEACH_PARAM(BatchExpandParams, pad3),           VEACH_PARAM(BatchExpandParams, pad4)}));

class BatchExpander {
public:
    BatchExpander() = default;
    ~BatchExpander();
    BatchExpander(const BatchExpander&) = delete;
    BatchExpander& operator=(const BatchExpander&) = delete;
    BatchExpander(BatchExpander&&) = delete;
    BatchExpander& operator=(BatchExpander&&) = delete;

    [[nodiscard]] Result<> prepare(rhi::Device& device);
    /// The buffer of `data`'s instances: uploaded the first frame a batch names it, kept while batches do. Invalid on
    /// failure (logged).
    [[nodiscard]] rhi::BufferHandle buffer(const std::shared_ptr<const BatchData>& data, std::uint64_t frame);
    /// Frees the buffers no batch named this frame (retired through the frame model: frames in flight keep them).
    void sweep(std::uint64_t frame);
    /// Every instance buffer in use, for the graph's residency group.
    [[nodiscard]] std::vector<rhi::ResourceRef> resident() const;
    /// Records the expansion: `params`' buffers bound, `group_count` thread groups, writing `records`.
    void record(RenderGraph& graph, GraphResource records, const std::function<void(PassBuilder&)>& reads,
                const BatchExpandParams& params, std::optional<GraphResource> ground = std::nullopt);

private:
    struct Entry {
        std::weak_ptr<const BatchData> data;
        rhi::BufferHandle buffer;
        std::uint64_t used = 0;
    };
    rhi::Device* device_ = nullptr;
    rhi::PipelineHandle pipeline_;
    std::unordered_map<const BatchData*, Entry> entries_;
};

}  // namespace veach::render
