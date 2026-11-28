// The ocean's GPU side (veach/render/ocean.hpp, shaders/ocean.slang).

#include <veach/render/ocean.hpp>

#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/render/upload.hpp>

#include "veach_render_shaders.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace veach::render {

namespace {

constexpr std::uint32_t rings = 256;
constexpr std::uint32_t segments = 192;
constexpr std::uint32_t max_sea_cells = 32;
constexpr std::uint32_t auto_exposure_flag = 1u;
constexpr std::array<double, 2> band_size_m{500.0, 85.0};

constexpr std::uint32_t band_side(std::uint32_t b) {
    return static_cast<std::uint32_t>(2 * ocean_band_radius.at(b) + 1);
}
constexpr std::uint32_t wave_count = ocean_max_slots * (band_side(0) * band_side(0) + band_side(1) * band_side(1));
constexpr std::uint32_t row_count =
    ocean_max_slots * 2u * (band_side(0) * ocean_band_grid[0] + band_side(1) * ocean_band_grid[1]);
constexpr std::uint32_t grid_count =
    ocean_max_slots * 2u * (ocean_band_grid[0] * ocean_band_grid[0] + ocean_band_grid[1] * ocean_band_grid[1]);

/// Mirrors OceanFace in shaders/ocean.slang.
struct OceanFaceGpu {
    math::vec4 normal{0.0f};
    math::vec4 s{0.0f};
    math::vec4 t{0.0f};
    math::vec4 camera{0.0f};
    math::vec4 chart{0.0f};
};
static_assert(sizeof(OceanFaceGpu) == 80);

/// Mirrors OceanConstants in shaders/ocean.slang (a StructuredBuffer element: 16-byte members only).
struct OceanConstants {
    math::mat4 view_projection{1.0f};
    math::mat4 previous_view_projection{1.0f};
    std::array<math::vec4, 3> render_from_body{};
    math::vec4 footpoint{0.0f};
    math::vec4 camera_direction{0.0f};
    math::vec4 ring_e1{0.0f};
    math::vec4 ring_e2{0.0f};
    math::vec4 camera_position{0.0f};
    math::vec4 time{0.0f};
    math::vec4 bands{0.0f};
    std::array<std::uint32_t, 4> counts{};
    std::array<std::uint32_t, 4> grid{};
    std::array<std::uint32_t, 8> slot_face{};
    std::array<math::vec4, ocean_max_raisers> raisers{};
    std::array<OceanFaceGpu, 6> faces{};
    math::vec4 color{0.0f};
    math::vec4 viewport{0.0f};
};
static_assert(sizeof(OceanConstants) == 928);
static_assert(offsetof(OceanConstants, counts) == 288);
static_assert(offsetof(OceanConstants, faces) == 416);

/// Mirrors OceanParams in shaders/ocean.slang.
struct OceanParams {
    rhi::DescriptorHandle constants;
    rhi::DescriptorHandle waves;
    rhi::DescriptorHandle weights;
    rhi::DescriptorHandle mask;
    rhi::DescriptorHandle rows;
    rhi::DescriptorHandle grids_out;
    rhi::DescriptorHandle grids;
    rhi::DescriptorHandle probes;
    rhi::DescriptorHandle probe_out;
    rhi::DescriptorHandle sky;
    rhi::DescriptorHandle lights;
    rhi::DescriptorHandle shadows;
    rhi::DescriptorHandle exposure_state;
    std::uint32_t band = 0;
    std::uint32_t flags = 0;
    std::uint32_t light_count = 0;
    std::uint32_t surface_id = 0;
};
static_assert(rhi::parameters_match<OceanParams>(
    veach_render_shaders::layout::ocean,
    {VEACH_PARAM(OceanParams, constants), VEACH_PARAM(OceanParams, waves), VEACH_PARAM(OceanParams, weights),
     VEACH_PARAM(OceanParams, mask), VEACH_PARAM(OceanParams, rows), VEACH_PARAM(OceanParams, grids_out),
     VEACH_PARAM(OceanParams, grids), VEACH_PARAM(OceanParams, probes), VEACH_PARAM(OceanParams, probe_out),
     VEACH_PARAM(OceanParams, sky), VEACH_PARAM(OceanParams, lights), VEACH_PARAM(OceanParams, shadows),
     VEACH_PARAM(OceanParams, exposure_state), VEACH_PARAM(OceanParams, band), VEACH_PARAM(OceanParams, flags),
     VEACH_PARAM(OceanParams, light_count), VEACH_PARAM(OceanParams, surface_id)}));

double positive_mod(double x, double m) {
    const double r = std::fmod(x, m);
    return r < 0.0 ? r + m : r;
}

/// The rings' growth g so that r0 (g^i - 1) has its first step `first` and reaches `last` at ring `n` (bisection).
double ring_growth(double first, double last, std::uint32_t n) {
    double lo = 1.0 + 1e-9, hi = 2.0;
    for (int i = 0; i < 80; ++i) {
        const double g = 0.5 * (lo + hi);
        const double reach = first * (std::pow(g, n) - 1.0) / (g - 1.0);
        (reach > last ? hi : lo) = g;
    }
    return 0.5 * (lo + hi);
}

}  // namespace

