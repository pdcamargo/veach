#include "atmosphere.hpp"

#include "backdrop.hpp"

#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/render/clouds.hpp>
#include <veach/render/fog.hpp>
#include <veach/render/lightning.hpp>
#include <veach/render/surface_weather.hpp>

#include "veach_render_shaders.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace veach::render {

namespace {

constexpr float pi = 3.14159265358979f;

/// Mirrors AtmosphereLutParams in shaders/atmosphere.slang.
struct alignas(16) AtmosphereLutParams {
    rhi::DescriptorHandle sky;
    rhi::DescriptorHandle output;
    std::array<std::uint32_t, 2> size{};
};
static_assert(rhi::parameters_match<AtmosphereLutParams>(veach_render_shaders::layout::atmosphere,
                                                         {VEACH_PARAM(AtmosphereLutParams, sky),
                                                          VEACH_PARAM(AtmosphereLutParams, output),
                                                          VEACH_PARAM(AtmosphereLutParams, size)}));

/// Mirrors AerialVolumeParams in shaders/aerial_volume.slang.
struct alignas(16) AerialVolumeParams {
    rhi::DescriptorHandle sky;
    rhi::DescriptorHandle output;
    rhi::DescriptorHandle fog_output;  ///< the fog volume (SkyFrame::fog_volume)
    std::array<std::uint32_t, 2> pad{};
    std::array<std::uint32_t, 4> size{};  ///< cells across, down, slices, fog slices
};
static_assert(rhi::parameters_match<AerialVolumeParams>(veach_render_shaders::layout::aerial_volume,
                                                        {VEACH_PARAM(AerialVolumeParams, sky),
                                                         VEACH_PARAM(AerialVolumeParams, output),
                                                         VEACH_PARAM(AerialVolumeParams, fog_output),
                                                         VEACH_PARAM(AerialVolumeParams, pad),
                                                         VEACH_PARAM(AerialVolumeParams, size)}));

/// Mirrors SkyFrame in shaders/veach/atmosphere.slang (a structured-buffer element: offsets asserted by hand).
struct alignas(16) SkyFrame {
    AtmosphereParams atmosphere;
    math::vec4 sun{0.0f};       ///< xyz toward the sun, w = the brightest sun's illuminance at the top (lux)
    math::vec4 camera{0.0f};    ///< x = altitude (km), y = the angle across one aerial cell's diagonal at most (rad)
    math::vec4 constant{0.0f};  ///< xyz = constant mode's radiance (nits)
    math::mat4 inverse_view_projection{1.0f};
    rhi::DescriptorHandle transmittance;
    rhi::DescriptorHandle multiscattering;
    rhi::DescriptorHandle sky_view;
    rhi::DescriptorHandle aerial;
    rhi::DescriptorHandle ambient;  ///< the medium's ambient table (veach/ambient.slang)
    rhi::DescriptorHandle linear_clamp;
    std::uint32_t mode = 0;  ///< 0 none, 1 constant, 2 physical
    std::uint32_t aerial_on = 0;
    std::uint32_t aerial_slices = 0;
    std::uint32_t aerial_cells = 0;  ///< the volume's cells across | down << 16
    // The planet block: a PlanetSky's (planet = 1), or the Sky's one sun around a center below the camera.
    math::vec4 origin{0.0f};   ///< xyz = the camera relative to the planet's center (km), w = altitude (km)
    math::vec4 frame_x{0.0f};  ///< the sky-view LUT's azimuth origin, perpendicular to local up
    math::vec4 ground{0.0f};   ///< xyz = ground albedo
    std::array<math::vec4, PlanetSky::max_occluders> occluders{};  ///< xyz = center from the planet's (km), w = radius
    std::array<math::vec4, PlanetSky::max_occluders> occluder_albedo{};  ///< w = 1: the sky draws it
    std::array<math::vec4, PlanetSky::max_suns> sun_directions{};        ///< xyz toward the sun, w = angular radius
    std::array<math::vec4, PlanetSky::max_suns> sun_colors{};            ///< xyz = illuminance at the top / sun.w
    std::uint32_t planet = 0;
    std::uint32_t sun_count = 0;
    std::uint32_t march = 0;
    std::uint32_t march_steps = 0;
    /// The starfield (ResolvedSky::stars). x = brightness (0: off), y = a pixel's angle (rad), z = limiting
    /// magnitude, w = cells per cube-map face side.
    math::vec4 stars{0.0f};
    // The space backdrop (ADR 0091, veach/backdrop.slang). Unread unless backdrop_info[3] is 1.
    math::vec4 galactic_x{0.0f};  ///< row 0 of galactic from render; w = one pixel's angle
    math::vec4 galactic_y{0.0f};  ///< row 1; w = exposure compensation (stops)
    math::vec4 galactic_z{0.0f};  ///< row 2; w = exposure follow
    math::vec4 camera_right{0.0f};
    math::vec4 camera_up{0.0f};
    math::vec4 backdrop_stars{0.0f};               ///< density, magnitude scale, saturation, 1 / reference nits
    std::array<std::uint32_t, 4> backdrop_info{};  ///< seed, width, height, on
    rhi::DescriptorHandle backdrop;
    rhi::DescriptorHandle linear_repeat;
    math::vec4 occlusion{1.0f, 0.0f, 0.0f, 0.0f};  ///< x = sky visibility, y = its reach (km)
    std::uint32_t occluder_count = 0;
    std::uint32_t reflected_suns = 0;   ///< bit i: sun i is light a body reflects (PlanetSun::reflected)
    std::uint32_t reflector_count = 0;  ///< ResolvedSky::reflected (ADR 0102)
    std::uint32_t planet_reflects = 0;  ///< 1: the planet is one of them: its ambient table fades above its air
    std::array<math::vec4, max_reflected_lights> reflector_center{};  ///< xyz from the camera (km), w = radius (km)
    std::array<math::vec4, max_reflected_lights>
        reflector_light{};                                         ///< xyz = (2/3) albedo x its sun (lux), w = air top
    std::array<math::vec4, max_reflected_lights> reflector_sun{};  ///< xyz from the body toward its sun
    // The clouds' shadow map (CloudShadowInfo, veach/atmosphere.slang's cloud_light). cloud_center.w = 0: none.
    math::vec4 cloud_center{0.0f};
    math::vec4 cloud_u{0.0f};
    math::vec4 cloud_v{0.0f};
    math::vec4 cloud_up{0.0f};
    rhi::DescriptorHandle cloud_shadow;
    std::array<std::uint32_t, 2> cloud_pad{};
    // The weather on the ground and in the air (SurfaceWeatherFrame, LightningFrame; veach/surface_weather.slang).
    math::vec4 weather_state{0.0f};   ///< wetness, puddles, snow, rain (0 to 1 each)
    math::vec4 weather_look{0.0f};    ///< darkening, ripples, streaks, time (s, wrapped every weather_time_period_s)
    math::vec4 weather_up{0.0f};      ///< xyz = up at the camera (render space), w = snow depth (m)
    math::vec4 weather_origin{0.0f};  ///< xyz = render space's origin, wrapped (weather_world_period_m); w = 1: on
    math::vec4 flash{0.0f};           ///< xyz = a lightning flash's illuminance at the camera (lux, rgb); w = haze
    math::vec4 flash_position{0.0f};  ///< xyz = the flash's light (from the camera, render axes, m), w = its spread
    // The fog (FogFrame, ADR 0150; veach/atmosphere.slang's fog_at). fog.w = 0: none.
    math::vec4 fog{0.0f};       ///< x = extinction at the floor (1/km), y = e-folding height (km), z = the floor (km
                                ///< above the ground radius), w = 1: on
    math::vec4 fog_mist{0.0f};  ///< x = mist (0 to 1), y = the banks' size (km), z = the haze's extinction at the floor
                                ///< (1/km), w = its e-folding height (km)
    math::vec4 fog_color{0.0f};  ///< xyz = albedo, w = phase g
    rhi::DescriptorHandle
        fog_volume;  ///< the fog volume: per cell and fog slice, rgb its mean light, a its optical depth
    std::uint32_t fog_slices = 0;
    std::uint32_t fog_pad = 0;
};
static_assert(offsetof(SkyFrame, inverse_view_projection) == 128);
static_assert(offsetof(SkyFrame, transmittance) == 192);
static_assert(offsetof(SkyFrame, mode) == 240);
static_assert(offsetof(SkyFrame, origin) == 256);
static_assert(offsetof(SkyFrame, occluders) == 304);
static_assert(offsetof(SkyFrame, occluder_albedo) == 368);
static_assert(offsetof(SkyFrame, sun_directions) == 432);
static_assert(offsetof(SkyFrame, sun_colors) == 496);
static_assert(offsetof(SkyFrame, planet) == 560);
static_assert(offsetof(SkyFrame, stars) == 576);
static_assert(offsetof(SkyFrame, galactic_x) == 592);
static_assert(offsetof(SkyFrame, backdrop_info) == 688);
static_assert(offsetof(SkyFrame, backdrop) == 704);
static_assert(offsetof(SkyFrame, linear_repeat) == 712);
static_assert(offsetof(SkyFrame, occlusion) == 720);
static_assert(offsetof(SkyFrame, occluder_count) == 736);
static_assert(offsetof(SkyFrame, reflector_center) == 752);
static_assert(offsetof(SkyFrame, reflector_sun) == 816);
static_assert(offsetof(SkyFrame, fog) == offsetof(SkyFrame, flash_position) + 16);
static_assert(offsetof(SkyFrame, fog_volume) == offsetof(SkyFrame, fog) + 48);
static_assert(sizeof(SkyFrame) == offsetof(SkyFrame, fog_volume) + 16);
static_assert(offsetof(SkyFrame, cloud_center) == 848);
static_assert(offsetof(SkyFrame, cloud_shadow) == 912);
static_assert(offsetof(SkyFrame, weather_state) == 928);
static_assert(offsetof(SkyFrame, flash_position) == 1008);
static_assert(sizeof(SkyFrame) == 1088);

/// The faintest luminance the backdrop's boost is measured against (nits): a quarter of the Milky Way's band. A lit
/// sky hides the boost by how much brighter it is than the backdrop's band (veach/backdrop.slang's backdrop_gain);
/// a backdrop with no band still fades under a sky this bright.
constexpr float backdrop_reference_floor = 1e-4f;

/// The format of the tables that hold luminance per lux of sun (ADR 0038, 0094): multiple scattering, the sky view,
/// the irradiance and the aerial-perspective volume. Their values reach about 0.1 near a low sun, a few 1e-7 opposite
/// it 10 degrees into twilight (multiple scattering only: that air is in the planet's shadow) and less as the sun
/// sinks. rgba16_float's smallest normal is 6.1e-5, so twilight fell into its denormals, whose fixed step of 6e-8 drew
/// the sky in flat bands, a channel at a time. Float32 keeps its precision down to 1e-38. Transmittance (0 to 1, and
/// read most often) stays rgba16_float.
constexpr rhi::Format luminance_format = rhi::Format::rgba32_float;

struct Lut {
    const char* name;
    const char* entry;
    std::uint32_t width;
    std::uint32_t height;
    rhi::Format format = luminance_format;
};
/// The per-medium tables (one pair per cache slot) and the per-frame ones.
constexpr Lut transmittance_lut{"sky transmittance", "transmittance_lut", 256, 64, rhi::Format::rgba16_float};
constexpr Lut multiscattering_lut{"sky multiple scattering", "multiscattering_lut", 32, 32};
constexpr Lut sky_view_lut{"sky view", "sky_view_lut", 192, 108};  // sky_view_size in the shader
/// The medium's ambient table (veach/ambient.slang, ADR 0096): 6 blocks of L2 SH coefficients, each sun angles x
/// altitudes, one entry per group of 64 threads. rgba32_float: deep twilight is below half floats' precision.
constexpr std::uint32_t ambient_table_angles = 64;
constexpr std::uint32_t ambient_table_heights = 16;
constexpr std::uint32_t ambient_table_blocks = 6;
constexpr Lut ambient_lut{"sky ambient", "sky_ambient_lut", ambient_table_angles * ambient_table_blocks,
                          ambient_table_heights, rhi::Format::rgba32_float};

/// The aerial-perspective volume: one cell per this many pixels across and down, and its depth slices.
constexpr std::uint32_t aerial_cell_pixels = 16;
constexpr std::uint32_t aerial_slices = 32;
/// The fog volume's depth slices (veach/atmosphere.slang's fog_w): its own, by distance, out to fog_range_km.
constexpr std::uint32_t fog_slices = 48;

/// The view direction through ndc (x, y) (reverse-Z), as aerial_cell_direction in veach/atmosphere.slang.
math::vec3 ndc_direction(const math::mat4& inverse_view_projection, math::vec2 ndc) {
    const math::vec4 near = inverse_view_projection * math::vec4(ndc, 1.0f, 1.0f);
    const math::vec4 mid = inverse_view_projection * math::vec4(ndc, 0.5f, 1.0f);
    return math::normalize(math::vec3(mid) / mid.w - math::vec3(near) / near.w);
}

/// The largest angle (radians) between view rays one aerial cell's diagonal apart: across the screen's center, where
/// a perspective projection spreads the fewest pixels over an angle. With a quarter more for rounding.
float aerial_cell_angle(const math::mat4& inverse_view_projection, std::array<std::uint32_t, 2> cells) {
    const math::vec3 center = ndc_direction(inverse_view_projection, math::vec2(0.0f));
    const math::vec3 corner = ndc_direction(
        inverse_view_projection, math::vec2(2.0f / static_cast<float>(cells[0]), 2.0f / static_cast<float>(cells[1])));
    return 1.25f * std::acos(std::clamp(math::dot(center, corner), -1.0f, 1.0f));
}

math::vec3 extinction_at(const AtmosphereParams& a, float height) {
    const float rayleigh = std::exp(-height / a.rayleigh.w);
    const float mie = std::exp(-height / a.mie.w);
    const float ozone = std::max(0.0f, 1.0f - std::abs(height - a.ozone.w) / a.planet.w);
    return math::vec3(a.rayleigh) * rayleigh + (math::vec3(a.mie) + math::vec3(a.mie_absorption)) * mie +
           math::vec3(a.ozone) * ozone;
}

/// The nearest positive hit of a sphere of `radius` from a point at distance `r` from its center, or -1.
float ray_sphere_at(math::vec3 origin, math::vec3 direction, float r, float radius) {
    const auto span = sphere_span(origin, direction, (r - radius) * (r + radius));
    if (!span) {
        return -1.0f;
    }
    return span->t0 >= 0.0f ? span->t0 : (span->t1 >= 0.0f ? span->t1 : -1.0f);
}

}  // namespace

