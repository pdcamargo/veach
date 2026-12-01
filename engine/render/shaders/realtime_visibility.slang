// The real-time renderer's visibility pass (docs/adr/0093-gpu-driven-core.md): the meshlets culling kept, from its
// compacted draw lists (gpu_cull.slang), one indirect draw per list and one draw instance per meshlet, by vertex
// pulling. Each pixel stores {instance, meshlet << 7 | triangle} in an rg32_uint target, with reverse-Z depth, and
// its motion: where the surface was on screen last frame, as an offset in UV (previous minus current), for temporal
// accumulation (ADR 0061). Opaque lists draw with vis_fs, alpha-tested ones with vis_fs_masked. Every surface is
// rasterized two-sided, as in photo mode; which side is shaded follows the material (ADR 0078). Compiled into each
// app's shader library with its materials (veach_add_scene_shaders). Layout matches render::VisibilityParams.

import veach.bindless;
import veach.impostor;
import veach.material;
import veach.materials_generated;  // evaluateAlpha(kind, c)
import veach.scene;

struct VisibilityParams {
    float4x4 view_projection;
    float4x4 previous_view_projection;  ///< last frame's without jitter, in this frame's render space
    DescriptorHandle<StructuredBuffer<InstanceRecord>> instances;
    DescriptorHandle<StructuredBuffer<MaterialRecord>> materials;
    DescriptorHandle<StructuredBuffer<uint2>> visible;  ///< the draw lists: instance, meshlet
    float2 inverse_size;                                ///< 1 / the target's size in pixels
    uint list_offset;                                   ///< this draw's list in `visible`
    uint frame;  ///< the device frame: dissolving instances' dither changes every frame (MeshDraw::dissolve)
    float2 jitter;  ///< UV: how far view_projection's sub-pixel jitter moves every point this frame (ADR 0061)
    /// The alpha test's UV footprint scale: the render scale here (ADR 0130), 1 for a shadow map.
    float gradient_scale;
    uint flags;  ///< visibility_rigid
    uint pad1;
    uint pad2;
};
[[vk::push_constant]] ConstantBuffer<VisibilityParams> visibility;
/// VisibilityParams::flags: casters without the wind's sway (a far shadow cascade, texels coarser than it: ADR 0133).
static const uint visibility_rigid = 1u;

struct VisibilityVertex {
    float4 position : SV_Position;
    float4 previous : TEXCOORD0;  ///< clip position last frame
    float2 uv : TEXCOORD1;
    nointerpolation uint2 id : TEXCOORD2;  ///< instance, meshlet << 7 | triangle
};

struct VisibilityTargets {
    uint2 id : SV_Target0;
    float2 motion : SV_Target1;
};

[shader("vertex")]
VisibilityVertex vis_vs(uint vertex: SV_VertexID, uint draw_instance: SV_InstanceID) {
    veach_scene.instances = visibility.instances;
    const uint2 entry = visibility.visible[visibility.list_offset + draw_instance];
    const InstanceRecord inst = visibility.instances[entry.x];
    const uint meshlet = entry.y;
    const uint triangle = vertex / 3;
    VisibilityVertex out;
    out.uv = float2(0.0, 0.0);
    out.previous = float4(0.0, 0.0, 0.0, 1.0);
    out.id = uint2(entry.x, (meshlet << 7) | triangle);
    if (triangle >= nonuniform(inst.meshlets)[meshlet * 8 + 3]) {
        out.position = float4(0.0, 0.0, 0.0, 1.0);  // past the meshlet's triangles: all corners equal, no area
        return out;
    }
    const TriangleRef t = meshlet_triangle(inst, meshlet, triangle);
    const uint corner = vertex % 3;
    const uint index = corner == 0 ? t.vertices.x : (corner == 1 ? t.vertices.y : t.vertices.z);
    float3 now;
    float3 before;
    vertex_positions(inst, index, now, before);
    out.position = mul(visibility.view_projection, float4(to_world(inst.object_to_world, now, 1.0), 1.0));
    out.previous =
        mul(visibility.previous_view_projection, float4(to_world(inst.previous_object_to_world, before, 1.0), 1.0));
    out.uv = vertex_uv(inst, index);
    return out;
}

