// The trample map (docs/specs/grass/spec.md, ADR 0137): a texture around the camera of how far bodies have pushed the
// grass and which way (a horizontal vector in the map's axes; its length 0 upright to 1 flat). Each frame, one thread
// per texel: last frame's value where this texel's ground was (the grid moves in whole texels with the camera),
// recovered toward upright, then every body near the ground pressed in (the stronger push wins). Blades read it at
// their roots (veach/grass.slang). Visual tier. Layout matches render::TrampleParams (grass.hpp).

import veach.bindless;

struct TrampleParams {
    float4 center;  ///< render space: this frame's map center; w: half its width (m)
    float4 e1;      ///< the map's x axis; w: what last frame's push keeps this frame (recovery)
    float4 e2;      ///< its y axis; w: texels the grid moved along e1 since last frame
    float4 up;      ///< w: ... and along e2
    float4 ground_center;  ///< the ground map (instance_batches.slang's); w: half its width
    float4 ground_up;      ///< w: the height of depth 1
    float4 ground_e1;      ///< w: the depth range
    float4 ground_e2;      ///< w: 1 when the map exists
    /// Two per body: render-space position and radius (m); strength, reach above the ground (m), 1 for a downwash.
    DescriptorHandle<StructuredBuffer<float4>> bodies;
    DescriptorHandle<Texture2D<float2>> previous;
    DescriptorHandle<RWTexture2D<float2>> next;
    DescriptorHandle<Texture2D<float>> ground;
    DescriptorHandle<SamplerState> sampler;
    uint body_count;
    uint valid;  ///< 1: `previous` holds last frame's map
};
[[vk::push_constant]] ConstantBuffer<TrampleParams> params;

static const uint trample_size = 256;

/// The ground's height (along up) under render-space point p from the ground map, or `fallback` off it.
float ground_height(float3 p, float fallback) {
    if (params.ground_e2.w < 0.5) {
        return fallback;
    }
    const float3 d = p - params.ground_center.xyz;
    const float2 xy = float2(dot(d, params.ground_e1.xyz), dot(d, params.ground_e2.xyz)) / params.ground_center.w;
    if (any(abs(xy) >= float2(0.98, 0.98))) {
        return fallback;
    }
    const float2 uv = float2(xy.x * 0.5 + 0.5, 0.5 - xy.y * 0.5);
    const float depth = params.ground.SampleLevel(params.sampler, uv, 0.0);
    return depth > 0.0 ? params.ground_up.w - (1.0 - depth) * params.ground_e1.w : fallback;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void trample(uint3 id: SV_DispatchThreadID) {
    if (id.x >= trample_size || id.y >= trample_size) {
        return;
    }
    // Last frame's push at this texel's ground: the grid moved by whole texels (y of the texture runs against e2).
    float2 push = float2(0.0, 0.0);
    if (params.valid != 0) {
        const int2 from = int2(id.xy) + int2(int(params.e2.w), -int(params.up.w));
        if (all(from >= int2(0, 0)) && all(from < int2(int(trample_size), int(trample_size)))) {
            push = params.previous.Load(int3(from, 0)) * params.e1.w;
        }
    }
    // This texel's point (on the camera's level; heights come from the ground map).
    const float2 xy = (float2(id.xy) + 0.5) / float(trample_size) * 2.0 - 1.0;
    const float3 p = params.center.xyz + params.e1.xyz * (xy.x * params.center.w) -
                     params.e2.xyz * (xy.y * params.center.w);
    const float3 up = params.up.xyz;
    for (uint k = 0; k < params.body_count; ++k) {
        const float4 body = params.bodies[2 * k];
        const float4 shape = params.bodies[2 * k + 1];
        float3 offset = p - body.xyz;
        offset -= up * dot(offset, up);
        const float distance = length(offset);
        const float radius = max(body.w, 0.05);
        if (distance >= radius) {
            continue;
        }
        // How high the body is over the ground under it: it presses while within its reach.
        const float height = dot(body.xyz, up) - ground_height(body.xyz, dot(body.xyz, up));
        const float press = saturate(1.0 - height / max(shape.y, 0.01));
        if (press <= 0.0) {
            continue;
        }
        const float r = distance / radius;
        // A foot or a body: flat at its center, easing out at its edge. A craft's downwash: blown outward over the
        // whole disc, the most a little way out from under it.
        const float profile = shape.z > 0.5 ? smoothstep(0.0, 0.25, r) * (1.0 - smoothstep(0.55, 1.0, r))
                                            : 1.0 - smoothstep(0.45, 1.0, r);
        const float amount = saturate(shape.x * press * profile);
        // Away from the body, in the map's axes (e1, e2).
        const float2 dir = distance > 1e-3 ? float2(dot(offset, params.e1.xyz), dot(offset, params.e2.xyz)) / distance
                                           : float2(1.0, 0.0);
        const float2 stamp = dir * amount;
        if (dot(stamp, stamp) > dot(push, push)) {
            push = stamp;
        }
    }
    params.next[id.xy] = push;
}