struct OceanSurface::Impl {
    rhi::Device* device = nullptr;
    rhi::PipelineHandle rows_pipeline;
    rhi::PipelineHandle columns_pipeline;
    rhi::PipelineHandle probe_pipeline;
    rhi::PipelineHandle surface_pipeline;
    std::vector<rhi::BufferHandle> constants;  ///< upload memory, one per frame in flight
    std::vector<rhi::BufferHandle> weights;
    std::vector<rhi::BufferHandle> probe_in;
    rhi::BufferHandle waves;
    rhi::BufferHandle mask;
    rhi::BufferHandle rows;
    rhi::BufferHandle grids;
    rhi::BufferHandle probe_out;
    bool waves_written = false;
    bool mask_written = false;
    bool grids_written = false;
    bool probes_written = false;
    std::vector<std::uint64_t> slot_keys;  ///< what `waves` holds
    std::uint64_t mask_key = 0;
    std::uint32_t mask_cells = 0;
    bool warned_slots = false;

    // This frame's.
    std::uint64_t prepared = UINT64_MAX;  ///< the device frame the resources below are for
    std::optional<GraphResource> constants_resource, weights_resource, mask_resource, waves_resource, grids_resource;
    std::uint32_t slot_count = 0;
    bool drawn = false;

    // Motion: last frame's wave time.
    std::uint64_t last_surface = 0;
    double last_time = 0.0;
    bool has_last = false;

    std::vector<OceanProbe> probes;
    std::int64_t probe_tick = 0;

    ~Impl() {
        if (device == nullptr) {
            return;
        }
        device->wait_idle();
        for (auto* list : {&constants, &weights, &probe_in}) {
            for (const rhi::BufferHandle b : *list) {
                device->destroy(b);
            }
        }
        for (const rhi::BufferHandle b : {waves, mask, rows, grids, probe_out}) {
            if (b.is_valid()) {
                device->destroy(b);
            }
        }
        for (const rhi::PipelineHandle p : {rows_pipeline, columns_pipeline, probe_pipeline, surface_pipeline}) {
            if (p.is_valid()) {
                device->destroy(p);
            }
        }
    }

    Result<> ensure_mask(std::uint32_t cells) {
        if (mask.is_valid() && mask_cells >= cells) {
            return {};
        }
        if (mask.is_valid()) {
            device->wait_idle();
            device->destroy(mask);
        }
        const std::uint64_t n = std::max<std::uint64_t>(6ull * cells * cells, 1);
        auto b = device->create_buffer({.size = n * 4,
                                        .usage = rhi::BufferUsage::storage | rhi::BufferUsage::copy_dst,
                                        .debug_name = "ocean mask",
                                        .stride = 4});
        if (!b) {
            return std::unexpected(b.error());
        }
        mask = *b;
        mask_cells = cells;
        mask_written = false;
        mask_key = 0;
        return {};
    }

    OceanConstants current;  ///< this frame's constants
    std::size_t constants_slot = 0;

    /// Writes this frame's constants, with the view's matrices when the transparent stage gave them.
    void apply_stage(const TransparentStage* stage) {
        if (stage != nullptr) {
            current.view_projection = stage->view_projection;
            current.previous_view_projection = stage->previous_view_projection;
            current.camera_position = math::vec4(stage->view->position, stage->view->exposure);
            current.viewport = {stage->jitter_uv.x, stage->jitter_uv.y, 1.0f / static_cast<float>(stage->width),
                                1.0f / static_cast<float>(stage->height)};
        }
        if (void* mapped = device->map(constants[constants_slot]); mapped != nullptr) {
            std::memcpy(mapped, &current, sizeof(current));
        }
    }