/// Previous minus current position on screen, in UV (y down), without this frame's jitter: a still surface under a
/// still camera has none.
float2 motion_of(VisibilityVertex in) {
    const float2 ndc = in.previous.xy / in.previous.w;
    const float2 previous = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    return previous - (in.position.xy * visibility.inverse_size - visibility.jitter);
}

[shader("fragment")]
VisibilityTargets vis_fs(VisibilityVertex in) {
    VisibilityTargets out;
    out.id = in.id;
    out.motion = motion_of(in);
    return out;
}

/// A masked material's coverage at `uv`, filtered over the pixel's footprint (the UV's screen derivatives, times the
/// render scale): a texture's alpha from the mip the shading reads its color from (mips cooked to keep a cutout's
/// coverage), a procedural pattern band-limited to what the pixel can hold (ADR 0133). At mip 0 a leaf atlas or a card
/// of blades thinner than a pixel was sampled at random points of its detail, a different set each frame of jitter.
float masked_alpha(MaterialRecord material, float2 uv, float2 uv_dx, float2 uv_dy) {
    SurfaceInput surface = {};
    surface.uv = uv;
    surface.uv_dx = uv_dx * visibility.gradient_scale;
    surface.uv_dy = uv_dy * visibility.gradient_scale;
    MaterialContext ctx = { surface, material };
    return evaluateAlpha(material.kind, ctx);
}

/// Alpha-tested lists: masked materials test their cutoff, blended ones 0.5 (no transparency yet); dissolving
/// instances (terrain LOD cross-fades) cover their share of a per-pixel dither.
[shader("fragment")]
VisibilityTargets vis_fs_masked(VisibilityVertex in) {
    // The footprint first, in uniform control flow (before any discard).
    const float2 uv_dx = ddx(in.uv);
    const float2 uv_dy = ddy(in.uv);
    const InstanceRecord inst = visibility.instances[in.id.x];
    if (!dissolve_covers(inst.dissolve, in.position.xy, visibility.frame)) {
        discard;
    }
    const uint slot = nonuniform(inst.meshlets)[(in.id.y >> 7) * 8 + 4];
    const MaterialRecord material = visibility.materials[inst.material_base + slot];
    const float cutoff = (material.flags & material_alpha_mask) != 0 ? material.alpha_cutoff : 0.5;
    if ((material.flags & (material_alpha_mask | material_alpha_blend)) != 0 &&
        masked_alpha(material, in.uv, uv_dx, uv_dy) < cutoff) {
        discard;
    }
    VisibilityTargets out;
    out.id = in.id;
    out.motion = motion_of(in);
    return out;
}

// ---- shadow casters (shaders/veach/shadows.slang, shadows.cpp): depth only, into one cascade of a sun's shadow map.
// The same draw lists and vertex pulling, with the cascade's orthographic view_projection (reverse-Z: 1 toward the
// sun). Casters between the cascade and the sun, beyond its near plane, are flattened onto it rather than clipped
// ("pancaking"), so a cascade's depth range need only cover its receivers.

struct ShadowVertex {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    nointerpolation uint2 id : TEXCOORD1;  ///< instance, meshlet
};

/// The mesh vertex at corner `corner` of the meshlet's triangle: the one index this vertex needs, not the triangle's
/// three (a shadow pass is all vertex work).
uint meshlet_corner(InstanceRecord inst, uint meshlet, uint triangle, uint corner) {
    const uint vertex_offset = nonuniform(inst.meshlets)[meshlet * 8];
    const uint triangle_offset = nonuniform(inst.meshlets)[meshlet * 8 + 1];
    const uint packed = nonuniform(inst.meshlet_triangles)[triangle_offset + triangle];
    return nonuniform(inst.meshlet_vertices)[vertex_offset + ((packed >> (8 * corner)) & 0xFFu)];
}