std::optional<SphereSpan> sphere_span(math::vec3 origin, math::vec3 direction, float c) {
    const float b = math::dot(origin, direction);
    const float discriminant = b * b - c;
    if (discriminant < 0.0f) {
        return std::nullopt;
    }
    const float q = b >= 0.0f ? -b - std::sqrt(discriminant) : -b + std::sqrt(discriminant);
    const float other = q != 0.0f ? c / q : 0.0f;
    return SphereSpan{std::min(q, other), std::max(q, other)};
}

bool sphere_blocks(math::vec3 p, math::vec3 l, float radius) {
    const float b = math::dot(p, l);
    return b < 0.0f && math::dot(p, p) - b * b < radius * radius;
}

std::optional<SphereSpan> sphere_shadow_span(math::vec3 origin, math::vec3 direction, float c, math::vec3 l) {
    const float ol = math::dot(origin, l);
    const float dl = math::dot(direction, l);
    const float a = std::max(1.0f - dl * dl, 0.0f);
    const float b = math::dot(origin, direction) - ol * dl;
    const float cc = c - ol * ol;
    float enter = -1e30f;
    float leave = 1e30f;
    if (a < 1e-6f) {
        if (cc >= 0.0f) {
            return std::nullopt;
        }
    } else {
        const float discriminant = b * b - a * cc;
        if (discriminant <= 0.0f) {
            return std::nullopt;
        }
        const float q = b >= 0.0f ? -b - std::sqrt(discriminant) : -b + std::sqrt(discriminant);
        const float t0 = q / a;
        const float t1 = q != 0.0f ? cc / q : t0;
        enter = std::min(t0, t1);
        leave = std::max(t0, t1);
    }
    if (dl > 0.0f) {
        leave = std::min(leave, -ol / dl);
    } else if (dl < 0.0f) {
        enter = std::max(enter, -ol / dl);
    } else if (ol >= 0.0f) {
        return std::nullopt;
    }
    if (enter >= leave) {
        return std::nullopt;
    }
    return SphereSpan{enter, leave};
}

