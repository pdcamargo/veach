// Particles on the GPU (veach/render/particles.hpp, shaders/particles.slang, ADR 0119).

#include <veach/render/particles.hpp>

#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/render/lightning.hpp>

#include "veach_render_shaders.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <unordered_map>

namespace veach::render {

namespace {

constexpr std::uint32_t bucket_count = 4096;
constexpr std::uint32_t counter_count = 8;
constexpr std::uint32_t flag_auto_exposure = 1u;
constexpr std::uint32_t flag_depth = 2u;
constexpr std::uint32_t flag_clouds = 4u;  ///< the sky's clouds are bound (TransparentStage::clouds, ADR 0132)
constexpr std::uint64_t args_emit_offset = 0;
constexpr std::uint64_t args_update_offset = 16;
constexpr std::uint64_t args_scatter_offset = 32;
constexpr std::uint64_t args_draw_offset = 48;

/// Mirrors ParticleDraw in shaders/particles.slang.
struct ParticleDrawGpu {
    math::vec4 position{0.0f};
    math::vec4 velocity{0.0f};
    math::vec4 radiance{0.0f};
};
static_assert(sizeof(ParticleDrawGpu) == 48);

/// Mirrors ParticleConstants in shaders/particles.slang (a StructuredBuffer element: 16-byte members only).
struct ParticleConstants {
    math::mat4 render_from_sim{1.0f};
    math::mat4 sim_from_render{1.0f};
    math::mat4 view_projection{1.0f};
    math::mat4 previous_view_projection{1.0f};
    math::mat4 inverse_view_projection{1.0f};
    math::mat4 sim_from_local{1.0f};
    math::mat4 previous_sim_from_local{1.0f};
    math::mat4 local_from_sim{1.0f};
    math::vec4 camera{0.0f};
    math::vec4 camera_velocity{0.0f};
    math::vec4 rebase{0.0f};
    math::vec4 gravity{0.0f};
    math::vec4 wind{0.0f};
    math::vec4 velocity{0.0f};
    math::vec4 extent{0.0f};
    math::vec4 emitter_velocity{0.0f};
    math::vec4 life{0.0f};
    math::vec4 collision{0.0f};
    math::vec4 sizes{0.0f};
    math::vec4 color_start{0.0f};
    math::vec4 color_mid{0.0f};
    math::vec4 color_end{0.0f};
    math::vec4 look{0.0f};
    math::vec4 look2{0.0f};
    math::vec4 viewport{0.0f};
    math::vec4 projection{0.0f};
    std::array<std::uint32_t, 4> counts{};
    std::array<std::uint32_t, 4> options{};
};
static_assert(sizeof(ParticleConstants) == 832);
static_assert(offsetof(ParticleConstants, counts) == 800);

/// Mirrors ParticleParams in shaders/particles.slang.
struct ParticleParams {
    rhi::DescriptorHandle constants;
    rhi::DescriptorHandle particles;
    rhi::DescriptorHandle lists;
    rhi::DescriptorHandle counters;
    rhi::DescriptorHandle args;
    rhi::DescriptorHandle draws;
    rhi::DescriptorHandle sort;
    rhi::DescriptorHandle draws_in;
    rhi::DescriptorHandle sort_in;
    rhi::DescriptorHandle depth;
    rhi::DescriptorHandle sky;
    rhi::DescriptorHandle lights;
    rhi::DescriptorHandle shadows;
    rhi::DescriptorHandle exposure_state;
    rhi::DescriptorHandle clouds;
    rhi::DescriptorHandle cloud_distance;
    std::uint32_t flags = 0;
    std::uint32_t light_count = 0;
    std::uint32_t list = 0;
    std::uint32_t pad = 0;
};
static_assert(rhi::parameters_match<ParticleParams>(
    veach_render_shaders::layout::particles,
    {VEACH_PARAM(ParticleParams, constants), VEACH_PARAM(ParticleParams, particles),
     VEACH_PARAM(ParticleParams, lists),     VEACH_PARAM(ParticleParams, counters),
     VEACH_PARAM(ParticleParams, args),      VEACH_PARAM(ParticleParams, draws),
     VEACH_PARAM(ParticleParams, sort),      VEACH_PARAM(ParticleParams, draws_in),
     VEACH_PARAM(ParticleParams, sort_in),   VEACH_PARAM(ParticleParams, depth),
     VEACH_PARAM(ParticleParams, sky),       VEACH_PARAM(ParticleParams, lights),
     VEACH_PARAM(ParticleParams, shadows),   VEACH_PARAM(ParticleParams, exposure_state),
     VEACH_PARAM(ParticleParams, clouds),    VEACH_PARAM(ParticleParams, cloud_distance),
     VEACH_PARAM(ParticleParams, flags),     VEACH_PARAM(ParticleParams, light_count),
     VEACH_PARAM(ParticleParams, list),      VEACH_PARAM(ParticleParams, pad)}));

math::vec4 key(const math::vec3& color, float alpha) {
    return {color, alpha};
}

}  // namespace

struct ParticleRenderer::Impl {
    rhi::Device* device = nullptr;
    rhi::PipelineHandle reset, begin, emit, update, finish, scatter;
    rhi::PipelineHandle draw_alpha, draw_additive;