/// A caster's corner in the cascade's clip space, flattened onto its near plane if beyond it. Impostor quads face the
/// light (the orthographic view_projection's depth row points at it: reverse-Z, 1 toward the light).
float4 shadow_position(InstanceRecord inst, uint vertex) {
    veach_impostor_light = normalize(visibility.view_projection[2].xyz);
    const float3 p = vertex_position(inst, vertex, false, (visibility.flags & visibility_rigid) != 0, true);
    float4 position = mul(visibility.view_projection, float4(to_world(inst.object_to_world, p, 1.0), 1.0));
    position.z = min(position.z, position.w);  // orthographic: w is 1
    return position;
}

/// Alpha-tested casters: the position and the UV their coverage test needs.
[shader("vertex")]
ShadowVertex shadow_vs(uint vertex: SV_VertexID, uint draw_instance: SV_InstanceID) {
    veach_scene.instances = visibility.instances;
    const uint2 entry = visibility.visible[visibility.list_offset + draw_instance];
    const InstanceRecord inst = visibility.instances[entry.x];
    const uint triangle = vertex / 3;
    ShadowVertex out;
    out.uv = float2(0.0, 0.0);
    out.id = entry;
    if (triangle >= nonuniform(inst.meshlets)[entry.y * 8 + 3]) {
        out.position = float4(0.0, 0.0, 0.0, 1.0);
        return out;
    }
    const uint corner = meshlet_corner(inst, entry.y, triangle, vertex % 3);
    out.position = shadow_position(inst, corner);
    out.uv = vertex_uv(inst, corner);
    return out;
}

struct ShadowDepthVertex {
    float4 position : SV_Position;
};

/// Opaque casters: the position only.
[shader("vertex")]
ShadowDepthVertex shadow_vs_opaque(uint vertex: SV_VertexID, uint draw_instance: SV_InstanceID) {
    veach_scene.instances = visibility.instances;
    const uint2 entry = visibility.visible[visibility.list_offset + draw_instance];
    const InstanceRecord inst = visibility.instances[entry.x];
    const uint triangle = vertex / 3;
    ShadowDepthVertex out;
    if (triangle >= nonuniform(inst.meshlets)[entry.y * 8 + 3]) {
        out.position = float4(0.0, 0.0, 0.0, 1.0);
        return out;
    }
    out.position = shadow_position(inst, meshlet_corner(inst, entry.y, triangle, vertex % 3));
    return out;
}

/// Opaque casters: depth only.
[shader("fragment")]
void shadow_fs(ShadowDepthVertex in) {}

/// The ground map (instance batches that snap to the ground, VCH-184): one ground draw (a terrain chunk) seen from
/// above with an orthographic view_projection, depth only, a vertex per index; its record is `list_offset`.
[shader("vertex")]
ShadowDepthVertex ground_vs(uint vertex: SV_VertexID) {
    veach_scene.instances = visibility.instances;
    const InstanceRecord inst = visibility.instances[visibility.list_offset];
    const float3 p = fetch_rest(inst, nonuniform(inst.indices)[vertex]).position;
    ShadowDepthVertex out;
    out.position = mul(visibility.view_projection, float4(to_world(inst.object_to_world, p, 1.0), 1.0));
    return out;
}

/// The ground map with the ground's albedo (grass blades take it at their roots, veach/grass.slang): the same draw,
/// each fragment knowing its triangle and barycentrics, so the material can be evaluated there.
struct GroundAlbedoVertex {
    float4 position : SV_Position;
    float2 bary : TEXCOORD0;
    nointerpolation uint primitive : TEXCOORD1;
};