float aerial_slice_w(float x) {
    return std::acos(std::clamp(1.0f - 2.0f * std::sqrt(std::clamp(x, 0.0f, 1.0f)), -1.0f, 1.0f)) / pi;
}

float aerial_slice_x(float w) {
    const float f = 0.5f - 0.5f * std::cos(pi * w);
    return f * f;
}

AtmosphereLutCache::Slot AtmosphereLutCache::acquire(const AtmosphereParams& medium) {
    ++clock_;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].medium && *entries_[i].medium == medium) {
            entries_[i].used = clock_;
            return {i, false};
        }
    }
    std::size_t oldest = 0;
    for (std::size_t i = 1; i < entries_.size(); ++i) {
        if (entries_[i].used < entries_[oldest].used) {
            oldest = i;
        }
    }
    entries_[oldest] = {medium, clock_};
    ++builds_;
    return {oldest, true};
}

AtmosphereParams atmosphere_params(const Sky& sky) {
    AtmosphereParams a;
    a.rayleigh = math::vec4(math::vec3(5.802e-3f, 13.558e-3f, 33.1e-3f) * sky.rayleigh, 8.0f);
    a.mie = math::vec4(math::vec3(3.996e-3f * sky.mie), 1.2f);
    a.mie_absorption = math::vec4(math::vec3(4.40e-4f * sky.mie), sky.mie_g);
    a.ozone = math::vec4(math::vec3(0.650e-3f, 1.881e-3f, 0.085e-3f) * sky.ozone, 25.0f);
    a.planet = math::vec4(6360.0f, 6460.0f, sky.ground_albedo, 15.0f);
    return a;
}

