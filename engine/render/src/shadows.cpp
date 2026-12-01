#include "shadows.hpp"

#include <veach/core/env.hpp>
#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>

#include "gpu_cull.hpp"
#include "veach_render_shaders.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <numeric>
#include <string>

namespace veach::render {

namespace {

// Filtering and bias, in texels of each cascade (ADR 0095): measured on Bistro, the slice and the field.
constexpr float normal_offset_texels = 1.5f;
constexpr float depth_bias_texels = 0.5f;
constexpr float max_penumbra_texels = 6.0f;
constexpr float cascade_blend = 0.1f;  ///< the share of a cascade's far distance over which it blends into the next
/// A cascade's sphere is this many times its far distance: lookups at its rim (the filter, the normal offset) stay in.
constexpr float shadow_sphere_margin = 1.06f;
/// Casters whose bounding sphere is smaller than this many texels of a cascade are left out of it: their shadow
/// would be under a texel (the far cascades' small details).
constexpr float small_caster_texels = 0.35f;
/// Cascades with texels this coarse (m) draw their casters without the wind's sway (ADR 0133): a far tree's branches
/// move by less than a texel, and the sway's vertex work was most of the far cascades' cost in a forest.
constexpr float rigid_caster_texel_m = 0.1f;
/// A cached far cascade drawn without the wind holds while the camera moves less than this share of its far split
/// (VCH-170 round 2): what it holds changes only with the LODs and windows the batches pick by camera distance.
constexpr float quiet_move_share = 0.02f;
/// Instances whose whole bounding sphere is smaller than this many texels of a cascade cast nothing into it (ADR 0133):
/// a grass clump or a pebble in a far cascade, whose shadow would be a texel or two that flickers as the sun turns and
/// the grass sways.
constexpr float small_instance_texels = 2.5f;
constexpr float fade_share = 0.2f;  ///< the last cascade fades out over this share of the distance
/// A cached cascade's sphere is this many times its slice's: the camera can move by the difference before the cached
/// map stops covering the slice (12.5% wider texels in the far cascades, which are 35 cm and more at 2048^2).
constexpr float cache_radius_scale = 1.125f;
/// Rasterized bias on the casters (reverse-Z: negative pushes them away from the light), against the acne the
/// receiver's own offsets leave on steep slopes.
/// The texel grid's anchor: the render origin rounded to cells this wide (meters). A sun that turns by an angle moves
/// the grid against the scene by its distance from the anchor times that angle; anchored at the frame's own origin (a
/// planet's center, hundreds of kilometers away), a sun turning with the planet slid every cascade by a fraction of a
/// texel each frame, re-rasterizing thin casters (grass, leaves) into new shadow speckles every frame. Near the camera
/// the slide is a hundredth of a texel a frame.
constexpr double grid_anchor_m = 256.0;
/// A cached cascade's next map is drawn a strip a frame (VCH-214): the last cascade's in this many strips across its
/// x axis, the one before's in far_strips; fewer (at least min_strips) when the camera moves too fast for the map to
/// still cover the slice by the time it is whole. Whole redraws of the last cascade cost 11 to 15 ms of GPU in the
/// slice's forest at 2048^2, the one before 5 to 7.
constexpr std::uint32_t far_strips_last = 24;
constexpr std::uint32_t far_strips = 16;
constexpr std::uint32_t min_strips = 2;
/// The casters are not spread evenly over a map (a forest around the camera, open ground beyond), so a cycle's strips
/// are cut from what an earlier cycle's cost (their passes' GPU time, or without timestamps the meshlets they drew,
/// both known frames later) to cost about as much each; this share of each strip's weight is spread evenly, so a strip
/// that cost nothing still gets a width.
constexpr float strip_floor_share = 0.15f;
constexpr rhi::DepthBias caster_bias{.constant = 0, .slope = -1.5f, .clamp = 0.0f};

/// Mirrors PyramidParams in shaders/shadow_pyramids.slang.
struct alignas(16) PyramidParams {
    math::mat4 inverse_view_projection{1.0f};
    rhi::DescriptorHandle depth;
    rhi::DescriptorHandle shadows;
    rhi::DescriptorHandle pyramids;
    rhi::DescriptorHandle map;
    std::array<std::uint32_t, 2> size{};
    std::uint32_t mask_size = 0;
    std::uint32_t levels = 0;
    std::uint32_t layer_stride = 0;
    std::uint32_t count = 0;
    std::uint32_t level = 0;
    float margin_texels = 0.0f;
    float depth_margin = 0.0f;
    std::uint32_t first_layer = 0;
    std::uint32_t map_size = 0;
    std::uint32_t receivers = 0;
    std::uint32_t map_layer = 0;
    std::uint32_t receiver_layer = 0;
    std::uint32_t pad1 = 0;
    std::uint32_t pad2 = 0;
};
static_assert(rhi::parameters_match<PyramidParams>(veach_render_shaders::layout::shadow_pyramids,
                                                   {VEACH_PARAM(PyramidParams, inverse_view_projection),
                                                    VEACH_PARAM(PyramidParams, depth),
                                                    VEACH_PARAM(PyramidParams, shadows),
                                                    VEACH_PARAM(PyramidParams, pyramids),
                                                    VEACH_PARAM(PyramidParams, map),
                                                    VEACH_PARAM(PyramidParams, size),
                                                    VEACH_PARAM(PyramidParams, mask_size),
                                                    VEACH_PARAM(PyramidParams, levels),
                                                    VEACH_PARAM(PyramidParams, layer_stride),
                                                    VEACH_PARAM(PyramidParams, count),
                                                    VEACH_PARAM(PyramidParams, level),
                                                    VEACH_PARAM(PyramidParams, margin_texels),
                                                    VEACH_PARAM(PyramidParams, depth_margin),
                                                    VEACH_PARAM(PyramidParams, first_layer),
                                                    VEACH_PARAM(PyramidParams, map_size),
                                                    VEACH_PARAM(PyramidParams, receivers),
                                                    VEACH_PARAM(PyramidParams, map_layer),
                                                    VEACH_PARAM(PyramidParams, receiver_layer),
                                                    VEACH_PARAM(PyramidParams, pad1),
                                                    VEACH_PARAM(PyramidParams, pad2)}));

/// The map's layers: a cascade each, and a second one for each cached cascade (two per light), which draws its next
/// map a strip a frame while the other is looked up.
constexpr std::uint32_t max_map_layers = max_shadowed_lights * (max_shadow_cascades + 2);

/// Strips at most in a cycle.
constexpr std::uint32_t max_strips = 24;

/// The culling pyramids' level 0 has a texel per 16 x 16 texels of the map (16 to 256 per side), so a lookup's reach
/// (receiver_margin_texels) touches at most 2 x 2 of them.
constexpr std::uint32_t pyramid_texels = 16;
/// How far from its receiver a lookup reads the map, in texels: the blocker search and the widest PCF disk
/// (max_penumbra_texels), bilinear taps, the normal offset, and one texel to spare.
constexpr float receiver_margin_texels = max_penumbra_texels + 1.0f + normal_offset_texels + 1.5f;
/// How much farther from the light than its receiver a lookup's point may be: the normal offset, and one to spare.
constexpr float receiver_depth_margin_texels = normal_offset_texels + 1.0f;

float luminance(math::vec3 c) {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

}  // namespace

std::array<float, max_shadow_cascades> cascade_splits(float distance, std::uint32_t count) {
    count = std::clamp(count, 1u, max_shadow_cascades);
    std::array<float, max_shadow_cascades> splits{};
    float far = distance;
    for (std::uint32_t c = count; c-- > 0;) {
        splits.at(c) = far;
        far *= 0.25f;
    }
    return splits;
}

CascadeFit fit_cascade(const RenderView& view, const math::dvec3& origin, math::vec3 l, float near, float far,
                       std::uint32_t resolution, float toward_light, float radius_scale, math::vec3 lead) {
    // A sphere around the eye through everything `far` meters away or nearer (VCH-223): turning the camera changes
    // nothing in any cascade, its center or its texels. Fitted to the frustum's slice (the sphere on the view axis it
    // was), each turn moved every cascade and switched points between cascades of different texels by their view
    // depth: the shadows under the trees changed shape as the camera turned left and right. Points are looked up by
    // their distance (veach/shadows.slang), so a cascade serves a shell of distances, never a slice of view depths.
    static_cast<void>(near);
    const float radius = far * shadow_sphere_margin * radius_scale;
    const math::mat4 world_from_view = math::inverse(view.view);
    math::vec3 center = math::vec3(world_from_view[3]) + lead;

    // The light's axes depend only on its direction: turning the camera never rotates the map.
    l = math::normalize(l);
    const math::vec3 reference = std::abs(l.y) < 0.99f ? math::vec3(0.0f, 1.0f, 0.0f) : math::vec3(1.0f, 0.0f, 0.0f);
    const math::vec3 x = math::normalize(math::cross(reference, l));
    const math::vec3 y = math::cross(l, x);

    // Snap the center to a whole texel of a grid fixed in the render frame (in double: render space moves by whole
    // 64 m cells, which are not whole texels), through an anchor near the camera (grid_anchor_m).
    const float texel = 2.0f * radius / static_cast<float>(resolution);
    const math::dvec3 anchor = math::floor(origin / grid_anchor_m + 0.5) * grid_anchor_m;
    const math::dvec3 absolute = (origin - anchor) + math::dvec3(center);
    const auto snap = [&](math::vec3 axis) {
        const double u = math::dot(absolute, math::dvec3(axis));
        const double t = static_cast<double>(texel);
        return static_cast<float>(std::floor(u / t + 0.5) * t - u);
    };
    center += x * snap(x) + y * snap(y);

    // Depth: 0 at radius behind the center (away from the light), 1 at twice the radius toward it or `toward_light`
    // if farther; casters beyond are flattened onto 1 by shadow_vs.
    const float range = radius + std::max(2.0f * radius, toward_light);
    CascadeFit fit;
    fit.center = center;
    fit.x = x;
    fit.y = y;
    fit.radius = radius;
    fit.texel = texel;
    fit.depth_range = range;
    math::mat4 m(0.0f);
    const math::vec3 rows[3] = {x / radius, y / radius, l / range};
    const float offsets[3] = {-math::dot(center, x) / radius, -math::dot(center, y) / radius,
                              (radius - math::dot(center, l)) / range};
    for (int r = 0; r < 3; ++r) {
        m[0][r] = rows[r].x;
        m[1][r] = rows[r].y;
        m[2][r] = rows[r].z;
        m[3][r] = offsets[r];
    }
    m[3][3] = 1.0f;
    fit.clip_from_render = m;
    fit.planes = {math::vec4(x, radius - math::dot(center, x)), math::vec4(-x, radius + math::dot(center, x)),
                  math::vec4(y, radius - math::dot(center, y)), math::vec4(-y, radius + math::dot(center, y)),
                  math::vec4(l, radius - math::dot(center, l))};
    return fit;
}

CascadeFit rebase_cascade(CascadeFit fit, const math::dvec3& from, const math::dvec3& to) {
    // A point at p in the old render space is at p + d in the new one.
    const auto d = math::vec3(from - to);
    fit.center += d;
    fit.clip_from_render = fit.clip_from_render * math::translate(math::mat4(1.0f), -d);
    for (math::vec4& plane : fit.planes) {
        plane.w -= math::dot(math::vec3(plane), d);
    }
    return fit;
}

float cascade_slack(const CascadeFit& held, const CascadeFit& need, math::vec3 l, float margin_texels) {
    // The slice's sphere, and as far as its lookups reach, inside the held map (its square and its depth).
    const math::vec3 d = need.center - held.center;
    const float reach = need.radius + margin_texels * held.texel;
    return std::min(held.radius - std::max(std::abs(math::dot(d, held.x)), std::abs(math::dot(d, held.y))) - reach,
                    held.radius - need.radius + math::dot(d, l));
}

bool cascade_covers(const CascadeFit& held, const CascadeFit& need, math::vec3 l, float margin_texels) {
    return cascade_slack(held, need, l, margin_texels) >= 0.0f;
}

std::array<math::vec4, 6> receiver_planes(const RenderView& view, float near, float far, float margin) {
    // The box around the eye that holds the cascade's shell of distances (VCH-223): the same whichever way the camera
    // looks. Which receivers are in view is the receiver mask's job (shadow_pyramids.slang), from this frame's depth.
    static_cast<void>(near);
    const math::mat4 world_from_view = math::inverse(view.view);
    const math::vec3 eye = math::vec3(world_from_view[3]);
    const float reach = far * shadow_sphere_margin + margin;
    std::array<math::vec4, 6> planes{};
    for (int axis = 0; axis < 3; ++axis) {
        math::vec3 n(0.0f);
        n[axis] = 1.0f;
        planes.at(static_cast<std::size_t>(2 * axis)) = math::vec4(n, reach - eye[axis]);
        planes.at(static_cast<std::size_t>(2 * axis + 1)) = math::vec4(-n, reach + eye[axis]);
    }
    return planes;
}

std::vector<std::uint32_t> shadowed_lights(std::span<const RenderLight> lights, std::uint32_t max) {
    std::vector<std::uint32_t> found;
    for (std::uint32_t i = 0; i < lights.size(); ++i) {
        if (lights[i].kind == LightKind::directional && lights[i].reflected < 0 &&
            luminance(lights[i].radiance) > 0.0f && std::isfinite(luminance(lights[i].radiance))) {
            found.push_back(i);
        }
    }
    std::ranges::stable_sort(found, [&](std::uint32_t a, std::uint32_t b) {
        return luminance(lights[a].radiance) > luminance(lights[b].radiance);
    });
    found.resize(std::min<std::size_t>(found.size(), std::min(max, max_shadowed_lights)));
    return found;
}

namespace {

/// `strips` edges (-1 to 1 across a map) that cut what `measured` strips (cut at `edges`) cost into equal shares, each
/// measured strip's cost spread evenly over its width, plus strip_floor_share of the total spread over the map; even
/// strips without a measure.
std::array<float, max_strips + 1> balanced_edges(std::uint32_t strips, const std::array<float, max_strips + 1>* edges,
                                                 const std::array<float, max_strips>* costs, std::uint32_t measured) {
    std::array<float, max_strips + 1> out{};
    for (std::uint32_t i = 0; i <= strips; ++i) {
        out.at(i) = -1.0f + 2.0f * static_cast<float>(i) / static_cast<float>(strips);
    }
    if (edges == nullptr || costs == nullptr || measured == 0) {
        return out;
    }
    // Strips whose cost never came back (negative) cost the others' mean.
    std::array<float, max_strips> cost{};
    float known = 0.0f;
    std::uint32_t known_count = 0;
    for (std::uint32_t i = 0; i < measured; ++i) {
        if (costs->at(i) >= 0.0f) {
            known += costs->at(i);
            ++known_count;
        }
    }
    const float mean = known_count > 0 ? known / static_cast<float>(known_count) : 0.0f;
    float total = 0.0f;
    for (std::uint32_t i = 0; i < measured; ++i) {
        cost.at(i) = costs->at(i) >= 0.0f ? costs->at(i) : mean;
        total += cost.at(i);
    }
    if (!(total > 0.0f)) {
        return out;
    }
    std::array<float, max_strips> weight{};
    float sum = 0.0f;
    for (std::uint32_t i = 0; i < measured; ++i) {
        const float width = edges->at(i + 1) - edges->at(i);
        weight.at(i) = (1.0f - strip_floor_share) * cost.at(i) + strip_floor_share * total * width * 0.5f;
        sum += weight.at(i);
    }
    std::uint32_t k = 0;
    float before = 0.0f;  // the weight left of measured strip k
    for (std::uint32_t j = 1; j < strips; ++j) {
        const float target = sum * static_cast<float>(j) / static_cast<float>(strips);
        while (k + 1 < measured && before + weight.at(k) < target) {
            before += weight.at(k);
            ++k;
        }
        const float t = weight.at(k) > 0.0f ? std::clamp((target - before) / weight.at(k), 0.0f, 1.0f) : 0.0f;
        out.at(j) = std::max(edges->at(k) + t * (edges->at(k + 1) - edges->at(k)), out.at(j - 1));
    }
    out.at(0) = -1.0f;
    out.at(strips) = 1.0f;
    return out;
}

}  // namespace

struct ShadowRenderer::Impl {
    rhi::Device* device = nullptr;
    rhi::PipelineHandle cull_reset;
    rhi::PipelineHandle cull_instances;
    rhi::PipelineHandle cull_meshlets;
    rhi::PipelineHandle cull_recheck;
    rhi::PipelineHandle cull_args;
    rhi::PipelineHandle casters_opaque;
    rhi::PipelineHandle casters_masked;
    rhi::PipelineHandle receivers_clear;
    rhi::PipelineHandle receivers_mark;
    rhi::PipelineHandle pyramid_reduce;
    rhi::PipelineHandle occluders_build;
    rhi::SamplerHandle compare;