[shader("vertex")]
GroundAlbedoVertex ground_albedo_vs(uint vertex: SV_VertexID) {
    veach_scene.instances = visibility.instances;
    const InstanceRecord inst = visibility.instances[visibility.list_offset];
    const float3 p = fetch_rest(inst, nonuniform(inst.indices)[vertex]).position;
    GroundAlbedoVertex out;
    out.position = mul(visibility.view_projection, float4(to_world(inst.object_to_world, p, 1.0), 1.0));
    const uint corner = vertex % 3;
    out.bary = float2(corner == 1 ? 1.0 : 0.0, corner == 2 ? 1.0 : 0.0);
    out.primitive = vertex / 3;
    return out;
}

/// The ground's albedo under the fragment: its material's base color, filtered over the map's texel (`jitter` holds
/// the texel's size in meters; previous_view_projection's first column the map's up).
[shader("fragment")]
float4 ground_albedo_fs(GroundAlbedoVertex in) : SV_Target0 {
    veach_scene.instances = visibility.instances;
    veach_scene.materials = visibility.materials;
    const InstanceRecord inst = visibility.instances[visibility.list_offset];
    const float3 up = visibility.previous_view_projection[0].xyz;
    const TriangleRef tri = triangle_of(inst, in.primitive);
    Corner c0;
    Corner c1;
    Corner c2;
    triangle_corners(inst, tri, c0, c1, c2);
    const float3 w = float3(1.0 - in.bary.x - in.bary.y, in.bary.x, in.bary.y);
    const float3 at = to_world(inst.object_to_world, c0.position * w.x + c1.position * w.y + c2.position * w.z, 1.0);
    TriangleHit hit = surface_of_corners(inst, tri, c0, c1, c2, in.bary, at + up * 100.0);
    const float texel = visibility.jitter.x;
    hit.surface.object_dx = float3(texel, 0.0, 0.0);
    hit.surface.object_dy = float3(0.0, 0.0, texel);
    hit.surface.uv_dx = float2(texel, 0.0);
    hit.surface.uv_dy = float2(0.0, texel);
    MaterialContext ctx = { hit.surface, hit.material };
    const SurfaceSample sample = evaluateSurface(hit.material.kind, ctx);
    return float4(sample.base_color, 1.0);
}

/// Alpha-tested casters: the visibility pass's coverage test, so foliage casts the shadow of its cards' texels.
[shader("fragment")]
void shadow_fs_masked(ShadowVertex in) {
    const float2 uv_dx = ddx(in.uv);
    const float2 uv_dy = ddy(in.uv);
    const InstanceRecord inst = visibility.instances[in.id.x];
    const uint slot = nonuniform(inst.meshlets)[in.id.y * 8 + 4];
    const MaterialRecord material = visibility.materials[inst.material_base + slot];
    const float cutoff = (material.flags & material_alpha_mask) != 0 ? material.alpha_cutoff : 0.5;
    if ((material.flags & (material_alpha_mask | material_alpha_blend)) != 0 &&
        masked_alpha(material, in.uv, uv_dx, uv_dy) < cutoff) {
        discard;
    }
}

// ---- impostor bakes (ADR 0149, veach/impostor.slang): a model drawn into an atlas of impostor_frames^2 frames, one
// draw instance per frame. Each frame is an orthographic view along its hemi-octahedral direction of the sphere
// view_projection[0] holds (object space: center, radius) in its square of the atlas; the material is evaluated per
// texel as the shading would see it from that direction: albedo (sRGB-encoded) and coverage, and the shading normal
// (object space) with the share of light the surface lets through. The record at list_offset is the model with an
// identity transform (instance_bake).

struct ImpostorBakeVertex {
    float4 position : SV_Position;
    float2 bary : TEXCOORD0;
    float2 uv : TEXCOORD1;
    nointerpolation uint primitive : TEXCOORD2;
    nointerpolation uint frame : TEXCOORD3;
};

struct ImpostorBakeTargets {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
};

