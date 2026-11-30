// The ocean's GPU side (veach/render/ocean.hpp, shaders/ocean.slang).

#include <veach/render/ocean.hpp>

#include <veach/core/assert.hpp>
#include <veach/core/env.hpp>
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

constexpr std::uint32_t rings = 384;
constexpr std::uint32_t segments = 320;
constexpr std::uint32_t vertex_float4s = 7;  ///< ocean_displace's output per vertex
constexpr std::uint32_t max_sea_cells = 32;
constexpr std::uint32_t auto_exposure_flag = 1u;
constexpr std::uint32_t opaque_copy_flag = 2u;
constexpr std::uint32_t gate_open_flag = 4u;
/// The gate buffer (shaders/ocean.slang's ocean_visible, ocean_gate): [0] water seen, then a dispatch's three arguments
/// for each of rows 0-3, columns 0-3, foam 0-3 and the vertices, then the surface's DrawIndexedIndirectArgs.
constexpr std::uint32_t gate_dispatches = 13;
constexpr std::uint32_t gate_draw = 1 + 3 * gate_dispatches;
constexpr std::uint32_t gate_uints = gate_draw + 5;
constexpr std::uint64_t gate_offset(std::uint32_t dispatch) {
    return std::uint64_t{1 + 3 * dispatch} * 4;
}
constexpr std::uint32_t band_count = 4;
const std::array<double, 4>& band_size_m = ocean_band_size_m;

constexpr std::uint32_t band_side(std::uint32_t b) {
    return static_cast<std::uint32_t>(2 * ocean_band_radius.at(b) + 1);
}
/// Grids per band: a slot's each for the canonical bands, the local sea's for the visual ones.
constexpr std::uint32_t band_grids(std::uint32_t b) {
    return b < 2 ? ocean_max_slots : 1u;
}
constexpr std::uint32_t wave_base(std::uint32_t b) {
    std::uint32_t base = 0;
    for (std::uint32_t i = 0; i < b; ++i) {
        base += ocean_max_slots * band_side(i) * band_side(i);
    }
    return base;
}
constexpr std::uint32_t wave_count = wave_base(band_count);
constexpr std::uint32_t row_count = [] {
    std::uint32_t n = 0;
    for (std::uint32_t b = 0; b < band_count; ++b) {
        n += band_grids(b) * band_side(b) * ocean_band_grid.at(b) * 3u;
    }
    return n;
}();
constexpr std::uint32_t grid_count = [] {
    std::uint32_t n = 0;
    for (std::uint32_t b = 0; b < band_count; ++b) {
        n += band_grids(b) * 3u * ocean_band_grid.at(b) * ocean_band_grid.at(b);
    }
    return n;
}();
/// The local sea's grids (foam and slopes, a float4 a texel) of every band.
constexpr std::uint32_t foam_count = [] {
    std::uint32_t n = 0;
    for (const std::uint32_t g : ocean_band_grid) {
        n += g * g;
    }
    return n;
}();
/// The shore map on the GPU: every level's ground, then every level's distance to the shoreline.
constexpr std::uint32_t shore_count = 2 * ocean_shore_levels * ocean_shore_size * ocean_shore_size;

/// Mirrors OceanFace in shaders/ocean.slang.
struct OceanFaceGpu {
    math::vec4 normal{0.0f};
    math::vec4 s{0.0f};
    math::vec4 t{0.0f};
    math::vec4 camera{0.0f};
    math::vec4 chart{0.0f};
    math::vec4 chart2{0.0f};
};
static_assert(sizeof(OceanFaceGpu) == 96);

