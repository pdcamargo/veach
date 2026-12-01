// The aerial-perspective volume (ADR 0076 decision 3, ADR 0091): one thread per screen cell marches its view ray through
// the air once and writes every depth slice, in-scattered luminance (per lux of sun.w) in rgb and the mean
// transmittance in a. Slices follow the ray's own span through the atmosphere (aerial_ray, aerial_x in
// veach/atmosphere.slang), so the volume covers whatever the body's air is from where the camera is. Every sun with
// its eclipses, and the sky visibility of the camera's surroundings (air within their reach scatters only the sky's
// open fraction: no haze in caves), and the clouds' shade (docs/specs/clouds/spec.md): air under them scatters what
// they let through of the main light, so the haze under an overcast or a storm is grey and dim, and shafts of light
// slant through the gaps.
//
// The same thread then marches the fog (ADR 0150, veach/atmosphere.slang's fog_extinction) into the fog volume: its own
// slices by distance from the camera (fog_slice_distance), each the optical depth so far and the mean light the fog
// scattered over it, lit by every sun through the air above it, by the sky's light around it (the ambient table's
// mean radiance) and shaded by the clouds as the air is. fog_read composites it in front of the air.
// Mirrors render::AerialVolumeParams (atmosphere.cpp).

import veach.atmosphere;
import veach.bindless;

struct AerialVolumeParams {
    DescriptorHandle<StructuredBuffer<SkyFrame>> sky;
    DescriptorHandle<RWTexture3D<float4>> output;
    DescriptorHandle<RWTexture3D<float4>> fog_output;
    uint2 pad;
    uint4 size;  ///< x, y = cells across, down; z = slices; w = fog slices
};
[[vk::push_constant]] ConstantBuffer<AerialVolumeParams> volume_params;

/// Sub-steps per slice: the medium's exponential is integrated analytically between them.
static const uint aerial_substeps = 1;
/// The fog's sub-steps per fog slice where it reaches into the layer: one per half a bank (Fog::mist_m) of its length,
/// from fog_min_substeps to fog_max_substeps. The count depends on the slice alone, never on the ray's direction, so a
/// turning camera never sees a cell's sampling jump.
static const uint fog_min_substeps = 4;
static const uint fog_max_substeps = 24;

/// The sky's mean radiance around a point (per lux of sun.w, every sun): the ambient table's first coefficient (L2 SH
/// band 0 times Y00) at the point's altitude fraction `t` and each sun's zenith cosine there (veach/ambient.slang's
/// layout: 64 angles by 16 heights, six blocks side by side; block 0 here).
float3 fog_sky_light(SkyFrame s, float3 up, float t) {
    float3 sum = float3(0.0, 0.0, 0.0);
    const float y = clamp(t * 15.0, 0.0, 15.0);
    for (uint i = 0; i < s.sun_count; ++i) {
        const float mu = dot(up, s.sun_directions[i].xyz);
        const float x = clamp((mu * 0.5 + 0.5) * 63.0, 0.0, 63.0);
        const float3 c0 = s.ambient.SampleLevel(s.linear_clamp, float2((x + 0.5) / 384.0, (y + 0.5) / 16.0), 0.0).rgb;
        sum += c0 * 0.282095 * s.sun_colors[i].xyz;
    }
    return sum;
}