[shader("vertex")]
ImpostorBakeVertex impostor_bake_vs(uint vertex: SV_VertexID, uint frame: SV_InstanceID) {
    veach_scene.instances = visibility.instances;
    const InstanceRecord inst = visibility.instances[visibility.list_offset];
    const uint index = nonuniform(inst.indices)[vertex];
    const float3 p = fetch_rest(inst, index).position;
    const float4 sphere = visibility.view_projection[0];
    const uint2 cell = uint2(frame % impostor_frames, frame / impostor_frames);
    const float3 d = impostor_frame_direction(cell);
    float3 right;
    float3 up;
    impostor_axes(d, right, up);
    const float3 q = (p - sphere.xyz) / sphere.w;
    const float2 local = float2(dot(q, right), dot(q, up)) * 0.5 + 0.5;
    const float2 atlas = impostor_atlas_uv(cell, saturate(local));
    ImpostorBakeVertex out;
    out.position = float4(atlas.x * 2.0 - 1.0, 1.0 - atlas.y * 2.0, saturate(0.5 + 0.5 * dot(q, d)), 1.0);
    const uint corner = vertex % 3;
    out.bary = float2(corner == 1 ? 1.0 : 0.0, corner == 2 ? 1.0 : 0.0);
    out.uv = float2(nonuniform(inst.vertices)[index * 12 + 10], nonuniform(inst.vertices)[index * 12 + 11]);
    out.primitive = vertex / 3;
    out.frame = frame;
    return out;
}

float impostor_srgb(float c) {
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

[shader("fragment")]
ImpostorBakeTargets impostor_bake_fs(ImpostorBakeVertex in) {
    // The footprint first, in uniform control flow (before any discard): the bake's texel, as the visibility pass's.
    const float2 uv_dx = ddx(in.uv);
    const float2 uv_dy = ddy(in.uv);
    veach_scene.instances = visibility.instances;
    veach_scene.materials = visibility.materials;
    const InstanceRecord inst = visibility.instances[visibility.list_offset];
    const TriangleRef tri = triangle_of(inst, in.primitive);
    const MaterialRecord material = visibility.materials[inst.material_base + tri.slot];
    const float cutoff = (material.flags & material_alpha_mask) != 0 ? material.alpha_cutoff : 0.5;
    if ((material.flags & (material_alpha_mask | material_alpha_blend)) != 0 &&
        masked_alpha(material, in.uv, uv_dx, uv_dy) < cutoff) {
        discard;
    }
    const float3 d = impostor_frame_direction(uint2(in.frame % impostor_frames, in.frame / impostor_frames));
    Corner c0;
    Corner c1;
    Corner c2;
    triangle_corners(inst, tri, c0, c1, c2);
    const float3 w = float3(1.0 - in.bary.x - in.bary.y, in.bary.x, in.bary.y);
    const float3 at = c0.position * w.x + c1.position * w.y + c2.position * w.z;
    TriangleHit hit = surface_of_corners(inst, tri, c0, c1, c2, in.bary, at + d * 1000.0);
    hit.surface.uv_dx = uv_dx;
    hit.surface.uv_dy = uv_dy;
    const float texel = 2.0 * visibility.view_projection[0].w / visibility.jitter.x;
    hit.surface.object_dx = float3(texel, 0.0, 0.0);
    hit.surface.object_dy = float3(0.0, texel, 0.0);
    MaterialContext ctx = { hit.surface, hit.material };
    const SurfaceSample sample = evaluateSurface(hit.material.kind, ctx);
    const float y = max(dot(sample.base_color, float3(0.2126, 0.7152, 0.0722)), 1e-4);
    const float share = saturate(dot(sample.transmission, float3(0.2126, 0.7152, 0.0722)) / y);
    ImpostorBakeTargets out;
    out.albedo = float4(impostor_srgb(saturate(sample.base_color.r)), impostor_srgb(saturate(sample.base_color.g)),
                        impostor_srgb(saturate(sample.base_color.b)), 1.0);
    out.normal = float4(normalize(sample.normal) * 0.5 + 0.5, share);
    return out;
}
