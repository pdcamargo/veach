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
//   cloud_composite    the clouds over the image (after temporal AA and the space backdrop, before bloom)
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
    float4 uniform_column;   ///< cover, kind, rain, storm where no map reaches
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
    float4 local_e1;
    float4 local_e2;
    float4 aurora_pole;      ///< xyz: body-fixed north magnetic pole; w: intensity
    float4 aurora;           ///< x: activity, y: oval latitude (rad), z: speed, w: unused
    float4 aurora_green;
    float4 aurora_red;
    float4 shadow_center;    ///< xyz: the shadow map's center from the camera (render, m); w: its near level's side (m)
    float4 shadow_u;         ///< w: its far level's side (m)
    float4 shadow_v;
    float4 evolve;           ///< x: the formations' crossfade (0..1), y: boil (m, wrapped), z: exposure, w: 1 = auto
    float4 far_layer;        ///< x: camera height where the 2D layer starts, y: where it is all, z: pixel angle
    uint4 size;              ///< march width, height; full width, height
    uint4 info;              ///< x: frame, y: 1 = history valid, z: flags, w: downscale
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
    DescriptorHandle<Texture2D<float>> distance;
    DescriptorHandle<Texture2D<float4>> history;
    DescriptorHandle<Texture2D<float>> history_distance;
    DescriptorHandle<RWTexture2D<float4>> out_color;
    DescriptorHandle<RWTexture2D<float>> out_distance;
    DescriptorHandle<RWTexture3D<float4>> out_volume;
    DescriptorHandle<SamplerState> repeat;
    DescriptorHandle<SamplerState> clamp;
    uint4 extent;  ///< the kernel's grid (and for the bakes, the volume's size)
};
[[vk::push_constant]] ConstantBuffer<CloudParams> params;

static const float cloud_pi = 3.14159265358979;
static const float sky_distance = 1.0e8;
static const uint flag_debug_weather = 1u;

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
    float storm;
    float base;
    float top;
};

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
            const float2 uv = g * (c.center.w / c.local_center.w) + 0.5;
            const float edge = max(abs(uv.x - 0.5), abs(uv.y - 0.5));
            if (edge < 0.5) {
                const float k = 1.0 - smoothstep(0.38, 0.5, edge);
                w = lerp(w, params.local_weather.SampleLevel(params.clamp, uv, 0.0), k);
                h = lerp(h, params.local_heights.SampleLevel(params.clamp, uv, 0.0), k);
            }
        }
    }
    Column col;
    col.cover = c.overrides.x >= 0.0 ? c.overrides.x : saturate(w.x + c.overrides.w);
    col.kind = c.overrides.y >= 0.0 ? c.overrides.y : w.y;
    col.rain = c.overrides.z >= 0.0 ? c.overrides.z : w.z;
    col.storm = w.w;
    col.base = c.overrides2.x >= 0.0 ? c.overrides2.x : h.x;
    col.top = c.overrides2.y >= 0.0 ? col.base + c.overrides2.y : max(h.y, col.base + 200.0 * c.layer.w);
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

/// The large-scale field (0..1, about 0.5 on average): where a weather's coverage clusters into fields and gaps, at
/// 2.5, 6 and 15 formation periods (aperiodic; it moves with the wind).
float large_field(CloudGpu c, float3 a) {
    const float3 q = a / c.wrapped.w;
    return value3(q / 2.5, 11u) * 0.5 + value3(q / 6.0, 13u) * 0.3 + value3(q / 15.0, 17u) * 0.2;
}

/// The coverage of a column after the large-scale field: clusters at low cover, a closed deck at high cover, nothing at
/// none.
float local_cover(CloudGpu c, Point pt, float cover) {
    if (cover <= 0.001) {
        return 0.0;
    }
    const float m = large_field(c, pt.a);
    return saturate(cover + (m - 0.5) * 2.4 * sqrt(cover * (1.0 - cover)));
}

/// The height of a column's top above the base, by kind and by how deep inside its formation the column is (edges
/// shallow, interiors domed; stratocumulus thin and wide, congestus towers).
float profile_top(float strength, float kind, float depth, float hs) {
    const float s = saturate(strength);
    const float stratus = min(depth, 700.0 * hs) * (0.3 + 0.7 * sqrt(s));
    const float cumulus = min(depth, 4000.0 * hs) * (0.08 + 0.92 * pow(s, 0.75));
    const float tower = depth * (0.08 + 0.35 * sqrt(s) + 0.57 * pow(s, 2.5));
    const float flat = 1.0 - smoothstep(0.15, 0.4, kind);
    const float towering = smoothstep(0.6, 0.9, kind);
    return lerp(lerp(cumulus, stratus, flat), tower, towering);
}