/// Mirrors OceanConstants in shaders/ocean.slang (a StructuredBuffer element: 16-byte members only).
struct OceanConstants {
    math::mat4 view_projection{1.0f};
    math::mat4 previous_view_projection{1.0f};
    math::mat4 inverse_view_projection{1.0f};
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
    math::vec4 viewport{0.0f};
    std::array<math::vec4, 2> visual_weights{};
    math::vec4 local{0.0f};
    math::vec4 slope_variance{0.0f};
    math::vec4 sea{0.0f};
    math::vec4 absorption{0.0f};
    math::vec4 backscatter{0.0f};
    math::vec4 sediment{0.0f};
    std::array<math::vec4, ocean_shore_levels> shore_center{};
    std::array<math::vec4, ocean_shore_levels> shore_e1{};
    std::array<math::vec4, ocean_shore_levels> shore_e2{};
    math::vec4 look{1.0f};
    math::vec4 foam{0.0f};
    math::vec4 gate{0.0f};  ///< x: how far the water may reach above or below the still level (m), ocean_visible's
};
static_assert(sizeof(OceanConstants) == 1344);
static_assert(offsetof(OceanConstants, counts) == 352);
static_assert(offsetof(OceanConstants, faces) == 480);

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
    rhi::DescriptorHandle foam;
    rhi::DescriptorHandle foam_out;
    rhi::DescriptorHandle shore;
    rhi::DescriptorHandle vertices_out;
    rhi::DescriptorHandle vertices;
    rhi::DescriptorHandle opaque_radiance;
    rhi::DescriptorHandle opaque_depth;
    rhi::DescriptorHandle sky;
    rhi::DescriptorHandle lights;
    rhi::DescriptorHandle shadows;
    rhi::DescriptorHandle exposure_state;
    rhi::DescriptorHandle gate;
    std::uint32_t band = 0;
    std::uint32_t flags = 0;
    std::uint32_t light_count = 0;
    std::uint32_t surface_id = 0;
};
static_assert(rhi::parameters_match<OceanParams>(veach_render_shaders::layout::ocean,
                                                 {VEACH_PARAM(OceanParams, constants),
                                                  VEACH_PARAM(OceanParams, waves),
                                                  VEACH_PARAM(OceanParams, weights),
                                                  VEACH_PARAM(OceanParams, mask),
                                                  VEACH_PARAM(OceanParams, rows),
                                                  VEACH_PARAM(OceanParams, grids_out),
                                                  VEACH_PARAM(OceanParams, grids),
                                                  VEACH_PARAM(OceanParams, probes),
                                                  VEACH_PARAM(OceanParams, probe_out),
                                                  VEACH_PARAM(OceanParams, foam),
                                                  VEACH_PARAM(OceanParams, foam_out),
                                                  VEACH_PARAM(OceanParams, shore),
                                                  VEACH_PARAM(OceanParams, vertices_out),
                                                  VEACH_PARAM(OceanParams, vertices),
                                                  VEACH_PARAM(OceanParams, opaque_radiance),
                                                  VEACH_PARAM(OceanParams, opaque_depth),
                                                  VEACH_PARAM(OceanParams, sky),
                                                  VEACH_PARAM(OceanParams, lights),
                                                  VEACH_PARAM(OceanParams, shadows),
                                                  VEACH_PARAM(OceanParams, exposure_state),
                                                  VEACH_PARAM(OceanParams, gate),
                                                  VEACH_PARAM(OceanParams, band),
                                                  VEACH_PARAM(OceanParams, flags),
                                                  VEACH_PARAM(OceanParams, light_count),
                                                  VEACH_PARAM(OceanParams, surface_id)}));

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

/// The variance of the surface's compression (1 - the displacement's Jacobian, to first order λ k h) over a band's
/// waves: Σ (λ k)² (|h0(k)|² + |h0(-k)|²), the field being a sum of random phases.
float compression_variance(const std::vector<OceanWave>& waves, std::uint32_t band, float choppiness) {
    const auto r = ocean_band_radius.at(band);
    const auto side = static_cast<std::size_t>(2 * r + 1);
    if (waves.size() != side * side) {
        return 0.0f;
    }
    const double dk = 6.283185307179586 / band_size_m.at(band);
    double sum = 0.0;
    for (std::int32_t iy = -r; iy <= r; ++iy) {
        for (std::int32_t ix = -r; ix <= r; ++ix) {
            const math::vec4& h0 = waves[static_cast<std::size_t>(iy + r) * side + static_cast<std::size_t>(ix + r)].h0;
            const double k2 = (static_cast<double>(ix) * ix + static_cast<double>(iy) * iy) * dk * dk;
            sum += k2 * (static_cast<double>(math::dot(h0, h0)));
        }
    }
    return static_cast<float>(sum * choppiness * choppiness);
}

}  // namespace

float ocean_whitecap_coverage(float wind_speed) {
    // Monahan and O'Muircheartaigh (1980): W = 3.84e-6 U^3.41, U at 10 m; a tenth of the sea at 20 m/s.
    const float u = std::max(wind_speed, 0.0f);
    return std::min(3.84e-6f * std::pow(u, 3.41f), 0.25f);
}

float ocean_upper_quantile(float fraction) {
    // Abramowitz and Stegun 26.2.23: z with P(Z > z) = fraction for a standard normal Z (within 4.5e-4).
    const double q = std::clamp(static_cast<double>(fraction), 1e-9, 0.5);
    const double t = std::sqrt(-2.0 * std::log(q));
    return static_cast<float>(t - (2.515517 + 0.802853 * t + 0.010328 * t * t) /
                                      (1.0 + 1.432788 * t + 0.189269 * t * t + 0.001308 * t * t * t));
}

WaterOptics water_optics(float temperature_c) {
    // Warm seas are clear and blue (little life, little dissolved matter);
    // temperate ones greener (plankton absorbs the blue); polar ones darker and
    // grey-green. Coefficients per meter, after Morel's clear-water values.
    WaterOptics o;
    const float t = std::clamp((temperature_c - 2.0f) / 24.0f, 0.0f,
                               1.0f);  // 0 polar, 1 tropical
    const math::vec3 tropical_absorption{0.45f, 0.064f, 0.017f};
    const math::vec3 polar_absorption{0.47f, 0.085f, 0.075f};
    const math::vec3 tropical_backscatter{0.0006f, 0.0011f, 0.0024f};
    const math::vec3 polar_backscatter{0.0012f, 0.0019f, 0.0016f};
    o.absorption = math::mix(polar_absorption, tropical_absorption, t);
    o.backscatter = math::mix(polar_backscatter, tropical_backscatter, t);
    o.scatter_ratio = 25.0f + 15.0f * (1.0f - t);
    return o;
}