    /// The constants, weights and uploads of this frame, then the waves' grids and the probes. Once per frame.
    void prepare_frame(RenderGraph& graph, const FrameContext& frame, const OceanFrame& ocean,
                       const TransparentStage* stage);
};

OceanSurface::OceanSurface() : impl_(std::make_unique<Impl>()) {}
OceanSurface::~OceanSurface() = default;

const std::vector<OceanProbe>& OceanSurface::probes() const {
    return impl_->probes;
}

std::int64_t OceanSurface::probe_tick() const {
    return impl_->probe_tick;
}

Result<> OceanSurface::prepare(rhi::Device& device) {
    Impl& s = *impl_;
    s.device = &device;
    const rhi::ShaderLibrary& library = veach_render_shaders::ocean();
    for (const auto& [entry, group, out] :
         {std::tuple{"ocean_rows", std::array<std::uint32_t, 3>{64, 1, 1}, &s.rows_pipeline},
          std::tuple{"ocean_columns", std::array<std::uint32_t, 3>{8, 8, 1}, &s.columns_pipeline},
          std::tuple{"ocean_probe", std::array<std::uint32_t, 3>{64, 1, 1}, &s.probe_pipeline}}) {
        auto pipeline = device.create_compute_pipeline({&library, entry, group, entry});
        if (!pipeline) {
            return std::unexpected(pipeline.error());
        }
        *out = *pipeline;
    }
    rhi::GraphicsPipelineDesc surface;
    surface.library = &library;
    surface.vertex_entry = "ocean_vs";
    surface.fragment_entry = "ocean_fs";
    surface.color_formats = {rhi::Format::rgba16_float, rhi::Format::rg16_float, rhi::Format::rg32_uint};
    surface.depth_format = rhi::Format::depth32_float;
    surface.depth_test = true;
    surface.depth_write = true;
    surface.depth_compare = rhi::CompareOp::greater;  // reverse-Z
    surface.cull = rhi::CullMode::none;
    surface.debug_name = "ocean surface";
    auto pipeline = device.create_graphics_pipeline(surface);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    s.surface_pipeline = *pipeline;

    const auto buffer = [&](std::uint64_t size, rhi::BufferUsage usage, rhi::MemoryType memory, std::uint32_t stride,
                            std::string name) -> Result<rhi::BufferHandle> {
        return device.create_buffer(
            {.size = size, .usage = usage, .memory = memory, .debug_name = name, .stride = stride});
    };
    for (std::uint32_t i = 0; i < device.frames_in_flight(); ++i) {
        for (const auto& [list, size, stride, name] :
             {std::tuple{&s.constants, std::uint64_t{sizeof(OceanConstants)}, std::uint32_t{sizeof(OceanConstants)},
                         "ocean constants"},
              std::tuple{&s.weights, std::uint64_t{ocean_max_slots} * max_sea_cells * max_sea_cells * 4, 4u,
                         "ocean weights"},
              std::tuple{&s.probe_in, std::uint64_t{ocean_max_probes} * 16, 16u, "ocean probes"}}) {
            auto b = buffer(size, rhi::BufferUsage::storage, rhi::MemoryType::upload, stride, name);
            if (!b) {
                return std::unexpected(b.error());
            }
            list->push_back(*b);
        }
    }
    constexpr rhi::BufferUsage rw = rhi::BufferUsage::storage;
    for (const auto& [out, size, stride, usage, name] :
         {std::tuple{&s.waves, std::uint64_t{wave_count} * sizeof(OceanWave), std::uint32_t{sizeof(OceanWave)},
                     rw | rhi::BufferUsage::copy_dst, "ocean waves"},
          std::tuple{&s.rows, std::uint64_t{row_count} * 16, 16u, rw, "ocean rows"},
          std::tuple{&s.grids, std::uint64_t{grid_count} * 16, 16u, rw, "ocean grids"},
          std::tuple{&s.probe_out, std::uint64_t{ocean_max_probes} * 32, 16u, rw | rhi::BufferUsage::copy_src,
                     "ocean probe results"}}) {
        auto b = buffer(size, usage, rhi::MemoryType::gpu, stride, name);
        if (!b) {
            return std::unexpected(b.error());
        }
        *out = *b;
    }
    return s.ensure_mask(1);
}

