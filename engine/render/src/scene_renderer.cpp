#include <veach/render/scene_renderer.hpp>

#include <veach/asset/asset_server.hpp>
#include <veach/asset/scene.hpp>
#include <veach/core/env.hpp>
#include <veach/core/hash.hpp>
#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/core/suggest.hpp>

#include "atmosphere.hpp"
#include "clouds_renderer.hpp"
#include "gpu_cull.hpp"
#include "gpu_scene.hpp"
#include "grass.hpp"
#include "instance_batches.hpp"
#include "realtime_renderer.hpp"
#include "scene_records.hpp"
#include "veach_render_shaders.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace veach::render {

namespace {

// The ground map (InstanceBatch::snap): 512 x 512 texels over 256 m around the camera, depth along the camera's up
// from 2 km above it over 4 km.
constexpr std::uint32_t ground_map_size = ground_map_texels;
constexpr float ground_half_m = ground_map_half_m;
constexpr float ground_above_m = 2000.0f;
constexpr float ground_range_m = 4000.0f;
/// The ground's albedo for grass (ADR 0140): over the ground map's area at half its resolution.
constexpr std::uint32_t ground_albedo_size = ground_map_texels / 2;
/// Impostor bakes recorded per frame at most (ADR 0149): each draws its model once per frame of the atlas.
constexpr std::size_t max_impostor_bakes_per_frame = 2;

}  // namespace

namespace {

/// Mirrors `Params` in shaders/path_tracer.slang. Metal rounds it to 16 bytes (a float4x4 inside).
struct alignas(16) PathTraceParams {
    math::mat4 inverse_view_projection;
    math::vec4 camera_position_exposure;
    math::vec4 sky_bounces;
    rhi::DescriptorHandle accumulation;
    rhi::DescriptorHandle scene;
    rhi::DescriptorHandle instances;
    rhi::DescriptorHandle materials;
    rhi::DescriptorHandle lights;
    rhi::DescriptorHandle emissive;
    std::array<std::uint32_t, 2> size;
    std::uint32_t sample_index;
    std::uint32_t samples_per_frame;
    std::uint32_t light_count;
    std::uint32_t emissive_count;
    float emissive_total_weight;
    std::uint32_t scene_flags = 0;
    rhi::DescriptorHandle diagnostics;
    rhi::DescriptorHandle sky;  ///< SkyFrame (ADR 0038)
};
static_assert(rhi::parameters_match<PathTraceParams>(
    veach_render_shaders::layout::path_tracer,
    {VEACH_PARAM(PathTraceParams, inverse_view_projection), VEACH_PARAM(PathTraceParams, camera_position_exposure),
     VEACH_PARAM(PathTraceParams, sky_bounces), VEACH_PARAM(PathTraceParams, accumulation),
     VEACH_PARAM(PathTraceParams, scene), VEACH_PARAM(PathTraceParams, instances),
     VEACH_PARAM(PathTraceParams, materials), VEACH_PARAM(PathTraceParams, lights),
     VEACH_PARAM(PathTraceParams, emissive), VEACH_PARAM(PathTraceParams, size),
     VEACH_PARAM(PathTraceParams, sample_index), VEACH_PARAM(PathTraceParams, samples_per_frame),
     VEACH_PARAM(PathTraceParams, light_count), VEACH_PARAM(PathTraceParams, emissive_count),
     VEACH_PARAM(PathTraceParams, emissive_total_weight), VEACH_PARAM(PathTraceParams, scene_flags),
     VEACH_PARAM(PathTraceParams, diagnostics), VEACH_PARAM(PathTraceParams, sky)}));

float luminance(math::vec3 c) {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;  // GLM_FORCE_XYZW_ONLY
}

rhi::Format to_rhi(TextureFormat format) {
    switch (format) {
        case TextureFormat::rgba8_unorm: return rhi::Format::rgba8_unorm;
        case TextureFormat::rgba8_srgb: return rhi::Format::rgba8_srgb;
        case TextureFormat::bc7_unorm: return rhi::Format::bc7_unorm;
        case TextureFormat::bc7_srgb: return rhi::Format::bc7_srgb;
        case TextureFormat::rgba32_float: return rhi::Format::rgba32_float;
    }
    return rhi::Format::rgba8_unorm;
}

struct Fnv64 {
    std::uint64_t h = 14695981039346656037ULL;
    void add(const void* data, std::size_t size) {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            h = (h ^ bytes[i]) * 1099511628211ULL;
        }
    }
    template <class T>
    void add_all(const std::vector<T>& values) {
        add(values.data(), values.size() * sizeof(T));
    }
};

template <class T>
std::span<const std::byte> bytes_of(const std::vector<T>& values) {
    return std::as_bytes(std::span(values));
}

}  // namespace

struct SceneRenderer::Impl {
    struct GpuMesh {
        const MeshAsset* source = nullptr;  ///< the asset data it was made from; changes on hot reload
        /// A runtime mesh's data (MeshStore), kept alive while its buffers exist; null for cooked meshes.
        std::shared_ptr<const RuntimeMesh> runtime;
        rhi::BufferHandle vertices;
        rhi::BufferHandle indices;
        rhi::BufferHandle slots;
        rhi::BufferHandle meshlets;  ///< ADR 0011: Meshlet records, 8 uints each
        rhi::BufferHandle meshlet_vertices;
        rhi::BufferHandle meshlet_triangles;
        rhi::BufferHandle meshlet_bounds;  ///< MeshletBounds, 3 float4s each
        rhi::BufferHandle deform;          ///< RuntimeMesh::deform (wind), when it has some
        float sway_height = 0.0f;          ///< RuntimeMesh::sway_height, or the bounds' top
        std::uint32_t meshlet_count = 0;
        math::vec4 sphere{0.0f};  ///< object space, around the bounding box
        /// Per material slot, its meshlets by size bucket (draw_list_of): the draw lists' capacities.
        std::vector<std::array<std::uint32_t, draw_bucket_count>> slot_buckets;
        /// Its buffers' descriptors and bounds, ready to copy into each instance's record.
        InstanceRecord base;
        rhi::AccelHandle blas;
        bool built = false;
    };
    struct GpuTexture {
        const TextureAsset* source = nullptr;
        rhi::TextureHandle texture;
    };

    SceneShaders shaders;
    std::vector<MaterialKind> kinds;
    AssetServer& assets;
    rhi::Device* device = nullptr;
    rhi::PipelineHandle pipeline;
    rhi::PipelineHandle display_pipeline;
    RealtimeRenderer realtime;            ///< ADR 0093
    BatchExpander batches;                ///< instance batches' GPU side (VCH-159)
    rhi::PipelineHandle ground_pipeline;  ///< the ground map: ground draws from above, depth only (VCH-184)
    /// The ground map with the ground's albedo too, when grass is drawn (ADR 0140).
    rhi::PipelineHandle ground_albedo_pipeline;
    /// Impostor bakes (ADR 0149): a model into its atlas, every frame in one draw.
    rhi::PipelineHandle impostor_pipeline;
    /// The ground map and its albedo, kept while nothing they draw changed (VCH-195 round 2: the albedo evaluates the
    /// terrain material over 256 x 256 texels, 0.6 ms a frame): the same fit, render space, ground draws and
    /// materials, and no CPU record changed over the map. VEACH_GROUND_MAP_EVERY_FRAME=1 draws them every frame.
    struct GroundCache {
        rhi::TextureHandle map, albedo;
        bool map_written = false, albedo_written = false;
        bool valid = false;
        bool with_albedo = false;
        math::vec3 center{0.0f}, up{0.0f}, e1{0.0f};
        std::uint64_t space = 0;
        math::dvec3 origin{0.0};
        std::vector<std::pair<std::uint32_t, std::uint32_t>> draws;
    } ground_cache;
    bool ground_every_frame = env_is_one("VEACH_GROUND_MAP_EVERY_FRAME");
    GrassTrample trample;        ///< the trample map bodies press into the grass (ADR 0140)
    double grass_time_s = -1.0;  ///< the last frame's scene time (the trample map's recovery)
    rhi::SamplerHandle linear_clamp;
    std::unordered_map<std::uint64_t, math::mat4> batch_worlds;  ///< last frame's InstanceBatch::world by key
    RenderSpace batch_space;                                     ///< the render space batch_worlds are in
    bool has_batch_space = false;
    math::vec4 wind_before{0.0f};  ///< last frame's SceneWind: render space m/s, w the wrapped phase time
    bool has_wind = false;
    std::unique_ptr<GpuScene> gpu_scene;         ///< the instances both renderers read
    std::vector<MaterialRecord> last_materials;  ///< the frame before's, to tell a still scene (cached shadows)
    /// Each batch's header hash (without what moves with others: its motion, its records' place) and its sphere in
    /// render space, last frame: the far shadow cascades redraw only for the batches that came, went or changed
    /// over them (streaming changes the set every few frames, kilometers away too).
    std::unordered_map<std::uint64_t, std::pair<std::uint64_t, math::vec4>> last_batches;
    std::vector<math::vec4> far_changed;  ///< this frame's changed spheres, records' and batches', for the cascades
    AtmosphereRenderer atmosphere;        ///< ADR 0038
    CloudRenderer clouds;                 ///< docs/specs/clouds/spec.md
    bool warned_no_sky = false;
    rhi::SamplerHandle sampler;
    std::map<std::uint32_t, rhi::SamplerHandle> anisotropic;  ///< by max_anisotropy (MaterialAsset)
    std::unordered_map<AssetId, GpuMesh> meshes;
    std::unordered_map<AssetId, GpuTexture> textures;
    std::shared_ptr<const RuntimeAssets> runtime;  ///< this frame's MeshStore snapshot (RenderWorld::runtime_assets)
    rhi::AccelHandle tlas;
    std::vector<AssetId> tlas_meshes;  ///< the BLAS list the TLAS was created with
    std::uint32_t tlas_capacity = 0;
    bool tlas_built = false;
    rhi::TextureHandle accumulation;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool accumulation_written = false;
    std::vector<rhi::BufferHandle> frame_buffers;  ///< last frame's per-frame buffers, destroyed next frame
    std::uint64_t samples = 0;
    std::uint64_t scene_hash = 0;
    bool reset = true;
    /// The shader's counters (diagnostics in path_tracer.slang), copied each frame into that frame slot's readback
    /// buffer and checked when the slot comes round again (or at shutdown).
    struct Readback {
        rhi::BufferHandle buffer;
        std::uint64_t frame = 0;    ///< the frame whose counters it holds; 0 = nothing pending
        std::uint64_t samples = 0;  ///< samples per pixel after that frame
    };
    rhi::BufferHandle diagnostics;
    bool diagnostics_written = false;
    std::vector<Readback> readbacks;
    std::array<std::uint32_t, 2> seen{};  ///< counter values already reported
    std::set<std::string> reported;
    std::optional<Error> unavailable;  ///< why this device has no photo mode; reported when a camera asks

    Impl(SceneShaders lib, std::span<const MaterialKind> k, AssetServer& a)
        : shaders(lib), kinds(k.begin(), k.end()), assets(a) {}

