// The ocean's GPU side (docs/specs/water/spec.md, docs/specs/visual-ocean/spec.md; ADR 0110, ADR 0111;
// render/ocean.hpp, src/ocean.cpp): the canonical band of veach::water's waves from the same coefficients, chart and
// integer phases, the visual band's short waves, foam, and the surface drawn in the transparent stage.
//
//   ocean_rows, ocean_columns  each band evolved to the frame's time, inverse-transformed row by row then column by
//                              column (a fixed-order sum over the band's wave indices; the CPU's FFT computes the same
//                              sums for the canonical bands), into grids of displacement and slope, velocity and
//                              slope, and the displacement's Jacobian. The canonical bands per sea state (slot); the
//                              visual bands once, for the local sea: the slots' spectra weighted as at the camera
//   ocean_foam                 foam in the local sea's band grids: on the most compressed crests (the Jacobian), as
//                              many as break at the wind (Monahan's whitecap coverage), kept and decaying from frame
//                              to frame, drifting a little with the water
//   ocean_probe                the displacement at given directions, read back by tests (water.AC10)
//   ocean_displace             every vertex of the rings: the canonical displacement (Catmull-Rom, as the CPU), the
//                              visual band's long end near the camera, and the shore: shoaling, surf, the swash sheet
//   ocean_vs, ocean_fs         the rings from ocean_displace's vertices; the water's light: Fresnel reflection of the
//                              sky and the sun's glint (Cox and Munk's Gaussian slopes, ripples drawn near the camera),
//                              refraction of the opaque image through water that absorbs and scatters by its depth,
//                              caustics on shallow bottoms, foam (whitecaps aging into streaks), swash and wet sand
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
import veach.surface_weather;  // the rings rain makes (VCH-189)

static const uint max_slots = 8;
static const uint max_raisers = 4;
static const uint phase_steps = 60000;  ///< water::phase_steps: 1000 s of 60 Hz ticks
static const float ocean_pi = 3.14159265358979323846;
static const float two_pi = 6.28318530717958647692;
static const float quarter_pi = 0.78539816339744830962;
static const float half_pi = 1.57079632679489661923;
static const float omega_quantum = 6.28318530717958647692 / 1000.0;
static const uint band_count = 4;  ///< the canonical two, then the visual two (render::ocean_band_*)
static const int band_radius[4] = { 36, 16, 40, 32 };
static const uint band_grid[4] = { 128, 64, 128, 128 };
static const float band_size[4] = { 500.0, 85.0, 85.0, 13.0 };
/// The shortest wavelength each band holds (m): where it stops being drawable.
static const float band_shortest[4] = { 13.9, 5.3, 2.17, 0.41 };
static const uint shore_size = 256;  ///< render::ocean_shore_size
static const uint ocean_auto_exposure = 1u;  ///< params.flags: the pre-exposure is exposure_state[0].y
static const uint ocean_opaque_copy = 2u;    ///< params.flags: opaque_radiance and opaque_depth are bound
static const uint ocean_gate_open = 4u;      ///< params.flags (ocean_gate): run the passes whatever the test found
static const uint forward_surface = 0x80000000u;
static const float fp16_max = 65504.0;
static const uint vertex_float4s = 7;  ///< what ocean_displace writes per vertex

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
    float4 chart2;  ///< xy: modulo band 3's patch (13 m)
};

struct OceanConstants {
    float4x4 view_projection;           ///< jittered
    float4x4 previous_view_projection;  ///< last frame's, without jitter
    float4x4 inverse_view_projection;   ///< of the jittered one: pixels to render space
    float4 render_from_body[3];         ///< columns: body-fixed axes in render space
    float4 footpoint;                   ///< render space; w: the sea's radius (m)
    float4 camera_direction;            ///< body-fixed unit footpoint direction; w: the last ring's radius (m)
    float4 ring_e1;                     ///< body-fixed tangent at the footpoint; w: the rings' scale r0 (m)
    float4 ring_e2;                     ///< w: the rings' growth g (ring i at r0 (g^i - 1))
    float4 camera_position;             ///< render space; w: the camera's exposure
    float4 time;                        ///< x: tick mod phase_steps, y: fraction of a tick, z: choppiness, w: motion dt (s)
    float4 bands;                       ///< x, y: the bands' patches (m); z: the blend band (radians); w: sea cells
    uint4 counts;                       ///< slots, raisers, mask cells, probes
    uint4 grid;                         ///< rings, segments, the local face, shore levels present (bits)
    uint4 slot_face[2];                 ///< each slot's chart face
    float4 raisers[4];                  ///< body-fixed direction, amplitude (m)
    OceanFace faces[6];
    float4 viewport;   ///< xy: this frame's jitter in UV; zw: 1 / the target's size
    float4 visual_weights[2];  ///< per slot: its share of the local sea (the visual bands and the foam)
    float4 local;              ///< the local sea: x wind angle (local face axes), y Hs (m), z surf period (s), w wind (m/s)
    float4 slope_variance;     ///< the local sea's per band
    float4 sea;  ///< x: the slopes no band draws; y: seconds in the 1000 s period; z: gravity; w: swash run-up (m)
    float4 absorption;  ///< w: scatter ratio
    float4 backscatter; ///< w: sediment depth (m)
    float4 sediment;    ///< w: foam's decay time (s)
    float4 shore_center[2];  ///< body-fixed direction less camera_direction (xyz); w: the level's extent (m)
    float4 shore_e1[2];
    float4 shore_e2[2];
    float4 look;  ///< OceanLook: x foam, y surf, z swash (folded into sea.w too), w clarity
    float4 foam;  ///< whitecaps: the compression's standard deviation in bands 0, 1 (xy), where each breaks (zw, in them)
    float4 gate;  ///< x: how far the water may reach above or below the still level (m), ocean_visible's shell
};