void OceanSurface::Impl::prepare_frame(RenderGraph& graph, const FrameContext& frame, const OceanFrame& ocean,
                                       const TransparentStage* stage) {
    const rhi::FrameInfo info = device->current_frame();
    if (prepared == info.index) {
        return;
    }
    VEACH_ZONE("OceanSurface::prepare_frame");
    prepared = info.index;
    drawn = false;
    const std::size_t slot = info.slot % constants.size();
    const auto import = [&](rhi::BufferHandle b, const char* name, bool& written) {
        const GraphResource r =
            graph.import(b, name, written ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined,
                         rhi::ResourceState::shader_read);
        written = true;
        return r;
    };

    // ---- the slots: at most ocean_max_slots, the heaviest kept.
    std::vector<const OceanFrame::Slot*> slots;
    for (const OceanFrame::Slot& s : ocean.slots) {
        slots.push_back(&s);
    }
    if (slots.size() > ocean_max_slots) {
        if (!warned_slots) {
            log::warn("render", "the ocean has {} sea states in view; the GPU draws the {} heaviest", slots.size(),
                      ocean_max_slots);
            warned_slots = true;
        }
        const auto total = [](const OceanFrame::Slot* s) {
            double w = 0.0;
            for (const float x : s->weights) {
                w += x;
            }
            return w;
        };
        std::stable_sort(slots.begin(), slots.end(), [&](auto* a, auto* b) { return total(a) > total(b); });
        slots.resize(ocean_max_slots);
    }
    slot_count = static_cast<std::uint32_t>(slots.size());
    const std::uint32_t cells = std::clamp(ocean.sea_cells, 1u, max_sea_cells);

    // ---- the waves, when the slots changed.
    std::vector<std::uint64_t> keys;
    for (const auto* s : slots) {
        keys.push_back(s->key);
    }
    waves_resource = import(waves, "ocean waves", waves_written);
    if (keys != slot_keys) {
        slot_keys = keys;
        std::vector<OceanWave> all(wave_count);
        for (std::size_t i = 0; i < slots.size(); ++i) {
            for (std::uint32_t b = 0; b < 2; ++b) {
                const std::vector<OceanWave>& w = slots[i]->waves.at(b);
                const std::uint32_t side = band_side(b);
                const std::size_t base =
                    (b == 0 ? 0u : std::size_t{ocean_max_slots} * band_side(0) * band_side(0)) + i * side * side;
                std::copy_n(w.begin(), std::min<std::size_t>(w.size(), std::size_t{side} * side),
                            all.begin() + static_cast<std::ptrdiff_t>(base));
            }
        }
        const std::uint64_t bytes = all.size() * sizeof(OceanWave);
        auto staging = frame.uploads->allocate(bytes, 16);
        if (!staging) {
            log::error("render", staging.error());
            slot_keys.clear();
        } else {
            std::memcpy(staging->data, all.data(), bytes);
            const GraphResource source =
                graph.import(staging->buffer, "ocean waves upload", rhi::ResourceState::copy_src);
            const GraphResource target = *waves_resource;
            graph.add_transfer_pass(
                "ocean: waves upload",
                [&](PassBuilder& b) {
                    b.read(source, rhi::ResourceState::copy_src);
                    b.write(target, rhi::ResourceState::copy_dst);
                },
                [source, target, offset = staging->offset, bytes](PassContext& ctx) {
                    const std::array<rhi::BufferCopy, 1> region{{{offset, 0, bytes}}};
                    ctx.cmd.copy_buffer_regions(ctx.buffer(source), ctx.buffer(target), region);
                });
        }
    }

    // ---- the mask, when it changed.
    const std::uint32_t mask_n = ocean.mask ? ocean.mask_cells : 0u;
    if (auto ok = ensure_mask(std::max(mask_n, 1u)); !ok) {
        log::error("render", ok.error());
        return;
    }
    mask_resource = import(mask, "ocean mask", mask_written);
    if (ocean.mask && ocean.mask_key != mask_key && !ocean.mask->empty()) {
        mask_key = ocean.mask_key;
        const std::uint64_t bytes = ocean.mask->size() * 4;
        auto staging = frame.uploads->allocate(bytes, 16);
        if (staging) {
            std::memcpy(staging->data, ocean.mask->data(), bytes);
            const GraphResource source =
                graph.import(staging->buffer, "ocean mask upload", rhi::ResourceState::copy_src);
            const GraphResource target = *mask_resource;
            graph.add_transfer_pass(
                "ocean: mask upload",
                [&](PassBuilder& b) {
                    b.read(source, rhi::ResourceState::copy_src);
                    b.write(target, rhi::ResourceState::copy_dst);
                },
                [source, target, offset = staging->offset, bytes](PassContext& ctx) {
                    const std::array<rhi::BufferCopy, 1> region{{{offset, 0, bytes}}};
                    ctx.cmd.copy_buffer_regions(ctx.buffer(source), ctx.buffer(target), region);
                });
        } else {
            log::error("render", staging.error());
            mask_key = 0;
        }
    }

    // ---- the weights and the constants (upload memory of this frame slot).
    auto* weight_data = static_cast<float*>(device->map(weights[slot]));
    if (weight_data != nullptr) {
        for (std::size_t i = 0; i < slots.size(); ++i) {
            const std::vector<float>& w = slots[i]->weights;
            for (std::size_t c = 0; c < std::size_t{cells} * cells; ++c) {
                weight_data[i * cells * cells + c] = c < w.size() ? w[c] : 0.0f;
            }
        }
    }
    const double radius = ocean.radius_m;
    const math::dvec3 n = ocean.camera_direction;
    const math::dvec3 helper = std::abs(n.y) < 0.9 ? math::dvec3(0.0, 1.0, 0.0) : math::dvec3(1.0, 0.0, 0.0);
    const math::dvec3 e1 = math::normalize(math::cross(helper, n));
    const math::dvec3 e2 = math::cross(n, e1);
    const double h = std::max(ocean.camera_height_m, 1.0);
    const double reach = ocean_ring_reach(radius, h);
    const double first = std::clamp(0.05 * h, 0.25, 50.0);
    const double g = ring_growth(first, reach, rings - 1);
    const double time = static_cast<double>(ocean.tick) / 60.0 + ocean.fraction / 60.0;
    const bool continuous = has_last && last_surface == ocean.surface;
    const double dt = continuous ? std::clamp(time - last_time, 0.0, 0.25) : 0.0;
    last_surface = ocean.surface;
    last_time = time;
    has_last = true;

    OceanConstants& c = current;
    c = {};
    for (int i = 0; i < 3; ++i) {
        c.render_from_body.at(static_cast<std::size_t>(i)) = math::vec4(ocean.render_from_body[i], 0.0f);
    }
    c.footpoint = math::vec4(ocean.footpoint, static_cast<float>(radius));
    c.camera_direction = math::vec4(math::vec3(n), static_cast<float>(reach));
    c.ring_e1 = math::vec4(math::vec3(e1), static_cast<float>(first / (g - 1.0)));
    c.ring_e2 = math::vec4(math::vec3(e2), static_cast<float>(g));
    std::int64_t tick_mod = ocean.tick % 60000;
    tick_mod = tick_mod < 0 ? tick_mod + 60000 : tick_mod;
    c.time = {static_cast<float>(tick_mod), ocean.fraction, ocean.choppiness, static_cast<float>(dt)};
    c.bands = {static_cast<float>(band_size_m[0]), static_cast<float>(band_size_m[1]),
               static_cast<float>(ocean.blend_band_m / radius), static_cast<float>(cells)};
    const auto raiser_count =
        static_cast<std::uint32_t>(std::min<std::size_t>(ocean.raisers.size(), ocean_max_raisers));
    const auto probe_count = static_cast<std::uint32_t>(std::min<std::size_t>(ocean.probes.size(), ocean_max_probes));
    c.counts = {slot_count, raiser_count, ocean.mask ? mask_n : 0u, probe_count};
    c.grid = {rings, segments, ocean_band_grid[0], ocean_band_grid[1]};
    for (std::size_t i = 0; i < slots.size(); ++i) {
        c.slot_face.at(i) = slots[i]->face;
    }
    for (std::size_t i = 0; i < raiser_count; ++i) {
        c.raisers.at(i) = ocean.raisers[i];
    }
    for (std::size_t f = 0; f < 6; ++f) {
        const auto& axes = ocean.faces.at(f);
        OceanFaceGpu& out = c.faces.at(f);
        out.normal = math::vec4(math::vec3(axes[0]), 0.0f);
        out.s = math::vec4(math::vec3(axes[1]), 0.0f);
        out.t = math::vec4(math::vec3(axes[2]), 0.0f);
        const double a = math::dot(n, axes[1]);
        const double b = math::dot(n, axes[2]);
        const double m = math::dot(n, axes[0]);
        const bool relative = m > 0.02;
        out.camera = {static_cast<float>(a), static_cast<float>(b), static_cast<float>(m), relative ? 1.0f : 0.0f};
        if (relative) {
            // The camera's chart meters, modulo each band's patch, in double
            // (water::Ocean's x = R atan2(a, m)).
            const double x = radius * std::atan2(a, m);
            const double y = radius * std::atan2(b, m);
            out.chart = {static_cast<float>(positive_mod(x, band_size_m[0])),
                         static_cast<float>(positive_mod(y, band_size_m[0])),
                         static_cast<float>(positive_mod(x, band_size_m[1])),
                         static_cast<float>(positive_mod(y, band_size_m[1]))};
        }
    }
    c.color = math::vec4(ocean.color, ocean.roughness);
    constants_slot = slot;
    apply_stage(stage);
    if (auto* probe_data = static_cast<math::vec4*>(device->map(probe_in[slot])); probe_data != nullptr) {
        for (std::uint32_t i = 0; i < probe_count; ++i) {
            probe_data[i] = math::vec4(math::vec3(ocean.probes[i] - n), 0.0f);
        }
    }
    constants_resource = graph.import(constants[slot], "ocean constants", rhi::ResourceState::shader_read);
    weights_resource = graph.import(weights[slot], "ocean weights", rhi::ResourceState::shader_read);
    const GraphResource probes_resource = graph.import(probe_in[slot], "ocean probes", rhi::ResourceState::shader_read);

    // ---- the grids: each band's rows, then its columns.
    const GraphResource rows_resource = graph.import(rows, "ocean rows", rhi::ResourceState::undefined);
    grids_resource = import(grids, "ocean grids", grids_written);
    const GraphResource constants_r = *constants_resource;
    const GraphResource waves_r = *waves_resource;
    const GraphResource grids_r = *grids_resource;
    const auto bind = [=](PassContext& ctx, std::uint32_t band) {
        OceanParams p;
        p.constants = ctx.device.descriptor(ctx.buffer(constants_r));
        p.waves = ctx.device.descriptor(ctx.buffer(waves_r));
        p.rows = ctx.device.descriptor(ctx.buffer(rows_resource), rhi::View::storage);
        p.grids_out = ctx.device.descriptor(ctx.buffer(grids_r), rhi::View::storage);
        p.band = band;
        ctx.cmd.set_parameters(p);
    };
    if (slot_count > 0) {
        for (std::uint32_t b = 0; b < 2; ++b) {
            graph.add_compute_pass(
                std::format("ocean: rows {}", b),
                [&](PassBuilder& pb) {
                    pb.read(constants_r);
                    pb.read(waves_r);
                    pb.write(rows_resource);
                },
                [=, pipeline = rows_pipeline, count = slot_count](PassContext& ctx) {
                    ctx.cmd.set_pipeline(pipeline);
                    bind(ctx, b);
                    ctx.cmd.dispatch((ocean_band_grid.at(b) + 63) / 64, band_side(b), count);
                });
            graph.add_compute_pass(
                std::format("ocean: columns {}", b),
                [&](PassBuilder& pb) {
                    pb.read(constants_r);
                    pb.read(rows_resource);
                    pb.write(grids_r);
                },
                [=, pipeline = columns_pipeline, count = slot_count](PassContext& ctx) {
                    ctx.cmd.set_pipeline(pipeline);
                    bind(ctx, b);
                    ctx.cmd.dispatch(ocean_band_grid.at(b) / 8, ocean_band_grid.at(b) / 8, count);
                });
        }
    }

    // ---- the probes, read back (tests: water.AC10).
    if (probe_count > 0) {
        const GraphResource out = import(probe_out, "ocean probe results", probes_written);
        const GraphResource weights_r = *weights_resource;
        const GraphResource mask_r = *mask_resource;
        graph.add_compute_pass(
            "ocean: probes",
            [&](PassBuilder& pb) {
                pb.read(constants_r);
                pb.read(grids_r);
                pb.read(weights_r);
                pb.read(mask_r);
                pb.read(probes_resource);
                pb.write(out);
            },
            [=, pipeline = probe_pipeline](PassContext& ctx) {
                OceanParams p;
                p.constants = ctx.device.descriptor(ctx.buffer(constants_r));
                p.weights = ctx.device.descriptor(ctx.buffer(weights_r));
                p.mask = ctx.device.descriptor(ctx.buffer(mask_r));
                p.grids = ctx.device.descriptor(ctx.buffer(grids_r));
                p.probes = ctx.device.descriptor(ctx.buffer(probes_resource));
                p.probe_out = ctx.device.descriptor(ctx.buffer(out), rhi::View::storage);
                ctx.cmd.set_pipeline(pipeline);
                ctx.cmd.set_parameters(p);
                ctx.cmd.dispatch((probe_count + 63) / 64, 1);
            });
        frame.readbacks->read(
            graph, out, std::uint64_t{probe_count} * 32,
            [this, directions = std::vector<math::dvec3>(ocean.probes.begin(), ocean.probes.begin() + probe_count),
             tick = ocean.tick](Result<ReadbackData> data) {
                if (!data) {
                    return;
                }
                std::vector<math::vec4> raw(directions.size() * 2);
                std::memcpy(raw.data(), data->bytes.data(),
                            std::min(data->bytes.size(), raw.size() * sizeof(math::vec4)));
                probes.clear();
                for (std::size_t i = 0; i < directions.size(); ++i) {
                    const math::vec4 a = raw[i * 2];
                    const math::vec4 b = raw[i * 2 + 1];
                    probes.push_back({directions[i], math::dvec3(a.x, a.y, a.z), a.w, b.x, b.y > 0.5f});
                }
                probe_tick = tick;
            },
            "ocean probe readback");
    }
}

