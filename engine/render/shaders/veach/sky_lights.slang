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
// what reaches it (sky_light_irradiance): the night side of a body skips the transmittance and the disk tests.

import veach.atmosphere;
import veach.scene;

static const float sky_lights_pi = 3.14159265358979;

/// Through the planet's air from `p` (km from the planet's center) toward `l`: the transmittance table from `p`, or
/// from where the ray enters the air when `p` is above it (1 when it never does). Whether the ground is in the way is
/// sky_planet_visible's.
float3 sky_air_toward(SkyFrame s, float3 p, float3 l) {
    const float bottom = s.atmosphere.planet.x;
    const float top = s.atmosphere.planet.y;
    const float r = length(p);
    if (r <= top) {
        return sample_transmittance(s, max(r, bottom), dot(p / max(r, 1e-6), l));
    }
    const float entry = ray_sphere(p, l, top);
    if (entry < 0.0) {
        return float3(1.0, 1.0, 1.0);
    }
    const float3 q = p + l * entry;
    return sample_transmittance(s, top, dot(q / top, l));
}

/// The visible fraction of a light's disk (angular radius `radius`, toward `l`) from `p`, past the planet's sphere:
/// the sun sets behind the horizon by its disk. A point below the sphere's radius (a valley) sees past a sphere just
/// under itself, so its horizon is its own.
float sky_planet_visible(SkyFrame s, float3 p, float3 l, float radius) {
    const float bottom = min(s.atmosphere.planet.x, length(p) * 0.999999);
    return disk_visible(p, l, max(radius, 1e-4), float4(0.0, 0.0, 0.0, bottom));
}

/// The Lambert phase law: a Lambertian sphere's brightness at phase angle acos(cos_phase), relative to full
/// (render::lambert_phase).
float lambert_phase_of(float cos_phase) {
    const float c = clamp(cos_phase, -1.0, 1.0);
    const float alpha = acos(c);
    return max((sin(alpha) + (sky_lights_pi - alpha) * c) / sky_lights_pi, 0.0);
}

/// How much of reflected body `k`'s light reaches distance `d` (km) from its center (render::reflected_fade).
float reflected_fade(SkyFrame s, uint k, float d) {
    const float top = s.reflector_light[k].w;
    if (top > 0.0) {
        return saturate((d - top) / top);
    }
    return saturate((d / max(s.reflector_center[k].w, 1e-6) - 1.0) / 0.05);
}

/// Reflected body `k`'s illuminance at `position` (render space, m) on a surface facing it, `l` toward its center
/// (render::reflected_light, then the planet's air and limb).
float3 reflected_at(SkyFrame s, uint k, float3 position, float3 camera, float3 l) {
    const float3 q = (position - camera) * 0.001;  // km from the camera
    const float d = max(length(s.reflector_center[k].xyz - q), 1e-6);
    const float fade = reflected_fade(s, k, d);
    if (fade <= 0.0) {
        return float3(0.0, 0.0, 0.0);  // on the body, or inside the sky planet's air
    }
    const float sin_radius = min(s.reflector_center[k].w / d, 1.0);
    float3 e = s.reflector_light[k].xyz * (sin_radius * sin_radius * fade) *
               lambert_phase_of(dot(s.reflector_sun[k].xyz, -l));
    if (s.planet != 0 && s.reflector_light[k].w <= 0.0 && any(e > 0.0)) {
        // Another body (a moon) seen from the planet's air: through it and above the horizon.
        const float3 p = s.origin.xyz + q;
        e *= sky_air_toward(s, p, l) * sky_planet_visible(s, p, l, asin(sin_radius));
    }
    return e;
}

/// For a planet's sun or reflected light (the light record's tag in direction.w: k + 1 for sun k of the sky,
/// -(k + 1) for reflected body k), the direction toward it from `position` (render space, m; the camera at `camera`)
/// in `l`, and true; false for every other light, `l` untouched.
bool sky_light_direction(SkyFrame s, LightRecord light, float3 position, float3 camera, inout float3 l) {
    const float tag = light.direction.w;
    if (tag > 0.5 && s.planet != 0) {
        l = s.sun_directions[min(uint(tag - 0.5), planet_max_suns - 1)].xyz;
        return true;
    }
    if (tag < -0.5) {
        const uint k = min(uint(-tag - 0.5), 1u);
        l = normalize(s.reflector_center[k].xyz - (position - camera) * 0.001);
        return true;
    }
    return false;
}

/// What a planet's sun or reflected light (sky_light_direction true, its direction `l`) delivers at `position` on a
/// surface facing it, lux: the sun at the top of the air through the air toward it, past the planet's limb and the
/// occluders here; the reflected light by its phase and distance seen from here (reflected_at).
float3 sky_light_irradiance(SkyFrame s, LightRecord light, float3 position, float3 camera, float3 l) {
    const float tag = light.direction.w;
    if (tag > 0.5) {
        const uint k = min(uint(tag - 0.5), planet_max_suns - 1);
        const float3 p = s.origin.xyz + (position - camera) * 0.001;
        const float limb = sky_planet_visible(s, p, l, s.sun_directions[k].w);
        if (limb <= 0.0) {
            return float3(0.0, 0.0, 0.0);
        }
        return s.sun_colors[k].xyz * s.sun.w * sky_air_toward(s, p, l) * limb * planet_sun_visible(s, p, k);
    }
    const uint k = uint(-tag - 0.5);
    return k < s.reflector_count ? reflected_at(s, k, position, camera, l) : float3(0.0, 0.0, 0.0);
}
