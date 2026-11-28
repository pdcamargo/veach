// The ocean's GPU side, first version (docs/specs/water/spec.md, ADR 0110; render/ocean.hpp, src/ocean.cpp): the
// canonical band of veach::water's waves from the same coefficients, chart and integer phases, then a plain shaded
// sea-level surface displaced by it, drawn in the transparent stage.
//
//   ocean_rows, ocean_columns  each slot's band evolved to the frame's time, inverse-transformed row by row then
//                              column by column (a fixed-order sum over the band's wave indices; the CPU's FFT
//                              computes the same sums), into grids of displacement and slope, velocity and slope
//   ocean_probe                the displacement at given directions, read back by tests (water.AC10)
//   ocean_vs, ocean_fs         rings around the camera's footpoint on the sea-level sphere, displaced by the grids
//                              (Catmull-Rom, as the CPU samples them), lit like the shade pass
//
// Layouts match render::OceanParams, OceanConstants, OceanWave and OceanFace (src/ocean.cpp).

import veach.ambient;
import veach.atmosphere;
import veach.bindless;
import veach.brdf;
import veach.lights;
import veach.material;
import veach.scene;
import veach.shadows;
import veach.sky_lights;
import veach.sky_occlusion;

static const uint max_slots = 8;
static const uint max_raisers = 4;
static const uint phase_steps = 60000;  ///< water::phase_steps: 1000 s of 60 Hz ticks
static const float two_pi = 6.28318530717958647692;
static const float quarter_pi = 0.78539816339744830962;
static const float half_pi = 1.57079632679489661923;
static const float omega_quantum = 6.28318530717958647692 / 1000.0;
static const int band_radius[2] = { 36, 16 };
static const uint band_grid[2] = { 128, 64 };
static const uint ocean_auto_exposure = 1u;  ///< params.flags: the pre-exposure is exposure_state[0].y
static const uint forward_surface = 0x80000000u;
static const float fp16_max = 65504.0;

struct OceanWave {
    float4 h0;  ///< h0 (xy) and conj(h0(-k)) (zw)
    int m;      ///< ω = m × omega_quantum
    uint pad0;
    uint pad1;
    uint pad2;
};

struct OceanFace {
    float4 normal;  ///< body-fixed axes of the chart face
    float4 s;
    float4 t;
    float4 camera;  ///< the camera direction's (d·s, d·t, d·n); w: 1 when d·n is large enough for the relative form
    float4 chart;   ///< the camera's chart (x, y) modulo band 0's patch (xy) and band 1's (zw), meters
};

struct OceanConstants {
    float4x4 view_projection;           ///< jittered
    float4x4 previous_view_projection;  ///< last frame's, without jitter
    float4 render_from_body[3];         ///< columns: body-fixed axes in render space
    float4 footpoint;                   ///< render space; w: the sea's radius (m)
    float4 camera_direction;            ///< body-fixed unit footpoint direction; w: the last ring's radius (m)
    float4 ring_e1;                     ///< body-fixed tangent at the footpoint; w: the rings' scale r0 (m)
    float4 ring_e2;                     ///< w: the rings' growth g (ring i at r0 (g^i - 1))
    float4 camera_position;             ///< render space; w: the camera's exposure
    float4 time;                        ///< x: tick mod phase_steps, y: fraction of a tick, z: choppiness, w: motion dt (s)
    float4 bands;                       ///< x, y: the bands' patches (m); z: the blend band (radians); w: sea cells
    uint4 counts;                       ///< slots, raisers, mask cells, probes
    uint4 grid;                         ///< rings, segments, the bands' grids
    uint4 slot_face[2];                 ///< each slot's chart face
    float4 raisers[4];                  ///< body-fixed direction, amplitude (m)
    OceanFace faces[6];
    float4 color;      ///< the surface's diffuse color; w: roughness
    float4 viewport;   ///< xy: this frame's jitter in UV; zw: 1 / the target's size
};