    /// One emitter's GPU state, kept by key.
    struct Emitter {
        std::uint64_t generation = 0;
        std::uint32_t capacity = 0;
        rhi::BufferHandle particles, lists, counters, args, draws, sort;
        std::vector<rhi::BufferHandle> constants;  ///< upload memory, one per frame in flight
        bool written = false;                      ///< the buffers hold last frame's state (else reset them)
        std::uint32_t list = 0;                    ///< the alive list read next frame
        std::uint64_t seen = 0;                    ///< the device frame it was last drawn in
    };
    std::unordered_map<std::uint64_t, Emitter> emitters;
    std::unordered_map<std::uint64_t, ParticleCounts> counts;

    ~Impl() {
        if (device == nullptr) {
            return;
        }
        device->wait_idle();
        for (auto& [key, e] : emitters) {
            release(e);
        }
        for (const rhi::PipelineHandle p : {reset, begin, emit, update, finish, scatter, draw_alpha, draw_additive}) {
            if (p.is_valid()) {
                device->destroy(p);
            }
        }
    }
    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    void release(Emitter& e) const {
        for (const rhi::BufferHandle b : {e.particles, e.lists, e.counters, e.args, e.draws, e.sort}) {
            if (b.is_valid()) {
                device->destroy(b);
            }
        }
        for (const rhi::BufferHandle b : e.constants) {
            device->destroy(b);
        }
        e = {};
    }

    /// The emitter's buffers at its capacity (made, or remade when the capacity or generation changed).
    Result<Emitter*> ensure(const ParticleEmitterFrame& f) {
        const std::uint32_t capacity = std::max(f.emitter.capacity, 1u);
        Emitter& e = emitters[f.key];
        if (e.particles.is_valid() && e.capacity == capacity && e.generation == f.generation) {
            return &e;
        }
        if (e.particles.is_valid()) {
            release(e);
        }
        e.capacity = capacity;
        e.generation = f.generation;
        const std::uint64_t n = capacity;
        constexpr rhi::BufferUsage rw = rhi::BufferUsage::storage;
        const std::string base = std::format("particles {:x}", f.key);
        for (const auto& [out, size, stride, usage, name] :
             {std::tuple{&e.particles, n * sizeof(ParticleState), std::uint32_t{sizeof(ParticleState)},
                         rw | rhi::BufferUsage::copy_dst, "state"},
              std::tuple{&e.lists, n * 3 * 4, 4u, rw, "lists"},
              std::tuple{&e.counters, std::uint64_t{counter_count} * 4, 4u, rw | rhi::BufferUsage::copy_src,
                         "counters"},
              std::tuple{&e.args, std::uint64_t{16} * 4, 4u, rw | rhi::BufferUsage::indirect, "arguments"},
              std::tuple{&e.draws, n * sizeof(ParticleDrawGpu), std::uint32_t{sizeof(ParticleDrawGpu)}, rw, "draws"},
              std::tuple{&e.sort, (n * 2 + bucket_count + 64) * 4, 4u, rw, "sort"}}) {
            auto b = device->create_buffer(
                {.size = size, .usage = usage, .debug_name = std::format("{} {}", base, name), .stride = stride});
            if (!b) {
                release(e);
                return std::unexpected(b.error());
            }
            *out = *b;
        }
        for (std::uint32_t i = 0; i < device->frames_in_flight(); ++i) {
            auto b = device->create_buffer({.size = sizeof(ParticleConstants),
                                            .usage = rhi::BufferUsage::storage,
                                            .memory = rhi::MemoryType::upload,
                                            .debug_name = base + " constants",
                                            .stride = sizeof(ParticleConstants)});
            if (!b) {
                release(e);
                return std::unexpected(b.error());
            }
            e.constants.push_back(*b);
        }
        e.written = false;
        e.list = 0;
        return &e;
    }