/// Cloud density (x, about 0..2) at a point and its height share in its cloud (y), with `detail` 0..1 for the
/// erosion noise (0 is cheap: two reads).
float2 cloud_density(CloudGpu c, Point pt, Column col, float detail) {
    const float hs = c.layer.w;
    const float cover = local_cover(c, pt, col.cover);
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
    const float3 q_col = pt.q - pt.up * pt.alt - wind_dir * (max(above_base, 0.0) * lean);
    const float formation = formation_at(c, q_col);
    const float threshold = lerp(0.72, 0.2, cover);
    float strength = (formation - threshold) / max(1.0 - threshold, 0.1);
    if (strength < -0.15) {
        return float2(0.0, 0.0);
    }
    // One read of 3D noise erodes the outline differently at every height: shapes, not extrusions of a 2D map.
    const float3 q = pt.q + pt.up * c.evolve.y;
    const float4 shape = params.shape.SampleLevel(params.repeat, q * (8.0 / c.wrapped.w), 0.0);
    strength -= (1.0 - shape.r) * 0.22 * (1.0 - saturate(strength)) + (0.5 - shape.g) * 0.08;
    if (strength <= 0.0) {
        return float2(0.0, 0.0);
    }
    const float top = profile_top(strength, col.kind, depth, hs) * (0.8 + 0.4 * shape.g);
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
        return float2(0.0, 0.0);
    }
    const float h = saturate(above_base / max(top, 1.0));
    float d = smoothstep(lift, lift + 30.0 * hs, above_base) * smoothstep(0.0, max(top * 0.2, 40.0 * hs), top - above_base) *
              smoothstep(0.0, 0.22, strength);
    if (detail > 0.0) {
        // Billows on top, wisps at the base. The shape's own octaves swirl the detail so billows are not on a grid.
        const float3 swirl = (shape.gba - 0.5) * 0.35;
        const float3 dn = params.detail.SampleLevel(params.repeat, q * (64.0 / c.wrapped.w) + swirl, 0.0).rgb;
        const float fbm = dn.r * 0.625 + dn.g * 0.25 + dn.b * 0.125;
        const float m = lerp(fbm, 1.0 - fbm, saturate(h * 3.0));
        d = remap(d, m * 0.6 * detail, 1.0, 0.0, 1.0);
    }
    float density = saturate(d * 3.0) * (1.0 + col.rain);
    // Cumulonimbus anvils spread near the top: Nubis-style noise past the formation's outline.
    const float anvil = smoothstep(0.82, 0.95, col.kind) * remap01(above_base / max(depth, 1.0), 0.65, 0.85) *
                        (1.0 - remap01(above_base / max(depth, 1.0), 0.95, 1.0));
    if (anvil > 0.0) {
        const float low = shape.g * 0.625 + shape.b * 0.25 + shape.a * 0.125;
        const float base = saturate((remap(shape.r, low - 1.0, 1.0, 0.0, 1.0) - 0.55) / 0.4);
        density = max(density, saturate(remap(base, 1.0 - cover, 1.0, 0.0, 1.0) * 4.0) * anvil);
    }
    return float2(density, h);
}

/// Extinction per meter at density 1: 0.05 /m at s_a = 1 (the owner's), times 1/s_a so a cloud's optical depth is
/// the same at every scale.
float cloud_extinction(CloudGpu c) {
    return 0.05 * c.look.x / max(c.layer.w, 1e-3);
}