struct OceanParams {
    DescriptorHandle<StructuredBuffer<OceanConstants>> constants;
    DescriptorHandle<StructuredBuffer<OceanWave>> waves;  ///< band 0 of every slot, then band 1
    DescriptorHandle<StructuredBuffer<float>> weights;    ///< per slot, its weight at each sea-state cell
    DescriptorHandle<StructuredBuffer<uint>> mask;        ///< 1 where water reaches, per mask cell
    DescriptorHandle<RWStructuredBuffer<float4>> rows;    ///< ocean_rows' output: two float4 per (slot, row, column)
    DescriptorHandle<RWStructuredBuffer<float4>> grids_out;
    DescriptorHandle<StructuredBuffer<float4>> grids;  ///< per band, slot, kind (0: dx dy h sx, 1: vx vy vh sy), row
    DescriptorHandle<StructuredBuffer<float4>> probes;  ///< body-fixed offsets from the camera's direction
    DescriptorHandle<RWStructuredBuffer<float4>> probe_out;  ///< two float4 per probe
    DescriptorHandle<StructuredBuffer<SkyFrame>> sky;
    DescriptorHandle<StructuredBuffer<LightRecord>> lights;
    DescriptorHandle<StructuredBuffer<ShadowFrame>> shadows;
    DescriptorHandle<StructuredBuffer<float4>> exposure_state;
    uint band;
    uint flags;
    uint light_count;
    uint surface_id;
};
[[vk::push_constant]] ConstantBuffer<OceanParams> params;

// ---- indexing -------------------------------------------------------------------------------------------------------

uint band_side(uint b) {
    return uint(2 * band_radius[b] + 1);
}

uint wave_index(uint b, uint slot, int ix, int iy) {
    const uint w = band_side(b);
    const uint base = b == 0 ? 0u : max_slots * band_side(0) * band_side(0);
    return base + slot * w * w + uint(iy + band_radius[b]) * w + uint(ix + band_radius[b]);
}

uint row_index(uint b, uint slot, uint k, uint column) {
    const uint base = b == 0 ? 0u : max_slots * band_side(0) * band_grid[0] * 2u;
    return base + ((slot * band_side(b) + k) * band_grid[b] + column) * 2u;
}

uint grid_index(uint b, uint slot, uint kind, uint x, uint y) {
    const uint n = band_grid[b];
    const uint base = b == 0 ? 0u : max_slots * 2u * band_grid[0] * band_grid[0];
    return base + ((slot * 2u + kind) * n + y) * n + x;
}

float2 cmul(float2 a, float2 b) {
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}
float2 times_i(float2 a) {
    return float2(-a.y, a.x);
}
float2 cis(float angle) {
    return float2(cos(angle), sin(angle));
}
/// cis(2π a / n) for an integer a, reduced exactly first.
float2 cis_index(int a, uint n) {
    const int r = ((a % int(n)) + int(n)) % int(n);
    return cis(two_pi * float(r) / float(n));
}

// ---- the waves: rows then columns (water::evolve's sums) -------------------------------------------------------------