math::vec3 sun_direction(const Sky& sky) {
    const float declination = -0.40910518f * std::cos(2.0f * pi * (sky.day_of_year + 10.0f) / 365.0f);  // 23.44 deg
    const float hour_angle = (sky.time_of_day - 12.0f) * (pi / 12.0f);
    const float latitude = math::radians(sky.latitude);
    // Local east, north, up.
    const float east = -std::cos(declination) * std::sin(hour_angle);
    const float north =
        std::sin(declination) * std::cos(latitude) - std::cos(declination) * std::cos(hour_angle) * std::sin(latitude);
    const float up =
        std::sin(declination) * std::sin(latitude) + std::cos(declination) * std::cos(hour_angle) * std::cos(latitude);
    // North is -Z turned by `north` about +Y; east is then its right (+X when north is -Z).
    const float c = std::cos(sky.north);
    const float s = std::sin(sky.north);
    const math::vec3 north_axis(-s, 0.0f, -c);
    const math::vec3 east_axis(c, 0.0f, -s);
    return math::normalize(east_axis * east + north_axis * north + math::vec3(0.0f, up, 0.0f));
}

math::vec3 atmosphere_transmittance(const AtmosphereParams& a, float altitude_km, math::vec3 direction) {
    const float r = a.planet.x + std::max(altitude_km, 0.0f);
    const math::vec3 origin(0.0f, r, 0.0f);
    if (sphere_blocks(origin, direction, a.planet.x)) {
        return math::vec3(0.0f);  // through the planet
    }
    const float length_to_top = ray_sphere_at(origin, direction, r, a.planet.y);
    if (length_to_top <= 0.0f) {
        return math::vec3(1.0f);
    }
    constexpr int steps = 40;  // as integrate_transmittance in veach/atmosphere.slang
    const float dt = length_to_top / steps;
    math::vec3 depth(0.0f);
    for (int i = 0; i < steps; ++i) {
        const math::vec3 p = origin + direction * ((static_cast<float>(i) + 0.5f) * dt);
        depth += extinction_at(a, math::length(p) - a.planet.x) * dt;
    }
    return math::exp(-depth);
}

struct AtmosphereRenderer::Impl {
    struct Target {
        rhi::TextureHandle handle;
        bool written = false;
    };
    struct MediumTables {
        Target transmittance;
        Target multiscattering;
        Target ambient;
        /// The ground albedo the ambient table was built for: the medium's cache key leaves out a planet's own.
        std::optional<math::vec3> ambient_ground;
    };
    rhi::Device* device = nullptr;
    rhi::PipelineHandle transmittance_pipeline, multiscattering_pipeline, sky_view_pipeline, ambient_pipeline,
        aerial_pipeline;
    std::array<MediumTables, AtmosphereLutCache::slots> media{};
    AtmosphereLutCache cache;
    Target sky_view, aerial, fog_volume;
    std::array<std::uint32_t, 2> aerial_size{};
    rhi::SamplerHandle linear_clamp, linear_wrap;
    std::vector<rhi::BufferHandle> frame_buffers;
    BackdropRenderer backdrop;

    ~Impl() {
        if (device == nullptr) {
            return;
        }
        device->wait_idle();
        release_frame_buffers();
        for (rhi::PipelineHandle p :
             {transmittance_pipeline, multiscattering_pipeline, sky_view_pipeline, ambient_pipeline, aerial_pipeline}) {
            if (p.is_valid()) {
                device->destroy(p);
            }
        }
        for (MediumTables& m : media) {
            destroy(m.transmittance);
            destroy(m.multiscattering);
            destroy(m.ambient);
        }
        destroy(sky_view);
        destroy(aerial);
        destroy(fog_volume);
        for (rhi::SamplerHandle s : {linear_clamp, linear_wrap}) {
            if (s.is_valid()) {
                device->destroy(s);
            }
        }
    }
    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    void destroy(Target& t) {
        if (t.handle.is_valid()) {
            device->destroy(t.handle);
        }
        t = {};
    }

