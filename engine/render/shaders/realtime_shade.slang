// The real-time renderer's shading (docs/adr/0093-gpu-driven-core.md): rebuilds each pixel's surface from the
// visibility buffer and lights it with the same materials and BRDF as photo mode. Every punctual light, the brightest
// directional ones shadowed by their shadow maps (veach/shadows.slang), a planet's suns and the light bodies reflect
// evaluated per lit point (veach/sky_lights.slang); the sky's ambient light, diffuse and
// specular, under ambient occlusion (veach/ambient.slang, ADR 0096); emission; the sky behind geometry and aerial
// perspective in front of it. No ray tracing: it runs on any GPU the engine targets (ADR 0003).
//
// Binned by material kind: the classification pass (classify.slang) lists the 8x8 tiles that show each bin (bin 0 is
// the sky, bin k + 1 material kind k), and each bin is one indirect dispatch of its own entry point, a group per tile,
// which shades only that bin's pixels. The entry points are generated per app with its materials
// (veach_add_scene_shaders writes realtime_shade_bins.slang, which calls shade_bin with a constant bin), so each one's
// evaluateSurface switch folds to one material. Layout matches render::ShadeParams (realtime_renderer.cpp).

import veach.ambient;
import veach.atmosphere;
import veach.backdrop;  // backdrop_on
import veach.bindless;
import veach.brdf;
import veach.lights;
import veach.material;
import veach.materials_generated;  // evaluateSurface(kind, c)
import veach.scene;
import veach.shadows;
import veach.sky_lights;
import veach.sky_occlusion;
import veach.surface_weather;

static const uint no_geometry = 0xFFFFFFFFu;  ///< the visibility buffer's clear value
static const uint shade_tile_size = 8;        ///< classify.slang's tiles
static const uint bin_header = 32;            ///< classify.slang: bin_tiles starts with a count per bin
static const uint groups_per_row = 32768;     ///< classify_args: a bin's groups come in rows
static const uint tile_mixed = 1u << 31;      ///< classify.slang: the tile shows other bins too

struct ShadeParams {
    float4x4 inverse_view_projection;
    float4 camera_position;  ///< xyz; w = exposure (1 / (1.2 * 2^ev100))
    DescriptorHandle<Texture2D<uint2>> visibility;  ///< instance, meshlet << 7 | triangle (realtime_visibility.slang)
    DescriptorHandle<RWTexture2D<float4>> radiance;  ///< rgba16f, exposed: the display pass applies AgX
    DescriptorHandle<StructuredBuffer<InstanceRecord>> instances;
    DescriptorHandle<StructuredBuffer<MaterialRecord>> materials;
    DescriptorHandle<StructuredBuffer<LightRecord>> lights;
    DescriptorHandle<StructuredBuffer<SkyFrame>> sky;  ///< ADR 0038
    /// Spike SP-14 (VCH-090): with shade_auto_exposure, the pre-exposure is state[0].y (exposure.slang).
    DescriptorHandle<StructuredBuffer<float4>> exposure_state;
    DescriptorHandle<StructuredBuffer<uint>> bin_tiles;  ///< a count per bin, then per bin tile_capacity tiles (classify.slang)
    uint2 size;
    uint light_count;
    uint flags;  ///< shade_auto_exposure, shade_no_fp16_clamp
    uint tile_capacity;
    uint contact_light;  ///< with shade_contact_shadows: the light the contact shadows were traced toward
    DescriptorHandle<StructuredBuffer<ShadowFrame>> shadows;  ///< the sun shadow maps (shadows.cpp)
    /// With shade_ambient_occlusion: the visible fraction per pixel (ambient_occlusion.slang).
    DescriptorHandle<Texture2D<float>> ambient_occlusion;
    /// With shade_sky_occlusion: the large-scale sky occlusion (veach/sky_occlusion.slang, sky_occlusion.cpp).
    DescriptorHandle<StructuredBuffer<SkyOcclusionFrame>> sky_occlusion;
    /// With shade_contact_shadows: the share of `contact_light` the depth buffer lets through (contact_shadows.slang).
    DescriptorHandle<Texture2D<float>> contact_shadows;
    /// The render scale (ADR 0130): texture gradients shrink by it, so textures are filtered for the output's pixels
    /// (a mip bias of log2(scale)); temporal AA's upsampling resolves the detail. 1 at native resolution.
    float gradient_scale;
    float pad0;
};
[[vk::push_constant]] ConstantBuffer<ShadeParams> params;