    ~Impl() {
        if (device == nullptr) {
            return;
        }
        device->wait_idle();
        std::vector<Readback*> pending;
        for (Readback& r : readbacks) {
            pending.push_back(&r);
        }
        std::ranges::sort(pending, {}, &Readback::frame);
        for (Readback* r : pending) {
            check(*r);
        }
        for (Readback& r : readbacks) {
            destroy_if(r.buffer);
        }
        destroy_if(diagnostics);
        release_frame_buffers();
        for (auto& [id, mesh] : meshes) {
            destroy(mesh);
        }
        for (auto& [id, texture] : textures) {
            device->destroy(texture.texture);
        }
        for (const rhi::TextureHandle t : {ground_cache.map, ground_cache.albedo}) {
            if (t.is_valid()) {
                device->destroy(t);
            }
        }
        destroy_if(tlas);
        destroy_if(accumulation);
        destroy_if(pipeline);
        destroy_if(display_pipeline);
        for (auto& [level, s] : anisotropic) {
            if (s != sampler) {
                destroy_if(s);
            }
        }
        destroy_if(sampler);
    }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    template <class H>
    void destroy_if(H& h) {
        if (h.is_valid()) {
            device->destroy(h);
            h = {};
        }
    }
    void destroy(GpuMesh& m) {
        destroy_if(m.vertices);
        destroy_if(m.indices);
        destroy_if(m.slots);
        destroy_if(m.meshlets);
        destroy_if(m.meshlet_vertices);
        destroy_if(m.meshlet_triangles);
        destroy_if(m.meshlet_bounds);
        destroy_if(m.deform);
        destroy_if(m.blas);
    }
    /// Reports what the counters in `r` added since the last check. The frame it holds must have completed.
    void check(Readback& r) {
        if (r.frame == 0) {
            return;
        }
        const auto* counters = static_cast<const std::uint32_t*>(device->map(r.buffer));
        if (counters != nullptr) {
            const std::uint32_t lost = counters[0] - seen[0];
            const std::uint32_t nonfinite = counters[1] - seen[1];
            seen = {counters[0], counters[1]};
            if (lost != 0) {
                log::error("render",
                           Error{ErrorCode::render_history_lost,
                                 std::format("{} path-traced pixels read back something other than the accumulation "
                                             "they wrote (frame {}, {} samples per pixel)",
                                             lost, r.frame, r.samples),
                                 "The accumulation memory was lost or overwritten between frames. Rerun with "
                                 "MTL_SHADER_VALIDATION=1 or take a GPU capture of that frame."});
            }
            if (nonfinite != 0) {
                log::error("render",
                           Error{ErrorCode::render_nonfinite_samples,
                                 std::format("{} path-traced samples were NaN or infinite and were left out (frame {})",
                                             nonfinite, r.frame),
                                 "A material, a light (a NaN intensity?) or the path tracer divided by zero."});
            }
        }
        r.frame = 0;
    }

    void release_frame_buffers() {
        for (rhi::BufferHandle& b : frame_buffers) {
            device->destroy(b);
        }
        frame_buffers.clear();
    }

    void report(const std::string& key, const Error& error) {
        if (reported.insert(key).second) {
            log::error("render", error);
        }
    }

    /// A runtime mesh or material in this frame's snapshot, or null.
    [[nodiscard]] std::shared_ptr<const RuntimeMesh> runtime_mesh(AssetId id) const {
        if (!runtime) {
            return nullptr;
        }
        const auto it = runtime->meshes.find(id);
        return it == runtime->meshes.end() ? nullptr : it->second;
    }
    [[nodiscard]] const MaterialAsset* runtime_material(AssetId id) const {
        if (!runtime) {
            return nullptr;
        }
        const auto it = runtime->materials.find(id);
        return it == runtime->materials.end() ? nullptr : it->second.get();
    }

    /// Frees the GPU data of runtime meshes that were removed or replaced since the last snapshot (ADR 0072). The
    /// buffers are retired, not destroyed at once: frames still in flight may read them (ADR 0030).
    void sweep(std::shared_ptr<const RuntimeAssets> now) {
        if (now == runtime) {
            return;  // the store has not changed
        }
        runtime = std::move(now);
        for (auto it = meshes.begin(); it != meshes.end();) {
            GpuMesh& gpu = it->second;
            if (gpu.runtime == nullptr || runtime_mesh(it->first) == gpu.runtime) {
                ++it;
                continue;
            }
            destroy(gpu);
            if (std::ranges::find(tlas_meshes, it->first) != tlas_meshes.end()) {
                tlas_meshes.clear();  // the TLAS names this BLAS: recreate it
            }
            it = meshes.erase(it);
        }
        for (auto it = textures.begin(); it != textures.end();) {
            const bool removed = is_runtime_id(it->first) && !runtime->textures.contains(it->first);
            if (!removed) {
                ++it;
                continue;
            }
            if (it->second.texture.is_valid()) {
                device->destroy(it->second.texture);
            }
            it = textures.erase(it);
        }
    }

    GpuMesh* mesh(AssetId id) {
        const bool made_at_run_time = is_runtime_id(id);
        std::shared_ptr<const RuntimeMesh> made = made_at_run_time ? runtime_mesh(id) : nullptr;
        const MeshAsset* source = made ? &made->mesh : made_at_run_time ? nullptr : assets.get(Handle<MeshAsset>{id});
        if (source == nullptr || source->indices.empty()) {
            return nullptr;
        }
        GpuMesh& gpu = meshes[id];
        if (gpu.source == source) {
            return &gpu;
        }
        destroy(gpu);  // new, reloaded or (a runtime mesh) updated: the old buffers are retired
        gpu.source = source;
        gpu.runtime = std::move(made);
        gpu.built = false;
        // Acceleration-structure input only where photo mode can build one (ADR 0041).
        const rhi::BufferUsage usage =
            unavailable ? rhi::BufferUsage::storage : rhi::BufferUsage::storage | rhi::BufferUsage::accel_input;
        // Runtime meshes have their own names, so memory_usage() (MCP frame_budget) tells them apart.
        const bool is_runtime = gpu.runtime != nullptr;
        auto vertices = device->create_buffer({.size = source->vertices.size() * sizeof(MeshVertex),
                                               .usage = usage,
                                               .debug_name = is_runtime ? "runtime mesh vertices" : "mesh vertices",
                                               .stride = 4},
                                              bytes_of(source->vertices));
        auto indices = device->create_buffer({.size = source->indices.size() * 4,
                                              .usage = usage,
                                              .debug_name = is_runtime ? "runtime mesh indices" : "mesh indices",
                                              .stride = 4},
                                             bytes_of(source->indices));
        auto slots = device->create_buffer({.size = source->triangle_slots.size() * 4,
                                            .debug_name = is_runtime ? "runtime mesh slots" : "mesh slots",
                                            .stride = 4},
                                           bytes_of(source->triangle_slots));
        // Never empty buffers: a mesh without meshlets (an old cook) still gets valid handles.
        const auto or_one = [](std::size_t size) {
            return std::max<std::size_t>(size, 16);
        };
        auto meshlets = device->create_buffer({.size = or_one(source->meshlets.size() * sizeof(Meshlet)),
                                               .debug_name = is_runtime ? "runtime meshlets" : "meshlets",
                                               .stride = 4},
                                              bytes_of(source->meshlets));
        auto meshlet_vertices =
            device->create_buffer({.size = or_one(source->meshlet_vertices.size() * 4),
                                   .debug_name = is_runtime ? "runtime meshlet vertices" : "meshlet vertices",
                                   .stride = 4},
                                  bytes_of(source->meshlet_vertices));
        auto meshlet_triangles =
            device->create_buffer({.size = or_one(source->meshlet_triangles.size() * 4),
                                   .debug_name = is_runtime ? "runtime meshlet triangles" : "meshlet triangles",
                                   .stride = 4},
                                  bytes_of(source->meshlet_triangles));
        auto meshlet_bounds =
            device->create_buffer({.size = or_one(source->meshlet_bounds.size() * sizeof(MeshletBounds)),
                                   .debug_name = is_runtime ? "runtime meshlet bounds" : "meshlet bounds",
                                   .stride = sizeof(math::vec4)},
                                  bytes_of(source->meshlet_bounds));
        if (!vertices || !indices || !slots || !meshlets || !meshlet_vertices || !meshlet_triangles ||
            !meshlet_bounds) {
            report("mesh buffers", Error{ErrorCode::rhi_gpu_error, "scene renderer: cannot create mesh buffers", {}});
            for (auto* created :
                 {&vertices, &indices, &slots, &meshlets, &meshlet_vertices, &meshlet_triangles, &meshlet_bounds}) {
                if (*created) {
                    device->destroy(**created);
                }
            }
            gpu.source = nullptr;  // try again next frame rather than draw with no buffers
            gpu.runtime.reset();
            return nullptr;
        }
        gpu.vertices = *vertices;
        gpu.indices = *indices;
        gpu.slots = *slots;
        gpu.meshlets = *meshlets;
        gpu.meshlet_vertices = *meshlet_vertices;
        gpu.meshlet_triangles = *meshlet_triangles;
        gpu.meshlet_bounds = *meshlet_bounds;
        // A mesh cooked before meshlet bounds were (or with fewer of them) draws nothing rather than read past them.
        gpu.meshlet_count = source->meshlet_bounds.size() == source->meshlets.size()
                                ? static_cast<std::uint32_t>(source->meshlets.size())
                                : 0;
        const math::vec3 center = 0.5f * (source->bounds_min + source->bounds_max);
        gpu.sphere = math::vec4(center, 0.5f * math::length(source->bounds_max - source->bounds_min));
        gpu.slot_buckets.assign(source->slot_count, {});
        for (std::uint32_t m = 0; m < gpu.meshlet_count; ++m) {
            const Meshlet& meshlet = source->meshlets[m];
            if (meshlet.slot < gpu.slot_buckets.size()) {
                ++gpu.slot_buckets[meshlet.slot].at(draw_list_of(false, meshlet.triangle_count));
            }
        }
        gpu.base = {};
        gpu.base.vertices = device->descriptor(gpu.vertices);
        gpu.base.indices = device->descriptor(gpu.indices);
        gpu.base.slots = device->descriptor(gpu.slots);
        gpu.base.meshlets = device->descriptor(gpu.meshlets);
        gpu.base.meshlet_vertices = device->descriptor(gpu.meshlet_vertices);
        gpu.base.meshlet_triangles = device->descriptor(gpu.meshlet_triangles);
        gpu.base.meshlet_bounds = device->descriptor(gpu.meshlet_bounds);
        gpu.base.meshlet_count = gpu.meshlet_count;
        gpu.base.sphere = gpu.sphere;
        gpu.sway_height = gpu.runtime ? gpu.runtime->sway_height : std::max(source->bounds_max.y, 0.0f);
        if (gpu.runtime && gpu.runtime->grass_reach > 0.0f) {
            gpu.base.flags |= instance_grass;
            gpu.base.grass_reach = gpu.runtime->grass_reach;
            gpu.base.grass_patches = gpu.runtime->grass_patches;
        }
        if (gpu.runtime && gpu.runtime->impostor_reach > 0.0f) {
            gpu.base.flags |= instance_impostor;
            gpu.base.grass_reach = gpu.runtime->impostor_reach;  // culling grows the meshlets' spheres by it
        }
        if (gpu.runtime && !gpu.runtime->deform.empty()) {
            auto deform = device->create_buffer({.size = gpu.runtime->deform.size() * sizeof(math::vec4),
                                                 .debug_name = "runtime mesh wind data",
                                                 .stride = sizeof(math::vec4)},
                                                bytes_of(gpu.runtime->deform));
            if (deform) {
                gpu.deform = *deform;
                gpu.base.deform = device->descriptor(gpu.deform);
                gpu.base.flags |= instance_has_deform;
            } else {
                report("mesh buffers", deform.error());
            }
        }
        tlas_meshes.clear();  // a photo-mode TLAS must be recreated with the new mesh's BLAS
        return &gpu;
    }

    /// The mesh's BLAS, created the first time photo mode needs it (ADR 0041).
    bool ensure_blas(GpuMesh& gpu) {
        if (gpu.blas.is_valid()) {
            return true;
        }
        auto blas =
            device->create_blas({.vertices = gpu.vertices,
                                 .vertex_count = static_cast<std::uint32_t>(gpu.source->vertices.size()),
                                 .vertex_stride = sizeof(MeshVertex),
                                 .indices = gpu.indices,
                                 .index_count = static_cast<std::uint32_t>(gpu.source->indices.size()),
                                 .opaque = true,  // alpha: rays continue past transparent texels (path_tracer.slang)
                                 .debug_name = gpu.runtime ? "runtime mesh BLAS" : "mesh BLAS"});
        if (!blas) {
            report("blas", blas.error());
            return false;
        }
        gpu.blas = *blas;
        gpu.built = false;
        return true;
    }

