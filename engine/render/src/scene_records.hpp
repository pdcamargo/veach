#pragma once

// GPU records the scene renderer uploads and both renderers read (ADR 0093, ADR 0041). Each mirrors a Slang struct in
// shaders/veach/scene.slang; the sizes are asserted here.

#include <veach/core/math.hpp>
#include <veach/rhi/shader.hpp>
#include <veach/rhi/types.hpp>

#include "veach_render_shaders.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace veach::render {

// Flag bits, as in shaders/veach/material.slang.
constexpr std::uint32_t instance_has_alpha = 1u << 0;  ///< InstanceRecord::flags, as in shaders/path_tracer.slang
// TLAS instance masks, as in shaders/veach/scene.slang: visibility rays stop at any opaque hit and test coverage
// only on the alpha-tested instances.
constexpr std::uint8_t instance_mask_opaque = 1;
constexpr std::uint8_t instance_mask_alpha = 2;
constexpr std::uint32_t scene_has_alpha = 1u << 0;  ///< SceneData::flags: some instance is alpha-tested
constexpr std::uint32_t has_base_color_texture = 1u << 0;
constexpr std::uint32_t has_metallic_roughness_texture = 1u << 1;
constexpr std::uint32_t has_normal_texture = 1u << 2;
constexpr std::uint32_t has_emissive_texture = 1u << 3;
constexpr std::uint32_t alpha_mask = 1u << 4;
constexpr std::uint32_t alpha_blend = 1u << 5;
constexpr std::uint32_t double_sided = 1u << 6;
constexpr std::uint32_t emissive = 1u << 7;

/// Mirrors InstanceRecord in shaders/veach/scene.slang (304 bytes): one per drawn mesh, kept in the GPU scene
/// (gpu_scene.hpp).
struct InstanceRecord {
    rhi::DescriptorHandle vertices;
    rhi::DescriptorHandle indices;
    rhi::DescriptorHandle slots;
    std::uint32_t material_base = 0;
    std::uint32_t flags = 0;
    std::array<math::vec4, 3> object_to_world{};
    std::array<math::vec4, 3> normal_to_world{};
    std::array<math::vec4, 3> previous_object_to_world{};  ///< last frame's, in this frame's render space
    rhi::DescriptorHandle meshlets;
    rhi::DescriptorHandle meshlet_vertices;
    rhi::DescriptorHandle meshlet_triangles;
    rhi::DescriptorHandle meshlet_bounds;
    math::vec4 sphere{0.0f};  ///< object space: center, radius
    std::uint32_t meshlet_count = 0;
    std::uint32_t id = 0;  ///< surface_id(entity): the same every frame (temporal AA's disocclusion test, ADR 0061)
    std::array<std::int16_t, 4> material_wraps{};  ///< MeshDraw::material_wraps (x, y, z; w unused)
    math::vec3 material_origin{0.0f};              ///< MeshDraw::material_origin (terrain materials, ADR 0098)
    float dissolve = 0.0f;                         ///< MeshDraw::dissolve (terrain LOD cross-fades)
    rhi::DescriptorHandle deform;                  ///< RuntimeMesh::deform: per-vertex branch data (wind, VCH-181)
    float sway_height = 0.0f;                      ///< object space; 0: rigid
    float blend_m = 0.0f;                          ///< MeshDraw::blend_m (MeshBlend, VCH-177)
    math::vec4 wind{0.0f};                         ///< object space m/s times the response; w: phase time (s)
    math::vec4 wind_before{0.0f};                  ///< last frame's
    // A tile of grass blades (instance_grass, docs/specs/grass/spec.md): its vertices are blade data
    // (shaders/veach/grass.slang).
    rhi::DescriptorHandle grass;  ///< this frame's GrassFrame: the ground maps, the trample map, the wind
    float grass_density = 0.0f;   ///< the share of the tile's blades that grow (the cover's weight there)
    float grass_thin_m = 0.0f;    ///< the camera distance where half the blades remain
    float grass_end_m = 0.0f;     ///< where the blades have shrunk to nothing
    float grass_reach = 0.0f;     ///< object space: how far a vertex may move from its root (culling)
    float grass_wind = 0.0f;      ///< the wind's response (the scatter item's `wind` times Scatter::sway)
    float grass_patches = 0.0f;   ///< MeshData::grass_patches: bare, wild and flowering patches (8 bits each)
};
static_assert(sizeof(InstanceRecord) == 336);
static_assert(offsetof(InstanceRecord, grass) == 304);
static_assert(offsetof(InstanceRecord, deform) == 256);
static_assert(offsetof(InstanceRecord, wind) == 272);
static_assert(offsetof(InstanceRecord, material_origin) == 240);
static_assert(offsetof(InstanceRecord, material_wraps) == 232);
static_assert(offsetof(InstanceRecord, dissolve) == 252);
static_assert(offsetof(InstanceRecord, object_to_world) == 32);
static_assert(offsetof(InstanceRecord, previous_object_to_world) == 128);
static_assert(offsetof(InstanceRecord, meshlets) == 176);
static_assert(offsetof(InstanceRecord, sphere) == 208);
static_assert(offsetof(InstanceRecord, meshlet_count) == 224);
constexpr std::uint32_t instance_cone_culling = 1u << 1;  ///< InstanceRecord::flags: normal cones hold in render space
constexpr std::uint32_t instance_has_deform = 1u << 2;    ///< InstanceRecord::flags: `deform` holds wind data
constexpr std::uint32_t instance_ground = 1u << 3;        ///< InstanceRecord::flags: a ground draw (MeshDraw::ground)
/// InstanceRecord::flags: drawn by the camera's views only, or by the shadow maps (and the sky map) only: an instance
/// batch's LOD and the coarser one its shadow comes from (InstanceBatch::shadow_lod_m, ADR 0133).
constexpr std::uint32_t instance_camera_only = 1u << 4;
constexpr std::uint32_t instance_shadow_only = 1u << 5;
/// InstanceRecord::flags: a tile of grass blades (MeshData::grass_reach > 0): its vertices are blade data.
constexpr std::uint32_t instance_grass = 1u << 6;
/// InstanceRecord::flags: snow settles on it (veach/surface_weather.slang): an instance batch's plants and rocks. The
/// ground and grass always take it; other draws (characters, craft) never (VCH-224).
constexpr std::uint32_t instance_weathers = 1u << 7;
/// InstanceRecord::flags: impostor quads, vertices are impostor data (shaders/veach/impostor.slang, ADR 0149).
constexpr std::uint32_t instance_impostor = 1u << 8;
/// InstanceRecord::flags: drawn by an impostor bake alone; no view culls or draws it.
constexpr std::uint32_t instance_bake = 1u << 9;

