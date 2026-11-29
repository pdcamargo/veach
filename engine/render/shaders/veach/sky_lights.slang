// Lights evaluated at each receiver (docs/specs/reflected-light/spec.md, ADR 0102): a planet's suns and the light
// bodies reflect.
//
// A planet's sun (a light tagged with its sky's sun index, render::RenderLight::sky_sun) is its illuminance at the top
// of the air, through the air toward it from the lit point, past the planet's limb (its disk setting behind the
// horizon) and the occluders' eclipses there: a moon in the sun is lit while the camera is in the night, and the ground
// at sunset reddens by its own path through the air.
//
// Reflected light (render::RenderLight::reflected, render::ReflectedBody) is a sunlit body seen as a light: a
// Lambertian sphere of albedo a and radius R at distance d gives (2/3) a E (R/d)^2 Phi(alpha), Phi the Lambert phase
// law at the phase angle seen from the lit point, from the direction of its center. It fades out on and near the
// body (a body does not light itself), and for the planet whose air the sky is, inside that air, where the ambient
// table (veach/ambient.slang) holds the planet's light. Through the air and past the limb as a sun.
//
// The shading asks for the direction first (sky_light_direction), tests the surface's facing, and only then evaluates
// what reaches it (sky_light_irradiance). Both kinds share one evaluation with no trigonometry beyond square roots:
// this code sits in the shading's light loop, where every register it holds lowers the whole kernel's occupancy
// (measured: a first version with the sky's exact disk-overlap test cost 0.5 ms at 1440p even when it never ran). The
// sun's values come from its light record, and the SkyFrame's arrays are read by constant indices only: a dynamic
// index into a struct held by value is copied to the stack.

import veach.atmosphere;
import veach.scene;

static const float sky_lights_pi = 3.14159265358979;

/// Through the planet's air from `p` (km from the planet's center) toward `l`: the transmittance table from `p`, or
/// from where the ray enters the air when `p` is above it (1 when it never does). Whether the ground is in the way is
/// sky_disk_past's.
float3 sky_air_toward(SkyFrame s, float3 p, float3 l) {
    const float bottom = s.atmosphere.planet.x;
    const float top = s.atmosphere.planet.y;
    const float r = length(p);
    const float b = dot(p, l);
    float mu = b / max(r, 1e-6);
    if (r > top) {
        // Where the ray meets the top, if it does: |p + t l| = top, the near root.
        const float disc = b * b - (r * r - top * top);
        if (b >= 0.0 || disc <= 0.0) {
            return float3(1.0, 1.0, 1.0);
        }
        mu = -sqrt(disc) / top;  // dot(p + t l, l) / top = (b + t) / top, t = -b - sqrt(disc)
    }
    return sample_transmittance(s, clamp(r, bottom, top), mu);
}

/// The visible fraction of a disk of angular radius `b` toward `l` (unit) from `p`, past a sphere (xyz its center, w
/// its radius, in p's coordinates): linear in how far the disk's center is outside the sphere's edge, within a few
/// percent of the exact overlap (veach/atmosphere.slang's disk_visible) and with no trigonometry.
float sky_disk_past(float3 p, float3 l, float b, float4 sphere) {
    const float3 d = sphere.xyz - p;
    const float along = dot(d, l);
    if (along <= 0.0) {
        return 1.0;  // the sphere's center is behind: its edge is below the disk's horizon
    }
    const float dist2 = dot(d, d);
    const float sin_a2 = sphere.w * sphere.w / dist2;  // the sphere's angular radius a
    if (sin_a2 >= 1.0) {
        return 0.0;
    }
    const float inv_dist = rsqrt(dist2);
    const float sin_a = sqrt(sin_a2);
    // The separation c of the disk's center from the sphere's, less a: by the chord for a small sphere (a moon), by
    // the cosines for a large one (the planet's limb from near it).
    const float c_minus_a =
        sin_a2 < 0.25 ? length(d * inv_dist - l) - sin_a : (sqrt(1.0 - sin_a2) - along * inv_dist) / sin_a;
    return saturate(0.5 + c_minus_a / (2.0 * max(b, 1e-4)));
}