    void release_frame_buffers() {
        for (rhi::BufferHandle& b : frame_buffers) {
            device->destroy(b);
        }
        frame_buffers.clear();
    }

    Result<Target> make_2d(const Lut& lut) {
        auto texture = device->create_texture(
            {lut.width, lut.height, lut.format, rhi::TextureUsage::storage | rhi::TextureUsage::sampled, lut.name});
        if (!texture) {
            return std::unexpected(texture.error());
        }
        return Target{*texture, false};
    }

    Result<rhi::PipelineHandle> make_pipeline(const rhi::ShaderLibrary* library, const char* entry,
                                              std::array<std::uint32_t, 3> group, const char* name) {
        return device->create_compute_pipeline({library, entry, group, name});
    }

    /// The volume's cells for a view of width x height pixels; recreated when they change.
    Result<> ensure_aerial(std::uint32_t width, std::uint32_t height) {
        const std::array<std::uint32_t, 2> size{
            std::clamp((width + aerial_cell_pixels - 1) / aerial_cell_pixels, 8u, 512u),
            std::clamp((height + aerial_cell_pixels - 1) / aerial_cell_pixels, 8u, 512u)};
        if (aerial.handle.is_valid() && size == aerial_size) {
            return {};
        }
        destroy(aerial);
        destroy(fog_volume);
        auto texture = device->create_texture({.width = size[0],
                                               .height = size[1],
                                               .format = luminance_format,
                                               .usage = rhi::TextureUsage::storage | rhi::TextureUsage::sampled,
                                               .debug_name = "aerial perspective",
                                               .type = rhi::TextureType::d3,
                                               .depth = aerial_slices});
        if (!texture) {
            return std::unexpected(texture.error());
        }
        aerial = {*texture, false};
        auto fog = device->create_texture({.width = size[0],
                                           .height = size[1],
                                           .format = luminance_format,
                                           .usage = rhi::TextureUsage::storage | rhi::TextureUsage::sampled,
                                           .debug_name = "fog volume",
                                           .type = rhi::TextureType::d3,
                                           .depth = fog_slices});
        if (!fog) {
            return std::unexpected(fog.error());
        }
        fog_volume = {*fog, false};
        aerial_size = size;
        return {};
    }
};

AtmosphereRenderer::AtmosphereRenderer() : impl_(std::make_unique<Impl>()) {}

AtmosphereRenderer::~AtmosphereRenderer() = default;

std::uint64_t AtmosphereRenderer::medium_builds() const {
    return impl_->cache.builds();
}

Result<> AtmosphereRenderer::prepare(rhi::Device& device) {
    Impl& s = *impl_;
    s.device = &device;
    const rhi::ShaderLibrary* luts = &veach_render_shaders::atmosphere();
    const struct {
        rhi::PipelineHandle* out;
        const rhi::ShaderLibrary* library;
        const char* entry;
        std::array<std::uint32_t, 3> group;
        const char* name;
    } pipelines[] = {
        {&s.transmittance_pipeline, luts, transmittance_lut.entry, {8, 8, 1}, transmittance_lut.name},
        {&s.multiscattering_pipeline, luts, multiscattering_lut.entry, {8, 8, 1}, multiscattering_lut.name},
        {&s.sky_view_pipeline, luts, sky_view_lut.entry, {8, 8, 1}, sky_view_lut.name},
        {&s.ambient_pipeline, luts, ambient_lut.entry, {64, 1, 1}, ambient_lut.name},  // a group per entry
        {&s.aerial_pipeline, &veach_render_shaders::aerial_volume(), "aerial_volume", {8, 8, 1}, "aerial perspective"},
    };
    for (const auto& p : pipelines) {
        auto pipeline = s.make_pipeline(p.library, p.entry, p.group, p.name);
        if (!pipeline) {
            return std::unexpected(pipeline.error());
        }
        *p.out = *pipeline;
    }
    for (Impl::MediumTables& m : s.media) {
        auto t = s.make_2d(transmittance_lut);
        if (!t) {
            return std::unexpected(t.error());
        }
        m.transmittance = *t;
        auto ms = s.make_2d(multiscattering_lut);
        if (!ms) {
            return std::unexpected(ms.error());
        }
        m.multiscattering = *ms;
        auto ambient = s.make_2d(ambient_lut);
        if (!ambient) {
            return std::unexpected(ambient.error());
        }
        m.ambient = *ambient;
    }
    auto sky_view = s.make_2d(sky_view_lut);
    if (!sky_view) {
        return std::unexpected(sky_view.error());
    }
    s.sky_view = *sky_view;
    if (auto aerial = s.ensure_aerial(1280, 720); !aerial) {
        return aerial;
    }
    auto clamp = device.create_sampler({rhi::Filter::linear, rhi::AddressMode::clamp});
    if (!clamp) {
        return std::unexpected(clamp.error());
    }
    s.linear_clamp = *clamp;
    auto wrap = device.create_sampler({rhi::Filter::linear, rhi::AddressMode::repeat});
    if (!wrap) {
        return std::unexpected(wrap.error());
    }
    s.linear_wrap = *wrap;
    return s.backdrop.prepare(device);
}

