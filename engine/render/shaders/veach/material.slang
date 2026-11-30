// The material model (docs/adr/0035-material-model.md). A material is a type
// conforming to IMaterial; every function has a default, and a material
// overrides only what it changes:
//
//   import veach.material;
//   struct GlowMaterial : IMaterial {
//       override float3 evalEmission(MaterialContext c) { return standardEmission(c) * stripes(c.surface.uv); }
//   };
//
// Materials describe surfaces; renderers own light transport. Material
// functions are pure and sample textures with explicit gradients (SurfaceInput's
// uv_dx/uv_dy; zero samples mip 0): they run in compute and ray-query shaders.

import veach.bindless;  // every DescriptorHandle dereference is checked in debug builds (ADR 0027)

/// Where on a surface the material is evaluated. World space.
struct SurfaceInput {
    float3 position;
    float3 geometric_normal;  ///< faces the viewer
    float3 normal;            ///< interpolated vertex normal, same side as geometric_normal
    /// 1: the triangle's front faces the viewer; -1: its back does (geometric_normal and, for a double-sided material,
    /// normal were turned to the viewer); 0: unknown, taken as the front.
    float side;
    float4 tangent;           ///< xyz, w = bitangent sign
    float2 uv;
    float2 uv_dx;             ///< UV change to the next pixel in x and y (texture filtering); 0 = sample mip 0
    float2 uv_dy;
    float3 view;              ///< towards the viewer
    // For procedural and triplanar materials (terrain, docs/specs/terrain-materials/spec.md): the surface in the
    // mesh's own space. World directions are mul(object_to_world, v).
    float3 object_position;   ///< interpolated vertex positions, object space
    float3 object_normal;     ///< interpolated vertex normal, object space, unit, same side as `normal`
    float4 object_tangent;    ///< interpolated vertex tangents as stored (meshes may carry other data there)
    float3 object_dx;         ///< object_position's change to the next pixel in x and y; 0 = sample mip 0
    float3 object_dy;
    float3 material_origin;   ///< the draw's MeshDraw::material_origin
    float3 material_wraps;    ///< whole periods material_origin was wrapped by (MeshDraw::material_wraps)
    float3x3 object_to_world; ///< the instance transform's linear part
};

static const uint material_has_base_color_texture = 1u << 0;
static const uint material_has_metallic_roughness_texture = 1u << 1;
static const uint material_has_normal_texture = 1u << 2;
static const uint material_has_emissive_texture = 1u << 3;
static const uint material_alpha_mask = 1u << 4;
static const uint material_alpha_blend = 1u << 5;
static const uint material_double_sided = 1u << 6;
static const uint material_emissive = 1u << 7;  ///< sampled as a light (ADR 0041)

/// 128 bytes, one per material in the scene's material buffer. Mirrors render::MaterialRecord (C++).
/// Only float4, uint2 handles and scalars: identical layout on DXIL and Metal.
struct MaterialRecord {
    uint kind;  ///< which IMaterial type evaluates it (the generated evaluateSurface switch)
    uint flags;
    float alpha_cutoff;
    float normal_scale;
    float4 base_color;
    float4 emission_metallic;  ///< xyz: emissive factor x strength (nits), w: metallic
    float roughness;
    float emissive_weight;  ///< luminance weight for light sampling
    DescriptorHandle<SamplerState> sampler;
    DescriptorHandle<Texture2D<float4>> base_color_texture;          ///< sRGB
    DescriptorHandle<Texture2D<float4>> metallic_roughness_texture;  ///< G roughness, B metallic
    DescriptorHandle<Texture2D<float4>> normal_texture;              ///< tangent space
    DescriptorHandle<Texture2D<float4>> emissive_texture;            ///< sRGB
    float4 custom0;  ///< for app materials (MaterialAsset::custom)
    /// 2D arrays for kinds that sample them (TerrainMaterial: the layers), MaterialAsset::array_textures.
    DescriptorHandle<Texture2DArray<float4>> array_texture0;
    DescriptorHandle<Texture2DArray<float4>> array_texture1;
};

struct MaterialContext {
    SurfaceInput surface;
    MaterialRecord record;
};

/// What a material says about a surface point. Renderers turn it into light with the glTF BRDF.
struct SurfaceSample {
    float3 base_color;
    float alpha;
    float3 normal;  ///< shading normal, world space, unit length
    float metallic;
    float roughness;
    float3 emission;  ///< radiance leaving the front side, nits
    /// A thin sheet's diffuse transmittance (a leaf, a grass blade): the share of the light reaching its far side that
    /// leaves the near side, spread as Lambert's. 0 for anything solid or opaque (ADR 0133).
    float3 transmission;
};