[shader("compute")]
[numthreads(64, 1, 1)]
void ocean_rows(uint3 id: SV_DispatchThreadID) {
    const OceanConstants c = params.constants[0];
    const uint b = params.band;
    const uint n = band_grid[b];
    const int r = band_radius[b];
    if (id.x >= n || id.y >= band_side(b) || id.z >= c.counts.x) {
        return;
    }
    const int iy = int(id.y) - r;
    const float dk = two_pi / (b == 0 ? c.bands.x : c.bands.y);
    const uint tick = uint(c.time.x);
    const float choppiness = c.time.z;
    float2 a = float2(0.0, 0.0), h_sum = float2(0.0, 0.0), v_sum = float2(0.0, 0.0), s_sum = float2(0.0, 0.0);
    for (int ix = -r; ix <= r; ++ix) {
        const OceanWave w = params.waves[wave_index(b, id.z, ix, iy)];
        if (all(w.h0 == float4(0.0, 0.0, 0.0, 0.0))) {
            continue;
        }
        // The phase: (m tick) mod phase_steps exactly, then the fraction of a tick.
        const uint j = (uint(w.m) * tick) % phase_steps;
        const float2 e = cis(two_pi * ((float(j) + float(w.m) * c.time.y) / float(phase_steps)));
        const float2 forward = cmul(w.h0.xy, float2(e.x, -e.y));
        const float2 backward = cmul(w.h0.zw, e);
        const float2 h = forward + backward;
        const float2 ht = times_i(backward - forward) * (float(w.m) * omega_quantum);
        const float kx = float(ix) * dk;
        const float ky = float(iy) * dk;
        const float k = sqrt(kx * kx + ky * ky);
        const float cx = kx / k * choppiness;
        const float cy = ky / k * choppiness;
        const float2 dx = times_i(h) * cx;
        const float2 dy = times_i(h) * cy;
        const float2 vx = times_i(ht) * cx;
        const float2 vy = times_i(ht) * cy;
        const float2 sx = times_i(h) * kx;
        const float2 sy = times_i(h) * ky;
        const float2 spatial = cis_index(ix * int(id.x), n);
        a += cmul(dx + times_i(dy), spatial);
        h_sum += cmul(h + times_i(ht), spatial);
        v_sum += cmul(vx + times_i(vy), spatial);
        s_sum += cmul(sx + times_i(sy), spatial);
    }
    const uint at = row_index(b, id.z, id.y, id.x);
    params.rows[at] = float4(a, h_sum);
    params.rows[at + 1] = float4(v_sum, s_sum);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ocean_columns(uint3 id: SV_DispatchThreadID) {
    const OceanConstants c = params.constants[0];
    const uint b = params.band;
    const uint n = band_grid[b];
    const int r = band_radius[b];
    if (id.x >= n || id.y >= n || id.z >= c.counts.x) {
        return;
    }
    float2 a = float2(0.0, 0.0), h = float2(0.0, 0.0), v = float2(0.0, 0.0), s = float2(0.0, 0.0);
    for (int k = 0; k <= 2 * r; ++k) {
        const uint at = row_index(b, id.z, uint(k), id.x);
        const float4 r0 = params.rows[at];
        const float4 r1 = params.rows[at + 1];
        const float2 spatial = cis_index((k - r) * int(id.y), n);
        a += cmul(r0.xy, spatial);
        h += cmul(r0.zw, spatial);
        v += cmul(r1.xy, spatial);
        s += cmul(r1.zw, spatial);
    }
    // Each packed transform is real per field: A = Dx + i Dy, B = h + i vh, C = vx + i vy, D = sx + i sy.
    params.grids_out[grid_index(b, id.z, 0, id.x, id.y)] = float4(a.x, a.y, h.x, s.x);
    params.grids_out[grid_index(b, id.z, 1, id.x, id.y)] = float4(v.x, v.y, h.y, s.y);
}

// ---- a point of the surface (water::Ocean::displacement) -----------------------------------------------------------

float4 catmull_rom(float t) {
    const float t2 = t * t;
    const float t3 = t2 * t;
    return float4(0.5 * (-t3 + 2.0 * t2 - t), 0.5 * (3.0 * t3 - 5.0 * t2 + 2.0), 0.5 * (-3.0 * t3 + 4.0 * t2 + t),
                  0.5 * (t3 - t2));
}

/// Both kinds of band b's grid of `slot` at chart meters (x, y) (already within a few patches of 0).
void sample_band(uint b, uint slot, float size, float x, float y, inout float4 disp, inout float4 vel, float weight) {
    const uint n = band_grid[b];
    const float u = (x - size * floor(x / size)) / size * float(n);
    const float v = (y - size * floor(y / size)) / size * float(n);
    const float u0 = floor(u);
    const float v0 = floor(v);
    const float4 wu = catmull_rom(u - u0);
    const float4 wv = catmull_rom(v - v0);
    const int iu = int(u0);
    const int iv = int(v0);
    for (int j = 0; j < 4; ++j) {
        const uint row = uint(((iv + j - 1) % int(n) + int(n)) % int(n));
        float4 dline = float4(0.0, 0.0, 0.0, 0.0);
        float4 vline = float4(0.0, 0.0, 0.0, 0.0);
        for (int i = 0; i < 4; ++i) {
            const uint col = uint(((iu + i - 1) % int(n) + int(n)) % int(n));
            dline += params.grids[grid_index(b, slot, 0, col, row)] * wu[i];
            vline += params.grids[grid_index(b, slot, 1, col, row)] * wu[i];
        }
        disp += dline * (wv[j] * weight);
        vel += vline * (wv[j] * weight);
    }
}

float smoothstep01(float x) {
    x = saturate(x);
    return x * x * (3.0 - 2.0 * x);
}

/// A slot's weight at face angles: bilinear over its face's cell centers, clamped (water::Ocean::sea_state).
float slot_weight(OceanConstants c, uint slot, float2 angles) {
    const uint cells = uint(c.bands.w);
    float2 u = clamp((angles + quarter_pi) / half_pi * float(cells) - 0.5, 0.0, float(cells - 1));
    uint2 i0 = uint2(floor(u));
    float2 f = u - floor(u);
    if (cells > 1) {
        if (i0.x + 1 >= cells) {
            i0.x = cells - 2;
            f.x = 1.0;
        }
        if (i0.y + 1 >= cells) {
            i0.y = cells - 2;
            f.y = 1.0;
        }
    }
    const uint2 i1 = min(i0 + 1, uint2(cells - 1, cells - 1));
    const uint base = slot * cells * cells;
    const float w00 = params.weights[base + i0.y * cells + i0.x];
    const float w10 = params.weights[base + i0.y * cells + i1.x];
    const float w01 = params.weights[base + i1.y * cells + i0.x];
    const float w11 = params.weights[base + i1.y * cells + i1.x];
    return lerp(lerp(w00, w10, f.x), lerp(w01, w11, f.x), f.y);
}

struct OceanPoint {
    float3 direction;   ///< body-fixed unit direction of the chart point
    float3 horizontal;  ///< body-fixed tangent displacement, m
    float height;       ///< the waves above the still level
    float tide;
    float3 velocity;
    float3 slope;  ///< the height's gradient along the surface (body-fixed)
};

/// The surface at the chart point `delta` (body-fixed) away from the camera's direction.
OceanPoint ocean_point(OceanConstants c, float3 delta) {
    OceanPoint o;
    const float3 d = c.camera_direction.xyz + delta;
    const float radius = c.footpoint.w;
    o.direction = d;
    o.horizontal = float3(0.0, 0.0, 0.0);
    o.height = 0.0;
    o.velocity = float3(0.0, 0.0, 0.0);
    o.slope = float3(0.0, 0.0, 0.0);
    // The faces and their weights (water::chart_blend), the variance-keeping normalization.
    float weights[6];
    float sum2 = 0.0;
    for (uint f = 0; f < 6; ++f) {
        const OceanFace face = c.faces[f];
        const float m = dot(d, face.normal.xyz);
        weights[f] = 0.0;
        if (m > 0.05) {
            const float2 angles = float2(atan(dot(d, face.s.xyz) / m), atan(dot(d, face.t.xyz) / m));
            const float inside = quarter_pi - max(abs(angles.x), abs(angles.y));
            weights[f] = smoothstep01(0.5 + inside / c.bands.z);
            sum2 += weights[f] * weights[f];
        }
    }
    const float norm = sum2 > 0.0 ? rsqrt(sum2) : 0.0;
    for (uint f = 0; f < 6; ++f) {
        if (weights[f] <= 0.0) {
            continue;
        }
        const OceanFace face = c.faces[f];
        const float m = dot(d, face.normal.xyz);
        const float uv_u = dot(d, face.s.xyz) / m;
        const float uv_v = dot(d, face.t.xyz) / m;
        const float2 angles = float2(atan(uv_u), atan(uv_v));
        // Chart meters: the camera's (modulo each patch, from double) plus this point's offset from it, in a form
        // without cancellation (atan u - atan u_c = atan((u - u_c) / (1 + u u_c))).
        float2 x0, x1;
        if (face.camera.w > 0.5) {
            const float3 cam = face.camera.xyz;  // (a, b, m) of the camera direction
            const float da = dot(delta, face.s.xyz);
            const float db = dot(delta, face.t.xyz);
            const float dm = dot(delta, face.normal.xyz);
            const float uc = cam.x / cam.z;
            const float vc = cam.y / cam.z;
            const float du = (da * cam.z - cam.x * dm) / (m * cam.z);
            const float dv = (db * cam.z - cam.y * dm) / (m * cam.z);
            const float2 offset = radius * float2(atan(du / (1.0 + uv_u * uc)), atan(dv / (1.0 + uv_v * vc)));
            x0 = face.chart.xy + offset;
            x1 = face.chart.zw + offset;
        } else {
            x0 = radius * angles;
            x1 = x0;
        }
        float4 disp = float4(0.0, 0.0, 0.0, 0.0);
        float4 vel = float4(0.0, 0.0, 0.0, 0.0);
        for (uint s = 0; s < c.counts.x; ++s) {
            if (c.slot_face[s / 4][s % 4] != f) {
                continue;
            }
            const float w = slot_weight(c, s, angles);
            if (w <= 0.0) {
                continue;
            }
            sample_band(0, s, c.bands.x, x0.x, x0.y, disp, vel, w);
            sample_band(1, s, c.bands.y, x1.x, x1.y, disp, vel, w);
        }
        const float wf = weights[f] * norm;
        const float3 ex = normalize(face.s.xyz - d * dot(face.s.xyz, d));
        const float3 ey = normalize(face.t.xyz - d * dot(face.t.xyz, d));
        o.horizontal += (ex * disp.x + ey * disp.y) * wf;
        o.height += disp.z * wf;
        o.velocity += (ex * vel.x + ey * vel.y + d * vel.z) * wf;
        o.slope += (ex * disp.w + ey * vel.w) * wf;
    }
    o.tide = 0.0;
    for (uint i = 0; i < c.counts.y; ++i) {
        const float cos_t = dot(d, c.raisers[i].xyz);
        o.tide += c.raisers[i].w * (1.5 * cos_t * cos_t - 0.5);
    }
    return o;
}

/// Whether the mask has water at a body-fixed direction (water::OceanMask::cell_of, reach).
bool water_at(OceanConstants c, float3 d) {
    const uint cells = c.counts.z;
    if (cells == 0) {
        return true;
    }
    const float3 a = abs(d);
    uint f = a.x >= a.y && a.x >= a.z ? (d.x >= 0.0 ? 0u : 1u) : (a.y >= a.z ? (d.y >= 0.0 ? 2u : 3u) : (d.z >= 0.0 ? 4u : 5u));
    const OceanFace face = c.faces[f];
    const float m = dot(d, face.normal.xyz);
    const float2 angles = float2(atan(dot(d, face.s.xyz) / m), atan(dot(d, face.t.xyz) / m));
    const uint2 cell = uint2(clamp(floor((angles + quarter_pi) / half_pi * float(cells)), 0.0, float(cells - 1)));
    return params.mask[(f * cells + cell.y) * cells + cell.x] != 0u;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void ocean_probe(uint3 id: SV_DispatchThreadID) {
    const OceanConstants c = params.constants[0];
    if (id.x >= c.counts.w) {
        return;
    }
    const OceanPoint o = ocean_point(c, params.probes[id.x].xyz);
    params.probe_out[id.x * 2] = float4(o.horizontal, o.height);
    params.probe_out[id.x * 2 + 1] = float4(o.tide, water_at(c, normalize(o.direction)) ? 1.0 : 0.0, 0.0, 0.0);
}

// ---- the surface ----------------------------------------------------------------------------------------------------

struct OceanVertex {
    float4 position : SV_Position;
    float3 world : TEXCOORD0;     ///< render space
    float3 normal : TEXCOORD1;    ///< render space
    float4 previous : TEXCOORD2;  ///< clip position last frame
    float3 body : TEXCOORD3;      ///< body-fixed direction of the chart point (the mask)
};

/// A ring's radius: r0 (g^i - 1), the first ring at the footpoint.
float ring_radius(OceanConstants c, uint ring) {
    return c.ring_e1.w * (pow(c.ring_e2.w, float(ring)) - 1.0);
}

[shader("vertex")]
OceanVertex ocean_vs(uint vertex: SV_VertexID) {
    const OceanConstants c = params.constants[0];
    const uint segments = c.grid.y;
    const uint quad = vertex / 6u;
    const uint corner = vertex % 6u;
    const uint2 offsets[6] = { uint2(0, 0), uint2(1, 0), uint2(1, 1), uint2(0, 0), uint2(1, 1), uint2(0, 1) };
    const uint ring = quad / segments + offsets[corner].x;
    const uint segment = quad % segments + offsets[corner].y;
    const float radius = c.footpoint.w;
    // A geodesic polar grid on the sea-level sphere: θ = r / R from the footpoint toward φ.
    const float theta = ring_radius(c, ring) / radius;
    const float phi = two_pi * float(segment % segments) / float(segments);
    const float3 toward = c.ring_e1.xyz * cos(phi) + c.ring_e2.xyz * sin(phi);
    const float half_sin = sin(0.5 * theta);
    const float3 delta = c.camera_direction.xyz * (-2.0 * half_sin * half_sin) + toward * sin(theta);
    const OceanPoint o = ocean_point(c, delta);
    // Body-fixed offset from the footpoint, then render space.
    const float3 offset = delta * radius + o.horizontal + o.direction * (o.height + o.tide);
    const float3x3 to_render = float3x3(c.render_from_body[0].xyz, c.render_from_body[1].xyz,
                                        c.render_from_body[2].xyz);
    const float3 world = c.footpoint.xyz + c.render_from_body[0].xyz * offset.x + c.render_from_body[1].xyz * offset.y +
                         c.render_from_body[2].xyz * offset.z;
    const float3 velocity = c.render_from_body[0].xyz * o.velocity.x + c.render_from_body[1].xyz * o.velocity.y +
                            c.render_from_body[2].xyz * o.velocity.z;
    const float3 n = o.direction - o.slope;
    OceanVertex out;
    out.position = mul(c.view_projection, float4(world, 1.0));
    out.world = world;
    out.normal = c.render_from_body[0].xyz * n.x + c.render_from_body[1].xyz * n.y + c.render_from_body[2].xyz * n.z;
    out.previous = mul(c.previous_view_projection, float4(world - velocity * c.time.w, 1.0));
    out.body = o.direction;
    return out;
}

struct OceanOut {
    float4 radiance : SV_Target0;
    float2 motion : SV_Target1;
    uint2 visibility : SV_Target2;
};

[shader("fragment")]
OceanOut ocean_fs(OceanVertex in) {
    const OceanConstants c = params.constants[0];
    if (!water_at(c, normalize(in.body))) {
        discard;
    }
    veach_scene.lights = params.lights;
    veach_scene.light_count = params.light_count;
    veach_scene.emissive_count = 0;
    veach_scene.emissive_total_weight = 0.0;
    veach_scene.flags = 0;
    const SkyFrame sky = params.sky[0];
    const float exposure =
        (params.flags & ocean_auto_exposure) != 0 ? params.exposure_state[0].y : c.camera_position.w;
    const float3 origin = c.camera_position.xyz;
    const float3 p = in.world;
    const float distance = length(p - origin);
    const float3 view = (origin - p) / max(distance, 1e-6);
    float3 normal = normalize(in.normal);
    const float n_dot_v = dot(normal, view);
    if (n_dot_v < 0.01) {
        normal = normalize(normal + view * (0.01 - n_dot_v));
    }
    SurfaceSample s;
    s.base_color = c.color.rgb;
    s.alpha = 1.0;
    s.normal = normal;
    s.metallic = 0.0;
    s.roughness = c.color.w;
    s.emission = float3(0.0, 0.0, 0.0);
    const Frame frame = frame_of(normal);
    const float3 v = frame.to_local(view);
    float3 light = float3(0.0, 0.0, 0.0);
    Brdf b = brdf_of(s, max(v.z, 1e-4));
    b.f0 = float3(0.02, 0.02, 0.02);  // water
    // No sun shadow maps on the water yet: they are fitted to the opaque depth before the transparent stage (their
    // receivers are the sea floor), so they shade the surface above it in cascade-texel stairs.
    // TODO(VCH-155): fit the cascades' receivers to forward surfaces too, then call light_shadow here.
    for (uint i = 0; i < params.light_count; ++i) {
        float3 l;
        float light_distance;
        float3 irradiance = punctual_irradiance(veach_scene.lights[i], p, l, light_distance);
        const bool per_receiver = sky_light_direction(sky, veach_scene.lights[i], p, origin, l);
        const float cos_l = dot(normal, l);
        if (cos_l <= 0.0) {
            continue;
        }
        if (per_receiver) {
            irradiance = sky_light_irradiance(sky, veach_scene.lights[i], p, origin, l);
        }
        float pdf;
        light += irradiance * brdf_eval(b, v, frame.to_local(l), pdf);
    }
    AmbientSurface ambient;
    ambient.position = p;
    ambient.normal = normal;
    ambient.view = view;
    ambient.diffuse = b.diffuse;
    ambient.f0 = b.f0;
    ambient.roughness = s.roughness;
    ambient.occlusion = 1.0;
    ambient.distance = distance;
    ambient.sky = sky_occlusion_open();
    light += ambient_light(sky, origin, ambient);
    const float4 air = aerial_perspective(sky, -view, in.position.xy * c.viewport.zw, distance);
    const float3 shown = (light * air.a + air.rgb) * exposure;

    OceanOut out;
    out.radiance = float4(min(shown, float3(fp16_max, fp16_max, fp16_max)), 1.0);
    const float2 ndc = in.previous.xy / in.previous.w;
    const float2 previous = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    out.motion = previous - (in.position.xy * c.viewport.zw - c.viewport.xy);
    out.visibility = uint2(forward_surface | (params.surface_id & 0x00FFFFFFu), 0u);
    return out;
}
