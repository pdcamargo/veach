#include "grass.hpp"

#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>

#include "veach_render_shaders.hpp"

#include <algorithm>
#include <cmath>

namespace veach::render {

namespace {

static_assert(rhi::parameters_match<TrampleParams>(
    veach_render_shaders::layout::grass_trample,
    {VEACH_PARAM(TrampleParams, center), VEACH_PARAM(TrampleParams, e1), VEACH_PARAM(TrampleParams, e2),
     VEACH_PARAM(TrampleParams, up), VEACH_PARAM(TrampleParams, ground_center), VEACH_PARAM(TrampleParams, ground_up),
     VEACH_PARAM(TrampleParams, ground_e1), VEACH_PARAM(TrampleParams, ground_e2), VEACH_PARAM(TrampleParams, bodies),
     VEACH_PARAM(TrampleParams, previous), VEACH_PARAM(TrampleParams, next), VEACH_PARAM(TrampleParams, ground),
     VEACH_PARAM(TrampleParams, sampler), VEACH_PARAM(TrampleParams, body_count), VEACH_PARAM(TrampleParams, valid)}));

/// How long flattened grass takes to stand back up (s, the push's e-folding time).
constexpr float recovery_s = 4.0f;
/// Frames without a body after which the map is fully recovered and no longer drawn.
constexpr std::uint32_t idle_frames = 600;

}  // namespace

GrassTrample::~GrassTrample() {
    if (device_ == nullptr) {
        return;
    }
    for (const rhi::TextureHandle t : maps_) {
        if (t.is_valid()) {
            device_->destroy(t);
        }
    }
    if (pipeline_.is_valid()) {
        device_->destroy(pipeline_);
    }
}

Result<> GrassTrample::prepare(rhi::Device& device) {
    device_ = &device;
    auto pipeline =
        device.create_compute_pipeline({&veach_render_shaders::grass_trample(), "trample", {8, 8, 1}, "grass trample"});
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    pipeline_ = *pipeline;
    for (rhi::TextureHandle& t : maps_) {
        auto texture =
            device.create_texture({trample_texels, trample_texels, rhi::Format::rg16_float,
                                   rhi::TextureUsage::storage | rhi::TextureUsage::sampled, "grass trample map"});
        if (!texture) {
            return std::unexpected(texture.error());
        }
        t = *texture;
    }
    return {};
}

std::vector<math::vec4> GrassTrample::pack(std::span<const GrassInteraction> bodies) {
    std::vector<math::vec4> out;
    out.reserve(2 * std::min(bodies.size(), max_bodies));
    for (std::size_t k = 0; k < bodies.size() && k < max_bodies; ++k) {
        const GrassInteraction& b = bodies[k];
        out.emplace_back(b.position, b.radius_m);
        out.emplace_back(b.strength, b.reach_m, b.downwash ? 1.0f : 0.0f, 0.0f);
    }
    return out;
}

std::optional<GraphResource> GrassTrample::record(RenderGraph& graph, GrassFrame& frame, rhi::BufferHandle body_buffer,
                                                  std::uint32_t body_count, const math::vec3& camera,
                                                  const math::vec3& up, const math::dvec3& origin, float dt_s,
                                                  std::optional<GraphResource> ground_map, rhi::SamplerHandle sampler) {
    VEACH_ZONE("GrassTrample::record");
    if (!pipeline_.is_valid()) {
        return std::nullopt;
    }
    quiet_frames_ = body_count == 0 ? quiet_frames_ + 1 : 0;
    if (quiet_frames_ > idle_frames) {
        valid_ = false;  // recovered: nothing left to keep
        has_anchor_ = false;
        return std::nullopt;
    }
    // The map's axes (the ground map's) and its center on a grid of whole texels in the frame, in double: the camera
    // moving by part of a texel never resamples the map.
    const math::vec3 u = math::normalize(up);
    const math::vec3 e1 = math::normalize(
        math::cross(std::abs(u.y) < 0.9f ? math::vec3(0.0f, 1.0f, 0.0f) : math::vec3(1.0f, 0.0f, 0.0f), u));
    const math::vec3 e2 = math::cross(u, e1);
    const double texel = 2.0 * static_cast<double>(trample_half_m) / trample_texels;
    const math::dvec3 absolute = origin + math::dvec3(camera);
    const double a1 = math::dot(absolute, math::dvec3(e1));
    const double a2 = math::dot(absolute, math::dvec3(e2));
    const std::array<std::int64_t, 2> anchor{static_cast<std::int64_t>(std::floor(a1 / texel + 0.5)),
                                             static_cast<std::int64_t>(std::floor(a2 / texel + 0.5))};
    const math::vec3 center = camera + e1 * static_cast<float>(static_cast<double>(anchor[0]) * texel - a1) +
                              e2 * static_cast<float>(static_cast<double>(anchor[1]) * texel - a2);
    std::array<std::int64_t, 2> moved{0, 0};
    bool valid = valid_ && has_anchor_;
    if (valid) {
        moved = {anchor[0] - anchor_[0], anchor[1] - anchor_[1]};
        valid = std::abs(moved[0]) < trample_texels && std::abs(moved[1]) < trample_texels;
    }
    anchor_ = anchor;
    has_anchor_ = true;

    TrampleParams p;
    p.center = math::vec4(center, trample_half_m);
    p.e1 = math::vec4(e1, std::exp(-std::clamp(dt_s, 0.0f, 0.25f) / recovery_s));
    p.e2 = math::vec4(e2, static_cast<float>(moved[0]));
    p.up = math::vec4(u, static_cast<float>(moved[1]));
    p.ground_center = frame.ground_center;
    p.ground_up = frame.ground_up;
    p.ground_e1 = frame.ground_e1;
    p.ground_e2 = math::vec4(math::vec3(frame.ground_e2), ground_map ? 1.0f : 0.0f);
    p.body_count = body_count;
    p.bodies = device_->descriptor(body_buffer);
    p.valid = valid ? 1u : 0u;
    p.sampler = device_->descriptor(sampler);

    const std::uint32_t read = current_;
    const std::uint32_t write = 1 - current_;
    current_ = write;
    valid_ = true;
    const rhi::ResourceState before = valid ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined;
    const GraphResource previous =
        graph.import(maps_.at(read), "grass trample (last frame)", before, rhi::ResourceState::shader_read);
    const GraphResource next =
        graph.import(maps_.at(write), "grass trample", rhi::ResourceState::undefined, rhi::ResourceState::shader_read);
    const GraphResource body_data = graph.import(body_buffer, "grass bodies", rhi::ResourceState::shader_read);
    graph.add_compute_pass(
        "grass trample",
        [&](PassBuilder& b) {
            b.read(body_data);
            b.read(previous);
            if (ground_map) {
                b.read(*ground_map);
            }
            b.write(next, rhi::ResourceState::shader_write);
        },
        [p, previous, next, ground_map, pipeline = pipeline_](PassContext& ctx) {
            TrampleParams q = p;
            q.previous = ctx.device.descriptor(ctx.texture(previous));
            q.next = ctx.device.descriptor(ctx.texture(next), rhi::View::storage);
            if (ground_map) {
                q.ground = ctx.device.descriptor(ctx.texture(*ground_map));
            } else {
                q.ground = ctx.device.null_descriptor(rhi::DescriptorKind::texture);
            }
            ctx.cmd.set_pipeline(pipeline);
            ctx.cmd.set_parameters(q);
            ctx.cmd.dispatch((trample_texels + 7) / 8, (trample_texels + 7) / 8);
        });
    frame.trample_center = p.center;
    frame.trample_e1 = math::vec4(e1, 1.0f);
    frame.trample_e2 = math::vec4(e2, 0.0f);
    frame.trample = device_->descriptor(maps_.at(write));
    return next;
}

}  // namespace veach::render