void OceanSurface::record(RenderGraph& graph, const FrameContext& frame) {
    const OceanFrame* ocean = frame.world.get<OceanFrame>();
    if (ocean == nullptr || ocean->radius_m <= 0.0) {
        return;
    }
    impl_->prepare_frame(graph, frame, *ocean, nullptr);
}

void OceanSurface::record_transparent(RenderGraph& graph, const FrameContext& frame, const TransparentStage& stage) {
    VEACH_ZONE("OceanSurface::record_transparent");
    const OceanFrame* ocean = frame.world.get<OceanFrame>();
    Impl& s = *impl_;
    if (ocean == nullptr || ocean->radius_m <= 0.0 || stage.view == nullptr ||
        (s.drawn && s.prepared == s.device->current_frame().index)) {
        return;
    }
    s.prepare_frame(graph, frame, *ocean, &stage);
    s.apply_stage(&stage);  // record() may have prepared the frame before the stage
    s.drawn = true;
    const GraphResource constants_r = *s.constants_resource;
    const GraphResource weights_r = *s.weights_resource;
    const GraphResource mask_r = *s.mask_resource;
    const GraphResource grids_r = *s.grids_resource;
    const std::function<void(PassBuilder&)> read_lighting = stage.read_lighting;
    graph.add_graphics_pass(
        "ocean surface",
        [&](PassBuilder& b) {
            b.color_target(stage.radiance, rhi::LoadOp::load);
            b.color_target(stage.motion, rhi::LoadOp::load);
            b.color_target_uint(stage.visibility, rhi::LoadOp::load);
            b.depth_target(stage.depth, rhi::LoadOp::load);
            b.read(constants_r);
            b.read(weights_r);
            b.read(mask_r);
            b.read(grids_r);
            if (read_lighting) {
                read_lighting(b);
            }
        },
        [=, pipeline = s.surface_pipeline, sky = stage.sky, lights = stage.lights, shadows = stage.shadows,
         light_count = stage.light_count, exposure = stage.exposure_state,
         id = forward_surface_id(ocean->surface)](PassContext& ctx) {
            OceanParams p;
            p.constants = ctx.device.descriptor(ctx.buffer(constants_r));
            p.weights = ctx.device.descriptor(ctx.buffer(weights_r));
            p.mask = ctx.device.descriptor(ctx.buffer(mask_r));
            p.grids = ctx.device.descriptor(ctx.buffer(grids_r));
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
            ctx.cmd.set_parameters(p);
            ctx.cmd.draw((rings - 1) * segments * 6);
        });
}

}  // namespace veach::render