/// InstanceRecord::id for a draw's entity: 24 bits of a hash, never 0xFFFFFF (temporal AA's id of the sky, taa.slang).
[[nodiscard]] constexpr std::uint32_t surface_id(std::uint64_t entity) {
    std::uint64_t h = entity * 0x9E3779B97F4A7C15ull;
    h ^= h >> 29;
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 32;
    const auto id = static_cast<std::uint32_t>(h & 0xFFFFFFu);
    return id == 0xFFFFFFu ? 0xFFFFFEu : id;
}

/// Mirrors LightRecord.
struct LightRecord {
    math::vec4 position{0.0f};
    math::vec4 direction{0.0f};
    math::vec4 radiance{0.0f};
    float cos_inner = 1.0f;
    float cos_outer = 0.0f;
    std::uint32_t kind = 0;
    float size = 0.0f;  ///< RenderLight::size: sphere radius or angular radius; 0 = punctual
};
static_assert(sizeof(LightRecord) == 64);

/// Mirrors EmissiveTriangle.
struct EmissiveTriangle {
    std::uint32_t instance = 0;
    std::uint32_t primitive = 0;
    float cdf = 0.0f;
    float pad = 0.0f;
    math::vec4 p0{0.0f};  ///< world corners: w of p0 = emissive weight, w of p1 = 1 if double sided
    math::vec4 p1{0.0f};
    math::vec4 p2{0.0f};
};
static_assert(sizeof(EmissiveTriangle) == 64);

/// The rows of the upper 3x4 of a column-major matrix.
inline std::array<math::vec4, 3> rows_of(const math::mat4& m) {
    return {math::vec4(m[0][0], m[1][0], m[2][0], m[3][0]), math::vec4(m[0][1], m[1][1], m[2][1], m[3][1]),
            math::vec4(m[0][2], m[1][2], m[2][2], m[3][2])};
}

/// Mirrors Params in shaders/display.slang.
struct alignas(16) DisplayParams {
    rhi::DescriptorHandle radiance;
    rhi::DescriptorHandle output;
    std::array<std::uint32_t, 2> size{};
    float exposure = 1.0f;
    std::uint32_t tonemap = 1;  ///< bit 0: AgX; bit 1: auto-exposure (spike SP-14); bit 2: bloom
    std::array<std::uint32_t, 2> input_size{};
    rhi::DescriptorHandle exposure_state;  ///< spike SP-14 (VCH-090): read with tonemap bit 1
    rhi::DescriptorHandle bloom;           ///< with tonemap bit 2: the bloom chain's result (bloom.cpp)
    rhi::DescriptorHandle linear_clamp;
    std::array<float, 2> bloom_texel{};  ///< 1 / its size
    float bloom_intensity = 0.0f;
    /// With tonemap bit 1: how far dim pixels take the rods' look (DarkAdaptation::mesopic); 0 leaves them as they are.
    float mesopic = 0.0f;
};
static_assert(rhi::parameters_match<DisplayParams>(
    veach_render_shaders::layout::display,
    {VEACH_PARAM(DisplayParams, radiance), VEACH_PARAM(DisplayParams, output), VEACH_PARAM(DisplayParams, size),
     VEACH_PARAM(DisplayParams, exposure), VEACH_PARAM(DisplayParams, tonemap), VEACH_PARAM(DisplayParams, input_size),
     VEACH_PARAM(DisplayParams, exposure_state), VEACH_PARAM(DisplayParams, bloom),
     VEACH_PARAM(DisplayParams, linear_clamp), VEACH_PARAM(DisplayParams, bloom_texel),
     VEACH_PARAM(DisplayParams, bloom_intensity), VEACH_PARAM(DisplayParams, mesopic)}));

}  // namespace veach::render
