// Lakes and rivers (docs/adr/0151-lakes-and-rivers-from-drainage.md; render/inland_water.hpp, src/inland_water.cpp):
// fresh water drawn in the transparent stage from a module's meshes at the water's surface.
//
//   inland_vs, inland_fs  a patch's triangles; the water's light: the sky's reflection and what stands on the banks
//                         (a short screen-space march), the sun's glint off ripples that drift with the wind on a lake
//                         and run with the current on a river (a flow map of two phases), refraction of the bottom
//                         through water that absorbs and scatters by its depth (clear and green-blue in a lake, more
//                         sediment in a river), foam where the current is fast, rain's rings, and the last
//                         centimeters fading into the ground
//
// Layouts match render::InlandConstants, InlandPatch and InlandParams (src/inland_water.cpp).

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
import veach.surface_weather;

static const float inland_pi = 3.14159265358979323846;
static const uint inland_auto_exposure = 1u;  ///< params.flags: the pre-exposure is exposure_state[0].y
static const uint inland_opaque_copy = 2u;    ///< params.flags: opaque_radiance and opaque_depth are bound
static const uint forward_surface = 0x80000000u;
static const float fp16_max = 65504.0;
static const float flow_period = 2.0;  ///< s: each phase of the flow map

struct InlandConstants {
    float4x4 view_projection;           ///< jittered
    float4x4 previous_view_projection;  ///< last frame's, without jitter
    float4x4 inverse_view_projection;   ///< of the jittered one
    float4 camera_position;             ///< render space; w: the camera's exposure
    float4 viewport;                    ///< xy: this frame's jitter in UV; zw: 1 / the target's size
    float4 time;                        ///< x: seconds (wrapped every 1000 s); y: wind speed (m/s)
    float4 look;                        ///< x foam, y ripples, z clarity
    float4 tint;                        ///< xyz: times the water's color
    float4 lake_absorption;             ///< per meter; w: the lake's scatter share
    float4 lake_backscatter;
    float4 river_absorption;
    float4 river_backscatter;
};

struct InlandPatch {
    float4 origin;  ///< render space
    float4 axes[3];  ///< columns: the body's axes in render space
    float4 east;    ///< body axes: the patch's east (the ripples' chart)
    float4 north;
    float4 wind;    ///< xy: where the wind blows to, in (east, north)
};

struct InlandParams {
    DescriptorHandle<StructuredBuffer<InlandConstants>> constants;
    DescriptorHandle<StructuredBuffer<InlandPatch>> patches;
    DescriptorHandle<StructuredBuffer<float4>> vertices;  ///< three per vertex (render::InlandWaterMesh)
    DescriptorHandle<StructuredBuffer<uint>> indices;     ///< three per triangle
    DescriptorHandle<Texture2D<float4>> opaque_radiance;
    DescriptorHandle<Texture2D<float>> opaque_depth;
    DescriptorHandle<StructuredBuffer<SkyFrame>> sky;
    DescriptorHandle<StructuredBuffer<LightRecord>> lights;
    DescriptorHandle<StructuredBuffer<ShadowFrame>> shadows;
    DescriptorHandle<StructuredBuffer<float4>> exposure_state;
    uint patch;
    uint flags;
    uint light_count;
    uint surface_id;
};
[[vk::push_constant]] ConstantBuffer<InlandParams> params;

float3 to_render(InlandPatch p, float3 v) {
    return p.axes[0].xyz * v.x + p.axes[1].xyz * v.y + p.axes[2].xyz * v.z;
}

// ---- noise ----------------------------------------------------------------------------------------------------------