std::vector<float> ocean_shore_distance(std::span<const float> ground_m, double texel_m) {
    // Two chamfer passes (3-4 weights, in texels × 1/3) over each side, then signed: land positive.
    const std::uint32_t n = ocean_shore_size;
    constexpr float far = 1e9f;
    const auto pass = [&](bool land) {
        std::vector<float> d(std::size_t{n} * n, far);
        for (std::size_t i = 0; i < d.size(); ++i) {
            if ((ground_m[i] >= 0.0f) != land) {
                d[i] = 0.0f;  // the other side: the shoreline is next to it
            }
        }
        const auto at = [&](std::int64_t x, std::int64_t y) -> float& {
            return d[static_cast<std::size_t>(y) * n + static_cast<std::size_t>(x)];
        };
        const auto relax = [&](std::int64_t x, std::int64_t y, std::int64_t dx, std::int64_t dy, float w) {
            const std::int64_t u = x + dx;
            const std::int64_t v = y + dy;
            if (u >= 0 && v >= 0 && u < n && v < n) {
                at(x, y) = std::min(at(x, y), at(u, v) + w);
            }
        };
        const auto nn = static_cast<std::int64_t>(n);
        for (std::int64_t y = 0; y < nn; ++y) {
            for (std::int64_t x = 0; x < nn; ++x) {
                relax(x, y, -1, 0, 3.0f), relax(x, y, 0, -1, 3.0f), relax(x, y, -1, -1, 4.0f), relax(x, y, 1, -1, 4.0f);
            }
        }
        for (std::int64_t y = nn - 1; y >= 0; --y) {
            for (std::int64_t x = nn - 1; x >= 0; --x) {
                relax(x, y, 1, 0, 3.0f), relax(x, y, 0, 1, 3.0f), relax(x, y, 1, 1, 4.0f), relax(x, y, -1, 1, 4.0f);
            }
        }
        return d;
    };
    const std::vector<float> to_water = pass(true);
    const std::vector<float> to_land = pass(false);
    std::vector<float> out(to_water.size());
    const auto scale = static_cast<float>(texel_m / 3.0);
    for (std::size_t i = 0; i < out.size(); ++i) {
        // Half a texel either side of the shoreline, which runs between the texels.
        out[i] = ground_m[i] >= 0.0f ? std::min(to_water[i], 3e6f) * scale - 0.5f * static_cast<float>(texel_m)
                                     : -(std::min(to_land[i], 3e6f) * scale - 0.5f * static_cast<float>(texel_m));
    }
    return out;
}

void ocean_shore_axes(const math::dvec3& center, math::dvec3& e1, math::dvec3& e2) {
    const math::dvec3 helper = std::abs(center.y) < 0.9 ? math::dvec3(0.0, 1.0, 0.0) : math::dvec3(1.0, 0.0, 0.0);
    e1 = math::normalize(math::cross(helper, center));
    e2 = math::cross(center, e1);
}

std::vector<math::dvec3> ocean_shore_directions(const math::dvec3& center, double extent_m, double radius_m) {
    math::dvec3 e1, e2;
    ocean_shore_axes(center, e1, e2);
    const double texel = extent_m / ocean_shore_size;
    std::vector<math::dvec3> out;
    out.reserve(std::size_t{ocean_shore_size} * ocean_shore_size);
    for (std::uint32_t j = 0; j < ocean_shore_size; ++j) {
        for (std::uint32_t i = 0; i < ocean_shore_size; ++i) {
            const double u = (i + 0.5 - 0.5 * ocean_shore_size) * texel;
            const double v = (j + 0.5 - 0.5 * ocean_shore_size) * texel;
            out.push_back(math::normalize(center + (e1 * u + e2 * v) / radius_m));
        }
    }
    return out;
}

struct OceanSurface::Impl {
    rhi::Device* device = nullptr;
    rhi::PipelineHandle rows_pipeline;
    rhi::PipelineHandle columns_pipeline;
    rhi::PipelineHandle foam_pipeline;
    rhi::PipelineHandle displace_pipeline;
    rhi::PipelineHandle probe_pipeline;
    rhi::PipelineHandle surface_pipeline;
    rhi::PipelineHandle visible_pipeline;
    rhi::PipelineHandle gate_pipeline;
    std::vector<rhi::BufferHandle> constants;  ///< upload memory, one per frame in flight
    std::vector<rhi::BufferHandle> weights;
    std::vector<rhi::BufferHandle> probe_in;
    rhi::BufferHandle waves;
    rhi::BufferHandle mask;
    rhi::BufferHandle rows;
    rhi::BufferHandle grids;
    rhi::BufferHandle probe_out;
    std::array<rhi::BufferHandle, 2> foam;  ///< ping-pong
    rhi::BufferHandle shore;
    rhi::BufferHandle vertices;
    rhi::BufferHandle indices;  ///< the rings' triangles, indexing ring vertices (static)
    /// The gate (VCH-195): the passes run, and the surface draws, only when this frame's opaque depth lets water
    /// through (ocean_visible). VEACH_OCEAN_NO_GATE=1 keeps them always on.
    rhi::BufferHandle gate;
    bool gate_written = false;
    bool gate_always = env_is_one("VEACH_OCEAN_NO_GATE");
    std::optional<GraphResource> gate_resource;  ///< this frame's
    bool waves_written = false;
    bool mask_written = false;
    bool grids_written = false;
    bool probes_written = false;
    std::array<bool, 2> foam_written{};
    bool shore_written = false;
    bool vertices_written = false;
    std::uint32_t foam_last = 0;           ///< which foam buffer holds last frame's
    std::vector<std::uint64_t> slot_keys;  ///< what `waves` holds
    std::uint64_t mask_key = 0;
    std::uint32_t mask_cells = 0;
    std::array<std::uint64_t, ocean_shore_levels> shore_keys{};
    bool warned_slots = false;

