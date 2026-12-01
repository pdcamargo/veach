// Lakes and rivers on the GPU (veach/render/inland_water.hpp, shaders/inland_water.slang, ADR 0148).

#include <veach/render/inland_water.hpp>

#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>

#include "veach_render_shaders.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace veach::render {

namespace {

constexpr std::uint32_t auto_exposure_flag = 1u;
constexpr std::uint32_t opaque_copy_flag = 2u;
constexpr std::uint32_t max_patches = 16;
constexpr std::size_t max_meshes = 8;  ///< kept on the GPU; the least recently drawn goes first

/// Mirrors InlandConstants in shaders/inland_water.slang.
struct InlandConstants {
    math::mat4 view_projection{1.0f};
    math::mat4 previous_view_projection{1.0f};
    math::mat4 inverse_view_projection{1.0f};
    math::vec4 camera_position{0.0f};
    math::vec4 viewport{0.0f};
    math::vec4 time{0.0f};
    math::vec4 look{0.0f};
    math::vec4 tint{0.0f};
    math::vec4 lake_absorption{0.0f};
    math::vec4 lake_backscatter{0.0f};
    math::vec4 river_absorption{0.0f};
    math::vec4 river_backscatter{0.0f};
};
static_assert(sizeof(InlandConstants) == 336);

/// Mirrors InlandPatch.
struct InlandPatch {
    math::vec4 origin{0.0f};
    std::array<math::vec4, 3> axes{};
    math::vec4 east{0.0f};
    math::vec4 north{0.0f};
    math::vec4 wind{0.0f};
};
static_assert(sizeof(InlandPatch) == 112);

/// Mirrors InlandParams.
struct InlandParams {
    rhi::DescriptorHandle constants;
    rhi::DescriptorHandle patches;
    rhi::DescriptorHandle vertices;
    rhi::DescriptorHandle indices;
    rhi::DescriptorHandle opaque_radiance;
    rhi::DescriptorHandle opaque_depth;
    rhi::DescriptorHandle sky;
    rhi::DescriptorHandle lights;
    rhi::DescriptorHandle shadows;
    rhi::DescriptorHandle exposure_state;
    std::uint32_t patch = 0;
    std::uint32_t flags = 0;
    std::uint32_t light_count = 0;
    std::uint32_t surface_id = 0;
};
static_assert(rhi::parameters_match<InlandParams>(
    veach_render_shaders::layout::inland_water,
    {VEACH_PARAM(InlandParams, constants), VEACH_PARAM(InlandParams, patches), VEACH_PARAM(InlandParams, vertices),
     VEACH_PARAM(InlandParams, indices), VEACH_PARAM(InlandParams, opaque_radiance),
     VEACH_PARAM(InlandParams, opaque_depth), VEACH_PARAM(InlandParams, sky), VEACH_PARAM(InlandParams, lights),
     VEACH_PARAM(InlandParams, shadows), VEACH_PARAM(InlandParams, exposure_state), VEACH_PARAM(InlandParams, patch),
     VEACH_PARAM(InlandParams, flags), VEACH_PARAM(InlandParams, light_count), VEACH_PARAM(InlandParams, surface_id)}));

/// A body axis (east or north at the patch) from the mesh's first vertices: the tangent plane at the patch's middle
/// vertex, its east along the body's +Y spin axis cross up.
void tangent_axes(const InlandWaterMesh& mesh, math::vec3& east, math::vec3& north) {
    math::vec3 up{0.0f, 1.0f, 0.0f};
    if (mesh.vertices.size() >= 3) {
        up = math::normalize(math::vec3(mesh.vertices[(mesh.vertices.size() / 3 / 2) * 3 + 1]));
    }
    math::vec3 e = math::cross(math::vec3(0.0f, 1.0f, 0.0f), up);
    if (math::length(e) < 1e-4f) {
        e = math::vec3(1.0f, 0.0f, 0.0f);
    }
    east = math::normalize(e);
    north = math::cross(up, east);
}

}  // namespace

