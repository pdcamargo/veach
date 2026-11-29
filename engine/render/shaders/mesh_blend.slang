// Mesh blending (VCH-177, MeshBlend on an entity; the scatter's rocks and trunks): soft seams where two surfaces meet
// at nearly the same depth, an intersection rather than an occlusion edge, as Unreal's MeshBlend plugin does. Per
// pixel of a blending instance (InstanceRecord::blend_m > 0, from the visibility buffer's instance), search a ring a
// blend width wide on screen for a pixel of another blending instance whose depth is within that width of this one;
// at the nearest such seam, mix in the other surface's shading, taken mirrored across the seam, from half at the seam
// to none a width away. The width is the narrower of the two (a pebble keeps a thin seam in the ground), broken by a
// noise in world space, so the band is not a ruled line. Two ground draws (terrain chunks) never blend with each
// other. mesh_blend writes the result to a copy; mesh_blend_apply copies it back where it changed. Layout matches
// render::MeshBlendParams (realtime_renderer.cpp).

import veach.bindless;
import veach.scene;

struct MeshBlendParams {
    float4x4 inverse_view_projection;
    float4 camera;  ///< xyz; w: pixels per radian (the focal length in pixels)
    DescriptorHandle<Texture2D<uint2>> visibility;
    DescriptorHandle<Texture2D<float>> depth;
    DescriptorHandle<Texture2D<float4>> radiance;  ///< shaded (read)
    DescriptorHandle<RWTexture2D<float4>> blended;  ///< mesh_blend writes; mesh_blend_apply reads
    DescriptorHandle<RWTexture2D<float4>> target;   ///< mesh_blend_apply writes the radiance back
    DescriptorHandle<StructuredBuffer<InstanceRecord>> instances;
    uint2 size;
    uint frame;
    uint pad0;
};
[[vk::push_constant]] ConstantBuffer<MeshBlendParams> params;

static const uint no_geometry_bits = 0xFFFFFFFFu;
static const uint forward_bit = 0x80000000u;
static const float max_radius_px = 28.0;

float3 world_at(int2 pixel, float d) {
    const float2 uv = (float2(pixel) + 0.5) / float2(params.size);
    const float4 h = mul(params.inverse_view_projection, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0));
    return h.xyz / h.w;
}

float hash3(float3 p) {
    return frac(sin(dot(floor(p), float3(127.1, 311.7, 74.7))) * 43758.5453);
}

float value3(float3 p) {
    const float3 f = floor(p);
    const float3 t = p - f;
    const float3 w = t * t * (3.0 - 2.0 * t);
    const float a = lerp(lerp(hash3(f), hash3(f + float3(1, 0, 0)), w.x),
                         lerp(hash3(f + float3(0, 1, 0)), hash3(f + float3(1, 1, 0)), w.x), w.y);
    const float b = lerp(lerp(hash3(f + float3(0, 0, 1)), hash3(f + float3(1, 0, 1)), w.x),
                         lerp(hash3(f + float3(0, 1, 1)), hash3(f + float3(1, 1, 1)), w.x), w.y);
    return lerp(a, b, w.z);
}

/// The instance a pixel shows, or no_geometry_bits for the sky and forward surfaces (water).
uint instance_at(int2 pixel) {
    const uint id = params.visibility.Load(int3(pixel, 0)).x;
    return (id == no_geometry_bits || (id & forward_bit) != 0) ? no_geometry_bits : id;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void mesh_blend(uint3 tid: SV_DispatchThreadID) {
    if (any(tid.xy >= params.size)) {
        return;
    }
    const int2 pixel = int2(tid.xy);
    const float4 own = params.radiance.Load(int3(pixel, 0));
    params.blended[pixel] = own;
    const uint id = instance_at(pixel);
    if (id == no_geometry_bits) {
        return;
    }
    const InstanceRecord inst = params.instances[id];
    if (inst.blend_m <= 0.0) {
        return;
    }
    const float d = params.depth.Load(int3(pixel, 0));
    if (d <= 0.0) {
        return;
    }
    const float3 p = world_at(pixel, d);
    const float distance = max(length(p - params.camera.xyz), 1e-3);
    const bool ground = (inst.flags & instance_ground) != 0;
    // A first look at the widest band this pixel could be in; the pair's narrower width decides below.
    const float radius_px = min(inst.blend_m * params.camera.w / distance, max_radius_px);
    if (radius_px < 1.0) {
        return;
    }
    float best = 1e30;
    float best_width = 0.0;
    int2 seam = pixel;
    uint other_id = id;
    [loop]
    for (uint ring = 1; ring <= 4; ++ring) {
        const float r = radius_px * float(ring) / 4.0;
        [loop]
        for (uint k = 0; k < 8; ++k) {
            const float a = (float(k) + 0.5 * float(ring & 1u)) * (6.2831853 / 8.0);
            const int2 q = pixel + int2(round(float2(cos(a), sin(a)) * r));
            if (any(q < int2(0, 0)) || any(q >= int2(params.size))) {
                continue;
            }
            const uint qid = instance_at(q);
            if (qid == no_geometry_bits || qid == id) {
                continue;
            }
            const InstanceRecord other = params.instances[qid];
            if (other.blend_m <= 0.0 || (ground && (other.flags & instance_ground) != 0)) {
                continue;
            }
            const float width = min(inst.blend_m, other.blend_m);
            const float qd = params.depth.Load(int3(q, 0));
            if (qd <= 0.0 || length(world_at(q, qd) - p) > 1.5 * width) {
                continue;  // an occlusion edge, not a seam
            }
            if (r < best) {
                best = r;
                best_width = width;
                seam = q;
                other_id = qid;
            }
        }
        if (best < 1e29) {
            break;
        }
    }
    if (best >= 1e29) {
        return;
    }
    // The band: the narrower width, broken by a world-space noise so the seam wanders.
    const float noise = value3(p / max(best_width * 1.5, 0.05)) * 0.6 + value3(p / max(best_width * 0.5, 0.02)) * 0.4;
    const float band_px = best_width * params.camera.w / distance * (0.45 + 0.75 * noise);
    if (best >= band_px) {
        return;
    }
    // The other surface's shading just past the seam (a few pixels into it, never a mirror of this whole band: a wide
    // mirror reads as a reflection), averaged over three taps across the seam's direction.
    const float2 toward = normalize(float2(seam - pixel));
    const float2 across = float2(-toward.y, toward.x);
    const float reach = min(best, 3.0);
    float3 theirs = float3(0.0, 0.0, 0.0);
    float taps = 0.0;
    for (int k = -1; k <= 1; ++k) {
        const int2 q = clamp(int2(round(float2(seam) + toward * reach + across * (2.0 * float(k)))), int2(0, 0),
                             int2(params.size) - 1);
        if (instance_at(q) == other_id) {
            theirs += params.radiance.Load(int3(q, 0)).rgb;
            taps += 1.0;
        }
    }
    theirs = taps > 0.0 ? theirs / taps : params.radiance.Load(int3(seam, 0)).rgb;
    // Half and half at the seam, fading out with the square of the distance; the ground takes less of an object than
    // the object takes of the ground (it is the object that should look set in).
    const float fade = saturate(1.0 - best / band_px);
    const float weight = (ground ? 0.3 : 0.5) * fade * fade;
    params.blended[pixel] = float4(lerp(own.rgb, theirs, weight), own.a);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void mesh_blend_apply(uint3 tid: SV_DispatchThreadID) {
    if (any(tid.xy >= params.size)) {
        return;
    }
    params.target[int2(tid.xy)] = params.blended[int2(tid.xy)];
}