    struct Buffer {
        rhi::BufferHandle handle;
        std::uint64_t size = 0;
        bool written = false;
    };
    /// Per cascade (light slot x cascade): its culling's counters, records and draw lists (both phases').
    struct CascadeBuffers {
        Buffer counters;
        Buffer draw_args;
        Buffer dispatch_args;
        Buffer tasks;
        Buffer recheck_instances;
        Buffer recheck_meshlets;
        Buffer visible;
    };
    std::array<CascadeBuffers, max_shadowed_lights * max_shadow_cascades> cascades;
    /// Every cascade's receiver pyramid, then every cascade's occluder pyramid (shadow_pyramids.slang).
    Buffer pyramids;
    /// What each layer's occluder pyramid was built from: last frame's cascade, for phase 1's occlusion test.
    struct Previous {
        math::mat4 clip_from_render{1.0f};
        math::dvec3 origin{0.0};
        bool valid = false;
    };
    std::array<Previous, max_map_layers> previous{};  ///< by layer of the map
    /// A cached cascade (the far ones): the fit its map and occluder pyramid were last drawn whole with, in this
    /// frame's render space.
    struct Cached {
        CascadeFit fit;
        math::vec3 toward{0.0f};  ///< the light it was drawn for
        math::vec3 camera{0.0f};  ///< where the camera was (render space): batches pick LODs and windows by distance
        std::uint32_t map_layer = 0;  ///< the map's layer it is in
        bool stale = false;           ///< something over it changed since it was drawn: its next map is due
        bool valid = false;
    };
    std::array<Cached, max_shadowed_lights * max_shadow_cascades> cached{};
    /// A cached cascade's next map, drawn a strip a frame into its other layer on a fit held until it is whole.
    struct Cycle {
        CascadeFit fit;
        math::vec3 toward{0.0f};
        math::vec3 camera{0.0f};
        std::uint32_t map_layer = 0;
        std::uint32_t strip = 0;   ///< the next strip to draw
        std::uint32_t strips = 1;  ///< how many make the map
        std::uint64_t id = 0;
        std::array<float, max_strips + 1> edges{};  ///< the strips' edges across the map's x, in its radius, -1 to 1
        bool dirty = false;  ///< something changed after it began: the map it makes is stale at once
        bool active = false;
    };
    std::array<Cycle, max_shadowed_lights * max_shadow_cascades> cycles{};
    /// What each strip of a cascade's last two cycles drew, filled by readbacks frames later (shared with their
    /// callbacks, which may run after a cycle ended).
    struct StripSlot {
        std::uint64_t id = 0;  ///< the cycle (0: none)
        std::uint32_t strips = 0;
        std::uint32_t received = 0;
        bool timed = false;                         ///< costs are GPU ms (else meshlets)
        std::array<float, max_strips + 1> edges{};  ///< in units of the map's radius from its center, -1 to 1
        std::array<float, max_strips> costs{};
    };
    /// Three a cascade: cycles follow each other faster than their last strips' costs come back, so a new one takes
    /// the oldest slot that is not the one it was cut from.
    using StripCosts = std::array<std::array<StripSlot, 3>, max_shadowed_lights * max_shadow_cascades>;
    /// Strips drawn in frames whose GPU times have not come back yet (device frame index).
    struct DrawnStrip {
        std::uint64_t frame = 0;
        std::uint32_t layer = 0;
        std::uint64_t cycle = 0;
        std::uint32_t strip = 0;
        std::uint32_t count = 1;
    };
    std::vector<DrawnStrip> drawn_strips;
    bool timed = false;  ///< the device times passes: strips are balanced by GPU time
    std::shared_ptr<StripCosts> strip_costs = std::make_shared<StripCosts>();
    std::uint64_t next_cycle = 1;
    std::uint64_t recorded = 0;  ///< frames recorded: whose turn it is when two cycles run
    /// How fast each cached cascade's slice moves (the camera moving and turning): its sphere's center last frame
    /// (render space plus its origin) and its motion a frame, smoothed. A cycle's map is fitted where the slice will
    /// be, in fewer strips when it moves fast, and draws more strips a frame when the kept map is about to stop
    /// covering it.
    struct Motion {
        math::dvec3 center{0.0};
        math::vec3 velocity{0.0f};
        bool valid = false;
    };
    std::array<Motion, max_shadowed_lights * max_shadow_cascades> motion{};
    /// What the frame before rendered with: a cached cascade holds only while none of it changed.
    struct Last {
        std::uint64_t space_frame = 0;
        math::dvec3 origin{0.0};
        std::vector<std::uint32_t> lights;
        std::array<math::vec3, max_shadowed_lights> towards{};
        std::uint32_t resolution = 0;
        std::uint32_t cascade_count = 0;
        float distance = 0.0f;
        bool valid = false;
    };
    Last last;
    std::uint32_t pyramid_layers = 0;  ///< the layer count and size the occluder pyramids were built for
    std::uint32_t pyramid_size = 0;
    /// Per frame slot: a CullView per cascade, and the ShadowFrame the shading reads.
    std::vector<std::array<rhi::BufferHandle, max_shadowed_lights * max_shadow_cascades>> views;
    std::vector<rhi::BufferHandle> frames;