/// Material handles come from per-hit records, so they differ across a wave: `nonuniform` is required (without it
/// the shader may use one lane's descriptor for all lanes, which is undefined).
float4 sampleTexture(DescriptorHandle<Texture2D<float4>> texture, DescriptorHandle<SamplerState> sampler, float2 uv) {
    return nonuniform(texture)->SampleLevel(nonuniform(sampler), uv, 0.0);
}

/// Filtered by the surface's UV gradients (the real-time renderer); mip 0 when they are zero (the path tracer).
float4 sampleTexture(DescriptorHandle<Texture2D<float4>> texture, DescriptorHandle<SamplerState> sampler,
                     SurfaceInput s) {
    if (all(s.uv_dx == 0.0) && all(s.uv_dy == 0.0)) {
        return sampleTexture(texture, sampler, s.uv);
    }
    return nonuniform(texture)->SampleGrad(nonuniform(sampler), s.uv, s.uv_dx, s.uv_dy);
}

// ---- the defaults: glTF metallic-roughness. Public, so overrides can extend them. ------------------------

float4 standardBaseColor(MaterialContext c) {
    float4 color = c.record.base_color;
    if ((c.record.flags & material_has_base_color_texture) != 0) {
        color *= sampleTexture(c.record.base_color_texture, c.record.sampler, c.surface);
    }
    return color;
}

float3 standardNormal(MaterialContext c) {
    const float3 n = normalize(c.surface.normal);
    if ((c.record.flags & material_has_normal_texture) == 0) {
        return n;
    }
    float3 t = c.surface.tangent.xyz - n * dot(n, c.surface.tangent.xyz);
    if (dot(t, t) < 1e-12) {
        return n;
    }
    t = normalize(t);
    const float3 b = cross(n, t) * (c.surface.tangent.w < 0.0 ? -1.0 : 1.0);
    float3 m = sampleTexture(c.record.normal_texture, c.record.sampler, c.surface).xyz * 2.0 - 1.0;
    m.xy *= c.record.normal_scale;
    const float3 shading = normalize(m.x * t + m.y * b + m.z * n);
    // A normal map must not tip the shading normal below the surface the viewer sees.
    return dot(shading, c.surface.geometric_normal) > 0.0 ? shading : n;
}

float2 standardMetallicRoughness(MaterialContext c) {
    float2 mr = float2(c.record.emission_metallic.w, c.record.roughness);
    if ((c.record.flags & material_has_metallic_roughness_texture) != 0) {
        const float4 s = sampleTexture(c.record.metallic_roughness_texture, c.record.sampler, c.surface);
        mr *= float2(s.b, s.g);
    }
    return mr;
}

float3 standardEmission(MaterialContext c) {
    float3 e = c.record.emission_metallic.xyz;
    if ((c.record.flags & material_has_emissive_texture) != 0) {
        e *= sampleTexture(c.record.emissive_texture, c.record.sampler, c.surface).rgb;
    }
    return e;
}

interface IMaterial {
    /// rgb and alpha (coverage for alpha masking and blending).
    float4 evalBaseColor(MaterialContext c) { return standardBaseColor(c); }
    /// World-space shading normal.
    float3 evalNormal(MaterialContext c) { return standardNormal(c); }
    /// x metallic, y perceptual roughness.
    float2 evalMetallicRoughness(MaterialContext c) { return standardMetallicRoughness(c); }
    /// Emitted radiance, nits.
    float3 evalEmission(MaterialContext c) { return standardEmission(c); }
    /// Diffuse transmittance of a thin sheet (SurfaceSample::transmission); none by default.
    float3 evalTransmission(MaterialContext c) { return float3(0.0, 0.0, 0.0); }
    /// Everything at once. The default asks the four functions above; a material whose channels share their work
    /// (terrain: one set of texture fetches for color, normal and roughness) overrides this instead.
    SurfaceSample evalSurface(MaterialContext c) { return evaluateChannels(this, c); }
};

/// glTF metallic-roughness: every default.
struct StandardMaterial : IMaterial {};

SurfaceSample evaluate<M : IMaterial>(M material, MaterialContext c) {
    return material.evalSurface(c);
}

/// A surface from a material's four channel functions.
SurfaceSample evaluateChannels<M : IMaterial>(M material, MaterialContext c) {
    SurfaceSample s;
    const float4 base = material.evalBaseColor(c);
    s.base_color = base.rgb;
    s.alpha = base.a;
    s.normal = material.evalNormal(c);
    const float2 mr = saturate(material.evalMetallicRoughness(c));
    s.metallic = mr.x;
    s.roughness = mr.y;
    s.emission = material.evalEmission(c);
    s.transmission = material.evalTransmission(c);
    return s;
}