/// acos to about 1e-4 (Abramowitz and Stegun 4.4.45).
float sky_acos(float x) {
    const float a = abs(x);
    const float r = sqrt(1.0 - a) * (1.5707288 + a * (-0.2121144 + a * (0.0742610 - 0.0187293 * a)));
    return x >= 0.0 ? r : sky_lights_pi - r;
}

/// The Lambert phase law: a Lambertian sphere's brightness at phase angle acos(cos_phase), relative to full
/// (render::lambert_phase).
float lambert_phase_of(float cos_phase) {
    const float c = clamp(cos_phase, -1.0, 1.0);
    return max((sqrt(1.0 - c * c) + (sky_lights_pi - sky_acos(c)) * c) / sky_lights_pi, 0.0);
}

/// How much of a reflected body's light (its radius and, for the sky's planet, its air's top, km) reaches distance `d`
/// (km) from its center (render::reflected_fade).
float reflected_fade(float radius, float top, float d) {
    if (top > 0.0) {
        return saturate((d - top) / top);
    }
    return saturate((d / max(radius, 1e-6) - 1.0) / 0.05);
}

/// For a planet's sun or reflected light (the light record's tag in direction.w: k + 1 for a sun of the sky,
/// -(k + 1) for reflected body k), the direction toward it from `position` (render space, m; the camera at `camera`)
/// in `l`, and true; false for every other light, `l` untouched.
bool sky_light_direction(SkyFrame s, LightRecord light, float3 position, float3 camera, inout float3 l) {
    const float tag = light.direction.w;
    if (tag > 0.5 && s.planet != 0) {
        l = -light.direction.xyz;  // a sun is as far from every receiver
        return true;
    }
    if (tag < -0.5) {
        const float3 center = (tag > -1.5 ? s.reflector_center[0] : s.reflector_center[1]).xyz;
        l = normalize(center - (position - camera) * 0.001);
        return true;
    }
    return false;
}

/// What a planet's sun or reflected light (sky_light_direction true, its direction `l`) delivers at `position` on a
/// surface facing it, lux: the sun at the top of the air, or the reflected light by its phase and distance seen from
/// here; through the planet's air toward it and past the planet's limb (but the sky's own planet's light), and a sun
/// past the occluders.
float3 sky_light_irradiance(SkyFrame s, LightRecord light, float3 position, float3 camera, float3 l) {
    const float tag = light.direction.w;
    const float3 q = (position - camera) * 0.001;  // km from the camera
    const float3 p = s.origin.xyz + q;             // km from the planet's center
    const bool sun = tag > 0.5;
    float3 e;
    float radius;  // the light's angular radius
    bool through_air = s.planet != 0;
    if (sun) {
        e = light.position.xyz;  // the sun's illuminance at the top of the air (scene_renderer.cpp, for sky suns)
        radius = light.size;
    } else {
        const bool first = tag > -1.5;
        const float4 center = first ? s.reflector_center[0] : s.reflector_center[1];
        const float4 body = first ? s.reflector_light[0] : s.reflector_light[1];
        const float3 to_sun = (first ? s.reflector_sun[0] : s.reflector_sun[1]).xyz;
        const float d = max(length(center.xyz - q), 1e-6);
        const float sin_radius = min(center.w / d, 1.0);
        e = body.xyz *
            (sin_radius * sin_radius * reflected_fade(center.w, body.w, d) * lambert_phase_of(dot(to_sun, -l)));
        radius = sin_radius;
        through_air = through_air && body.w <= 0.0;  // the sky's own planet lights only what is above its air
    }
    if (through_air && any(e > 0.0)) {
        // A point under the sphere's radius (a valley) sees past a sphere just under itself: its horizon is its own.
        const float bottom = min(s.atmosphere.planet.x, length(p) * 0.999999);
        e *= sky_air_toward(s, p, l) * sky_disk_past(p, l, radius, float4(0.0, 0.0, 0.0, bottom));
    }
    if (any(e > 0.0) && s.cloud_center.w > 0.0) {
        e *= cloud_light(s, position, camera, l).x;  // the clouds' shadow (docs/specs/clouds/spec.md)
    }
    if (sun && any(e > 0.0)) {
        [unroll]
        for (uint k = 0; k < planet_max_occluders; ++k) {
            if (k < s.occluder_count) {
                e *= sky_disk_past(p, l, radius, s.occluders[k]);
            }
        }
    }
    return e;
}