/// Light the fog scatters toward the camera per unit of its extinction (per lux of sun.w) over the step [t0, t1] (km
/// from the camera) along `direction`: each sun through the air above it (out of the planet's shadow) by the fog's
/// phase, the sky's light around it, the clouds' shade and the surroundings' sky visibility; times its albedo.
float3 fog_light(SkyFrame s, float3 direction, float t0, float t1, PlanetShadows sh) {
    const float3 origin = s.origin.xyz;
    const float t = 0.5 * (t0 + t1);
    const float3 p = origin + direction * t;
    const float r = length(p);
    const float3 up = p / max(r, 1e-6);
    const float bottom = s.atmosphere.planet.x;
    const float thickness = s.atmosphere.planet.y - bottom;
    float3 light = fog_sky_light(s, up, sqrt(saturate((r - bottom) / thickness)));
    for (uint i = 0; i < s.sun_count; ++i) {
        const float3 l = s.sun_directions[i].xyz;
        float middle;
        const float lit = lit_fraction(float2(sh.enter[i], sh.leave[i]), t0, t1, middle);
        if (lit <= 0.0) {
            continue;
        }
        const float3 q = origin + direction * middle;
        const float rq = length(q);
        // The fog's phase: a forward lobe (a glow around a low sun) over an even part, which stands in for the light
        // scattered many times inside the layer (a fog's albedo is near 1: a thick one glows white, not grey).
        const float phase = 0.6 * mie_phase(dot(direction, l), s.fog_color.w) + 1.0 / (4.0 * atmosphere_pi);
        light += phase * sample_transmittance(s, max(rq, bottom), dot(q / rq, l)) * lit * s.sun_colors[i].xyz *
                 planet_sun_visible(s, q, i);
    }
    if (s.cloud_center.w > 0.0) {
        // As the air: the main light's direct share the clouds let through, plus what they diffuse and the sky.
        const float3 c = cloud_light(s, direction * (t * 1000.0), float3(0.0, 0.0, 0.0), s.sun_directions[0].xyz);
        const float under = 1.0 - smoothstep(0.6 * s.cloud_up.w, s.cloud_up.w, (r - bottom) * 1000.0);
        light *= lerp(1.0, c.x + (1.0 - c.x) * saturate(0.6 * c.y + 0.4 * c.z), under);
    }
    return light * s.fog_color.xyz * sky_visibility_at(s, t);
}

/// The fog along the cell's ray `direction` into the fog volume's `slices` slices at cell `cell`.
void march_fog(SkyFrame s, uint2 cell, float3 direction, uint slices, PlanetShadows sh) {
    const float3 origin = s.origin.xyz;
    const float bottom = s.atmosphere.planet.x;
    const float fog_top = s.fog.z + 12.0 * s.fog.y;
    const float closest = -dot(origin, direction);  // km along the ray to its lowest point
    float depth = 0.0;
    float3 luminance = float3(0.0, 0.0, 0.0);
    float transmittance = 1.0;
    float3 mean = float3(0.0, 0.0, 0.0);
    float previous = 0.0;
    for (uint k = 0; k < slices; ++k) {
        const float end = k + 1 == slices ? fog_range_km : fog_slice_distance((float(k) + 0.5) / float(slices));
        const float h0 = length(origin + direction * previous) - bottom;
        const float h1 = length(origin + direction * end) - bottom;
        const float low = length(origin + direction * clamp(closest, previous, end)) - bottom;
        uint substeps = 1;
        if (min(low, min(h0, h1)) < fog_top) {
            const float banks = (end - previous) / (0.5 * s.fog_mist.y);
            substeps = uint(clamp(ceil(banks), float(fog_min_substeps), float(fog_max_substeps)));
        }
        const float3 light = fog_light(s, direction, previous, end, sh);
        const float dt = (end - previous) / float(substeps);
        for (uint j = 0; j < substeps; ++j) {
            const float t = previous + (float(j) + 0.5) * dt;
            const float3 p = origin + direction * t;
            const float sigma = fog_extinction(s, p, length(p) - bottom, t);
            const float step = exp(-sigma * dt);
            luminance += transmittance * light * (1.0 - step);
            transmittance *= step;
            depth += sigma * dt;
        }
        previous = end;
        // The mean light over the path: what fog_read scales by 1 - transmittance (the slice's own light where the
        // path holds next to no fog yet, so the first wisps read right).
        const float scattered = 1.0 - transmittance;
        mean = scattered > 1e-5 ? luminance / scattered : light;
        volume_params.fog_output[uint3(cell, k)] = float4(mean, depth);
    }
}

