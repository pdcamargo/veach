// The transparent stage's copy of the opaque image and its depth (ADR 0060, ADR 0110; realtime_renderer.cpp): what
// refraction and depth fades read while forward surfaces draw into the originals. Layout matches
// render::TransparentCopyParams.

import veach.bindless;

struct TransparentCopyParams {
    DescriptorHandle<Texture2D<float4>> radiance;
    DescriptorHandle<Texture2D<float>> depth;
    DescriptorHandle<RWTexture2D<float4>> radiance_out;
    DescriptorHandle<RWTexture2D<float>> depth_out;
    uint2 size;
    uint2 pad;
};
[[vk::push_constant]] ConstantBuffer<TransparentCopyParams> params;

[shader("compute")]
[numthreads(8, 8, 1)]
void transparent_copy(uint3 id: SV_DispatchThreadID) {
    if (any(id.xy >= params.size)) {
        return;
    }
    params.radiance_out[id.xy] = params.radiance.Load(int3(id.xy, 0));
    params.depth_out[id.xy] = params.depth.Load(int3(id.xy, 0));
}