    /// The shadow maps: one depth32 2D array, a layer per cascade. One set serves every frame in flight (a set per
    /// frame slot measured no faster in Bistro and costs 64 MB more at 4 x 2048^2).
    struct Map {
        rhi::TextureHandle texture;
        std::uint32_t resolution = 0;
        std::uint32_t layers = 0;
        bool written = false;
    };
    Map map;

    Impl() = default;
    ~Impl() {
        if (device == nullptr) {
            return;
        }
        for (CascadeBuffers& c : cascades) {
            for (Buffer* b : {&c.counters, &c.draw_args, &c.dispatch_args, &c.tasks, &c.recheck_instances,
                              &c.recheck_meshlets, &c.visible}) {
                if (b->handle.is_valid()) {
                    device->destroy(b->handle);
                }
            }
        }
        if (pyramids.handle.is_valid()) {
            device->destroy(pyramids.handle);
        }
        for (const auto& slot : views) {
            for (const rhi::BufferHandle b : slot) {
                if (b.is_valid()) {
                    device->destroy(b);
                }
            }
        }
        for (const rhi::BufferHandle b : frames) {
            device->destroy(b);
        }
        if (map.texture.is_valid()) {
            device->destroy(map.texture);
        }
        if (compare.is_valid()) {
            device->destroy(compare);
        }
        for (rhi::PipelineHandle* p :
             {&cull_reset, &cull_instances, &cull_meshlets, &cull_recheck, &cull_args, &casters_opaque, &casters_masked,
              &receivers_clear, &receivers_mark, &pyramid_reduce, &occluders_build}) {
            if (p->is_valid()) {
                device->destroy(*p);
            }
        }
    }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    /// `b` holds at least `size` bytes. `keep`: a grown buffer is a new one, its contents undefined (`written` false).
    Result<> ensure(Buffer& b, std::uint64_t size, rhi::BufferUsage usage, std::uint32_t stride, const char* name) {
        size = std::max<std::uint64_t>(size, 16);
        if (b.handle.is_valid() && b.size >= size) {
            return {};
        }
        if (b.handle.is_valid()) {
            device->destroy(b.handle);
            b.handle = {};
        }
        const std::uint64_t grown = b.size == 0 ? size : std::max(size, b.size + b.size / 2);
        auto buffer = device->create_buffer({.size = grown, .usage = usage, .debug_name = name, .stride = stride});
        if (!buffer) {
            b.size = 0;
            return std::unexpected(buffer.error());
        }
        b.handle = *buffer;
        b.size = grown;
        b.written = false;
        return {};
    }

    GraphResource import(RenderGraph& graph, Buffer& b, const char* name) {
        const GraphResource r =
            graph.import(b.handle, name, b.written ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined,
                         rhi::ResourceState::shader_read);
        b.written = true;
        return r;
    }