static const uint shade_auto_exposure = 1u;
static const uint shade_no_fp16_clamp = 2u;
static const uint shade_ambient_occlusion = 4u;
static const uint shade_show_occlusion = 8u;  ///< VEACH_SHOW_AO=1: the image is the occlusion, in grey
static const uint shade_sky_occlusion = 16u;
/// VEACH_SHOW_SKY_OCCLUSION=1: the image is the ambient light on a white diffuse surface, without screen-space AO.
static const uint shade_show_sky_occlusion = 32u;
static const uint shade_contact_shadows = 64u;  ///< VCH-178
static const float fp16_max = 65504.0;

/// The exposed radiance as rgba16_float stores it, clamped to the fp16 maximum: the sun's disk (about 1.9e9 nits above
/// the air) exceeds it at any exposure below about EV100 14.5. Apple GPUs saturate such writes anyway; IEEE rounding
/// gives infinity. NaN is kept, for the exposure pass's check to count it (spike SP-14).
/// `metered` (alpha) is the share of the pixel's luminance auto-exposure meters (exposure.slang): 1 but where the space
/// backdrop shows, which is exposed on its own (ADR 0091) and must not pull the camera's exposure.
float4 storable(float3 c, float metered = 1.0) {
    if ((params.flags & shade_no_fp16_clamp) == 0) {
        c = float3(c.x > fp16_max ? fp16_max : c.x, c.y > fp16_max ? fp16_max : c.y, c.z > fp16_max ? fp16_max : c.z);
    }
    return float4(c, metered);
}

float3 camera_ray(float2 pixel) {
    const float2 ndc = float2(pixel.x / float(params.size.x) * 2.0 - 1.0, 1.0 - pixel.y / float(params.size.y) * 2.0);
    const float4 near = mul(params.inverse_view_projection, float4(ndc, 1.0, 1.0));  // reverse-Z
    const float4 mid = mul(params.inverse_view_projection, float4(ndc, 0.5, 1.0));
    return normalize(mid.xyz / mid.w - near.xyz / near.w);
}

/// Barycentrics (of p1, p2) where the ray meets the triangle's plane; outside the triangle too, for the
/// neighboring pixels' rays that give UV gradients. Ill-conditioned for a triangle thinner than a pixel or seen edge
/// on: the rasterizer's snapped vertices cover pixel centers the exact triangle misses, by up to the whole triangle.
float2 plane_barycentrics(float3 origin, float3 direction, float3 p0, float3 p1, float3 p2) {
    const float3 e1 = p1 - p0;
    const float3 e2 = p2 - p0;
    const float3 pv = cross(direction, e2);
    const float det = dot(e1, pv);
    const float inv = abs(det) > 1e-20 ? 1.0 / det : 0.0;
    const float3 tv = origin - p0;
    const float3 qv = cross(tv, e1);
    return float2(dot(tv, pv) * inv, dot(direction, qv) * inv);
}

/// The nearest barycentrics inside the triangle: the pixel shows this triangle (the visibility buffer says so), so
/// its surface is interpolated, never extrapolated, from the triangle's corners.
float2 inside_triangle(float2 b) {
    float3 w = max(float3(1.0 - b.x - b.y, b.x, b.y), float3(0.0, 0.0, 0.0));
    w /= max(w.x + w.y + w.z, 1e-20);
    return w.yz;
}

