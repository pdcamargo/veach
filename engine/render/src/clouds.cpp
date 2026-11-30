#include <veach/core/env.hpp>
#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/interpolation.hpp>
#include <veach/render/atmosphere.hpp>
#include <veach/render/clouds.hpp>

#include "clouds_renderer.hpp"
#include "veach_render_shaders.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <span>
#include <vector>

namespace veach::render {

namespace {

constexpr double pi = 3.14159265358979323846;

/// Mirrors CloudGpu in shaders/clouds.slang (a structured-buffer element: offsets asserted by hand).
struct alignas(16) CloudGpu {
    math::mat4 inverse_view_projection{1.0f};
    math::mat4 reprojection{1.0f};
    math::vec4 body_x{1.0f, 0.0f, 0.0f, 0.0f};
    math::vec4 body_y{0.0f, 1.0f, 0.0f, 0.0f};
    math::vec4 body_z{0.0f, 0.0f, 1.0f, 0.0f};
    math::vec4 wrapped{0.0f};
    math::vec4 absolute{0.0f};
    math::vec4 camera_body{0.0f};
    math::vec4 center{0.0f};
    math::vec4 layer{0.0f};
    math::vec4 uniform_column{0.0f};
    math::vec4 uniform_heights{0.0f};
    math::vec4 overrides{0.0f};
    math::vec4 overrides2{0.0f};
    math::vec4 look{0.0f};
    math::vec4 wind{0.0f};
    math::vec4 light_dir{0.0f};
    math::vec4 light_color{0.0f};
    math::vec4 light2_dir{0.0f};
    math::vec4 light2_color{0.0f};
    math::vec4 local_center{0.0f};
    math::vec4 local_e1{0.0f};
    math::vec4 local_e2{0.0f};
    math::vec4 aurora_pole{0.0f};
    math::vec4 aurora{0.0f};
    math::vec4 aurora_green{0.0f};
    math::vec4 aurora_red{0.0f};
    math::vec4 shadow_center{0.0f};
    math::vec4 shadow_u{0.0f};
    math::vec4 shadow_v{0.0f};
    math::vec4 evolve{0.0f};
    math::vec4 far_layer{0.0f};
    math::vec4 structure{0.0f};
    /// The forced regions (CloudFrame::forced): per region, (cover, kind, rain, weight), (base, top above the ground,
    /// radius, edge; m), (center body-fixed, 0).
    std::array<math::vec4, 3 * max_cloud_forcings> forced{};
    std::array<std::uint32_t, 4> size{};
    std::array<std::uint32_t, 4> info{};    ///< x: frame, y: history valid, z: flags, w: downscale
    std::array<std::uint32_t, 4> counts{};  ///< x: forced regions
    math::vec4 jitter{0.0f};                ///< xy: this frame's sub-pixel offset in composite pixels (+y down)
};
static_assert(offsetof(CloudGpu, body_x) == 128);
static_assert(offsetof(CloudGpu, center) == 224);
static_assert(offsetof(CloudGpu, light_dir) == 352);
static_assert(offsetof(CloudGpu, aurora_pole) == 464);
static_assert(offsetof(CloudGpu, far_layer) == 592);
static_assert(offsetof(CloudGpu, structure) == 608);
static_assert(offsetof(CloudGpu, forced) == 624);
static_assert(offsetof(CloudGpu, size) == 816);
static_assert(offsetof(CloudGpu, jitter) == 864);
static_assert(sizeof(CloudGpu) == 880);

/// Mirrors CloudParams in shaders/clouds.slang.
struct alignas(16) CloudParams {
    rhi::DescriptorHandle cloud;
    rhi::DescriptorHandle sky;
    rhi::DescriptorHandle exposure_state;
    rhi::DescriptorHandle shape;
    rhi::DescriptorHandle detail;
    rhi::DescriptorHandle formation;
    rhi::DescriptorHandle cube_weather;
    rhi::DescriptorHandle cube_heights;
    rhi::DescriptorHandle local_weather;
    rhi::DescriptorHandle local_heights;
    rhi::DescriptorHandle depth;
    rhi::DescriptorHandle march;
    rhi::DescriptorHandle distance;
    rhi::DescriptorHandle history;
    rhi::DescriptorHandle history_distance;
    rhi::DescriptorHandle out_color;
    rhi::DescriptorHandle out_distance;
    rhi::DescriptorHandle out_volume;
    rhi::DescriptorHandle out_motion;
    rhi::DescriptorHandle repeat;
    rhi::DescriptorHandle clamp;
    std::array<std::uint32_t, 2> pad{};
    std::array<std::uint32_t, 4> extent{};
};
static_assert(rhi::parameters_match<CloudParams>(veach_render_shaders::layout::clouds,
                                                 {VEACH_PARAM(CloudParams, cloud),
                                                  VEACH_PARAM(CloudParams, sky),
                                                  VEACH_PARAM(CloudParams, exposure_state),
                                                  VEACH_PARAM(CloudParams, shape),
                                                  VEACH_PARAM(CloudParams, detail),
                                                  VEACH_PARAM(CloudParams, formation),
                                                  VEACH_PARAM(CloudParams, cube_weather),
                                                  VEACH_PARAM(CloudParams, cube_heights),
                                                  VEACH_PARAM(CloudParams, local_weather),
                                                  VEACH_PARAM(CloudParams, local_heights),
                                                  VEACH_PARAM(CloudParams, depth),
                                                  VEACH_PARAM(CloudParams, march),
                                                  VEACH_PARAM(CloudParams, distance),
                                                  VEACH_PARAM(CloudParams, history),
                                                  VEACH_PARAM(CloudParams, history_distance),
                                                  VEACH_PARAM(CloudParams, out_color),
                                                  VEACH_PARAM(CloudParams, out_distance),
                                                  VEACH_PARAM(CloudParams, out_volume),
                                                  VEACH_PARAM(CloudParams, out_motion),
                                                  VEACH_PARAM(CloudParams, repeat),
                                                  VEACH_PARAM(CloudParams, clamp),
                                                  VEACH_PARAM(CloudParams, pad),
                                                  VEACH_PARAM(CloudParams, extent)}));

constexpr std::uint32_t shape_size = 128;
constexpr std::uint32_t detail_size = 32;
constexpr std::uint32_t formation_size = 128;
/// The formations' mips, down to 4³: what a far pixel sees of them (their mean over its footprint).
constexpr std::uint32_t formation_mips = 6;
constexpr std::uint32_t shadow_size = 256;
/// Frames a shadow map is drawn over (a strip of shadow_size / shadow_strips rows each).
constexpr std::uint32_t shadow_strips = 8;
/// The clouds' clock moving faster than this per frame (time warp) draws the shadow map whole.
constexpr double shadow_fast_clock_s = 0.5;
constexpr std::uint32_t flag_debug_weather = 1u;
constexpr std::uint32_t flag_debug_cover = 2u;
/// The formation field's period at s_a = 1 (m): the shape noise's is an eighth, the detail's a 64th.
constexpr double formation_period_m = 24000.0;

double smoothstep(double a, double b, double x) {
    const double t = std::clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

float luminance(const math::vec3& c) {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

/// IEEE half from float, rounded to nearest (no NaN payloads: the maps hold finite values), clamped to the largest.
std::uint16_t to_half(float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const float magnitude = std::min(std::abs(value), 65504.0f);
    std::memcpy(&bits, &magnitude, sizeof(bits));
    if (magnitude < 6.103515625e-05f) {  // subnormal or zero: a multiple of 2^-24
        return static_cast<std::uint16_t>(sign | static_cast<std::uint32_t>(std::lround(magnitude * 16777216.0f)));
    }
    const std::uint32_t exponent = ((bits >> 23) & 0xFFu) - 112u;
    std::uint32_t mantissa = bits & 0x7FFFFFu;
    std::uint32_t half = (exponent << 10) | (mantissa >> 13);
    const std::uint32_t rest = mantissa & 0x1FFFu;
    if (rest > 0x1000u || (rest == 0x1000u && (half & 1u) != 0u)) {
        ++half;
    }
    return static_cast<std::uint16_t>(sign | half);
}

/// A value modulo a period, in [0, period).
double wrap(double x, double period) {
    const double r = std::fmod(x, period);
    return r < 0.0 ? r + period : r;
}

/// Tangent axes at a unit direction (any pair).
void tangent_axes(const math::dvec3& n, math::dvec3& e1, math::dvec3& e2) {
    const math::dvec3 helper = std::abs(n.y) < 0.95 ? math::dvec3(0.0, 1.0, 0.0) : math::dvec3(1.0, 0.0, 0.0);
    e1 = math::normalize(math::cross(helper, n));
    e2 = math::cross(n, e1);
}

}  // namespace

// ---- the public helpers ------------------------------------------------------------------------------------------

float cloud_kind(float cover, float type) {
    const double c = std::clamp(static_cast<double>(cover), 0.0, 1.0);
    const double t = std::clamp(static_cast<double>(type), 0.0, 1.0);
    const double stratiform = 0.5 + (0.12 - 0.5) * smoothstep(0.6, 0.95, c);
    const double convective = 0.5 + 0.5 * t;
    return static_cast<float>(stratiform + (convective - stratiform) * smoothstep(0.05, 0.3, t));
}

float cloud_rain(float precipitation_mm_h) {
    return static_cast<float>(1.0 - std::exp(-std::max(static_cast<double>(precipitation_mm_h), 0.0) / 3.0));
}

void cloud_map_axes(const math::dvec3& up, math::dvec3& east, math::dvec3& north) {
    const math::dvec3 e = math::cross(math::dvec3(0.0, 1.0, 0.0), up);
    const double l = math::length(e);
    east = l > 1e-4 ? e / l : math::dvec3(1.0, 0.0, 0.0);
    north = math::cross(up, east);
}

math::dvec3 cloud_cube_direction(std::uint32_t face, double s, double t) {
    math::dvec3 d;
    switch (face) {
        case 0: d = {1.0, -t, -s}; break;
        case 1: d = {-1.0, -t, s}; break;
        case 2: d = {s, 1.0, t}; break;
        case 3: d = {s, -1.0, -t}; break;
        case 4: d = {s, -t, 1.0}; break;
        default: d = {-s, -t, -1.0}; break;
    }
    return math::normalize(d);
}

double cloud_square_warp(double x, double focus) {
    return x * (1.0 + focus) / (1.0 + focus * std::abs(x));
}

double cloud_square_unwarp(double u, double focus) {
    return u / ((1.0 + focus) - focus * std::abs(u));
}

math::dvec3 cloud_square_direction(const CloudWeatherMap& map, double radius_m, std::uint32_t i, std::uint32_t j) {
    const double n = static_cast<double>(std::max<std::uint32_t>(map.size, 1));
    const double half = 0.5 * map.extent_m / radius_m;
    const double u = cloud_square_unwarp(((static_cast<double>(i) + 0.5) / n) * 2.0 - 1.0, map.focus) * half;
    const double v = cloud_square_unwarp(((static_cast<double>(j) + 0.5) / n) * 2.0 - 1.0, map.focus) * half;
    return math::normalize(map.center + map.e1 * u + map.e2 * v);
}

const math::dvec3& CloudDrift::advance(std::int64_t tick, const math::dvec3& wind) {
    constexpr std::int64_t hour = 3600 * 60;
    if (!started_ || tick < tick_ || tick - tick_ > hour) {
        drift_ = math::dvec3(0.0);
        tick_ = tick;
        started_ = true;
        return drift_;
    }
    drift_ += wind * (static_cast<double>(tick - tick_) / 60.0);
    tick_ = tick;
    return drift_;
}

std::optional<math::dvec3> cloud_component_wind(const Clouds& look) {
    if (look.wind_speed < 0.0f) {
        return std::nullopt;
    }
    const double heading = static_cast<double>(look.wind_heading) * pi / 180.0;
    // North is -Z, east +X.
    return math::dvec3(std::sin(heading), 0.0, -std::cos(heading)) * static_cast<double>(look.wind_speed);
}

double cloud_shadow_extent(double radius_m, double altitude_m, double top_m, double scale) {
    // Near the ground: the clouds a camera sees overhead and toward the horizon cast what it sees on the ground.
    const double near = 60000.0 * scale;
    // From altitude: the visible disk, out to where the clouds' horizon is.
    const double h = std::max(altitude_m, 0.0) + top_m;
    const double horizon = std::sqrt(2.0 * radius_m * h + h * h);
    return std::clamp(1.5 * horizon, near, 2.0 * radius_m);
}

double cloud_shadow_near_extent(double far_extent_m, double scale) {
    return std::min(50000.0 * scale, far_extent_m);
}

Extractor cloud_extractor() {
    struct State {
        CloudDrift drift;
    };
    auto state = std::make_shared<State>();
    return [state](const World& world, RenderWorld& out) {
        if (out.views.empty()) {
            return;
        }
        std::optional<Clouds> look;
        world.each([&](const Clouds& c) {
            if (!look) {
                look = c;
            }
        });
        if (!look || !look->enabled) {
            return;
        }
        CloudFrame f;
        f.look = *look;
        world.each([&](const Aurora& a) {
            f.aurora = a;
            f.aurora_intensity = a.enabled ? std::max(a.intensity, 0.0f) : 0.0f;
            f.aurora_activity = a.activity >= 0.0f ? a.activity : 0.4f;
        });
        const RenderView& view = out.views.front();
        const math::dvec3 camera = out.space.origin + math::dvec3(view.position);
        if (out.sky.planet) {
            // A planet's sky without axes: render space's, the center below.
            f.camera_body = -math::dvec3(out.sky.planet->center) * 1000.0;
        } else {
            // The Sky's flat world: the sphere's center straight below the camera.
            f.camera_body = math::dvec3(camera.x, 6360000.0 + camera.y, camera.z);
        }
        const std::int64_t tick = world.has<Time>() ? static_cast<std::int64_t>(world.get<Time>().fixed_step) : 0;
        const std::pair<std::int64_t, double> shown = render_tick(world);  // the moment the frame shows
        f.time_s = (static_cast<double>(shown.first) + shown.second) / 60.0;
        if (const RenderTime* r = world.try_get<RenderTime>()) {
            f.frame_s = static_cast<float>(r->delta);
        }
        math::dvec3 wind = cloud_component_wind(*look).value_or(math::dvec3(6.0, 0.0, 0.0));
        // Keep it horizontal at the camera.
        const math::dvec3 up = math::normalize(f.camera_body);
        wind -= up * math::dot(wind, up);
        f.wind = math::vec3(wind);
        f.drift_m = state->drift.advance(tick, wind);
        out.emplace<CloudFrame>(std::move(f));
    };
}

// ---- the renderer --------------------------------------------------------------------------------------------------

struct CloudRenderer::Impl {
    rhi::Device* device = nullptr;
    rhi::PipelineHandle shape_pipeline;
    rhi::PipelineHandle detail_pipeline;
    rhi::PipelineHandle formation_pipeline;
    rhi::PipelineHandle downsample_pipeline;
    rhi::PipelineHandle shadow_pipeline;
    rhi::PipelineHandle march_pipeline;
    rhi::PipelineHandle resolve_pipeline;
    rhi::PipelineHandle composite_pipeline;
    rhi::PipelineHandle aurora_share_pipeline;
    rhi::SamplerHandle repeat;
    rhi::SamplerHandle clamp;
    rhi::TextureHandle shape;
    rhi::TextureHandle detail;
    rhi::TextureHandle formation;
    bool baked = false;
    /// Where a shadow map lies: the tangent plane's center in the render frame (absolute, in double, so a map kept
    /// over frames stays on the ground while the camera and the render origin move), its axes and sides.
    struct ShadowFit {
        std::uint64_t space = 0;
        math::dvec3 center{0.0};
        math::vec3 u{0.0f}, v{0.0f}, up{0.0f};
        float near_extent = 0.0f, far_extent = 0.0f;
    };
    /// Two maps: the one the shading reads (`front`) and the one being drawn. A full map costs 3.3 ms of GPU at any
    /// render scale (VCH-170, round 2): it is drawn a strip of rows a frame (shadow_strips frames a map) into the back
    /// one, on the plane fixed when it started, and swapped in when done. The clouds drift a few meters in that time
    /// against texels of 20 m and more. A fast clock (time warp), a new frame of reference or no map yet draws the
    /// front whole, every other frame. VEACH_CLOUDS_SHADOW_EVERY_FRAME=1 draws it whole every frame.
    std::array<rhi::TextureHandle, 2> shadow{};
    std::array<bool, 2> shadow_written{};
    std::uint32_t shadow_front = 0;
    ShadowFit front_fit, back_fit;
    std::uint32_t shadow_strip = 0;  ///< the back map's next strip (0: none started)
    bool shadow_held = false;        ///< the front was kept last frame (a fast clock: drawn whole every other frame)
    double shadow_time_s = -1.0;     ///< the clouds' clock at the last frame
    bool shadow_every_frame = env_is_one("VEACH_CLOUDS_SHADOW_EVERY_FRAME");
    /// A weather map's two textures (or, without the map, placeholders of one
    /// texel: zero weather).
    struct Map {
        std::array<rhi::TextureHandle, 2> textures{};  ///< weather, heights
        std::array<rhi::TextureHandle, 2> empty{};     ///< the placeholders
        std::uint32_t size = 0;
        std::uint32_t faces = 0;
        std::uint64_t key = 0;
        bool written = false;
        bool empty_written = false;
    };
    Map cube;
    Map local;
    std::array<rhi::TextureHandle, 2> history_color{};
    std::array<rhi::TextureHandle, 2> history_distance{};
    /// Each slot's size: the march follows the render scale (ADR 0130, 0132), and the resolve reads last frame's
    /// history by its UV whatever its size, so a dynamic resolution's step keeps the clouds' history.
    std::array<std::array<std::uint32_t, 2>, 2> history_size{};
    std::uint32_t history_last = 0;
    bool history_valid = false;
    std::uint64_t history_frame = 0;
    std::uint64_t history_camera = 0;
    std::uint64_t history_space = 0;
    math::dvec3 history_origin{0.0};
    math::mat4 history_view_projection{1.0f};
    std::vector<rhi::BufferHandle> frames;  ///< a CloudGpu per frame slot, in upload memory

    /// This frame's, between record_shadow and record_composite.
    struct Frame {
        bool active = false;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t march_width = 0;
        std::uint32_t march_height = 0;
        bool continuous = false;
        bool aurora = false;  ///< an aurora is drawn: its share leaves metering after temporal AA
        GraphResource data;
        std::optional<GraphResource> resolved_distance;  ///< this frame's resolved distances, once composited
        GraphResource shape;
        GraphResource detail;
        GraphResource formation;
        std::array<GraphResource, 4> maps{};          ///< cube weather, cube heights, local weather, local heights
        std::array<rhi::TextureHandle, 4> handles{};  ///< and their textures
    };
    Frame now;

    ~Impl() {
        if (device == nullptr) {
            return;
        }
        for (rhi::PipelineHandle p :
             {shape_pipeline, detail_pipeline, formation_pipeline, downsample_pipeline, shadow_pipeline, march_pipeline,
              resolve_pipeline, composite_pipeline, aurora_share_pipeline}) {
            if (p.is_valid()) {
                device->destroy(p);
            }
        }
        for (rhi::SamplerHandle sm : {repeat, clamp}) {
            if (sm.is_valid()) {
                device->destroy(sm);
            }
        }
        std::vector<rhi::TextureHandle> textures{shape, detail, formation, shadow[0], shadow[1]};
        for (const Map* m : {&cube, &local}) {
            textures.insert(textures.end(), m->textures.begin(), m->textures.end());
            textures.insert(textures.end(), m->empty.begin(), m->empty.end());
        }
        textures.insert(textures.end(), history_color.begin(), history_color.end());
        textures.insert(textures.end(), history_distance.begin(), history_distance.end());
        for (rhi::TextureHandle t : textures) {
            if (t.is_valid()) {
                device->destroy(t);
            }
        }
        for (rhi::BufferHandle b : frames) {
            device->destroy(b);
        }
    }

    [[nodiscard]] rhi::TextureDesc map_desc(std::uint32_t size, std::uint32_t faces, std::string name) const {
        rhi::TextureDesc desc{.width = size,
                              .height = size,
                              .format = rhi::Format::rgba16_float,
                              .usage = rhi::TextureUsage::sampled | rhi::TextureUsage::copy_dst,
                              .debug_name = std::move(name)};
        if (faces == 6) {
            desc.type = rhi::TextureType::cube;
            desc.layers = 6;
        }
        return desc;
    }

    /// (Re)creates a map's textures for its size and kind.
    Result<> ensure_map(Map& m, const CloudWeatherMap& data, const char* name) {
        if (m.textures[0].is_valid() && m.size == data.size && m.faces == data.faces) {
            return {};
        }
        for (rhi::TextureHandle& t : m.textures) {
            if (t.is_valid()) {
                device->destroy(t);
                t = {};
            }
        }
        for (std::uint32_t k = 0; k < 2; ++k) {
            auto t = device->create_texture(
                map_desc(data.size, data.faces, std::string(name) + (k == 0 ? " weather" : " heights")));
            if (!t) {
                return std::unexpected(t.error());
            }
            m.textures.at(k) = *t;
        }
        m.size = data.size;
        m.faces = data.faces;
        m.written = false;
        return {};
    }

    /// (Re)creates history slot `k` at this size.
    Result<> ensure_history(std::uint32_t k, std::uint32_t w, std::uint32_t h) {
        if (history_size.at(k) == std::array<std::uint32_t, 2>{w, h} && history_color.at(k).is_valid()) {
            return {};
        }
        for (rhi::TextureHandle* t : {&history_color.at(k), &history_distance.at(k)}) {
            if (t->is_valid()) {
                device->destroy(*t);
                *t = {};
            }
        }
        history_size.at(k) = {0, 0};
        constexpr rhi::TextureUsage rw = rhi::TextureUsage::storage | rhi::TextureUsage::sampled;
        auto color = device->create_texture({w, h, rhi::Format::rgba16_float, rw, "clouds history"});
        if (!color) {
            return std::unexpected(color.error());
        }
        history_color.at(k) = *color;
        auto distance = device->create_texture({w, h, rhi::Format::rgba32_float, rw, "clouds history distance"});
        if (!distance) {
            return std::unexpected(distance.error());
        }
        history_distance.at(k) = *distance;
        history_size.at(k) = {w, h};
        return {};
    }

    /// Binds what every cloud kernel reads.
    void bind(PassContext& ctx, CloudParams& p) const {
        p.cloud = ctx.device.descriptor(ctx.buffer(now.data));
        p.shape = ctx.device.descriptor(ctx.texture(now.shape));
        p.detail = ctx.device.descriptor(ctx.texture(now.detail));
        p.formation = ctx.device.descriptor(ctx.texture(now.formation));
        p.cube_weather = ctx.device.descriptor(ctx.texture(now.maps[0]));
        p.cube_heights = ctx.device.descriptor(ctx.texture(now.maps[1]));
        p.local_weather = ctx.device.descriptor(ctx.texture(now.maps[2]));
        p.local_heights = ctx.device.descriptor(ctx.texture(now.maps[3]));
        p.repeat = ctx.device.descriptor(repeat);
        p.clamp = ctx.device.descriptor(clamp);
    }

    void read_inputs(PassBuilder& b) const {
        b.read(now.data);
        b.read(now.shape);
        b.read(now.detail);
        b.read(now.formation);
        for (const GraphResource m : now.maps) {
            b.read(m);
        }
    }
};

CloudRenderer::CloudRenderer() : impl_(std::make_unique<Impl>()) {}

CloudRenderer::~CloudRenderer() = default;

Result<> CloudRenderer::prepare(rhi::Device& device) {
    Impl& s = *impl_;
    s.device = &device;
    const std::array<std::tuple<const char*, rhi::PipelineHandle*, std::array<std::uint32_t, 3>>, 9> entries{{
        {"cloud_noise_shape", &s.shape_pipeline, {4, 4, 4}},
        {"cloud_noise_detail", &s.detail_pipeline, {4, 4, 4}},
        {"cloud_noise_formation", &s.formation_pipeline, {4, 4, 4}},
        {"cloud_noise_downsample", &s.downsample_pipeline, {4, 4, 4}},
        {"cloud_shadow", &s.shadow_pipeline, {8, 8, 1}},
        {"cloud_march", &s.march_pipeline, {8, 8, 1}},
        {"cloud_resolve", &s.resolve_pipeline, {8, 8, 1}},
        {"cloud_composite", &s.composite_pipeline, {8, 8, 1}},
        {"cloud_aurora_share", &s.aurora_share_pipeline, {8, 8, 1}},
    }};
    for (const auto& [entry, out, group] : entries) {
        auto pipeline = device.create_compute_pipeline({&veach_render_shaders::clouds(), entry, group, entry});
        if (!pipeline) {
            return std::unexpected(pipeline.error());
        }
        *out = *pipeline;
    }
    auto repeat = device.create_sampler({rhi::Filter::linear, rhi::AddressMode::repeat});
    if (!repeat) {
        return std::unexpected(repeat.error());
    }
    s.repeat = *repeat;
    auto clamp = device.create_sampler({rhi::Filter::linear, rhi::AddressMode::clamp});
    if (!clamp) {
        return std::unexpected(clamp.error());
    }
    s.clamp = *clamp;
    constexpr rhi::TextureUsage rw = rhi::TextureUsage::storage | rhi::TextureUsage::sampled;
    for (const auto& [n, name, out] : {std::tuple{shape_size, "clouds shape noise", &s.shape},
                                       std::tuple{detail_size, "clouds detail noise", &s.detail},
                                       std::tuple{formation_size, "clouds formations", &s.formation}}) {
        auto t = device.create_texture({.width = n,
                                        .height = n,
                                        .format = rhi::Format::rgba8_unorm,
                                        .usage = rw,
                                        .debug_name = name,
                                        .mip_levels = out == &s.formation ? formation_mips : 1u,
                                        .type = rhi::TextureType::d3,
                                        .depth = n});
        if (!t) {
            return std::unexpected(t.error());
        }
        *out = *t;
    }
    for (std::size_t i = 0; i < s.shadow.size(); ++i) {
        auto shadow = device.create_texture({2 * shadow_size, shadow_size, rhi::Format::rgba16_float, rw,
                                             i == 0 ? "clouds shadow map 0" : "clouds shadow map 1"});
        if (!shadow) {
            return std::unexpected(shadow.error());
        }
        s.shadow.at(i) = *shadow;
    }
    for (const auto& [m, faces, name] :
         {std::tuple{&s.cube, 6u, "clouds no cube"}, std::tuple{&s.local, 1u, "clouds no map"}}) {
        for (rhi::TextureHandle& t : m->empty) {
            auto made = device.create_texture(s.map_desc(1, faces, name));
            if (!made) {
                return std::unexpected(made.error());
            }
            t = *made;
        }
    }
    for (std::uint32_t i = 0; i < device.frames_in_flight(); ++i) {
        auto buffer = device.create_buffer({.size = sizeof(CloudGpu),
                                            .memory = rhi::MemoryType::upload,
                                            .debug_name = "clouds frame",
                                            .stride = sizeof(CloudGpu)});
        if (!buffer) {
            return std::unexpected(buffer.error());
        }
        s.frames.push_back(*buffer);
    }
    return {};
}

namespace {

/// The layer's lowest base and highest top over a map's covered columns, and the range of its ground.
void extend_layer(const CloudWeatherMap& map, float& lowest, float& highest, float& ground_low, float& ground_high) {
    if (map.size == 0 || !map.columns) {
        return;
    }
    for (const CloudColumn& c : *map.columns) {
        if (c.cover > 0.02f) {
            lowest = std::min(lowest, c.base_m);
            highest = std::max(highest, c.top_m);
        }
        ground_low = std::min(ground_low, c.ground_m);
        ground_high = std::max(ground_high, c.ground_m);
    }
}

/// The map's two textures' texels, half floats: (cover, kind, rain, ground) and (base, top, flow east, flow north).
std::array<std::vector<std::uint16_t>, 2> pack(const CloudWeatherMap& map) {
    const std::size_t n = map.columns->size();
    std::array<std::vector<std::uint16_t>, 2> out;
    out[0].resize(n * 4);
    out[1].resize(n * 4, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const CloudColumn& c = (*map.columns)[i];
        out[0][i * 4 + 0] = to_half(c.cover);
        out[0][i * 4 + 1] = to_half(c.kind);
        out[0][i * 4 + 2] = to_half(c.rain);
        out[0][i * 4 + 3] = to_half(c.ground_m);
        out[1][i * 4 + 0] = to_half(c.base_m);
        out[1][i * 4 + 1] = to_half(c.top_m);
        out[1][i * 4 + 2] = to_half(c.flow_east);
        out[1][i * 4 + 3] = to_half(c.flow_north);
    }
    return out;
}

}  // namespace

CloudShadowInfo CloudRenderer::record_shadow(RenderGraph& graph, const FrameContext& frame, const RenderView& view,
                                             std::optional<GraphResource>& shadow_read) {
    VEACH_ZONE("CloudRenderer::record_shadow");
    Impl& s = *impl_;
    s.now = {};
    shadow_read.reset();
    const CloudFrame* cf = frame.world.get<CloudFrame>();
    const ResolvedSky& sky = frame.world.sky;
    if (cf == nullptr || !cf->look.enabled || sky.mode != SkyMode::physical || s.device == nullptr || view.photo_mode ||
        frame.uploads == nullptr) {
        s.history_valid = false;
        return {};
    }
    rhi::Device& device = *s.device;
    const Clouds& look = cf->look;

    // ---- the planet: its center from the camera, its radius, the camera's
    // altitude (the SkyFrame's planet block).
    double radius_m = 0.0;
    math::dvec3 center{0.0};
    double altitude_m = 0.0;
    if (sky.planet) {
        radius_m = static_cast<double>(sky.planet->medium.planet.x) * 1000.0;
        center = math::dvec3(sky.planet->center) * 1000.0;
        altitude_m = static_cast<double>(sky.planet->altitude) * 1000.0;
    } else {
        radius_m = static_cast<double>(atmosphere_params(sky.settings).planet.x) * 1000.0;
        altitude_m = std::max(view.height_in_frame, 0.0);
        center = math::dvec3(0.0, -(radius_m + altitude_m), 0.0);
    }
    if (!(radius_m > 0.0)) {
        return {};
    }
    const double hs = std::max(static_cast<double>(cf->scale), 1e-3);

    // ---- the layer's heights over every map.
    float lowest = cf->uniform.base_m;
    float highest = cf->uniform.top_m;
    float ground_low = cf->uniform.ground_m;
    float ground_high = cf->uniform.ground_m;
    extend_layer(cf->cube, lowest, highest, ground_low, ground_high);
    extend_layer(cf->local, lowest, highest, ground_low, ground_high);
    // Forced regions: their decks over the ground the maps hold.
    const std::size_t forced_count = std::min(cf->forced.size(), max_cloud_forcings);
    for (std::size_t k = 0; k < forced_count; ++k) {
        const CloudForcing& f = cf->forced[k];
        if (f.weight > 0.0f && f.column.cover > 0.02f) {
            lowest = std::min(lowest, ground_low + f.column.base_m);
            highest = std::max(highest, ground_high + f.column.top_m);
        }
    }
    if (look.base >= 0.0f) {
        lowest = look.base;
        highest = look.base + (look.thickness >= 0.0f ? look.thickness : highest - lowest);
    } else if (look.thickness >= 0.0f) {
        highest = lowest + look.thickness;
    }
    highest = std::max(highest, lowest + static_cast<float>(200.0 * hs));

    // ---- the lights: the brightest the clouds see (the sun, a moon at night),
    // and the next.
    struct Light {
        math::vec3 direction;
        math::vec3 color;
        float weight = 0.0f;
    };
    std::vector<Light> lights;
    const math::vec3 up = math::vec3(math::normalize(-center));
    const auto weight = [&](const math::vec3& direction, const math::vec3& color) {
        // A light a little under the horizon still lights the clouds above (the
        // glow after sunset).
        return luminance(color) * static_cast<float>(smoothstep(-0.2, 0.02, math::dot(direction, up)));
    };
    if (sky.planet) {
        for (std::uint32_t i = 0; i < sky.planet->sun_count; ++i) {
            const PlanetSun& sun = sky.planet->suns.at(i);
            lights.push_back({sun.direction, sun.illuminance, weight(sun.direction, sun.illuminance)});
        }
    } else {
        const math::vec3 color(sky.sun_illuminance_top);
        lights.push_back({sky.sun_direction, color, weight(sky.sun_direction, color)});
    }
    std::ranges::sort(lights, [](const Light& a, const Light& b) { return a.weight > b.weight; });
    if (env("VEACH_CLOUDS_LOG")) {
        const math::vec3 pole = math::vec3(cf->render_from_body[1]);
        math::vec3 north = pole - up * math::dot(pole, up);
        north = math::length(north) > 1e-6f ? math::normalize(north) : math::vec3(0.0f, 0.0f, -1.0f);
        const math::vec3 east = math::cross(north, up);
        for (const Light& l : lights) {
            const float el = std::asin(std::clamp(math::dot(l.direction, up), -1.0f, 1.0f)) * 57.2958f;
            const float az = std::atan2(math::dot(l.direction, east), math::dot(l.direction, north)) * 57.2958f;
            log::info("render", "clouds: light lum {} elevation {} heading {}", luminance(l.color), el, az);
        }
    }

    // ---- this frame's record.
    CloudGpu g;
    const math::vec3 camera = view.position;
    g.inverse_view_projection = math::translate(math::mat4(1.0f), -camera) * view.inverse_view_projection;
    const RenderSpace& space = frame.world.space;
    const std::uint64_t device_frame = device.current_frame().index;
    Impl::Frame& now = s.now;
    // The clouds are composited into the scene before temporal AA (ADR 0132), at its internal resolution; the march
    // at half of it per axis.
    now.width = view.render_width != 0 ? view.render_width : view.width;
    now.height = view.render_height != 0 ? view.render_height : view.height;
    now.march_width = (now.width + 1) / 2;
    now.march_height = (now.height + 1) / 2;
    now.continuous = s.history_valid && s.history_camera == view.camera && s.history_space == space.frame &&
                     s.history_frame + 1 == device_frame && s.history_color.at(s.history_last).is_valid();
    const math::mat4 shift = math::translate(math::mat4(1.0f), math::vec3(space.origin - s.history_origin));
    const math::mat4 previous = now.continuous ? s.history_view_projection * shift : view.view_projection;
    g.reprojection = previous * math::translate(math::mat4(1.0f), camera);
    s.history_view_projection = view.view_projection;
    s.history_origin = space.origin;
    s.history_camera = view.camera;
    s.history_space = space.frame;
    s.history_frame = device_frame;

    g.body_x = math::vec4(math::vec3(cf->render_from_body[0]), 0.0f);
    g.body_y = math::vec4(math::vec3(cf->render_from_body[1]), 0.0f);
    g.body_z = math::vec4(math::vec3(cf->render_from_body[2]), 0.0f);
    // The camera body-fixed, on the sky's sphere (the same radius and altitude as
    // the shell tests).
    const math::dvec3 camera_body = math::normalize(cf->camera_body) * (radius_m + altitude_m);
    const double period = formation_period_m * hs * std::max(static_cast<double>(look.shape_scale), 0.05);
    const math::dvec3 moved = camera_body + cf->drift_m;
    g.wrapped = math::vec4(static_cast<float>(wrap(moved.x, period)), static_cast<float>(wrap(moved.y, period)),
                           static_cast<float>(wrap(moved.z, period)), static_cast<float>(period));
    g.absolute = math::vec4(math::vec3(moved), static_cast<float>(std::fmod(cf->time_s, 1.0e6)));
    g.camera_body = math::vec4(math::vec3(camera_body), static_cast<float>(altitude_m));
    g.center = math::vec4(math::vec3(center), static_cast<float>(radius_m));
    const float cirrus_height = std::max(highest + static_cast<float>(800.0 * hs), static_cast<float>(9000.0 * hs));
    g.layer = math::vec4(lowest, highest, cirrus_height, static_cast<float>(hs));
    const CloudColumn& u = cf->uniform;
    g.uniform_column = math::vec4(u.cover, u.kind, u.rain, u.ground_m);
    const bool has_cube = cf->cube.size > 0 && cf->cube.faces == 6 && cf->cube.columns &&
                          cf->cube.columns->size() == std::size_t{6} * cf->cube.size * cf->cube.size;
    const bool has_local = cf->local.size > 0 && cf->local.faces == 1 && cf->local.columns &&
                           cf->local.columns->size() == std::size_t{cf->local.size} * cf->local.size;
    g.uniform_heights = math::vec4(u.base_m, u.top_m, has_cube ? 1.0f : 0.0f, has_local ? 1.0f : 0.0f);
    g.overrides = math::vec4(look.coverage, look.kind, look.precipitation, look.coverage_bias);
    g.overrides2 = math::vec4(look.base, look.thickness, look.evolution, look.quality);
    g.look =
        math::vec4(look.density, std::clamp(look.cirrus, 0.0f, 1.0f), look.shadow_strength, look.shadows ? 1.0f : 0.0f);
    g.wind = math::vec4(cf->wind, math::length(cf->wind));
    if (!lights.empty()) {
        g.light_dir = math::vec4(lights[0].direction, 1.0f);
        g.light_color = math::vec4(lights[0].color, 0.0f);
    }
    if (lights.size() > 1 && lights[1].weight > 0.0f) {
        g.light2_dir = math::vec4(lights[1].direction, 1.0f);
        g.light2_color = math::vec4(lights[1].color, 0.0f);
    }
    if (has_local) {
        g.local_center = math::vec4(math::vec3(cf->local.center), static_cast<float>(cf->local.extent_m));
        g.local_e1 = math::vec4(math::vec3(cf->local.e1), static_cast<float>(cf->local.focus));
        g.local_e2 = math::vec4(math::vec3(cf->local.e2), 0.0f);
    }
    for (std::size_t k = 0; k < forced_count; ++k) {
        const CloudForcing& f = cf->forced[k];
        g.forced.at(3 * k) = math::vec4(f.column.cover, f.column.kind, f.column.rain, std::clamp(f.weight, 0.0f, 1.0f));
        g.forced.at(3 * k + 1) =
            math::vec4(f.column.base_m, f.column.top_m, static_cast<float>(f.radius_m), static_cast<float>(f.edge_m));
        g.forced.at(3 * k + 2) = math::vec4(math::vec3(math::normalize(f.center)), 0.0f);
    }
    g.counts[0] = static_cast<std::uint32_t>(forced_count);
    if (cf->aurora.enabled && cf->aurora_intensity > 0.0f) {
        g.aurora_pole = math::vec4(math::vec3(math::normalize(cf->magnetic_pole)), cf->aurora_intensity);
        now.aurora = cf->aurora_intensity > 0.0f;
        g.aurora = math::vec4(std::clamp(cf->aurora_activity, 0.0f, 1.0f), cf->aurora.oval_latitude * 0.0174533f,
                              cf->aurora.speed, 0.0f);
        g.aurora_green = math::vec4(cf->aurora.green, 0.0f);
        g.aurora_red = math::vec4(cf->aurora.red, 0.0f);
    }
    // The shadow map: the tangent plane at the footpoint, its axes in render
    // space.
    const double extent = cloud_shadow_extent(radius_m, altitude_m, highest, hs);
    math::dvec3 e1;
    math::dvec3 e2;
    const math::dvec3 up_d = math::normalize(-center);
    tangent_axes(up_d, e1, e2);
    const math::dvec3 footpoint = center + up_d * radius_m;
    const double near_extent = cloud_shadow_near_extent(extent, hs);
    // The camera in the render frame, in double: a kept map's plane is placed against it.
    const math::dvec3 camera_abs = space.origin + math::dvec3(camera);
    const Impl::ShadowFit fit_now{.space = space.frame,
                                  .center = camera_abs + footpoint,
                                  .u = math::vec3(e1),
                                  .v = math::vec3(e2),
                                  .up = math::vec3(up_d),
                                  .near_extent = static_cast<float>(near_extent),
                                  .far_extent = static_cast<float>(extent)};
    // What this frame draws of the shadow map (see Impl::shadow): a strip of the back map, the front whole, or
    // nothing (the front kept).
    const bool fast_clock = s.shadow_time_s >= 0.0 && std::abs(cf->time_s - s.shadow_time_s) > shadow_fast_clock_s;
    s.shadow_time_s = cf->time_s;
    const bool front_valid = s.shadow_written.at(s.shadow_front) && s.front_fit.space == space.frame;
    const bool whole = !front_valid || fast_clock || s.shadow_every_frame;
    // A fast clock with a map in front: drawn whole every other frame, kept on the plane it was drawn on between.
    const bool hold_shadow = whole && front_valid && fast_clock && !s.shadow_every_frame && !s.shadow_held;
    if (whole) {
        s.shadow_strip = 0;  // a strip started on another plane or clock is dropped
    } else if (s.shadow_strip == 0) {
        s.back_fit = fit_now;
    }
    const Impl::ShadowFit& drawn_fit = whole ? fit_now : s.back_fit;
    const auto relative = [&](const Impl::ShadowFit& f) {
        return math::vec3(f.center - camera_abs);
    };
    g.shadow_center = math::vec4(relative(drawn_fit), drawn_fit.near_extent);
    g.shadow_u = math::vec4(drawn_fit.u, drawn_fit.far_extent);
    g.shadow_v = math::vec4(drawn_fit.v, 0.0f);
    // The formations crossfade over 40 minutes and back; cells boil upward at 0.4
    // m/s (times s_a).
    const double evolve_period = 2.0 * 40.0 * 60.0 / std::max(static_cast<double>(look.evolution), 1e-3);
    g.evolve = math::vec4(static_cast<float>(0.5 - 0.5 * std::cos(2.0 * pi * cf->time_s / evolve_period)),
                          static_cast<float>(wrap(cf->time_s * 0.4 * hs * look.evolution, period / 8.0)), view.exposure,
                          view.auto_exposure ? 1.0f : 0.0f);
    const float top_alt = std::max(highest, static_cast<float>(1000.0 * hs));
    const float pixel = now.height > 0 ? 2.0f / (view.projection[1][1] * static_cast<float>(now.height)) : 1e-3f;
    g.far_layer = math::vec4(6.0f * top_alt, 12.0f * top_alt, pixel, std::clamp(cf->frame_s, 0.0f, 0.25f));
    if (env("VEACH_CLOUDS_LOG")) {
        log::info("render", "clouds: layer {} .. {} m, altitude {} m, period {} m, far from {} m", lowest, highest,
                  altitude_m, period, 6.0f * top_alt);
    }
    // The cover's structure: octaves of a smooth field from the formations' period up to the body's radius (the
    // weather's systems are the body's; the formations, the clouds' own size).
    {
        const double finest = 1.3 * period;
        const double coarsest = std::max(1.5 * radius_m, 8.0 * finest);
        constexpr double ratio = 2.4;
        const double count = std::clamp(std::floor(std::log(coarsest / finest) / std::log(ratio)) + 1.0, 3.0, 7.0);
        g.structure = math::vec4(static_cast<float>(finest), static_cast<float>(ratio), static_cast<float>(count),
                                 static_cast<float>(radius_m));
    }
    g.size = {now.march_width, now.march_height, now.width, now.height};
    g.jitter = math::vec4(view.jitter, 0.0f, 0.0f);
    std::uint32_t flags = 0;
    if (const std::optional<std::string> debug = env("VEACH_CLOUDS_DEBUG"); debug && *debug == "weather") {
        flags |= flag_debug_weather;
    } else if (debug && *debug == "cover") {
        flags |= flag_debug_cover;
    } else if (debug && *debug == "rain") {
        flags |= flag_debug_cover | 4u;
    } else if (debug && *debug == "raw") {
        flags |= flag_debug_cover | 8u;
    }
    g.info = {static_cast<std::uint32_t>(frame.world.frame), now.continuous ? 1u : 0u, flags, 2u};

    const rhi::BufferHandle buffer = s.frames.at(device.current_frame().slot % s.frames.size());
    if (void* mapped = device.map(buffer); mapped != nullptr) {
        std::memcpy(mapped, &g, sizeof(g));
    }
    now.data = graph.import(buffer, "clouds frame", rhi::ResourceState::shader_read);

    // ---- the noise volumes, once.
    const rhi::ResourceState noise_state = s.baked ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined;
    now.shape = graph.import(s.shape, "clouds shape noise", noise_state, rhi::ResourceState::shader_read);
    now.detail = graph.import(s.detail, "clouds detail noise", noise_state, rhi::ResourceState::shader_read);
    now.formation = graph.import(s.formation, "clouds formations", noise_state, rhi::ResourceState::shader_read);
    if (!s.baked) {
        for (const auto& [pipeline, target, n, name] :
             {std::tuple{s.shape_pipeline, now.shape, shape_size, "clouds: shape noise"},
              std::tuple{s.detail_pipeline, now.detail, detail_size, "clouds: detail noise"},
              std::tuple{s.formation_pipeline, graph.mips(now.formation, 0), formation_size, "clouds: formations"}}) {
            graph.add_compute_pass(
                name, [&](PassBuilder& b) { b.write(target, rhi::ResourceState::shader_write); },
                [pipeline, target, n](PassContext& ctx) {
                    CloudParams p;
                    p.out_volume = ctx.device.descriptor(ctx.texture(target), rhi::View::storage, ctx.range(target));
                    p.extent = {n, n, n, 0};
                    ctx.cmd.set_pipeline(pipeline);
                    ctx.cmd.set_parameters(p);
                    ctx.cmd.dispatch((n + 3) / 4, (n + 3) / 4, (n + 3) / 4);
                });
        }
        for (std::uint32_t level = 1; level < formation_mips; ++level) {
            const GraphResource source = graph.mips(now.formation, level - 1);
            const GraphResource target = graph.mips(now.formation, level);
            const std::uint32_t n = formation_size >> level;
            graph.add_compute_pass(
                std::format("clouds: formations mip {}", level),
                [&](PassBuilder& b) {
                    b.read(source);
                    b.write(target, rhi::ResourceState::shader_write);
                },
                [pipeline = s.downsample_pipeline, source, target, n](PassContext& ctx) {
                    CloudParams p;
                    p.formation = ctx.device.descriptor(ctx.texture(source), rhi::View::read, ctx.range(source));
                    p.out_volume = ctx.device.descriptor(ctx.texture(target), rhi::View::storage, ctx.range(target));
                    p.extent = {n, n, n, 0};
                    ctx.cmd.set_pipeline(pipeline);
                    ctx.cmd.set_parameters(p);
                    ctx.cmd.dispatch((n + 3) / 4, (n + 3) / 4, (n + 3) / 4);
                });
        }
        s.baked = true;
    }

    // ---- the weather maps (uploaded when they changed), or their placeholders.
    const auto import_map = [&](Impl::Map& m, const CloudWeatherMap& data, bool present, const char* name,
                                std::size_t slot) -> bool {
        if (present) {
            if (auto ready = s.ensure_map(m, data, name); !ready) {
                log::error("render", ready.error());
                present = false;
            }
        }
        const bool upload = present ? !(m.written && m.key == data.key) : !m.empty_written;
        std::array<std::vector<std::uint16_t>, 2> texels;
        if (upload) {
            if (present) {
                texels = pack(data);
            } else {
                texels[0].assign(std::size_t{4} * (&m == &s.cube ? 6 : 1), std::uint16_t{0});
                texels[1] = texels[0];
            }
        }
        for (std::size_t k = 0; k < 2; ++k) {
            const rhi::TextureHandle t = present ? m.textures.at(k) : m.empty.at(k);
            const bool ready = present ? m.written : m.empty_written;
            now.handles.at(slot + k) = t;
            now.maps.at(slot + k) =
                graph.import(t, std::string(name) + (k == 0 ? " weather" : " heights"),
                             ready ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined,
                             rhi::ResourceState::shader_read);
            if (upload) {
                const std::span<const std::uint16_t> bytes(texels.at(k));
                if (auto done = upload_texture(graph, *frame.uploads, now.maps.at(slot + k),
                                               {.layer_count = &m == &s.cube ? 6u : 1u}, std::as_bytes(bytes),
                                               "clouds: weather upload");
                    !done) {
                    log::error("render", done.error());
                    return false;
                }
            }
        }
        if (upload && present) {
            m.key = data.key;
            m.written = true;
        } else if (upload) {
            m.empty_written = true;
        }
        return present;
    };
    const bool cube_ok = import_map(s.cube, cf->cube, has_cube, "clouds cube", 0);
    const bool local_ok = import_map(s.local, cf->local, has_local, "clouds local", 2);
    if (cube_ok != has_cube || local_ok != has_local) {
        // A map failed to upload: march without it rather than read stale data.
        CloudGpu* mapped = static_cast<CloudGpu*>(device.map(buffer));
        if (mapped != nullptr) {
            mapped->uniform_heights.z = cube_ok ? 1.0f : 0.0f;
            mapped->uniform_heights.w = local_ok ? 1.0f : 0.0f;
        }
    }

    // ---- the shadow map: the front whole, a strip of the back one, or nothing (see Impl::shadow).
    const auto import_shadow = [&](std::uint32_t i) {
        return graph.import(s.shadow.at(i), i == 0 ? "clouds shadow map 0" : "clouds shadow map 1",
                            s.shadow_written.at(i) ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined,
                            rhi::ResourceState::shader_read);
    };
    now.active = true;
    s.shadow_held = hold_shadow;
    const std::uint32_t front = s.shadow_front;
    const std::uint32_t back = 1 - front;
    const GraphResource front_r = import_shadow(front);
    std::optional<GraphResource> back_r;
    if (!hold_shadow) {
        const GraphResource written = whole ? front_r : *(back_r = import_shadow(back));
        const std::uint32_t rows = whole ? shadow_size : shadow_size / shadow_strips;
        const std::uint32_t first_row = whole ? 0u : s.shadow_strip * rows;
        graph.add_compute_pass(
            "clouds: shadow map",
            [&](PassBuilder& b) {
                s.read_inputs(b);
                b.write(written, rhi::ResourceState::shader_write);
            },
            [&s, pipeline = s.shadow_pipeline, written, first_row, rows](PassContext& ctx) {
                CloudParams p;
                s.bind(ctx, p);
                p.out_color = ctx.device.descriptor(ctx.texture(written), rhi::View::storage);
                p.extent = {shadow_size, first_row, rows, 0};
                ctx.cmd.set_pipeline(pipeline);
                ctx.cmd.set_parameters(p);
                ctx.cmd.dispatch((2 * shadow_size + 7) / 8, (rows + 7) / 8);
            });
        if (whole) {
            s.front_fit = fit_now;
            s.shadow_written.at(front) = true;
        } else if (++s.shadow_strip == shadow_strips) {
            // The back map is whole: it is the front from the next reader on (this frame's shading reads it).
            s.shadow_strip = 0;
            s.shadow_written.at(back) = true;
            s.shadow_front = back;
            s.front_fit = s.back_fit;
        }
    }
    const bool swapped = s.shadow_front != front;
    shadow_read = swapped ? *back_r : front_r;

    // The sky's dimming under the clouds holds whether or not they cast shadows;
    // `strength` is the shadows' own.
    const Impl::ShadowFit& f = s.front_fit;
    CloudShadowInfo info;
    info.active = true;
    info.center = relative(f);
    info.u = f.u;
    info.v = f.v;
    info.up = f.up;
    info.extent_m = f.near_extent;
    info.far_extent_m = f.far_extent;
    info.strength = look.shadows ? std::clamp(look.shadow_strength, 0.0f, 1.0f) : 0.0f;
    info.top_m = highest;
    info.map = device.descriptor(s.shadow.at(s.shadow_front));
    return info;
}

std::optional<CloudLayer> CloudRenderer::record_composite(RenderGraph& graph, const CloudCompositeInputs& in) {
    VEACH_ZONE("CloudRenderer::record_composite");
    Impl& s = *impl_;
    Impl::Frame& now = s.now;
    if (!now.active) {
        return std::nullopt;
    }
    const std::uint32_t read = s.history_last;
    const std::uint32_t write = 1 - s.history_last;
    if (auto ready = s.ensure_history(write, now.march_width, now.march_height); !ready) {
        log::error("render", ready.error());
        return std::nullopt;
    }
    // Last frame's slot keeps its own size (a step of the dynamic resolution): the resolve reads it by UV.
    const bool continuous = now.continuous && s.history_color.at(read).is_valid();
    const rhi::ResourceState before = continuous ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined;
    const GraphResource next = graph.import(s.history_color.at(write), "clouds history (next)",
                                            rhi::ResourceState::undefined, rhi::ResourceState::shader_read);
    const GraphResource next_distance = graph.import(s.history_distance.at(write), "clouds history distance (next)",
                                                     rhi::ResourceState::undefined, rhi::ResourceState::shader_read);
    // Without a history the resolve reads none (CloudGpu::info.y).
    const std::optional<GraphResource> history =
        continuous ? std::optional(graph.import(s.history_color.at(read), "clouds history", before,
                                                rhi::ResourceState::shader_read))
                   : std::nullopt;
    const std::optional<GraphResource> history_distance =
        continuous ? std::optional(graph.import(s.history_distance.at(read), "clouds history distance", before,
                                                rhi::ResourceState::shader_read))
                   : std::nullopt;
    s.history_last = write;
    s.history_valid = true;
    constexpr rhi::TextureUsage rw = rhi::TextureUsage::storage | rhi::TextureUsage::sampled;
    const GraphResource march =
        graph.create_texture({now.march_width, now.march_height, rhi::Format::rgba16_float, rw, "clouds march"});
    const GraphResource march_distance = graph.create_texture(
        {now.march_width, now.march_height, rhi::Format::rgba32_float, rw, "clouds march distance"});
    const std::array<std::uint32_t, 2> low{now.march_width, now.march_height};
    const std::array<std::uint32_t, 2> full{now.width, now.height};
    const std::optional<GraphResource> exposure = in.exposure_state;
    graph.add_compute_pass(
        "clouds: march",
        [&](PassBuilder& b) {
            in.read_sky(b);
            s.read_inputs(b);
            b.read(in.depth);
            if (exposure) {
                b.read(*exposure);
            }
            b.write(march, rhi::ResourceState::shader_write);
            b.write(march_distance, rhi::ResourceState::shader_write);
        },
        [&s, pipeline = s.march_pipeline, sky = in.sky, exposure, depth = in.depth, march, march_distance,
         low](PassContext& ctx) {
            CloudParams p;
            s.bind(ctx, p);
            p.sky = ctx.device.descriptor(sky);
            if (exposure) {
                p.exposure_state = ctx.device.descriptor(ctx.buffer(*exposure));
            }
            p.depth = ctx.device.descriptor(ctx.texture(depth));
            p.out_color = ctx.device.descriptor(ctx.texture(march), rhi::View::storage);
            p.out_distance = ctx.device.descriptor(ctx.texture(march_distance), rhi::View::storage);
            ctx.cmd.set_pipeline(pipeline);
            ctx.cmd.set_parameters(p);
            ctx.cmd.dispatch((low[0] + 7) / 8, (low[1] + 7) / 8);
        });
    graph.add_compute_pass(
        "clouds: resolve",
        [&](PassBuilder& b) {
            s.read_inputs(b);
            b.read(march);
            b.read(march_distance);
            if (history) {
                b.read(*history);
                b.read(*history_distance);
            }
            if (exposure) {
                b.read(*exposure);
            }
            b.write(next, rhi::ResourceState::shader_write);
            b.write(next_distance, rhi::ResourceState::shader_write);
        },
        [&s, pipeline = s.resolve_pipeline, exposure, march, march_distance, history, history_distance, next,
         next_distance, low](PassContext& ctx) {
            CloudParams p;
            s.bind(ctx, p);
            if (exposure) {
                p.exposure_state = ctx.device.descriptor(ctx.buffer(*exposure));
            }
            p.march = ctx.device.descriptor(ctx.texture(march));
            p.distance = ctx.device.descriptor(ctx.texture(march_distance));
            if (history) {
                p.history = ctx.device.descriptor(ctx.texture(*history));
                p.history_distance = ctx.device.descriptor(ctx.texture(*history_distance));
            }
            p.out_color = ctx.device.descriptor(ctx.texture(next), rhi::View::storage);
            p.out_distance = ctx.device.descriptor(ctx.texture(next_distance), rhi::View::storage);
            ctx.cmd.set_pipeline(pipeline);
            ctx.cmd.set_parameters(p);
            ctx.cmd.dispatch((low[0] + 7) / 8, (low[1] + 7) / 8);
        });
    graph.add_compute_pass(
        "clouds: composite",
        [&](PassBuilder& b) {
            s.read_inputs(b);
            b.read(next);
            b.read(next_distance);
            b.read(in.depth);
            b.write(in.image, rhi::ResourceState::shader_write);
            b.write(in.motion, rhi::ResourceState::shader_write);
        },
        [&s, pipeline = s.composite_pipeline, next, next_distance, depth = in.depth, image = in.image,
         motion = in.motion, full](PassContext& ctx) {
            CloudParams p;
            s.bind(ctx, p);
            p.history = ctx.device.descriptor(ctx.texture(next));
            p.history_distance = ctx.device.descriptor(ctx.texture(next_distance));
            p.depth = ctx.device.descriptor(ctx.texture(depth));
            p.out_color = ctx.device.descriptor(ctx.texture(image), rhi::View::storage);
            p.out_motion = ctx.device.descriptor(ctx.texture(motion), rhi::View::storage);
            ctx.cmd.set_pipeline(pipeline);
            ctx.cmd.set_parameters(p);
            ctx.cmd.dispatch((full[0] + 7) / 8, (full[1] + 7) / 8);
        });
    now.resolved_distance = next_distance;
    return CloudLayer{.color = next, .distance = next_distance, .width = now.march_width, .height = now.march_height};
}

void CloudRenderer::record_aurora_share(RenderGraph& graph, GraphResource image, std::uint32_t width,
                                        std::uint32_t height) {
    Impl& s = *impl_;
    const Impl::Frame& now = s.now;
    if (!now.active || !now.aurora || !now.resolved_distance) {
        return;
    }
    const GraphResource distance = *now.resolved_distance;
    graph.add_compute_pass(
        "clouds: aurora share",
        [&](PassBuilder& b) {
            s.read_inputs(b);
            b.read(distance);
            b.write(image, rhi::ResourceState::shader_write);
        },
        [&s, pipeline = s.aurora_share_pipeline, distance, image, width, height](PassContext& ctx) {
            CloudParams p;
            s.bind(ctx, p);
            p.history_distance = ctx.device.descriptor(ctx.texture(distance));
            p.out_color = ctx.device.descriptor(ctx.texture(image), rhi::View::storage);
            p.extent = {width, height, 1, 0};
            ctx.cmd.set_pipeline(pipeline);
            ctx.cmd.set_parameters(p);
            ctx.cmd.dispatch((width + 7) / 8, (height + 7) / 8);
        });
}

}  // namespace veach::render