struct InlandWaterSurface::Impl {
    rhi::Device* device = nullptr;
    rhi::PipelineHandle pipeline;
    std::vector<rhi::BufferHandle> constants;  ///< upload memory, one per frame in flight
    std::vector<rhi::BufferHandle> patches;
    struct Mesh {
        rhi::BufferHandle vertices;
        rhi::BufferHandle indices;
        std::uint32_t index_count = 0;
        std::uint64_t last_frame = 0;
        math::vec3 east{1.0f, 0.0f, 0.0f};
        math::vec3 north{0.0f, 0.0f, 1.0f};
    };
    std::map<std::uint64_t, Mesh> meshes;
    std::uint64_t drawn_frame = UINT64_MAX;

    ~Impl() {
        if (device == nullptr) {
            return;
        }
        device->wait_idle();
        for (const auto& [key, m] : meshes) {
            device->destroy(m.vertices);
            device->destroy(m.indices);
        }
        for (auto* list : {&constants, &patches}) {
            for (const rhi::BufferHandle b : *list) {
                device->destroy(b);
            }
        }
        if (pipeline.is_valid()) {
            device->destroy(pipeline);
        }
    }

    /// The patch's mesh on the GPU, uploaded the first time its key is seen.
    Mesh* mesh(const InlandWaterFrame::Patch& p, std::uint64_t frame) {
        auto it = meshes.find(p.key);
        if (it == meshes.end()) {
            if (p.mesh == nullptr || p.mesh->indices.empty() || p.mesh->vertices.empty()) {
                return nullptr;
            }
            if (meshes.size() >= max_meshes) {
                auto oldest = std::min_element(meshes.begin(), meshes.end(), [](const auto& a, const auto& b) {
                    return a.second.last_frame < b.second.last_frame;
                });
                device->wait_idle();
                device->destroy(oldest->second.vertices);
                device->destroy(oldest->second.indices);
                meshes.erase(oldest);
            }
            Mesh m;
            auto v = device->create_buffer({.size = p.mesh->vertices.size() * sizeof(math::vec4),
                                            .usage = rhi::BufferUsage::storage,
                                            .debug_name = "inland water vertices",
                                            .stride = 16},
                                           std::as_bytes(std::span(p.mesh->vertices)));
            auto i = device->create_buffer({.size = p.mesh->indices.size() * 4,
                                            .usage = rhi::BufferUsage::storage,
                                            .debug_name = "inland water indices",
                                            .stride = 4},
                                           std::as_bytes(std::span(p.mesh->indices)));
            if (!v || !i) {
                log::error("render", "inland water: could not upload a mesh");
                if (v) {
                    device->destroy(*v);
                }
                if (i) {
                    device->destroy(*i);
                }
                return nullptr;
            }
            m.vertices = *v;
            m.indices = *i;
            m.index_count = static_cast<std::uint32_t>(p.mesh->indices.size());
            tangent_axes(*p.mesh, m.east, m.north);
            it = meshes.emplace(p.key, m).first;
        }
        it->second.last_frame = frame;
        return &it->second;
    }
};

InlandWaterSurface::InlandWaterSurface() : impl_(std::make_unique<Impl>()) {}
InlandWaterSurface::~InlandWaterSurface() = default;