    // This frame's.
    std::uint64_t prepared = UINT64_MAX;  ///< the device frame the resources below are for
    std::optional<GraphResource> constants_resource, weights_resource, mask_resource, waves_resource, grids_resource,
        foam_resource, vertices_resource;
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
        for (const rhi::BufferHandle b :
             {waves, mask, rows, grids, probe_out, foam[0], foam[1], shore, vertices, indices, gate}) {
            if (b.is_valid()) {
                device->destroy(b);
            }
        }
        for (const rhi::PipelineHandle p : {rows_pipeline, columns_pipeline, foam_pipeline, displace_pipeline,
                                            probe_pipeline, surface_pipeline, visible_pipeline, gate_pipeline}) {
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
        const std::uint64_t n = std::max<std::uint64_t>(2ull * 6ull * cells * cells, 1);  // reach, then the ground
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

    /// Writes this frame's constants, with the view's matrices when the
    /// transparent stage gave them.
    void apply_stage(const TransparentStage* stage) {
        if (stage != nullptr) {
            current.view_projection = stage->view_projection;
            current.previous_view_projection = stage->previous_view_projection;
            current.inverse_view_projection = math::inverse(stage->view_projection);
            current.camera_position = math::vec4(stage->view->position, stage->view->exposure);
            current.viewport = {stage->jitter_uv.x, stage->jitter_uv.y, 1.0f / static_cast<float>(stage->width),
                                1.0f / static_cast<float>(stage->height)};
        }
        if (void* mapped = device->map(constants[constants_slot]); mapped != nullptr) {
            std::memcpy(mapped, &current, sizeof(current));
        }
    }

    /// Copies `bytes` of `data` into `target` at `offset` through the frame's
    /// upload memory.
    void upload(RenderGraph& graph, const FrameContext& frame, GraphResource target, const void* data,
                std::uint64_t bytes, std::uint64_t offset, const char* name) {
        auto staging = frame.uploads->allocate(bytes, 16);
        if (!staging) {
            log::error("render", staging.error());
            return;
        }
        std::memcpy(staging->data, data, bytes);
        const GraphResource source = graph.import(staging->buffer, name, rhi::ResourceState::copy_src);
        graph.add_transfer_pass(
            name,
            [&](PassBuilder& b) {
                b.read(source, rhi::ResourceState::copy_src);
                b.write(target, rhi::ResourceState::copy_dst);
            },
            [source, target, from = staging->offset, offset, bytes](PassContext& ctx) {
                const std::array<rhi::BufferCopy, 1> region{{{from, offset, bytes}}};
                ctx.cmd.copy_buffer_regions(ctx.buffer(source), ctx.buffer(target), region);
            });
    }

    /// The constants, weights and uploads of this frame, then the waves' grids,
    /// the foam, the vertices and the probes. Once per frame.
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
          std::tuple{"ocean_foam", std::array<std::uint32_t, 3>{8, 8, 1}, &s.foam_pipeline},
          std::tuple{"ocean_displace", std::array<std::uint32_t, 3>{64, 1, 1}, &s.displace_pipeline},
          std::tuple{"ocean_probe", std::array<std::uint32_t, 3>{64, 1, 1}, &s.probe_pipeline},
          std::tuple{"ocean_visible", std::array<std::uint32_t, 3>{8, 8, 1}, &s.visible_pipeline},
          std::tuple{"ocean_gate", std::array<std::uint32_t, 3>{1, 1, 1}, &s.gate_pipeline}}) {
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
                     "ocean probe results"},
          std::tuple{&s.foam[0], std::uint64_t{foam_count} * 16, 16u, rw, "ocean foam 0"},
          std::tuple{&s.foam[1], std::uint64_t{foam_count} * 16, 16u, rw, "ocean foam 1"},
          std::tuple{&s.shore, std::uint64_t{shore_count} * 4, 4u, rw | rhi::BufferUsage::copy_dst, "ocean shore"},
          std::tuple{&s.vertices, std::uint64_t{rings} * segments * vertex_float4s * 16, 16u, rw, "ocean vertices"}}) {
        auto b = buffer(size, usage, rhi::MemoryType::gpu, stride, name);
        if (!b) {
            return std::unexpected(b.error());
        }
        *out = *b;
    }
    // The rings' triangles: two per quad, indexing the ring vertices ocean_displace writes (segments wrap around).
    std::vector<std::uint32_t> index_data;
    index_data.reserve(std::size_t{rings - 1} * segments * 6);
    for (std::uint32_t ring = 0; ring + 1 < rings; ++ring) {
        for (std::uint32_t segment = 0; segment < segments; ++segment) {
            const std::uint32_t next = (segment + 1) % segments;
            const std::uint32_t a = ring * segments + segment, b = (ring + 1) * segments + segment;
            const std::uint32_t c = (ring + 1) * segments + next, d = ring * segments + next;
            for (const std::uint32_t i : {a, b, c, a, c, d}) {
                index_data.push_back(i);
            }
        }
    }
    auto index_buffer = device.create_buffer(
        {.size = index_data.size() * 4, .usage = rhi::BufferUsage::index, .debug_name = "ocean indices"},
        std::as_bytes(std::span(index_data)));
    if (!index_buffer) {
        return std::unexpected(index_buffer.error());
    }
    s.indices = *index_buffer;
    VEACH_ASSERT(index_data.size() == std::size_t{rings - 1} * segments * 6,
                 "ocean_gate draws (rings - 1) x segments quads");
    const std::array<std::uint32_t, gate_uints> zeros{};
    auto gate_buffer = device.create_buffer({.size = sizeof(zeros),
                                             .usage = rhi::BufferUsage::indirect | rhi::BufferUsage::storage,
                                             .debug_name = "ocean gate",
                                             .stride = 4},
                                            std::as_bytes(std::span(zeros)));
    if (!gate_buffer) {
        return std::unexpected(gate_buffer.error());
    }
    s.gate = *gate_buffer;
    return s.ensure_mask(1);
}

