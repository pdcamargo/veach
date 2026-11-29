// Screen-space contact shadows (VCH-178, ContactShadows on the camera): for every pixel, a short march toward the main
// sun through the depth buffer, finding what the cascades are too coarse to show: grass blades on the ground, a
// pebble's foot, a boot, crevices, and far terrain whose cascade texels are meters wide. The march grows with the
// distance (a constant share of the screen), its start is jittered per frame (temporal AA averages it), and an occluder
// counts only within `thickness` behind it, so a thin blade does not cast an endless shadow. The result multiplies the
// sun's shadow in shading (realtime_shade.slang). Layout matches render::ContactParams (realtime_renderer.cpp).

import veach.bindless;

struct ContactParams {
    float4x4 view_projection;  ///< jittered, as the depth was drawn
    float4x4 inverse_view_projection;
    float4 light;     ///< xyz: toward the sun (render space); w: the march's length at 1 m from the camera (m)
    float4 settings;  ///< thickness (m), intensity, the near plane, how much the length grows per meter of distance
    float4 camera;    ///< xyz
    DescriptorHandle<Texture2D<float>> depth;
    DescriptorHandle<RWTexture2D<float>> target;
    uint2 size;
    uint frame;
    uint pad0;
};
[[vk::push_constant]] ConstantBuffer<ContactParams> params;

static const uint contact_steps = 14;

float noise_at(float2 pixel, uint frame) {
    const float2 p = pixel + float(frame % 64u) * float2(5.588238, 5.588238);
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void contact_trace(uint3 id: SV_DispatchThreadID) {
    if (any(id.xy >= params.size)) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float d = params.depth.Load(int3(pixel, 0));
    if (d <= 0.0) {
        params.target[pixel] = 1.0;  // the sky
        return;
    }
    const float2 size = float2(params.size);
    const float2 uv = (float2(pixel) + 0.5) / size;
    const float4 h = mul(params.inverse_view_projection, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0));
    const float3 p = h.xyz / h.w;
    const float distance = length(p - params.camera.xyz);
    const float grow = 1.0 + params.settings.w * distance;
    const float reach = params.light.w * grow;
    const float thickness = params.settings.x * grow;
    const float near_plane = params.settings.z;
    const float jitter = noise_at(float2(pixel), params.frame);
    // Start a little off the surface (its own depth must not shadow it), more at a distance.
    const float3 start = p + params.light.xyz * (0.02 * grow);
    float occluded = 0.0;
    for (uint i = 0; i < contact_steps; ++i) {
        const float t = (float(i) + jitter) / float(contact_steps);
        const float3 q = start + params.light.xyz * (reach * t * t);  // denser near the surface
        const float4 clip = mul(params.view_projection, float4(q, 1.0));
        if (clip.w <= near_plane) {
            break;
        }
        const float3 ndc = clip.xyz / clip.w;
        const float2 quv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (any(quv <= float2(0.0, 0.0)) || any(quv >= float2(1.0, 1.0))) {
            break;
        }
        const float scene = params.depth.Load(int3(int2(quv * size), 0));
        if (scene <= 0.0) {
            continue;
        }
        // Reverse-Z with an infinite far plane: view distance is near / depth.
        const float behind = near_plane / ndc.z - near_plane / scene;
        if (behind > 0.004 * grow && behind < thickness) {
            occluded = 1.0 - t * 0.5;  // a nearer occluder shadows harder
            break;
        }
    }
    params.target[pixel] = 1.0 - params.settings.y * occluded;
}