Result<> InlandWaterSurface::prepare(rhi::Device& device) {
    Impl& s = *impl_;
    s.device = &device;
    rhi::GraphicsPipelineDesc surface;
    surface.library = &veach_render_shaders::inland_water();
    surface.vertex_entry = "inland_vs";
    surface.fragment_entry = "inland_fs";
    surface.color_formats = {rhi::Format::rgba16_float, rhi::Format::rg16_float, rhi::Format::rg32_uint};
    surface.depth_format = rhi::Format::depth32_float;
    surface.depth_test = true;
    surface.depth_write = true;
    surface.depth_compare = rhi::CompareOp::greater;  // reverse-Z
    surface.cull = rhi::CullMode::none;
    surface.debug_name = "inland water";
    auto pipeline = device.create_graphics_pipeline(surface);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    s.pipeline = *pipeline;
    for (std::uint32_t i = 0; i < device.frames_in_flight(); ++i) {
        auto c = device.create_buffer({.size = sizeof(InlandConstants),
                                       .usage = rhi::BufferUsage::storage,
                                       .memory = rhi::MemoryType::upload,
                                       .debug_name = "inland water constants",
                                       .stride = sizeof(InlandConstants)});
        auto p = device.create_buffer({.size = sizeof(InlandPatch) * max_patches,
                                       .usage = rhi::BufferUsage::storage,
                                       .memory = rhi::MemoryType::upload,
                                       .debug_name = "inland water patches",
                                       .stride = sizeof(InlandPatch)});
        if (!c || !p) {
            return std::unexpected(!c ? c.error() : p.error());
        }
        s.constants.push_back(*c);
        s.patches.push_back(*p);
    }
    return {};
}

void InlandWaterSurface::record(RenderGraph& /*graph*/, const FrameContext& /*frame*/) {}

