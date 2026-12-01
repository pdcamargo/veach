// Volumetric clouds and the aurora (docs/specs/clouds/spec.md, VCH-186; render/src/clouds.cpp). After the owner's sky
// (docs/research/water-sky-weather-study.md §2, §5): formation fields for the clouds' outlines, eroded by 3D noise,
// with a height profile by kind and by depth inside the formation; a march at reduced resolution with jittered
// starts, temporally resolved; droplet phase, multiple scattering, powder, sky light occluded by the cloud above. On a
// sphere around the body's center at any scale, lit and seen through Veach's atmosphere (veach/atmosphere.slang).
//
//   cloud_noise_shape / _detail / _formation   the tileable noise volumes, baked once
//   cloud_shadow       the clouds' transmittance toward the main light on the tangent plane at the footpoint, and
//                      the diffuse light they let through (sky_lights.slang and ambient.slang read it)
//   cloud_march        the clouds, the cirrus sheet and the aurora along each ray at reduced resolution
//   cloud_resolve      temporal accumulation through reprojection by the clouds' distance and the wind
//   cloud_composite    the clouds into the scene's radiance at the internal resolution, after opaque shading and
//                      the forward surfaces that write depth (water), before the blended ones (particles) and
//                      temporal AA (ADR 0132): it also writes the clouds' motion and dims the backdrop's share
//   cloud_aurora_share after temporal AA and the backdrop: the aurora's light left out of metering and mesopic vision
//
// Positions: render space relative to the camera, meters. Noise coordinates: body-fixed meters, either wrapped (the
// camera's body-fixed position plus the drift, modulo the formation period, in double on the CPU: the periodic
// volumes keep full precision at any planet size) or absolute (float, for the non-periodic, large-scale fields).
// Its parameter layout matches render::CloudParams (clouds.cpp).

import veach.atmosphere;
import veach.ambient;
import veach.sky_lights;
import veach.bindless;

/// Mirrors render::CloudGpu (clouds.cpp): one structured-buffer element per frame.
struct CloudGpu {
    float4x4 inverse_view_projection;  ///< unjittered, camera-relative (the camera at the origin)
    float4x4 reprojection;             ///< camera-relative position now -> last frame's clip space
    float4 body_x;                     ///< rows of body-fixed from render space
    float4 body_y;
    float4 body_z;
    float4 wrapped;          ///< xyz: (camera + drift) body-fixed modulo the period (m); w: the formation period (m)
    float4 absolute;         ///< xyz: camera + drift, body-fixed (m); w: time (s)
    float4 camera_body;      ///< xyz: camera body-fixed without drift (m); w: its altitude above the ground (m)
    float4 center;           ///< xyz: the planet's center from the camera (render, m); w: its radius (m)
    float4 layer;            ///< x: lowest base, y: highest top (m), z: cirrus height (m), w: s_a
    float4 uniform_column;   ///< cover, kind, rain, ground (m above the radius) where no map reaches
    float4 uniform_heights;  ///< base, top (m); z: 1 = a cube map; w: 1 = a local map
    float4 overrides;        ///< cover, kind, rain (< 0: the weather's); w: coverage bias
    float4 overrides2;       ///< base, thickness (< 0: the weather's); z: evolution; w: quality
    float4 look;             ///< x: density, y: cirrus, z: shadow strength, w: 1 = shadows
    float4 wind;             ///< xyz: body-fixed wind at cloud height (m/s); w: its speed
    float4 light_dir;        ///< xyz: the main light (render space); w: 1 = there is one
    float4 light_color;      ///< xyz: its illuminance at the top of the air (lux); w: its index in the SkyFrame
    float4 light2_dir;       ///< a second light (the moon by day, the sun at dusk), w: 1 = there is one
    float4 light2_color;
    float4 local_center;     ///< xyz: body-fixed direction of the local map's center; w: its side (m)
    float4 local_e1;         ///< w: the local map's focus (render::cloud_square_warp)
    float4 local_e2;
    float4 aurora_pole;      ///< xyz: body-fixed north magnetic pole; w: intensity
    float4 aurora;           ///< x: activity, y: oval latitude (rad), z: speed, w: unused
    float4 aurora_green;
    float4 aurora_red;
    float4 shadow_center;    ///< xyz: the shadow map's center from the camera (render, m); w: its near level's side (m)
    float4 shadow_u;         ///< w: its far level's side (m)
    float4 shadow_v;
    float4 evolve;           ///< x: the formations' crossfade (0..1), y: boil (m, wrapped), z: exposure, w: 1 = auto
    float4 far_layer;        ///< x: camera height where the 2D layer starts, y: where it is all, z: pixel angle;
                             ///< w: simulated seconds since the last frame (the wind's motion vectors)
    float4 structure;        ///< the cover's octaves: x: the finest's period (m), y: the ratio, z: how many; w: radius
    /// Forced regions (render::CloudForcing), three each: (cover, kind, rain, weight), (base, top above the ground,
    /// radius, edge; m), (center body-fixed, 0).
    float4 forced[12];
    uint4 size;              ///< march width, height; full width, height
    uint4 info;              ///< x: frame, y: 1 = history valid, z: flags, w: downscale
    uint4 counts;            ///< x: forced regions
    float4 jitter;           ///< xy: this frame's sub-pixel offset in composite pixels (+y down, ADR 0130)
};

struct CloudParams {
    DescriptorHandle<StructuredBuffer<CloudGpu>> cloud;
    DescriptorHandle<StructuredBuffer<SkyFrame>> sky;
    DescriptorHandle<StructuredBuffer<float4>> exposure_state;
    DescriptorHandle<Texture3D<float4>> shape;
    DescriptorHandle<Texture3D<float4>> detail;
    DescriptorHandle<Texture3D<float4>> formation;
    DescriptorHandle<TextureCube<float4>> cube_weather;
    DescriptorHandle<TextureCube<float4>> cube_heights;
    DescriptorHandle<Texture2D<float4>> local_weather;
    DescriptorHandle<Texture2D<float4>> local_heights;
    DescriptorHandle<Texture2D<float>> depth;
    DescriptorHandle<Texture2D<float4>> march;
    /// x: the clouds' distance (m), y: the aurora's luminance, z: where the march stopped (m: the scene's depth)
    DescriptorHandle<Texture2D<float4>> distance;
    DescriptorHandle<Texture2D<float4>> history;
    DescriptorHandle<Texture2D<float4>> history_distance;
    DescriptorHandle<RWTexture2D<float4>> out_color;
    DescriptorHandle<RWTexture2D<float4>> out_distance;
    DescriptorHandle<RWTexture3D<float4>> out_volume;
    DescriptorHandle<RWTexture2D<float2>> out_motion;  ///< the composite: the scene's motion vectors (sky pixels)
    DescriptorHandle<SamplerState> repeat;
    DescriptorHandle<SamplerState> clamp;
    uint2 pad;
    uint4 extent;  ///< the kernel's grid (and for the bakes, the volume's size)
};
[[vk::push_constant]] ConstantBuffer<CloudParams> params;

static const float cloud_pi = 3.14159265358979;
static const float sky_distance = 1.0e8;
static const uint flag_debug_weather = 1u;
static const uint flag_debug_cover = 2u;

// ---- small helpers -------------------------------------------------------------------------------------------------

float remap(float v, float lo, float hi, float new_lo, float new_hi) {
    return new_lo + (v - lo) / (hi - lo) * (new_hi - new_lo);
}

float remap01(float v, float lo, float hi) {
    return saturate((v - lo) / (hi - lo));
}

