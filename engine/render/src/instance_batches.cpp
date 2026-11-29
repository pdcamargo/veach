#include "instance_batches.hpp"

#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>

#include <algorithm>
#include <span>
#include <vector>

namespace veach::render {

namespace {

constexpr std::uint32_t groups_per_row = 32768;  ///< as in shaders/instance_batches.slang

}  // namespace

BatchExpander::~BatchExpander() {
    if (device_ == nullptr) {
        return;
    }
    for (auto& [key, entry] : entries_) {
        if (entry.buffer.is_valid()) {
            device_->destroy(entry.buffer);
        }
    }
    if (pipeline_.is_valid()) {
        device_->destroy(pipeline_);
    }
}

Result<> BatchExpander::prepare(rhi::Device& device) {
    device_ = &device;
    auto pipeline = device.create_compute_pipeline(
        {&veach_render_shaders::instance_batches(), "batch_expand", {64, 1, 1}, "instance batches"});
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    pipeline_ = *pipeline;
    return {};
}

rhi::BufferHandle BatchExpander::buffer(const std::shared_ptr<const BatchData>& data, std::uint64_t frame) {
    auto it = entries_.find(data.get());
    if (it != entries_.end() && it->second.data.lock() == data) {
        it->second.used = frame;
        return it->second.buffer;
    }
    if (it != entries_.end()) {  // the address was reused by new data: the old buffer is stale
        if (it->second.buffer.is_valid()) {
            device_->destroy(it->second.buffer);
        }
        entries_.erase(it);
    }
    const std::vector<BatchInstance> one(data->instances.empty() ? 1 : 0);
    const std::vector<BatchInstance>& instances = data->instances.empty() ? one : data->instances;
    auto buffer = device_->create_buffer({.size = instances.size() * sizeof(BatchInstance),
                                          .debug_name = "instance batch",
                                          .stride = sizeof(BatchInstance)},
                                         std::as_bytes(std::span(instances)));
    if (!buffer) {
        log::error("render", buffer.error());
        return {};
    }
    entries_.emplace(data.get(), Entry{data, *buffer, frame});
    return *buffer;
}

void BatchExpander::sweep(std::uint64_t frame) {
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->second.used == frame && !it->second.data.expired()) {
            ++it;
            continue;
        }
        if (it->second.buffer.is_valid()) {
            device_->destroy(it->second.buffer);
        }
        it = entries_.erase(it);
    }
}

std::vector<rhi::ResourceRef> BatchExpander::resident() const {
    std::vector<rhi::ResourceRef> refs;
    refs.reserve(entries_.size());
    for (const auto& [key, entry] : entries_) {
        refs.emplace_back(entry.buffer);
    }
    return refs;
}

void BatchExpander::record(RenderGraph& graph, GraphResource records, const std::function<void(PassBuilder&)>& reads,
                           const BatchExpandParams& params, std::optional<GraphResource> ground) {
    VEACH_ZONE("BatchExpander::record");
    if (params.group_count == 0) {
        return;
    }
    graph.add_compute_pass(
        "instance batches",
        [&](PassBuilder& b) {
            reads(b);
            b.write(records);
        },
        [params, records, ground, pipeline = pipeline_](PassContext& ctx) {
            BatchExpandParams p = params;
            p.records = ctx.device.descriptor(ctx.buffer(records), rhi::View::storage);
            if (ground) {
                p.ground = ctx.device.descriptor(ctx.texture(*ground));
            }
            ctx.cmd.set_pipeline(pipeline);
            ctx.cmd.set_parameters(p);
            const std::uint32_t x = std::min(p.group_count, groups_per_row);
            const std::uint32_t y = (p.group_count + groups_per_row - 1) / groups_per_row;
            ctx.cmd.dispatch(x, y);
        });
}

}  // namespace veach::render
