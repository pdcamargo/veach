// The display transform (docs/adr/0037-exposure-and-agx.md): linear radiance in nits, times the camera's
// exposure, through AgX (base look), sRGB-encoded into scene_color. Both renderers go through it.

import veach.bindless;

struct Params {
    DescriptorHandle<Texture2D<float4>> radiance;  ///< rgba16f, nits
    DescriptorHandle<RWTexture2D<float4>> output;  ///< scene_color, rgba8 (sRGB-encoded values)
    uint2 size;
    float exposure;  ///< 1 / (1.2 * 2^ev100)
    uint tonemap;    ///< bit 0: AgX, else clamp (debug views that are already display values); bit 1: auto-exposure;
                     ///< bit 2: bloom
    uint2 input_size;  ///< radiance's size; a smaller one (a debug view at render resolution) is scaled, nearest
    /// Spike SP-14 (VCH-090): with tonemap bit 1, the exposure is state[0].y / state[0].z (exposure.slang): the
    /// adapted exposure over the pre-exposure the radiance was written with.
    DescriptorHandle<StructuredBuffer<float4>> exposure_state;
    /// With tonemap bit 2: bloom (bloom.slang, docs/specs/bloom/spec.md), the chain's result at half resolution, read
    /// through a tent (bloom_tent) and blended in as lerp(radiance, bloom, bloom_intensity). The real-time
    /// renderer only; both are pre-exposed alike.
    DescriptorHandle<Texture2D<float4>> bloom;
    DescriptorHandle<SamplerState> linear_clamp;
    float2 bloom_texel;
    float bloom_intensity;
    /// With tonemap bit 1 (DarkAdaptation::mesopic, docs/specs/dark-adaptation/spec.md): how far a dim pixel takes
    /// what rods see. 0: none.
    float mesopic;
};
[[vk::push_constant]] ConstantBuffer<Params> params;

static const uint tonemap_bloom = 4u;

float3 bloom_at(float2 uv) {
    return params.bloom.SampleLevel(params.linear_clamp, uv, 0.0).rgb;
}

/// The bloom chain's result under a tent: four bilinear taps half a texel of it apart, a box one texel wide over the
/// bilinear filter (a quadratic B-spline), smooth enough to hide the half-resolution texels at a third of the cost of
/// nine taps over every displayed pixel.
float3 bloom_tent(float2 uv) {
    const float2 t = 0.5 * params.bloom_texel;
    return 0.25 * (bloom_at(uv - t) + bloom_at(uv + t) + bloom_at(uv + float2(-t.x, t.y)) + bloom_at(uv + float2(t.x, -t.y)));
}

// Mesopic vision (docs/specs/dark-adaptation/spec.md): below about 5 nits rods take over from cones, fully under
// 0.005 nits (CIE 191's mesopic range); the rod share is log-linear in between, from the pixel's own luminance.
// What rods see is the scotopic luminance (Krawczyk, Myszkowski and Seidel 2005: V = Y (1.33 (1 + (Y + Z) / X) - 1.68)
// from CIE XYZ), scaled so a white keeps its luminance, shown in their blue tint: reds go dark, blues pale (Purkinje),
// colors grey. Only the metered share of a pixel (its alpha) takes it: the space backdrop keeps its own look (ADR 0091).
static const float3x3 rec709_to_xyz = float3x3(
    0.4124, 0.3576, 0.1805,
    0.2126, 0.7152, 0.0722,
    0.0193, 0.1192, 0.9505);
static const float scotopic_white = 2.5734;  ///< V of linear Rec.709 white (D65)
static const float3 rod_tint = float3(1.05, 0.97, 1.27) / 1.00857;  ///< Krawczyk's blue shift, luminance 1

float3 mesopic(float3 c, float metered, float pre_exposure) {
    const float3 xyz = mul(rec709_to_xyz, c);
    const float nits = xyz.y / pre_exposure;
    // log10(5 / nits) / log10(5 / 0.005): 0 at 5 nits and above, 1 at 0.005 and below.
    const float rods = params.mesopic * saturate(metered) * saturate(log2(5.0 / max(nits, 1e-12)) / 9.965784);
    if (rods <= 0.0) {
        return c;
    }
    const float v = xyz.y * max(1.33 * (1.0 + (xyz.y + xyz.z) / max(xyz.x, 1e-12)) - 1.68, 0.0) / scotopic_white;
    return lerp(c, v * rod_tint, rods);
}

// AgX, after Troy Sobotka's reference and Benjamin Wrensch's fit (as in Blender 4 and Godot): linear Rec.709 in,
// display-encoded Rec.709 out.
static const float3x3 agx_inset = float3x3(
    0.842479062253094, 0.0423282422610123, 0.0423756549057051,
    0.0784335999999992, 0.878468636469772, 0.0784336,
    0.0792237451477643, 0.0791661274605434, 0.879142973793104);
static const float3x3 agx_outset = float3x3(
    1.19687900512017, -0.0528968517574562, -0.0529716355144438,
    -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
    -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
static const float agx_min_ev = -12.47393;
static const float agx_max_ev = 4.026069;

// The sigmoid, a 6th-order polynomial fit of the AgX base contrast curve, on the [0, 1] log-encoded value.
float3 agx_curve(float3 x) {
    const float3 x2 = x * x;
    const float3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

float3 agx(float3 linear) {
    // Row-vector convention of the reference matrices: color * M.
    float3 c = mul(linear, agx_inset);
    c = clamp(log2(max(c, 1e-10)), agx_min_ev, agx_max_ev);
    c = (c - agx_min_ev) / (agx_max_ev - agx_min_ev);
    c = agx_curve(c);
    c = mul(c, agx_outset);
    // The curve's output is display-encoded with a 2.2 power; decode to linear for the sRGB encoder below.
    return pow(max(c, 0.0), 2.2);
}

float linear_to_srgb(float c) {
    c = saturate(c);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void display(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= params.size)) {
        return;
    }
    const uint2 source = min(id.xy * params.input_size / params.size, params.input_size - 1);
    const float4 pixel = params.radiance.Load(int3(source, 0));
    float3 radiance = pixel.rgb;
    if ((params.tonemap & tonemap_bloom) != 0) {
        radiance = lerp(radiance, bloom_tent((float2(id.xy) + 0.5) / float2(params.size)), params.bloom_intensity);
    }
    float exposure = params.exposure;
    if ((params.tonemap & 2u) != 0) {
        const float4 state = params.exposure_state[0];
        exposure = state.y / state.z;
        if (params.mesopic > 0.0) {
            radiance = mesopic(radiance, pixel.a, state.z);
        }
    }
    float3 c = radiance * exposure;
    if ((params.tonemap & 1u) != 0) {
        c = agx(c);
    }
    params.output[id.xy] = float4(linear_to_srgb(c.r), linear_to_srgb(c.g), linear_to_srgb(c.b), 1.0);
}