    /// The texture's handle, or the null texture's when there is none (ADR 0027): a handle in a record is never left
    /// unwritten, since a compiler may load the descriptor before the shader tests the material's flags.
    rhi::DescriptorHandle texture(const std::optional<AssetId>& id, bool& present) {
        present = false;
        if (!id) {
            return device->null_descriptor(rhi::DescriptorKind::texture);
        }
        const TextureAsset* source = nullptr;
        if (is_runtime_id(*id)) {
            if (runtime) {
                const auto it = runtime->textures.find(*id);
                source = it == runtime->textures.end() ? nullptr : it->second.get();
            }
        } else {
            source = assets.get(Handle<TextureAsset>{*id});
        }
        if (source == nullptr) {
            return device->null_descriptor(rhi::DescriptorKind::texture);
        }
        GpuTexture& gpu = textures[*id];
        if (gpu.source != source) {
            if (gpu.texture.is_valid()) {
                device->destroy(gpu.texture);
            }
            std::vector<std::span<const std::byte>> mips;
            for (const auto& mip : source->mips) {
                mips.emplace_back(mip);
            }
            rhi::TextureDesc desc{source->width,
                                  source->height,
                                  to_rhi(source->format),
                                  rhi::TextureUsage::sampled,
                                  is_runtime_id(*id) ? "runtime texture" : "scene texture",
                                  static_cast<std::uint32_t>(source->mips.size())};
            if (source->array) {
                desc.type = rhi::TextureType::d2_array;
                desc.layers = source->layers;
            }
            auto created = device->create_texture(desc, mips);
            if (!created) {
                report("texture " + id->to_string(), created.error());
                gpu = {};
                return device->null_descriptor(rhi::DescriptorKind::texture);
            }
            gpu.source = source;
            gpu.texture = *created;
        }
        present = true;
        return device->descriptor(gpu.texture);
    }

    /// A repeating, trilinear sampler with `anisotropy` (2 to 16), made on first use; the scene's sampler if the
    /// device refuses it.
    rhi::SamplerHandle anisotropic_sampler(std::uint32_t anisotropy) {
        anisotropy = std::clamp(anisotropy, 2u, 16u);
        if (const auto it = anisotropic.find(anisotropy); it != anisotropic.end()) {
            return it->second;
        }
        auto made = device->create_sampler(
            {.filter = rhi::Filter::linear, .address = rhi::AddressMode::repeat, .max_anisotropy = anisotropy});
        if (!made) {
            report("anisotropic sampler", made.error());
            anisotropic[anisotropy] = sampler;
            return sampler;
        }
        anisotropic[anisotropy] = *made;
        return *made;
    }

    std::uint32_t kind_of(const std::string& name) {
        for (std::size_t k = 0; k < kinds.size(); ++k) {
            if (kinds[k].name == name) {
                return static_cast<std::uint32_t>(k);
            }
        }
        std::vector<std::string> names;
        for (const MaterialKind& k : kinds) {
            names.emplace_back(k.name);
        }
        report("kind " + name, Error{ErrorCode::asset_load_failed,
                                     std::format("material kind '{}' is not registered; using StandardMaterial", name),
                                     did_you_mean(name, names) + " Register it with veach_add_material() (ADR 0035)."});
        return 0;
    }

    MaterialRecord record_of(AssetId id) {
        MaterialRecord r;
        r.sampler = device->descriptor(sampler);
        r.base_color_texture = r.metallic_roughness_texture = r.normal_texture = r.emissive_texture = r.array_texture0 =
            r.array_texture1 = device->null_descriptor(rhi::DescriptorKind::texture);
        const MaterialAsset* m = is_runtime_id(id) ? runtime_material(id) : assets.get(Handle<MaterialAsset>{id});
        if (m == nullptr) {
            return r;
        }
        r.kind = kind_of(m->kind);
        if (m->max_anisotropy > 1) {
            r.sampler = device->descriptor(anisotropic_sampler(m->max_anisotropy));
        }
        r.custom0 = m->custom;
        bool array_present = false;
        r.array_texture0 = texture(m->array_textures[0], array_present);
        r.array_texture1 = texture(m->array_textures[1], array_present);
        r.alpha_cutoff = m->alpha_cutoff;
        r.normal_scale = m->normal_scale;
        r.base_color = m->base_color;
        const math::vec3 emission = m->emissive * m->emissive_strength;
        r.emission_metallic = math::vec4(emission, m->metallic);
        r.roughness = m->roughness;
        bool present = false;
        r.base_color_texture = texture(m->base_color_texture, present);
        r.flags |= present ? has_base_color_texture : 0u;
        r.metallic_roughness_texture = texture(m->metallic_roughness_texture, present);
        r.flags |= present ? has_metallic_roughness_texture : 0u;
        r.normal_texture = texture(m->normal_texture, present);
        r.flags |= present ? has_normal_texture : 0u;
        r.emissive_texture = texture(m->emissive_texture, present);
        r.flags |= present ? has_emissive_texture : 0u;
        r.flags |= m->alpha_mode == AlphaMode::mask ? alpha_mask : 0u;
        r.flags |= m->alpha_mode == AlphaMode::blend ? alpha_blend : 0u;
        r.flags |= m->double_sided ? double_sided : 0u;
        const float weight = luminance(emission);
        if (weight > 0.0f || kinds.at(r.kind).emissive) {
            r.flags |= emissive;
            r.emissive_weight = weight > 0.0f ? weight : 1.0f;
        }
        return r;
    }

    template <class T>
    rhi::BufferHandle upload(const std::vector<T>& values, std::uint32_t stride, const char* name) {
        const std::vector<T> one(values.empty() ? 1 : 0);  // never an empty buffer
        const std::vector<T>& data = values.empty() ? one : values;
        auto buffer = device->create_buffer(
            {.size = data.size() * sizeof(T), .memory = rhi::MemoryType::upload, .debug_name = name, .stride = stride},
            bytes_of(data));
        if (!buffer) {
            report(name, buffer.error());
            return {};
        }
        frame_buffers.push_back(*buffer);
        return *buffer;
    }
};

SceneRenderer::SceneRenderer(SceneShaders shaders, std::span<const MaterialKind> kinds, AssetServer& assets)
    : impl_(std::make_unique<Impl>(shaders, kinds, assets)) {}

SceneRenderer::~SceneRenderer() = default;

void SceneRenderer::reset() {
    impl_->reset = true;
}

std::uint64_t SceneRenderer::samples() const {
    return impl_->samples;
}

const CullStats& SceneRenderer::cull_stats() const {
    return impl_->realtime.stats();
}

std::uint64_t SceneRenderer::instance_bytes_uploaded() const {
    return impl_->gpu_scene ? impl_->gpu_scene->uploaded_bytes() : 0;
}

Result<> SceneRenderer::prepare(rhi::Device& device) {
    Impl& s = *impl_;
    s.device = &device;
    auto display = device.create_compute_pipeline({&veach_render_shaders::display(), "display", {8, 8, 1}, "display"});
    if (!display) {
        return std::unexpected(display.error());
    }
    s.display_pipeline = *display;
    if (auto atmosphere = s.atmosphere.prepare(device); !atmosphere) {
        return atmosphere;
    }
    if (auto clouds = s.clouds.prepare(device); !clouds) {
        return clouds;
    }
    if (auto realtime = s.realtime.prepare(device, s.shaders, static_cast<std::uint32_t>(s.kinds.size())); !realtime) {
        return realtime;
    }
    s.gpu_scene = std::make_unique<GpuScene>(device);
    if (auto batches = s.batches.prepare(device); !batches) {
        return batches;
    }
    {
        rhi::GraphicsPipelineDesc desc;
        desc.library = &s.shaders.visibility;
        desc.vertex_entry = "ground_vs";
        desc.fragment_entry = "shadow_fs";
        desc.depth_format = rhi::Format::depth32_float;
        desc.depth_test = true;
        desc.depth_write = true;
        desc.depth_compare = rhi::CompareOp::greater;  // reverse-Z from above: the highest ground wins
        desc.cull = rhi::CullMode::none;
        desc.debug_name = "ground map";
        auto ground = device.create_graphics_pipeline(desc);
        if (!ground) {
            return std::unexpected(ground.error());
        }
        s.ground_pipeline = *ground;
        desc.vertex_entry = "ground_albedo_vs";
        desc.fragment_entry = "ground_albedo_fs";
        desc.color_formats = {rhi::Format::rgba8_unorm};
        desc.debug_name = "ground map with albedo";
        auto albedo = device.create_graphics_pipeline(desc);
        if (!albedo) {
            return std::unexpected(albedo.error());
        }
        s.ground_albedo_pipeline = *albedo;
        desc.vertex_entry = "impostor_bake_vs";
        desc.fragment_entry = "impostor_bake_fs";
        desc.color_formats = {rhi::Format::rgba8_unorm, rhi::Format::rgba8_unorm};
        desc.debug_name = "impostor bake";
        auto impostor = device.create_graphics_pipeline(desc);
        if (!impostor) {
            return std::unexpected(impostor.error());
        }
        s.impostor_pipeline = *impostor;
        if (auto trample = s.trample.prepare(device); !trample) {
            return trample;
        }
        auto clamp = device.create_sampler({rhi::Filter::linear, rhi::AddressMode::clamp});
        if (!clamp) {
            return std::unexpected(clamp.error());
        }
        s.linear_clamp = *clamp;
    }
    auto sampler = device.create_sampler({rhi::Filter::linear, rhi::AddressMode::repeat});
    if (!sampler) {
        return std::unexpected(sampler.error());
    }
    s.sampler = *sampler;
    // Photo mode (ADR 0041) needs ray queries; without them every camera renders in real time.
    if (!device.capabilities().hardware_ray_tracing) {
        s.unavailable =
            Error{ErrorCode::rhi_backend_unavailable,
                  std::format("photo mode: '{}' has no hardware ray tracing", device.capabilities().device_name),
                  "Photo mode needs ray queries (Metal ray tracing or DXR 1.1). The camera renders with the "
                  "real-time renderer instead."};
        return {};
    }
    auto pipeline = device.create_compute_pipeline({&s.shaders.path_tracer, "trace_pixels", {8, 8, 1}, "path tracer"});
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    s.pipeline = *pipeline;
    const std::array<std::uint32_t, 4> zeros{};
    auto diagnostics = device.create_buffer({.size = sizeof(zeros),
                                             .usage = rhi::BufferUsage::storage | rhi::BufferUsage::copy_src,
                                             .debug_name = "path tracer diagnostics",
                                             .stride = sizeof(std::uint32_t)},
                                            std::as_bytes(std::span(zeros)));
    if (!diagnostics) {
        return std::unexpected(diagnostics.error());
    }
    s.diagnostics = *diagnostics;
    for (std::uint32_t i = 0; i < device.frames_in_flight(); ++i) {
        auto readback = device.create_buffer({.size = sizeof(zeros),
                                              .usage = rhi::BufferUsage::copy_dst,
                                              .memory = rhi::MemoryType::readback,
                                              .debug_name = "path tracer diagnostics readback"});
        if (!readback) {
            return std::unexpected(readback.error());
        }
        s.readbacks.push_back({*readback});
    }
    return {};
}