/// Optical depth toward the light from `p` (render, camera-relative): the whole way (x) and the first two steps (y:
/// how deep the point lies under the sunward surface, for powder).
float2 light_depths(CloudGpu c, float3 p, float3 l, float offset, float detail) {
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
        tau += cloud_density(c, pt, column_at(c, pt.up), i < 2 ? detail : 0.0).x * stride;
        if (i == 1) {
            near = tau;
        }
        t += stride;
        stride *= 1.7;
    }
    const float3 far = p + l * (t + stride);
    const Point pf = point_at(c, far);
    if (pf.alt < c.layer.y) {
        tau += cloud_density(c, pf, column_at(c, pf.up), 0.0).x * stride;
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

/// The aurora's emission (nits per meter) at body-fixed unit direction `up`, `alt` m above the ground: curtains on
/// the ovals, rays along them, green low, red high, violet at the lower edge.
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
    const float width = 0.025 + 0.05 * activity;
    // Curtains: a few folded lines along the oval, each drifting slowly.
    const float salt = sin_lat > 0.0 ? 0.0 : 37.0;
    float curtains = 0.0;
    [unroll]
    for (uint k = 0; k < 3; ++k) {
        const float fk = float(k);
        const float fold = (value2(float2(lon * 6.0 + t * 0.01 * (fk + 1.0), fk * 7.1 + salt), 5u + k) - 0.5) * 0.06 +
                           (value2(float2(lon * 23.0 - t * 0.03, fk * 3.3 + salt), 11u + k) - 0.5) * 0.015;
        const float centre = oval + (fk - 1.0) * width * 0.9 + fold;
        const float thin = 0.004 + 0.004 * fk;
        const float x = (lat - centre) / thin;
        const float strength = value2(float2(lon * 4.0 + t * 0.004, fk * 13.0 + salt), 17u + k);
        curtains += exp(-x * x) * smoothstep(0.25, 0.75, strength);
    }
    // Rays: fine vertical striations along the curtain, flickering.
    const float rays = 0.45 + 0.55 * value2(float2(lon * 900.0, t * 0.6), 23u) * value2(float2(lon * 260.0, t * 0.2), 29u);
    // The lower edge is sharp near 100 km; green fades over tens of km, red lives above 200 km.
    const float bottom = 95.0 + 10.0 * (1.0 - activity);
    const float green = smoothstep(bottom - 4.0, bottom + 2.0, km) * exp(-max(km - bottom, 0.0) / 35.0);
    const float red = smoothstep(150.0, 230.0, km) * exp(-max(km - 230.0, 0.0) / 60.0) * (0.35 + 0.65 * activity);
    const float violet = smoothstep(bottom - 6.0, bottom, km) * (1.0 - smoothstep(bottom, bottom + 6.0, km));
    const float3 color = c.aurora_green.xyz * green + c.aurora_red.xyz * red + float3(0.45, 0.2, 1.0) * violet * 0.6;
    // A bright display: about 0.1 nits through ~40 km of curtain, so 2.5e-6 nits/m at s_a = 1 (scaled to keep the
    // brightness when the air is thinner).
    return color * curtains * rays * (8.0e-6 / hs) * c.aurora_pole.w * (0.6 + 0.8 * activity);
}

// ---- the march -------------------------------------------------------------------------------------------------------

struct Marched {
    float4 color;    ///< premultiplied radiance (nits) with the air in front, opacity
    float distance;  ///< opacity-weighted distance (m)
};