namespace {

/// The planet block of a PlanetSky: its medium, its own up, every sun scaled to the brightest, the occluders.
void fill_planet(SkyFrame& f, const PlanetSky& p) {
    f.atmosphere = p.medium;
    f.planet = 1;
    f.origin = math::vec4(-p.center, p.altitude);
    f.camera.x = p.altitude;  // y (the aerial cell angle) is the view's
    const math::vec3 up = math::normalize(-p.center);
    f.sun_count = std::min<std::uint32_t>(p.sun_count, static_cast<std::uint32_t>(p.suns.size()));
    float reference = 0.0f;
    for (std::uint32_t i = 0; i < f.sun_count; ++i) {
        const math::vec3 e = p.suns.at(i).illuminance;
        reference = std::max(reference, std::max(e.x, std::max(e.y, e.z)));
    }
    reference = std::max(reference, 1e-6f);
    for (std::uint32_t i = 0; i < f.sun_count; ++i) {
        f.sun_directions.at(i) = math::vec4(math::normalize(p.suns.at(i).direction), p.suns.at(i).angular_radius);
        f.sun_colors.at(i) = math::vec4(p.suns.at(i).illuminance / reference, 0.0f);
        f.reflected_suns |= p.suns.at(i).reflected ? 1u << i : 0u;
    }
    const math::vec3 primary = f.sun_count > 0 ? math::vec3(f.sun_directions[0]) : up;
    f.sun = math::vec4(primary, reference);
    // The LUT's azimuth origin: the first sun's horizontal direction (so its wrap faces away from it).
    math::vec3 x = primary - up * math::dot(primary, up);
    if (math::length(x) < 1e-3f) {
        x = std::abs(up.x) < 0.9f ? math::cross(up, math::vec3(1.0f, 0.0f, 0.0f))
                                  : math::cross(up, math::vec3(0.0f, 0.0f, 1.0f));
    }
    f.frame_x = math::vec4(math::normalize(x), 0.0f);
    f.ground = math::vec4(p.ground_albedo, 0.0f);
    f.occluder_count = std::min<std::uint32_t>(p.occluder_count, static_cast<std::uint32_t>(p.occluders.size()));
    for (std::uint32_t i = 0; i < f.occluder_count; ++i) {
        const PlanetOccluder& o = p.occluders.at(i);
        f.occluders.at(i) = math::vec4(o.center - p.center, o.radius);
        f.occluder_albedo.at(i) = math::vec4(o.albedo, o.draw ? 1.0f : 0.0f);
    }
    f.march = p.march;
    f.march_steps = std::max<std::uint32_t>(p.march_steps, 1);
}

/// The SkyFrame's weather block (veach/surface_weather.slang): the ground's weather and the lightning.
void fill_weather(SkyFrame& f, const RenderWorld& world, const RenderView& view) {
    const auto wrap = [](double x) {
        return x - weather_world_period_m * std::floor(x / weather_world_period_m);
    };
    const math::dvec3& origin = world.space.origin;
    f.weather_up = math::vec4(math::normalize(view.up), 0.0f);
    f.weather_origin = math::vec4(static_cast<float>(wrap(origin.x)), static_cast<float>(wrap(origin.y)),
                                  static_cast<float>(wrap(origin.z)), 0.0f);
    if (const LightningFrame* l = world.get<LightningFrame>(); l != nullptr && l->flash_illuminance > 0.0f) {
        // Lightning's light: a little blue (a hot channel), from where the flash is, camera-relative.
        f.flash = math::vec4(math::vec3(0.85f, 0.9f, 1.0f) * l->flash_illuminance, 0.0f);
        f.flash_position = math::vec4(l->flash_position - view.position, l->flash_spread_m);
    }
    if (const CloudFrame* clouds = world.get<CloudFrame>()) {
        f.flash.w = std::max(clouds->look.rain_haze, 0.0f);  // the rain's haze (aerial_volume.slang)
    }
    if (const FogFrame* fog = world.get<FogFrame>()) {
        f.fog = math::vec4(fog->density * 1000.0f, fog->height_m * 0.001f, fog->floor_m * 0.001f, 1.0f);
        f.fog_mist = math::vec4(fog->mist, fog->mist_m * 0.001f, fog->haze * 1000.0f, fog->haze_height_m * 0.001f);
        f.fog_color = math::vec4(fog->albedo, fog->g);
    }
    if (const SurfaceWeatherFrame* w = world.get<SurfaceWeatherFrame>()) {
        f.weather_state = math::vec4(w->look.wetness, w->look.puddles, w->look.snow, w->look.rain);
        const double t = w->time_s - weather_time_period_s * std::floor(w->time_s / weather_time_period_s);
        f.weather_look = math::vec4(w->darkening, w->ripples, w->streaks, static_cast<float>(t));
        f.weather_up.w = w->look.snow_depth_m;
        f.weather_origin.w = 1.0f;
    }
}

}  // namespace