void SceneRenderer::record(RenderGraph& graph, const FrameContext& frame) {
    VEACH_ZONE("SceneRenderer::record");
    Impl& s = *impl_;
    const RenderView* view = frame.view;
    s.sweep(frame.world.runtime_assets);  // even when nothing draws: removed meshes free their GPU data
    // A scene with nothing to draw shows the background color, unless the sky has a space backdrop: deep space is a
    // scene of its own.
    const bool backdrop = frame.world.sky.backdrop.has_value() && frame.world.sky.backdrop_settings.visible;
    if (view == nullptr || (frame.world.meshes.empty() && frame.world.batches.empty() && !backdrop)) {
        return;
    }
    // A PhotoMode on the camera selects the path tracer (ADR 0041), where the device can ray trace; otherwise the
    // real-time renderer draws (ADR 0093).
    bool photo = view->photo_mode.has_value();
    if (photo && s.unavailable) {
        s.report("unavailable", *s.unavailable);
        photo = false;
    }
    const PhotoMode settings = view->photo_mode.value_or(PhotoMode{});
    s.release_frame_buffers();  // last frame's: their submission is made, so destroy() waits for the GPU

    // The scene on the GPU: meshes, materials (with textures), instances. Draws
    // with the same materials share one run of material records.
    std::vector<MaterialRecord> materials;
    std::map<std::vector<AssetId>, std::uint32_t> material_runs;  ///< a draw's materials -> their first record
    std::vector<InstanceRecord> instances;
    std::vector<std::uint64_t> entities;
    std::vector<AssetId> used_meshes;
    std::unordered_set<AssetId> used;
    std::vector<const MeshDraw*> draws;
    const std::vector<AssetId>* last_materials = nullptr;
    std::uint32_t last_slots = 0;
    std::uint32_t last_base = 0;
    std::uint32_t task_count = 0;
    std::array<std::uint32_t, draw_list_count> list_capacity{};
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ground_draws;  ///< record, index count
    bool blends = false;  ///< some draw or batch blends its seams (MeshBlend)
    // A draw's materials, one per slot, as a run of material records (draws with the same materials share one).
    const auto material_run = [&](std::uint32_t slot_count, const std::vector<AssetId>& of) {
        std::vector<AssetId> key(slot_count);
        for (std::uint32_t slot = 0; slot < slot_count; ++slot) {
            key[slot] = slot < of.size() ? of[slot] : AssetId{};
        }
        const auto [run, added] =
            material_runs.try_emplace(std::move(key), static_cast<std::uint32_t>(materials.size()));
        if (added) {
            for (const AssetId& id : run->first) {
                materials.push_back(s.record_of(id));
            }
        }
        return run->second;
    };
    // The frame's wind (VCH-181): the phase time wraps where every sway frequency completes whole periods.
    const math::vec4 wind_now(frame.world.wind.velocity,
                              static_cast<float>(std::fmod(std::max(frame.world.wind.time_s, 0.0), wind_period_s)));
    const math::vec4 wind_then = s.has_wind ? s.wind_before : wind_now;
    s.wind_before = wind_now;
    s.has_wind = true;
    const auto object_wind = [](const math::mat3& linear, const math::vec3& v) {
        const math::vec3 o = math::inverse(linear) * v;
        const float l = math::length(o);
        return l > 1e-12f ? o * (math::length(v) / l) : math::vec3(0.0f);
    };
    // Impostor bakes (ADR 0149): a few models a frame, each a record of its own that no view draws (instance_bake).
    std::vector<MeshDraw> bake_draws;
    std::vector<std::pair<const ImpostorBake*, std::uint32_t>> bakes;  ///< the bake and its record
    if (!photo && s.impostor_pipeline.is_valid() && frame.readbacks != nullptr) {
        for (const ImpostorBake& bake : frame.world.impostor_bakes) {
            if (bake_draws.size() >= max_impostor_bakes_per_frame) {
                break;
            }
            if (bake.state && !bake.state->submitted() && s.mesh(bake.mesh) != nullptr) {
                bake_draws.push_back({.mesh = bake.mesh, .materials = bake.materials, .entity = 0xBA4Eu});
                bakes.emplace_back(&bake, 0u);
            }
        }
    }
    const std::size_t scene_draws = frame.world.meshes.size();
    for (std::size_t draw_index = 0; draw_index < scene_draws + bake_draws.size(); ++draw_index) {
        const bool baking = draw_index >= scene_draws;
        const MeshDraw& draw = baking ? bake_draws[draw_index - scene_draws] : frame.world.meshes[draw_index];
        Impl::GpuMesh* mesh = s.mesh(draw.mesh);
        if (mesh == nullptr) {
            continue;
        }
        if (used.insert(draw.mesh).second) {
            used_meshes.push_back(draw.mesh);
        }
        InstanceRecord inst = mesh->base;
        const std::uint32_t slot_count = mesh->source->slot_count;
        // Consecutive draws of one model share its materials: a one-entry cache before the map.
        if (last_materials != nullptr && last_slots == slot_count && *last_materials == draw.materials) {
            inst.material_base = last_base;
        } else {
            inst.material_base = material_run(slot_count, draw.materials);
            last_materials = &draw.materials;
            last_slots = slot_count;
            last_base = inst.material_base;
        }
        // The draw lists this instance's meshlets land in, if they all survive
        // culling.
        for (std::uint32_t slot = 0; slot < slot_count; ++slot) {
            const bool masked = (materials[inst.material_base + slot].flags & (alpha_mask | alpha_blend)) != 0;
            inst.flags |= masked ? instance_has_alpha : 0u;
            // Dissolving draws are drawn in the alpha-tested lists too (realtime_visibility.slang dithers them).
            const bool tested = masked || draw.dissolve != 0.0f;
            for (std::uint32_t bucket = 0; bucket < draw_bucket_count; ++bucket) {
                list_capacity.at(draw_list_of(tested, 0) + bucket) += mesh->slot_buckets[slot].at(bucket);
            }
        }
        task_count += inst.meshlet_count > 1 ? (inst.meshlet_count + 63) / 64 : 0;
        // Normal cones hold under a rotation, a translation and a uniform scale that
        // does not mirror.
        const math::mat3 linear(draw.world);
        const math::vec3 scale(math::length(linear[0]), math::length(linear[1]), math::length(linear[2]));
        const float largest = std::max({scale.x, scale.y, scale.z});
        if (math::determinant(linear) > 0.0f && largest - std::min({scale.x, scale.y, scale.z}) <= 1e-3f * largest) {
            inst.flags |= instance_cone_culling;
        }
        inst.object_to_world = rows_of(draw.world);
        inst.normal_to_world = rows_of(math::mat4(math::transpose(math::inverse(linear))));
        inst.id = surface_id(draw.entity);
        inst.material_origin = draw.material_origin;
        inst.material_wraps = {draw.material_wraps[0], draw.material_wraps[1], draw.material_wraps[2], 0};
        inst.dissolve = draw.dissolve;
        inst.blend_m = draw.blend_m;
        inst.flags |= draw.ground ? instance_ground : 0u;
        if ((inst.flags & instance_grass) != 0) {
            // A blade tile drawn on its own (an entity's veach:blades@1 model, ADR 0140): every blade, never thinned,
            // swaying with its draw's response. Its frame is set below, once this frame's GrassFrame exists.
            inst.flags &= ~instance_cone_culling;
            inst.grass_density = 1.0f;
            inst.grass_thin_m = 1e4f;
            inst.grass_end_m = 1e5f;
            inst.grass_reach += 0.5f * inst.sphere.w;
            inst.grass_wind = draw.wind_response;
        }
        blends = blends || draw.blend_m > 0.0f;
        if (draw.wind_response > 0.0f && !photo) {
            // The phase jitters per entity, so a grove does not sway in step.
            const float jitter = static_cast<float>(surface_id(draw.entity) & 0xFFu) * (1.7f / 256.0f);
            inst.sway_height = mesh->sway_height;
            inst.wind = math::vec4(object_wind(linear, math::vec3(wind_now)) * draw.wind_response,
                                   std::fmod(wind_now.w + jitter, static_cast<float>(wind_period_s)));
            inst.wind_before = math::vec4(object_wind(linear, math::vec3(wind_then)) * draw.wind_response,
                                          std::fmod(wind_then.w + jitter, static_cast<float>(wind_period_s)));
        }
        if (draw.ground && !photo) {
            // A ground draw near the camera goes into the ground map (snapping batches sit on it).
            const math::vec3 at(draw.world * math::vec4(math::vec3(mesh->sphere), 1.0f));
            const math::vec3 off = at - view->position;
            const float along = math::dot(off, math::normalize(view->up));
            const float across = math::length(off - along * math::normalize(view->up));
            if (across - mesh->sphere.w < ground_half_m * 1.42f) {
                ground_draws.emplace_back(static_cast<std::uint32_t>(instances.size()),
                                          static_cast<std::uint32_t>(mesh->source->indices.size()));
            }
        }
        if ((inst.flags & instance_impostor) != 0) {
            inst.flags &= ~instance_cone_culling;  // its quads turn toward the viewer
        }
        if (baking) {
            inst.flags = (inst.flags | instance_bake) & ~instance_impostor;
            bakes[draw_index - scene_draws].second = static_cast<std::uint32_t>(instances.size());
        }
        instances.push_back(inst);
        entities.push_back(draw.entity);
        draws.push_back(&draw);
    }
    // ---- instance batches (VCH-159): per batch this frame, the LODs it may use,
    // their templates (a record without a transform), the draw-list capacity if
    // every instance survived, and where its records go after the CPU's.
    std::vector<BatchHeader> headers;
    std::vector<std::pair<std::uint64_t, math::vec4>> header_spheres;  ///< each header's batch key and sphere
    std::vector<std::uint32_t> group_batch;
    std::vector<InstanceRecord> templates;
    std::uint32_t gpu_records = 0;
    bool snaps = false;  ///< some batch sits on the ground map
    bool grass = false;  ///< some batch draws grass blades (ADR 0140)
    std::unordered_map<std::uint64_t, math::mat4> batch_worlds;
    if (!photo && !frame.world.batches.empty()) {
        const math::vec3 camera = view->position;
        // LODs by rendered pixels (ADR 0133): at a render scale below 1 every LOD hands over sooner by the scale, so a
        // model of the same size in the image's pixels draws the same LOD at 75% as at 100%, and dynamic resolution
        // lowers the visibility pass's vertex work (which no pixel count lowers) along with its pixels.
        const float lod_reach = std::clamp(view->render_scale, 0.25f, 1.0f);
        const bool same_space = s.has_batch_space && s.batch_space.frame == frame.world.space.frame;
        const math::vec3 shift =
            same_space ? math::vec3(s.batch_space.origin - frame.world.space.origin) : math::vec3(0.0f);
        // Per model (its LODs and materials) this frame: its meshes and its first template. Thousands of batches
        // share a few dozen models, so meshes are looked up and templates made once per model (VCH-170).
        struct BatchModel {
            const InstanceBatch* first = nullptr;  ///< the batch it was made for (to tell hash collisions apart)
            std::array<Impl::GpuMesh*, batch_max_lods> lods{};
            bool ready = false;
            std::uint32_t lod_template = 0;
            /// Per LOD: its meshlets in the opaque and alpha-tested lists per bucket, and its culling tasks.
            std::array<std::array<std::uint32_t, draw_bucket_count>, batch_max_lods> opaque{}, masked{};
            std::array<std::uint32_t, batch_max_lods> tasks{};
        };
        std::unordered_map<std::uint64_t, std::vector<BatchModel>> models;
        const auto model_of = [&](const InstanceBatch& batch, std::uint32_t n) -> BatchModel& {
            std::uint64_t key = hash(std::uint64_t{n}, batch.materials.size());
            for (std::uint32_t k = 0; k < n; ++k) {
                key = hash(key, batch.lods.at(k).hi, batch.lods.at(k).lo);
            }
            for (const AssetId& m : batch.materials) {
                key = hash(key, m.hi, m.lo);
            }
            std::vector<BatchModel>& bucket = models[key];
            for (BatchModel& m : bucket) {
                if (m.first->lods == batch.lods && m.first->lod_count == batch.lod_count &&
                    m.first->materials == batch.materials) {
                    return m;
                }
            }
            BatchModel& m = bucket.emplace_back();
            m.first = &batch;
            m.ready = true;
            for (std::uint32_t k = 0; k < n; ++k) {
                m.lods.at(k) = s.mesh(batch.lods.at(k));
                m.ready = m.ready && m.lods.at(k) != nullptr;
            }
            if (!m.ready) {
                return m;
            }
            m.lod_template = static_cast<std::uint32_t>(templates.size());
            for (std::uint32_t k = 0; k < n; ++k) {
                Impl::GpuMesh& mesh = *m.lods.at(k);
                if (used.insert(batch.lods.at(k)).second) {
                    used_meshes.push_back(batch.lods.at(k));
                }
                InstanceRecord t = mesh.base;
                const std::vector<AssetId> own =
                    !batch.materials.empty() ? batch.materials
                                             : (mesh.runtime ? mesh.runtime->materials : std::vector<AssetId>{});
                t.material_base = material_run(mesh.source->slot_count, own);
                for (std::uint32_t slot = 0; slot < mesh.source->slot_count; ++slot) {
                    if ((materials[t.material_base + slot].flags & (alpha_mask | alpha_blend)) != 0) {
                        t.flags |= instance_has_alpha;
                    }
                }
                t.sway_height = mesh.sway_height;
                t.flags |= instance_weathers;
                templates.push_back(t);
                for (std::uint32_t slot = 0; slot < mesh.source->slot_count; ++slot) {
                    const bool is_masked = (materials[t.material_base + slot].flags & (alpha_mask | alpha_blend)) != 0;
                    for (std::uint32_t b = 0; b < draw_bucket_count; ++b) {
                        (is_masked ? m.masked : m.opaque).at(k).at(b) += mesh.slot_buckets[slot].at(b);
                    }
                }
                m.tasks.at(k) = mesh.meshlet_count > 1 ? (mesh.meshlet_count + 63) / 64 : 0u;
            }
            return m;
        };
        batch_worlds.reserve(frame.world.batches.size());
        const auto base_record = static_cast<std::uint32_t>(instances.size());
        for (const InstanceBatch& batch : frame.world.batches) {
            const std::uint32_t n = std::min(batch.lod_count, batch_max_lods);
            if (!batch.data || batch.data->instances.empty() || n == 0) {
                continue;
            }
            const math::vec3 center(batch.world * math::vec4(math::vec3(batch.data->bounds), 1.0f));
            const float reach = math::length(center - camera);
            const float nearest = std::max(0.0f, reach - batch.data->bounds.w);
            const float farthest = reach + batch.data->bounds.w;
            if (nearest >= batch.visible_to_m || farthest < batch.visible_from_m) {
                continue;  // wholly outside its window: no records at all
            }
            const BatchModel& model = model_of(batch, n);
            if (!model.ready) {
                continue;
            }
            const auto lod_at = [&](float distance) {
                std::uint32_t k = 0;
                while (k + 1 < n && distance >= batch.lod_end_m.at(k) * lod_reach) {
                    ++k;
                }
                return k;
            };
            const std::uint32_t first = lod_at(nearest / std::max(batch.data->max_scale, 1e-3f));
            const std::uint32_t last = std::min(lod_at(farthest / std::max(batch.data->min_scale, 1e-3f)) + 1, n - 1);
            const std::uint32_t lod_template = model.lod_template;
            // Each instance writes two records (an LOD and, while it crosses over, the
            // next): the lists must hold twice the largest of its LODs, in the opaque
            // lists and (dithering) the alpha-tested ones.
            std::array<std::uint32_t, draw_bucket_count> opaque{};
            std::array<std::uint32_t, draw_bucket_count> masked{};
            std::uint32_t tasks = 0;
            for (std::uint32_t k = first; k <= last; ++k) {
                for (std::uint32_t b = 0; b < draw_bucket_count; ++b) {
                    opaque.at(b) = std::max(opaque.at(b), model.opaque.at(k).at(b));
                    masked.at(b) = std::max(masked.at(b), model.masked.at(k).at(b));
                }
                tasks = std::max(tasks, model.tasks.at(k));
            }
            const auto count = static_cast<std::uint32_t>(batch.data->instances.size());
            for (std::uint32_t b = 0; b < draw_bucket_count; ++b) {
                list_capacity.at(draw_list_of(false, 0) + b) += 2 * count * opaque.at(b);
                list_capacity.at(draw_list_of(true, 0) + b) += 2 * count * (opaque.at(b) + masked.at(b));
            }
            task_count += 2 * count * tasks;

            const rhi::BufferHandle data = s.batches.buffer(batch.data, frame.world.frame);
            if (!data.is_valid()) {
                continue;
            }
            BatchHeader h;
            h.world = rows_of(batch.world);
            math::mat4 previous = batch.world;
            if (const auto before = s.batch_worlds.find(batch.key); same_space && before != s.batch_worlds.end()) {
                previous = before->second;
                previous[3] += math::vec4(shift, 0.0f);
            }
            batch_worlds[batch.key] = batch.world;
            h.previous = rows_of(previous);
            h.instances = s.device->descriptor(data);
            h.count = count;
            h.record_base = base_record + gpu_records;
            h.first_group = static_cast<std::uint32_t>(group_batch.size());
            h.lod_template = lod_template;
            h.lod_first = first;
            h.lod_last = last;
            for (std::uint32_t k = 0; k < batch_max_lods; ++k) {
                const float end = k + 1 < n ? batch.lod_end_m.at(k) * lod_reach : 1e30f;
                if (k < 4) {
                    h.lod_end_lo[static_cast<math::length_t>(k)] = end;
                } else {
                    h.lod_end_hi[static_cast<math::length_t>(k - 4)] = end;
                }
            }
            h.visible_from = batch.visible_from_m;
            h.visible_to = batch.visible_to_m;
            h.band = std::clamp(batch.fade_band, 0.0f, 0.9f);
            h.wind_response = batch.wind_response;
            h.wind_reach = batch.wind_reach_m;
            h.wind_phase = batch.wind_phase_s;
            h.blend_m = batch.blend_m;
            h.flags = (batch.snap ? batch_snaps : 0u) | (batch.ground ? batch_grounds : 0u);
            h.shadow_lod_from = batch.shadow_lod_m;
            h.grass_density = batch.grass_density;
            blends = blends || batch.blend_m > 0.0f;
            snaps = snaps || batch.snap || batch.ground;
            // Grass tiles and impostor quads read this frame's GrassFrame (the camera, the ground, the wind).
            grass = grass || (templates.at(lod_template).flags & instance_grass) != 0;
            for (std::uint32_t k = 0; k < n; ++k) {
                grass = grass || (templates.at(lod_template + k).flags & instance_impostor) != 0;
            }
            const auto index = static_cast<std::uint32_t>(headers.size());
            headers.push_back(h);
            {
                const math::vec4 b = batch.data->bounds;
                header_spheres.emplace_back(batch.key,
                                            math::vec4(math::vec3(batch.world * math::vec4(math::vec3(b), 1.0f)), b.w));
            }
            group_batch.insert(group_batch.end(), (count + 63) / 64, index);
            gpu_records += 2 * count;
        }
    }
    s.batch_worlds = std::move(batch_worlds);
    s.batch_space = frame.world.space;
    s.has_batch_space = true;
    s.batches.sweep(frame.world.frame);

    if (instances.empty() && gpu_records == 0 && !backdrop) {
        return;
    }
    photo = photo && !instances.empty();  // the path tracer needs geometry for its
                                          // acceleration structure
    const std::uint32_t scene_flags =
        std::ranges::any_of(instances, [](const InstanceRecord& i) { return (i.flags & instance_has_alpha) != 0; })
            ? scene_has_alpha
            : 0u;

    std::vector<LightRecord> lights;
    for (const RenderLight& l : frame.world.lights) {
        LightRecord r;
        r.position = math::vec4(l.position, 1.0f);
        // w tags the lights the real-time shading evaluates per receiver (ADR 0102): sun k of the planet's sky is
        // k + 1, reflected body k is -(k + 1); 0 for the rest.
        const auto& sky = frame.world.sky.planet;
        const bool sky_sun =
            l.kind == LightKind::directional && l.sky_sun >= 0 && sky &&
            static_cast<std::uint32_t>(l.sky_sun) <
                std::min<std::uint32_t>(sky->sun_count, static_cast<std::uint32_t>(PlanetSky::max_suns));
        const float tag = sky_sun            ? static_cast<float>(l.sky_sun + 1)
                          : l.reflected >= 0 ? -static_cast<float>(l.reflected + 1)
                                             : 0.0f;
        r.direction = math::vec4(l.direction, tag);
        if (sky_sun) {
            // A directional light has no position: a sky sun's holds its illuminance at the top of the air.
            r.position = math::vec4(sky->suns.at(static_cast<std::size_t>(l.sky_sun)).illuminance, 1.0f);
        }
        r.radiance = math::vec4(l.radiance, 0.0f);
        r.cos_inner = l.cos_inner;
        r.cos_outer = l.cos_outer;
        r.kind = l.kind == LightKind::directional ? 0u : l.kind == LightKind::point ? 1u : 2u;
        r.size = l.size;
        lights.push_back(r);
    }

    // Grass blades (ADR 0140): this frame's GrassFrame, in an upload buffer every grass record names (the batches'
    // tiles and entities' own); the ground map's handles are written into it when its pass records (transient
    // textures exist only then).
    const bool cpu_grass = std::ranges::any_of(
        instances, [](const InstanceRecord& i) { return (i.flags & (instance_grass | instance_impostor)) != 0; });
    rhi::BufferHandle grass_buffer;
    if (!photo && (grass || cpu_grass)) {
        grass_buffer = s.upload(std::vector<GrassFrame>(1), sizeof(GrassFrame), "grass frame");
        for (InstanceRecord& i : instances) {
            if ((i.flags & (instance_grass | instance_impostor)) != 0 && grass_buffer.is_valid()) {
                i.grass = s.device->descriptor(grass_buffer);
            }
        }
    }

    // The GPU scene: last frame's records stay on the GPU; only changed ones are
    // uploaded (gpu_scene.hpp).
    const GraphResource instance_data =
        s.gpu_scene->update(graph, *frame.uploads, instances, entities, frame.world.space, gpu_records);
    const rhi::BufferHandle material_buffer = s.upload(materials, sizeof(MaterialRecord), "scene materials");
    const rhi::BufferHandle light_buffer = s.upload(lights, sizeof(LightRecord), "scene lights");
    if (!instance_data.is_valid() || !material_buffer.is_valid() || !light_buffer.is_valid()) {
        return;
    }
    // Scene residency, declared once per frame: every mesh buffer and texture is one read-only group, so a pass that
    // reads the scene declares a handful of accesses instead of thousands (Bistro has about 3,000).
    std::vector<rhi::ResourceRef> mesh_refs;
    mesh_refs.reserve(used_meshes.size() * 7);
    for (const AssetId id : used_meshes) {
        const Impl::GpuMesh& mesh = s.meshes.at(id);
        for (const rhi::BufferHandle b : {mesh.vertices, mesh.indices, mesh.slots, mesh.meshlets, mesh.meshlet_vertices,
                                          mesh.meshlet_triangles, mesh.meshlet_bounds}) {
            mesh_refs.emplace_back(b);
        }
    }
    std::vector<rhi::ResourceRef> texture_refs;
    for (const auto& [id, texture] : s.textures) {
        if (texture.texture.is_valid()) {
            texture_refs.emplace_back(texture.texture);
        }
    }
    const GraphResource mesh_data = graph.import_group(std::move(mesh_refs), "mesh data");
    const GraphResource texture_data = graph.import_group(std::move(texture_refs), "scene textures");
    const GraphResource material_data =
        graph.import(material_buffer, "scene materials", rhi::ResourceState::shader_read);
    const GraphResource light_data = graph.import(light_buffer, "scene lights", rhi::ResourceState::shader_read);
    const auto read_meshes = [mesh_data, instance_data, material_data](PassBuilder& b) {
        b.read(mesh_data);
        b.read(instance_data);
        b.read(material_data);
    };
    const auto read_geometry = [read_meshes, texture_data, light_data](PassBuilder& b) {
        read_meshes(b);
        b.read(texture_data);
        b.read(light_data);
    };
    // What the passes that build grass blades read besides the meshes (ADR 0140): set below when grass is drawn.
    std::function<void(PassBuilder&)> grass_reads;
    std::optional<GraphResource> ground_map;
    std::optional<GraphResource> ground_albedo;
    GrassFrame grass_frame;
    // The batches' records, after the CPU's: written on the GPU before culling reads any.
    if (gpu_records != 0) {
        const rhi::BufferHandle header_buffer = s.upload(headers, sizeof(BatchHeader), "batch headers");
        const rhi::BufferHandle group_buffer = s.upload(group_batch, sizeof(std::uint32_t), "batch groups");
        const rhi::BufferHandle template_buffer = s.upload(templates, sizeof(InstanceRecord), "batch templates");
        if (!header_buffer.is_valid() || !group_buffer.is_valid() || !template_buffer.is_valid()) {
            return;
        }
        const GraphResource header_data = graph.import(header_buffer, "batch headers", rhi::ResourceState::shader_read);
        const GraphResource group_data = graph.import(group_buffer, "batch groups", rhi::ResourceState::shader_read);
        const GraphResource template_data =
            graph.import(template_buffer, "batch templates", rhi::ResourceState::shader_read);
        const GraphResource batch_data = graph.import_group(s.batches.resident(), "instance batches");
        // The ground map for batches that snap (VCH-184): the ground draws near the camera seen from above, depth only.
        BatchExpandParams params{.headers = s.device->descriptor(header_buffer),
                                 .group_batch = s.device->descriptor(group_buffer),
                                 .templates = s.device->descriptor(template_buffer),
                                 .camera = math::vec4(view->position, 0.0f),
                                 .wind = wind_now,
                                 .wind_before = wind_then,
                                 .group_count = static_cast<std::uint32_t>(group_batch.size())};
        if (grass_buffer.is_valid()) {
            params.grass = s.device->descriptor(grass_buffer);
        }
        if (snaps && !ground_draws.empty() && s.ground_pipeline.is_valid()) {
            const GroundMapFit fit = fit_ground_map(view->position, view->up, frame.world.space.origin);
            const math::vec3 up = fit.up;
            const math::vec3 e1 = fit.e1;
            const math::vec3 e2 = fit.e2;
            const math::vec3 center = fit.center;
            const float top = math::dot(center, up) + ground_above_m;
            math::mat4 m(0.0f);  // column-major: m[column][row]
            for (int c = 0; c < 3; ++c) {
                m[c][0] = e1[c] / ground_half_m;
                m[c][1] = e2[c] / ground_half_m;
                m[c][2] = up[c] / ground_range_m;
            }
            m[3][0] = -math::dot(center, e1) / ground_half_m;
            m[3][1] = -math::dot(center, e2) / ground_half_m;
            m[3][2] = 1.0f - top / ground_range_m;
            m[3][3] = 1.0f;
            const bool with_albedo = grass && grass_buffer.is_valid() && s.ground_albedo_pipeline.is_valid();
            Impl::GroundCache& cache = s.ground_cache;
            if (!cache.map.is_valid()) {
                auto t = s.device->create_texture({ground_map_size, ground_map_size, rhi::Format::depth32_float,
                                                   rhi::TextureUsage::depth_target | rhi::TextureUsage::sampled,
                                                   "ground map"});
                auto a = s.device->create_texture({ground_albedo_size, ground_albedo_size, rhi::Format::rgba8_unorm,
                                                   rhi::TextureUsage::color_target | rhi::TextureUsage::sampled,
                                                   "ground albedo"});
                if (!t || !a) {
                    log::error("render", !t ? t.error() : a.error());
                    return;
                }
                cache.map = *t;
                cache.albedo = *a;
            }
            // Kept: the same map over the same ground, nothing the CPU draws changed over it.
            const RenderSpace& space_now = frame.world.space;
            bool keep = cache.valid && !s.ground_every_frame && cache.center == center && cache.up == up &&
                        cache.e1 == e1 && cache.space == space_now.frame && cache.origin == space_now.origin &&
                        cache.draws == ground_draws && cache.with_albedo == with_albedo &&
                        !s.gpu_scene->changed_all() && materials.size() == s.last_materials.size() &&
                        (materials.empty() || std::memcmp(materials.data(), s.last_materials.data(),
                                                          materials.size() * sizeof(MaterialRecord)) == 0);
            for (const math::vec4& sphere : s.gpu_scene->changed()) {
                const math::vec3 d = math::vec3(sphere) - center;
                const float reach = 1.415f * ground_half_m + sphere.w;
                keep = keep && (std::abs(math::dot(d, e1)) > reach || std::abs(math::dot(d, e2)) > reach);
            }
            cache.valid = true;
            cache.with_albedo = with_albedo;
            cache.center = center;
            cache.up = up;
            cache.e1 = e1;
            cache.space = space_now.frame;
            cache.origin = space_now.origin;
            cache.draws = ground_draws;
            const GraphResource map =
                graph.import(cache.map, "ground map",
                             cache.map_written ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined,
                             rhi::ResourceState::shader_read);
            cache.map_written = true;
            math::mat4 up_row(0.0f);  // VisibilityParams::previous_view_projection's first row in the shader: up
            up_row[0][0] = up.x;
            up_row[1][0] = up.y;
            up_row[2][0] = up.z;
            if (!keep) {
                graph.add_graphics_pass(
                    "ground map",
                    [&](PassBuilder& b) {
                        b.depth_target(map, rhi::LoadOp::clear, 0.0f);
                        read_meshes(b);
                    },
                    [m, instance_data, draws = ground_draws, pipeline = s.ground_pipeline](PassContext& ctx) {
                        VisibilityParams p;
                        p.view_projection = m;
                        p.instances = ctx.device.descriptor(ctx.buffer(instance_data));
                        ctx.cmd.set_pipeline(pipeline);
                        for (const auto& [record, indices] : draws) {
                            p.list_offset = record;
                            ctx.cmd.set_parameters(p);
                            ctx.cmd.draw(indices);
                        }
                    });
            }
            // With grass, the ground's albedo too (ADR 0140): blades take it at their roots and fade into it far
            // away. The terrain material evaluated per texel: at half the depth map's resolution (1 m), which is all
            // a root's tint and a far blade's color need.
            std::optional<GraphResource> albedo;
            if (with_albedo) {
                const GraphResource color =
                    graph.import(cache.albedo, "ground albedo",
                                 cache.albedo_written ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined,
                                 rhi::ResourceState::shader_read);
                keep = keep && cache.albedo_written;
                cache.albedo_written = true;
                if (!keep) {
                    const GraphResource depth =
                        graph.create_texture({ground_albedo_size, ground_albedo_size, rhi::Format::depth32_float,
                                              rhi::TextureUsage::depth_target, "ground albedo depth"});
                    graph.add_graphics_pass(
                        "ground albedo",
                        [&](PassBuilder& b) {
                            b.color_target(color, rhi::LoadOp::clear, {0.0f, 0.0f, 0.0f, 0.0f});
                            b.depth_target(depth, rhi::LoadOp::clear, 0.0f);
                            read_geometry(b);
                        },
                        [m, up_row, instance_data, material_data, draws = ground_draws,
                         pipeline = s.ground_albedo_pipeline](PassContext& ctx) {
                            VisibilityParams p;
                            p.view_projection = m;
                            p.previous_view_projection = up_row;
                            p.jitter = {2.0f * ground_half_m / static_cast<float>(ground_albedo_size), 0.0f};
                            p.instances = ctx.device.descriptor(ctx.buffer(instance_data));
                            p.materials = ctx.device.descriptor(ctx.buffer(material_data));
                            ctx.cmd.set_pipeline(pipeline);
                            for (const auto& [record, indices] : draws) {
                                p.list_offset = record;
                                ctx.cmd.set_parameters(p);
                                ctx.cmd.draw(indices);
                            }
                        });
                }
                albedo = color;
            }
            ground_map = map;
            ground_albedo = albedo;
            grass_frame.ground_center = math::vec4(center, ground_half_m);
            grass_frame.ground_up = math::vec4(up, top);
            grass_frame.ground_e1 = math::vec4(e1, ground_range_m);
            grass_frame.ground_e2 = math::vec4(e2, albedo ? 2.0f : 1.0f);
            params.ground_sampler = s.device->descriptor(s.linear_clamp);
            params.ground_center = math::vec4(center, ground_half_m);
            params.ground_up = math::vec4(up, top);
            params.ground_e1 = math::vec4(e1, ground_range_m);
            params.ground_e2 = math::vec4(e2, 1.0f);
        }
        s.batches.record(
            graph, instance_data,
            [=](PassBuilder& b) {
                b.read(header_data);
                b.read(group_data);
                b.read(template_data);
                b.read(batch_data);
                if (ground_map) {
                    b.read(*ground_map);
                }
            },
            params, ground_map);
    }
    if (grass_buffer.is_valid()) {
        if (!ground_map) {
            const GroundMapFit fit = fit_ground_map(view->position, view->up, frame.world.space.origin);
            grass_frame.ground_up = math::vec4(fit.up, 0.0f);
            grass_frame.ground_e1 = math::vec4(fit.e1, 0.0f);
            grass_frame.ground_e2 = math::vec4(fit.e2, 0.0f);
        }
        grass_frame.camera = math::vec4(view->position, 0.0f);
        grass_frame.wind = wind_now;
        grass_frame.wind_before = wind_then;
        const math::dvec3 origin = frame.world.space.origin;
        const auto wrap = [](double x) {
            return x - grass_world_period_m * std::floor(x / grass_world_period_m);
        };
        grass_frame.world = math::vec4(static_cast<float>(wrap(origin.x)), static_cast<float>(wrap(origin.y)),
                                       static_cast<float>(wrap(origin.z)), 1.0f);
        grass_frame.sampler = s.device->descriptor(s.linear_clamp);
        // The ground map and its albedo are kept textures (GroundCache): their handles are known now.
        grass_frame.ground = ground_map ? s.device->descriptor(s.ground_cache.map)
                                        : s.device->null_descriptor(rhi::DescriptorKind::texture);
        grass_frame.albedo = ground_albedo ? s.device->descriptor(s.ground_cache.albedo)
                                           : s.device->null_descriptor(rhi::DescriptorKind::texture);
        grass_frame.trample = s.device->null_descriptor(rhi::DescriptorKind::texture);
        // The trample map: bodies pressing the grass, recovering with the scene's time.
        const double now = frame.world.wind.time_s;
        const float dt = s.grass_time_s >= 0.0 ? static_cast<float>(now - s.grass_time_s) : 0.0f;
        s.grass_time_s = now;
        const std::vector<math::vec4> bodies = GrassTrample::pack(frame.world.grass_bodies);
        const rhi::BufferHandle body_buffer = s.upload(bodies, sizeof(math::vec4), "grass bodies");
        const std::optional<GraphResource> trample =
            body_buffer.is_valid()
                ? s.trample.record(graph, grass_frame, body_buffer, static_cast<std::uint32_t>(bodies.size() / 2),
                                   view->position, math::vec3(grass_frame.ground_up), origin, dt, ground_map,
                                   s.linear_clamp)
                : std::nullopt;
        if (auto* f = static_cast<GrassFrame*>(s.device->map(grass_buffer)); f != nullptr) {
            *f = grass_frame;
        }
        const GraphResource grass_data = graph.import(grass_buffer, "grass frame", rhi::ResourceState::shader_read);
        grass_reads = [grass_data, ground_map, ground_albedo, trample](PassBuilder& b) {
            b.read(grass_data);
            for (const std::optional<GraphResource>& r : {ground_map, ground_albedo, trample}) {
                if (r) {
                    b.read(*r);
                }
            }
        };
    }

    // Impostor bakes (ADR 0149): each model drawn into its atlas (impostor_frames^2 frames, one draw instance each) at
    // impostor_bake_scale times the atlas's resolution, copied out and read back; impostor_atlas() makes the mips on
    // the render thread when both targets arrive, and the module that asked takes them from the bake's state.
    for (const auto& [bake, record] : bakes) {
        constexpr std::uint32_t size = impostor_frames * impostor_frame_texels * impostor_bake_scale;
        constexpr std::uint64_t bytes = std::uint64_t{size} * size * 4;
        std::array<rhi::BufferHandle, 2> copies;
        bool ok = true;
        for (rhi::BufferHandle& copy : copies) {
            auto b = s.device->create_buffer({.size = bytes,
                                              .usage = rhi::BufferUsage::copy_src | rhi::BufferUsage::copy_dst,
                                              .debug_name = "impostor bake copy"});
            if (!b) {
                s.report("impostor bake", b.error());
                ok = false;
                break;
            }
            copy = *b;
            s.frame_buffers.push_back(copy);
        }
        if (!ok) {
            break;
        }
        const rhi::TextureUsage usage = rhi::TextureUsage::color_target | rhi::TextureUsage::copy_src;
        const GraphResource albedo =
            graph.create_texture({size, size, rhi::Format::rgba8_unorm, usage, "impostor bake albedo"});
        const GraphResource normal =
            graph.create_texture({size, size, rhi::Format::rgba8_unorm, usage, "impostor bake normal"});
        const GraphResource depth = graph.create_texture(
            {size, size, rhi::Format::depth32_float, rhi::TextureUsage::depth_target, "impostor bake depth"});
        const std::uint32_t indices = static_cast<std::uint32_t>(s.mesh(bake->mesh)->source->indices.size());
        math::mat4 sphere(0.0f);  // VisibilityParams::view_projection's first row in the shader: the sphere
        for (int c = 0; c < 4; ++c) {
            sphere[c][0] = bake->sphere[c];
        }
        graph.add_graphics_pass(
            "impostor bake",
            [&](PassBuilder& b) {
                b.color_target(albedo, rhi::LoadOp::clear, {0.0f, 0.0f, 0.0f, 0.0f});
                b.color_target(normal, rhi::LoadOp::clear, {0.5f, 1.0f, 0.5f, 0.0f});
                b.depth_target(depth, rhi::LoadOp::clear, 0.0f);
                read_geometry(b);
            },
            [sphere, record, indices, instance_data, material_data, pipeline = s.impostor_pipeline](PassContext& ctx) {
                VisibilityParams p;
                p.view_projection = sphere;
                p.jitter = {static_cast<float>(impostor_frame_texels * impostor_bake_scale), 0.0f};
                p.gradient_scale = 1.0f;
                p.list_offset = record;
                p.instances = ctx.device.descriptor(ctx.buffer(instance_data));
                p.materials = ctx.device.descriptor(ctx.buffer(material_data));
                ctx.cmd.set_pipeline(pipeline);
                ctx.cmd.set_parameters(p);
                ctx.cmd.draw(indices, impostor_frames * impostor_frames);
            });
        const GraphResource albedo_copy =
            graph.import(copies[0], "impostor albedo copy", rhi::ResourceState::undefined);
        const GraphResource normal_copy =
            graph.import(copies[1], "impostor normal copy", rhi::ResourceState::undefined);
        graph.add_transfer_pass(
            "impostor bake copy",
            [&](PassBuilder& b) {
                b.read(albedo, rhi::ResourceState::copy_src);
                b.read(normal, rhi::ResourceState::copy_src);
                b.write(albedo_copy, rhi::ResourceState::copy_dst);
                b.write(normal_copy, rhi::ResourceState::copy_dst);
            },
            [albedo, normal, albedo_copy, normal_copy](PassContext& ctx) {
                ctx.cmd.copy_texture_to_buffer(ctx.texture(albedo), ctx.buffer(albedo_copy));
                ctx.cmd.copy_texture_to_buffer(ctx.texture(normal), ctx.buffer(normal_copy));
            });
        struct Arrived {
            std::vector<std::byte> albedo, normal;
            std::uint32_t count = 0;
            bool failed = false;
        };
        auto arrived = std::make_shared<Arrived>();
        std::shared_ptr<ImpostorBakeState> state = bake->state;
        const auto deliver = [arrived, state](bool is_albedo) {
            return [arrived, state, is_albedo](Result<ReadbackData> data) {
                if (!data) {
                    arrived->failed = true;
                } else {
                    (is_albedo ? arrived->albedo : arrived->normal) = std::move(data->bytes);
                }
                if (++arrived->count < 2) {
                    return;
                }
                if (arrived->failed) {
                    state->finish(make_error(ErrorCode::render_readback_dropped, "an impostor bake's frame was dropped",
                                             "It is asked again by the module."));
                    return;
                }
                state->finish(impostor_atlas(arrived->albedo, arrived->normal));
            };
        };
        frame.readbacks->read(graph, albedo_copy, bytes, deliver(true), "impostor albedo readback");
        frame.readbacks->read(graph, normal_copy, bytes, deliver(false), "impostor normal readback");
        bake->state->set_submitted();
    }

    // The sky (ADR 0038): its LUTs for this view. A lit scene without one is dark
    // wherever lights do not reach.
    const ResolvedSky& resolved_sky = frame.world.sky;
    if (!s.warned_no_sky && !frame.world.lights.empty() &&
        (resolved_sky.mode == SkyMode::none ||
         (resolved_sky.mode == SkyMode::constant && resolved_sky.settings.color == math::vec3(0.0f)))) {
        log::warn("render",
                  "the scene has lights but no sky (Sky.mode = none): "
                  "whatever they do not reach directly "
                  "renders black. Leave Sky out for the physical sky, or "
                  "set a constant one.");
        s.warned_no_sky = true;
    }
    // The clouds' shadow map first: the sky's frame tells the shading where it is (docs/specs/clouds/spec.md).
    std::optional<GraphResource> cloud_shadow;
    const CloudShadowInfo clouds =
        photo ? CloudShadowInfo{} : s.clouds.record_shadow(graph, frame, *view, cloud_shadow);
    SkyResources sky = s.atmosphere.record(graph, resolved_sky, *view, clouds.active ? &clouds : nullptr,
                                           clouds.active ? cloud_shadow : std::nullopt, &frame.world);
    if (!sky.read) {
        return;
    }
    if (cloud_shadow) {
        sky.read = [read = sky.read, shadow = *cloud_shadow](PassBuilder& b) {
            read(b);
            b.read(shadow);
        };
    }

    if (!photo) {
        // ---- the real-time renderer (ADR 0093).
        // Nothing moved, came, went or changed its material since the frame before: cached shadow cascades hold.
        const bool materials_same = materials.size() == s.last_materials.size() &&
                                    (materials.empty() || std::memcmp(materials.data(), s.last_materials.data(),
                                                                      materials.size() * sizeof(MaterialRecord)) == 0);
        const bool still = s.gpu_scene->still() && materials_same;
        s.last_materials = materials;
        // What changed for the far cascades: the CPU's records (GpuScene::changed) and every batch that came, went or
        // changed its header (without its motion and where its records go in the scene, which move when others come).
        s.far_changed.assign(s.gpu_scene->changed().begin(), s.gpu_scene->changed().end());
        std::unordered_map<std::uint64_t, std::pair<std::uint64_t, math::vec4>> batches_now;
        std::unordered_map<std::uint64_t, std::uint64_t> key_uses;  // batches that share a key: told apart by order
        for (std::size_t i = 0; i < headers.size() && i < header_spheres.size(); ++i) {
            BatchHeader h = headers[i];
            h.previous = {};
            h.record_base = 0;
            h.first_group = 0;
            std::uint64_t key = 0xCBF29CE484222325ULL;  // FNV-1a over the header's bytes
            for (const std::byte byte : std::as_bytes(std::span(&h, 1))) {
                key = (key ^ static_cast<std::uint8_t>(byte)) * 0x100000001B3ULL;
            }
            const auto& [shared_key, sphere] = header_spheres[i];
            const std::uint64_t batch_key = hash(shared_key, key_uses[shared_key]++);
            batches_now[batch_key] = {key, sphere};
            const auto before = s.last_batches.find(batch_key);
            if (before == s.last_batches.end() || before->second.first != key) {
                s.far_changed.push_back(sphere);
                if (before != s.last_batches.end()) {
                    s.far_changed.push_back(before->second.second);
                }
            }
        }
        for (const auto& [batch_key, state] : s.last_batches) {
            if (!batches_now.contains(batch_key)) {
                s.far_changed.push_back(state.second);  // gone
            }
        }
        s.last_batches = std::move(batches_now);
        const bool batches_same = materials_same;
        const auto with_grass = [&grass_reads](std::function<void(PassBuilder&)> reads) {
            if (!grass_reads) {
                return reads;
            }
            return std::function<void(PassBuilder&)>([reads, extra = grass_reads](PassBuilder& b) {
                reads(b);
                extra(b);
            });
        };
        RealtimeScene realtime{.read_meshes = with_grass(read_meshes),
                               .read_geometry = with_grass(read_geometry),
                               .instances = instance_data,
                               .instance_count = static_cast<std::uint32_t>(instances.size()) + gpu_records,
                               .task_count = task_count,
                               .list_capacity = list_capacity,
                               .materials = material_buffer,
                               .lights = light_buffer,
                               .light_count = static_cast<std::uint32_t>(lights.size()),
                               .sky = sky.frame,
                               .read_sky = sky.read,
                               .still = still,
                               .changed = s.far_changed,
                               .changed_all = s.gpu_scene->changed_all(),
                               .batches_same = batches_same,
                               .blends = blends};
        if (clouds.active) {
            realtime.composite_sky = [&s, sky](RenderGraph& g, GraphResource radiance, GraphResource depth,
                                               GraphResource motion, std::optional<GraphResource> exposure) {
                return s.clouds.record_composite(g, {.image = radiance,
                                                     .depth = depth,
                                                     .motion = motion,
                                                     .exposure_state = exposure,
                                                     .sky = sky.frame,
                                                     .read_sky = sky.read});
            };
            realtime.after_backdrop = [&s](RenderGraph& g, GraphResource image, std::uint32_t width,
                                           std::uint32_t height) {
                s.clouds.record_aurora_share(g, image, width, height);
            };
        }
        s.realtime.record(graph, frame, *view, realtime);
        return;
    }

    // ---- photo mode (ADR 0041): BLASes, the TLAS, emissive triangles as lights, then the path tracer.
    for (const AssetId id : used_meshes) {
        if (!s.ensure_blas(s.meshes.at(id))) {
            return;
        }
    }
    if (s.tlas_meshes != used_meshes || s.tlas_capacity < instances.size()) {
        s.destroy_if(s.tlas);
        std::vector<rhi::AccelHandle> blases;
        for (const AssetId id : used_meshes) {
            blases.push_back(s.meshes.at(id).blas);
        }
        s.tlas_capacity = std::max<std::uint32_t>(16, static_cast<std::uint32_t>(instances.size()) * 2);
        auto tlas =
            s.device->create_tlas({.max_instances = s.tlas_capacity, .blases = blases, .debug_name = "scene TLAS"});
        if (!tlas) {
            s.report("tlas", tlas.error());
            return;
        }
        s.tlas = *tlas;
        s.tlas_meshes = used_meshes;
        s.tlas_built = false;
    }
    std::vector<rhi::TlasInstance> tlas_instances;
    for (std::size_t i = 0; i < draws.size(); ++i) {
        const InstanceRecord& inst = instances[i];
        rhi::TlasInstance t;
        t.blas_index =
            static_cast<std::uint32_t>(std::ranges::find(s.tlas_meshes, draws[i]->mesh) - s.tlas_meshes.begin());
        t.mask = (inst.flags & instance_has_alpha) != 0 ? instance_mask_alpha : instance_mask_opaque;
        if (inst.dissolve < 0.0f) {
            t.mask = 0;  // a disappearing LOD: its replacement is drawn whole (MeshDraw::dissolve)
        }
        t.opaque = (inst.flags & instance_has_alpha) == 0;  // alpha-tested: candidates for visibility rays
        for (std::size_t r = 0; r < 3; ++r) {
            t.transform.at(r) = {inst.object_to_world.at(r).x, inst.object_to_world.at(r).y,
                                 inst.object_to_world.at(r).z, inst.object_to_world.at(r).w};
        }
        tlas_instances.push_back(t);
    }

    // Every triangle whose material emits is a light.
    std::vector<EmissiveTriangle> emitters;
    float total = 0.0f;
    for (std::size_t i = 0; i < instances.size(); ++i) {
        const MeshAsset& mesh = *s.meshes.at(draws[i]->mesh).source;
        for (std::size_t t = 0; t < mesh.triangle_slots.size(); ++t) {
            const MaterialRecord& m = materials[instances[i].material_base + mesh.triangle_slots[t]];
            if ((m.flags & emissive) == 0) {
                continue;
            }
            const auto world = [&](std::size_t corner) {
                const auto& p = mesh.vertices[mesh.indices[t * 3 + corner]].position;
                return math::vec3(draws[i]->world * math::vec4(p[0], p[1], p[2], 1.0f));
            };
            const std::array<math::vec3, 3> corners{world(0), world(1), world(2)};
            const float area = 0.5f * math::length(math::cross(corners[1] - corners[0], corners[2] - corners[0]));
            total += area * m.emissive_weight;
            emitters.push_back({static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(t), total, 0.0f,
                                math::vec4(corners[0], m.emissive_weight),
                                math::vec4(corners[1], (m.flags & double_sided) != 0 ? 1.0f : 0.0f),
                                math::vec4(corners[2], 0.0f)});
        }
    }
    for (EmissiveTriangle& e : emitters) {
        e.cdf /= total;
    }
    const rhi::BufferHandle emissive_buffer = s.upload(emitters, sizeof(EmissiveTriangle), "scene emitters");
    if (!emissive_buffer.is_valid()) {
        return;
    }
    const GraphResource emissive_data =
        graph.import(emissive_buffer, "scene emitters", rhi::ResourceState::shader_read);

    // Restart the accumulation when anything it depends on changed.
    const auto [width, height] = std::pair{frame.width, frame.height};
    if (!s.accumulation.is_valid() || s.width != width || s.height != height) {
        s.destroy_if(s.accumulation);
        auto texture = s.device->create_texture({width, height, rhi::Format::rgba32_float,
                                                 rhi::TextureUsage::storage | rhi::TextureUsage::sampled,
                                                 "path tracer accumulation"});
        if (!texture) {
            s.report("accumulation", texture.error());
            return;
        }
        s.accumulation = *texture;
        s.width = width;
        s.height = height;
        s.accumulation_written = false;
        s.reset = true;
    }
    Fnv64 hash;
    hash.add(&view->view_projection, sizeof(math::mat4));
    // Not samples_per_frame: it sets the pace, not the image (MCP photo_mode changes it mid-accumulation).
    hash.add(&settings.max_bounces, sizeof(settings.max_bounces));
    hash.add(&resolved_sky.mode, sizeof(resolved_sky.mode));
    hash.add(&resolved_sky.settings, sizeof(resolved_sky.settings));
    hash.add(&resolved_sky.sun_direction, sizeof(resolved_sky.sun_direction));
    hash.add(&resolved_sky.sun_illuminance_top, sizeof(resolved_sky.sun_illuminance_top));
    hash.add(&view->exposure, sizeof(float));
    hash.add_all(materials);
    hash.add_all(lights);
    for (const InstanceRecord& inst : instances) {
        hash.add(&inst.object_to_world, sizeof(inst.object_to_world));
        hash.add(&inst.material_base, sizeof(std::uint32_t));
    }
    for (const AssetId id : used_meshes) {
        hash.add(&id, sizeof(id));
        const MeshAsset* source = s.meshes.at(id).source;
        hash.add(&source, sizeof(source));  // a reload swaps the data
    }
    if (hash.h != s.scene_hash || s.reset) {
        s.scene_hash = hash.h;
        s.samples = 0;
        s.reset = false;
    }

    std::vector<GraphResource> blases;
    std::vector<rhi::AccelHandle> to_build;
    for (const AssetId id : used_meshes) {
        Impl::GpuMesh& mesh = s.meshes.at(id);
        blases.push_back(graph.import(mesh.blas, "mesh BLAS",
                                      mesh.built ? rhi::ResourceState::accel_read : rhi::ResourceState::undefined));
        if (!mesh.built) {
            to_build.push_back(mesh.blas);
            mesh.built = true;
        }
    }
    if (!to_build.empty()) {
        graph.add_transfer_pass(
            "scene: build BLASes",
            [&](PassBuilder& b) {
                b.read(mesh_data);
                for (std::size_t i = 0; i < used_meshes.size(); ++i) {
                    if (std::ranges::find(to_build, s.meshes.at(used_meshes[i]).blas) != to_build.end()) {
                        b.write(blases[i], rhi::ResourceState::accel_build);
                    }
                }
            },
            [to_build](PassContext& ctx) {
                for (const rhi::AccelHandle blas : to_build) {
                    ctx.cmd.build_blas(blas);
                }
            });
    }
    const GraphResource tlas = graph.import(
        s.tlas, "scene TLAS", s.tlas_built ? rhi::ResourceState::accel_read : rhi::ResourceState::undefined);
    s.tlas_built = true;
    graph.add_transfer_pass(
        "scene: build TLAS",
        [&](PassBuilder& b) {
            for (const GraphResource& r : blases) {
                b.read(r, rhi::ResourceState::accel_read);
            }
            b.write(tlas, rhi::ResourceState::accel_build);
        },
        [tlas_handle = s.tlas, tlas_instances](PassContext& ctx) { ctx.cmd.build_tlas(tlas_handle, tlas_instances); });

    const GraphResource accumulation =
        graph.import(s.accumulation, "path tracer accumulation",
                     s.accumulation_written ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined);
    s.accumulation_written = true;
    // The counters: this slot's last frame has completed (begin_frame waited for it), so its readback is ready.
    const rhi::FrameInfo info = s.device->current_frame();
    Impl::Readback& slot = s.readbacks.at(info.slot % s.readbacks.size());
    s.check(slot);
    const GraphResource diagnostics =
        graph.import(s.diagnostics, "path tracer diagnostics",
                     s.diagnostics_written ? rhi::ResourceState::copy_src : rhi::ResourceState::undefined);
    s.diagnostics_written = true;

    PathTraceParams params{};
    params.inverse_view_projection = view->inverse_view_projection;
    params.camera_position_exposure = math::vec4(view->position, view->exposure);
    params.sky_bounces = math::vec4(0.0f, 0.0f, 0.0f, static_cast<float>(settings.max_bounces));
    params.sky = s.device->descriptor(sky.frame);
    params.scene_flags = scene_flags;
    params.size = {width, height};
    params.sample_index = static_cast<std::uint32_t>(s.samples);
    params.samples_per_frame = std::max(1u, settings.samples_per_frame);
    params.light_count = static_cast<std::uint32_t>(lights.size());
    params.emissive_count = static_cast<std::uint32_t>(emitters.size());
    params.emissive_total_weight = total;
    s.samples += params.samples_per_frame;

    graph.add_compute_pass(
        "path tracer",
        [&](PassBuilder& b) {
            sky.read(b);
            b.read(tlas, rhi::ResourceState::accel_read);
            for (const GraphResource& r : blases) {
                b.read(r, rhi::ResourceState::accel_read);
            }
            read_geometry(b);
            b.read(emissive_data);
            b.write(accumulation, rhi::ResourceState::shader_write);
            b.write(diagnostics, rhi::ResourceState::shader_write);
        },
        [params, pipeline = s.pipeline, tlas, accumulation, instance_data, material_buffer, light_buffer,
         emissive_buffer, diagnostics](PassContext& ctx) mutable {
            params.diagnostics = ctx.device.descriptor(ctx.buffer(diagnostics), rhi::View::storage);
            params.accumulation = ctx.device.descriptor(ctx.texture(accumulation), rhi::View::storage);
            params.scene = ctx.device.descriptor(ctx.accel(tlas));
            params.instances = ctx.device.descriptor(ctx.buffer(instance_data));
            params.materials = ctx.device.descriptor(material_buffer);
            params.lights = ctx.device.descriptor(light_buffer);
            params.emissive = ctx.device.descriptor(emissive_buffer);
            ctx.cmd.set_pipeline(pipeline);
            ctx.cmd.set_parameters(params);
            ctx.cmd.dispatch((params.size[0] + 7) / 8, (params.size[1] + 7) / 8);
        });

    // The accumulation is the image: exposure and AgX turn it into scene_color (ADR 0037).
    DisplayParams display{};
    display.size = {width, height};
    display.input_size = {width, height};
    display.exposure = view->exposure;
    display.tonemap = 1;
    graph.add_compute_pass(
        "display",
        [&](PassBuilder& b) {
            b.read(accumulation);
            b.write(frame.scene_color, rhi::ResourceState::shader_write);
        },
        [display, pipeline = s.display_pipeline, accumulation, color = frame.scene_color](PassContext& ctx) mutable {
            display.radiance = ctx.device.descriptor(ctx.texture(accumulation));
            display.output = ctx.device.descriptor(ctx.texture(color), rhi::View::storage);
            ctx.cmd.set_pipeline(pipeline);
            ctx.cmd.set_parameters(display);
            ctx.cmd.dispatch((display.size[0] + 7) / 8, (display.size[1] + 7) / 8);
        });

    const GraphResource readback =
        graph.import(slot.buffer, "path tracer diagnostics readback", rhi::ResourceState::undefined);
    graph.add_transfer_pass(
        "path tracer diagnostics",
        [&](PassBuilder& b) {
            b.read(diagnostics, rhi::ResourceState::copy_src);
            b.write(readback, rhi::ResourceState::copy_dst);
        },
        [diagnostics, readback](PassContext& ctx) {
            ctx.cmd.copy_buffer(ctx.buffer(diagnostics), ctx.buffer(readback), 4 * sizeof(std::uint32_t));
        });
    slot.frame = info.index;
    slot.samples = s.samples;
}