    Result<> ensure_map(std::uint32_t resolution, std::uint32_t layers) {
        if (map.texture.is_valid() && map.resolution == resolution && map.layers == layers) {
            return {};
        }
        if (map.texture.is_valid()) {
            device->destroy(map.texture);
            map.texture = {};
        }
        auto texture = device->create_texture({.width = resolution,
                                               .height = resolution,
                                               .format = rhi::Format::depth32_float,
                                               .usage = rhi::TextureUsage::depth_target | rhi::TextureUsage::sampled,
                                               .debug_name = "sun shadow maps",
                                               .type = rhi::TextureType::d2_array,
                                               .layers = layers});
        if (!texture) {
            map.resolution = map.layers = 0;
            return std::unexpected(texture.error());
        }
        map.texture = *texture;
        map.resolution = resolution;
        map.layers = layers;
        map.written = false;
        return {};
    }
};

ShadowRenderer::ShadowRenderer() : impl_(std::make_unique<Impl>()) {}

ShadowRenderer::~ShadowRenderer() = default;

Result<> ShadowRenderer::prepare(rhi::Device& device, const SceneShaders& shaders) {
    Impl& s = *impl_;
    s.device = &device;
    for (const auto& [library, entry, group, out] :
         {std::tuple{&veach_render_shaders::gpu_cull(), "cull_reset", std::array<std::uint32_t, 3>{64, 1, 1},
                     &s.cull_reset},
          std::tuple{&veach_render_shaders::gpu_cull(), "cull_instances", std::array<std::uint32_t, 3>{64, 1, 1},
                     &s.cull_instances},
          std::tuple{&veach_render_shaders::gpu_cull(), "cull_meshlets", std::array<std::uint32_t, 3>{64, 1, 1},
                     &s.cull_meshlets},
          std::tuple{&veach_render_shaders::gpu_cull(), "cull_recheck_meshlets", std::array<std::uint32_t, 3>{64, 1, 1},
                     &s.cull_recheck},
          std::tuple{&veach_render_shaders::gpu_cull(), "cull_args", std::array<std::uint32_t, 3>{1, 1, 1},
                     &s.cull_args},
          std::tuple{&veach_render_shaders::shadow_pyramids(), "receivers_clear",
                     std::array<std::uint32_t, 3>{64, 1, 1}, &s.receivers_clear},
          std::tuple{&veach_render_shaders::shadow_pyramids(), "receivers_mark",
                     std::array<std::uint32_t, 3>{16, 16, 1}, &s.receivers_mark},
          std::tuple{&veach_render_shaders::shadow_pyramids(), "pyramid_reduce", std::array<std::uint32_t, 3>{8, 8, 1},
                     &s.pyramid_reduce},
          std::tuple{&veach_render_shaders::shadow_pyramids(), "occluders_build", std::array<std::uint32_t, 3>{8, 8, 1},
                     &s.occluders_build}}) {
        auto pipeline = device.create_compute_pipeline({library, entry, group, std::string("shadow ") + entry});
        if (!pipeline) {
            return std::unexpected(pipeline.error());
        }
        *out = *pipeline;
    }
    for (const auto& [vertex, fragment, out] : {std::tuple{"shadow_vs_opaque", "shadow_fs", &s.casters_opaque},
                                                std::tuple{"shadow_vs", "shadow_fs_masked", &s.casters_masked}}) {
        rhi::GraphicsPipelineDesc desc;
        desc.library = &shaders.visibility;
        desc.vertex_entry = vertex;
        desc.fragment_entry = fragment;
        desc.depth_format = rhi::Format::depth32_float;
        desc.depth_test = true;
        desc.depth_write = true;
        desc.depth_compare = rhi::CompareOp::greater;  // reverse-Z: nearer the light is greater
        desc.cull = rhi::CullMode::none;               // every surface casts from both sides, as in photo mode
        desc.depth_bias = caster_bias;
        desc.debug_name = std::string("shadow casters ") + fragment;
        auto pipeline = device.create_graphics_pipeline(desc);
        if (!pipeline) {
            return std::unexpected(pipeline.error());
        }
        *out = *pipeline;
    }
    auto sampler = device.create_sampler(
        {.filter = rhi::Filter::linear, .address = rhi::AddressMode::clamp, .compare = rhi::CompareOp::greater_equal});
    if (!sampler) {
        return std::unexpected(sampler.error());
    }
    s.compare = *sampler;
    for (std::uint32_t i = 0; i < device.frames_in_flight(); ++i) {
        auto frame = device.create_buffer({.size = sizeof(ShadowFrame),
                                           .memory = rhi::MemoryType::upload,
                                           .debug_name = "shadow frame",
                                           .stride = sizeof(ShadowFrame)});
        if (!frame) {
            return std::unexpected(frame.error());
        }
        s.frames.push_back(*frame);
        s.views.emplace_back();
        for (rhi::BufferHandle& view : s.views.back()) {
            auto buffer = device.create_buffer({.size = sizeof(CullView),
                                                .memory = rhi::MemoryType::upload,
                                                .debug_name = "shadow cull view",
                                                .stride = sizeof(CullView)});
            if (!buffer) {
                return std::unexpected(buffer.error());
            }
            view = *buffer;
        }
    }
    return {};
}

ShadowRenderer::Output ShadowRenderer::record(RenderGraph& graph, const FrameContext& frame, const RenderView& view,
                                              const RealtimeScene& scene, GraphResource depth,
                                              const math::mat4& inverse_depth_projection, CullStats& stats) {
    VEACH_ZONE("ShadowRenderer::record");
    Impl& s = *impl_;
    const std::uint32_t slot = s.device->current_frame().slot % static_cast<std::uint32_t>(s.frames.size());
    Output out{.frame = s.frames.at(slot)};
    ++s.recorded;
    {
        // The strips' GPU times, once their frame has completed (VCH-214).
        const rhi::FrameTimings timings = s.device->last_frame_timings();
        s.timed = !timings.passes.empty();
        std::erase_if(s.drawn_strips, [&](const Impl::DrawnStrip& d) {
            if (d.frame > timings.frame && d.frame + 16 > s.device->current_frame().index) {
                return false;
            }
            if (d.frame == timings.frame && s.timed) {
                const std::string casters = std::format("shadow {}: casters", d.layer);
                float ms = 0.0f;
                for (const rhi::PassTiming& pass : timings.passes) {
                    if (pass.name.starts_with(casters)) {
                        ms += static_cast<float>(pass.gpu_ms);
                    }
                }
                for (Impl::StripSlot& slot : s.strip_costs->at(d.layer)) {
                    for (std::uint32_t k = d.strip;
                         slot.id == d.cycle && slot.timed && k < d.strip + d.count && k < slot.strips; ++k) {
                        slot.costs.at(k) = ms / static_cast<float>(d.count);
                        ++slot.received;
                    }
                }
            }
            return true;
        });
    }

    ShadowFrame shadow;
    shadow.map = s.device->null_descriptor(rhi::DescriptorKind::texture_2d_array);
    shadow.compare = s.device->descriptor(s.compare);
    const SunShadows& settings = view.shadows;
    const std::vector<std::uint32_t> lights = scene.instance_count == 0 || !(settings.distance > 0.0f)
                                                  ? std::vector<std::uint32_t>{}
                                                  : shadowed_lights(frame.world.lights, settings.suns);
    const std::uint32_t cascade_count = std::clamp(settings.cascades, 1u, max_shadow_cascades);
    const std::uint32_t resolution = std::clamp(settings.resolution, 256u, 4096u);
    const auto layers = static_cast<std::uint32_t>(lights.size()) * cascade_count;
    // The last two of three or four cascades are cached, each with a second layer of the map (VCH-214).
    const std::uint32_t first_cached = cascade_count >= 3 ? cascade_count - 2 : cascade_count;
    const std::uint32_t cached_per_light = cascade_count - first_cached;
    const std::uint32_t map_layers = layers + static_cast<std::uint32_t>(lights.size()) * cached_per_light;
    const auto write_frame = [&] {
        if (void* mapped = s.device->map(out.frame); mapped != nullptr) {
            std::memcpy(mapped, &shadow, sizeof(shadow));
        }
    };
    if (layers == 0) {
        stats.shadow_meshlets_drawn.clear();
        for (Impl::Previous& p : s.previous) {
            p.valid = false;
        }
        for (Impl::Cached& c : s.cached) {
            c.valid = false;
        }
        for (Impl::Cycle& c : s.cycles) {
            c.active = false;
        }
        s.last.valid = false;
        write_frame();
        return out;
    }
    Impl::Map& maps = s.map;
    if (auto ready = s.ensure_map(resolution, map_layers); !ready) {
        log::error("render", ready.error());
        write_frame();
        return out;
    }

    // The culling (ADR 0100): the receivers this frame's pixels look up in each cascade (from the camera's depth),
    // and occlusion from the light in two phases, as the camera's (ADR 0093): phase 1 tests last frame's map of the
    // cascade, phase 2 what phase 1 rejected against this frame's. VEACH_SHADOW_NO_RECEIVERS=1 and
    // VEACH_SHADOW_NO_OCCLUSION=1 turn either off, to compare.
    // The depth's size is copied: imports below may grow the graph's resource list and move its descriptors.
    const rhi::TextureDesc* depth_desc = graph.texture_desc(depth);
    const math::uvec2 depth_size =
        depth_desc != nullptr ? math::uvec2(depth_desc->width, depth_desc->height) : math::uvec2(0u);
    const bool masked = depth_desc != nullptr && !env_is_one("VEACH_SHADOW_NO_RECEIVERS");
    const bool occlusion = !env_is_one("VEACH_SHADOW_NO_OCCLUSION");
    const std::uint32_t pyramid_size = std::clamp(std::bit_floor(resolution / pyramid_texels), 16u, 256u);
    const auto pyramid_levels = static_cast<std::uint32_t>(std::bit_width(pyramid_size));
    const std::uint32_t layer_stride = (4 * pyramid_size * pyramid_size - 1) / 3;  // every level, 1 x 1 included
    const std::uint32_t phases = occlusion ? 2 : 1;

    // Draw lists: the camera's layout (the same capacities), for each phase (cull_reset clears both phases' records).
    std::uint32_t meshlets = 0;
    std::array<std::uint32_t, draw_list_count> list_offsets{};
    for (std::uint32_t l = 0; l < draw_list_count; ++l) {
        list_offsets.at(l) = meshlets;
        meshlets += scene.list_capacity.at(l);
    }
    constexpr rhi::BufferUsage rw = rhi::BufferUsage::storage;
    constexpr auto u32 = static_cast<std::uint32_t>(sizeof(std::uint32_t));
    constexpr auto u64 = static_cast<std::uint32_t>(2 * sizeof(std::uint32_t));
    for (std::uint32_t k = 0; k < layers; ++k) {
        Impl::CascadeBuffers& c = s.cascades.at(k);
        for (const Result<>& ready :
             {s.ensure(c.counters, counter_count * u32, rw, u32, "shadow cull counters"),
              s.ensure(c.draw_args, 2 * draw_list_count * sizeof(rhi::DrawIndirectArgs),
                       rw | rhi::BufferUsage::indirect | rhi::BufferUsage::copy_src, u32, "shadow draw args"),
              s.ensure(c.dispatch_args, 4 * dispatch_record, rw | rhi::BufferUsage::indirect, u32,
                       "shadow dispatch args"),
              s.ensure(c.tasks, std::uint64_t{phases} * scene.task_count * u64, rw, u64, "shadow cull tasks"),
              s.ensure(c.recheck_instances, occlusion ? std::uint64_t{scene.instance_count} * u32 : 0, rw, u32,
                       "shadow recheck instances"),
              s.ensure(c.recheck_meshlets, occlusion ? std::uint64_t{meshlets} * u64 : 0, rw, u64,
                       "shadow recheck meshlets"),
              s.ensure(c.visible, std::uint64_t{phases} * meshlets * u64, rw, u64, "shadow draw lists")}) {
            if (!ready) {
                log::error("render", ready.error());
                write_frame();
                return out;
            }
        }
    }
    if (masked || occlusion) {
        if (auto ready = s.ensure(s.pyramids, (std::uint64_t{layers} + map_layers) * layer_stride * u32, rw, u32,
                                  "shadow culling pyramids");
            !ready) {
            log::error("render", ready.error());
            write_frame();
            return out;
        }
    }
    // Last frame's occluder pyramids serve phase 1 only if they were built for these layers in this buffer.
    const bool pyramids_kept = s.pyramids.written && s.pyramid_layers == map_layers && s.pyramid_size == pyramid_size;
    if (!pyramids_kept || !maps.written) {
        for (Impl::Cached& c : s.cached) {
            c.valid = false;  // a cached map or pyramid is gone
        }
        for (Impl::Cycle& c : s.cycles) {
            c.active = false;
        }
    }
    s.pyramid_layers = map_layers;
    s.pyramid_size = pyramid_size;

    const GraphResource map = graph.import(
        maps.texture, "sun shadow maps", maps.written ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined,
        rhi::ResourceState::shader_read);
    maps.written = true;
    out.map = map;
    shadow.map = s.device->descriptor(maps.texture);
    shadow.light_count = static_cast<std::uint32_t>(lights.size());
    shadow.cascade_count = cascade_count;
    shadow.fade_end = settings.distance;
    shadow.fade_start = settings.distance * (1.0f - fade_share);
    shadow.resolution = static_cast<float>(resolution);
    shadow.normal_offset = normal_offset_texels;
    shadow.depth_bias = depth_bias_texels;
    shadow.max_penumbra = max_penumbra_texels;
    shadow.blend = cascade_blend;
    {
        // The eye: cascades are picked by the distance from it (VCH-223).
        const math::mat4 world_from_view = math::inverse(view.view);
        shadow.view_axis = math::vec4(math::vec3(world_from_view[3]), 0.0f);
    }

    const std::array<float, max_shadow_cascades> splits = cascade_splits(settings.distance, cascade_count);
    shadow.splits = math::vec4(splits[0], splits[1], splits[2], splits[3]);
    const GraphResource instances = scene.instances;
    const rhi::BufferHandle materials = scene.materials;
    const std::array<std::uint32_t, draw_list_count> list_capacity = scene.list_capacity;
    const rhi::DescriptorHandle null_texture = s.device->null_descriptor(rhi::DescriptorKind::texture);
    // Every cascade's culling runs in the same compute passes (a dispatch per cascade, on buffers of its own): twenty
    // small dependent passes cost more in pipeline drains than their work.
    struct Cascade {
        std::uint32_t layer = 0;      ///< the cascade (light slot x cascade_count + cascade): its buffers and stats
        std::uint32_t map_layer = 0;  ///< the map's layer it draws into
        CascadeFit fit;
        bool masked = false;      ///< culled by this frame's receivers (not drawn whole for the cache)
        bool clear = true;        ///< its layer starts empty (not the next strip of one being drawn)
        std::uint64_t cycle = 0;  ///< a strip of this cycle's map (0: not a strip)
        std::uint32_t strip = 0;
        std::uint32_t strip_count = 1;  ///< strips drawn together
        GraphResource view;
        GraphResource counters;
        GraphResource draw_args;
        GraphResource dispatch_args;
        GraphResource tasks;
        GraphResource recheck_instances;
        GraphResource recheck_meshlets;
        GraphResource visible;
    };
    std::vector<Cascade> cascades;
    const math::dvec3 origin = frame.world.space.origin;
    // Cached cascades (the last two of three or four): while nothing moved since the frame before, in the scene, the
    // render frame or the lights, a far cascade is drawn whole once, then kept while its map still covers the slice
    // it serves. Their spheres are cache_radius_scale times the slice's, always, so their texels never change size.
    std::array<math::vec3, max_shadowed_lights> towards{};
    for (std::uint32_t light = 0; light < lights.size(); ++light) {
        towards.at(light) = -frame.world.lights.at(lights[light]).direction;
    }
    // While anything over a cached cascade changes (streaming, the craft, the camera moving, the sun turning), it is
    // kept and its next map is drawn a strip a frame into its second layer, then swapped in when whole (VCH-214):
    // redrawing it whole cost 5 to 15 ms of GPU on the frames it was due. The view (render frame, lights, resolution)
    // must be the same; render space moving to another cell carries the cached fits along (rebase_cascade).
    static const bool no_cache = env_is_one("VEACH_SHADOW_NO_CACHE");
    static const bool log_cache = env_is_one("VEACH_SHADOW_LOG");
    const bool same_view = !no_cache && s.last.valid && s.last.space_frame == frame.world.space.frame &&
                           s.last.lights == lights && s.last.resolution == resolution &&
                           s.last.cascade_count == cascade_count && s.last.distance == settings.distance;
    const bool stable = same_view && scene.still && s.last.towards == towards;
    const math::dvec3 last_origin = s.last.origin;
    s.last = {.space_frame = frame.world.space.frame,
              .origin = origin,
              .lights = lights,
              .towards = towards,
              .resolution = resolution,
              .cascade_count = cascade_count,
              .distance = settings.distance,
              .valid = true};
    stats.shadow_meshlets_drawn.resize(layers);
    std::uint32_t complete_layers = 0;  ///< a bit per cascade whose map holds every caster (ShadowFrame::view_axis.w)
    for (std::uint32_t light = 0; light < lights.size(); ++light) {
        shadow.lights.at(light) = lights[light];
        const math::vec3 toward = towards.at(light);
        for (std::uint32_t c = 0; c < cascade_count; ++c) {
            const std::uint32_t layer = light * cascade_count + c;
            // Receivers: the slice of view depths this cascade serves, from where the previous one starts blending
            // into it. Its depth reaches the shadow distance toward the light, so casters between the cascade and the
            // light keep their depth order (occlusion) rather than all flattening onto its near plane.
            const float near = c == 0 ? view.near_plane : splits.at(c - 1) * (1.0f - cascade_blend);
            const bool cacheable = c >= first_cached;
            const CascadeFit fit = fit_cascade(view, origin, toward, near, splits.at(c), resolution, settings.distance,
                                               cacheable ? cache_radius_scale : 1.0f);
            // What this frame draws of the cascade: nothing (kept), the whole of it, or a strip of its next map.
            struct Draw {
                CascadeFit fit;
                std::uint32_t map_layer = 0;
                bool whole = false;  ///< every caster of the map, not only this frame's receivers'
                bool clear = true;
                std::uint32_t strip = 0;
                std::uint32_t strips = 1;
                float lo = -1.0f;  ///< the strip's edges across the map's x, in its radius
                float hi = 1.0f;
                std::uint64_t cycle = 0;
                std::uint32_t count = 1;  ///< strips drawn together
            };
            std::optional<Draw> draw;
            CascadeFit used = fit;
            std::uint32_t used_layer = layer;
            // Whether the map read this frame holds every caster in its sphere, not only those of this frame's
            // receivers: a kept far cascade (drawn whole, or swapped in whole from its strips). The sky occlusion
            // looks points the camera does not see up in it (sky_sunlit, sky_occlusion.slang).
            bool complete = !masked;
            if (!cacheable) {
                draw = Draw{.fit = fit, .map_layer = layer};
            } else {
                Impl::Cached& cache = s.cached.at(layer);
                Impl::Cycle& cycle = s.cycles.at(layer);
                // The cascade's two layers: its own and one past every cascade's.
                const std::uint32_t second = layers + light * cached_per_light + (c - first_cached);
                if (cache.map_layer != layer && cache.map_layer != second) {
                    cache.map_layer = layer;
                }
                if (!same_view) {
                    cache.valid = false;
                    cycle.active = false;
                } else if (last_origin != origin) {
                    const auto moved = math::vec3(last_origin - origin);
                    cache.fit = rebase_cascade(cache.fit, last_origin, origin);
                    cache.camera += moved;
                    cycle.fit = rebase_cascade(cycle.fit, last_origin, origin);
                    cycle.camera += moved;
                }
                const CascadeFit need =
                    fit_cascade(view, origin, toward, near, splits.at(c), resolution, settings.distance);
                Impl::Motion& motion = s.motion.at(layer);
                const math::dvec3 center = origin + math::dvec3(need.center);
                motion.velocity = same_view && motion.valid
                                      ? 0.5f * motion.velocity + 0.5f * math::vec3(center - motion.center)
                                      : math::vec3(0.0f);
                motion.center = center;
                motion.valid = true;
                const float speed = math::length(motion.velocity);
                const bool turned = math::dot(toward, cache.toward) <= 0.9999996f;
                // Quiet (VCH-170 round 2): a cascade drawn without the wind (its texels too coarse for the sway) holds,
                // whatever the swaying foliage does, while the batches are the same, the camera has not moved far, and
                // nothing the CPU draws changed where it could cast into the map (along the light through its sphere),
                // left of `x_end` across it (meters from its center).
                math::vec4 blocker{0.0f};  // the first change that reached the map (VEACH_SHADOW_LOG)
                const auto quiet_over = [&](const CascadeFit& held, math::vec3 held_toward, math::vec3 camera,
                                            float x_end) {
                    if (!same_view || math::dot(toward, held_toward) <= 0.9999996f || !scene.batches_same ||
                        scene.changed_all || held.texel < rigid_caster_texel_m ||
                        math::length(view.position - camera) > quiet_move_share * splits.at(c)) {
                        return false;
                    }
                    for (const math::vec4& sphere : scene.changed) {
                        const math::vec3 d = math::vec3(sphere) - held.center;
                        const float along = math::dot(d, toward);
                        const float reach = 1.415f * held.radius + sphere.w;  // the square map's corners
                        if (math::length(d - along * toward) <= reach && along >= -reach &&
                            math::dot(d, held.x) - sphere.w <= x_end) {
                            blocker = sphere;
                            return false;
                        }
                    }
                    return true;
                };
                const bool quiet =
                    cache.valid && quiet_over(cache.fit, cache.toward, cache.camera, 2.0f * cache.fit.radius);
                // Nothing the cached map holds changed this frame.
                const bool fresh = (stable && !turned) || quiet;
                if (log_cache && cache.valid && !fresh) {
                    log::info(
                        "render",
                        "shadow {}: changed: view {} turned {} batches {} all {} changed {} moved {:.2f} m; a change "
                        "{:.0f} m from the camera, {:.1f} m across; strip {} of {}",
                        layer, same_view, turned, scene.batches_same, scene.changed_all, scene.changed.size(),
                        math::length(view.position - cache.camera), math::length(math::vec3(blocker) - view.position),
                        2.0f * blocker.w, cycle.active ? cycle.strip : 0, cycle.active ? cycle.strips : 0);
                }
                // A change after a cycle started over a strip it already drew: the map it makes is stale.
                if (cycle.active && cycle.strip > 0 && !(stable && !turned) && !cycle.dirty) {
                    cycle.dirty = !quiet_over(cycle.fit, cycle.toward, cycle.camera,
                                              cycle.edges.at(cycle.strip) * cycle.fit.radius);
                }
                if (!(cache.valid && cascade_covers(cache.fit, need, toward, receiver_margin_texels + 1.0f))) {
                    // Nothing kept covers the slice (the first frames, the view changed, the camera turned or moved
                    // past the margin): drawn whole now, and kept. On a frame the view changed it was drawn for this
                    // frame's receivers alone and drawn whole again on the next: the sky occlusion, which looks up
                    // points the camera does not see, lit a cave's chamber on that first frame (VCH-223).
                    if (log_cache) {
                        log::info("render", "shadow {}: drawn whole: view {} kept {} (a cycle at strip {} of {})",
                                  layer, same_view, cache.valid, cycle.active ? cycle.strip : 0,
                                  cycle.active ? cycle.strips : 0);
                    }
                    cycle.active = false;
                    draw = Draw{.fit = fit, .map_layer = cache.map_layer, .whole = !no_cache};
                    cache = {.fit = fit,
                             .toward = toward,
                             .camera = view.position,
                             .map_layer = cache.map_layer,
                             .valid = !no_cache};
                    used_layer = cache.map_layer;
                } else {
                    used = cache.fit;
                    used_layer = cache.map_layer;
                    cache.stale = cache.stale || !fresh;
                    if (!cycle.active && cache.stale) {
                        // The next map: fitted where the camera will be halfway through its use (from the cycle's end
                        // to the next one's), in fewer strips when the camera is too fast for the margin to cover that.
                        const float margin =
                            (cache_radius_scale - 1.0f) * need.radius - (receiver_margin_texels + 1.0f) * fit.texel;
                        const std::uint32_t most = c + 1 == cascade_count ? far_strips_last : far_strips;
                        std::uint32_t strips = most;
                        if (speed > 0.0f && margin > 0.0f) {
                            strips = static_cast<std::uint32_t>(std::clamp(
                                1.6f * margin / speed, static_cast<float>(min_strips), static_cast<float>(most)));
                        }
                        math::vec3 lead = motion.velocity * (1.5f * static_cast<float>(strips));
                        if (const float l = math::length(lead); l > 0.9f * margin) {
                            lead *= std::max(0.9f * margin, 0.0f) / l;
                        }
                        // Cut from the last cycle whose strips' costs came back.
                        auto& slots = s.strip_costs->at(layer);
                        const Impl::StripSlot* measured = nullptr;
                        for (const Impl::StripSlot& candidate : slots) {
                            // Most strips' costs back (a frame's GPU times are sometimes missed): the rest are
                            // taken as their mean.
                            if (candidate.id != 0 && candidate.received * 4 >= candidate.strips * 3 &&
                                (measured == nullptr || candidate.id > measured->id)) {
                                measured = &candidate;
                            }
                        }
                        const std::uint64_t id = s.next_cycle++;
                        cycle = {.fit = fit_cascade(view, origin, toward, near, splits.at(c), resolution,
                                                    settings.distance, cache_radius_scale, lead),
                                 .toward = toward,
                                 .camera = view.position,
                                 .map_layer = cache.map_layer == layer ? second : layer,
                                 .strips = strips,
                                 .id = id,
                                 .edges = balanced_edges(strips, measured != nullptr ? &measured->edges : nullptr,
                                                         measured != nullptr ? &measured->costs : nullptr,
                                                         measured != nullptr ? measured->strips : 0),
                                 .active = true};
                        // Its measures go to the oldest slot but the one just used.
                        Impl::StripSlot* next = nullptr;
                        for (Impl::StripSlot& candidate : slots) {
                            if (&candidate != measured && (next == nullptr || candidate.id < next->id)) {
                                next = &candidate;
                            }
                        }
                        *next = {.id = id, .strips = strips, .timed = s.timed, .edges = cycle.edges};
                        next->costs.fill(-1.0f);
                        if (log_cache) {
                            log::info("render", "shadow {}: a map in {} strips, cut from {}", layer, strips,
                                      measured != nullptr
                                          ? std::format("cycle {} ({} of {} strips measured, {})", measured->id,
                                                        measured->received, measured->strips,
                                                        measured->timed ? "GPU ms" : "meshlets")
                                          : std::string("nothing (even)"));
                        }
                    }
                    if (cycle.active) {
                        // Strips this frame: one, or as many as it takes to finish before the kept map stops
                        // covering the slice, at the speed it moves.
                        std::uint32_t count = 1;
                        bool short_of_time = false;
                        const std::uint32_t left = cycle.strips - cycle.strip;
                        if (speed > 0.0f) {
                            const float slack = cascade_slack(cache.fit, need, toward, receiver_margin_texels + 1.0f);
                            const float frames = std::max(std::floor(slack / speed), 1.0f);
                            short_of_time = frames < 2.0f * static_cast<float>(left);
                            if (frames < static_cast<float>(left) && left > 1) {
                                count = std::min(
                                    left, static_cast<std::uint32_t>(std::ceil(static_cast<float>(left) / frames)));
                            }
                        }
                        // A light's two cached cascades both drawing take turns, a frame each (a frame pays for one
                        // strip), unless one is short of time.
                        const std::uint32_t other =
                            cached_per_light == 2 ? (c == first_cached ? layer + 1 : layer - 1) : layer;
                        const bool waits =
                            other != layer && s.cycles.at(other).active && !short_of_time && (s.recorded + c) % 2 != 0;
                        if (!waits) {
                            draw = Draw{.fit = cycle.fit,
                                        .map_layer = cycle.map_layer,
                                        .whole = true,
                                        .clear = cycle.strip == 0,
                                        .strip = cycle.strip,
                                        .strips = cycle.strips,
                                        .lo = cycle.edges.at(cycle.strip),
                                        .hi = cycle.edges.at(cycle.strip + count),
                                        .cycle = cycle.id,
                                        .count = count};
                            if (log_cache && count > 1) {
                                log::info(
                                    "render",
                                    "shadow {}: strips {} to {} of {} on one frame (the kept map covers {:.0f} m more)",
                                    layer, cycle.strip, cycle.strip + count - 1, cycle.strips,
                                    cascade_slack(cache.fit, need, toward, receiver_margin_texels + 1.0f));
                            }
                            cycle.strip += count - 1;
                            if (++cycle.strip == cycle.strips) {
                                cycle.active = false;
                                if (cascade_covers(cycle.fit, need, toward, receiver_margin_texels + 1.0f)) {
                                    // Whole: swapped in this frame. Changes it missed make it stale at once.
                                    cache = {.fit = cycle.fit,
                                             .toward = cycle.toward,
                                             .camera = cycle.camera,
                                             .map_layer = cycle.map_layer,
                                             .stale = cycle.dirty,
                                             .valid = true};
                                    used = cache.fit;
                                    used_layer = cache.map_layer;
                                }
                                cycle.dirty = false;
                            }
                        }
                    }
                }
                complete = complete || cache.valid;
            }
            if (complete) {
                complete_layers |= 1u << layer;
            }
            shadow.cascades.at(layer) = {
                .clip_from_render = used.clip_from_render,
                .scale = math::vec4(used.texel, used.depth_range, used.radius, static_cast<float>(used_layer))};
            if (!draw) {
                stats.shadow_meshlets_drawn.at(layer) = 0;  // its map and occluder pyramid stay as they are
                continue;
            }
            // Phase 1's occluders: the last map drawn into this layer, its view moved into this frame's render space
            // (for a map's first strip, the one before it there: phase 2 tests what it hid against this frame's own).
            Impl::Previous& previous = s.previous.at(draw->map_layer);
            const bool occlude = occlusion && pyramids_kept && previous.valid;
            const math::mat4 occlusion_view_projection =
                occlude ? previous.clip_from_render *
                              math::translate(math::mat4(1.0f), math::vec3(origin - previous.origin))
                        : draw->fit.clip_from_render;
            previous = {.clip_from_render = draw->fit.clip_from_render, .origin = origin, .valid = occlusion};
            const bool receivers = masked && !draw->whole;
            const CascadeFit& f = draw->fit;
            CullView cull{
                .view_projection = f.clip_from_render,
                .occlusion_view_projection = occlusion_view_projection,
                .planes = f.planes,
                .camera = math::vec4(f.center, 0.0f),
                .screen = {resolution, resolution},
                .flags = cull_shadow_view | (receivers ? cull_receivers : 0u) | (occlude ? cull_previous_hiz : 0u),
                .instance_count = scene.instance_count,
                .phase_stride = meshlets,
                .task_capacity = scene.task_count,
                .receiver_base = layer * layer_stride,
                .pyramid_size = pyramid_size,
                .pyramid_levels = pyramid_levels,
                .receiver_planes = receiver_planes(view, near, splits.at(c),
                                                   (max_penumbra_texels + normal_offset_texels + 2.0f) * f.texel),
                .sweep = math::vec4(-toward, small_caster_texels * f.texel),
                .occluder_base = (layers + draw->map_layer) * layer_stride,
                .instance_radius = small_instance_texels * f.texel};
            if (draw->whole) {
                // Every receiver the slice may hold later: the slice planes widened to the whole cached sphere.
                cull.receiver_planes = receiver_planes(view, near, splits.at(c), 2.0f * f.radius);
            }
            if (draw->strips > 1) {
                // A strip of the map across its x axis: its two x planes moved in to the strip's edges.
                const float lo = draw->lo * f.radius;
                const float hi = draw->hi * f.radius;
                const float at = math::dot(f.center, f.x);
                cull.planes.at(0) = math::vec4(f.x, -lo - at);
                cull.planes.at(1) = math::vec4(-f.x, hi + at);
            }
            std::copy(list_offsets.begin(), list_offsets.end(), cull.list_offsets.begin());
            const rhi::BufferHandle view_buffer = s.views.at(slot).at(layer);
            if (void* mapped = s.device->map(view_buffer); mapped != nullptr) {
                std::memcpy(mapped, &cull, sizeof(cull));
            }
            if (draw->cycle != 0 && s.timed) {
                s.drawn_strips.push_back({.frame = s.device->current_frame().index,
                                          .layer = layer,
                                          .cycle = draw->cycle,
                                          .strip = draw->strip,
                                          .count = draw->count});
            }
            Impl::CascadeBuffers& b = s.cascades.at(layer);
            cascades.push_back({.layer = layer,
                                .map_layer = draw->map_layer,
                                .fit = draw->fit,
                                .masked = receivers,
                                .clear = draw->clear,
                                .cycle = draw->cycle,
                                .strip = draw->strip,
                                .strip_count = draw->count,
                                .view = graph.import(view_buffer, "shadow cull view", rhi::ResourceState::shader_read),
                                .counters = s.import(graph, b.counters, "shadow cull counters"),
                                .draw_args = s.import(graph, b.draw_args, "shadow draw args"),
                                .dispatch_args = s.import(graph, b.dispatch_args, "shadow dispatch args"),
                                .tasks = s.import(graph, b.tasks, "shadow cull tasks"),
                                .recheck_instances = s.import(graph, b.recheck_instances, "shadow recheck instances"),
                                .recheck_meshlets = s.import(graph, b.recheck_meshlets, "shadow recheck meshlets"),
                                .visible = s.import(graph, b.visible, "shadow draw lists")});
        }
    }
    shadow.view_axis.w = static_cast<float>(complete_layers);  // at most 8 bits: exact in a float
    for (std::uint32_t k = map_layers; k < s.previous.size(); ++k) {
        s.previous.at(k).valid = false;
    }
    for (std::uint32_t k = layers; k < s.cached.size(); ++k) {
        s.cached.at(k).valid = false;
        s.cycles.at(k).active = false;
    }

    std::optional<GraphResource> pyramids;
    if (masked || occlusion) {
        pyramids = s.import(graph, s.pyramids, "shadow culling pyramids");
    }
    if (occlusion) {
        // The shading skips the filter where the occluders say a lookup is wholly in shadow.
        out.occluders = pyramids;
        shadow.occluders = s.device->descriptor(s.pyramids.handle);
        shadow.occluder_size = pyramid_size;
        shadow.occluder_stride = layer_stride;
        shadow.occluder_base = layers * layer_stride;
    }
    const GraphResource frame_data = graph.import(out.frame, "shadow frame", rhi::ResourceState::shader_read);
    const auto bind = [instances, materials, null_texture, pyramids](PassContext& ctx, const Cascade& c,
                                                                     std::uint32_t phase) {
        const auto storage = [&](GraphResource r) {
            return ctx.device.descriptor(ctx.buffer(r), rhi::View::storage);
        };
        CullParams p{.phase = phase, .bin_count = 0};
        p.view = ctx.device.descriptor(ctx.buffer(c.view));
        p.instances = ctx.device.descriptor(ctx.buffer(instances));
        p.materials = ctx.device.descriptor(materials);
        p.hiz = null_texture;  // a shadow view's occluders are in `pyramids`
        p.counters = storage(c.counters);
        p.draw_args = storage(c.draw_args);
        p.dispatch_args = storage(c.dispatch_args);
        p.tasks = storage(c.tasks);
        p.recheck_instances = storage(c.recheck_instances);
        p.recheck_meshlets = storage(c.recheck_meshlets);
        p.visible = storage(c.visible);
        p.bin_tiles = storage(c.counters);  // bin_count 0: never written
        p.pyramids = ctx.device.descriptor(ctx.buffer(pyramids ? *pyramids : c.view));
        ctx.cmd.set_parameters(p);
    };
    const PyramidParams pyramid_params{
        .inverse_view_projection = inverse_depth_projection,
        .size = {depth_size.x, depth_size.y},
        .mask_size = pyramid_size,
        .levels = pyramid_levels,
        .layer_stride = layer_stride,
        .count = layers * layer_stride,  // the receivers' half: the occluders stay for the next frame's phase 1
        .margin_texels = receiver_margin_texels,
        .depth_margin = receiver_depth_margin_texels,
        .map_size = resolution};
    const auto bind_pyramids = [pyramid_params, pyramids, depth, frame_data, masked, map](
                                   PassContext& ctx, std::uint32_t level, std::uint32_t first_layer,
                                   std::uint32_t map_layer = 0, bool receivers = false,
                                   std::uint32_t receiver_layer = 0) {
        PyramidParams p = pyramid_params;
        p.level = level;
        p.first_layer = first_layer;
        p.map_layer = map_layer;
        p.receiver_layer = receiver_layer;
        p.receivers = receivers ? 1u : 0u;
        p.depth = masked ? ctx.device.descriptor(ctx.texture(depth))
                         : ctx.device.null_descriptor(rhi::DescriptorKind::texture);
        p.shadows = ctx.device.descriptor(ctx.buffer(frame_data));
        p.pyramids = ctx.device.descriptor(ctx.buffer(*pyramids), rhi::View::storage);
        p.map = ctx.device.descriptor(ctx.texture(map));
        ctx.cmd.set_parameters(p);
    };
    // A pyramid's levels above 0, four per pass (pyramid_reduce), for pyramids [first, first + count).
    const auto reduce = [&](const char* name, std::uint32_t first_layer, std::uint32_t count) {
        for (std::uint32_t level = 0; level + 1 < pyramid_levels; level += 4) {
            graph.add_compute_pass(
                std::format("{} {}", name, level + 1), [&](PassBuilder& pb) { pb.write(*pyramids); },
                [=, pipeline = s.pyramid_reduce](PassContext& ctx) {
                    ctx.cmd.set_pipeline(pipeline);
                    bind_pyramids(ctx, level, first_layer);
                    const std::uint32_t groups = std::max(1u, ((pyramid_size >> (level + 1)) + 7) / 8);
                    ctx.cmd.dispatch(groups, groups, count);
                });
        }
    };

    enum class Step : std::uint8_t { reset, instances, args, meshlets };
    const auto cull_pass = [&](Step step, std::uint32_t phase, const std::string& name) {
        graph.add_compute_pass(
            name,
            [&](PassBuilder& pb) {
                const bool culls = step == Step::instances || step == Step::meshlets;
                if (culls) {
                    scene.read_meshes(pb);
                }
                if (pyramids && (culls || step == Step::reset)) {
                    if (step == Step::reset) {
                        pb.write(*pyramids);
                    } else {
                        pb.read(*pyramids);
                    }
                }
                for (const Cascade& c : cascades) {
                    if (culls) {
                        pb.read(c.view);
                        pb.write(c.tasks);
                        pb.write(c.recheck_instances);
                        pb.write(c.recheck_meshlets);
                        pb.write(c.visible);
                    }
                    if (step == Step::meshlets || (step == Step::instances && phase == 1)) {
                        pb.read(c.dispatch_args, rhi::ResourceState::indirect_argument);
                    } else if (step == Step::args) {
                        pb.write(c.dispatch_args);
                    }
                    pb.write(c.counters);
                    if (step != Step::args) {
                        pb.write(c.draw_args);
                    }
                }
            },
            [=,
             pipeline = step == Step::reset       ? s.cull_reset
                        : step == Step::instances ? s.cull_instances
                        : step == Step::args      ? s.cull_args
                                                  : s.cull_meshlets,
             recheck = s.cull_recheck, clear = s.receivers_clear, count = scene.instance_count](PassContext& ctx) {
                ctx.cmd.set_pipeline(pipeline);
                // The cascades' dispatches touch disjoint buffers: no barrier between them.
                for (const Cascade& c : cascades) {
                    bind(ctx, c, phase);
                    if (step == Step::instances) {
                        if (phase == 1) {
                            ctx.cmd.dispatch_indirect(ctx.buffer(c.dispatch_args), dispatch_recheck_instances);
                        } else {
                            const auto [x, y] = rows_of((count + 63) / 64);
                            ctx.cmd.dispatch(x, y);
                        }
                    } else if (step == Step::meshlets) {
                        ctx.cmd.dispatch_indirect(ctx.buffer(c.dispatch_args),
                                                  phase == 0 ? dispatch_tasks_1 : dispatch_tasks_2);
                    } else {
                        ctx.cmd.dispatch(1, 1);
                    }
                }
                if (step == Step::meshlets && phase == 1) {
                    // Appends to the same lists through atomics: no ordering needed between the two.
                    ctx.cmd.set_pipeline(recheck);
                    for (const Cascade& c : cascades) {
                        bind(ctx, c, 1);
                        ctx.cmd.dispatch_indirect(ctx.buffer(c.dispatch_args), dispatch_recheck_meshlets);
                    }
                }
                if (step == Step::reset && masked) {
                    ctx.cmd.set_pipeline(clear);
                    bind_pyramids(ctx, 0, 0);
                    const auto [x, y] = rows_of((pyramid_params.count + 63) / 64);
                    ctx.cmd.dispatch(x, y);
                }
            });
    };
    // Each cascade's casters of a phase: depth only, into its layer of the map.
    const auto draw = [&](std::uint32_t phase) {
        for (const Cascade& c : cascades) {
            const VisibilityParams params{
                .view_projection = c.fit.clip_from_render,
                .previous_view_projection = c.fit.clip_from_render,
                .inverse_size = {1.0f / static_cast<float>(resolution), 1.0f / static_cast<float>(resolution)},
                .flags = c.fit.texel >= rigid_caster_texel_m ? visibility_rigid : 0u};
            graph.add_graphics_pass(
                std::format("shadow {}: casters{}", c.layer, phase == 0 ? "" : " (late)"),
                [&](PassBuilder& pb) {
                    pb.depth_target(map, phase == 0 && c.clear ? rhi::LoadOp::clear : rhi::LoadOp::load, 0.0f,
                                    {.mip = 0, .layer = c.map_layer});  // reverse-Z
                    scene.read_geometry(pb);
                    pb.read(c.visible);
                    pb.read(c.draw_args, rhi::ResourceState::indirect_argument);
                },
                [=, opaque = s.casters_opaque, masked_casters = s.casters_masked, visible = c.visible,
                 draw_args = c.draw_args](PassContext& ctx) mutable {
                    VisibilityParams p = params;
                    p.instances = ctx.device.descriptor(ctx.buffer(instances));
                    p.materials = ctx.device.descriptor(materials);
                    p.visible = ctx.device.descriptor(ctx.buffer(visible));
                    rhi::PipelineHandle bound;
                    for (std::uint32_t l = 0; l < draw_list_count; ++l) {
                        if (list_capacity.at(l) == 0) {
                            continue;
                        }
                        const rhi::PipelineHandle pipeline = l < draw_bucket_count ? opaque : masked_casters;
                        if (pipeline != bound) {
                            ctx.cmd.set_pipeline(pipeline);
                            bound = pipeline;
                        }
                        p.list_offset = list_offsets.at(l) + phase * meshlets;
                        ctx.cmd.set_parameters(p);
                        ctx.cmd.draw_indirect(ctx.buffer(draw_args),
                                              (phase * draw_list_count + l) * sizeof(rhi::DrawIndirectArgs));
                    }
                });
        }
    };

    cull_pass(Step::reset, 0, "shadow: cull reset");
    if (masked) {
        // What this frame's pixels look up in each cascade, then the pyramid over it.
        graph.add_compute_pass(
            "shadow: receivers",
            [&](PassBuilder& pb) {
                pb.read(depth);
                pb.read(frame_data);
                pb.write(*pyramids);
            },
            [=, pipeline = s.receivers_mark](PassContext& ctx) {
                ctx.cmd.set_pipeline(pipeline);
                bind_pyramids(ctx, 0, 0);
                ctx.cmd.dispatch((pyramid_params.size[0] + 15) / 16, (pyramid_params.size[1] + 15) / 16);
            });
        reduce("shadow: receivers", 0, layers);
    }
    cull_pass(Step::instances, 0, "shadow: cull instances");
    cull_pass(Step::args, 0, "shadow: cull args");
    cull_pass(Step::meshlets, 0, "shadow: cull meshlets");
    draw(0);
    if (occlusion) {
        // The occluders: phase 1's maps, phase 2's test now and next frame's phase 1.
        graph.add_compute_pass(
            "shadow: occluders",
            [&](PassBuilder& pb) {
                pb.read(map);
                pb.write(*pyramids);
            },
            [=, pipeline = s.occluders_build](PassContext& ctx) {
                ctx.cmd.set_pipeline(pipeline);
                // A cascade at a time: a cached one keeps its pyramid, one drawn whole for the cache ignores the
                // receivers (later frames have others). Disjoint pyramids: no barrier between the dispatches.
                for (const Cascade& c : cascades) {
                    bind_pyramids(ctx, 0, layers + c.map_layer, c.map_layer, c.masked, c.layer);
                    ctx.cmd.dispatch(pyramid_size, pyramid_size, 1);
                }
            });
        reduce("shadow: occluders", layers, map_layers);
        cull_pass(Step::args, 1, "shadow: cull args (late)");
        cull_pass(Step::instances, 1, "shadow: cull instances (late)");
        cull_pass(Step::args, 1, "shadow: cull args (late meshlets)");
        cull_pass(Step::meshlets, 1, "shadow: cull meshlets (late)");
        draw(1);
    }

    // What each cascade drew, both phases, for CullStats (MCP gpu_timings).
    if (frame.readbacks != nullptr) {
        for (const Cascade& c : cascades) {
            frame.readbacks->read(
                graph, c.draw_args, 2 * draw_list_count * sizeof(rhi::DrawIndirectArgs),
                [&stats, layer = c.layer, layers, costs = s.strip_costs, cycle = c.cycle, strip = c.strip,
                 count = c.strip_count](Result<ReadbackData> data) {
                    if (!data || data->bytes.size() < 2 * draw_list_count * sizeof(rhi::DrawIndirectArgs)) {
                        return;
                    }
                    std::array<rhi::DrawIndirectArgs, 2 * draw_list_count> records{};
                    std::memcpy(records.data(), data->bytes.data(), sizeof(records));
                    stats.shadow_meshlets_drawn.resize(layers);
                    stats.shadow_meshlets_drawn.at(layer) = 0;
                    for (const rhi::DrawIndirectArgs& r : records) {
                        stats.shadow_meshlets_drawn.at(layer) += r.instance_count;
                    }
                    for (Impl::StripSlot& slot : costs->at(layer)) {
                        // Strips drawn together share what they drew evenly.
                        for (std::uint32_t k = strip;
                             cycle != 0 && slot.id == cycle && !slot.timed && k < strip + count && k < slot.strips;
                             ++k) {
                            slot.costs.at(k) =
                                static_cast<float>(stats.shadow_meshlets_drawn.at(layer)) / static_cast<float>(count);
                            ++slot.received;
                        }
                    }
                },
                "shadow draw args readback");
        }
    }
    write_frame();
    return out;
}

}  // namespace veach::render