uint inland_hash(int2 p) {
    uint h = uint(p.x) * 0x8da6b343u ^ uint(p.y) * 0xd8163841u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

/// Value noise in [-1, 1] and its gradient (quintic interpolation).
float3 noise_d(float2 p) {
    const float2 i = floor(p);
    const float2 f = p - i;
    const float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    const float2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    const int2 c = int2(i);
    const float a = float(inland_hash(c) & 0xFFFFu) / 32767.5 - 1.0;
    const float b = float(inland_hash(c + int2(1, 0)) & 0xFFFFu) / 32767.5 - 1.0;
    const float d = float(inland_hash(c + int2(0, 1)) & 0xFFFFu) / 32767.5 - 1.0;
    const float e = float(inland_hash(c + int2(1, 1)) & 0xFFFFu) / 32767.5 - 1.0;
    const float k1 = b - a;
    const float k2 = d - a;
    const float k4 = a - b - d + e;
    return float3(a + k1 * u.x + k2 * u.y + k4 * u.x * u.y, du * float2(k1 + k4 * u.y, k2 + k4 * u.x));
}

/// The ripples' slope (d height / d x, d y) at chart meters `x`: octaves from `wavelength` down, each faded before
/// its waves are smaller than a few pixels (`footprint`, m) so they never alias; `stretch` lengthens them along +x
/// (the current's direction in a river's chart). w of the result's z: the share of the slopes left out (roughness).
float3 ripple_slope(float2 x, float wavelength, float stretch, float time, float speed, float footprint) {
    float2 slope = float2(0.0, 0.0);
    float scale = 1.0 / wavelength;
    float amplitude = 1.0;
    float total = 0.0;
    float drawn = 0.0;
    const float2 q = float2(x.x / stretch, x.y);
    for (uint o = 0; o < 4; ++o) {
        const float seen = 1.0 - smoothstep(0.12, 0.45, footprint * scale);
        const float weight = amplitude * scale;
        total += weight;
        if (seen > 0.0) {
            const float2 drift = float2(time * speed * scale * 0.7, -time * speed * scale * 0.4);
            const float3 n = noise_d(q * scale + drift + float2(17.3, 5.1) * float(o));
            slope += n.yz * weight * seen * float2(1.0 / stretch, 1.0);
            drawn += weight * seen;
        }
        scale *= 2.03;
        amplitude *= 0.45;
    }
    return float3(slope, 1.0 - drawn / total);
}

/// Schlick's Fresnel for water (F0 = 0.02).
float water_fresnel(float cos_theta) {
    const float m = 1.0 - saturate(cos_theta);
    const float m2 = m * m;
    return 0.02 + 0.98 * m2 * m2 * m;
}

/// The sun's glint off the slopes not drawn: an isotropic Gaussian distribution of facets of mean square slope
/// `variance` around `n` (Cox and Munk's shape, as the sea's), f × cos per unit irradiance.
float glint(float3 n, float3 v, float3 l, float variance) {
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
    const float tan2 = (1.0 - n_dot_h * n_dot_h) / (n_dot_h * n_dot_h);
    const float cos2 = n_dot_h * n_dot_h;
    const float d = exp(-0.5 * tan2 / variance) / (2.0 * inland_pi * variance * cos2 * cos2);
    return d * water_fresnel(dot(v, h)) / (4.0 * n_dot_v);
}

// ---- the surface ----------------------------------------------------------------------------------------------------

struct InlandVertex {
    float4 position : SV_Position;
    float4 world : TEXCOORD0;     ///< render space; w: the water's depth (m)
    float4 up : TEXCOORD1;        ///< render space; w: the flow's speed (m/s)
    float4 flow : TEXCOORD2;      ///< render space unit direction; w: 1 on a river
    float4 previous : TEXCOORD3;  ///< clip position last frame
    float4 chart : TEXCOORD4;     ///< xy: the patch's chart (m, east and north); zw: the flow in it (m/s)
    float3 sky_down : TEXCOORD5;  ///< the sky's light on a white upward face (E / π)
};

[shader("vertex")]
InlandVertex inland_vs(uint index: SV_VertexID) {
    const InlandConstants c = params.constants[0];
    const uint vertex = params.indices[index];
    const InlandPatch patch = params.patches[params.patch];
    const float4 p0 = params.vertices[vertex * 3];
    const float4 p1 = params.vertices[vertex * 3 + 1];
    const float4 p2 = params.vertices[vertex * 3 + 2];
    const float3 world = patch.origin.xyz + to_render(patch, p0.xyz);
    InlandVertex out;
    out.position = mul(c.view_projection, float4(world, 1.0));
    out.world = float4(world, p0.w);
    out.up = float4(normalize(to_render(patch, p1.xyz)), p1.w);
    out.flow = float4(to_render(patch, p2.xyz), p2.w);
    out.previous = mul(c.previous_view_projection, float4(world, 1.0));
    out.chart = float4(dot(p0.xyz, patch.east.xyz), dot(p0.xyz, patch.north.xyz),
                       dot(p2.xyz, patch.east.xyz) * p1.w, dot(p2.xyz, patch.north.xyz) * p1.w);
    const SkyFrame sky = params.sky[0];
    AmbientSurface above;
    above.position = world;
    above.normal = out.up.xyz;
    above.view = above.normal;
    above.diffuse = float3(1.0, 1.0, 1.0);
    above.f0 = float3(0.0, 0.0, 0.0);
    above.roughness = 1.0;
    above.occlusion = 1.0;
    above.distance = length(world - c.camera_position.xyz);
    above.sky = sky_occlusion_open();
    above.transmission = float3(0.0, 0.0, 0.0);
    out.sky_down = ambient_light(sky, c.camera_position.xyz, above);
    return out;
}

struct InlandOut {
    float4 radiance : SV_Target0;
    float2 motion : SV_Target1;
    uint2 visibility : SV_Target2;
};

/// Render-space position of a pixel at reverse-Z depth `z`.
float3 unproject(InlandConstants c, float2 uv, float z) {
    const float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
    const float4 p = mul(c.inverse_view_projection, clip);
    return p.xyz / p.w;
}

/// The banks and what stands on them in the mirror: a march along the reflected ray through the opaque depth, steps
/// growing with distance. w: how much of it was found (0: the sky).
float4 reflect_scene(InlandConstants c, float3 p, float3 r, float exposure) {
    if ((params.flags & inland_opaque_copy) == 0) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    const Texture2D<float> depth_tex = params.opaque_depth;
    const Texture2D<float4> color_tex = params.opaque_radiance;
    const SkyFrame sky = params.sky[0];
    float t = 0.5;
    float3 last = p;
    for (uint i = 0; i < 28; ++i) {
        const float3 q = p + r * t;
        const float4 clip = mul(c.view_projection, float4(q, 1.0));
        if (clip.w <= 0.0) {
            break;
        }
        const float3 ndc = clip.xyz / clip.w;
        const float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (any(uv < 0.0) || any(uv > 1.0)) {
            break;
        }
        const float scene = depth_tex.SampleLevel(sky.linear_clamp, uv, 0.0);
        // Reverse-Z: the scene is in front of the ray's point where its depth is larger.
        if (scene > ndc.z && scene > 0.0) {
            const float3 hit = unproject(c, uv, scene);
            const float thickness = max(t * 0.15, 1.0);
            if (length(hit - q) < thickness + length(q - last)) {
                const float2 edge = smoothstep(0.0, 0.08, uv) * smoothstep(0.0, 0.08, 1.0 - uv);
                const float3 color = color_tex.SampleLevel(sky.linear_clamp, uv, 0.0).rgb / max(exposure, 1e-12);
                return float4(color, edge.x * edge.y * (1.0 - smoothstep(0.6, 1.0, float(i) / 28.0)));
            }
            break;
        }
        last = q;
        t *= 1.32;
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}

[shader("fragment")]
InlandOut inland_fs(InlandVertex in) {
    const InlandConstants c = params.constants[0];
    const InlandPatch patch = params.patches[params.patch];
    veach_scene.lights = params.lights;
    veach_scene.light_count = params.light_count;
    veach_scene.emissive_count = 0;
    veach_scene.emissive_total_weight = 0.0;
    veach_scene.flags = 0;
    const SkyFrame sky = params.sky[0];
    const float exposure =
        (params.flags & inland_auto_exposure) != 0 ? params.exposure_state[0].y : c.camera_position.w;
    const float3 origin = c.camera_position.xyz;
    const float3 p = in.world.xyz;
    const float distance = length(p - origin);
    const float3 view = (origin - p) / max(distance, 1e-6);
    const float2 uv = in.position.xy * c.viewport.zw;
    const float footprint = max(length(ddx(p)), length(ddy(p)));
    const float3 up = normalize(in.up.xyz);
    const float speed = in.up.w;
    const float river = saturate(in.flow.w);
    const float4 air = aerial_perspective(sky, -view, uv, distance);
    // Far away the drawn terrain is coarser than the banks the surface reaches under: there the shoreline is the
    // water's own depth (interpolated between the map's nodes), not where the coarse ground happens to meet it.
    if (in.world.w < -0.05 && distance > 250.0) {
        discard;
    }

    // ---- ripples: on a lake they drift with the wind; on a river they run with the current, the pattern carried
    // along it in two phases half a period apart and blended so neither's reset shows.
    const float3 east = to_render(patch, patch.east.xyz);
    const float3 north = to_render(patch, patch.north.xyz);
    const float2 x = in.chart.xy;
    const float time = c.time.x;
    const float wind = c.time.y;
    const float fine = 1.0 - smoothstep(0.02, 0.12, footprint);
    float2 slope = float2(0.0, 0.0);
    float unseen = 0.0;  // the share of the ripples' slopes too small to draw here: roughness instead
    {
        // The wind's ripples, everywhere, in the wind's direction.
        const float2 w = patch.wind.xy;
        const float2 along = length(w) > 1e-4 ? normalize(w) : float2(1.0, 0.0);
        const float2 wx = float2(dot(x, along), dot(x, float2(-along.y, along.x)));
        const float3 r3 = ripple_slope(wx, 1.6, 1.4, time, 0.25 + 0.05 * wind, footprint);
        const float2 s = r3.xy;
        unseen = r3.z;
        const float lake_strength = (0.012 + 0.01 * min(wind, 8.0)) * (1.0 - 0.6 * river);
        slope += float2(s.x * along.x - s.y * along.y, s.x * along.y + s.y * along.x) * lake_strength;
    }
    if (river > 0.0 && speed > 0.0) {
        const float2 f = in.chart.zw;
        const float phase0 = frac(time / flow_period);
        const float phase1 = frac(time / flow_period + 0.5);
        const float w0 = 1.0 - abs(2.0 * phase0 - 1.0);
        float2 s = float2(0.0, 0.0);
        for (uint k = 0; k < 2; ++k) {
            const float phase = k == 0 ? phase0 : phase1;
            const float2 moved = x - f * (phase * flow_period) + float(k) * float2(7.1, 3.3);
            // In the chart's own axes: turning them to the current, which changes from vertex to vertex, would
            // shear the pattern into chevrons kilometers from the chart's origin.
            const float2 sk = ripple_slope(moved, 0.9, 1.0, 0.0, 0.0, footprint).xy;
            s += sk * (k == 0 ? w0 : 1.0 - w0);
        }
        slope += s * (0.02 + 0.02 * min(speed, 3.0)) * river;
    }
    slope *= c.look.y * lerp(0.35, 1.0, fine);
    // Rain: rings where drops land.
    float rain_variance = 0.0;
    if (sky.weather_origin.w > 0.5 && sky.weather_state.w > 0.0) {
        const float rain = sky.weather_state.w;
        const float rings = saturate(1.0 - footprint / 0.03) * sky.weather_look.y * rain;
        if (rings > 0.0) {
            const float rate = saturate(0.25 + rain);
            slope += (weather_rings(x, 0.42, 0.75, sky.weather_look.w, rate, 31u) +
                      weather_rings(x + float2(0.17, 0.31), 0.31, 0.6, sky.weather_look.w, rate, 47u)) *
                     (0.3 * rings);
        }
        rain_variance = 0.004 * rain * (1.0 - rings);
    }
    float3 normal = normalize(up - east * slope.x - north * slope.y);
    const float n_dot_v_raw = dot(normal, view);
    if (n_dot_v_raw < 0.02) {
        normal = normalize(normal + view * (0.02 - n_dot_v_raw));
    }
    const float n_dot_v = max(dot(normal, view), 1e-3);
    const float fresnel = water_fresnel(n_dot_v);
    const float variance = 0.002 + 0.0012 * min(wind, 10.0) + 0.004 * river * min(speed, 3.0) + rain_variance +
                           0.012 * unseen;

    // ---- what is behind the surface: the opaque image, refracted, through the water.
    const bool have_copy = (params.flags & inland_opaque_copy) != 0;
    float3 bottom = float3(0.0, 0.0, 0.0);
    float path = 1e3;
    float bottom_depth = 1e3;
    float here_depth = 1e3;  // the ground straight behind this pixel, under the surface (m)
    if (have_copy) {
        const Texture2D<float> depth_tex = params.opaque_depth;
        const Texture2D<float4> color_tex = params.opaque_radiance;
        const float z_here = depth_tex.SampleLevel(sky.linear_clamp, uv, 0.0);
        if (z_here > 0.0) {
            here_depth = max(dot(p - unproject(c, uv, z_here), up), 0.0);
        }
        const float3 tilt = normal - up * dot(normal, up);
        const float4 right_clip = mul(c.view_projection, float4(p + tilt * min(here_depth, 4.0) * 0.25, 1.0));
        const float4 here_clip = mul(c.view_projection, float4(p, 1.0));
        const float2 raw_shift = (right_clip.xy / right_clip.w - here_clip.xy / here_clip.w) * float2(0.5, -0.5);
        const float2 shift = raw_shift * min(1.0, 0.015 / max(length(raw_shift), 1e-6));
        float2 ruv = clamp(uv + shift, c.viewport.zw, 1.0 - c.viewport.zw);
        float z = depth_tex.SampleLevel(sky.linear_clamp, ruv, 0.0);
        if (z >= in.position.z) {  // in front of the water there: no refraction
            ruv = uv;
            z = z_here;
        }
        bottom = color_tex.SampleLevel(sky.linear_clamp, ruv, 0.0).rgb / max(exposure, 1e-12);
        bottom = max((bottom - air.rgb) / max(air.a, 1e-3), float3(0.0, 0.0, 0.0));
        if (z > 0.0) {
            const float3 q = unproject(c, ruv, z);
            const float cos_i = saturate(dot(view, up));
            const float cos_t = sqrt(1.0 - (1.0 - cos_i * cos_i) / 1.7769);
            bottom_depth = max(dot(p - q, up), 0.0);
            path = min(length(q - p), bottom_depth / max(cos_t, 0.05));
        }
    }

    // ---- the light on the surface.
    float3 sun_glint = float3(0.0, 0.0, 0.0);
    float3 sun_irradiance = float3(0.0, 0.0, 0.0);
    for (uint i = 0; i < params.light_count; ++i) {
        float3 l;
        float light_distance;
        float3 irradiance = punctual_irradiance(veach_scene.lights[i], p, l, light_distance);
        const bool per_receiver = sky_light_direction(sky, veach_scene.lights[i], p, origin, l);
        if (per_receiver) {
            irradiance = sky_light_irradiance(sky, veach_scene.lights[i], p, origin, l);
        } else if (veach_scene.lights[i].kind == light_directional && sky.cloud_center.w > 0.0) {
            irradiance *= cloud_light(sky, p, origin, l).x;
        }
        sun_irradiance += irradiance * max(dot(up, l), 0.0);
        sun_glint += irradiance * glint(normal, view, l, variance);
    }
    float3 mirror = reflect(-view, normal);
    const float mirror_up = dot(mirror, up);
    if (mirror_up < 0.02) {
        mirror = normalize(mirror + up * (0.02 - mirror_up));
    }
    float3 reflected = sky_radiance(sky, mirror, false);
    // The banks, the trees and the hills across the water, where the march finds them.
    float4 scene = reflect_scene(c, p + up * 0.02, normalize(mirror), exposure);
    scene.w *= 1.0 - smoothstep(400.0, 900.0, distance);  // far away the march's few steps miss more than they find
    if (scene.w > 0.0) {
        const float3 seen = max((scene.rgb - air.rgb) / max(air.a, 1e-3), float3(0.0, 0.0, 0.0));
        reflected = lerp(reflected, seen, scene.w);
    }
    const float3 down = in.sky_down + sun_irradiance / inland_pi;

    // ---- the water's inside: a lake's clear green-blue, a river's sediment.
    const float3 absorption = lerp(c.lake_absorption.xyz, c.river_absorption.xyz, river);
    const float3 backscatter = lerp(c.lake_backscatter.xyz, c.river_backscatter.xyz, river);
    const float3 attenuation = (absorption + backscatter * c.lake_absorption.w) / max(c.look.z, 0.05);
    const float3 through = exp(-attenuation * min(path + bottom_depth, 1e3));
    const float3 along = exp(-attenuation * min(path, 1e3));
    const float3 deep = 0.33 * backscatter / (absorption + backscatter) * down * c.tint.xyz;
    // Under water the bottom is silt and mud, whatever grows on the land around: its own color fades to a grey-brown
    // over the first meter.
    const float3 silted = dot(bottom, float3(0.2126, 0.7152, 0.0722)) * float3(1.15, 1.0, 0.72);
    const float3 floor_seen = lerp(bottom, silted, smoothstep(0.05, 0.9, bottom_depth)) * 0.55;
    const float3 inside = floor_seen * through + deep * (1.0 - along);

    // ---- foam where the current runs fast, carried along it.
    float foam = 0.0;
    if (river > 0.0 && speed > 0.9 && c.look.x > 0.0) {
        const float2 f = in.chart.zw;
        const float2 moved = x - f * frac(time / 8.0) * 8.0;
        const float streaks = noise_d(moved * 0.6).x * 0.6 + noise_d(moved * 2.1 + 9.7).x * 0.4;
        foam = saturate((streaks - lerp(0.75, 0.2, smoothstep(0.9, 3.0, speed))) * 2.5) * c.look.x * river;
        foam *= 0.4 + 0.6 * fine;
    }
    const float3 foam_light = 0.8 * down;

    const float3 water = sun_glint + reflected * fresnel + inside * (1.0 - fresnel);
    float3 light = lerp(water, foam_light, foam);
    // The waterline: the last centimeters fade into the ground behind them (wet, darker).
    light = lerp(bottom * 0.6, light, smoothstep(0.0, 0.12, min(here_depth, bottom_depth)));
    const float3 shown = (light * air.a + air.rgb) * exposure;

    InlandOut out;
    out.radiance = float4(min(shown, float3(fp16_max, fp16_max, fp16_max)), 1.0);
    const float2 ndc = in.previous.xy / in.previous.w;
    const float2 previous = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    out.motion = previous - (in.position.xy * c.viewport.zw - c.viewport.xy);
    out.visibility = uint2(forward_surface | (params.surface_id & 0x00FFFFFFu), 0u);
    return out;
}