struct OceanParams {
    DescriptorHandle<StructuredBuffer<OceanConstants>> constants;
    DescriptorHandle<StructuredBuffer<OceanWave>> waves;  ///< per band, every slot
    DescriptorHandle<StructuredBuffer<float>> weights;    ///< per slot, its weight at each sea-state cell
    DescriptorHandle<StructuredBuffer<uint>> mask;  ///< 1 where water reaches, per mask cell; then each cell's ground
    DescriptorHandle<RWStructuredBuffer<float4>> rows;    ///< ocean_rows' output: three float4 per (slot, row, column)
    DescriptorHandle<RWStructuredBuffer<float4>> grids_out;
    DescriptorHandle<StructuredBuffer<float4>> grids;  ///< per band, slot, kind, row (kinds: dx dy h sx, vx vy vh sy, J)
    DescriptorHandle<StructuredBuffer<float4>> probes;       ///< body-fixed offsets from the camera's direction
    DescriptorHandle<RWStructuredBuffer<float4>> probe_out;  ///< two float4 per probe
    DescriptorHandle<StructuredBuffer<float4>> foam;  ///< the local sea's grids (foam, slopes): last frame's, or this one's
    DescriptorHandle<RWStructuredBuffer<float4>> foam_out;
    DescriptorHandle<StructuredBuffer<float>> shore;         ///< the shore map's levels: ground above mean sea level
    DescriptorHandle<RWStructuredBuffer<float4>> vertices_out;
    DescriptorHandle<StructuredBuffer<float4>> vertices;     ///< vertex_float4s per ring vertex
    DescriptorHandle<Texture2D<float4>> opaque_radiance;
    DescriptorHandle<Texture2D<float>> opaque_depth;
    DescriptorHandle<StructuredBuffer<SkyFrame>> sky;
    DescriptorHandle<StructuredBuffer<LightRecord>> lights;
    DescriptorHandle<StructuredBuffer<ShadowFrame>> shadows;
    DescriptorHandle<StructuredBuffer<float4>> exposure_state;
    /// The gate (ocean_visible, ocean_gate): [0] water seen this frame, then the passes' dispatch arguments and the
    /// surface's draw (gate_dispatches, gate_draw).
    DescriptorHandle<RWStructuredBuffer<uint>> gate;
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
/// Grids per band: one per slot for the canonical bands, one (the local sea) for the visual bands.
uint band_grids(uint b) {
    return b < 2 ? max_slots : 1u;
}

uint wave_index(uint b, uint slot, int ix, int iy) {
    uint base = 0;
    for (uint i = 0; i < b; ++i) {
        base += max_slots * band_side(i) * band_side(i);
    }
    const uint w = band_side(b);
    return base + slot * w * w + uint(iy + band_radius[b]) * w + uint(ix + band_radius[b]);
}

uint row_index(uint b, uint slot, uint k, uint column) {
    uint base = 0;
    for (uint i = 0; i < b; ++i) {
        base += band_grids(i) * band_side(i) * band_grid[i] * 3u;
    }
    return base + ((slot * band_side(b) + k) * band_grid[b] + column) * 3u;
}

uint grid_index(uint b, uint slot, uint kind, uint x, uint y) {
    uint base = 0;
    for (uint i = 0; i < b; ++i) {
        base += band_grids(i) * 3u * band_grid[i] * band_grid[i];
    }
    const uint n = band_grid[b];
    return base + ((slot * 3u + kind) * n + y) * n + x;
}

/// The local sea's grids (ocean_foam): per band, each texel (foam, slope x, slope y, 0); bands in order.
uint foam_index(uint b, uint x, uint y) {
    uint base = 0;
    for (uint i = 0; i < b; ++i) {
        base += band_grid[i] * band_grid[i];
    }
    return base + y * band_grid[b] + x;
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

float visual_weight(OceanConstants c, uint slot) {
    return c.visual_weights[slot / 4][slot % 4];
}

// ---- the waves: rows then columns (water::evolve's sums) -------------------------------------------------------------

[shader("compute")]
[numthreads(64, 1, 1)]
void ocean_rows(uint3 id: SV_DispatchThreadID) {
    const OceanConstants c = params.constants[0];
    const uint b = params.band;
    const uint n = band_grid[b];
    const int r = band_radius[b];
    const bool visual = b >= 2;
    if (id.x >= n || id.y >= band_side(b) || id.z >= (visual ? 1u : c.counts.x)) {
        return;
    }
    const int iy = int(id.y) - r;
    const float dk = two_pi / band_size[b];
    const uint tick = uint(c.time.x);
    const float choppiness = c.time.z;
    float2 a = float2(0.0, 0.0), h_sum = float2(0.0, 0.0), v_sum = float2(0.0, 0.0), s_sum = float2(0.0, 0.0);
    float2 j_sum = float2(0.0, 0.0), jxy_sum = float2(0.0, 0.0);
    for (int ix = -r; ix <= r; ++ix) {
        float4 h0 = float4(0.0, 0.0, 0.0, 0.0);
        int m = 0;
        if (visual) {
            // The local sea: the slots' spectra as weighted at the camera (their draws are shared within a face).
            for (uint s = 0; s < c.counts.x; ++s) {
                const float w = visual_weight(c, s);
                if (w > 0.0) {
                    const OceanWave wave = params.waves[wave_index(b, s, ix, iy)];
                    h0 += wave.h0 * w;
                    m = max(m, wave.m);
                }
            }
        } else {
            const OceanWave wave = params.waves[wave_index(b, id.z, ix, iy)];
            h0 = wave.h0;
            m = wave.m;
        }
        if (all(h0 == float4(0.0, 0.0, 0.0, 0.0))) {
            continue;
        }
        // The phase: (m tick) mod phase_steps exactly, then the fraction of a tick.
        const uint j = (uint(m) * tick) % phase_steps;
        const float2 e = cis(two_pi * ((float(j) + float(m) * c.time.y) / float(phase_steps)));
        const float2 forward = cmul(h0.xy, float2(e.x, -e.y));
        const float2 backward = cmul(h0.zw, e);
        const float2 h = forward + backward;
        const float2 ht = times_i(backward - forward) * (float(m) * omega_quantum);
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
        // The horizontal displacement's derivatives: ∂Dx/∂x = -kx² / k λ h, and so on.
        const float2 jxx = h * (-kx * cx);
        const float2 jyy = h * (-ky * cy);
        const float2 jxy = h * (-kx * cy);
        const float2 spatial = cis_index(ix * int(id.x), n);
        a += cmul(dx + times_i(dy), spatial);
        h_sum += cmul(h + times_i(ht), spatial);
        v_sum += cmul(vx + times_i(vy), spatial);
        s_sum += cmul(sx + times_i(sy), spatial);
        j_sum += cmul(jxx + times_i(jyy), spatial);
        jxy_sum += cmul(jxy, spatial);
    }
    const uint at = row_index(b, id.z, id.y, id.x);
    params.rows[at] = float4(a, h_sum);
    params.rows[at + 1] = float4(v_sum, s_sum);
    params.rows[at + 2] = float4(j_sum, jxy_sum);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ocean_columns(uint3 id: SV_DispatchThreadID) {
    const OceanConstants c = params.constants[0];
    const uint b = params.band;
    const uint n = band_grid[b];
    const int r = band_radius[b];
    if (id.x >= n || id.y >= n || id.z >= (b >= 2 ? 1u : c.counts.x)) {
        return;
    }
    float2 a = float2(0.0, 0.0), h = float2(0.0, 0.0), v = float2(0.0, 0.0), s = float2(0.0, 0.0);
    float2 j = float2(0.0, 0.0), jxy = float2(0.0, 0.0);
    for (int k = 0; k <= 2 * r; ++k) {
        const uint at = row_index(b, id.z, uint(k), id.x);
        const float4 r0 = params.rows[at];
        const float4 r1 = params.rows[at + 1];
        const float4 r2 = params.rows[at + 2];
        const float2 spatial = cis_index((k - r) * int(id.y), n);
        a += cmul(r0.xy, spatial);
        h += cmul(r0.zw, spatial);
        v += cmul(r1.xy, spatial);
        s += cmul(r1.zw, spatial);
        j += cmul(r2.xy, spatial);
        jxy += cmul(r2.zw, spatial);
    }
    // Each packed transform is real per field: A = Dx + i Dy, B = h + i vh, C = vx + i vy, D = sx + i sy,
    // E = Jxx + i Jyy, F = Jxy.
    params.grids_out[grid_index(b, id.z, 0, id.x, id.y)] = float4(a.x, a.y, h.x, s.x);
    params.grids_out[grid_index(b, id.z, 1, id.x, id.y)] = float4(v.x, v.y, h.y, s.y);
    params.grids_out[grid_index(b, id.z, 2, id.x, id.y)] = float4(j.x, j.y, jxy.x, 0.0);
}

// ---- the local sea's grids: its slopes and its foam (the folding, kept from frame to frame) ---------------------------

/// The local sea's grid of band b at texel coordinates (u, v): node i at u = i + 0.5.
float4 foam_bilinear(uint b, float u, float v) {
    const uint n = band_grid[b];
    const float2 p = float2(u, v) - 0.5;
    const float2 f = p - floor(p);
    const int2 i = int2(floor(p));
    float4 s[4];
    for (uint k = 0; k < 4; ++k) {
        const uint x = uint(((i.x + int(k & 1u)) % int(n) + int(n)) % int(n));
        const uint y = uint(((i.y + int(k >> 1)) % int(n) + int(n)) % int(n));
        s[k] = params.foam[foam_index(b, x, y)];
    }
    return lerp(lerp(s[0], s[1], f.x), lerp(s[2], s[3], f.x), f.y);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ocean_foam(uint3 id: SV_DispatchThreadID) {
    const OceanConstants c = params.constants[0];
    const uint b = params.band;
    const uint n = band_grid[b];
    if (id.x >= n || id.y >= n) {
        return;
    }
    if (b >= 2) {  // the visual bands are the local sea's already: their slopes, no foam
        const float sx = params.grids[grid_index(b, 0, 0, id.x, id.y)].w;
        const float sy = params.grids[grid_index(b, 0, 1, id.x, id.y)].w;
        params.foam_out[foam_index(b, id.x, id.y)] = float4(0.0, sx, sy, 0.0);
        return;
    }
    // The local sea's Jacobian, velocity and slopes here.
    float4 jac = float4(0.0, 0.0, 0.0, 0.0);
    float2 velocity = float2(0.0, 0.0);
    float2 slope = float2(0.0, 0.0);
    for (uint s = 0; s < c.counts.x; ++s) {
        const float w = visual_weight(c, s);
        if (w > 0.0) {
            jac += params.grids[grid_index(b, s, 2, id.x, id.y)] * w;
            const float4 k0 = params.grids[grid_index(b, s, 0, id.x, id.y)];
            const float4 k1 = params.grids[grid_index(b, s, 1, id.x, id.y)];
            velocity += k1.xy * w;
            slope += float2(k0.w, k1.w) * w;
        }
    }
    const float det = (1.0 + jac.x) * (1.0 + jac.y) - jac.z * jac.z;
    // Whitecaps on the most compressed crests: as many as break at this wind (Monahan's coverage, c.foam), so a
    // gale whitens a tenth of its crests and a breeze a few, never the whole sea. Fresh foam is 1 and decays.
    const float sigma = max(b == 0 ? c.foam.x : c.foam.y, 1e-5);
    const float z = (1.0 - det) / sigma;
    const float fresh = saturate((z - (b == 0 ? c.foam.z : c.foam.w)) * 1.25);
    const float dt = c.time.w;
    // Advected a little: with the water's orbital motion and a drift of 3 % of the wind.
    const float2 drift = velocity + 0.03 * c.local.w * float2(cos(c.local.x), sin(c.local.x));
    const float texel = band_size[b] / float(n);
    const float2 from = float2(id.xy) + 0.5 - drift * dt / texel;
    const float kept = dt > 0.0 ? foam_bilinear(b, from.x, from.y).x * exp(-dt / max(c.sediment.w, 0.1)) : 0.0;
    params.foam_out[foam_index(b, id.x, id.y)] = float4(max(kept, fresh), slope, 0.0);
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

/// One kind of a band's grid of `slot`, bilinear (the visual bands, in the fragment shader).
float4 sample_bilinear(uint b, uint slot, uint kind, float x, float y) {
    const uint n = band_grid[b];
    const float size = band_size[b];
    const float2 p = float2(x - size * floor(x / size), y - size * floor(y / size)) / size * float(n);
    const float2 f = p - floor(p);
    const int2 i = int2(floor(p));
    float4 s[4];
    for (uint k = 0; k < 4; ++k) {
        const uint gx = uint(((i.x + int(k & 1u)) % int(n) + int(n)) % int(n));
        const uint gy = uint(((i.y + int(k >> 1)) % int(n) + int(n)) % int(n));
        s[k] = params.grids[grid_index(b, slot, kind, gx, gy)];
    }
    return lerp(lerp(s[0], s[1], f.x), lerp(s[2], s[3], f.x), f.y);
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
    float3 slope_long;  ///< band 0's part of it
};

/// The chart offset of a point `delta` (body-fixed, from the camera's direction) on face `face`, from the camera's
/// chart position, in a form without cancellation (atan u - atan u_c = atan((u - u_c) / (1 + u u_c))).
float2 chart_offset(OceanFace face, float3 d, float3 delta, float radius) {
    const float m = dot(d, face.normal.xyz);
    const float uv_u = dot(d, face.s.xyz) / m;
    const float uv_v = dot(d, face.t.xyz) / m;
    const float3 cam = face.camera.xyz;  // (a, b, m) of the camera direction
    const float da = dot(delta, face.s.xyz);
    const float db = dot(delta, face.t.xyz);
    const float dm = dot(delta, face.normal.xyz);
    const float uc = cam.x / cam.z;
    const float vc = cam.y / cam.z;
    const float du = (da * cam.z - cam.x * dm) / (m * cam.z);
    const float dv = (db * cam.z - cam.y * dm) / (m * cam.z);
    return radius * float2(atan(du / (1.0 + uv_u * uc)), atan(dv / (1.0 + uv_v * vc)));
}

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
    o.slope_long = float3(0.0, 0.0, 0.0);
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
        const float2 angles = float2(atan(dot(d, face.s.xyz) / m), atan(dot(d, face.t.xyz) / m));
        float2 x0, x1;
        if (face.camera.w > 0.5) {
            const float2 offset = chart_offset(face, d, delta, radius);
            x0 = face.chart.xy + offset;
            x1 = face.chart.zw + offset;
        } else {
            x0 = radius * angles;
            x1 = x0;
        }
        float4 disp0 = float4(0.0, 0.0, 0.0, 0.0);
        float4 vel0 = float4(0.0, 0.0, 0.0, 0.0);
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
            sample_band(0, s, c.bands.x, x0.x, x0.y, disp0, vel0, w);
            sample_band(1, s, c.bands.y, x1.x, x1.y, disp, vel, w);
        }
        disp += disp0;
        vel += vel0;
        const float wf = weights[f] * norm;
        const float3 ex = normalize(face.s.xyz - d * dot(face.s.xyz, d));
        const float3 ey = normalize(face.t.xyz - d * dot(face.t.xyz, d));
        o.horizontal += (ex * disp.x + ey * disp.y) * wf;
        o.height += disp.z * wf;
        o.velocity += (ex * vel.x + ey * vel.y + d * vel.z) * wf;
        o.slope += (ex * disp.w + ey * vel.w) * wf;
        o.slope_long += (ex * disp0.w + ey * vel0.w) * wf;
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

/// The mask's ground above mean sea level at a body-fixed direction, bilinear over its face's cell centers.
float mask_ground(OceanConstants c, float3 d) {
    const uint cells = c.counts.z;
    const float3 a = abs(d);
    uint f = a.x >= a.y && a.x >= a.z ? (d.x >= 0.0 ? 0u : 1u) : (a.y >= a.z ? (d.y >= 0.0 ? 2u : 3u) : (d.z >= 0.0 ? 4u : 5u));
    const OceanFace face = c.faces[f];
    const float m = dot(d, face.normal.xyz);
    const float2 angles = float2(atan(dot(d, face.s.xyz) / m), atan(dot(d, face.t.xyz) / m));
    const float2 u = clamp((angles + quarter_pi) / half_pi * float(cells) - 0.5, 0.0, float(cells - 1));
    const uint2 i0 = uint2(floor(u));
    const uint2 i1 = min(i0 + 1, uint2(cells - 1, cells - 1));
    const float2 t = u - floor(u);
    const uint base = 6u * cells * cells + f * cells * cells;
    const float g00 = asfloat(params.mask[base + i0.y * cells + i0.x]);
    const float g10 = asfloat(params.mask[base + i0.y * cells + i1.x]);
    const float g01 = asfloat(params.mask[base + i1.y * cells + i0.x]);
    const float g11 = asfloat(params.mask[base + i1.y * cells + i1.x]);
    return lerp(lerp(g00, g10, t.x), lerp(g01, g11, t.x), t.y);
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

// ---- noise, for what must not line up -------------------------------------------------------------------------------

uint ocean_hash(uint2 p) {
    uint h = p.x * 0x8da6b343u ^ p.y * 0xd8163841u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

/// Value noise in [0, 1] on a lattice of `period` cells that wraps (p in cells).
float ocean_noise(float2 p, uint period) {
    const float2 f = floor(p);
    const float2 t = p - f;
    const float2 s = t * t * (3.0 - 2.0 * t);
    const int2 i = int2(f);
    float v[4];
    for (uint k = 0; k < 4; ++k) {
        const int2 corner = i + int2(int(k & 1u), int(k >> 1));
        const uint2 w = uint2((corner % int(period) + int(period)) % int(period));
        v[k] = float(ocean_hash(w) & 0xFFFFu) / 65535.0;
    }
    return lerp(lerp(v[0], v[1], s.x), lerp(v[2], v[3], s.x), s.y);
}

// ---- the shore: the ground near the camera, surf and swash ------------------------------------------------------------

/// The shore map's ground above mean sea level at the chart point `delta`, its gradient (m per m along the levels'
/// e1, e2 in body axes), and whether a level covers it.
bool shore_ground(OceanConstants c, float3 delta, out float ground, out float3 gradient, out float distance,
                  out uint found) {
    ground = 0.0;
    found = 0;
    distance = 1e4;
    gradient = float3(0.0, 0.0, 0.0);
    const float radius = c.footpoint.w;
    uint base = 0;
    for (uint level = 0; level < 2; ++level) {
        const float extent = c.shore_center[level].w;
        if ((c.grid.w & (1u << level)) == 0 || extent <= 0.0) {
            base += shore_size * shore_size;
            continue;
        }
        const float3 rel = (delta - c.shore_center[level].xyz) * radius;
        const float texel = extent / float(shore_size);
        const float2 uv = float2(dot(rel, c.shore_e1[level].xyz), dot(rel, c.shore_e2[level].xyz)) / texel +
                          0.5 * float(shore_size) - 0.5;
        const float margin = 2.0;
        if (any(uv < margin) || any(uv > float(shore_size) - 1.0 - margin)) {
            base += shore_size * shore_size;
            continue;
        }
        const int2 i = int2(floor(uv));
        const float2 f = uv - floor(uv);
        float s[16];
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                s[y * 4 + x] = params.shore[base + uint(i.y + y - 1) * shore_size + uint(i.x + x - 1)];
            }
        }
        // Bilinear, and the gradient by central differences of the neighbors, bilinear too.
        const float h00 = s[5], h10 = s[6], h01 = s[9], h11 = s[10];
        ground = lerp(lerp(h00, h10, f.x), lerp(h01, h11, f.x), f.y);
        // The distance to the shoreline: the second half of the buffer, the same texels.
        const uint far_base = base + 2u * shore_size * shore_size;
        const uint t00 = far_base + uint(i.y) * shore_size + uint(i.x);
        distance = lerp(lerp(params.shore[t00], params.shore[t00 + 1], f.x),
                        lerp(params.shore[t00 + shore_size], params.shore[t00 + shore_size + 1], f.x), f.y);
        const float gx00 = (s[6] - s[4]) * 0.5, gx10 = (s[7] - s[5]) * 0.5;
        const float gx01 = (s[10] - s[8]) * 0.5, gx11 = (s[11] - s[9]) * 0.5;
        const float gy00 = (s[9] - s[1]) * 0.5, gy10 = (s[10] - s[2]) * 0.5;
        const float gy01 = (s[13] - s[5]) * 0.5, gy11 = (s[14] - s[6]) * 0.5;
        const float gx = lerp(lerp(gx00, gx10, f.x), lerp(gx01, gx11, f.x), f.y) / texel;
        const float gy = lerp(lerp(gy00, gy10, f.x), lerp(gy01, gy11, f.x), f.y) / texel;
        gradient = c.shore_e1[level].xyz * gx + c.shore_e2[level].xyz * gy;
        found = level;
        return true;
    }
    return false;
}

/// The local sea's wave height at the shore and its breaking depth.
float breaking_depth(OceanConstants c) {
    return max(1.3 * c.local.y, 0.4);
}

/// How far the swash runs up the beach, above the still level, at a phase: up fast, back slower.
float swash_profile(float phase) {
    const float up = 0.32;
    if (phase < up) {
        const float t = phase / up;
        return 1.0 - (1.0 - t) * (1.0 - t);
    }
    const float t = (phase - up) / (1.0 - up);
    return 1.0 - t * t * (1.15 + 0.1 * t);
}

/// The along-shore variation of a shore point at chart meters `x` (band 1's patch): two octaves, so neighboring
/// stretches of a beach run up at different times and heights.
float2 along_shore(float2 x) {
    const float2 p = x / 85.0 * 4.0;
    const float a = ocean_noise(p, 4u) * 0.65 + ocean_noise(p * 4.0 + 17.0, 16u) * 0.35;
    const float b = ocean_noise(p * 2.0 + 41.0, 8u) * 0.6 + ocean_noise(p * 8.0 + 5.0, 32u) * 0.4;
    return float2(a, b);
}

static const float swash_excursion = 18.0;  ///< m up the beach at most

/// How far the swash can climb above the still level at a shore point of beach slope `beta`: the run-up height, and
/// no more than its excursion up the slope allows (a flat beach is wet a few tens of meters in, not to the dunes).
float swash_reach(OceanConstants c, float2 noise, float beta) {
    const float scale = 0.55 + 0.75 * noise.y;
    return min(c.sea.w, beta * 0.5 * swash_excursion) * scale;  // within the shading's fade (ocean_fs)
}

/// The swash front's height above the still level at a shore point: x the phase noise, y the height noise.
float swash_front(OceanConstants c, float2 noise, float beta) {
    const float period = c.local.z;
    const float phase = frac(c.sea.y / period + noise.x * 1.6);
    return swash_reach(c, noise, beta) * swash_profile(phase) - 0.04;
}

/// The highest the swash reached lately at a shore point: the sand below it is wet.
float swash_wet_line(OceanConstants c, float2 noise, float beta) {
    return swash_reach(c, noise, beta) * 1.05 + 0.04;
}

// ---- the rings' vertices --------------------------------------------------------------------------------------------

/// A ring's radius: r0 (g^i - 1), the first ring at the footpoint.
float ring_radius(OceanConstants c, uint ring) {
    return c.ring_e1.w * (pow(c.ring_e2.w, float(ring)) - 1.0);
}

float3 to_render(OceanConstants c, float3 v) {
    return c.render_from_body[0].xyz * v.x + c.render_from_body[1].xyz * v.y + c.render_from_body[2].xyz * v.z;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void ocean_displace(uint3 id: SV_DispatchThreadID) {
    const OceanConstants c = params.constants[0];
    const uint rings = c.grid.x;
    const uint segments = c.grid.y;
    if (id.x >= rings * segments) {
        return;
    }
    const uint ring = id.x / segments;
    const uint segment = id.x % segments;
    const float radius = c.footpoint.w;
    // A geodesic polar grid on the sea-level sphere: θ = r / R from the footpoint toward φ.
    const float r_here = ring_radius(c, ring);
    const float spacing = max(ring_radius(c, ring + 1) - r_here, two_pi * r_here / float(segments));
    const float theta = r_here / radius;
    const float phi = two_pi * float(segment) / float(segments);
    const float3 toward = c.ring_e1.xyz * cos(phi) + c.ring_e2.xyz * sin(phi);
    const float half_sin = sin(0.5 * theta);
    const float3 delta = c.camera_direction.xyz * (-2.0 * half_sin * half_sin) + toward * sin(theta);
    OceanPoint o = ocean_point(c, delta);
    const float3 up = o.direction;

    // The local chart (the visual bands, foam and the shore's noise): this point's offset on the local face.
    const OceanFace local = c.faces[c.grid.z];
    const float2 chart = chart_offset(local, o.direction, delta, radius);
    const float3 ex = normalize(local.s.xyz - up * dot(local.s.xyz, up));
    const float3 ey = normalize(local.t.xyz - up * dot(local.t.xyz, up));

    // The visual band's long end moves vertices near the camera, where the grid can draw it.
    float3 horizontal = o.horizontal;
    float height = o.height;
    float3 slope = o.slope;
    const float near_detail = 1.0 - smoothstep(0.15, 0.4, spacing / band_shortest[2]);
    if (near_detail > 0.0) {
        const float4 v = sample_bilinear(2, 0, 0, local.chart.z + chart.x, local.chart.w + chart.y);
        const float4 v1 = sample_bilinear(2, 0, 1, local.chart.z + chart.x, local.chart.w + chart.y);
        horizontal += (ex * v.x + ey * v.y) * near_detail;
        height += v.z * near_detail;
        slope += (ex * v.w + ey * v1.w) * near_detail;
    }
    // The slopes the grid is too coarse to draw become roughness: band 1's, then band 0's.
    const float keep1 = 1.0 - smoothstep(0.2, 0.5, spacing / band_shortest[1]);
    const float keep0 = 1.0 - smoothstep(0.2, 0.5, spacing / band_shortest[0]);
    const float3 slope_short = slope - o.slope_long;
    slope = o.slope_long * keep0 + slope_short * keep1;
    const float unresolved = c.slope_variance.x * (1.0 - keep0) + c.slope_variance.y * (1.0 - keep1);

    // The shore (visual tier, ADR 0111): over shallow ground the waves shoal and break into surf that follows the
    // depth contours, and on the beach a thin sheet of water carries the swash. The canonical waves are left as they
    // are wherever the water is deeper than the breaking depth.
    float ground = 0.0;
    float3 gradient = float3(0.0, 0.0, 0.0);
    float surf_phase = 0.0;
    float beach_slope = 0.0;
    float surf_strength = 0.0;
    float swash = 0.0;
    float depth = 1e4;
    float inland = 1e4;  // the distance up the beach from the shoreline, m (negative in the water)
    uint shore_level = 0;
    if (shore_ground(c, delta, ground, gradient, inland, shore_level)) {
        depth = o.tide - ground;
        const float breaking = breaking_depth(c);
        const float shoal = smoothstep(0.0, breaking * 1.6, depth);
        horizontal *= shoal;
        height *= shoal;
        slope *= lerp(0.35, 1.0, shoal);
        // Surf: crests along the depth contours, slower and closer together as the water shallows (c = √(g d)). The
        // phase is the travel time from deep water over a reference slope β0, 2 √d / (β0 √g): it depends on the depth
        // alone, so crests follow its contours and never cross (a local slope from the map would make it noisy).
        const float3 g_tangent = gradient - up * dot(gradient, up);
        const float period = c.local.z;
        const float beta0 = 0.05;
        surf_phase = 2.0 * sqrt(max(depth, 0.0)) / (beta0 * sqrt(c.sea.z)) / period;
        const float envelope = smoothstep(0.0, 0.35 * breaking, depth) * (1.0 - smoothstep(breaking, 2.6 * breaking, depth));
        // The surf's wavelength across the shore (over the actual slope): a grid with fewer than ~10 vertices a wavelength
        // would alias it into a zigzag shoreline, so it draws none there (the foam still shows the surf).
        const float beta = clamp(length(g_tangent), 0.005, 0.5);
        beach_slope = beta;
        const float wavelength = max(period * sqrt(c.sea.z * max(depth, 0.02)) * beta0 / beta, 0.5);
        const float drawable = 1.0 - smoothstep(0.05, 0.12, spacing / wavelength);
        surf_strength = envelope;
        if (envelope * drawable * c.look.y > 0.0) {
            const float2 noise = along_shore(local.chart.zw + chart);
            const float phase = frac(c.sea.y / period + surf_phase + noise.x * 1.6);
            const float amplitude =
                min(0.39 * max(depth, 0.0), 0.4 * c.local.y) * envelope * drawable * (0.55 + 0.6 * noise.y) * c.look.y;
            // A crest sharpened toward the beach: its front steep, its back long.
            const float skewed = phase + 0.1 * sin(two_pi * phase);
            const float base = 0.5 + 0.5 * cos(two_pi * skewed);
            height += amplitude * (base * base - 0.375);
            // Its slope along the shoreward direction: d/dx of the profile over the wavelength.
            const float3 shoreward = length(g_tangent) > 1e-5 ? normalize(g_tangent) : float3(0.0, 0.0, 0.0);
            const float dphase = 1.0 / wavelength;  // phase grows seaward (with depth)
            const float dprofile = -2.0 * base * 0.5 * sin(two_pi * skewed) * two_pi * (1.0 + 0.1 * two_pi * cos(two_pi * phase));
            slope += -shoreward * (amplitude * dprofile * dphase);
        }
        // The swash sheet: up the beach, just above the ground, to above where the swash reaches; under the sand past
        // it. The fragment shader decides per pixel where water is.
        // Above the highest wet line (swash_wet_line with its fade), so the sheet covers all the swash draws.
        const float top = c.sea.w * 1.4 + 0.3;
        const float sheet = min(ground - o.tide + 0.3, top);
        // Over the last meter or so of depth the surface rides a little above the still level: flat shores lie right at
        // it, and the drawn ground's facets would poke through a flat sea in steps. The fragment shader fades the thin
        // water over them into wet ground (the waterline fade), so the edge follows the ground per pixel.
        if (shore_level == 0) {
            height += 0.15 * smoothstep(-0.5, 0.0, depth) * (1.0 - smoothstep(0.5, 1.5, depth));
        }
        // The swash only on the fine level (1 km around the camera): the coarse one cannot tell a beach from a shelf,
        // and past it the swash is smaller than a pixel.
        if (ground - o.tide > -1.0 && c.sea.w > 0.0 && shore_level == 0) {
            // Only near the shoreline: a hollow inland that dips near sea level gets no swash. The factors depend on
            // the ground alone (never on the waves here), so their edges follow the beach, not the grid.
            const float connected = 1.0 - smoothstep(0.75, 1.0, inland / swash_excursion);
            swash = smoothstep(-0.6, 0.0, ground - o.tide) * connected;
            height = max(height, lerp(height, sheet, smoothstep(-1.0, 0.1, ground - o.tide) * connected));
            horizontal *= 1.0 - swash;
            slope *= 1.0 - swash;
        }
    }

    // Body-fixed offset from the footpoint, then render space.
    const float3 offset = delta * radius + horizontal + o.direction * (height + o.tide);
    const float3 world = c.footpoint.xyz + to_render(c, offset);
    const float3 velocity = to_render(c, o.velocity) * (depth > breaking_depth(c) * 1.6 ? 1.0 : 0.0);
    const uint at = id.x * vertex_float4s;
    params.vertices_out[at] = float4(world, height);
    params.vertices_out[at + 1] = float4(to_render(c, o.direction - slope), unresolved);
    params.vertices_out[at + 2] = float4(world - velocity * c.time.w, o.tide);
    params.vertices_out[at + 3] = float4(chart, depth, surf_phase);
    params.vertices_out[at + 4] = float4(o.direction, surf_strength);
    params.vertices_out[at + 5] = float4(swash, beach_slope, inland, 0.0);
    params.vertices_out[at + 6] = float4(keep0, keep1, 0.0, 0.0);
}

// ---- the surface ----------------------------------------------------------------------------------------------------

struct OceanVertex {
    float4 position : SV_Position;
    float4 world : TEXCOORD0;     ///< render space; w: the waves' height above the still level
    float4 normal : TEXCOORD1;    ///< render space; w: slope variance the grid could not draw
    float4 previous : TEXCOORD2;  ///< clip position last frame
    float4 chart : TEXCOORD3;     ///< xy: the local chart's offset from the camera's (m); z: depth; w: surf phase
    float4 body : TEXCOORD4;      ///< body-fixed direction of the chart point (the mask); w: surf strength
    float4 extra : TEXCOORD5;  ///< x: the swash sheet (1 on the beach); y: the tide (m); z: the beach's slope; w: inland (m)
    float3 sky_down : TEXCOORD6;  ///< the sky's light on a white upward face here (E / π), nits
    float2 keep : TEXCOORD7;      ///< how much of the canonical bands' slopes the vertices carry (the rest: per pixel)
};

[shader("vertex")]
OceanVertex ocean_vs(uint vertex: SV_VertexID) {
    const OceanConstants c = params.constants[0];
    // An indexed draw (src/ocean.cpp's index buffer): the index is the ring vertex, so each is shaded about once.
    const uint at = vertex * vertex_float4s;
    const float4 p0 = params.vertices[at];
    const float4 p1 = params.vertices[at + 1];
    const float4 p2 = params.vertices[at + 2];
    OceanVertex out;
    out.position = mul(c.view_projection, float4(p0.xyz, 1.0));
    out.world = p0;
    out.normal = p1;
    out.previous = mul(c.previous_view_projection, float4(p2.xyz, 1.0));
    out.chart = params.vertices[at + 3];
    out.body = params.vertices[at + 4];
    out.extra = float4(params.vertices[at + 5].x, p2.w, params.vertices[at + 5].y, params.vertices[at + 5].z);
    out.keep = params.vertices[at + 6].xy;
    // The sky's light from above, for the water's inside and the foam.
    const SkyFrame sky = params.sky[0];
    AmbientSurface above;
    above.position = p0.xyz;
    above.normal = normalize(to_render(c, out.body.xyz));
    above.view = above.normal;
    above.diffuse = float3(1.0, 1.0, 1.0);
    above.f0 = float3(0.0, 0.0, 0.0);
    above.roughness = 1.0;
    above.occlusion = 1.0;
    above.distance = length(p0.xyz - c.camera_position.xyz);
    above.sky = sky_occlusion_open();
    above.transmission = float3(0.0, 0.0, 0.0);
    out.sky_down = ambient_light(sky, c.camera_position.xyz, above);
    return out;
}

struct OceanOut {
    float4 radiance : SV_Target0;
    float2 motion : SV_Target1;
    uint2 visibility : SV_Target2;
};

/// Schlick's Fresnel for water (F0 = 0.02).
float water_fresnel(float cos_theta) {
    const float m = 1.0 - saturate(cos_theta);
    const float m2 = m * m;
    return 0.02 + 0.98 * m2 * m2 * m;
}

/// Smith's Λ for Gaussian slopes of variance `variance` along a direction at `cos_theta` from the normal (Walter et
/// al. 2007's rational fit for Beckmann).
float beckmann_lambda(float cos_theta, float variance) {
    const float c = clamp(cos_theta, 1e-4, 1.0);
    const float tan_theta = sqrt(max(1.0 - c * c, 0.0)) / c;
    const float a = 1.0 / max(sqrt(2.0 * variance) * tan_theta, 1e-6);
    return a >= 1.6 ? 0.0 : (1.0 - 1.259 * a + 0.396 * a * a) / (3.535 * a + 2.181 * a * a);
}

/// The sun's glint off the slopes no band draws at this pixel (f × cos, per unit irradiance): Cox and Munk's Gaussian
/// distribution of slopes, wider along the wind than across it, around the drawn normal `n`. Gaussian, not GGX: GGX's
/// long tail lit the whole sea grey in a gale, where Cox and Munk's photographs show a glitter path with dark water
/// beside it.
float glint_brdf(float3 n, float3 v, float3 l, float3 wind, float upwind_variance, float crosswind_variance) {
    const float n_dot_l = dot(n, l);
    const float n_dot_v = dot(n, v);
    if (n_dot_l <= 0.0 || n_dot_v <= 0.0) {
        return 0.0;
    }
    const float3 h = normalize(v + l);
    const float n_dot_h = dot(n, h);
    if (n_dot_h <= 1e-3) {
        return 0.0;
    }
    float3 u = wind - n * dot(wind, n);
    u = dot(u, u) > 1e-8 ? normalize(u) : frame_of(n).t;
    const float3 w = cross(n, u);
    // The facet's slopes along and across the wind.
    const float su = -dot(h, u) / n_dot_h;
    const float sw = -dot(h, w) / n_dot_h;
    const float p = exp(-0.5 * (su * su / upwind_variance + sw * sw / crosswind_variance)) /
                    (two_pi * sqrt(upwind_variance * crosswind_variance));
    const float cos2 = n_dot_h * n_dot_h;
    const float d = p / (cos2 * cos2);
    // Masking by the slopes' variance in each direction's plane.
    const float mean_variance = 0.5 * (upwind_variance + crosswind_variance);
    const float g = 1.0 / (1.0 + beckmann_lambda(n_dot_v, mean_variance) + beckmann_lambda(n_dot_l, mean_variance));
    const float f = water_fresnel(dot(v, h));
    return d * g * f / (4.0 * n_dot_v);
}

/// The foam's look: patches with holes, in [0, 1], at band 1's chart meters (wraps with its patch).
float foam_pattern(float2 x, float footprint) {
    const float2 p = x / 85.0;
    float v = ocean_noise(p * 32.0, 32u) * 0.5;
    v += ocean_noise(p * 128.0 + 3.1, 128u) * 0.3;
    const float fine = 1.0 - smoothstep(0.05, 0.2, footprint);
    v += (ocean_noise(p * 512.0 + 7.7, 512u) - 0.5) * 0.4 * fine;
    return lerp(0.55, v, 1.0 - smoothstep(0.3, 2.0, footprint));
}

/// Value noise in [0, 1] whose lattice wraps every `period.x` cells along x and `period.y` along y.
float ocean_noise2(float2 p, uint2 period) {
    const float2 f = floor(p);
    const float2 t = p - f;
    const float2 s = t * t * (3.0 - 2.0 * t);
    const int2 i = int2(f);
    const int2 n = int2(period);
    float v[4];
    for (uint k = 0; k < 4; ++k) {
        const int2 corner = i + int2(int(k & 1u), int(k >> 1));
        const uint2 w = uint2((corner % n + n) % n);
        v[k] = float(ocean_hash(w + uint2(0u, 7919u)) & 0xFFFFu) / 65535.0;
    }
    return lerp(lerp(v[0], v[1], s.x), lerp(v[2], v[3], s.x), s.y);
}

/// Old foam drawn out along the wind: streaks some meters long and decimeters wide, in [0, 1], at band 1's chart
/// meters. The wind's direction is rounded to whole lattice steps (a, b) so the pattern still wraps with the patch.
float foam_streaks(float2 x, float wind_angle, float footprint) {
    const float2 d = round(float2(cos(wind_angle), sin(wind_angle)) * 4.0);
    const float2 p = x / 85.0;
    const float u = dot(p, d);                   // along the wind: whole cells a patch
    const float v = dot(p, float2(-d.y, d.x));   // across it
    float s = ocean_noise2(float2(u * 2.0, v * 24.0), uint2(2u, 24u)) * 0.65;
    s += ocean_noise2(float2(u * 8.0, v * 96.0) + 0.37, uint2(8u, 96u)) * 0.35;
    const float fine = 1.0 - smoothstep(0.02, 0.1, footprint);
    s = lerp(0.5, s, 1.0 - smoothstep(0.15, 1.0, footprint));
    s += (ocean_noise2(float2(u * 32.0, v * 256.0) + 0.71, uint2(32u, 256u)) - 0.5) * 0.25 * fine;
    return s;
}

/// The Laplacian of band 3's surface (1/m) at band 3 texel coordinates `t`: from its slopes, by central differences.
float band3_laplacian(float2 t) {
    const float texel = band_size[3] / float(band_grid[3]);
    const float sx1 = foam_bilinear(3, t.x + 1.0, t.y).y;
    const float sx0 = foam_bilinear(3, t.x - 1.0, t.y).y;
    const float sy1 = foam_bilinear(3, t.x, t.y + 1.0).z;
    const float sy0 = foam_bilinear(3, t.x, t.y - 1.0).z;
    return (sx1 - sx0 + sy1 - sy0) / (2.0 * texel);
}

/// How much the waves above focus the sun on a bottom point `depth` m down (1: as on flat water). Each crest is a
/// lens of focal length n / ((n - 1) κ), κ = -∇²h: the light is 1 / |1 - depth (n - 1) κ / n| (Jacobian of the
/// refracted rays). Band 3 and its first ripple octave (ocean_fs), at the surface point the sun's refracted ray
/// crossed: `x3` the pixel's band 3 chart meters, `offset` render-space from the surface pixel to the bottom point.
float caustics(OceanConstants c, float2 x3, float3 ex, float3 ey, float3 up, float3 offset, float3 sun, float depth) {
    float2 x = x3 + float2(dot(offset, ex), dot(offset, ey));
    const float3 across = sun - up * dot(sun, up);
    const float sin_t = length(across) / 1.333;
    if (sin_t > 1e-4) {
        const float3 toward = across / length(across);
        x += float2(dot(toward, ex), dot(toward, ey)) * depth * sin_t / sqrt(1.0 - sin_t * sin_t);
    }
    float laplacian = band3_laplacian(frac(x / band_size[3]) * float(band_grid[3]) + 0.5);
    const float2 ab = float2(3.0, 2.0);  // ocean_fs's first ripple octave: band 3 at (3, 2)
    const float gain = min(sqrt(0.4 * c.sea.x / max(c.slope_variance.w, 1e-6)), 4.0);
    const float2 xr = float2(ab.x * x.x - ab.y * x.y, ab.y * x.x + ab.x * x.y);
    laplacian += band3_laplacian(frac(xr / band_size[3]) * float(band_grid[3]) + 0.5) * length(ab) * gain;
    return clamp(1.0 / max(abs(1.0 + 0.248 * depth * laplacian), 0.2), 0.0, 3.0);
}

/// Render-space position of a pixel at reverse-Z depth `z`.
float3 unproject(OceanConstants c, float2 uv, float z) {
    const float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
    const float4 p = mul(c.inverse_view_projection, clip);
    return p.xyz / p.w;
}

[shader("fragment")]
OceanOut ocean_fs(OceanVertex in) {
    const OceanConstants c = params.constants[0];
    if (!water_at(c, normalize(in.body.xyz))) {
        discard;
    }
    // Far away the drawn terrain is coarser than its coasts (it sinks below the water there): the coastline follows the
    // mask's ground instead, interpolated, where a pixel covers hundreds of meters.
    if (c.counts.z > 0 && length(ddx(in.world.xyz)) + length(ddy(in.world.xyz)) > 200.0 &&
        mask_ground(c, normalize(in.body.xyz)) > in.extra.y) {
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
    const float3 p = in.world.xyz;
    const float distance = length(p - origin);
    const float3 view = (origin - p) / max(distance, 1e-6);
    const float2 uv = in.position.xy * c.viewport.zw;
    const float footprint = max(length(ddx(p)), length(ddy(p)));
    const float3 up_render = normalize(to_render(c, in.body.xyz));
    const float3 sun = sky.sun.xyz;
    const float swash = saturate(in.extra.x);
    const float tide = in.extra.y;
    const float4 air = aerial_perspective(sky, -view, uv, distance);

    // The local chart: the visual bands' slopes, faded where a pixel is wider than their waves (their slopes then
    // become roughness), and the foam.
    const OceanFace local = c.faces[c.grid.z];
    const float2 x1 = local.chart.zw + in.chart.xy;
    const float2 x3 = local.chart2.xy + in.chart.xy;
    const float2 x0 = local.chart.xy + in.chart.xy;
    const float detail2 = 1.0 - smoothstep(0.08, 0.35, footprint / band_shortest[2]);
    const float detail3 = 1.0 - smoothstep(0.08, 0.35, footprint / band_shortest[3]);
    // The local sea's grids at this pixel (ocean_foam): band b's texel coordinates, node i at i + 0.5.
    const float2 t0 = frac(x0 / band_size[0]) * float(band_grid[0]) + 0.5;
    const float2 t1 = frac(x1 / band_size[1]) * float(band_grid[1]) + 0.5;
    const float2 t2 = frac(x1 / band_size[2]) * float(band_grid[2]) + 0.5;
    const float2 t3 = frac(x3 / band_size[3]) * float(band_grid[3]) + 0.5;
    float2 visual_slope = float2(0.0, 0.0);
    if (detail2 > 0.0) {
        visual_slope += foam_bilinear(2, t2.x, t2.y).yz * detail2;
    }
    if (detail3 > 0.0) {
        visual_slope += foam_bilinear(3, t3.x, t3.y).yz * detail3;
    }
    // Ripples: most of the slope variance is in waves shorter than any band (Cox and Munk's total less the drawn
    // bands, c.sea.x). Near the camera, where a pixel is small enough to see them, band 3 drawn again at two smaller
    // scales stands in for them, turned so they do not line up with it and scaled to carry most of that variance, so
    // the sun breaks into glints there instead of a smooth haze. Further away they are roughness again.
    float ripple_variance = 0.0;
    {
        const float source = max(c.slope_variance.w, 1e-6);
        // Integer rotations and scales (a, b): the scaled chart still wraps with band 3's patch.
        const int2 steps[2] = { int2(3, 2), int2(12, -5) };
        const float shares[2] = { 0.4, 0.35 };
        for (uint o = 0; o < 2; ++o) {
            const float2 ab = float2(steps[o]);
            const float scale = length(ab);
            const float seen = 1.0 - smoothstep(0.08, 0.35, footprint * scale / band_shortest[3]);
            if (seen <= 0.0) {
                continue;
            }
            const float gain = min(sqrt(shares[o] * c.sea.x / source), 4.0);
            const float2 xr = float2(ab.x * x3.x - ab.y * x3.y, ab.y * x3.x + ab.x * x3.y);
            const float2 tr = frac(xr / band_size[3]) * float(band_grid[3]) + 0.5;
            const float2 sr = foam_bilinear(3, tr.x, tr.y).yz;
            // The slope of h(M x) / |M|: Mᵀ ∇h / |M|.
            visual_slope += float2(ab.x * sr.x + ab.y * sr.y, -ab.y * sr.x + ab.x * sr.y) / scale * gain * seen;
            ripple_variance += gain * gain * source * seen;
        }
    }
    float4 local0 = float4(0.0, 0.0, 0.0, 0.0);  // bands 0 and 1: foam and slopes, read once
    float4 local1 = float4(0.0, 0.0, 0.0, 0.0);
    local0 = foam_bilinear(0, t0.x, t0.y);
    local1 = foam_bilinear(1, t1.x, t1.y);
    // The canonical bands' slopes where the vertices are too far apart to carry them (from high up, far away): per
    // pixel from the local sea's grids, as long as the pixel is small enough; past that they are roughness too.
    float unresolved_long = 0.0;
    for (uint b = 0; b < 2; ++b) {
        const float vertex_part = saturate(in.keep[b]);
        const float pixel = (1.0 - vertex_part) * (1.0 - smoothstep(0.08, 0.35, footprint / band_shortest[b]));
        unresolved_long += (b == 0 ? c.slope_variance.x : c.slope_variance.y) * (1.0 - vertex_part - pixel);
        if (pixel > 0.0) {
            visual_slope += (b == 0 ? local0.yz : local1.yz) * pixel;
        }
    }
    // Rain: rings where drops land (veach/surface_weather.slang), faded before their crests are three pixels apart;
    // farther away a little more roughness.
    float rain_variance = 0.0;
    if (sky.weather_origin.w > 0.5 && sky.weather_state.w > 0.0) {
        const float rain = sky.weather_state.w;
        const float rings = saturate(1.0 - footprint / 0.03) * sky.weather_look.y * rain;
        if (rings > 0.0) {
            const float rate = saturate(0.25 + rain);
            visual_slope += (weather_rings(x1, 0.42, 0.75, sky.weather_look.w, rate, 31u) +
                             weather_rings(x1 + float2(0.17, 0.31), 0.31, 0.6, sky.weather_look.w, rate, 47u)) *
                            (0.3 * rings);
        }
        rain_variance = 0.004 * rain * (1.0 - rings);
    }
    const float3 ex = to_render(c, local.s.xyz);
    const float3 ey = to_render(c, local.t.xyz);
    const float calm = 1.0 - 0.85 * swash;  // the swash sheet is thin: its short waves are small
    float3 normal = normalize(in.normal.xyz - (ex * visual_slope.x + ey * visual_slope.y) * calm);
    normal = normalize(lerp(normal, up_render, swash * 0.7));
    const float unresolved = max(c.sea.x - ripple_variance, 0.15 * c.sea.x) + unresolved_long + rain_variance +
                             c.slope_variance.z * (1.0 - detail2) +
                             c.slope_variance.w * (1.0 - detail3);
    const float alpha = clamp(sqrt(2.0 * unresolved), 0.025, 0.5);
    const float n_dot_v_raw = dot(normal, view);
    if (n_dot_v_raw < 0.02) {
        normal = normalize(normal + view * (0.02 - n_dot_v_raw));
    }
    const float n_dot_v = max(dot(normal, view), 1e-3);
    const float fresnel = water_fresnel(n_dot_v);

    // ---- what is behind the surface: the opaque image, refracted, through the water.
    const bool have_copy = (params.flags & ocean_opaque_copy) != 0;
    float3 bottom = float3(0.0, 0.0, 0.0);
    float path = 1e4;         // through the water to what is behind, m
    float bottom_depth = 1e4; // that point's depth below the still level, m
    float ground_here = -1e4; // the ground behind this pixel, above the still level (the beach)
    float3 behind_point = p;
    float3 bottom_point = p;  // what the refracted view reaches
    if (have_copy) {
        const Texture2D<float> depth_tex = params.opaque_depth;
        const Texture2D<float4> color_tex = params.opaque_radiance;
        const float3 footpoint_up = normalize(to_render(c, c.camera_direction.xyz));
        const float radius = c.footpoint.w;
        // The ground straight behind this pixel (unrefracted): the beach test.
        const float z_here = depth_tex.SampleLevel(sky.linear_clamp, uv, 0.0);
        if (z_here > 0.0) {
            const float3 q = unproject(c, uv, z_here);
            const float3 fq = q - c.footpoint.xyz;
            ground_here = dot(fq, footpoint_up) + dot(fq, fq) / (2.0 * radius) - tide;
            behind_point = q;
        }
        // Refraction: the image shifted by the normal's tilt, more for deeper water, never toward what is in front.
        const float3 tilt = normal - up_render * dot(normal, up_render);
        const float thickness_guess = z_here > 0.0 ? min(length(behind_point - p), 6.0) : 6.0;
        // The tilt projected onto the screen.
        const float4 right_clip = mul(c.view_projection, float4(p + tilt * thickness_guess * 0.2, 1.0));
        const float4 here_clip = mul(c.view_projection, float4(p, 1.0));
        const float2 raw_shift = (right_clip.xy / right_clip.w - here_clip.xy / here_clip.w) * float2(0.5, -0.5);
        const float2 shift = raw_shift * min(1.0, 0.02 / max(length(raw_shift), 1e-6));  // at most 2 % of the view
        float2 ruv = clamp(uv + shift, c.viewport.zw, 1.0 - c.viewport.zw);
        float z = depth_tex.SampleLevel(sky.linear_clamp, ruv, 0.0);
        const float surface_z = in.position.z;
        if (z >= surface_z) {  // in front of the water there: no refraction
            ruv = uv;
            z = z_here;
        }
        // The opaque image carries its own aerial perspective: taken off (with the surface's, nearly the same) so the
        // water's light gets it once.
        bottom = color_tex.SampleLevel(sky.linear_clamp, ruv, 0.0).rgb / max(exposure, 1e-12);
        bottom = max((bottom - air.rgb) / max(air.a, 1e-3), float3(0.0, 0.0, 0.0));
        if (z > 0.0) {
            const float3 q = unproject(c, ruv, z);
            bottom_point = q;
            // Through the water the view bends toward the vertical (Snell, n = 1.333): the path to the bottom is its
            // depth under the surface over the refracted ray's cosine, much shorter than along the view at a grazing
            // look. Measured along the view, shallow water seen from eye height turned milky a few meters out.
            const float cos_i = saturate(dot(view, up_render));
            const float cos_t = sqrt(1.0 - (1.0 - cos_i * cos_i) / 1.7769);
            path = min(length(q - p), max(dot(p - q, up_render), 0.0) / cos_t);
            const float3 fq = q - c.footpoint.xyz;
            bottom_depth = max(tide - (dot(fq, footpoint_up) + dot(fq, fq) / (2.0 * radius)), 0.0);
        }
    }

    // ---- the beach: swash covers the sand below its front; above it the sand is wet, then dry.
    // The along-shore variation, only where there is a shore (open water never reads it).
    const float2 noise = (swash > 0.0 || in.body.w > 0.0) ? along_shore(x1) : float2(0.5, 0.5);
    float covered = 1.0;
    float wet = 0.0;
    float front_foam = 0.0;
    float front = -1e4;
    if (swash > 0.0 && ground_here > -1e3) {
        const float beta = in.extra.z;
        front = swash_front(c, noise, beta);
        const float edge = max(footprint * 0.5, 0.01);
        // Up the beach no farther than its excursion from the shoreline (the shore map's distance, per vertex), and
        // fading well before the sheet does, so the sheet's own edge never shows.
        const float near_shore = 1.0 - smoothstep(0.35, 0.65, in.extra.w / swash_excursion);
        // Where the sheet itself meets the sand (the shore map is coarser than the drawn ground) everything fades out,
        // so its edge never shows: the sheet's height above the ground behind this pixel.
        const float3 fp = p - c.footpoint.xyz;
        const float sheet_here = dot(fp, normalize(to_render(c, c.camera_direction.xyz))) + dot(fp, fp) / (2.0 * c.footpoint.w) - tide;
        const float clear = smoothstep(0.0, 0.06, sheet_here - ground_here);
        covered = (1.0 - smoothstep(front - edge, front + edge, ground_here)) * near_shore * clear;
        const float wet_line = swash_wet_line(c, noise, beta);
        wet = (1.0 - smoothstep(wet_line, wet_line + 0.2, ground_here)) * near_shore * clear;
        // A foam line at the front, thicker while the water runs up.
        const float film = front - ground_here;
        // About half a meter of the beach wide, whatever its slope.
        front_foam = covered * (1.0 - smoothstep(0.0, max(0.6 * beta, 0.004) * (1.0 + 0.6 * noise.y), film));
        // The swash sheet's thin water: its thickness, not the sheet's height above the sand.
        path = min(path, max(film, 0.0) / max(dot(view, up_render), 0.15));
        bottom_depth = min(bottom_depth, max(film, 0.0));
        if (covered <= 0.0 && wet <= 0.0 && swash >= 0.999) {
            discard;  // dry sand, all of the triangle on the beach: the opaque image as it is
        }
    }

    // ---- the light on the surface: the sun's glint and the sky's reflection.
    const float3 wind = ex * cos(c.local.x) + ey * sin(c.local.x);
    // Cox and Munk: of the slope variance, about 0.62 is along the wind and 0.38 across it.
    const float glint_variance = max(unresolved, 4e-4);  // the total: the mean square slope
    float3 glint = float3(0.0, 0.0, 0.0);
    float3 sun_irradiance = float3(0.0, 0.0, 0.0);  // on a level surface: what lights the water's inside
    float3 sun_on_face = float3(0.0, 0.0, 0.0);     // on the wave's face here: what lights the foam
    // No sun shadow maps on the water yet: they are fitted to the opaque depth before the transparent stage.
    // TODO(VCH-155): fit the cascades' receivers to forward surfaces too, then call light_shadow here.
    for (uint i = 0; i < params.light_count; ++i) {
        float3 l;
        float light_distance;
        float3 irradiance = punctual_irradiance(veach_scene.lights[i], p, l, light_distance);
        const bool per_receiver = sky_light_direction(sky, veach_scene.lights[i], p, origin, l);
        if (per_receiver) {
            irradiance = sky_light_irradiance(sky, veach_scene.lights[i], p, origin, l);
        } else if (veach_scene.lights[i].kind == light_directional && sky.cloud_center.w > 0.0) {
            irradiance *= cloud_light(sky, p, origin, l).x;  // the clouds' shadow
        }
        sun_irradiance += irradiance * max(dot(up_render, l), 0.0);
        sun_on_face += irradiance * saturate(dot(normal, l) * 0.8 + 0.2);  // foam scatters some light round
        glint += irradiance * glint_brdf(normal, view, l, wind, glint_variance * 0.62, glint_variance * 0.38);
    }
    // The sky in the mirror direction, kept above the horizon (a sea never mirrors the ground below it), blended to the
    // sky's pre-filtered light as the slopes widen the lobe.
    float3 mirror = reflect(-view, normal);
    const float mirror_up = dot(mirror, up_render);
    if (mirror_up < 0.02) {
        mirror = normalize(mirror + up_render * (0.02 - mirror_up));
    }
    float3 reflected = sky_radiance(sky, mirror, false);
    AmbientSurface ambient;
    ambient.position = p;
    ambient.normal = normal;
    ambient.view = view;
    ambient.diffuse = float3(0.0, 0.0, 0.0);
    ambient.f0 = float3(1.0, 1.0, 1.0);
    ambient.roughness = sqrt(alpha);
    ambient.occlusion = 1.0;
    ambient.distance = distance;
    ambient.sky = sky_occlusion_open();
    ambient.transmission = float3(0.0, 0.0, 0.0);
    if (alpha > 0.08) {
        const float3 rough_sky = ambient_light(sky, origin, ambient);
        reflected = lerp(reflected, rough_sky, smoothstep(0.08, 0.35, alpha));
    }
    // The sky's light from above, for the water's inside and the foam: a white upward face's.
    const float3 sky_down = in.sky_down;  // radiance of a white upward face (per vertex: it varies slowly)
    const float3 down = sky_down + sun_irradiance / ocean_pi;

    // ---- the water's inside: absorption and scattering by its optics; sediment in the shallows and the surf.
    const float sediment_depth = c.backscatter.w;
    const float shallow = 1.0 - smoothstep(0.0, sediment_depth, min(in.chart.z, bottom_depth + 4.0));
    const float surf_zone = in.body.w;
    const float3 backscatter = c.backscatter.xyz + c.sediment.xyz * (shallow * 0.6 + surf_zone * 0.8);
    const float3 attenuation = (c.absorption.xyz + backscatter * c.absorption.w) / max(c.look.w, 0.05);
    // Light reaching the bottom goes down through its depth and back up the view path.
    const float3 through = exp(-attenuation * min(path + bottom_depth, 1e3));
    const float3 along = exp(-attenuation * min(path, 1e3));
    // Radiance of an infinitely deep column: R = 0.33 b_b / (a + b_b) of the light from above (Gordon's
    // approximation), reached as the path lengthens.
    const float3 deep = 0.33 * backscatter / (c.absorption.xyz + backscatter) * down;
    // Wet ground is darker: what is under water, and the sand the swash just left.
    const float wet_dark = 0.5;
    float3 seen_bottom = bottom * wet_dark;
    // Caustics: the short waves focus the sun on the bottom of shallow water into a net of bright lines.
    const float bottom_seen = luminance(through);
    if (bottom_seen > 0.02 && bottom_depth < 12.0 && footprint < 0.15) {
        const float sun_share = luminance(sun_irradiance) / max(luminance(sun_irradiance) + ocean_pi * luminance(sky_down), 1e-6);
        const float focus = caustics(c, x3, ex, ey, up_render, bottom_point - p, sun, bottom_depth);
        const float fade = (1.0 - smoothstep(0.03, 0.15, footprint)) * (1.0 - smoothstep(4.0, 12.0, bottom_depth)) *
                           smoothstep(0.02, 0.15, bottom_depth) * (1.0 - swash * (1.0 - covered));
        seen_bottom *= lerp(1.0, focus, sun_share * fade);
    }
    float3 inside = seen_bottom * through + deep * (1.0 - along);
    // Light through the crests: thin water lit from behind by the sun (Atlas's approximation).
    const float crest = saturate(in.world.w / max(c.local.y, 0.2));
    const float toward_sun = pow(saturate(dot(-view, sun) * 0.5 + 0.5), 4.0);
    inside += float3(0.1, 0.55, 0.5) * crest * crest * toward_sun * sun_irradiance * 0.006 * (1.0 - swash);

    // ---- foam: whitecaps on the most compressed crests (the foam grids), the surf's breaking crests, the swash's front.
    float foam = 0.0;
    {
        // 1 where a crest breaks now, decaying since (ocean_foam). Read where the grids' texels cannot show: a little
        // off, by a noise a meter across, so a patch never takes the bilinear grid's diamond shape.
        float whitecaps = saturate(max(local0.x, local1.x));
        if (whitecaps > 0.0 && footprint < 1.0) {
            const float2 cells = x1 / 85.0 * 64.0;
            const float2 warp = float2(ocean_noise(cells, 64u), ocean_noise(cells + 31.7, 64u)) - 0.5;
            const float2 w0 = t0 + warp * (1.6 / (band_size[0] / float(band_grid[0])));
            const float2 w1 = t1 + warp * (1.6 / (band_size[1] / float(band_grid[1])));
            whitecaps = saturate(max(foam_bilinear(0, w0.x, w0.y).x, foam_bilinear(1, w1.x, w1.y).x));
        }
        whitecaps *= 1.0 - swash;
        float breaking = 0.0;
        if (surf_zone > 0.0) {
            const float depth = in.chart.z;
            const float phase = frac(c.sea.y / c.local.z + in.chart.w + noise.x * 1.6);
            const float relative = depth / breaking_depth(c);
            // Outside, the crest just breaking: foam on its face and a short trail. Inside, broken waves run in as
            // bores: whitewater behind each, and foam left on the water between them.
            const float breaking_zone = 1.0 - smoothstep(0.6, 1.1, relative);
            const float inner = 1.0 - smoothstep(0.25, 0.8, relative);
            const float trail = exp(-phase * lerp(9.0, 2.8, inner));
            const float face = smoothstep(0.93, 1.0, phase) * (1.0 - inner * 0.5);
            // Breaking comes and goes along the shore: sections spill, others only swell.
            const float sections = smoothstep(0.25, 0.65, ocean_noise(x1 / 85.0 * 8.0 + 3.7, 8u) * 0.7 +
                                                               ocean_noise(x1 / 85.0 * 32.0 + 9.1, 32u) * 0.3);
            breaking = breaking_zone * surf_zone * saturate(trail * 0.95 + face * 0.7 + 0.22 * inner) *
                       lerp(0.25, 1.0, sections) * min(c.look.y, 1.0);
        }
        // The swash sheet carries foam lace, most of it near the front.
        const float lace = swash * covered * (0.3 + 0.35 * exp(-max(front - ground_here, 0.0) * 8.0));
        const float coverage = saturate(max(max(breaking, front_foam), lace) * c.look.x);
        const float pattern = coverage > 0.004 || whitecaps > 0.004 ? foam_pattern(x1, footprint) : 0.0;
        // Bubbles and holes: foam is never flat white.
        const float grain = footprint < 0.2 && (coverage > 0.004 || whitecaps > 0.004) ? ocean_noise(x1 / 85.0 * 1024.0, 1024u) : 0.5;
        foam = saturate((pattern - (1.0 - coverage)) * 2.0) * (0.4 + 0.6 * coverage) * lerp(0.8, 1.0, grain);
        foam = max(foam, front_foam * 0.85 * smoothstep(0.25, 0.6, pattern));
        if (whitecaps > 0.004) {
            // A fresh cap is dense and white; as it ages it thins into lace and, in a strong wind, into streaks along
            // the wind, then goes.
            const float streaky = saturate(1.3 - 1.6 * whitecaps) * smoothstep(7.0, 15.0, c.local.w);
            const float shape = streaky > 0.0 ? lerp(pattern, foam_streaks(x1, c.local.x, footprint), streaky) : pattern;
            // Old foam stays visible as thin lace longer than its value says (it is a film, not a cap).
            const float age = sqrt(whitecaps);
            const float threshold = 0.95 - 0.8 * age;
            const float cap = smoothstep(threshold - 0.1, threshold + 0.1, shape) * (0.3 + 0.7 * whitecaps);
            foam = max(foam, cap * lerp(0.75, 1.0, grain));
        }
    }
    const float3 foam_light = 0.85 * (sky_down + sun_on_face / ocean_pi);

    const float3 water = glint + reflected * fresnel + inside * (1.0 - fresnel);
    float3 light = lerp(water, foam_light, foam);
    if (ground_here > -1e3) {
        // The waterline: the last centimeters of water fade into the ground behind them, so where the sea meets a
        // flat beach the drawn surface (its reflection most of all) never cuts the terrain's facets into a hard edge.
        const float3 fe = p - c.footpoint.xyz;
        const float surface_here =
            dot(fe, normalize(to_render(c, c.camera_direction.xyz))) + dot(fe, fe) / (2.0 * c.footpoint.w) - tide;
        const float3 sea = lerp(bottom * wet_dark, light, smoothstep(0.0, 0.12, surface_here - ground_here));
        // On the beach (the swash sheet, blended in by the vertices' factor so no triangle edge shows): water where
        // the sheet covers the sand; above it wet sand, darker and glossy with a thin film; dry sand as it is.
        const float3 wet_sand = bottom * lerp(1.0, wet_dark, wet) + reflected * (0.015 + 0.25 * fresnel) * wet * wet;
        const float3 beach = lerp(wet_sand, light, covered);
        light = lerp(sea, beach, smoothstep(0.0, 1.0, swash));
    }
    const float3 shown = (light * air.a + air.rgb) * exposure;

    OceanOut out;
    out.radiance = float4(min(shown, float3(fp16_max, fp16_max, fp16_max)), 1.0);
    const float2 ndc = in.previous.xy / in.previous.w;
    const float2 previous = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    out.motion = previous - (in.position.xy * c.viewport.zw - c.viewport.xy);
    out.visibility = uint2(forward_surface | (params.surface_id & 0x00FFFFFFu), 0u);
    return out;
}

// ---- the gate: is any water in view (VCH-195) ------------------------------------------------------------------------
// The waves' grids, the foam, the rings' vertices and the surface cost about 2 ms a frame wherever the mask has water
// within the rings' reach, seen or not (a meadow 30 km from the coast, behind hills). ocean_visible tests this frame's
// opaque depth: for each 2 x 2 block, the ray through its center against the shell the water can reach
// (the still level, the highest crests, the tides, the swash), up to the block's farthest depth, sampling the mask along
// the way.
// ocean_gate writes the passes' indirect arguments: the passes, or nothing. Conservative: a block counts what its
// farthest pixel lets through, and the mask is 1 wherever water reaches.

static const uint gate_dispatches = 13;                 ///< rows 0-3, columns 0-3, foam 0-3, vertices
static const uint gate_draw = 1 + 3 * gate_dispatches;  ///< the surface's indexed draw (5 uints)

float3 to_body(OceanConstants c, float3 v) {
    return float3(dot(v, c.render_from_body[0].xyz), dot(v, c.render_from_body[1].xyz),
                  dot(v, c.render_from_body[2].xyz));
}

/// Whether a ray from `origin` along unit `dir` meets water in the shell [radius - band, radius + band] around `center`
/// before `t_scene`. In the shell's own terms (the distance of closest approach), not |o|^2 - r^2: hundreds of
/// kilometers squared in float would lose the shell.
bool ray_meets_water(OceanConstants c, float3 origin, float3 dir, float t_scene, float3 center, float radius,
                     float band) {
    const float3 oc = origin - center;
    const float b = dot(oc, dir);
    const float closest = length(cross(oc, dir));
    const float top = radius + band;
    if (closest >= top) {
        return false;
    }
    const float half_chord = sqrt((top - closest) * (top + closest));
    const float t0 = max(-b - half_chord, 0.0);
    float t1 = -b + half_chord;
    const float bottom = radius - band;
    if (closest < bottom) {
        const float inner = sqrt((bottom - closest) * (bottom + closest));
        if (-b - inner >= 0.0) {
            t1 = min(t1, -b - inner);  // the ray stops at the deepest trough
        }
    }
    t1 = min(t1, t_scene);
    if (t1 < t0) {
        return false;
    }
    for (uint i = 0; i <= 8; ++i) {
        const float3 p = origin + dir * lerp(t0, t1, float(i) / 8.0) - center;
        if (water_at(c, to_body(c, normalize(p)))) {
            return true;
        }
    }
    return false;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void ocean_visible(uint3 id: SV_DispatchThreadID) {
    const OceanConstants c = params.constants[0];
    const Texture2D<float> depth_tex = params.opaque_depth;
    uint w, h;
    depth_tex.GetDimensions(w, h);
    const uint2 first = id.xy * 8u;
    if (first.x >= w || first.y >= h) {
        return;
    }
    const float radius = c.footpoint.w;
    const float3 center = c.footpoint.xyz - to_render(c, c.camera_direction.xyz) * radius;
    const float band = c.gate.x + c.sea.w;
    const float3 origin = c.camera_position.xyz;
    const float2 size = float2(float(w), float(h));
    // Each 2 x 2 block of the tile: the ray through its center, up to the farthest of its pixels and their right and
    // lower neighbors. Blocks keep the test near exact along silhouettes: a tile of 8 x 8 holding sky and a ridge sent
    // the ridge's rays to the sky's infinite depth and found the sea behind it.
    for (uint by = 0; by < 4; ++by) {
        for (uint bx = 0; bx < 4; ++bx) {
            const uint2 block = first + uint2(2 * bx, 2 * by);
            if (block.x >= w || block.y >= h) {
                continue;
            }
            float far_z = 1.0;  // reverse-Z
            for (uint y = 0; y < 3; ++y) {
                for (uint x = 0; x < 3; ++x) {
                    far_z = min(far_z, depth_tex.Load(int3(int2(min(block + uint2(x, y), uint2(w - 1, h - 1))), 0)));
                }
            }
            const float2 uv = (float2(block) + 1.0) / size;
            const float3 dir = normalize(unproject(c, uv, 1.0) - origin);
            const float t_scene = far_z > 1e-7 ? length(unproject(c, uv, far_z) - origin) : 1e30;
            if (ray_meets_water(c, origin, dir, t_scene, center, radius, band)) {
                params.gate[0] = 1u;  // any block: every writer stores the same value
                return;
            }
        }
    }
}

[shader("compute")]
[numthreads(1, 1, 1)]
void ocean_gate(uint3 id: SV_DispatchThreadID) {
    const OceanConstants c = params.constants[0];
    const uint open = (params.flags & ocean_gate_open) != 0u || params.gate[0] != 0u ? 1u : 0u;
    params.gate[0] = 0u;  // for the next frame's test
    const uint slots = c.counts.x;
    for (uint b = 0; b < band_count; ++b) {
        const uint count = slots > 0u ? (b < 2 ? slots : 1u) : 0u;
        const uint n = band_grid[b];
        const uint rows = 1 + 3 * b;
        params.gate[rows] = open * ((n + 63) / 64);
        params.gate[rows + 1] = band_side(b);
        params.gate[rows + 2] = open * count;
        const uint columns = 1 + 3 * (band_count + b);
        params.gate[columns] = open * (n / 8);
        params.gate[columns + 1] = n / 8;
        params.gate[columns + 2] = open * count;
        const uint foam = 1 + 3 * (2 * band_count + b);
        params.gate[foam] = open * (count > 0u ? n / 8 : 0u);
        params.gate[foam + 1] = n / 8;
        params.gate[foam + 2] = 1u;
    }
    const uint vertices = 1 + 3 * (3 * band_count);
    params.gate[vertices] = open * ((c.grid.x * c.grid.y + 63) / 64);
    params.gate[vertices + 1] = 1u;
    params.gate[vertices + 2] = 1u;
    params.gate[gate_draw] = (c.grid.x - 1) * c.grid.y * 6;  // the rings' indices (src/ocean.cpp)
    params.gate[gate_draw + 1] = open;                       // instances
    params.gate[gate_draw + 2] = 0u;
    params.gate[gate_draw + 3] = 0u;
    params.gate[gate_draw + 4] = 0u;
}