[shader("compute")]
[numthreads(8, 8, 1)]
void aerial_volume(uint3 id: SV_DispatchThreadID) {
    const uint3 size = volume_params.size.xyz;
    if (any(id.xy >= size.xy)) {
        return;
    }
    const SkyFrame s = volume_params.sky[0];
    const float3 direction = aerial_cell_direction(s, (float2(id.xy) + 0.5) / float2(size.xy));
    const PlanetShadows sh = planet_shadows(s, s.origin.xyz, max(s.origin.w, 0.001), direction);
    if (s.fog.w > 0.5) {
        march_fog(s, id.xy, direction, volume_params.size.w, sh);
    }
    const AerialRay ray = aerial_ray(s, direction);
    if (!ray.valid) {
        for (uint k = 0; k < size.z; ++k) {
            volume_params.output[uint3(id.xy, k)] = float4(0.0, 0.0, 0.0, 1.0);
        }
        return;
    }
    const float bottom = s.atmosphere.planet.x;
    const float top_height = s.atmosphere.planet.y - bottom;
    const SunPhases ph = sun_phases(s, direction);
    float3 luminance = float3(0.0, 0.0, 0.0);
    float3 transmittance = float3(1.0, 1.0, 1.0);
    float previous = 0.0;  // km into the air
    for (uint k = 0; k < size.z; ++k) {
        // The last slice holds the whole path through the shell.
        const float end = k + 1 == size.z ? ray.full : aerial_x((float(k) + 0.5) / float(size.z)) * ray.span;
        const float dt = (end - previous) / float(aerial_substeps);
        for (uint j = 0; j < aerial_substeps; ++j) {
            const float t = ray.t_in + previous + (float(j) + 0.5) * dt;  // km from the camera
            const float3 p = s.origin.xyz + direction * t;
            const float height = length(p) - bottom;
            if (height > top_height || height < -top_height) {
                continue;  // past the top, or deep under the ground where nothing is seen: no air
            }
            Medium m = medium_at(s.atmosphere, height);
            const float t0 = ray.t_in + previous + float(j) * dt;
            float3 in_scatter =
                planet_in_scatter(s, s.origin.xyz, direction, t0, t0 + dt, m, ph, sh) * sky_visibility_at(s, t);
            // Rain under raining clouds (VCH-202): grey droplets, lit as the air around them is (its in-scattered
            // light over its extinction: the haze's own brightness), so distant hills fade into the rain.
            float rain_sigma = 0.0;
            if (s.cloud_center.w > 0.0 && s.flash.w > 0.0) {
                const float below_base = 1.0 - smoothstep(0.2 * s.cloud_up.w, 0.35 * s.cloud_up.w, height * 1000.0);
                if (below_base > 0.0) {
                    rain_sigma = rain_extinction(cloud_rain_above(s, direction * (t * 1000.0), float3(0.0, 0.0, 0.0))) *
                                 below_base * s.flash.w;
                }
            }
            if (rain_sigma > 0.0) {
                const float3 air_light = in_scatter / max(m.extinction, float3(1e-6, 1e-6, 1e-6));
                const float grey = dot(air_light, float3(0.2126, 0.7152, 0.0722));
                in_scatter += rain_sigma * 0.85 * float3(grey, grey, grey);
                m.extinction += float3(rain_sigma, rain_sigma, rain_sigma);
            }
            const float3 step_transmittance = exp(-m.extinction * dt);
            if (s.cloud_center.w > 0.0) {
                // Under the cloud layer: the main light's direct share the clouds let through, plus what they diffuse
                // and the sky they let through for the rest; above the tops, sunlight.
                const float3 c = cloud_light(s, direction * (t * 1000.0), float3(0.0, 0.0, 0.0), s.sun_directions[0].xyz);
                const float under = 1.0 - smoothstep(0.6 * s.cloud_up.w, s.cloud_up.w, height * 1000.0);
                in_scatter *= lerp(1.0, c.x + (1.0 - c.x) * saturate(0.6 * c.y + 0.4 * c.z), under);
            }
            luminance += transmittance * (in_scatter - in_scatter * step_transmittance) / max(m.extinction, 1e-9);
            transmittance *= step_transmittance;
        }
        previous = end;
        volume_params.output[uint3(id.xy, k)] = float4(luminance, dot(transmittance, float3(1.0, 1.0, 1.0)) / 3.0);
    }
}