/// The share of a directional light toward `l` that reaches a grass blade `along` of its length up (0 root, 1 tip),
/// through the blades around it, `up` the sky's up (VCH-223). Blades cast into no shadow map: their shadows on one
/// another, re-rasterized every frame as the wind moved them, popped. Statistically instead: the lower a blade's part
/// and the lower the light, the more of the sward stands between them, by the blade's own coordinate, so it moves
/// with the blade and never pops.
float grass_self_shadow(float along, float3 l, float3 up) {
    const float elevation = saturate(dot(l, up));
    // How far up the blades the shade of the sward reaches: most of a blade at a grazing light, little at noon.
    const float reach = 0.7 * (1.0 - elevation);
    return lerp(0.2, 1.0, smoothstep(reach - 0.35, reach + 0.15, along));
}

/// How much of the ground around pixel `pixel` the grass hides, 0 to 1: the share of 12 pixels on two rings around it
/// that show a blade. The ground between blades takes it as the sward's shade (VCH-223): blades cast neither shadow
/// maps nor screen-space occlusion, so without it the bare soil between them read as lit.
float sward_cover(float2 pixel) {
    static const float2 ring[12] = { float2(4.0, 0.0),   float2(-2.0, 3.5),  float2(-2.0, -3.5), float2(0.0, 8.0),
                                     float2(7.0, -4.0),  float2(-7.0, -4.0), float2(-6.0, 6.0),  float2(6.0, 6.0),
                                     float2(9.0, 1.0),   float2(-9.0, 1.0),  float2(1.0, -9.0),  float2(-3.0, 10.0) };
    float blades = 0.0;
    [unroll]
    for (uint i = 0; i < 12; ++i) {
        const int2 q = clamp(int2(pixel + ring[i] * params.gradient_scale), int2(0, 0), int2(params.size) - 1);
        const uint2 v = params.visibility.Load(int3(q, 0));
        if (v.x != no_geometry && (v.x & 0x80000000u) == 0u && (params.instances[v.x].flags & instance_grass) != 0u) {
            blades += 1.0;
        }
    }
    return blades / 12.0;
}

/// A pixel with no geometry: the sky, with the sun's disk, behind the fog over its whole range (ADR 0150).
float4 sky_pixel(SkyFrame sky, float3 direction, float2 uv, float exposure) {
    const float4 fog = fog_read(sky, uv, fog_range_km);
    const float3 radiance = sky_radiance_any(sky, direction, true) * fog.a + fog.rgb;
    // Alpha 2 marks the pixels the space backdrop pass (shaders/backdrop.slang) draws into: it adds the backdrop
    // and sets alpha to the share auto-exposure meters.
    return storable(radiance * exposure, backdrop_on(sky) ? 2.0 : 1.0);
}