SkyResources AtmosphereRenderer::record(RenderGraph& graph, const ResolvedSky& sky, const RenderView& view,
                                        const CloudShadowInfo* clouds, std::optional<GraphResource> cloud_shadow,
                                        const RenderWorld* world) {
    VEACH_ZONE("AtmosphereRenderer::record");
    Impl& s = *impl_;
    s.release_frame_buffers();  // last frame's: their submission is made, so destroy() waits for the GPU
    rhi::Device& device = *s.device;
    if (auto aerial = s.ensure_aerial(view.width, view.height); !aerial) {
        log::error("render", aerial.error());
        return {};
    }
    SkyFrame f;
    f.atmosphere = atmosphere_params(sky.settings);
    f.sun = math::vec4(sky.sun_direction, sky.sun_illuminance_top);
    const float altitude = std::max(static_cast<float>(view.height_in_frame), 0.0f) * 0.001f;
    f.camera = math::vec4(altitude, aerial_cell_angle(view.inverse_view_projection, s.aerial_size), 0.0f, 0.0f);
    f.constant = math::vec4(sky.settings.color, 0.0f);
    f.inverse_view_projection = view.inverse_view_projection;
    f.mode = sky.mode == SkyMode::physical ? 2u : sky.mode == SkyMode::constant ? 1u : 0u;
    f.aerial_on = sky.settings.aerial_perspective ? 1u : 0u;
    f.aerial_slices = aerial_slices;
    f.aerial_cells = s.aerial_size[0] | (s.aerial_size[1] << 16);
    // The Sky's flat world as a planet block, for the aerial-perspective volume: the center straight below the
    // camera (world +Y is up), one sun of color 1.
    f.origin = math::vec4(0.0f, f.atmosphere.planet.x + std::max(altitude, 0.001f), 0.0f, std::max(altitude, 0.001f));
    f.frame_x = math::vec4(1.0f, 0.0f, 0.0f, 0.0f);
    f.sun_count = 1;
    f.sun_directions[0] = math::vec4(sky.sun_direction, 0.004625f);
    f.sun_colors[0] = math::vec4(1.0f, 1.0f, 1.0f, 0.0f);
    if (sky.planet && sky.mode == SkyMode::physical) {
        fill_planet(f, *sky.planet);
    }
    // The frame's reflected light (ADR 0102), evaluated per receiver by veach/sky_lights.slang.
    f.reflector_count = static_cast<std::uint32_t>(std::min(sky.reflected.size(), max_reflected_lights));
    for (std::uint32_t k = 0; k < f.reflector_count; ++k) {
        const ReflectedBody& b = sky.reflected[k];
        f.reflector_center.at(k) = math::vec4(b.center, b.radius);
        f.reflector_light.at(k) =
            math::vec4((2.0f / 3.0f) * b.albedo * b.sun_illuminance, b.sky_planet ? b.air_top : 0.0f);
        f.reflector_sun.at(k) = math::vec4(math::normalize(b.sun_direction), 0.0f);
        f.planet_reflects |= b.sky_planet && f.planet != 0 ? 1u : 0u;
    }
    f.occlusion = math::vec4(std::clamp(view.sky_visibility.visibility, 0.0f, 1.0f),
                             std::max(view.sky_visibility.reach, 0.0f) * 0.001f, 0.0f, 0.0f);
    if (clouds != nullptr && clouds->active && clouds->extent_m > 0.0f) {
        f.cloud_center = math::vec4(clouds->center, clouds->extent_m);
        f.cloud_u = math::vec4(clouds->u, std::clamp(clouds->strength, 0.0f, 1.0f));
        f.cloud_v = math::vec4(clouds->v, clouds->far_extent_m);
        f.cloud_up = math::vec4(clouds->up, clouds->top_m);
        f.cloud_shadow = clouds->map;
    }
    if (world != nullptr) {
        fill_weather(f, *world, view);
    }

    // Only a physical sky reads (and builds) the medium's tables.
    const AtmosphereLutCache::Slot slot =
        sky.mode == SkyMode::physical ? s.cache.acquire(f.atmosphere) : AtmosphereLutCache::Slot{};
    Impl::MediumTables& tables = s.media.at(slot.index);
    f.transmittance = device.descriptor(tables.transmittance.handle);
    f.multiscattering = device.descriptor(tables.multiscattering.handle);
    f.sky_view = device.descriptor(s.sky_view.handle);
    f.aerial = device.descriptor(s.aerial.handle);
    f.fog_volume = device.descriptor(s.fog_volume.handle);
    f.fog_slices = fog_slices;
    f.ambient = device.descriptor(tables.ambient.handle);
    f.linear_clamp = device.descriptor(s.linear_clamp);
    f.linear_repeat = device.descriptor(s.linear_wrap);  // the backdrop's, when it draws, is the same

    if (sky.stars) {
        // One pixel's angle at the image's center: 2 tan(fov / 2) / height.
        const float pixel = view.height > 0 ? 2.0f / (view.projection[1][1] * static_cast<float>(view.height)) : 0.0f;
        f.stars = math::vec4(sky.stars->brightness, pixel, sky.stars->limiting_magnitude,
                             static_cast<float>(std::max<std::uint32_t>(sky.stars->cells, 1)));
    }

    // The space backdrop (ADR 0091): bake it if it changed, and put the galactic frame and the camera's axes into
    // the frame (render space turns with the camera's reference frame).
    std::optional<GraphResource> backdrop;
    if (sky.backdrop && sky.backdrop_settings.visible) {
        backdrop = s.backdrop.record(graph, *sky.backdrop);
    }
    if (backdrop) {
        const Backdrop& b = *sky.backdrop;
        const math::mat3 to_galactic = math::transpose(b.orientation);  // rows: the galactic axes in render space
        const float pixel = view.height > 0 ? 2.0f / (view.projection[1][1] * static_cast<float>(view.height)) : 1e-3f;
        const math::mat3 world_from_view = math::transpose(math::mat3(view.view));
        f.galactic_x = math::vec4(b.orientation[0], pixel);
        f.galactic_y = math::vec4(b.orientation[1], sky.backdrop_settings.exposure_compensation);
        f.galactic_z = math::vec4(b.orientation[2], std::clamp(sky.backdrop_settings.exposure_follow, 0.0f, 1.0f));
        f.camera_right = math::vec4(to_galactic * world_from_view[0], 0.0f);
        f.camera_up = math::vec4(to_galactic * world_from_view[1], 0.0f);
        f.backdrop_stars = math::vec4(b.star_density, b.star_magnitude_scale, b.star_saturation,
                                      1.0f / std::max(b.band_brightness, backdrop_reference_floor));
        const std::uint32_t width = backdrop_width(b);
        f.backdrop_info = {b.seed, width, width / 2, 1u};
        f.backdrop = device.descriptor(s.backdrop.texture());
        f.linear_repeat = device.descriptor(s.backdrop.sampler());
    }

    const std::array<SkyFrame, 1> records{f};
    auto buffer = device.create_buffer({.size = sizeof(SkyFrame),
                                        .memory = rhi::MemoryType::upload,
                                        .debug_name = "sky frame",
                                        .stride = sizeof(SkyFrame)},
                                       std::as_bytes(std::span(records)));
    if (!buffer) {
        log::error("render", buffer.error());
        return {};
    }
    s.frame_buffers.push_back(*buffer);
    const GraphResource frame = graph.import(*buffer, "sky frame", rhi::ResourceState::shader_read);
    const auto import = [&](Impl::Target& t, const char* name) {
        return graph.import(t.handle, name, t.written ? rhi::ResourceState::shader_read : rhi::ResourceState::undefined,
                            rhi::ResourceState::shader_read);
    };
    const GraphResource transmittance = import(tables.transmittance, transmittance_lut.name);
    const GraphResource multiscattering = import(tables.multiscattering, multiscattering_lut.name);
    const GraphResource sky_view = import(s.sky_view, sky_view_lut.name);
    const GraphResource ambient = import(tables.ambient, ambient_lut.name);
    const GraphResource aerial = import(s.aerial, "aerial perspective");
    const GraphResource fog_volume = import(s.fog_volume, "fog volume");

    if (sky.mode == SkyMode::physical) {
        const auto pass = [&](const Lut& lut, rhi::PipelineHandle pipeline, Impl::Target& target, GraphResource out,
                              std::initializer_list<GraphResource> inputs) {
            AtmosphereLutParams params{.sky = device.descriptor(*buffer),
                                       .output = device.descriptor(target.handle, rhi::View::storage),
                                       .size = {lut.width, lut.height}};
            // The ambient table runs a group of 64 threads per entry; the others a thread per texel.
            const std::array<std::uint32_t, 2> groups =
                &lut == &ambient_lut ? std::array<std::uint32_t, 2>{ambient_table_angles, ambient_table_heights}
                                     : std::array<std::uint32_t, 2>{(lut.width + 7) / 8, (lut.height + 7) / 8};
            const std::vector<GraphResource> reads(inputs);
            graph.add_compute_pass(
                lut.name,
                [&](PassBuilder& b) {
                    b.read(frame);
                    for (const GraphResource input : reads) {
                        b.read(input);
                    }
                    b.write(out, rhi::ResourceState::shader_write);
                },
                [params, pipeline, groups](PassContext& ctx) {
                    ctx.cmd.set_pipeline(pipeline);
                    ctx.cmd.set_parameters(params);
                    ctx.cmd.dispatch(groups[0], groups[1]);
                });
            target.written = true;
        };
        // The transmittance and multiple-scattering tables depend only on the medium: built when the cache says.
        if (slot.build) {
            pass(transmittance_lut, s.transmittance_pipeline, tables.transmittance, transmittance, {});
            pass(multiscattering_lut, s.multiscattering_pipeline, tables.multiscattering, multiscattering,
                 {transmittance});
        }
        // The ambient table depends on the medium and its ground: built with the medium's tables, or when a planet's
        // ground albedo changes.
        const math::vec3 ground = sky.planet ? sky.planet->ground_albedo : math::vec3(f.atmosphere.planet.z);
        if (slot.build || tables.ambient_ground != ground) {
            pass(ambient_lut, s.ambient_pipeline, tables.ambient, ambient, {transmittance, multiscattering});
            tables.ambient_ground = ground;
        }
        pass(sky_view_lut, s.sky_view_pipeline, s.sky_view, sky_view, {transmittance, multiscattering});
        const AerialVolumeParams params{.sky = device.descriptor(*buffer),
                                        .output = device.descriptor(s.aerial.handle, rhi::View::storage),
                                        .fog_output = device.descriptor(s.fog_volume.handle, rhi::View::storage),
                                        .size = {s.aerial_size[0], s.aerial_size[1], aerial_slices, fog_slices}};
        graph.add_compute_pass(
            "aerial perspective",
            [&](PassBuilder& b) {
                b.read(frame);
                b.read(transmittance);
                b.read(multiscattering);
                b.read(ambient);  // the sky's light on the fog
                if (cloud_shadow) {
                    b.read(*cloud_shadow);  // the air under the clouds is in their shade
                }
                b.write(aerial, rhi::ResourceState::shader_write);
                b.write(fog_volume, rhi::ResourceState::shader_write);
            },
            [params, pipeline = s.aerial_pipeline](PassContext& ctx) {
                ctx.cmd.set_pipeline(pipeline);
                ctx.cmd.set_parameters(params);
                ctx.cmd.dispatch((params.size[0] + 7) / 8, (params.size[1] + 7) / 8);
            });
        s.aerial.written = true;
        s.fog_volume.written = true;
    }

    const std::array<GraphResource, 6> targets{transmittance, multiscattering, sky_view, ambient, aerial, fog_volume};
    return {*buffer, [frame, targets, backdrop](PassBuilder& b) {
                b.read(frame);
                for (const GraphResource& t : targets) {
                    b.read(t);
                }
                if (backdrop) {
                    b.read(*backdrop);
                }
            }};
}

}  // namespace veach::render