uint3 pcg3d(uint3 v) {  // Jarzynski and Olano 2020
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

float3 hash3(uint3 p) {
    return float3(pcg3d(p) >> 8u) / 16777216.0;
}

float3 to_body(CloudGpu c, float3 v) {
    return float3(dot(c.body_x.xyz, v), dot(c.body_y.xyz, v), dot(c.body_z.xyz, v));
}

float3 from_body(CloudGpu c, float3 v) {
    return c.body_x.xyz * v.x + c.body_y.xyz * v.y + c.body_z.xyz * v.z;
}

float henyey_greenstein(float cos_theta, float g) {
    const float g2 = g * g;
    return (1.0 - g2) / (4.0 * cloud_pi * pow(max(1.0 + g2 - 2.0 * g * cos_theta, 1e-6), 1.5));
}

/// Mie scattering by cloud droplets of 15 µm (Jendersie and d'Eon 2023: HG and Draine), as the owner's droplet_phase.
float cloud_phase(float cos_theta) {
    const float g_hg = 0.9926;
    const float g_d = 0.5795;
    const float alpha = 25.05;
    const float w = 0.4928;
    const float hg = henyey_greenstein(cos_theta, g_hg);
    const float draine = henyey_greenstein(cos_theta, g_d) * (1.0 + alpha * cos_theta * cos_theta) /
                         (1.0 + alpha * (1.0 + 2.0 * g_d * g_d) / 3.0);
    return lerp(hg, draine, w);
}

/// A ray from `origin` (relative to a sphere's center) along unit `d` against the sphere of radius r0 + h, given the
/// origin's height h0 above r0: (near, far), or (-1, -1) when it misses. Stable at planetary radii.
float2 shell(float3 origin, float3 d, float r0, float h0, float h) {
    const float b = dot(origin, d);
    const float c = (h0 - h) * (h0 + h + 2.0 * r0);
    const float disc = b * b - c;
    if (disc < 0.0) {
        return float2(-1.0, -1.0);
    }
    const float s = sqrt(disc);
    const float q = -b - (b >= 0.0 ? s : -s);
    const float t1 = q;
    const float t2 = abs(q) > 1e-20 ? c / q : 0.0;
    return float2(min(t1, t2), max(t1, t2));
}

// ---- the weather the clouds read -----------------------------------------------------------------------------------

struct Column {
    float cover;
    float kind;
    float rain;
    float ground;  ///< the ground under the column, above the radius (m)
    float base;
    float top;
    float3 flow;  ///< body-fixed, unit-sphere lengths: where the column's texture comes from (the systems' swirl)
};

/// The weather maps' flow axes at body-fixed unit `u` (render::cloud_map_axes).
void map_axes(float3 u, out float3 east, out float3 north) {
    const float3 e = cross(float3(0.0, 1.0, 0.0), u);
    const float l = length(e);
    east = l > 1e-4 ? e / l : float3(1.0, 0.0, 0.0);
    north = cross(u, east);
}

/// The weather over the column through body-fixed unit direction `dir`: the local map near the camera, the cube map
/// elsewhere, the uniform weather where neither reaches; then the creator's overrides.
Column column_at(CloudGpu c, float3 dir) {
    float4 w = c.uniform_column;
    float4 h = float4(c.uniform_heights.xy, 0.0, 0.0);
    if (c.uniform_heights.z > 0.5) {
        w = params.cube_weather.SampleLevel(params.clamp, dir, 0.0);
        h = params.cube_heights.SampleLevel(params.clamp, dir, 0.0);
    }
    if (c.uniform_heights.w > 0.5) {
        const float3 n = c.local_center.xyz;
        const float along = dot(dir, n);
        if (along > 0.5) {
            const float2 g = float2(dot(dir, c.local_e1.xyz), dot(dir, c.local_e2.xyz)) / along;
            // The texels crowd toward the center (render::cloud_square_warp).
            const float2 x = g * (2.0 * c.center.w / c.local_center.w);
            const float focus = c.local_e1.w;
            const float2 uv = 0.5 + 0.5 * x * (1.0 + focus) / (1.0 + focus * abs(x));
            const float edge = max(abs(uv.x - 0.5), abs(uv.y - 0.5));
            if (edge < 0.5) {
                const float k = 1.0 - smoothstep(0.38, 0.5, edge);
                w = lerp(w, params.local_weather.SampleLevel(params.clamp, uv, 0.0), k);
                h = lerp(h, params.local_heights.SampleLevel(params.clamp, uv, 0.0), k);
            }
        }
    }
    // Forced regions over the maps' weather, toward their rims and by their weights.
    [loop]
    for (uint k = 0; k < c.counts.x; ++k) {
        const float4 f = c.forced[3 * k];
        const float4 fh = c.forced[3 * k + 1];
        float weight = f.w;
        if (fh.z > 0.0) {
            const float away = acos(clamp(dot(dir, c.forced[3 * k + 2].xyz), -1.0, 1.0)) * c.center.w;
            weight *= 1.0 - smoothstep(fh.z - max(fh.w, 1.0), fh.z, away);
        }
        if (weight > 0.0) {
            // A clear forced sky keeps the natural heights (nothing to draw there, the shell stays put).
            const float keep = f.x > 0.02 ? 0.0 : 1.0;
            w.xyz = lerp(w.xyz, f.xyz, weight);
            h.xy = lerp(h.xy, lerp(w.w + fh.xy, h.xy, keep), weight);
        }
    }
    Column col;
    col.cover = c.overrides.x >= 0.0 ? c.overrides.x : saturate(w.x + c.overrides.w);
    col.kind = c.overrides.y >= 0.0 ? c.overrides.y : w.y;
    col.rain = c.overrides.z >= 0.0 ? c.overrides.z : w.z;
    col.ground = w.w;
    col.base = c.overrides2.x >= 0.0 ? c.overrides2.x : h.x;
    col.top = c.overrides2.y >= 0.0 ? col.base + c.overrides2.y : max(h.y, col.base + 200.0 * c.layer.w);
    float3 east;
    float3 north;
    map_axes(dir, east, north);
    col.flow = east * h.z + north * h.w;
    return col;
}

// ---- the cloud field (the owner's formation model, on a sphere, at the scale s_a) ----------------------------------

struct Point {
    float3 q;      ///< wrapped body-fixed coordinates (periodic volumes)
    float3 a;      ///< absolute body-fixed coordinates (large-scale fields)
    float3 up;     ///< body-fixed unit up
    float alt;     ///< above the ground (m)
};

Point point_at(CloudGpu c, float3 p) {
    Point o;
    const float3 offset = to_body(c, p);
    o.q = c.wrapped.xyz + offset;
    o.a = c.absolute.xyz + offset;
    const float3 r = c.camera_body.xyz + offset;
    o.up = normalize(r);
    // Height without cancellation: |r|^2 - R^2 = h0 (2R + h0) + 2 (r0 . x) + x^2, x the offset from the camera.
    const float R = c.center.w;
    const float h0 = c.camera_body.w;
    const float3 r0 = c.camera_body.xyz;
    const float num = h0 * (2.0 * R + h0) + 2.0 * dot(r0, offset) + dot(offset, offset);
    o.alt = num / (length(r) + R);
    return o;
}

/// The formation field at a column (0..1): two fields crossfaded over time so the sky never repeats, read in the
/// wrapped coordinates (period F).
float formation_at(CloudGpu c, float3 q_col) {
    const float3 uv = q_col / c.wrapped.w;
    const float4 f = params.formation.SampleLevel(params.repeat, uv, 0.0);
    const float4 g = params.formation.SampleLevel(params.repeat, uv + float3(0.37, 0.61, 0.23), 0.0);
    return lerp(f.r, g.g, c.evolve.x);
}

/// The formations at a column (as formation_at) seen through a pixel `footprint` m wide: their mips give the mean over
/// it, so cumulus fields read as fine texture while a pixel resolves their clusters and as a share of the area beyond.
float formation_filtered(CloudGpu c, float3 q_col, float footprint) {
    const float texel = c.wrapped.w / 128.0;
    const float lod = clamp(log2(max(footprint, 1e-3) / texel), 0.0, 5.0);
    const float3 uv = q_col / c.wrapped.w;
    const float4 f = params.formation.SampleLevel(params.repeat, uv, lod);
    const float4 g = params.formation.SampleLevel(params.repeat, uv + float3(0.37, 0.61, 0.23), lod);
    return lerp(f.r, g.g, c.evolve.x);
}

/// Smooth value noise in 3D from hashes: aperiodic, for the fields larger than the volumes' period (a tiled field
/// shows its lattice from orbit).
float value3(float3 p, uint salt) {
    const float3 i = floor(p);
    const float3 f = p - i;
    const float3 u = f * f * (3.0 - 2.0 * f);
    const int3 k = int3(i);
    float corners[8];
    [unroll]
    for (uint n = 0; n < 8; ++n) {
        const int3 o = int3(int(n & 1u), int((n >> 1) & 1u), int((n >> 2) & 1u));
        corners[n] = hash3(uint3(k + o) + uint3(salt, salt * 3u, salt * 7u)).x;
    }
    return lerp(lerp(lerp(corners[0], corners[1], u.x), lerp(corners[2], corners[3], u.x), u.y),
                lerp(lerp(corners[4], corners[5], u.x), lerp(corners[6], corners[7], u.x), u.y), u.z);
}

/// Turns the octaves of the cover's structure against each other, so no axis lines up across scales.
static const float3x3 octave_turn = float3x3(0.00, 0.80, 0.60, -0.80, 0.36, -0.48, -0.60, -0.48, 0.64);

/// The cover's structure (about -0.5..0.5, 0 on average) at absolute body-fixed `a` (m), its texture wound by the
/// column's flow: octaves of a smooth tileable field at incommensurate, turned scales from the formations' period up to
/// a fifth of the body's radius, so fields, gaps, bands and clusters show at every scale from orbit down to a cloud
/// field without a repeating lattice. Octaves smaller than about `footprint` (m) give way to their mean, and
/// `residual` returns the share of the field's variation they held (a far pixel's edge softness).
float structure_at(CloudGpu c, float3 a, float3 flow, float footprint, out float residual) {
    float3 p = a + flow * c.structure.w;
    float period = c.structure.x;
    const uint count = uint(c.structure.z);
    float sum = 0.0;
    float total = 0.0;
    residual = 0.0;
    float amplitude = 0.42;
    [loop]
    for (uint k = 0; k < count; ++k) {
        // The field's features are about a quarter of its period: they fade as a pixel covers them.
        const float keep = 1.0 - smoothstep(period * 0.03, period * 0.12, footprint);
        if (keep > 0.0) {
            const float v = params.formation.SampleLevel(params.repeat, p / period + float(k) * 0.31, 0.0).b;
            sum += (v - 0.5) * amplitude * keep;
        }
        residual += amplitude * (1.0 - keep);
        total += amplitude;
        p = mul(octave_turn, p);
        period *= c.structure.y;
        amplitude /= 0.7;
    }
    residual /= max(total, 1e-6);
    return sum / max(total, 1e-6) * 2.2;
}

/// The coverage of a column after its structure: clusters and gaps at broken cover, a closed deck at high cover,
/// nothing at none. `footprint` (m) as structure_at's.
float structured_cover(CloudGpu c, Point pt, Column col, float footprint, out float residual, out float m) {
    residual = 0.0;
    m = 0.0;
    if (col.cover <= 0.001) {
        return 0.0;
    }
    m = structure_at(c, pt.a, col.flow, footprint, residual);
    // Raining columns stay closed: rain falls only from cloud that is drawn.
    const float raining = col.cover * smoothstep(0.05, 0.4, col.rain);
    // Bounded by the cover's own distance from clear and from closed, so clear sky stays clear and a deck stays a deck,
    // and the cover's mean holds.
    const float swing = clamp(m * 3.0, -1.0, 1.0) * min(col.cover, 1.0 - col.cover);
    return max(saturate(col.cover + swing), raining);
}

/// The cover the volumetric clouds threshold their formations by: the structure at full resolution, at a little more
/// than half its swing (the formations add their own clusters and gaps).
float local_cover(CloudGpu c, Point pt, Column col) {
    float residual;
    float m;
    const float s = structured_cover(c, pt, col, 0.0, residual, m);
    return lerp(col.cover, s, 0.6);
}

/// The height of a column's top above the base, by kind and by how deep inside its formation the column is (edges
/// shallow, interiors domed; stratocumulus thin and wide, congestus towers).
float profile_top(float strength, float kind, float depth, float hs) {
    const float s = saturate(strength);
    const float stratus = min(depth, 700.0 * hs) * (0.3 + 0.7 * sqrt(s));
    const float cumulus = min(depth, 4000.0 * hs) * (0.08 + 0.92 * pow(s, 0.75));
    // Cumulonimbus: the strong cells reach the top of the layer (the tropopause), the weak ones stay congestus.
    const float tower = depth * (0.1 + 0.9 * smoothstep(0.03, 0.45, s));
    const float flat = 1.0 - smoothstep(0.15, 0.4, kind);
    const float towering = smoothstep(0.6, 0.9, kind);
    return lerp(lerp(cumulus, stratus, flat), tower, towering);
}

/// Cloud density (x, about 0..2) at a point and its height share in its cloud (y), with `detail` 0..1 for the
/// erosion noise (0 is cheap: two reads), seen through a pixel `footprint` m wide: the formations and the erosion are
/// filtered to it, so far clouds never alias into speckle, and past the formations' clusters the column holds its
/// cover's share of cloud (what the 2D layer shows from farther).
float2 cloud_shapes(CloudGpu c, Point pt, Column col, float detail, float footprint) {
    const float hs = c.layer.w;
    const float cover = local_cover(c, pt, col);
    if (cover < 0.01) {
        return float2(0.0, 0.0);
    }
    const float above_base = pt.alt - col.base;
    const float depth = col.top - col.base;
    // Raining bases hang lower and break up.
    const float sag = 350.0 * hs * col.rain;
    if (above_base < -sag - 150.0 * hs || above_base > depth) {
        return float2(0.0, 0.0);
    }
    // Wind shear: tops lean downwind.
    const float3 wind_dir = c.wind.w > 0.1 ? c.wind.xyz / c.wind.w : float3(0.0, 0.0, 0.0);
    const float lean = 0.15 * saturate(c.wind.w / 10.0);
    // Cumulonimbus cells are several times wider than fair-weather cumulus.
    const float widen = 1.0 + 1.6 * smoothstep(0.6, 0.95, col.kind);
    const float3 q_col = (pt.q - pt.up * pt.alt - wind_dir * (max(above_base, 0.0) * lean)) / widen;
    const float formation = formation_filtered(c, q_col, footprint / widen);
    const float lod = max(log2(max(footprint, 1e-3) / (c.wrapped.w / 128.0)), 0.0);
    const float unresolved = smoothstep(0.5, 3.5, lod);
    const float threshold = lerp(0.66, 0.14, cover);
    float strength = (formation - threshold) / max(1.0 - threshold, 0.1);
    strength = lerp(strength, 0.2 + 0.5 * cover, unresolved);
    // Cumulonimbus anvils: near the top of the layer the towers' tops spread out and stream downwind, wider than the
    // towers under them (their cells blurred wide), thinning at their edges.
    const float hf = above_base / max(depth, 1.0);
    const float anvil_band = smoothstep(0.88, 0.97, col.kind) * smoothstep(0.74, 0.86, hf) * (1.0 - smoothstep(0.94, 1.0, hf));
    if (strength < -0.15 - 0.1 * lod && anvil_band <= 0.0) {
        return float2(0.0, 0.0);
    }
    // One read of 3D noise erodes the outline differently at every height: shapes, not extrusions of a 2D map. It
    // fades where a pixel covers its cells (an eighth of the formations' period).
    const float3 q = pt.q + pt.up * c.evolve.y;
    const float erode = 1.0 - smoothstep(0.02, 0.12, footprint * 8.0 / c.wrapped.w);
    float4 shape = float4(1.0, 0.5, 0.5, 0.5);
    if (erode > 0.0) {
        shape = lerp(shape, params.shape.SampleLevel(params.repeat, q * (8.0 / c.wrapped.w), 0.0), erode);
    }
    float anvil = 0.0;
    if (anvil_band > 0.0) {
        const float3 q_anvil = q_col - wind_dir * (max(above_base - 0.74 * depth, 0.0) * 1.5);
        const float wide = formation_filtered(c, q_anvil, max(footprint, c.wrapped.w / 10.0));
        // Over a raining storm the anvils merge into one shield: seen from above a thunderstorm is a bright, lumpy,
        // spreading top, not towers ringed around a gap down to the rain deck.
        const float shield = smoothstep(0.35, 0.75, col.rain) * smoothstep(0.85, 0.95, col.kind);
        const float reach = max(smoothstep(threshold + 0.02, threshold + 0.12, wide), shield);
        anvil = anvil_band * reach * saturate((shape.r - 0.35) * 2.5 + (shape.g - 0.5)) * 1.5;
        // Far away the erosion noise is gone: the anvil's top keeps a texture of its own, a few km across (times
        // s_a), so a storm seen from above is a lumpy shield, not a smooth disc.
        const float lumps = formation_filtered(c, q_anvil * 3.1, footprint);
        anvil *= 0.45 + 1.1 * lumps;
    }
    strength -= (1.0 - shape.r) * 0.32 * (1.0 - saturate(strength * 0.8)) + (0.5 - shape.g) * 0.1;
    // A blurred outline: the threshold softens with the formations' mip.
    const float edge = 0.22 + 0.15 * lod;
    if (strength <= -0.5 * edge * saturate(lod)) {
        return float2(anvil, hf);
    }
    // Far away the formations blur toward their mean: the tops follow the cover instead, so a far column holds a slab
    // as thick as a field of its clouds would be (coarse steps never skip it).
    // Towers stay towers far away: unresolved, a cumulonimbus field's tops follow the formations a few times wider than
    // a cumulus cell (their mips still vary there), so its towers and overshooting tops stand above the anvils instead
    // of one plateau as high as the layer.
    const float clumps = formation_filtered(c, q_col * 0.35, footprint);
    const float far_strength = lerp(0.25 + 0.45 * cover, saturate((clumps - threshold) / max(1.0 - threshold, 0.1) * 1.6),
                                    smoothstep(0.6, 0.9, col.kind));
    const float top_strength = lerp(max(strength, 0.02), far_strength, smoothstep(1.0, 3.5, lod));
    const float top = profile_top(top_strength, col.kind, depth, hs) * (0.8 + 0.4 * shape.g);
    // Flat bases at the condensation level; the rims curl up a little. A closed deck's base undulates with the
    // formations under it.
    float lift = 90.0 * hs * (1.0 - smoothstep(0.0, 0.3, strength));
    lift += 400.0 * hs * (0.55 - formation) * smoothstep(0.7, 0.95, cover);
    if (sag > 0.0) {
        const float4 pouches =
            params.shape.SampleLevel(params.repeat, q * float3(3.0, 1.5, 3.0) * (8.0 / c.wrapped.w), 0.0);
        lift -= sag * smoothstep(0.45, 0.8, pouches.r) * smoothstep(0.2, 0.6, strength);
        lift += sag * 0.35 * (pouches.b - 0.5);
    }
    if (above_base < lift || above_base > top) {
        return float2(anvil, hf);
    }
    const float h = saturate(above_base / max(top, 1.0));
    // A field of clouds too far to resolve has tops at many heights: its slab thins toward the top rather than
    // ending at one (seen edge-on at the horizon, one height drew a hard line along the limb).
    const float soft_top = lerp(0.2, 0.8, unresolved);
    float d = smoothstep(lift, lift + 30.0 * hs, above_base) * smoothstep(0.0, max(top * soft_top, 40.0 * hs), top - above_base) *
              smoothstep(-0.5 * edge * saturate(lod), edge, strength);
    d *= lerp(1.0, cover, unresolved);
    if (detail > 0.0) {
        // Billows on top, wisps at the base. The shape's own octaves swirl the detail so billows are not on a grid.
        const float3 swirl = (shape.gba - 0.5) * 0.35;
        const float3 dn = params.detail.SampleLevel(params.repeat, q * (64.0 / c.wrapped.w) + swirl, 0.0).rgb;
        // A finer octave close by: crisp cauliflower billows, frayed wisps.
        const float fine = params.detail.SampleLevel(params.repeat, q * (173.0 / c.wrapped.w) + swirl * 1.7, 0.0).g;
        const float fbm = dn.r * 0.5 + dn.g * 0.25 + dn.b * 0.1 + fine * 0.15 * detail;
        const float m = lerp(fbm, 1.0 - fbm, saturate(h * 3.0));
        d = remap(d, m * 0.85 * detail, 1.0, 0.0, 1.0);
    }
    const float density = max(saturate(d * 3.0) * (1.0 + col.rain), anvil);
    return float2(density, max(h, anvil > 0.0 ? hf : 0.0));
}

/// How closed the sky under a raining column is (0..1): from 0.3 mm/h of rain (col.rain 0.095), overcast from 3 mm/h
/// (0.63), as space::cloud_drawn_cover.
float rain_closure(Column col) {
    return smoothstep(0.095, 0.63, col.rain);
}

/// The deck under raining clouds (density, about 0..2): closed where it rains hard, from the (sagging) base up through
/// the lower third of the column, its underside textured by the formations, so the sky over hard rain is a dark, closed
/// base while the towers above it keep their own cover: cumulonimbus and their anvils over a nimbostratus deck seen
/// from above, not one flat slab.
float rain_deck(CloudGpu c, Point pt, Column col, float footprint) {
    const float wet = rain_closure(col);
    if (wet <= 0.0) {
        return 0.0;
    }
    const float hs = c.layer.w;
    const float depth = max(col.top - col.base, 1.0);
    const float above_base = pt.alt - col.base + 250.0 * hs * col.rain;
    const float roof = lerp(0.18, 0.33, col.kind) * depth;
    // The underside (VCH-202): under a storm, pouches hanging from the base (mammatus) and thick and thin patches, so a
    // storm's base is structured, not an even grey. Faded with the pixel's footprint against their size.
    const float storm = wet * smoothstep(0.55, 0.85, col.kind);
    const float under_detail = 1.0 - smoothstep(0.15, 0.6, footprint * 16.0 / c.wrapped.w);
    float hang = 0.0;
    const float3 q_col = pt.q - pt.up * pt.alt;
    if (storm > 0.0 && under_detail > 0.0 && above_base < 0.0 && above_base > -500.0 * hs) {
        // Round lobes a sixteenth of the formations' period wide: the shape noise's billows, sharpened.
        const float4 lobes = params.shape.SampleLevel(params.repeat, q_col * (16.0 / c.wrapped.w), 0.0);
        const float pouch = smoothstep(0.45, 0.85, lobes.r * 0.8 + lobes.g * 0.4);
        hang = 140.0 * hs * pouch * storm * under_detail;
    }
    if (above_base < -hang || above_base > roof) {
        return 0.0;
    }
    const float texture = formation_filtered(c, q_col * 1.7, footprint);
    const float top = roof * (0.55 + 0.45 * texture);
    // Thick and thin patches across the deck: light comes through the thin ones, so the base reads in bands and
    // patches of grey, as a real storm's.
    const float patches = lerp(1.0, 0.45 + 1.1 * formation_filtered(c, q_col * 0.6 + 0.37, footprint), storm);
    return wet * smoothstep(-hang, -hang + 40.0 * hs, above_base) *
           smoothstep(0.0, max(0.3 * top, 30.0 * hs), top - above_base) * (1.1 + 0.6 * texture) * patches;
}

/// Cloud density (x, about 0..2) at a point and its height share in its cloud (y): the shapes (cloud_shapes) and, where
/// it rains, the deck under them (rain_deck).
float2 cloud_density(CloudGpu c, Point pt, Column col, float detail, float footprint) {
    float2 f = cloud_shapes(c, pt, col, detail, footprint);
    const float deck = rain_deck(c, pt, col, footprint);
    if (deck > f.x) {
        f = float2(deck, saturate((pt.alt - col.base) / max(col.top - col.base, 1.0)));
    }
    return f;
}

/// Extinction per meter at density 1: 0.05 /m at s_a = 1 (the owner's), times 1/s_a so a cloud's optical depth is
/// the same at every scale.
float cloud_extinction(CloudGpu c) {
    return 0.05 * c.look.x / max(c.layer.w, 1e-3);
}

/// Optical depth toward the light from `p` (render, camera-relative): the whole way (x) and the first two steps (y:
/// how deep the point lies under the sunward surface, for powder).
float2 light_depths(CloudGpu c, float3 p, float3 l, float offset, float detail, float footprint) {
    float tau = 0.0;
    float near = 0.0;
    float stride = max(30.0 * c.layer.w, (c.layer.y - c.layer.x) / 100.0);
    float t = stride * (offset - 0.5);
    [loop]
    for (uint i = 0; i < 8; ++i) {
        const float3 q = p + l * (t + stride * 0.5);
        const Point pt = point_at(c, q);
        if (pt.alt > c.layer.y) {
            break;
        }
        tau += cloud_density(c, pt, column_at(c, pt.up), i < 2 ? detail : 0.0, footprint).x * stride;
        if (i == 1) {
            near = tau;
        }
        t += stride;
        stride *= 1.7;
    }
    const float3 far = p + l * (t + stride);
    const Point pf = point_at(c, far);
    if (pf.alt < c.layer.y) {
        tau += cloud_density(c, pf, column_at(c, pf.up), 0.0, footprint).x * stride;
    }
    return float2(tau, near) * cloud_extinction(c);
}

// ---- light at a point ------------------------------------------------------------------------------------------------

/// The illuminance of a light (`color` at the top of the air, toward `l`) reaching `p` (render, camera-relative):
/// through the air and past the planet's limb.
float3 light_at(SkyFrame s, CloudGpu c, float3 p, float3 l, float3 color) {
    if (s.planet == 0 && s.mode != sky_physical) {
        return color;
    }
    const float3 km = s.origin.xyz + p * 0.001;
    const float bottom = min(s.atmosphere.planet.x, length(km) * 0.999999);
    return color * sky_air_toward(s, km, l) * sky_disk_past(km, l, 0.004625, float4(0.0, 0.0, 0.0, bottom));
}

/// The sky's light around a point (render, camera-relative): from above (x) and from below (the ground's), per
/// unit radiance, as the ambient table gives them (the open sky, without the clouds' dimming).
void sky_light(SkyFrame s, float3 p, out float3 above, out float3 below, out float3 side) {
    above = float3(0.0, 0.0, 0.0);
    below = float3(0.0, 0.0, 0.0);
    side = float3(0.0, 0.0, 0.0);
    if (s.mode != sky_physical) {
        above = s.mode == sky_constant ? s.constant.xyz : above;
        below = above * 0.3;
        side = above;
        return;
    }
    for (uint i = 0; i < s.sun_count; ++i) {
        const AmbientSun sun = ambient_sun(s, p, float3(0.0, 0.0, 0.0), i, false);
        above += sun.color * ambient_sun_eval(sun, sun.up, ambient_cosine_lobe);
        below += sun.color * ambient_sun_eval(sun, -sun.up, ambient_cosine_lobe);
        side += sun.color * ambient_sun_eval(sun, normalize(sun.up * 0.15 + sun.b), ambient_cosine_lobe);
    }
}

// ---- the aurora ----------------------------------------------------------------------------------------------------

/// Value noise in 2D from hashes (aperiodic).
float value2(float2 p, uint salt) {
    const float2 i = floor(p);
    const float2 f = p - i;
    const float2 u = f * f * (3.0 - 2.0 * f);
    const int2 k = int2(i);
    const float a = hash3(uint3(uint2(k), salt)).x;
    const float b = hash3(uint3(uint2(k + int2(1, 0)), salt)).x;
    const float cc = hash3(uint3(uint2(k + int2(0, 1)), salt)).x;
    const float d = hash3(uint3(uint2(k + int2(1, 1)), salt)).x;
    return lerp(lerp(a, b, u.x), lerp(cc, d, u.x), u.y);
}

/// The aurora's emission (nits per meter) at body-fixed unit direction `up`, `alt` m above the ground: thin curtains
/// folded along the ovals (S-bends, kinks and curls at three scales, drifting), brighter in patches, combed into
/// vertical rays; a sharp, ragged lower edge near 100 km with a pink fringe, green above it, red high up.
float3 aurora_emission(CloudGpu c, float3 up, float alt) {
    const float hs = c.layer.w;
    const float km = alt / (1000.0 * hs);  // physical km
    if (km < 85.0 || km > 320.0) {
        return float3(0.0, 0.0, 0.0);
    }
    const float3 pole = c.aurora_pole.xyz;
    const float sin_lat = dot(up, pole);
    const float lat = asin(clamp(abs(sin_lat), 0.0, 1.0));
    // Magnetic longitude around the pole.
    const float3 ex = normalize(abs(pole.y) < 0.9 ? cross(pole, float3(0.0, 1.0, 0.0)) : cross(pole, float3(1.0, 0.0, 0.0)));
    const float3 ey = cross(pole, ex);
    const float lon = atan2(dot(up, ey), dot(up, ex));
    const float activity = c.aurora.x;
    const float t = c.absolute.w * c.aurora.z;
    // The oval moves equatorward and widens with activity.
    const float oval = c.aurora.y - activity * 0.12;
    const float width = 0.03 + 0.06 * activity;
    if (abs(lat - oval) > width * 2.0 + 0.12) {
        return float3(0.0, 0.0, 0.0);
    }
    const float salt = sin_lat > 0.0 ? 0.0 : 37.0;
    float curtains = 0.0;
    float bottom_shift = 0.0;
    [unroll]
    for (uint k = 0; k < 4; ++k) {
        const float fk = float(k);
        // Folds at three scales: wide S-bends, kinks, small curls; each sheet drifts at its own pace.
        const float fold = (value2(float2(lon * 5.0 + t * 0.006 * (fk + 1.0), fk * 7.1 + salt), 5u + k) - 0.5) * 0.09 +
                           (value2(float2(lon * 21.0 - t * 0.02, fk * 3.3 + salt), 11u + k) - 0.5) * 0.025 +
                           (value2(float2(lon * 83.0 + t * 0.05, fk * 1.7 + salt), 41u + k) - 0.5) * 0.007;
        const float centre = oval + (fk / 3.0 - 0.5) * width * 1.6 + fold;
        // A sheet a few km thick (in latitude), brighter on its poleward face.
        const float thin = 0.0018 + 0.0012 * fk;
        const float x = (lat - centre) / thin;
        const float sheet = exp(-x * x) * (1.0 + 0.4 * saturate(x));
        // Patches along it: some sheets glow over a few hundred km, then fade.
        const float patch = smoothstep(0.3, 0.75, value2(float2(lon * 3.5 + t * 0.004, fk * 13.0 + salt), 17u + k));
        curtains += sheet * patch * (1.0 - 0.18 * fk);
        bottom_shift += sheet * patch * fold;
    }
    // Rays: vertical striations along the curtains, flickering slowly.
    const float r1 = value2(float2(lon * 900.0, t * 0.4), 23u);
    const float r2 = value2(float2(lon * 260.0, t * 0.15), 29u);
    const float rays = 0.25 + 0.75 * saturate(r1 * r2 * 2.2);
    // The lower edge is sharp near 100 km and ragged; green fades over tens of km, red lives above 200 km.
    const float ragged = (value2(float2(lon * 60.0, t * 0.1), 31u) - 0.5) * 6.0 + bottom_shift * 60.0;
    const float bottom = 97.0 + 10.0 * (1.0 - activity) + ragged;
    const float green = smoothstep(bottom - 3.0, bottom + 1.5, km) * exp(-max(km - bottom, 0.0) / 32.0);
    const float red = smoothstep(160.0, 240.0, km) * exp(-max(km - 240.0, 0.0) / 60.0) * (0.04 + 0.14 * activity);
    const float pink = smoothstep(bottom - 6.0, bottom - 1.0, km) * (1.0 - smoothstep(bottom - 1.0, bottom + 4.0, km));
    const float3 color = c.aurora_green.xyz * green + c.aurora_red.xyz * red +
                         float3(0.9, 0.25, 0.75) * pink * (0.3 + 0.7 * activity);
    // A bright display: about 0.1 nits through ~40 km of curtain, so 2.5e-6 nits/m at s_a = 1 (scaled to keep the
    // brightness when the air is thinner); the thin sheets hold it in less depth.
    return color * curtains * rays * (1.0e-5 / hs) * c.aurora_pole.w * (0.6 + 0.8 * activity);
}

/// How much of the cloud layer a ray along `d` passing over it meets along the limb (0..1): real tops stand at many
/// heights, so a ray whose lowest point (its closest approach to the planet's center) is at altitude h meets cloud the
/// more often the lower h is, from the highest tops down to the layer's middle. Where the layer is resolved its
/// shapes say this themselves; seen edge-on far away it is a slab, and a single top height drew a hard line where the
/// planet meets the sky.
float limb_silhouette(CloudGpu c, float3 d) {
    const float3 o = -c.center.xyz;
    const float R = c.center.w;
    const float h0 = c.camera_body.w;
    const float b = dot(o, d);
    if (b >= 0.0) {
        return h0 <= c.layer.y ? 1.0 : 0.0;
    }
    const float miss = max(dot(o, o) - b * b, 0.0);
    const float lowest = (h0 * (2.0 * R + h0) - b * b) / (sqrt(miss) + R);
    const float mid = c.layer.x + 0.35 * (c.layer.y - c.layer.x);
    // From the bases to the highest tops, and thinning into the haze right at the limb (the last fifth before the
    // clouds' horizon, where a ray grazes them through hundreds of km of the densest air): the band of cloud along the
    // rim fades upward into the limb's blue instead of ending in a line.
    const float rays = 1.0 - smoothstep(c.layer.x, c.layer.y, lowest);
    return rays * rays * (3.0 - 2.0 * rays);
}

/// How far toward the clouds' horizon (the farthest a top is seen) `distance_m` is, for a camera above the clouds (0
/// near or from among them, 1 from 60 % of the way): where the limb's treatment (limb_silhouette, the air marched per
/// pixel) takes over.
float toward_horizon(CloudGpu c, float distance_m) {
    const float h0 = max(c.camera_body.w, 0.0);
    const float R = c.center.w;
    const float top = c.layer.y;
    const float horizon = sqrt(h0 * (2.0 * R + h0)) + sqrt(top * (2.0 * R + top));
    return smoothstep(0.3, 0.6, distance_m / max(horizon, 1.0)) * smoothstep(top, 2.0 * top, h0);
}

/// How much of a cloud `distance_m` away a camera above the layer still sees as cloud toward the planet's rim (1 near,
/// 0.25 at the ground's horizon): the clouds just short of the rim lie under the limb's glow, seen at a grazing angle
/// through hundreds of km of the densest air, and are part of its haze, not a white band on top of it. Rays past the
/// rim are limb_silhouette's.
float limb_fade(CloudGpu c, float distance_m) {
    const float h0 = max(c.camera_body.w, 0.0);
    const float R = c.center.w;
    const float top = c.layer.y;
    const float rim = sqrt(h0 * (2.0 * R + h0));
    const float above = smoothstep(top, 3.0 * top, h0);
    return 1.0 - 0.75 * above * smoothstep(0.55, 1.0, distance_m / max(rim, 1.0));
}

/// Clouds' light `radiance` (premultiplied by `opacity`) seen through the air between the eye and `distance_m` along
/// `d`: the aerial-perspective volume nearby; toward the horizon, the air marched per pixel. There a ray runs hundreds
/// of km through the densest air at a grazing angle, and the volume's cells, each a screen cell wide, mix rays that
/// meet the ground with rays that pass over it: clouds along the limb came out nearly unveiled, a hard bright line
/// where the planet meets the sky. Marched, they redden and dim into the haze as the sky above them does.
float3 through_air(SkyFrame s, CloudGpu c, float3 d, float2 uv, float distance_m, float3 radiance, float opacity) {
    const float4 air = aerial_perspective(s, d, uv, distance_m);
    float3 seen = radiance * air.a + air.rgb * opacity;
    if (s.planet == 0 || s.mode != sky_physical || s.aerial_on == 0) {
        return seen;
    }
    const float w = toward_horizon(c, distance_m);
    if (w <= 0.0) {
        return seen;
    }
    float3 light;
    float3 transmittance;
    planet_march(s, s.origin.xyz, max(s.origin.w, 0.0), d, distance_m * 0.001, 32, false, light, transmittance);
    return lerp(seen, radiance * transmittance + light * s.sun.w * opacity, w);
}

// ---- the march -------------------------------------------------------------------------------------------------------

struct Marched {
    float4 color;    ///< premultiplied radiance (nits) with the air in front, opacity
    float distance;  ///< opacity-weighted distance (m)
    float aurora;    ///< the aurora's share of color.rgb, as luminance (nits): emission, never metered or mesopic
};

/// The 2D layer's clouds over a column (from far away), for a pixel `footprint` m wide: x: the share of the area they
/// cover, y: their optical depth (vertical, where they are), z: the structured cover (the relief's height).
float3 layer_cloud(CloudGpu c, Point pt, Column col, float footprint) {
    float residual;
    float m;
    const float cover = structured_cover(c, pt, col, footprint, residual, m);
    if (cover <= 0.002) {
        return float3(0.0, 0.0, 0.0);
    }
    // The formations' outlines thresholded by the cover, the threshold widening as the pixel grows past their texels
    // (a filtered edge, never a hard one); past their clusters, the cover is the share of the area, a little sharpened
    // (cloud masses have edges from orbit).
    const float texel = c.wrapped.w / 128.0;
    const float lod = max(log2(max(footprint, 1e-3) / texel), 0.0);
    const float f = formation_filtered(c, pt.q - pt.up * pt.alt, footprint);
    const float threshold = lerp(0.66, 0.14, cover);
    const float soft = 0.03 + 0.035 * lod;
    const float strength = (f - threshold) / max(1.0 - threshold, 0.1);
    const float cells = smoothstep(-soft, soft, f - threshold);
    const float unresolved = smoothstep(3.5, 6.0, lod);
    // Cloud masses from orbit: the structure thresholded by the weather's cover (as a share of the area: clear stays
    // clear, a deck stays closed), crisp where the pixel resolves the structure and as soft as what it does not.
    // The formations' clusters (their mips, still varying a few levels past their cells) fray the masses' edges.
    const float fray = (1.0 - smoothstep(4.0, 6.5, lod)) * smoothstep(1.0, 3.0, lod);
    const float field = 0.5 + 2.5 * m + (f - 0.45) * 1.6 * fray;
    const float w = 0.06 + 0.5 * residual;
    const float mass = max(smoothstep(1.0 - col.cover - w, 1.0 - col.cover + w, field), cover * smoothstep(0.05, 0.4, col.rain));
    const float amount = lerp(cells, mass, unresolved);
    // Thicker in the interiors, where the structure rises and in deep, raining columns; thin at the edges and in the
    // structure's troughs, where the ground shows through: closed decks are textured, not flat.
    const float depth = (col.top - col.base) * lerp(0.35, 0.6, col.kind) * cloud_extinction(c) * (1.0 + col.rain);
    const float interior = lerp(saturate(0.35 + strength * 1.3), 0.3 + 0.7 * cover, unresolved);
    const float texture = 0.4 * saturate(0.3 + 2.0 * m);
    // z: the cloud tops' height for the relief (the structure, the share of cloud, towers standing up).
    return float3(amount, depth * interior * texture, m * 1.4 + amount * 0.5 + 0.3 * col.kind * amount);
}

/// What the 2D layer shows along `d` (from far away): the clouds on the sphere a third of the way up the layer, as
/// optically thick slabs lit by the lights and the sky, their relief shaded toward the light.
Marched far_layer(SkyFrame s, CloudGpu c, float3 d, float2 uv, float pixel_angle) {
    Marched out;
    out.color = float4(0.0, 0.0, 0.0, 0.0);
    out.distance = sky_distance;
    out.aurora = 0.0;
    const float3 o = -c.center.xyz;
    const float R = c.center.w;
    const float h0 = c.camera_body.w;
    const float mid = c.layer.x + 0.35 * (c.layer.y - c.layer.x);
    const float2 hit = shell(o, d, R, h0, mid);
    const float2 ground = shell(o, d, R, h0, 0.0);
    if (ground.x > 0.0 && (hit.x <= 0.0 || ground.x < hit.x)) {
        return out;
    }
    // Along the limb the layer's silhouette is soft (limb_silhouette); past the middle's horizon the ray meets the
    // higher tops where it passes lowest.
    const float silhouette = limb_silhouette(c, d);
    if (silhouette <= 0.0) {
        return out;
    }
    float t = -dot(o, d);
    if (hit.x > 0.0) {
        // The layer a third of the way up the column there (its base is above its own ground: mountains stay
        // under it).
        t = hit.x;
        Column first = column_at(c, point_at(c, d * t).up);
        const float own = first.base + 0.35 * (first.top - first.base);
        const float2 again = shell(o, d, R, h0, own);
        if (again.x > 0.0 && !(ground.x > 0.0 && ground.x < again.x)) {
            t = again.x;
        }
    }
    const float3 p = d * t;
    const Point pt = point_at(c, p);
    const Column col = column_at(c, pt.up);
    const float3 up_render = from_body(c, pt.up);
    const float mu_view = max(abs(dot(d, up_render)), 0.05);
    // The pixel's footprint on the layer, stretched toward the limb.
    const float footprint = t * pixel_angle / sqrt(mu_view);
    const float3 cloud = layer_cloud(c, pt, col, footprint);
    const float opacity = cloud.x * (1.0 - exp(-cloud.y / mu_view)) * silhouette * limb_fade(c, t);
    if (opacity < 1e-3) {
        return out;
    }
    float3 radiance = float3(0.0, 0.0, 0.0);
    for (uint k = 0; k < 2; ++k) {
        const float4 ld = k == 0 ? c.light_dir : c.light2_dir;
        const float4 lc = k == 0 ? c.light_color : c.light2_color;
        if (ld.w <= 0.0) {
            continue;
        }
        const float mu = dot(ld.xyz, up_render);
        // A thick slab reflects (1 - g) tau / (2 + (1 - g) tau) of the light (two-stream, g = 0.85), diffusely.
        const float tau = cloud.y;
        const float reflect = 0.15 * tau / (2.0 + 0.15 * tau);
        // The relief: the cover a little toward the light against here. Where the cloud rises toward the light it
        // is lit, where it falls away it is in its own shade; the lower the light, the stronger.
        const float3 toward = ld.xyz - up_render * mu;
        const float along = length(toward);
        float shade = 1.0;
        if (along > 1e-3 && k == 0) {
            const float step_m = max(footprint * 2.0, c.structure.x * 0.08);
            const Point ps = point_at(c, p + toward / along * step_m);
            const float3 there = layer_cloud(c, ps, column_at(c, ps.up), footprint);
            const float slope = cloud.z - there.z;
            const float grazing = clamp(along / max(mu, 0.08), 0.0, 6.0);
            shade = clamp(1.0 + slope * (1.2 + grazing), 0.3, 1.6);
        }
        const float3 e = light_at(s, c, p + up_render * (c.layer.y - mid), ld.xyz, lc.xyz);
        radiance += e * (max(mu, 0.0) * reflect * shade / cloud_pi + 0.02 * smoothstep(-0.05, 0.1, mu) / cloud_pi);
    }
    float3 above;
    float3 below;
    float3 side;
    sky_light(s, p, above, below, side);
    radiance += above * 0.9;
    radiance *= opacity;
    out.distance = t;
    out.color = float4(through_air(s, c, d, uv, t, radiance, opacity), opacity);
    return out;
}

/// Rain under the clouds along `d` from `t0` to `t1` (m): shafts hanging from the drawn clouds' bases where their
/// columns rain, slanted by the wind and streaked, grey in the clouds' shade, thickest under the heaviest rain. Returns
/// the light the rain scatters toward the eye (rgb, nits, with the air in front) and its transmittance (a).
float4 rain_shafts(SkyFrame s, CloudGpu c, float3 d, float t0, float t1, float offset, float2 uv, float pixel_angle,
                   float3 sky_above, float3 sky_side, float3 sky_below, out float met) {
    met = 0.0;
    if (t1 <= t0) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    const float hs = c.layer.w;
    const uint steps = 20;
    const float dt = (t1 - t0) / float(steps);
    const float3 wind_dir = c.wind.w > 0.1 ? c.wind.xyz / c.wind.w : float3(0.0, 0.0, 0.0);
    // Drops fall at about 7 m/s: the wind carries them sideways as they fall, so shafts lean downwind.
    const float lean = min(c.wind.w / 7.0, 1.5);
    float transmittance = 1.0;
    float3 light = float3(0.0, 0.0, 0.0);
    [loop]
    for (uint i = 0; i < steps; ++i) {
        const float tr = t0 + (float(i) + offset) * dt;
        const float3 p = d * tr;
        const Point pt = point_at(c, p);
        const Column col = column_at(c, pt.up);
        if (col.rain < 0.03 || pt.alt > col.base) {
            continue;
        }
        // The cloud the rain falls from: up at the base, upwind by the drift of the fall.
        const float fall = col.base - pt.alt;
        const float3 up_render = from_body(c, pt.up);
        const float3 source = p + up_render * (fall + 150.0 * hs) - from_body(c, wind_dir) * (fall * lean);
        const Point ps = point_at(c, source);
        const float cloud = cloud_density(c, ps, column_at(c, ps.up), 0.0, tr * pixel_angle).x;
        if (cloud <= 0.0) {
            continue;
        }
        // Streaks: the shape noise stretched along the fall, finer across it.
        const float3 q = pt.q + wind_dir * (fall * lean) - pt.up * (c.absolute.w * 7.0);
        const float4 streak = params.shape.SampleLevel(params.repeat, (q - pt.up * dot(q, pt.up) * 0.92) * (24.0 / c.wrapped.w), 0.0);
        const float shaft = saturate(cloud * 2.0) * (0.45 + 0.55 * smoothstep(0.3, 0.8, streak.g)) *
                            smoothstep(0.0, 0.25 * col.base, fall + 0.25 * col.base * col.rain);
        // Heavy rain: a few km of visibility.
        const float sigma = col.rain * shaft * 1.5e-3 / sqrt(max(hs, 1e-2));  // shafts read at every scale; the haze (aerial_volume.slang) is the visibility
        const float segment = exp(-sigma * dt);
        // In the clouds' shade, lit by the sky around and the ground below.
        const float3 lit = (sky_side * 0.3 + sky_below * 0.2 + sky_above * 0.1) * (1.0 - 0.5 * col.cover);
        light += transmittance * (1.0 - segment) * lit;
        met += tr * transmittance * (1.0 - segment);
        transmittance *= segment;
    }
    const float opacity = 1.0 - transmittance;
    if (opacity > 1e-4) {
        met /= opacity;
        const float4 air = aerial_perspective(s, d, uv, met);
        light = light * air.a + air.rgb * opacity;
    }
    return float4(light, transmittance);
}

/// The clouds along `d` up to `limit` (m), the cirrus behind them and the aurora behind both.
Marched march_clouds(SkyFrame s, CloudGpu c, float3 d, float limit, float offset, float2 uv, float pixel_angle,
                     bool volumetric) {
    Marched out;
    out.color = float4(0.0, 0.0, 0.0, 0.0);
    out.distance = sky_distance;
    out.aurora = 0.0;
    const float3 o = -c.center.xyz;  // the camera from the planet's center
    const float R = c.center.w;
    const float h0 = c.camera_body.w;
    const float hs = c.layer.w;
    const float floor_alt = max(c.layer.x - 350.0 * hs - 150.0 * hs, 1.0);
    const float top_alt = c.layer.y;
    const float2 base = shell(o, d, R, h0, floor_alt);
    const float2 top = shell(o, d, R, h0, top_alt);
    const float2 ground = shell(o, d, R, h0, 0.0);
    const bool hits_ground = ground.x > 0.0;

    float start = -1.0;
    float end = -1.0;
    if (h0 < floor_alt) {
        if (!(hits_ground && ground.x < base.y)) {
            start = base.y;
            end = top.y;
        }
    } else if (h0 < top_alt) {
        start = 0.0;
        end = base.x > 0.0 ? base.x : top.y;
    } else if (top.x > 0.0) {
        start = top.x;
        end = base.x > 0.0 ? base.x : top.y;
    }
    end = min(end, limit);
    if (!volumetric) {
        end = -1.0;
    }

    float transmittance = 1.0;
    float3 radiance = float3(0.0, 0.0, 0.0);
    float met = 0.0;
    // The rain under the clouds: in front of them from below, behind them from above.
    float4 rain = float4(0.0, 0.0, 0.0, 1.0);
    float rain_met = 0.0;
    if (volumetric) {
        // From the ground up to the lowest base (shafts hang from every base in the layer above it).
        const float rain_top = c.layer.x;
        const float2 rain_shell = shell(o, d, R, h0, rain_top);
        const float r0 = h0 < rain_top ? 0.0 : max(rain_shell.x, 0.0);
        float r1 = hits_ground ? ground.x : (h0 < rain_top ? rain_shell.y : -1.0);
        r1 = min(min(r1, limit), r0 + 60000.0 * hs);
        if (r1 > r0 && (h0 < rain_top || rain_shell.x > 0.0)) {
            float3 ra;
            float3 rb;
            float3 rs;
            sky_light(s, d * r0, ra, rb, rs);
            rain = rain_shafts(s, c, d, r0, r1, offset, uv, pixel_angle, ra, rs, rb, rain_met);
        }
    }
    if (end > start && c.light_dir.w >= 0.0) {
        const float3 l = c.light_dir.xyz;
        const float cos_theta = dot(d, l);
        const float mie = cloud_phase(cos_theta);
        const float3 l2 = c.light2_dir.xyz;
        const float phase2 = lerp(henyey_greenstein(dot(d, l2), -0.3), henyey_greenstein(dot(d, l2), 0.6), 0.7);
        // The sky's light at the entry point.
        float3 sky_above;
        float3 sky_below;
        float3 sky_side;
        sky_light(s, d * max(start, 0.0), sky_above, sky_below, sky_side);
        const float sigma_unit = cloud_extinction(c);
        const float min_step = 40.0 * hs;
        const float max_step = clamp((c.layer.y - c.layer.x) / 4.0, min_step, 1500.0 * hs);
        const float first = clamp(start * 0.008, min_step, max_step);
        float t = start + offset * first * 2.5;
        int fine = 0;
        const uint budget = uint(96.0 * clamp(c.overrides2.w, 0.25, 4.0));
        float3 last_source = float3(0.0, 0.0, 0.0);
        float last_t = -1.0;
        [loop]
        for (uint i = 0; i < budget; ++i) {
            if (t >= end) {
                break;
            }
            if (transmittance < 0.01) {
                transmittance = 0.0;
                break;
            }
            // Steps grow with the distance from the eye and with the distance marched in the layer, never with the
            // whole ray's length.
            const float3 p = d * t;
            const Point pt = point_at(c, p);
            const Column col = column_at(c, pt.up);
            // The march's own sampling (main's): long steps far from the eye, the first sample in a cloud landing at
            // some depth inside it (the look from above: cells and their relief, not just the sunlit skin). Only one
            // thing is added: an empty step that would carry the ray down through a whole thin deck (a stratus a
            // hundred meters deep, shorter along the ray than the step) stops in the middle of it instead, so decks
            // never show holes. Flat clouds are 30 % of up to 700 m (times s_a) deep at their column's base.
            const float far_stride = clamp(max(t * 0.008, (t - start) * 0.03), min_step, max_step);
            const float stride = far_stride;
            const float footprint = t * pixel_angle;
            const float cheap = cloud_density(c, pt, col, 0.0, footprint).x;
            if (fine == 0) {
                if (cheap > 0.0) {
                    fine = 4;
                    t = max(start, t - stride * 2.0);
                } else {
                    float next = t + far_stride * (footprint > c.wrapped.w / 64.0 ? 1.5 : 2.5);
                    const float band = max(0.3 * min(max(col.top - col.base, 60.0 * hs), 700.0 * hs), 40.0 * hs);
                    const float deck = col.base + 0.5 * band;
                    if (pt.alt > deck && next < end) {
                        const float below = point_at(c, d * next).alt;
                        if (below < deck) {
                            // Crossing the deck's middle within the step: land there (the altitude along the step is
                            // close to linear), a little early by the jitter so the samples spread through it.
                            const float at = (pt.alt - deck) / max(pt.alt - below, 1e-3);
                            next = max(t + (next - t) * at * (0.6 + 0.4 * offset), t + min_step);
                        }
                    }
                    t = next;
                }
                continue;
            }
            if (cheap > 0.0) {
                fine = 4;
                // Detail fades where a pixel covers more cloud than the noise resolves.
                const float lod = 1.0 - smoothstep(25.0 * hs, 120.0 * hs, footprint);
                const float2 f = cloud_density(c, pt, col, lod, footprint);
                if (f.x > 0.0) {
                    const float sigma = f.x * sigma_unit;
                    const float2 depths = light_depths(c, p, l, offset, lod, footprint);
                    const float tau = depths.x;
                    // Beer-powder: with the light behind the viewer the crevices between billows are dark; toward it
                    // the edges glow instead.
                    const float powder = 1.0 - exp(-2.0 * depths.y);
                    const float powder_view = lerp(1.0, 0.45 + 0.55 * powder, saturate(-cos_theta) * 0.8);
                    // Multiple scattering in octaves (Wrenninge 2013): each order of light scattered more often is
                    // weaker, less extinguished and less forward. Deep inside a cloud only the high orders arrive:
                    // dim, diffuse light, so bases and the far sides of towers are lit mostly by the sky (blue-grey)
                    // while thin edges toward the light glow (silver linings).
                    // The orders tend to isotropic: a thick cloud's top seen from above, the sun behind, is a bright
                    // diffuse reflector (albedo about 0.75), not a dim back lobe.
                    float scattered = mie * exp(-tau);
                    float weight = 0.75;
                    float reach = 0.3;
                    float forward = 0.6;
                    [unroll]
                    for (uint o = 0; o < 3; ++o) {
                        const float lobe = lerp(1.0 / (4.0 * cloud_pi), henyey_greenstein(cos_theta, forward), 0.55);
                        scattered += weight * lobe * exp(-tau * reach) * powder_view;
                        weight *= 0.75;
                        reach *= 0.3;
                        forward *= 0.5;
                    }
                    const float h = f.y;
                    // The sky light a point sees is what the cloud above it lets through: dark bases, lit tops.
                    const float3 up_render = from_body(c, pt.up);
                    const Point ua = point_at(c, p + up_render * (120.0 * hs));
                    const Point ub = point_at(c, p + up_render * (420.0 * hs));
                    const float up_tau = (cloud_density(c, ua, col, 0.0, footprint).x * 160.0 * hs +
                                          cloud_density(c, ub, col, 0.0, footprint).x * 400.0 * hs) * sigma_unit;
                    const float occluded = exp(-up_tau * 0.3);
                    // The sky from above reaches what the cloud above lets through; bases see the horizon's sky and
                    // the ground, dimmed where the deck closes over them.
                    const float open = 1.0 - 0.8 * col.cover;
                    const float3 ambient = sky_above * lerp(0.2, 1.0, h * h) * occluded +
                                           (sky_side * 0.35 + sky_below * 0.12) * (1.0 - h) * open;
                    float3 source = light_at(s, c, p, l, c.light_color.xyz) * scattered + ambient;
                    if (c.light2_dir.w > 0.0) {
                        // The second light without its own march: through the cloud's depth along the vertical.
                        source += light_at(s, c, p, l2, c.light2_color.xyz) * phase2 * (exp(-tau * 0.3) + 0.3 * exp(-tau * 0.1)) *
                                  occluded;
                    }
                    if (any(s.flash.xyz > 0.0)) {
                        // Lightning lights the cloud around it from inside: its intensity (the illuminance at the
                        // camera times the distance squared) over the distance squared, softened by the spread.
                        const float3 f = s.flash_position.xyz;
                        const float3 r = p - f;
                        const float spread2 = s.flash_position.w * s.flash_position.w;
                        const float glow = max(dot(f, f), 1e4) / (dot(r, r) + spread2);
                        source += s.flash.xyz * glow * (0.75 / (4.0 * cloud_pi));
                    }
                    const float segment = exp(-sigma * stride);
                    const float taken = transmittance * (1.0 - segment);
                    radiance += source * taken;
                    met += t * taken;
                    transmittance *= segment;
                    last_source = source;
                    last_t = t;
                }
            } else {
                fine -= 1;
            }
            t += stride;
        }
        if (t < end && transmittance >= 0.01) {
            // The steps ran out on the way (a long ray under a deck toward the horizon): the rest of it holds the
            // column's share of cloud, lit as the last cloud met or, before any, as a base in its own shade (the sky
            // around it, little from above); without it the clear sky showed through as a bright band between the
            // hills and an overcast.
            const Point pe = point_at(c, d * t);
            const float cover = saturate(column_at(c, pe.up).cover);
            const float3 base = (sky_side * 0.35 + sky_below * 0.12) * (1.0 - 0.8 * cover) + sky_above * 0.05;
            const float rest = cover * transmittance;
            radiance += (last_t > 0.0 ? last_source : base) * rest;
            met += t * rest;
            transmittance -= rest;
        }
    }

    float opacity = 1.0 - transmittance;
    if (opacity > 0.001) {
        out.distance = met / opacity;
        // A slab seen edge-on far away: its silhouette softened as the far layer's.
        const float edge = lerp(1.0, limb_silhouette(c, d), toward_horizon(c, out.distance)) * limb_fade(c, out.distance);
        radiance *= edge;
        opacity *= edge;
        transmittance = 1.0 - opacity;
        radiance = through_air(s, c, d, uv, out.distance, radiance, opacity);
    }
    if (rain.a < 0.9999) {
        const float rain_opacity = 1.0 - rain.a;
        if (h0 < floor_alt) {
            radiance = rain.rgb + rain.a * radiance;
        } else {
            radiance += transmittance * rain.rgb;
        }
        const float before = opacity;
        transmittance *= rain.a;
        opacity = 1.0 - transmittance;
        out.distance = before > 0.001 ? min(out.distance, rain_met) : rain_met;
        if (rain_opacity <= 0.0) {
            out.distance = before > 0.001 ? out.distance : sky_distance;
        }
    }

    // Cirrus: a thin, wind-stretched sheet high above, behind the low clouds.
    if (volumetric && c.look.y > 0.0 && h0 < c.layer.z) {
        const float tc = shell(o, d, R, h0, c.layer.z).y;
        if (tc > 0.0 && tc < limit && !hits_ground) {
            const float3 pc = d * tc;
            const Point pt = point_at(c, pc);
            const float3 w = c.wind.w > 0.1 ? c.wind.xyz / c.wind.w : normalize(cross(pt.up, float3(0.0, 1.0, 0.001)));
            const float3 across = cross(pt.up, w);
            // Patches (aperiodic, tens of km) of fibrous strands drawn out along the wind: the formation field
            // stretched four times along it, and finer detail streaks.
            const float3 flow = pt.a + c.wind.xyz * (c.absolute.w * 0.6);
            const float along = dot(flow, w);
            const float side = dot(flow, across);
            const float patches = value3(flow / (30000.0 * hs), 31u) * 0.65 + value3(flow / (9000.0 * hs), 37u) * 0.35;
            const float3 fiber_uv = float3(along / (9000.0 * hs), side / (6000.0 * hs), 0.37);
            const float4 fiber = params.formation.SampleLevel(params.repeat, fiber_uv, 0.0);
            const float4 streak =
                params.detail.SampleLevel(params.repeat, float3(along / (4000.0 * hs), 0.71, side / (600.0 * hs)), 0.0);
            const float sheet = smoothstep(0.5, 0.75, patches) * (fiber.r * 0.7 + streak.g * 0.3);
            const Column col = column_at(c, pt.up);
            const float amount = c.look.y * (0.4 + 0.6 * saturate(col.cover * 1.5)) * (1.0 - col.rain * 0.7);
            const float tau_c = amount * smoothstep(0.3, 0.75, sheet) * 0.3;
            if (tau_c > 0.001) {
                const float cos_theta = dot(d, c.light_dir.xyz);
                const float ice = henyey_greenstein(cos_theta, 0.75) * 0.7 + 0.3 / (4.0 * cloud_pi);
                float3 above;
                float3 below;
                float3 side;
                sky_light(s, pc, above, below, side);
                const float3 lc = (light_at(s, c, pc, c.light_dir.xyz, c.light_color.xyz) * ice + above * 0.5) * tau_c;
                const float4 air = aerial_perspective(s, d, uv, tc);
                const float alpha_c = 1.0 - exp(-tau_c);
                radiance += transmittance * (lc * air.a + air.rgb * alpha_c);
                transmittance *= 1.0 - alpha_c;
                if (opacity <= 0.001) {
                    out.distance = tc;
                }
                opacity = 1.0 - transmittance;
            }
        }
    }

    // The aurora: emission between 85 and 320 km (times s_a), behind every cloud.
    if (c.aurora_pole.w > 0.0) {
        const float lo = 85000.0 * hs;
        const float hi = 320000.0 * hs;
        const float2 inner = shell(o, d, R, h0, lo);
        const float2 outer = shell(o, d, R, h0, hi);
        float a0 = h0 < hi ? 0.0 : outer.x;
        float a1 = outer.y;
        if (h0 < lo) {
            a0 = inner.y;
        } else if (inner.x > 0.0) {
            a1 = inner.x;  // the lower shell in the way: up to it (the part beyond is behind the planet's air)
        }
        if (hits_ground) {
            a1 = min(a1, ground.x);
        }
        a1 = min(a1, limit);
        if (a1 > a0 && a0 >= 0.0) {
            const uint steps = 48;
            const float dt = (a1 - a0) / float(steps);
            float3 glow = float3(0.0, 0.0, 0.0);
            [loop]
            for (uint i = 0; i < steps; ++i) {
                const float ta = a0 + (float(i) + offset) * dt;
                const Point pa = point_at(c, d * ta);
                glow += aurora_emission(c, pa.up, pa.alt) * dt;
            }
            const float mid = 0.5 * (a0 + a1);
            const float4 air = aerial_perspective(s, d, uv, mid);
            const float3 seen = transmittance * glow * air.a;
            radiance += seen;
            out.aurora = dot(seen, float3(0.2126, 0.7152, 0.0722));
        }
    }

    out.color = float4(radiance, opacity);
    return out;
}

// ---- passes ----------------------------------------------------------------------------------------------------------

/// The ray through screen position `uv` (0..1, y down), camera-relative.
float3 pixel_ray(CloudGpu c, float2 uv) {
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float4 near = mul(c.inverse_view_projection, float4(ndc, 1.0, 1.0));
    const float4 mid = mul(c.inverse_view_projection, float4(ndc, 0.5, 1.0));
    return normalize(mid.xyz / mid.w - near.xyz / near.w);
}

/// Distance (m) to what the depth buffer holds at `uv`; sky_distance for the sky.
float scene_distance(CloudGpu c, float2 uv, float depth) {
    if (depth <= 0.0) {
        return sky_distance;
    }
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float4 p = mul(c.inverse_view_projection, float4(ndc, depth, 1.0));
    return length(p.xyz / p.w);
}

/// Where the scene's pixel `pixel` (composite resolution) took its sample, unjittered: the scene is drawn with this
/// frame's jitter (ADR 0130), the clouds along unjittered rays.
float2 sample_uv(CloudGpu c, uint2 pixel) {
    return (float2(pixel) + 0.5 - c.jitter.xy) / float2(c.size.zw);
}

float exposure_now(CloudGpu c) {
    return c.evolve.w > 0.5 ? params.exposure_state[0].y : c.evolve.z;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cloud_march(uint3 id: SV_DispatchThreadID) {
    const CloudGpu c = params.cloud[0];
    if (any(id.xy >= c.size.xy)) {
        return;
    }
    const SkyFrame s = params.sky[0];
    // White noise plus an R2 sequence for the sub-pixel offset, animated interleaved gradient noise for the start.
    const float frame = float(c.info.x % 1024u);
    const float3 white = hash3(uint3(id.xy, 7u));
    const float2 sub = frac(white.xy + float2(0.7548777, 0.5698403) * frame);
    const float2 low = float2(id.xy) + sub;
    const float ign = frac(52.9829189 * frac(dot(float2(id.xy), float2(0.06711056, 0.00583715))));
    const float offset = frac(ign + 0.618034 * frame);
    const float2 uv = low / float2(c.size.xy);
    const float3 d = pixel_ray(c, uv);
    // The march stops at the farthest of the full-resolution pixels this texel covers: one that took a tree's or a
    // ridge's depth would leave no cloud for the sky pixels beside it, and the upsampled clouds let the clear sky
    // through along every silhouette (the composite hides the clouds behind the geometry itself).
    float limit = 0.0;
    const uint2 first = id.xy * c.info.w;
    for (uint k = 0; k < c.info.w * c.info.w; ++k) {
        const uint2 full = min(first + uint2(k % c.info.w, k / c.info.w), c.size.zw - 1u);
        limit = max(limit, scene_distance(c, sample_uv(c, full), params.depth[full]));
    }
    const float pixel_angle = c.far_layer.z * float(c.info.w);

    Marched m;
    m.color = float4(0.0, 0.0, 0.0, 0.0);
    m.distance = sky_distance;
    m.aurora = 0.0;
    const float far_w = smoothstep(c.far_layer.x, c.far_layer.y, c.camera_body.w);
    if (far_w < 1.0) {
        m = march_clouds(s, c, d, limit, offset, uv, pixel_angle, true);
    }
    if (far_w > 0.0) {
        Marched f = far_layer(s, c, d, uv, pixel_angle);
        if (f.distance > limit) {
            f.color = float4(0.0, 0.0, 0.0, 0.0);
        }
        if (far_w >= 1.0) {
            // The aurora still needs its own march from far away.
            m = march_clouds(s, c, d, limit, offset, uv, pixel_angle, false);
            m.color.rgb = f.color.rgb + (1.0 - f.color.a) * m.color.rgb;
            m.aurora *= 1.0 - f.color.a;
            m.color.a = f.color.a;
            m.distance = f.distance;
        } else {
            m.color = lerp(m.color, f.color, far_w);
            m.distance = lerp(m.distance, f.distance, far_w);
        }
    }
    if ((c.info.z & flag_debug_weather) != 0) {
        const float2 hit = shell(-c.center.xyz, d, c.center.w, c.camera_body.w, c.layer.x);
        const Point pt = point_at(c, d * max(hit.y > 0.0 ? (c.camera_body.w < c.layer.x ? hit.y : hit.x) : 0.0, 0.0));
        const Column col = column_at(c, pt.up);
        m.color = float4(float3(col.cover, col.kind, col.rain) / max(exposure_now(c), 1e-12), 1.0);
        m.distance = 1.0;
    }
    if ((c.info.z & flag_debug_cover) != 0) {
        // The 2D layer's cover from every height, grey (exposed for display at about 1).
        const float mid = c.layer.x + 0.35 * (c.layer.y - c.layer.x);
        const float2 hit = shell(-c.center.xyz, d, c.center.w, c.camera_body.w, mid);
        const float t = c.camera_body.w < mid ? hit.y : hit.x;
        if (t > 0.0) {
            const Point pt = point_at(c, d * t);
            const Column col = column_at(c, pt.up);
            const float3 cloud = layer_cloud(c, pt, col, t * pixel_angle);
            // Hue by the share of cloud: black none, blue a little, green half, red full; white where it rains.
            const float v = (c.info.z & 4u) != 0 ? col.rain : (c.info.z & 8u) != 0 ? col.cover : cloud.x * (1.0 - exp(-cloud.y));
            float3 hue = saturate(float3(2.0 * v - 1.0, 1.0 - abs(2.0 * v - 1.0), 1.0 - 2.0 * v)) * smoothstep(0.0, 0.05, v);
            hue = lerp(hue, float3(1.0, 1.0, 1.0), (c.info.z & 4u) != 0 ? 0.0 : step(0.05, col.rain) * 0.6);
            m.color = float4(hue, 1.0) / max(exposure_now(c), 1e-12);
            m.distance = 1.0;
            m.color.a = 1.0;
        }
    }
    params.out_color[id.xy] = float4(m.color.rgb * exposure_now(c), m.color.a);
    params.out_distance[id.xy] = float4(m.distance, m.aurora * exposure_now(c), limit, 0.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cloud_resolve(uint3 id: SV_DispatchThreadID) {
    const CloudGpu c = params.cloud[0];
    if (any(id.xy >= c.size.xy)) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const int2 size = int2(c.size.xy);
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float4 squares = float4(0.0, 0.0, 0.0, 0.0);
    // A texel with no history starts from the mean of the neighbors whose march went as far as its own (one
    // jittered sample is noise; a neighbor stopped by something in front holds no cloud).
    const float limit_here = params.distance[pixel].z;
    float4 alike = float4(0.0, 0.0, 0.0, 0.0);
    float alike_count = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const int2 at = clamp(pixel + int2(x, y), int2(0, 0), size - 1);
            const float4 v = params.march[at];
            // The neighborhood's statistics only over the texels whose march went as far: one stopped by a leaf in
            // front holds almost no cloud, and let into the clip box it let the bright sky behind dark rain clouds
            // through every gap in a canopy, blinking with the jitter (VCH-223).
            if (params.distance[at].z >= 0.5 * limit_here) {
                sum += v;
                squares += v * v;
                alike += v;
                alike_count += 1.0;
            }
        }
    }
    const float4 mean = sum / max(alike_count, 1.0);
    const float4 deviation =
        sqrt(max(squares / max(alike_count, 1.0) - mean * mean, float4(0.0, 0.0, 0.0, 0.0)));
    const float4 centre = params.march[pixel];
    const float4 current = lerp(centre, mean, 0.1);
    const float4 met_now = params.distance[pixel];
    const float met = met_now.x;
    float4 resolved = alike / max(alike_count, 1.0);
    float resolved_distance = met;
    float resolved_aurora = met_now.y;
    if (c.info.y != 0) {
        // Where this texel's clouds were last frame: the camera's motion and the wind's.
        const float2 uv = (float2(pixel) + 0.5) / float2(c.size.xy);
        const float3 d = pixel_ray(c, uv);
        const float3 wind = from_body(c, c.wind.xyz) * c.far_layer.w;
        const float3 p = d * min(met, 1.0e7) - (met < 1.0e7 ? wind : float3(0.0, 0.0, 0.0));
        const float4 previous = mul(c.reprojection, float4(p, 1.0));
        bool seen = previous.w > 0.0;
        float2 last_uv = float2(0.0, 0.0);
        if (seen) {
            last_uv = float2(previous.x / previous.w * 0.5 + 0.5, 0.5 - previous.y / previous.w * 0.5);
            seen = all(last_uv >= 0.0) && all(last_uv <= 1.0);
        }
        if (seen) {
            // Where something in front stopped last frame's march well short of where this one goes (a craft moving
            // over the clouds, a branch in the wind), the history holds no clouds: kept, it would trail the clear sky
            // behind the silhouette for as long as the history lasts. Each texel's limit is read texel by texel (a
            // filtered limit between the sky's and the craft's would be neither).
            // (The history keeps its own size when the render scale steps: ADR 0132.)
            uint history_width;
            uint history_height;
            params.history_distance.GetDimensions(history_width, history_height);
            const int2 history_size = int2(int(history_width), int(history_height));
            const int2 texel = int2(floor(last_uv * float2(history_size) - 0.5));
            float last_limit = sky_distance;
            for (uint k = 0; k < 4; ++k) {
                const int2 at = clamp(texel + int2(int(k & 1u), int(k >> 1)), int2(0, 0), history_size - 1);
                last_limit = min(last_limit, params.history_distance.Load(int3(at, 0)).z);
            }
            seen = last_limit >= 0.5 * met_now.z;
        }
        {
            if (seen) {
                float4 last = params.history.SampleLevel(params.clamp, last_uv, 0.0);
                // The history was exposed with last frame's exposure.
                if (c.evolve.w > 0.5) {
                    const float4 state = params.exposure_state[0];
                    last.rgb *= state.z > 0.0 ? state.y / state.z : 1.0;
                }
                const float4 clipped = clamp(last, mean - 2.0 * deviation, mean + 2.0 * deviation);
                resolved = lerp(clipped, current, 0.1);
                const float4 last_distance = params.history_distance.SampleLevel(params.clamp, last_uv, 0.0);
                resolved_distance = lerp(last_distance.x, met, 0.25);
                float last_aurora = last_distance.y;
                if (c.evolve.w > 0.5) {
                    const float4 state = params.exposure_state[0];
                    last_aurora *= state.z > 0.0 ? state.y / state.z : 1.0;
                }
                resolved_aurora = lerp(last_aurora, met_now.y, 0.1);
                resolved_distance = min(resolved_distance, met < 1.0e7 ? met * 1.5 : resolved_distance);
            }
        }
    }
    params.out_color[id.xy] = resolved;
    // The aurora's share never more than the light there.
    resolved_aurora = clamp(resolved_aurora, 0.0, dot(max(resolved.rgb, 0.0), float3(0.2126, 0.7152, 0.0722)));
    params.out_distance[id.xy] = float4(resolved_distance, resolved_aurora, met_now.z, 0.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cloud_composite(uint3 id: SV_DispatchThreadID) {
    const CloudGpu c = params.cloud[0];
    if (any(id.xy >= c.size.zw)) {
        return;
    }
    // Where the scene's pixel took its sample: the clouds there, so temporal AA resolves them with the scene.
    const float2 uv = sample_uv(c, id.xy);
    const float4 clouds = params.history.SampleLevel(params.clamp, uv, 0.0);
    if (clouds.a <= 0.0 && all(clouds.rgb <= 0.0)) {
        return;
    }
    // The nearest of the reduced-resolution distances around the pixel: cloud edges in front of geometry. Read texel
    // by texel: filtering a cloud's distance with a clear neighbor's (the sky's, 1e8 m) would push it far away.
    const int2 low = int2(floor(uv * float2(c.size.xy) - 0.5));
    float near = sky_distance;
    for (uint k = 0; k < 4; ++k) {
        const int2 at = clamp(low + int2(int(k & 1u), int(k >> 1)), int2(0, 0), int2(c.size.xy) - 1);
        near = min(near, params.history_distance.Load(int3(at, 0)).x);
    }
    const float depth = params.depth[id.xy];
    const float scene = scene_distance(c, uv, depth);
    // Geometry clearly in front of every cloud this pixel's neighbors saw (the march itself stops at the scene's depth;
    // this only sharpens the reduced resolution's edges against near geometry). Seen from above, a sea or the ground
    // lies only a little beyond the clouds over it: a tight test would drop them pixel by pixel.
    if (scene < sky_distance * 0.5) {
        // Where the ray enters the cloud layer: geometry before it hides every cloud; past it, only geometry well in
        // front of the clouds' own distance does (a peak inside the layer).
        const float3 d = pixel_ray(c, uv);
        const float h0 = c.camera_body.w;
        const float floor_alt = max(c.layer.x - 500.0 * c.layer.w, 1.0);
        float entry = 0.0;
        if (h0 > c.layer.y) {
            entry = max(shell(-c.center.xyz, d, c.center.w, h0, c.layer.y).x, 0.0);
        } else if (h0 < floor_alt) {
            entry = max(shell(-c.center.xyz, d, c.center.w, h0, floor_alt).y, 0.0);
        }
        if (scene < entry * 0.98 || (near < sky_distance * 0.5 && scene < near * 0.6)) {
            return;  // geometry in front: temporal AA blends its silhouette with the clouds beside it
        }
    }
    float4 clouds_here = clouds;
    {
        // Each reduced-resolution texel marched to the farthest of the pixels it covers (cloud_march), so at
        // a silhouette against the sky its haze and clouds reach far behind the leaf or the branch in front. Laid over
        // the branch, that bright far haze drew a white outline that blinked with the jitter in rain and storms
        // (VCH-223). The texels whose march stopped near this pixel's surface are taken first; a texel that marched
        // farther counts only its share in front of the surface (as a uniform haze, Beer-Lambert).
        const float2 g = uv * float2(c.size.xy) - 0.5;
        const int2 b0 = int2(floor(g));
        const float2 t = g - floor(g);
        float4 matched = float4(0.0, 0.0, 0.0, 0.0);
        float matched_weight = 0.0;
        float4 partial = float4(0.0, 0.0, 0.0, 0.0);
        float partial_weight = 0.0;
        [unroll]
        for (uint k = 0; k < 4; ++k) {
            const int2 at = clamp(b0 + int2(int(k & 1u), int(k >> 1)), int2(0, 0), int2(c.size.xy) - 1);
            const float bilinear = ((k & 1u) != 0 ? t.x : 1.0 - t.x) * ((k >> 1) != 0 ? t.y : 1.0 - t.y) + 1e-4;
            const float stop = params.history_distance.Load(int3(at, 0)).z;
            const float4 v = params.history.Load(int3(at, 0));
            const float share = saturate(scene / max(stop, 1e-3));
            const float a = 1.0 - pow(saturate(1.0 - v.a), share);
            const float4 front = float4(v.rgb * (v.a > 1e-4 ? a / v.a : share), a);
            // Matched: the texel's march stopped near this pixel's surface (or both see the sky). A texel stopped
            // well short of it (a leaf in front of this gap's sky) holds too little cloud.
            if (share > 0.8 && stop >= 0.5 * scene) {
                matched += bilinear * front;
                matched_weight += bilinear;
            }
            partial += bilinear * front;
            partial_weight += bilinear;
        }
        clouds_here = matched_weight > 0.0 ? matched / matched_weight : partial / max(partial_weight, 1e-6);
    }
    const float4 image = params.out_color[id.xy];
    // Alpha is 1 + the share of the pixel the space backdrop shows through (the shade pass's, ADR 0091): the clouds
    // cover their opacity of it, so the stars behind them dim as the sky in front of them does.
    const float share = saturate(image.a - 1.0) * (1.0 - saturate(clouds_here.a));
    params.out_color[id.xy] = float4(min(clouds_here.rgb + (1.0 - clouds_here.a) * image.rgb, float3(65504.0, 65504.0, 65504.0)),
                                     1.0 + share);
    // Over the sky the clouds move as what they are, at their distance and with the wind (the sky's motion is a
    // direction's at infinity): temporal AA reprojects them by it instead of smearing them while the camera travels.
    // Measured as the sky's is (classify.slang): along the unjittered ray through the pixel's center.
    if (depth <= 0.0 && near < sky_distance * 0.5) {
        const float2 center = (float2(id.xy) + 0.5) / float2(c.size.zw);
        const float distance = min(params.history_distance.SampleLevel(params.clamp, uv, 0.0).x, 1.0e7);
        const float3 wind = from_body(c, c.wind.xyz) * c.far_layer.w;
        const float4 previous = mul(c.reprojection, float4(pixel_ray(c, center) * distance - wind, 1.0));
        if (previous.w > 0.0) {
            const float2 last = float2(previous.x / previous.w * 0.5 + 0.5, 0.5 - previous.y / previous.w * 0.5);
            params.out_motion[id.xy] = lerp(params.out_motion[id.xy], last - center, saturate(clouds.a));
        }
    }
}

/// After temporal AA and the space backdrop, at the output's resolution: the aurora is emission over the night sky and,
/// like the stars behind it, neither metered by auto-exposure nor seen by the rods alone (its colors stay, as in
/// photographs and as the eye sees a bright display). Alpha is the share of the pixel that is metered (the
/// backdrop's pass wrote it, or 1 and more without one); the aurora's luminance leaves it.
[shader("compute")]
[numthreads(8, 8, 1)]
void cloud_aurora_share(uint3 id: SV_DispatchThreadID) {
    if (any(id.xy >= params.extent.xy)) {
        return;
    }
    const float2 uv = (float2(id.xy) + 0.5) / float2(params.extent.xy);
    const float aurora = max(params.history_distance.SampleLevel(params.clamp, uv, 0.0).y, 0.0);
    if (aurora <= 0.0) {
        return;
    }
    const float4 image = params.out_color[id.xy];
    const float total = dot(max(image.rgb, float3(0.0, 0.0, 0.0)), float3(0.2126, 0.7152, 0.0722));
    if (total <= 0.0) {
        return;
    }
    const float metered = total * saturate(image.a);
    params.out_color[id.xy] = float4(image.rgb, saturate((metered - min(aurora, metered)) / total));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cloud_shadow(uint3 dispatch_id: SV_DispatchThreadID) {
    const CloudGpu c = params.cloud[0];
    // Two levels side by side: the near one (left half) and the far one (right half). A dispatch draws the rows from
    // extent.y, extent.z of them (a strip a frame: CloudRenderer's shadow_strips).
    const uint n = params.extent.x;
    const uint2 id = uint2(dispatch_id.x, dispatch_id.y + params.extent.y);
    if (id.x >= 2 * n || id.y >= min(n, params.extent.y + params.extent.z)) {
        return;
    }
    const bool far_level = id.x >= n;
    const uint2 texel = uint2(far_level ? id.x - n : id.x, id.y);
    const float side = far_level ? c.shadow_u.w : c.shadow_center.w;
    const float2 local = ((float2(texel) + 0.5) / float(n) - 0.5) * side;
    const float3 plane = c.shadow_center.xyz + c.shadow_u.xyz * local.x + c.shadow_v.xyz * local.y;
    // The ground under the texel: the plane's point brought onto the sphere.
    const float3 from_center = plane - c.center.xyz;
    const float3 up = normalize(from_center);
    const float3 ground = c.center.xyz + up * c.center.w;
    const float3 l = c.light_dir.xyz;
    const float sigma_unit = cloud_extinction(c);
    float direct = 1.0;
    float diffuse = 0.0;
    float sky = 1.0;
    // The rain falling from the column over the texel (w): the air's rain haze (aerial_volume.slang).
    const float rain = c.look.w > 0.5 ? column_at(c, up).rain : 0.0;
    // A texel wider than the formations sees the 2D layer's share of cloud instead (from orbit), not aliased cells.
    const float texel_m = side / float(n);
    const float coarse = smoothstep(0.15, 0.5, texel_m / c.wrapped.w);
    if (c.look.w > 0.5 && c.light_dir.w > 0.0 && coarse > 0.0) {
        const float mu = max(dot(l, up), 0.05);
        const float mid = c.layer.x + 0.35 * (c.layer.y - c.layer.x);
        const float2 hit = shell(ground - c.center.xyz, l, c.center.w, 0.0, mid);
        if (hit.y > 0.0) {
            const Point pt = point_at(c, ground + l * hit.y);
            const float3 cloud = layer_cloud(c, pt, column_at(c, pt.up), texel_m);
            const float tau = cloud.y / mu;
            direct = 1.0 - cloud.x * (1.0 - exp(-tau * 0.6));
            diffuse = cloud.x * max(1.0 / (1.0 + 0.11 * tau) - exp(-tau * 0.6), 0.0);
            sky = 1.0 - cloud.x * (1.0 - 1.0 / (1.0 + 0.11 * cloud.y));
        }
    }
    if (c.look.w > 0.5 && c.light_dir.w > 0.0 && coarse < 1.0) {
        // Toward the light through the clouds there: from below the lowest base (with its sag) to the highest top of
        // the columns where the path starts and where it leaves the layer. Over the whole layer's span (the
        // highest top of the visible region, kilometers above a deck) the steps were longer than a deck before rain
        // is deep, and skipped it: the sun shone on the ground under a raining sky.
        const float mu = max(dot(l, up), 0.05);
        const float floor_alt = max(c.layer.x - 500.0 * c.layer.w, 0.0);
        const Column below = column_at(c, up);
        const Point leaving = point_at(c, ground + l * (c.layer.y / mu));
        const Column above = column_at(c, leaving.up);
        const float sag = 500.0 * c.layer.w;
        const float lo = max(min(below.base, above.base) - sag, floor_alt);
        const float hi = min(max(below.top, above.top), c.layer.y);
        const float t0 = lo / mu;
        const float t1 = max(hi, lo + 1.0) / mu;
        const uint steps = 32;
        const float dt = (t1 - t0) / float(steps);
        float tau = 0.0;
        for (uint i = 0; i < steps; ++i) {
            const float3 p = ground + l * (t0 + (float(i) + 0.5) * dt);
            const Point pt = point_at(c, p);
            tau += cloud_density(c, pt, column_at(c, pt.up), 0.0, texel_m).x * dt;
        }
        tau *= sigma_unit;
        // Light scattered forward through thin cloud still lands: a softer Beer for the direct part, and what diffuses
        // through (two-stream, g = 0.85) for the rest.
        const float marched_direct = exp(-tau * 0.6);
        diffuse = lerp(max(1.0 / (1.0 + 0.11 * tau) - marched_direct, 0.0), diffuse, coarse);
        direct = lerp(marched_direct, direct, coarse);
        // The sky's light through the cloud overhead.
        const float v0 = max(below.base - sag, floor_alt);
        const float vdt = max(below.top - v0, 1.0) / 16.0;
        float tau_v = 0.0;
        for (uint j = 0; j < 16; ++j) {
            const float3 p = ground + up * (v0 + (float(j) + 0.5) * vdt);
            const Point pt = point_at(c, p);
            tau_v += cloud_density(c, pt, column_at(c, pt.up), 0.0, texel_m).x * vdt;
        }
        sky = lerp(1.0 / (1.0 + 0.11 * tau_v * sigma_unit), sky, coarse);
    }
    params.out_color[id.xy] = float4(direct, diffuse, sky, rain);
}

// ---- the noise volumes (baked once; the owner's noise.wesl, tileable in all three axes) ------------------------------

float3 cell_hash(int3 cell, int period, uint salt) {
    const uint3 wrapped = uint3((cell % period + period) % period);
    return float3(pcg3d(wrapped + uint3(salt, salt * 7u, salt * 13u)) >> 8u) / 16777216.0;
}

/// 1 - the distance to the nearest feature point, tileable at `frequency` cells: round bright cells, as billows.
float worley(float3 p, int frequency, uint salt) {
    const float3 q = p * float(frequency);
    const int3 cell = int3(floor(q));
    const float3 local = frac(q);
    float nearest = 10.0;
    for (int z = -1; z <= 1; ++z) {
        for (int y = -1; y <= 1; ++y) {
            for (int x = -1; x <= 1; ++x) {
                const int3 offset = int3(x, y, z);
                const float3 feature = float3(offset) + cell_hash(cell + offset, frequency, salt);
                const float3 dd = feature - local;
                nearest = min(nearest, dot(dd, dd));
            }
        }
    }
    return saturate(1.0 - sqrt(nearest));
}

float worley_fbm(float3 p, int frequency, uint salt) {
    return worley(p, frequency, salt) * 0.625 + worley(p, frequency * 2, salt + 1u) * 0.25 +
           worley(p, frequency * 4, salt + 2u) * 0.125;
}

float3 gradient(int3 cell, int period) {
    return normalize(cell_hash(cell, period, 911u) * 2.0 - 1.0 + 1e-4);
}

float3 fade(float3 t) {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

/// Gradient noise tileable at `frequency` cells, about -1..1.
float perlin(float3 p, int frequency) {
    const float3 q = p * float(frequency);
    const int3 i = int3(floor(q));
    const float3 f = frac(q);
    const float3 u = fade(f);
    float corners[8];
    for (int k = 0; k < 8; ++k) {
        const int3 o = int3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        corners[k] = dot(gradient(i + o, frequency), f - float3(o));
    }
    const float x00 = lerp(corners[0], corners[1], u.x);
    const float x10 = lerp(corners[2], corners[3], u.x);
    const float x01 = lerp(corners[4], corners[5], u.x);
    const float x11 = lerp(corners[6], corners[7], u.x);
    return lerp(lerp(x00, x10, u.y), lerp(x01, x11, u.y), u.z);
}

/// Tileable fBm, octaves finer than `limit` cells dropped.
float fbm(float3 p, int frequency, int octaves, float gain, int limit) {
    float sum = 0.0;
    float amplitude = 1.0;
    float total = 0.0;
    int f = frequency;
    for (int o = 0; o < octaves; ++o) {
        total += amplitude;
        if (f <= limit) {
            sum += perlin(p, f) * amplitude;
        }
        amplitude *= gain;
        f *= 2;
    }
    return sum / total;
}

[shader("compute")]
[numthreads(4, 4, 4)]
void cloud_noise_shape(uint3 id: SV_DispatchThreadID) {
    const uint n = params.extent.x;
    if (any(id >= uint3(n, n, n))) {
        return;
    }
    const float3 p = (float3(id) + 0.5) / float(n);
    // Billowy Perlin fBm (folded at zero), dilated by Worley cells: rounded, connected billows.
    float pn = fbm(p, 4, 4, 0.5, 64) * 0.5 + 0.5;
    pn = abs(pn * 2.0 - 1.0);
    const float cells = worley_fbm(p, 4, 0u);
    const float perlin_worley = saturate(remap(pn, 0.0, 1.0, cells, 1.0));
    params.out_volume[id] =
        float4(perlin_worley, worley_fbm(p, 8, 10u), worley_fbm(p, 16, 20u), worley_fbm(p, 32, 30u));
}

[shader("compute")]
[numthreads(4, 4, 4)]
void cloud_noise_detail(uint3 id: SV_DispatchThreadID) {
    const uint n = params.extent.x;
    if (any(id >= uint3(n, n, n))) {
        return;
    }
    const float3 p = (float3(id) + 0.5) / float(n);
    params.out_volume[id] = float4(worley_fbm(p, 2, 40u), worley_fbm(p, 4, 50u), worley_fbm(p, 8, 60u), 1.0);
}

/// The outline of cumulus fields (the owner's formation_value, in 3D): thresholded fractal noise with a power-law
/// spread of sizes, clusters and gaps, domain-warped into ragged outlines, rounded by cellular noise.
float formation_value(float3 p, uint salt, float shift, int limit) {
    const float3 warp = float3(fbm(p + shift + 0.11, 3, 4, 0.5, limit), fbm(p + shift + 0.53, 3, 4, 0.5, limit),
                               fbm(p + shift + 0.29, 3, 4, 0.5, limit));
    const float3 w = p + warp * 0.06;
    const float3 warp2 = float3(fbm(w + shift + 0.71, 12, 3, 0.5, limit), fbm(w + shift + 0.83, 12, 3, 0.5, limit),
                                fbm(w + shift + 0.37, 12, 3, 0.5, limit));
    const float3 v = w + warp2 * 0.012;
    const float fractal = fbm(v + shift, 4, 6, 0.6, limit) * 0.9 + 0.5;
    const float cells = worley(v, 20, salt) * 0.65 + worley(v, 40, salt + 1u) * 0.35;
    return saturate(fractal * 0.72 + cells * 0.28);
}

/// A mip of the formations: the mean of eight texels of the one above (params.formation is that mip's view).
[shader("compute")]
[numthreads(4, 4, 4)]
void cloud_noise_downsample(uint3 id: SV_DispatchThreadID) {
    const uint n = params.extent.x;
    if (any(id >= uint3(n, n, n))) {
        return;
    }
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    for (uint k = 0; k < 8; ++k) {
        const int3 o = int3(int(k & 1u), int((k >> 1) & 1u), int((k >> 2) & 1u));
        sum += params.formation.Load(int4(int3(id) * 2 + o, 0));
    }
    params.out_volume[id] = sum * 0.125;
}

[shader("compute")]
[numthreads(4, 4, 4)]
void cloud_noise_formation(uint3 id: SV_DispatchThreadID) {
    const uint n = params.extent.x;
    if (any(id >= uint3(n, n, n))) {
        return;
    }
    const float3 p = (float3(id) + 0.5) / float(n);
    const int limit = int(n) / 3;
    const float a = formation_value(p, 70u, 0.0, limit);
    const float b = formation_value(p, 80u, 0.5, limit);
    // A smooth large-scale field for the coverage's clusters.
    const float large = saturate(fbm(p, 2, 3, 0.5, limit) * 0.9 + 0.5);
    params.out_volume[id] = float4(a, b, large, 1.0);
}