/// What the 2D layer shows along `d` (from far away): the formations' coverage on the sphere half-way up the layer,
/// as an optically thick slab lit by the light and the sky.
Marched far_layer(SkyFrame s, CloudGpu c, float3 d, float2 uv, float pixel_angle) {
    Marched out;
    out.color = float4(0.0, 0.0, 0.0, 0.0);
    out.distance = sky_distance;
    const float3 o = -c.center.xyz;
    const float R = c.center.w;
    const float h0 = c.camera_body.w;
    const float mid = c.layer.x + 0.35 * (c.layer.y - c.layer.x);
    const float2 hit = shell(o, d, R, h0, mid);
    const float2 ground = shell(o, d, R, h0, 0.0);
    if (hit.x <= 0.0 || (ground.x > 0.0 && ground.x < hit.x)) {
        return out;
    }
    const float t = hit.x;
    const float3 p = d * t;
    const Point pt = point_at(c, p);
    const Column col = column_at(c, pt.up);
    const float cover = local_cover(c, pt, col.cover);
    // Up close, the formations' outlines; past the formation texel, their mean (the coverage).
    const float footprint = t * pixel_angle;
    const float texel = c.wrapped.w / 128.0;
    const float detail = 1.0 - smoothstep(texel * 0.5, texel * 3.0, footprint);
    float amount = cover;
    if (detail > 0.0) {
        const float threshold = lerp(0.72, 0.2, cover);
        const float strength = (formation_at(c, pt.q - pt.up * pt.alt) - threshold) / max(1.0 - threshold, 0.1);
        amount = lerp(cover, smoothstep(-0.05, 0.25, strength), detail);
    }
    // Optical depth of a column: the layer's thickness times the extinction, thinner for stratus, deeper in storms.
    const float thick = (col.top - col.base) * lerp(0.35, 0.6, col.kind) * cloud_extinction(c) * (1.0 + col.rain);
    const float3 up_render = from_body(c, pt.up);
    const float mu_view = max(abs(dot(d, up_render)), 0.05);
    // The coverage is the share of the area with cloud: it scales the opacity, not the depth.
    const float tau = thick;
    const float opacity = amount * (1.0 - exp(-tau / mu_view));
    if (opacity < 1e-3) {
        return out;
    }
    // A thick slab reflects (1 - g) tau / (2 + (1 - g) tau) of the light (two-stream, g = 0.85), diffusely.
    float3 radiance = float3(0.0, 0.0, 0.0);
    for (uint k = 0; k < 2; ++k) {
        const float4 ld = k == 0 ? c.light_dir : c.light2_dir;
        const float4 lc = k == 0 ? c.light_color : c.light2_color;
        if (ld.w <= 0.0) {
            continue;
        }
        const float mu = dot(ld.xyz, up_render);
        const float reflect = 0.15 * tau / (2.0 + 0.15 * tau);
        const float3 e = light_at(s, c, p + up_render * (c.layer.y - mid), ld.xyz, lc.xyz);
        radiance += e * (max(mu, 0.0) * reflect / cloud_pi + 0.02 * smoothstep(-0.05, 0.1, mu) / cloud_pi);
    }
    float3 above;
    float3 below;
    float3 side;
    sky_light(s, p, above, below, side);
    radiance += above * 0.9;
    radiance *= opacity;
    out.distance = t;
    const float4 air = aerial_perspective(s, d, uv, t);
    out.color = float4(radiance * air.a + air.rgb * opacity, opacity);
    return out;
}

