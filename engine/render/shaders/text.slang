// The screen-space text overlay (docs/specs/text-overlay/spec.md, render/text.hpp, src/text.cpp): one instanced quad
// per panel, shadow and glyph, over the finished display-referred frame, straight alpha blended. A glyph's quad is
// 8 x scale pixels on whole pixels; each pixel looks up its font pixel's bit in the font buffer (8 bytes per glyph,
// top row first, bit ix LSB first = column ix, packed four bytes to a uint, little end first).
// Parameter layout must match TextParams in text.cpp (ADR 0027).

import veach.bindless;

static const uint kind_panel = 0u;
static const uint kind_glyph = 1u;
/// Two triangles per quad, as corners (bit 0: right, bit 1: bottom).
static const uint quad_corners[6] = { 0u, 1u, 2u, 2u, 1u, 3u };

struct TextQuad {
    float4 rect;   ///< pixels: min x, min y, max x, max y (origin top-left, y down)
    float4 color;  ///< display-referred rgb, straight alpha
    uint glyph;
    uint scale;  ///< target pixels per font pixel
    uint kind;
    uint pad;
};

struct Params {
    DescriptorHandle<StructuredBuffer<TextQuad>> quads;
    DescriptorHandle<StructuredBuffer<uint>> font;
    float width;   ///< the target's, pixels
    float height;
};
[[vk::push_constant]] ConstantBuffer<Params> params;

struct TextVertex {
    float4 position : SV_Position;
    nointerpolation uint quad : TEXCOORD0;
};

[shader("vertex")]
TextVertex text_vs(uint vertex: SV_VertexID, uint instance: SV_InstanceID) {
    const uint corner = quad_corners[vertex];
    const TextQuad q = params.quads[instance];
    const float2 pixel = float2((corner & 1u) != 0u ? q.rect.z : q.rect.x, (corner & 2u) != 0u ? q.rect.w : q.rect.y);
    TextVertex o;
    o.position = float4(pixel.x / params.width * 2.0 - 1.0, 1.0 - pixel.y / params.height * 2.0, 0.0, 1.0);
    o.quad = instance;
    return o;
}

[shader("fragment")]
float4 text_fs(TextVertex input) : SV_Target {
    const TextQuad q = params.quads[input.quad];
    if (q.kind == kind_glyph) {
        // SV_Position is the pixel's center: whole pixels from the quad's corner, then font pixels.
        const int2 local = int2(floor(input.position.xy - q.rect.xy)) / int(max(q.scale, 1u));
        const uint x = uint(clamp(local.x, 0, 7));
        const uint y = uint(clamp(local.y, 0, 7));
        const uint word = params.font[q.glyph * 2u + y / 4u];
        const uint row = (word >> ((y % 4u) * 8u)) & 0xffu;
        if (((row >> x) & 1u) == 0u) {
            discard;
        }
    }
    return q.color;
}