void InlandWaterSurface::record_transparent(RenderGraph& graph, const FrameContext& frame,
                                            const TransparentStage& stage) {
    VEACH_ZONE("InlandWaterSurface::record_transparent");
    const InlandWaterFrame* water = frame.world.get<InlandWaterFrame>();
    Impl& s = *impl_;
    const rhi::FrameInfo info = s.device->current_frame();
    if (water == nullptr || water->patches.empty() || !water->look.enabled || stage.view == nullptr ||
        s.drawn_frame == info.index) {
        return;
    }
    s.drawn_frame = info.index;
    const std::size_t slot = info.slot % s.constants.size();

    // The constants: the view, the time, the look and the optics of fresh water (per meter: a lake's clear water
    // with a little plankton, green-blue; a river's silt, green-brown).
    InlandConstants k;
    k.view_projection = stage.view_projection;
    k.previous_view_projection = stage.previous_view_projection;
    k.inverse_view_projection = math::inverse(stage.view_projection);
    k.camera_position = math::vec4(stage.view->position, stage.view->exposure);
    k.viewport = {stage.jitter_uv.x, stage.jitter_uv.y, 1.0f / static_cast<float>(stage.width),
                  1.0f / static_cast<float>(stage.height)};
    k.time = {static_cast<float>(std::fmod(water->seconds, 1000.0)), math::length(water->wind), 0.0f, 0.0f};
    k.look = {water->look.foam, water->look.ripples, water->look.clarity, 0.0f};
    k.tint = math::vec4(water->look.tint, 0.0f);
    k.lake_absorption = {0.42f, 0.085f, 0.075f, 1.0f};
    k.lake_backscatter = {0.006f, 0.012f, 0.010f, 0.0f};
    k.river_absorption = {0.65f, 0.32f, 0.36f, 0.0f};
    k.river_backscatter = {0.045f, 0.042f, 0.026f, 0.0f};
    if (void* mapped = s.device->map(s.constants[slot]); mapped != nullptr) {
        std::memcpy(mapped, &k, sizeof(k));
    }

    struct Draw {
        Impl::Mesh* mesh = nullptr;
        std::uint32_t patch = 0;
    };
    std::vector<Draw> draws;
    std::array<InlandPatch, max_patches> gpu{};
    for (const InlandWaterFrame::Patch& p : water->patches) {
        if (draws.size() >= max_patches) {
            break;
        }
        Impl::Mesh* m = s.mesh(p, info.index);
        if (m == nullptr) {
            continue;
        }
        InlandPatch& g = gpu.at(draws.size());
        g.origin = math::vec4(p.origin, 0.0f);
        for (int c = 0; c < 3; ++c) {
            g.axes.at(static_cast<std::size_t>(c)) = math::vec4(p.render_from_body[c], 0.0f);
        }
        g.east = math::vec4(m->east, 0.0f);
        g.north = math::vec4(m->north, 0.0f);
        g.wind = {math::dot(water->wind, m->east), math::dot(water->wind, m->north), 0.0f, 0.0f};
        draws.push_back({m, static_cast<std::uint32_t>(draws.size())});
    }
    if (draws.empty()) {
        return;
    }
    if (void* mapped = s.device->map(s.patches[slot]); mapped != nullptr) {
        std::memcpy(mapped, gpu.data(), sizeof(InlandPatch) * draws.size());
    }
    const GraphResource constants_r =
        graph.import(s.constants[slot], "inland water constants", rhi::ResourceState::shader_read);
    const GraphResource patches_r =
        graph.import(s.patches[slot], "inland water patches", rhi::ResourceState::shader_read);
    std::vector<std::pair<GraphResource, GraphResource>> buffers;
    for (const Draw& d : draws) {
        buffers.emplace_back(graph.import(d.mesh->vertices, "inland water vertices", rhi::ResourceState::shader_read),
                             graph.import(d.mesh->indices, "inland water indices", rhi::ResourceState::shader_read));
    }
    const std::optional<GraphResource> opaque = stage.opaque_radiance;
    const std::optional<GraphResource> opaque_depth = stage.opaque_depth;
    const std::function<void(PassBuilder&)> read_lighting = stage.read_lighting;
    std::vector<std::uint32_t> counts;
    for (const Draw& d : draws) {
        counts.push_back(d.mesh->index_count);
    }
    graph.add_graphics_pass(
        "inland water",
        [&](PassBuilder& b) {
            b.color_target(stage.radiance, rhi::LoadOp::load);
            b.color_target(stage.motion, rhi::LoadOp::load);
            b.color_target_uint(stage.visibility, rhi::LoadOp::load);
            b.depth_target(stage.depth, rhi::LoadOp::load);
            b.read(constants_r);
            b.read(patches_r);
            for (const auto& [v, i] : buffers) {
                b.read(v);
                b.read(i);
            }
            if (opaque && opaque_depth) {
                b.read(*opaque);
                b.read(*opaque_depth);
            }
            if (read_lighting) {
                read_lighting(b);
            }
        },
        [=, pipeline = s.pipeline, sky = stage.sky, lights = stage.lights, shadows = stage.shadows,
         light_count = stage.light_count, exposure = stage.exposure_state,
         id = forward_surface_id(water->surface)](PassContext& ctx) {
            InlandParams p;
            p.constants = ctx.device.descriptor(ctx.buffer(constants_r));
            p.patches = ctx.device.descriptor(ctx.buffer(patches_r));
            if (opaque && opaque_depth) {
                p.opaque_radiance = ctx.device.descriptor(ctx.texture(*opaque));
                p.opaque_depth = ctx.device.descriptor(ctx.texture(*opaque_depth));
                p.flags |= opaque_copy_flag;
            }
            p.sky = ctx.device.descriptor(sky);
            p.lights = ctx.device.descriptor(lights);
            p.shadows = ctx.device.descriptor(shadows);
            if (exposure) {
                p.exposure_state = ctx.device.descriptor(ctx.buffer(*exposure));
                p.flags |= auto_exposure_flag;
            }
            p.light_count = light_count;
            p.surface_id = id;
            ctx.cmd.set_pipeline(pipeline);
            for (std::size_t d = 0; d < buffers.size(); ++d) {
                p.vertices = ctx.device.descriptor(ctx.buffer(buffers[d].first));
                p.indices = ctx.device.descriptor(ctx.buffer(buffers[d].second));
                p.patch = static_cast<std::uint32_t>(d);
                ctx.cmd.set_parameters(p);
                ctx.cmd.draw(counts[d]);
            }
        });
}

}  // namespace veach::render