GroundMapFit fit_ground_map(const math::vec3& position, const math::vec3& up, const math::dvec3& origin) {
    GroundMapFit fit;
    fit.up = math::normalize(up);
    fit.e1 = math::normalize(
        math::cross(std::abs(fit.up.y) < 0.9f ? math::vec3(0.0f, 1.0f, 0.0f) : math::vec3(1.0f, 0.0f, 0.0f), fit.up));
    fit.e2 = math::cross(fit.up, fit.e1);
    // Whole texels of a grid through an anchor at the render origin rounded to 256 m, in double (render space moves
    // by 64 m cells), as the shadow cascades' grid (ADR 0129). Centered on the camera itself, the grid slid under the
    // ground with every move, each clump's bilinear height changed by millimeters to centimeters every frame and the
    // carpet crawled while the camera moved (ADR 0133).
    const double texel = 2.0 * static_cast<double>(ground_map_half_m) / ground_map_texels;
    const math::dvec3 anchor = math::floor(origin / 256.0 + 0.5) * 256.0;
    const math::dvec3 absolute = (origin - anchor) + math::dvec3(position);
    const auto snap = [&](const math::vec3& axis) {
        const double u = math::dot(absolute, math::dvec3(axis));
        return static_cast<float>(std::floor(u / texel + 0.5) * texel - u);
    };
    fit.center = position + fit.e1 * snap(fit.e1) + fit.e2 * snap(fit.e2);
    return fit;
}

}  // namespace veach::render