namespace {

/// A slot's weight at a face's angles: bilinear over the face's cell centers,
/// clamped (slot_weight in the shader).
float slot_weight_at(const OceanFrame::Slot& slot, std::uint32_t cells, math::dvec2 angles) {
    constexpr double half_pi = 1.5707963267948966;
    const auto coord = [&](double a, std::uint32_t& i0, double& f) {
        const double u = std::clamp((a + half_pi / 2.0) / half_pi * cells - 0.5, 0.0, static_cast<double>(cells - 1));
        i0 = static_cast<std::uint32_t>(std::floor(u));
        f = u - std::floor(u);
        if (cells > 1 && i0 + 1 >= cells) {
            i0 = cells - 2;
            f = 1.0;
        }
    };
    std::uint32_t ix = 0, iy = 0;
    double fx = 0.0, fy = 0.0;
    coord(angles.x, ix, fx);
    coord(angles.y, iy, fy);
    const std::uint32_t jx = std::min(ix + 1, cells - 1);
    const std::uint32_t jy = std::min(iy + 1, cells - 1);
    const auto w = [&](std::uint32_t i, std::uint32_t j) {
        const std::size_t k = std::size_t{j} * cells + i;
        return k < slot.weights.size() ? static_cast<double>(slot.weights[k]) : 0.0;
    };
    const double a = w(ix, iy) + (w(jx, iy) - w(ix, iy)) * fx;
    const double b = w(ix, jy) + (w(jx, jy) - w(ix, jy)) * fx;
    return static_cast<float>(a + (b - a) * fy);
}

}  // namespace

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

    // ---- the waves, when the slots changed: every band of every slot.
    std::vector<std::uint64_t> keys;
    for (const auto* s : slots) {
        keys.push_back(s->key);
    }
    waves_resource = import(waves, "ocean waves", waves_written);
    if (keys != slot_keys) {
        slot_keys = keys;
        std::vector<OceanWave> all(wave_count);
        for (std::size_t i = 0; i < slots.size(); ++i) {
            for (std::uint32_t b = 0; b < band_count; ++b) {
                const std::vector<OceanWave>* w = nullptr;
                if (b < 2) {
                    w = &slots[i]->waves.at(b);
                } else if (slots[i]->visual) {
                    w = &slots[i]->visual->at(b - 2);
                }
                if (w == nullptr) {
                    continue;
                }
                const std::uint32_t side = band_side(b);
                const std::size_t base = wave_base(b) + i * side * side;
                std::copy_n(w->begin(), std::min<std::size_t>(w->size(), std::size_t{side} * side),
                            all.begin() + static_cast<std::ptrdiff_t>(base));
            }
        }
        upload(graph, frame, *waves_resource, all.data(), all.size() * sizeof(OceanWave), 0, "ocean: waves upload");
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
        upload(graph, frame, *mask_resource, ocean.mask->data(), ocean.mask->size() * 4, 0, "ocean: mask upload");
    }

    // ---- the shore map's levels, when they changed.
    const GraphResource shore_r = import(shore, "ocean shore", shore_written);
    std::uint32_t shore_present = 0;
    for (std::uint32_t level = 0; level < ocean_shore_levels; ++level) {
        const OceanFrame::Shore& sh = ocean.shore.at(level);
        const bool usable =
            sh.ground_m && sh.ground_m->size() == std::size_t{ocean_shore_size} * ocean_shore_size && sh.extent_m > 0.0;
        if (!usable) {
            continue;
        }
        shore_present |= 1u << level;
        if (sh.key != shore_keys.at(level)) {
            shore_keys.at(level) = sh.key;
            const std::uint64_t texels = std::uint64_t{ocean_shore_size} * ocean_shore_size;
            upload(graph, frame, shore_r, sh.ground_m->data(), sh.ground_m->size() * 4, level * texels * 4,
                   "ocean: shore upload");
            const std::vector<float> distance =
                ocean_shore_distance(*sh.ground_m, sh.extent_m / static_cast<double>(ocean_shore_size));
            upload(graph, frame, shore_r, distance.data(), distance.size() * 4,
                   (ocean_shore_levels + level) * texels * 4, "ocean: shore distance upload");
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
    for (std::size_t i = 0; i < slots.size(); ++i) {
        c.slot_face.at(i) = slots[i]->face;
    }
    for (std::size_t i = 0; i < raiser_count; ++i) {
        c.raisers.at(i) = ocean.raisers[i];
    }
    {
        // The gate's shell: the highest crests of any sea state drawn (twice the significant height), the tides, the
        // swash's run-up (sea.w, below) and a meter for the visual bands.
        float shell = 1.0f;
        for (const OceanFrame::Slot* sl : slots) {
            shell = std::max(shell, 1.0f + 2.0f * sl->significant_height_m);
        }
        for (std::size_t i = 0; i < raiser_count; ++i) {
            shell += std::abs(ocean.raisers[i].w);
        }
        c.gate = {shell, 0.0f, 0.0f, 0.0f};
    }
    std::uint32_t local_face = 0;
    double best = -2.0;
    for (std::size_t f = 0; f < 6; ++f) {
        const auto& axes = ocean.faces.at(f);
        OceanFaceGpu& out = c.faces.at(f);
        out.normal = math::vec4(math::vec3(axes[0]), 0.0f);
        out.s = math::vec4(math::vec3(axes[1]), 0.0f);
        out.t = math::vec4(math::vec3(axes[2]), 0.0f);
        const double a = math::dot(n, axes[1]);
        const double b = math::dot(n, axes[2]);
        const double m = math::dot(n, axes[0]);
        if (m > best) {
            best = m;
            local_face = static_cast<std::uint32_t>(f);
        }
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
            out.chart2 = {static_cast<float>(positive_mod(x, band_size_m[3])),
                          static_cast<float>(positive_mod(y, band_size_m[3])), 0.0f, 0.0f};
        }
    }
    c.grid = {rings, segments, local_face, shore_present};

    // ---- the local sea: the slots of the camera's face as weighted at the
    // camera (visual bands, foam, the shore).
    std::array<float, 2> compression{};  ///< the local sea's compression variance per canonical band
    {
        const auto& axes = ocean.faces.at(local_face);
        const double m = math::dot(n, axes[0]);
        const math::dvec2 angles{std::atan(math::dot(n, axes[1]) / m), std::atan(math::dot(n, axes[2]) / m)};
        std::array<float, ocean_max_slots> w{};
        float total = 0.0f;
        for (std::size_t i = 0; i < slots.size(); ++i) {
            if (slots[i]->face == local_face) {
                w.at(i) = std::max(slot_weight_at(*slots[i], cells, angles), 0.0f);
                total += w.at(i);
            }
        }
        float speed = 0.0f, hs = 0.0f, peak = 0.0f;
        math::vec2 heading{0.0f};
        std::array<float, 5> variance{};
        for (std::size_t i = 0; i < slots.size(); ++i) {
            if (total <= 0.0f) {
                break;
            }
            w.at(i) /= total;
            const OceanFrame::Slot& s = *slots[i];
            speed += s.wind_speed * w.at(i);
            hs += s.significant_height_m * w.at(i);
            peak += s.peak_wavelength_m * w.at(i);
            heading += math::vec2(std::cos(s.wind_angle), std::sin(s.wind_angle)) * w.at(i);
            for (std::size_t k = 0; k < variance.size(); ++k) {
                variance.at(k) += s.slope_variance.at(k) * w.at(i);
            }
            if (w.at(i) > 0.0f) {
                for (std::uint32_t b = 0; b < 2; ++b) {
                    compression.at(b) += compression_variance(s.waves.at(b), b, ocean.choppiness) * w.at(i);
                }
            }
        }
        for (std::size_t i = 0; i < ocean_max_slots; ++i) {
            c.visual_weights.at(i / 4)[static_cast<int>(i % 4)] = w.at(i);
        }
        // The surf's period: the peak's, whole divisions of the waves' 1000 s
        // period so the clock wraps without a jump.
        const double gravity = std::max(ocean.gravity, 0.01);
        const double period = peak > 0.0f ? std::sqrt(6.283185307179586 * peak / gravity) : 8.0;
        const double divisions = std::max(std::round(1000.0 / std::clamp(period, 3.0, 20.0)), 1.0);
        const double seconds = static_cast<double>(tick_mod) / 60.0 + ocean.fraction / 60.0;
        const float run_up = std::clamp(0.3f * hs + 0.12f, 0.12f, 2.2f) * std::max(ocean.look.swash, 0.0f);
        c.local = {std::atan2(heading.y, heading.x), hs, static_cast<float>(1000.0 / divisions), speed};
        c.slope_variance = {variance[0], variance[1], variance[2], variance[3]};
        c.sea = {std::max(variance[4], 0.0004f), static_cast<float>(seconds), static_cast<float>(gravity), run_up};
    }
    const OceanLook& look = ocean.look;
    c.absorption = math::vec4(ocean.optics.absorption, ocean.optics.scatter_ratio);
    c.backscatter = math::vec4(ocean.optics.backscatter * look.tint, ocean.optics.sediment_depth_m);
    c.sediment = math::vec4(ocean.optics.sediment * std::max(look.sediment, 0.0f), std::max(look.foam_decay, 0.1f));
    c.look = {std::max(look.foam, 0.0f), std::max(look.surf, 0.0f), std::max(look.swash, 0.0f),
              std::max(look.clarity, 0.05f)};
    {
        // Whitecaps (ocean_foam): fresh foam where the surface is compressed more than all but the fraction of it
        // that breaks at this wind (half of Monahan's coverage; the rest is the foam they leave, decaying). The
        // long band carries the breaking crests, the short one half as many.
        const float coverage = ocean_whitecap_coverage(c.local.w) * std::max(look.foam, 0.0f) / 2.0f;
        const float none = 1e3f;
        c.foam = {std::sqrt(compression[0]), std::sqrt(compression[1]),
                  coverage > 1e-6f ? ocean_upper_quantile(coverage) : none,
                  coverage > 1e-6f ? ocean_upper_quantile(0.5f * coverage) : none};
    }
    for (std::uint32_t level = 0; level < ocean_shore_levels; ++level) {
        const OceanFrame::Shore& sh = ocean.shore.at(level);
        // Relative to the camera's direction, in double: the shader adds small
        // offsets to it.
        c.shore_center.at(level) = math::vec4(math::vec3(sh.center - n), static_cast<float>(sh.extent_m));
        c.shore_e1.at(level) = math::vec4(math::vec3(sh.e1), 0.0f);
        c.shore_e2.at(level) = math::vec4(math::vec3(sh.e2), 0.0f);
    }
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

    // ---- the gate (VCH-195): this frame's opaque depth against the water the waves can reach, then the passes'
    // arguments. Without the stage's depth (record() before the stage, probes to read back) they always run.
    const bool gate_open = gate_always || stage == nullptr || !stage->opaque_depth || probe_count > 0;
    const GraphResource gate_r = graph.import(
        gate, "ocean gate", gate_written ? rhi::ResourceState::indirect_argument : rhi::ResourceState::undefined,
        rhi::ResourceState::indirect_argument);
    gate_written = true;
    gate_resource = gate_r;
    {
        const GraphResource constants_g = *constants_resource;
        const GraphResource mask_g = *mask_resource;
        if (!gate_open) {
            const GraphResource depth_g = *stage->opaque_depth;
            const std::uint32_t width = stage->width;
            const std::uint32_t height = stage->height;
            graph.add_compute_pass(
                "ocean: visible",
                [&](PassBuilder& pb) {
                    pb.read(constants_g);
                    pb.read(mask_g);
                    pb.read(depth_g);
                    pb.write(gate_r);
                },
                [=, pipeline = visible_pipeline](PassContext& ctx) {
                    OceanParams p;
                    p.constants = ctx.device.descriptor(ctx.buffer(constants_g));
                    p.mask = ctx.device.descriptor(ctx.buffer(mask_g));
                    p.opaque_depth = ctx.device.descriptor(ctx.texture(depth_g));
                    p.gate = ctx.device.descriptor(ctx.buffer(gate_r), rhi::View::storage);
                    ctx.cmd.set_pipeline(pipeline);
                    ctx.cmd.set_parameters(p);
                    ctx.cmd.dispatch((width + 63) / 64, (height + 63) / 64);
                });
        }
        graph.add_compute_pass(
            "ocean: gate",
            [&](PassBuilder& pb) {
                pb.read(constants_g);
                pb.write(gate_r);
            },
            [=, pipeline = gate_pipeline](PassContext& ctx) {
                OceanParams p;
                p.constants = ctx.device.descriptor(ctx.buffer(constants_g));
                p.gate = ctx.device.descriptor(ctx.buffer(gate_r), rhi::View::storage);
                p.flags = gate_open ? gate_open_flag : 0u;
                ctx.cmd.set_pipeline(pipeline);
                ctx.cmd.set_parameters(p);
                ctx.cmd.dispatch(1, 1);
            });
    }

    // ---- the grids: each band's rows, then its columns.
    const GraphResource rows_resource = graph.import(rows, "ocean rows", rhi::ResourceState::undefined);
    grids_resource = import(grids, "ocean grids", grids_written);
    const GraphResource constants_r = *constants_resource;
    const GraphResource waves_r = *waves_resource;
    const GraphResource grids_r = *grids_resource;
    const GraphResource weights_r = *weights_resource;
    const GraphResource mask_r = *mask_resource;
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
        for (std::uint32_t b = 0; b < band_count; ++b) {
            graph.add_compute_pass(
                std::format("ocean: rows {}", b),
                [&](PassBuilder& pb) {
                    pb.read(constants_r);
                    pb.read(waves_r);
                    pb.read(gate_r, rhi::ResourceState::indirect_argument);
                    pb.write(rows_resource);
                },
                [=, pipeline = rows_pipeline](PassContext& ctx) {
                    ctx.cmd.set_pipeline(pipeline);
                    bind(ctx, b);
                    ctx.cmd.dispatch_indirect(ctx.buffer(gate_r), gate_offset(b));
                });
            graph.add_compute_pass(
                std::format("ocean: columns {}", b),
                [&](PassBuilder& pb) {
                    pb.read(constants_r);
                    pb.read(rows_resource);
                    pb.read(gate_r, rhi::ResourceState::indirect_argument);
                    pb.write(grids_r);
                },
                [=, pipeline = columns_pipeline](PassContext& ctx) {
                    ctx.cmd.set_pipeline(pipeline);
                    bind(ctx, b);
                    ctx.cmd.dispatch_indirect(ctx.buffer(gate_r), gate_offset(band_count + b));
                });
        }
    }

    // ---- the foam: last frame's, decayed and drifted, and this frame's folding.
    const std::uint32_t foam_read = foam_last;
    const std::uint32_t foam_write = 1 - foam_last;
    foam_last = foam_write;
    const GraphResource foam_in = import(foam.at(foam_read), "ocean foam (last)", foam_written.at(foam_read));
    foam_resource = import(foam.at(foam_write), "ocean foam", foam_written.at(foam_write));
    const GraphResource foam_out = *foam_resource;
    if (slot_count > 0) {
        for (std::uint32_t b = 0; b < band_count; ++b) {
            graph.add_compute_pass(
                std::format("ocean: foam {}", b),
                [&](PassBuilder& pb) {
                    pb.read(constants_r);
                    pb.read(grids_r);
                    pb.read(foam_in);
                    pb.read(gate_r, rhi::ResourceState::indirect_argument);
                    pb.write(foam_out);
                },
                [=, pipeline = foam_pipeline](PassContext& ctx) {
                    OceanParams p;
                    p.constants = ctx.device.descriptor(ctx.buffer(constants_r));
                    p.grids = ctx.device.descriptor(ctx.buffer(grids_r));
                    p.foam = ctx.device.descriptor(ctx.buffer(foam_in));
                    p.foam_out = ctx.device.descriptor(ctx.buffer(foam_out), rhi::View::storage);
                    p.band = b;
                    ctx.cmd.set_pipeline(pipeline);
                    ctx.cmd.set_parameters(p);
                    ctx.cmd.dispatch_indirect(ctx.buffer(gate_r), gate_offset(2 * band_count + b));
                });
        }
    }

    // ---- the rings' vertices.
    vertices_resource = import(vertices, "ocean vertices", vertices_written);
    const GraphResource vertices_r = *vertices_resource;
    graph.add_compute_pass(
        "ocean: vertices",
        [&](PassBuilder& pb) {
            pb.read(constants_r);
            pb.read(grids_r);
            pb.read(weights_r);
            pb.read(shore_r);
            pb.read(gate_r, rhi::ResourceState::indirect_argument);
            pb.write(vertices_r);
        },
        [=, pipeline = displace_pipeline](PassContext& ctx) {
            OceanParams p;
            p.constants = ctx.device.descriptor(ctx.buffer(constants_r));
            p.grids = ctx.device.descriptor(ctx.buffer(grids_r));
            p.weights = ctx.device.descriptor(ctx.buffer(weights_r));
            p.shore = ctx.device.descriptor(ctx.buffer(shore_r));
            p.vertices_out = ctx.device.descriptor(ctx.buffer(vertices_r), rhi::View::storage);
            ctx.cmd.set_pipeline(pipeline);
            ctx.cmd.set_parameters(p);
            ctx.cmd.dispatch_indirect(ctx.buffer(gate_r), gate_offset(3 * band_count));
        });

    // ---- the probes, read back (tests: water.AC10).
    if (probe_count > 0) {
        const GraphResource out = import(probe_out, "ocean probe results", probes_written);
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
    // Only the probes need the grids without the stage: the surface's frame is prepared in record_transparent, after
    // the opaque depth its gate tests (features may record in either order).
    if (ocean == nullptr || ocean->radius_m <= 0.0 || ocean->probes.empty()) {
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
    const GraphResource mask_r = *s.mask_resource;
    const GraphResource grids_r = *s.grids_resource;
    const GraphResource foam_r = *s.foam_resource;
    const GraphResource vertices_r = *s.vertices_resource;
    const std::optional<GraphResource> opaque = stage.opaque_radiance;
    const std::optional<GraphResource> opaque_depth = stage.opaque_depth;
    const std::function<void(PassBuilder&)> read_lighting = stage.read_lighting;
    const GraphResource indices_r = graph.import(s.indices, "ocean indices", rhi::ResourceState::index_read);
    const GraphResource args_r = *s.gate_resource;  // the gate's draw: the rings, or none
    graph.add_graphics_pass(
        "ocean surface",
        [&](PassBuilder& b) {
            b.color_target(stage.radiance, rhi::LoadOp::load);
            b.color_target(stage.motion, rhi::LoadOp::load);
            b.color_target_uint(stage.visibility, rhi::LoadOp::load);
            b.depth_target(stage.depth, rhi::LoadOp::load);
            b.read(constants_r);
            b.read(mask_r);
            b.read(grids_r);
            b.read(foam_r);
            b.read(vertices_r);
            b.read(indices_r, rhi::ResourceState::index_read);
            b.read(args_r, rhi::ResourceState::indirect_argument);
            if (opaque && opaque_depth) {
                b.read(*opaque);
                b.read(*opaque_depth);
            }
            if (read_lighting) {
                read_lighting(b);
            }
        },
        [=, pipeline = s.surface_pipeline, sky = stage.sky, lights = stage.lights, shadows = stage.shadows,
         light_count = stage.light_count, exposure = stage.exposure_state,
         id = forward_surface_id(ocean->surface)](PassContext& ctx) {
            OceanParams p;
            p.constants = ctx.device.descriptor(ctx.buffer(constants_r));
            p.mask = ctx.device.descriptor(ctx.buffer(mask_r));
            p.grids = ctx.device.descriptor(ctx.buffer(grids_r));
            p.foam = ctx.device.descriptor(ctx.buffer(foam_r));
            p.vertices = ctx.device.descriptor(ctx.buffer(vertices_r));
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
            ctx.cmd.set_parameters(p);
            ctx.cmd.draw_indexed_indirect(ctx.buffer(indices_r), ctx.buffer(args_r), std::uint64_t{gate_draw} * 4);
        });
}

}  // namespace veach::render