    void record_emitter(RenderGraph& graph, const FrameContext& frame, const TransparentStage& stage,
                        const ParticleEmitterFrame& f);
};

ParticleRenderer::ParticleRenderer() : impl_(std::make_unique<Impl>()) {}
ParticleRenderer::~ParticleRenderer() = default;

std::optional<ParticleCounts> ParticleRenderer::counts(std::uint64_t key) const {
    const auto it = impl_->counts.find(key);
    return it == impl_->counts.end() ? std::nullopt : std::optional<ParticleCounts>(it->second);
}

Result<> ParticleRenderer::prepare(rhi::Device& device) {
    Impl& s = *impl_;
    s.device = &device;
    const rhi::ShaderLibrary& library = veach_render_shaders::particles();
    for (const auto& [entry, group, out] :
         {std::tuple{"particles_reset", std::array<std::uint32_t, 3>{64, 1, 1}, &s.reset},
          std::tuple{"particles_begin", std::array<std::uint32_t, 3>{64, 1, 1}, &s.begin},
          std::tuple{"particles_emit", std::array<std::uint32_t, 3>{64, 1, 1}, &s.emit},
          std::tuple{"particles_update", std::array<std::uint32_t, 3>{64, 1, 1}, &s.update},
          std::tuple{"particles_finish", std::array<std::uint32_t, 3>{64, 1, 1}, &s.finish},
          std::tuple{"particles_scatter", std::array<std::uint32_t, 3>{64, 1, 1}, &s.scatter}}) {
        auto pipeline = device.create_compute_pipeline({&library, entry, group, entry});
        if (!pipeline) {
            return std::unexpected(pipeline.error());
        }
        *out = *pipeline;
    }
    for (const auto& [blend, out, name] :
         {std::tuple{rhi::BlendMode::premultiplied, &s.draw_alpha, "particles (alpha)"},
          std::tuple{rhi::BlendMode::additive, &s.draw_additive, "particles (additive)"}}) {
        rhi::GraphicsPipelineDesc d;
        d.library = &library;
        d.vertex_entry = "particles_vs";
        d.fragment_entry = "particles_fs";
        d.color_formats = {rhi::Format::rgba16_float, rhi::Format::rg16_float};
        // The motion target blends by coverage: rg = motion x coverage + rg x (1 - coverage).
        d.blend = {blend, rhi::BlendMode::premultiplied};
        d.depth_format = rhi::Format::depth32_float;
        d.depth_test = true;
        d.depth_write = false;
        d.depth_compare = rhi::CompareOp::greater_equal;  // reverse-Z
        d.cull = rhi::CullMode::none;
        d.debug_name = name;
        auto pipeline = device.create_graphics_pipeline(d);
        if (!pipeline) {
            return std::unexpected(pipeline.error());
        }
        *out = *pipeline;
    }
    return {};
}

void ParticleRenderer::record(RenderGraph& /*graph*/, const FrameContext& frame) {
    const ParticleFrame* particles = frame.world.get<ParticleFrame>();
    const LightningFrame* lightning = frame.world.get<LightningFrame>();
    has_emitters_ =
        (particles != nullptr && !particles->emitters.empty()) || (lightning != nullptr && !lightning->bolts.empty());
    // Emitters that left: their buffers go (the RHI keeps them until the GPU is done with them).
    Impl& s = *impl_;
    if (s.device == nullptr) {
        return;
    }
    const std::uint64_t now = s.device->current_frame().index;
    for (auto it = s.emitters.begin(); it != s.emitters.end();) {
        const bool listed =
            (particles != nullptr &&
             std::ranges::any_of(particles->emitters, [&](const auto& e) { return e.key == it->first; })) ||
            (lightning != nullptr && it->first - 0x4c49474854000000ull < 2 * lightning->bolts.size());
        if (!listed && now > it->second.seen + 1) {
            s.release(it->second);
            s.counts.erase(it->first);
            it = s.emitters.erase(it);
        } else {
            ++it;
        }
    }
}

namespace {

/// Lightning's channels (render::LightningFrame) as CPU particles: each piece a streak from one end to the other,
/// additive and emissive, at least two pixels wide so a far channel never breaks up into dots.
ParticleEmitterFrame lightning_emitter(const LightningFrame::Bolt& bolt, std::size_t index, const RenderView& view,
                                       bool glow) {
    constexpr std::uint32_t most = 1024;
    ParticleEmitterFrame f;
    f.key = 0x4c49474854000000ull + 2 * index + (glow ? 1u : 0u);  // "LIGHT"
    f.generation = 1;
    f.emitter.simulation = ParticleSimulation::cpu;
    f.emitter.capacity = most;
    f.emitter.rate = 0.0f;
    f.look.blend = ParticleBlend::additive;
    f.look.facing = ParticleFacing::velocity;
    f.look.camera_motion = 0.0f;
    f.look.stretch = 1.0f;  // velocity is the piece itself: a streak exactly its length
    f.look.size_start = f.look.size_mid = f.look.size_end = 1.0f;
    f.look.color_start = f.look.color_mid = f.look.color_end = {0.8f, 0.85f, 1.0f};
    f.look.alpha_start = f.look.alpha_mid = f.look.alpha_end = 1.0f;
    // The core, white hot, and around it a glow six times as wide and a twentieth as bright (the channel lights the
    // rain and air around it).
    f.look.emissive = (glow ? 1.5e5f : 3.0e6f) * bolt.brightness;
    f.look.lit = 0.0f;
    f.look.shadows = false;
    f.look.softness = 0.0f;
    f.look.hardness = 0.5f;
    f.look.sort = false;
    f.cpu = true;
    const float pixel = view.height > 0 ? 2.0f / (view.projection[1][1] * static_cast<float>(view.height)) : 1e-3f;
    auto particles = std::make_shared<std::vector<ParticleState>>();
    particles->reserve(std::min<std::size_t>(bolt.segments.size(), most));
    for (const LightningSegment& s : bolt.segments) {
        if (particles->size() >= most) {
            break;
        }
        const math::vec3 mid = 0.5f * (s.a + s.b);
        ParticleState p;
        p.position = mid;
        p.velocity = s.b - s.a;
        p.age = 0.5f;
        p.lifetime = 1.0f;
        p.size = std::max(0.6f * s.width, 2.5f * pixel * math::length(mid - view.position)) * (glow ? 6.0f : 1.0f);
        particles->push_back(p);
    }
    f.cpu_particles = std::move(particles);
    return f;
}

}  // namespace

void ParticleRenderer::record_transparent(RenderGraph& graph, const FrameContext& frame,
                                          const TransparentStage& stage) {
    VEACH_ZONE("ParticleRenderer::record_transparent");
    if (stage.view == nullptr || impl_->device == nullptr) {
        return;
    }
    if (const ParticleFrame* particles = frame.world.get<ParticleFrame>()) {
        for (const ParticleEmitterFrame& f : particles->emitters) {
            impl_->record_emitter(graph, frame, stage, f);
        }
    }
    if (const LightningFrame* lightning = frame.world.get<LightningFrame>()) {
        for (std::size_t i = 0; i < lightning->bolts.size(); ++i) {
            impl_->record_emitter(graph, frame, stage, lightning_emitter(lightning->bolts[i], i, *stage.view, true));
            impl_->record_emitter(graph, frame, stage, lightning_emitter(lightning->bolts[i], i, *stage.view, false));
        }
    }
}

void ParticleRenderer::Impl::record_emitter(RenderGraph& graph, const FrameContext& frame,
                                            const TransparentStage& stage, const ParticleEmitterFrame& f) {
    auto made = ensure(f);
    if (!made) {
        log::error("render", made.error());
        emitters.erase(f.key);
        return;
    }
    Emitter& e = **made;
    const rhi::FrameInfo info = device->current_frame();
    if (e.seen == info.index && e.written) {
        return;  // drawn once a frame
    }
    e.seen = info.index;
    const RenderView& view = *stage.view;
    const bool cpu = f.cpu;
    const std::uint32_t cpu_count =
        cpu && f.cpu_particles ? static_cast<std::uint32_t>(std::min<std::size_t>(f.cpu_particles->size(), e.capacity))
                               : 0u;
    const bool additive = f.look.blend == ParticleBlend::additive;
    const bool sort = f.look.sort && !additive;
    const bool wrap = f.emitter.wrap && f.emitter.shape == ParticleShape::box;

    // ---- the constants.
    ParticleConstants c;
    c.render_from_sim = f.render_from_sim;
    c.sim_from_render = math::inverse(f.render_from_sim);
    c.view_projection = stage.view_projection;
    c.previous_view_projection = stage.previous_view_projection;
    c.inverse_view_projection = math::inverse(stage.view_projection);
    c.sim_from_local = f.sim_from_local;
    c.previous_sim_from_local = f.previous_sim_from_local;
    c.local_from_sim = math::inverse(f.sim_from_local);
    c.camera = math::vec4(view.position, view.exposure);
    c.camera_velocity = math::vec4(f.camera_velocity, f.dt);
    c.rebase = math::vec4(f.rebase, f.time);
    c.gravity = math::vec4(f.gravity, std::max(f.forces.drag, 0.0f));
    c.wind = math::vec4(f.wind, std::max(f.forces.turbulence, 0.0f));
    c.velocity = math::vec4(f.emitter.velocity, std::max(f.emitter.spread, 0.0f));
    c.extent = math::vec4(f.emitter.extent, static_cast<float>(f.emitter.shape));
    c.emitter_velocity = math::vec4(f.emitter_velocity * f.emitter.inherit_velocity, f.emitter.speed_jitter);
    c.life = {f.emitter.lifetime, f.emitter.lifetime_jitter, std::max(f.forces.turbulence_scale, 1e-3f),
              view.near_plane};
    if (f.collision) {
        c.collision = {static_cast<float>(f.collision->mode), f.collision->restitution, f.collision->friction,
                       std::max(f.collision->thickness, 0.0f)};
    }
    const ParticleLook& look = f.look;
    c.sizes = {look.size_start, look.size_mid, look.size_end, look.size_jitter};
    c.color_start = key(look.color_start, look.alpha_start);
    c.color_mid = key(look.color_mid, look.alpha_mid);
    c.color_end = key(look.color_end, look.alpha_end);
    c.look = {std::clamp(look.mid, 0.0f, 1.0f), std::max(look.emissive, 0.0f), std::max(look.lit, 0.0f),
              std::max(look.softness, 0.0f)};
    c.look2 = {std::max(look.stretch, 0.0f), std::clamp(look.hardness, 0.0f, 1.0f),
               look.facing == ParticleFacing::velocity ? 1.0f : 0.0f, additive ? 1.0f : 0.0f};
    c.viewport = {stage.jitter_uv.x, stage.jitter_uv.y, 1.0f / static_cast<float>(stage.width),
                  1.0f / static_cast<float>(stage.height)};
    c.projection = {view.projection[1][1], std::clamp(f.look.camera_motion, 0.0f, 1.0f), 0.0f, 0.0f};
    c.counts = {cpu ? 0u : f.spawn, static_cast<std::uint32_t>(f.spawned), f.emitter.seed, e.capacity};
    c.options = {cpu ? cpu_count + 1 : 0u, look.shadows ? 1u : 0u, sort ? 1u : 0u, wrap ? 1u : 0u};
    const rhi::BufferHandle constants_buffer = e.constants.at(info.slot % e.constants.size());
    if (void* mapped = device->map(constants_buffer); mapped != nullptr) {
        std::memcpy(mapped, &c, sizeof(c));
    }

    // ---- the resources.
    const rhi::ResourceState before = e.written ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined;
    const auto import = [&](rhi::BufferHandle b, const char* name) {
        return graph.import(b, std::format("particles {:x} {}", f.key, name), before, rhi::ResourceState::shader_read);
    };
    const GraphResource constants =
        graph.import(constants_buffer, std::format("particles {:x} constants", f.key), rhi::ResourceState::shader_read);
    const GraphResource state = import(e.particles, "state");
    const GraphResource lists = import(e.lists, "lists");
    const GraphResource counters = import(e.counters, "counters");
    const GraphResource args = import(e.args, "arguments");
    const GraphResource draws = import(e.draws, "draws");
    const GraphResource sorted = import(e.sort, "sort");
    const std::optional<GraphResource> depth = stage.opaque_depth;
    const bool reset_now = !e.written;
    e.written = true;
    const std::uint32_t list = e.list;
    e.list = 1 - e.list;

    const std::optional<CloudLayer> clouds = stage.clouds;
    std::uint32_t flags = (depth ? flag_depth : 0u) | (clouds ? flag_clouds : 0u);
    if (stage.exposure_state) {
        flags |= flag_auto_exposure;
    }
    const auto bind = [=, sky = stage.sky, lights = stage.lights, shadows = stage.shadows,
                       exposure = stage.exposure_state,
                       light_count = stage.light_count](PassContext& ctx, bool graphics) {
        ParticleParams p;
        p.constants = ctx.device.descriptor(ctx.buffer(constants));
        if (graphics) {
            p.draws_in = ctx.device.descriptor(ctx.buffer(draws));
            p.sort_in = ctx.device.descriptor(ctx.buffer(sorted));
        } else {
            p.particles = ctx.device.descriptor(ctx.buffer(state), rhi::View::storage);
            p.lists = ctx.device.descriptor(ctx.buffer(lists), rhi::View::storage);
            p.counters = ctx.device.descriptor(ctx.buffer(counters), rhi::View::storage);
            p.args = ctx.device.descriptor(ctx.buffer(args), rhi::View::storage);
            p.draws = ctx.device.descriptor(ctx.buffer(draws), rhi::View::storage);
            p.sort = ctx.device.descriptor(ctx.buffer(sorted), rhi::View::storage);
        }
        p.depth = depth ? ctx.device.descriptor(ctx.texture(*depth))
                        : ctx.device.null_descriptor(rhi::DescriptorKind::texture);
        p.sky = ctx.device.descriptor(sky);
        p.lights = ctx.device.descriptor(lights);
        p.shadows = ctx.device.descriptor(shadows);
        p.exposure_state = exposure ? ctx.device.descriptor(ctx.buffer(*exposure))
                                    : ctx.device.null_descriptor(rhi::DescriptorKind::buffer);
        p.clouds = clouds && graphics ? ctx.device.descriptor(ctx.texture(clouds->color))
                                      : ctx.device.null_descriptor(rhi::DescriptorKind::texture);
        p.cloud_distance = clouds && graphics ? ctx.device.descriptor(ctx.texture(clouds->distance))
                                              : ctx.device.null_descriptor(rhi::DescriptorKind::texture);
        p.flags = flags;
        p.light_count = light_count;
        p.list = list;
        ctx.cmd.set_parameters(p);
    };
    const std::string name = std::format("particles {:x}", f.key);

    if (reset_now) {
        graph.add_compute_pass(
            name + ": reset",
            [&](PassBuilder& b) {
                b.read(constants);
                b.write(lists);
                b.write(counters);
            },
            [=, pipeline = reset, n = e.capacity](PassContext& ctx) {
                ctx.cmd.set_pipeline(pipeline);
                bind(ctx, false);
                ctx.cmd.dispatch((n + 63) / 64, 1);
            });
    }
    if (cpu_count > 0) {
        const std::uint64_t bytes = std::uint64_t{cpu_count} * sizeof(ParticleState);
        auto staging = frame.uploads->allocate(bytes, 16);
        if (!staging) {
            log::error("render", staging.error());
        } else {
            std::memcpy(staging->data, f.cpu_particles->data(), bytes);
            const GraphResource source = graph.import(staging->buffer, name + " upload", rhi::ResourceState::copy_src);
            graph.add_transfer_pass(
                name + ": upload",
                [&](PassBuilder& b) {
                    b.read(source, rhi::ResourceState::copy_src);
                    b.write(state, rhi::ResourceState::copy_dst);
                },
                [source, state, offset = staging->offset, bytes](PassContext& ctx) {
                    const std::array<rhi::BufferCopy, 1> region{{{offset, 0, bytes}}};
                    ctx.cmd.copy_buffer_regions(ctx.buffer(source), ctx.buffer(state), region);
                });
        }
    }
    graph.add_compute_pass(
        name + ": begin",
        [&](PassBuilder& b) {
            b.read(constants);
            b.write(counters);
            b.write(args);
            b.write(sorted);
        },
        [=, pipeline = begin](PassContext& ctx) {
            ctx.cmd.set_pipeline(pipeline);
            bind(ctx, false);
            ctx.cmd.dispatch(1, 1);
        });
    if (!cpu) {
        graph.add_compute_pass(
            name + ": emit",
            [&](PassBuilder& b) {
                b.read(constants);
                b.read(args, rhi::ResourceState::indirect_argument);
                b.write(counters);
                b.write(lists);
                b.write(state);
                if (depth) {
                    b.read(*depth);  // a surface emitter spawns on it
                }
            },
            [=, pipeline = emit](PassContext& ctx) {
                ctx.cmd.set_pipeline(pipeline);
                bind(ctx, false);
                ctx.cmd.dispatch_indirect(ctx.buffer(args), args_emit_offset);
            });
    }
    const std::function<void(PassBuilder&)> read_lighting = stage.read_lighting;
    graph.add_compute_pass(
        name + ": update",
        [&](PassBuilder& b) {
            b.read(constants);
            b.read(args, rhi::ResourceState::indirect_argument);
            b.write(counters);
            b.write(lists);
            b.write(state);
            b.write(draws);
            b.write(sorted);
            if (depth) {
                b.read(*depth);
            }
            if (read_lighting) {
                read_lighting(b);
            }
        },
        [=, pipeline = update](PassContext& ctx) {
            ctx.cmd.set_pipeline(pipeline);
            bind(ctx, false);
            ctx.cmd.dispatch_indirect(ctx.buffer(args), args_update_offset);
        });
    graph.add_compute_pass(
        name + ": finish",
        [&](PassBuilder& b) {
            b.read(constants);
            b.write(counters);
            b.write(args);
            b.write(sorted);
        },
        [=, pipeline = finish](PassContext& ctx) {
            ctx.cmd.set_pipeline(pipeline);
            bind(ctx, false);
            ctx.cmd.dispatch(1, 1);
        });
    if (sort) {
        graph.add_compute_pass(
            name + ": sort",
            [&](PassBuilder& b) {
                b.read(constants);
                b.read(args, rhi::ResourceState::indirect_argument);
                b.read(counters);
                b.write(sorted);
            },
            [=, pipeline = scatter](PassContext& ctx) {
                ctx.cmd.set_pipeline(pipeline);
                bind(ctx, false);
                ctx.cmd.dispatch_indirect(ctx.buffer(args), args_scatter_offset);
            });
    }
    graph.add_graphics_pass(
        name + ": draw",
        [&](PassBuilder& b) {
            b.color_target(stage.radiance, rhi::LoadOp::load);
            b.color_target(stage.motion, rhi::LoadOp::load);
            b.depth_target(stage.depth, rhi::LoadOp::load);
            b.read(constants);
            b.read(draws);
            b.read(sorted);
            b.read(args, rhi::ResourceState::indirect_argument);
            if (depth) {
                b.read(*depth);
            }
            if (clouds) {
                b.read(clouds->color);
                b.read(clouds->distance);
            }
        },
        [=, pipeline = additive ? draw_additive : draw_alpha](PassContext& ctx) {
            ctx.cmd.set_pipeline(pipeline);
            bind(ctx, true);
            ctx.cmd.draw_indirect(ctx.buffer(args), args_draw_offset);
        });

    // ---- the counts, for ParticleStats (late by the readback's latency).
    frame.readbacks->read(
        graph, counters, std::uint64_t{counter_count} * 4,
        [this, k = f.key](Result<ReadbackData> data) {
            if (!data || data->bytes.size() < counter_count * 4) {
                return;
            }
            std::array<std::uint32_t, counter_count> raw{};
            std::memcpy(raw.data(), data->bytes.data(), sizeof(raw));
            counts[k] = {.alive = raw[6], .frame = data->frame};
        },
        name + " counts");
}

}  // namespace veach::render