/// The clouds along `d` up to `limit` (m), the cirrus behind them and the aurora behind both.
Marched march_clouds(SkyFrame s, CloudGpu c, float3 d, float limit, float offset, float2 uv, float pixel_angle,
                     bool volumetric) {
    Marched out;
    out.color = float4(0.0, 0.0, 0.0, 0.0);
    out.distance = sky_distance;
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
    if (end > start && c.light_dir.w >= 0.0) {
        const float3 l = c.light_dir.xyz;
        const float cos_theta = dot(d, l);
        const float mie = cloud_phase(cos_theta);
        // Multiply scattered light keeps a forward lobe and a weaker back lobe.
        const float diffuse_phase = lerp(henyey_greenstein(cos_theta, -0.3), henyey_greenstein(cos_theta, 0.6), 0.6);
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
            const float stride = clamp(max(t * 0.008, (t - start) * 0.03), min_step, max_step);
            const float3 p = d * t;
            const Point pt = point_at(c, p);
            const Column col = column_at(c, pt.up);
            const float cheap = cloud_density(c, pt, col, 0.0).x;
            if (fine == 0) {
                if (cheap > 0.0) {
                    fine = 4;
                    t = max(start, t - stride * 2.0);
                } else {
                    t += stride * 2.5;
                }
                continue;
            }
            if (cheap > 0.0) {
                fine = 4;
                // Detail fades where a pixel covers more cloud than the noise resolves.
                const float footprint = t * pixel_angle;
                const float lod = 1.0 - smoothstep(25.0 * hs, 120.0 * hs, footprint);
                const float2 f = cloud_density(c, pt, col, lod);
                if (f.x > 0.0) {
                    const float sigma = f.x * sigma_unit;
                    const float2 depths = light_depths(c, p, l, offset, lod);
                    const float tau = depths.x;
                    const float single = mie * exp(-tau);
                    // Beer-powder: with the light behind the viewer the crevices between billows are dark; toward it
                    // the edges glow instead.
                    const float powder = 1.0 - exp(-2.0 * depths.y);
                    const float powder_view = lerp(powder, 1.0, saturate(cos_theta));
                    // Light that crossed a thick cloud has forgotten its direction: the forward lobe fades with depth, so thick
                    // clouds toward the sun are dark with bright rims rather than glowing through.
                    const float phase_here = lerp(diffuse_phase, 1.0 / (4.0 * cloud_pi), saturate(tau / 25.0));
                    const float diffused = 3.2 * phase_here / (1.0 + 0.08 * tau) * powder_view;
                    const float h = f.y;
                    // The sky light a point sees is what the cloud above it lets through: dark bases, lit tops.
                    const float3 up_render = from_body(c, pt.up);
                    const Point ua = point_at(c, p + up_render * (120.0 * hs));
                    const Point ub = point_at(c, p + up_render * (420.0 * hs));
                    const float up_tau = (cloud_density(c, ua, col, 0.0).x * 160.0 * hs +
                                          cloud_density(c, ub, col, 0.0).x * 400.0 * hs) * sigma_unit;
                    const float occluded = exp(-up_tau * 0.12);
                    const float3 ambient = sky_above * lerp(0.25, 1.0, h) * occluded +
                                           (sky_side * 0.3 + sky_below * 0.2) * (1.0 - h) * (1.0 - 0.75 * col.cover);
                    float3 source = light_at(s, c, p, l, c.light_color.xyz) * (single + diffused) + ambient;
                    if (c.light2_dir.w > 0.0) {
                        // The second light without its own march: through the cloud's depth along the vertical.
                        source += light_at(s, c, p, l2, c.light2_color.xyz) * phase2 * 1.6 / (1.0 + 0.08 * tau) *
                                  occluded;
                    }
                    const float segment = exp(-sigma * stride);
                    const float taken = transmittance * (1.0 - segment);
                    radiance += source * taken;
                    met += t * taken;
                    transmittance *= segment;
                }
            } else {
                fine -= 1;
            }
            t += stride;
        }
    }

    float opacity = 1.0 - transmittance;
    if (opacity > 0.001) {
        out.distance = met / opacity;
        const float4 air = aerial_perspective(s, d, uv, out.distance);
        radiance = radiance * air.a + air.rgb * opacity;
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
            const uint steps = 24;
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
            radiance += transmittance * glow * air.a;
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
    const uint2 full = min(uint2(uv * float2(c.size.zw)), c.size.zw - 1u);
    const float limit = scene_distance(c, (float2(full) + 0.5) / float2(c.size.zw), params.depth[full]);
    const float pixel_angle = c.far_layer.z * float(c.info.w);

    Marched m;
    m.color = float4(0.0, 0.0, 0.0, 0.0);
    m.distance = sky_distance;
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
    }
    params.out_color[id.xy] = float4(m.color.rgb * exposure_now(c), m.color.a);
    params.out_distance[id.xy] = m.distance;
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
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const float4 v = params.march[clamp(pixel + int2(x, y), int2(0, 0), size - 1)];
            sum += v;
            squares += v * v;
        }
    }
    const float4 mean = sum / 9.0;
    const float4 deviation = sqrt(max(squares / 9.0 - mean * mean, float4(0.0, 0.0, 0.0, 0.0)));
    const float4 centre = params.march[pixel];
    const float4 current = lerp(centre, mean, 0.1);
    const float met = params.distance[pixel];
    float4 resolved = current;
    float resolved_distance = met;
    if (c.info.y != 0) {
        // Where this texel's clouds were last frame: the camera's motion and the wind's.
        const float2 uv = (float2(pixel) + 0.5) / float2(c.size.xy);
        const float3 d = pixel_ray(c, uv);
        const float3 wind = from_body(c, c.wind.xyz) * (1.0 / 60.0);
        const float3 p = d * min(met, 1.0e7) - (met < 1.0e7 ? wind : float3(0.0, 0.0, 0.0));
        const float4 previous = mul(c.reprojection, float4(p, 1.0));
        if (previous.w > 0.0) {
            const float2 last_uv = float2(previous.x / previous.w * 0.5 + 0.5, 0.5 - previous.y / previous.w * 0.5);
            if (all(last_uv >= 0.0) && all(last_uv <= 1.0)) {
                float4 last = params.history.SampleLevel(params.clamp, last_uv, 0.0);
                // The history was exposed with last frame's exposure.
                if (c.evolve.w > 0.5) {
                    const float4 state = params.exposure_state[0];
                    last.rgb *= state.z > 0.0 ? state.y / state.z : 1.0;
                }
                const float4 clipped = clamp(last, mean - 2.0 * deviation, mean + 2.0 * deviation);
                resolved = lerp(clipped, current, 0.1);
                resolved_distance = lerp(params.history_distance.SampleLevel(params.clamp, last_uv, 0.0), met, 0.25);
                resolved_distance = min(resolved_distance, met < 1.0e7 ? met * 1.5 : resolved_distance);
            }
        }
    }
    params.out_color[id.xy] = resolved;
    params.out_distance[id.xy] = resolved_distance;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cloud_composite(uint3 id: SV_DispatchThreadID) {
    const CloudGpu c = params.cloud[0];
    if (any(id.xy >= c.size.zw)) {
        return;
    }
    const float2 uv = (float2(id.xy) + 0.5) / float2(c.size.zw);
    const float4 clouds = params.history.SampleLevel(params.clamp, uv, 0.0);
    if (clouds.a <= 0.0 && all(clouds.rgb <= 0.0)) {
        return;
    }
    // The nearest of the reduced-resolution distances around the pixel: cloud edges in front of geometry.
    const float2 texel = 1.0 / float2(c.size.xy);
    float near = sky_distance;
    for (uint k = 0; k < 4; ++k) {
        const float2 o = float2(float(k & 1u), float(k >> 1)) - 0.5;
        near = min(near, params.history_distance.SampleLevel(params.clamp, uv + o * texel, 0.0));
    }
    const float scene = scene_distance(c, uv, params.depth[id.xy]);
    if (scene < sky_distance * 0.5 && near > scene * 1.05) {
        return;  // geometry in front of every cloud this pixel's neighbors saw
    }
    const float4 image = params.out_color[id.xy];
    const float3 rgb = clouds.rgb + (1.0 - clouds.a) * image.rgb;
    // The share auto-exposure meters (alpha, after the space backdrop): the clouds and what of the image they let
    // through.
    const float3 luma = float3(0.2126, 0.7152, 0.0722);
    const float total = dot(rgb, luma);
    const float metered = dot(clouds.rgb, luma) + (1.0 - clouds.a) * dot(image.rgb, luma) * saturate(image.a);
    params.out_color[id.xy] =
        float4(min(rgb, float3(65504.0, 65504.0, 65504.0)), total > 0.0 ? saturate(metered / total) : 1.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cloud_shadow(uint3 id: SV_DispatchThreadID) {
    const CloudGpu c = params.cloud[0];
    // Two levels side by side: the near one (left half) and the far one (right half).
    const uint n = params.extent.x;
    if (any(id.xy >= uint2(2 * n, n))) {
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
    if (c.look.w > 0.5 && c.light_dir.w > 0.0) {
        // Toward the light through the layer.
        const float mu = max(dot(l, up), 0.05);
        const float floor_alt = max(c.layer.x - 500.0 * c.layer.w, 0.0);
        const float t0 = floor_alt / mu;
        const float t1 = c.layer.y / mu;
        const uint steps = 20;
        const float dt = (t1 - t0) / float(steps);
        float tau = 0.0;
        for (uint i = 0; i < steps; ++i) {
            const float3 p = ground + l * (t0 + (float(i) + 0.5) * dt);
            const Point pt = point_at(c, p);
            tau += cloud_density(c, pt, column_at(c, pt.up), 0.0).x * dt;
        }
        tau *= sigma_unit;
        // Light scattered forward through thin cloud still lands: a softer Beer for the direct part, and what diffuses
        // through (two-stream, g = 0.85) for the rest.
        direct = exp(-tau * 0.6);
        diffuse = max(1.0 / (1.0 + 0.11 * tau) - direct, 0.0);
        // The sky's light through the cloud overhead.
        const float v0 = floor_alt;
        const float vdt = (c.layer.y - v0) / 10.0;
        float tau_v = 0.0;
        for (uint j = 0; j < 10; ++j) {
            const float3 p = ground + up * (v0 + (float(j) + 0.5) * vdt);
            const Point pt = point_at(c, p);
            tau_v += cloud_density(c, pt, column_at(c, pt.up), 0.0).x * vdt;
        }
        sky = 1.0 / (1.0 + 0.11 * tau_v * sigma_unit);
    }
    params.out_color[id.xy] = float4(direct, diffuse, sky, 1.0);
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