/// A pixel showing `visible_id`'s triangle, whose material is of `kind` (a constant in each bin's entry point).
float4 surface_pixel(SkyFrame sky, uint kind, uint2 visible_id, float2 pixel, float3 origin, float3 direction,
                     float exposure) {
    const InstanceRecord inst = params.instances[visible_id.x];
    const TriangleRef tri = meshlet_triangle(inst, visible_id.y >> 7, visible_id.y & 127u);
    Corner k0;
    Corner k1;
    Corner k2;
    triangle_corners(inst, tri, k0, k1, k2);  // once: a grass blade is built from its data
    const float3x3 corners = float3x3(k0.position, k1.position, k2.position);
    const float3 p0 = to_world(inst.object_to_world, corners[0], 1.0);
    const float3 p1 = to_world(inst.object_to_world, corners[1], 1.0);
    const float3 p2 = to_world(inst.object_to_world, corners[2], 1.0);
    TriangleHit hit =
        surface_of_corners(inst, tri, k0, k1, k2, inside_triangle(plane_barycentrics(origin, direction, p0, p1, p2)), origin);
    // UV gradients from the neighboring pixels' rays on the same plane (no quad derivatives in compute).
    const float2 uv0 = fetch_rest(inst, tri.vertices.x).uv;
    const float2 uv1 = fetch_rest(inst, tri.vertices.y).uv;
    const float2 uv2 = fetch_rest(inst, tri.vertices.z).uv;
    const float2 bx = plane_barycentrics(origin, camera_ray(pixel + float2(1.0, 0.0)), p0, p1, p2);
    const float2 by = plane_barycentrics(origin, camera_ray(pixel + float2(0.0, 1.0)), p0, p1, p2);
    hit.surface.uv_dx = (uv0 * (1.0 - bx.x - bx.y) + uv1 * bx.x + uv2 * bx.y - hit.surface.uv) * params.gradient_scale;
    hit.surface.uv_dy = (uv0 * (1.0 - by.x - by.y) + uv1 * by.x + uv2 * by.y - hit.surface.uv) * params.gradient_scale;
    // The same for object-space positions (triplanar materials filter by them).
    hit.surface.object_dx = (corners[0] * (1.0 - bx.x - bx.y) + corners[1] * bx.x + corners[2] * bx.y -
                             hit.surface.object_position) *
                            params.gradient_scale;
    hit.surface.object_dy = (corners[0] * (1.0 - by.x - by.y) + corners[1] * by.x + corners[2] * by.y -
                             hit.surface.object_position) *
                            params.gradient_scale;

    const float distance = length(hit.surface.position - origin);  // meters, along the view ray
    // The ground in the grass: in the sward's shade, by how much of it the blades around hide.
    const float sward = (inst.flags & instance_ground) != 0 && distance < 60.0 ? sward_cover(pixel) : 0.0;
    MaterialContext ctx = { hit.surface, hit.material };
    SurfaceSample s = evaluateSurface(kind, ctx);
    const bool double_sided = (hit.material.flags & material_double_sided) != 0;
    // The weather on the ground (veach/surface_weather.slang): wet, puddles, runs, snow, where the sky reaches.
    if (sky.weather_origin.w > 0.5 && (params.flags & shade_show_sky_occlusion) == 0) {
        WeatherSurface w;
        w.position = hit.surface.position;
        w.vertex_normal = hit.surface.normal;
        w.view = hit.surface.view;
        w.footprint = distance * length(camera_ray(pixel + float2(1.0, 0.0)) - direction);
        w.open = (params.flags & shade_sky_occlusion) != 0 ? sky_open_above(params.sky_occlusion[0], hit.surface.position, 1.0)
                                                            : 1.0;
        w.thin = double_sided && any(s.transmission > 0.0);
        w.object_position = hit.surface.object_position;
        w.object_up = normalize(mul(sky.weather_up.xyz, hit.surface.object_to_world));
        w.snow = (inst.flags & (instance_ground | instance_grass | instance_weathers)) != 0;
        w.blade = (inst.flags & instance_grass) != 0;
        apply_surface_weather(sky, w, s);
    }
    // Which way the surface faces, to keep lights behind it out (ADR 0078). A double-sided material is a thin sheet:
    // its triangle. A single-sided one bounds a solid: its interpolated normal. A thin triangle standing in a smooth
    // surface (a Transvoxel transition cell in a chunk's face plane) faces away from a light the surface faces; by the
    // triangle it kept only the sky's ambient light, which under SP-08's magenta sky looked like pinholes (VCH-108).
    const float3 facing = double_sided ? hit.surface.geometric_normal : hit.surface.normal;
    const ShadowFrame shadows = params.shadows[0];
    float3 light = hit.front || double_sided ? s.emission : float3(0.0, 0.0, 0.0);
    // A normal map can turn the shading normal away from the camera at grazing angles: bend it back until the
    // surface faces the viewer, so such pixels are lit rather than black (photo mode averages them out instead).
    float3 normal = s.normal;
    const float n_dot_v = dot(normal, hit.surface.view);
    if (n_dot_v < 0.01) {
        normal = normalize(normal + hit.surface.view * (0.01 - n_dot_v));
    }
    const Frame frame = frame_of(normal);
    const float3 v = frame.to_local(hit.surface.view);
    if (v.z > 0.0) {
        const Brdf b = brdf_of(s, v.z);
        for (uint i = 0; i < params.light_count; ++i) {
            float3 l;
            float distance;
            float3 irradiance = punctual_irradiance(veach_scene.lights[i], hit.surface.position, l, distance);
            // A planet's sun and reflected light are evaluated here (veach/sky_lights.slang, ADR 0102): first their
            // direction, then, if the surface faces it, what reaches it.
            const bool per_receiver = sky_light_direction(sky, veach_scene.lights[i], hit.surface.position, origin, l);
            const float cos_l = dot(facing, l);
            // Behind the surface: a normal map would otherwise leak it in. A thin sheet that transmits (a leaf, a
            // grass blade) lets it through from its far side (ADR 0133).
            const bool through = cos_l <= 0.0;
            if (through && (!double_sided || all(s.transmission <= 0.0))) {
                continue;
            }
            if (per_receiver) {
                irradiance = sky_light_irradiance(sky, veach_scene.lights[i], hit.surface.position, origin, l);
                if (all(irradiance <= 0.0)) {
                    continue;
                }
            } else if (veach_scene.lights[i].kind == light_directional && sky.cloud_center.w > 0.0) {
                irradiance *= cloud_light(sky, hit.surface.position, origin, l).x;  // the clouds' shadow
            }
            // The one seam for shadows: the share of this light its shadow map lets through (1 if it casts none).
            float shadow = light_shadow(shadows, i, hit.surface.position, through ? -facing : facing, l, abs(cos_l),
                                        length(hit.surface.position - origin), veach_scene.lights[i].size);
            const bool blade = (inst.flags & instance_grass) != 0;
            // Thin sheets (blades, leaves) take no contact shadows: a march through foliage's depth hits a leaf or
            // misses it by the frame's jitter and start, blinking on leaves the cascades already shadow (VCH-223).
            const bool sheet = double_sided && any(s.transmission > 0.0);
            if ((params.flags & shade_contact_shadows) != 0 && i == params.contact_light && !blade && !sheet) {
                shadow *= params.contact_shadows.Load(int3(int2(pixel), 0));  // what the cascades are too coarse for
            }
            if (blade && veach_scene.lights[i].kind == light_directional) {
                shadow *= grass_self_shadow(hit.surface.uv.y, l, sky.weather_up.xyz);
            }
            shadow *= 1.0 - 0.6 * sward;
            if (shadow <= 0.0) {
                continue;
            }
            if (through) {
                light += irradiance * shadow * s.transmission * (-cos_l / pi);
                continue;
            }
            float pdf;
            light += irradiance * shadow * brdf_eval(b, v, frame.to_local(l), pdf);
        }
        // Lightning's flash (render::LightningFrame): diffuse light from where it is, through the open sky.
        if (any(sky.flash.xyz > 0.0)) {
            const float3 to_flash = sky.flash_position.xyz - (hit.surface.position - origin);
            const float d2 = max(dot(to_flash, to_flash), 1e4);
            const float3 from_camera = sky.flash_position.xyz;
            const float falloff = max(dot(from_camera, from_camera), 1e4) / d2;  // flash.xyz is at the camera
            const float facing_flash = saturate(dot(normal, to_flash * rsqrt(d2)) * 0.7 + 0.3);
            light += b.diffuse * sky.flash.xyz * min(falloff, 16.0) * facing_flash / pi;
        }
        // The ambient light: one call, everything it needs about the surface (ADR 0096).
        AmbientSurface ambient;
        ambient.position = hit.surface.position;
        ambient.normal = normal;
        ambient.view = hit.surface.view;
        ambient.diffuse = b.diffuse;
        ambient.f0 = b.f0;
        ambient.roughness = s.roughness;
        ambient.occlusion = (params.flags & shade_ambient_occlusion) != 0
                                ? params.ambient_occlusion.Load(int3(int2(pixel), 0))
                                : 1.0;
        if ((inst.flags & instance_grass) != 0) {
            // Blades are left out of the screen-space occlusion (contact_shadows.slang's ground depth): the sward's
            // own occlusion instead, darker toward the roots, by the blade's coordinate (VCH-223).
            ambient.occlusion *= lerp(0.35, 1.0, smoothstep(0.0, 0.85, hit.surface.uv.y));
        }
        ambient.occlusion *= 1.0 - 0.6 * sward;
        ambient.distance = distance;
        ambient.sky = (params.flags & shade_sky_occlusion) != 0
                          ? sky_occlusion_pixel(params.sky_occlusion[0], pixel, distance)
                          : sky_occlusion_open();
        ambient.transmission = double_sided ? s.transmission : float3(0.0, 0.0, 0.0);
        if ((params.flags & shade_show_sky_occlusion) != 0) {
            ambient.diffuse = float3(1.0, 1.0, 1.0);
            ambient.f0 = float3(0.0, 0.0, 0.0);
            ambient.occlusion = 1.0;
            return storable(ambient_light(sky, origin, ambient) * exposure);
        }
        light += ambient_light(sky, origin, ambient);
        if ((params.flags & shade_show_occlusion) != 0) {
            return storable(float3(ambient.occlusion, ambient.occlusion, ambient.occlusion));
        }
    }
    const float4 air = aerial_perspective(sky, direction, pixel / float2(params.size), distance);
    return storable((light * air.a + air.rgb) * exposure);
}

/// One pixel of a tile of bin `bin` (0: the sky; k + 1: material kind k), if it shows that bin.
void shade_bin(uint bin, uint3 group, uint3 thread) {
    const uint t = group.y * groups_per_row + group.x;
    if (t >= params.bin_tiles[bin]) {
        return;
    }
    const uint tile = params.bin_tiles[bin_header + bin * params.tile_capacity + t];
    const uint2 id = uint2(tile & 0xFFFFu, (tile >> 16) & 0x7FFFu) * shade_tile_size + thread.xy;
    if (any(id >= params.size)) {
        return;
    }
    const uint2 visible_id = params.visibility.Load(int3(id, 0));
    // A tile that shows only this bin (bit 31 clear) needs no check per pixel.
    if ((tile & tile_mixed) != 0) {
        if (visible_id.x == no_geometry) {
            if (bin != 0) {
                return;
            }
        } else if (bin == 0 ||
                   params.materials[params.instances[visible_id.x].material_base +
                                    nonuniform(params.instances[visible_id.x].meshlets)[(visible_id.y >> 7) * 8 + 4]]
                           .kind != bin - 1) {
            return;
        }
    }
    veach_scene.instances = params.instances;
    veach_scene.materials = params.materials;
    veach_scene.lights = params.lights;
    veach_scene.light_count = params.light_count;
    veach_scene.emissive_count = 0;
    veach_scene.emissive_total_weight = 0.0;
    veach_scene.flags = 0;
    const SkyFrame sky = params.sky[0];
    const float exposure =
        (params.flags & shade_auto_exposure) != 0 ? params.exposure_state[0].y : params.camera_position.w;
    const float2 pixel = float2(id) + 0.5;
    const float3 direction = camera_ray(pixel);
    params.radiance[id] = bin == 0 ? sky_pixel(sky, direction, pixel / float2(params.size), exposure)
                                   : surface_pixel(sky, bin - 1, visible_id, pixel, params.camera_position.xyz,
                                                   direction, exposure);
}
