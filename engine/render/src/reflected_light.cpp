// Light reflected by bodies (veach/render/reflected_light.hpp, ADR 0102): the phase law, the per-receiver light and
// the frame's choice of bodies.

#include <veach/render/reflected_light.hpp>
#include <veach/render/renderer.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <vector>

namespace veach::render {

namespace {

constexpr float pi = std::numbers::pi_v<float>;

float luminance(math::vec3 c) {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

}  // namespace

float lambert_phase(float alpha) {
    const float a = std::clamp(alpha, 0.0f, pi);
    return std::max((std::sin(a) + (pi - a) * std::cos(a)) / pi, 0.0f);
}

float lit_fraction(float alpha) {
    return 0.5f * (1.0f + std::cos(std::clamp(alpha, 0.0f, pi)));
}

float reflected_fade(const ReflectedBody& body, float distance) {
    if (body.sky_planet && body.air_top > 0.0f) {
        return std::clamp((distance - body.air_top) / body.air_top, 0.0f, 1.0f);
    }
    return std::clamp((distance / std::max(body.radius, 1e-6f) - 1.0f) / 0.05f, 0.0f, 1.0f);
}

ReflectedSample reflected_light(const ReflectedBody& body, math::vec3 point) {
    ReflectedSample s;
    const math::vec3 to_body = body.center - point;
    const float distance = math::length(to_body);
    if (distance <= 0.0f || body.radius <= 0.0f) {
        return s;
    }
    s.direction = to_body / distance;
    const float sin_radius = std::min(body.radius / distance, 1.0f);
    s.angular_radius = std::asin(sin_radius);
    const float cos_phase = std::clamp(math::dot(math::normalize(body.sun_direction), -s.direction), -1.0f, 1.0f);
    s.phase_angle = std::acos(cos_phase);
    s.illuminance = (2.0f / 3.0f) * body.albedo * body.sun_illuminance * (sin_radius * sin_radius) *
                    lambert_phase(s.phase_angle) * reflected_fade(body, distance);
    return s;
}

void resolve_reflected_light(RenderWorld& world) {
    ResolvedSky& sky = world.sky;
    sky.reflected.clear();
    if (sky.reflectors.empty()) {
        return;
    }
    // The brightest sun, before the air: what a body's light must be a fair share of to count.
    float brightest_sun = 0.0f;
    for (const RenderLight& l : world.lights) {
        if (l.kind == LightKind::directional && l.reflected < 0) {
            brightest_sun = std::max(brightest_sun, luminance(l.radiance));
        }
    }
    if (sky.planet) {
        for (std::uint32_t i = 0; i < sky.planet->sun_count && i < PlanetSky::max_suns; ++i) {
            if (!sky.planet->suns.at(i).reflected) {
                brightest_sun = std::max(brightest_sun, luminance(sky.planet->suns.at(i).illuminance));
            }
        }
    }
    // The sky's planet first (its light reaches every receiver above its air, wherever the camera is), then the
    // brightest others at the camera.
    struct Candidate {
        std::size_t index = 0;
        float brightness = 0.0f;
    };
    std::vector<Candidate> others;
    std::optional<std::size_t> planet;
    for (std::size_t i = 0; i < sky.reflectors.size(); ++i) {
        const ReflectedBody& b = sky.reflectors[i];
        if (b.radius <= 0.0f || luminance(b.sun_illuminance * b.albedo) <= 0.0f) {
            continue;
        }
        if (b.sky_planet && !planet) {
            planet = i;
            continue;
        }
        const float brightness = luminance(reflected_light(b, math::vec3(0.0f)).illuminance);
        if (brightness > reflected_min_relative * brightest_sun && std::isfinite(brightness)) {
            others.push_back({i, brightness});
        }
    }
    std::ranges::stable_sort(others,
                             [](const Candidate& a, const Candidate& b) { return a.brightness > b.brightness; });
    // The brightest direct light at the camera (before the reflected lights join).
    float direct = 0.0f;
    for (const RenderLight& l : world.lights) {
        if (l.kind == LightKind::directional) {
            direct = std::max(direct, luminance(l.radiance));
        }
    }
    PlanetSky* air = sky.planet && sky.mode == SkyMode::physical ? &*sky.planet : nullptr;
    // In daylight inside the air, everything in view is lit by the sun or seen through the day sky (a moon's dark side
    // lit by the planet): reflected light under reflected_sky_threshold of the sun at the camera shows nowhere.
    const bool in_air = air != nullptr && air->altitude < air->medium.planet.y - air->medium.planet.x;
    const float brightest_other = others.empty() ? 0.0f : others.front().brightness;
    if (in_air && direct > 0.0f && brightest_other < reflected_sky_threshold * direct) {
        return;
    }
    if (planet) {
        sky.reflected.push_back(sky.reflectors[*planet]);
    }
    for (const Candidate& c : others) {
        if (sky.reflected.size() >= max_reflected_lights) {
            break;
        }
        sky.reflected.push_back(sky.reflectors[c.index]);
    }

    for (std::size_t k = 0; k < sky.reflected.size(); ++k) {
        const ReflectedBody& b = sky.reflected[k];
        const ReflectedSample at_camera = reflected_light(b, math::vec3(0.0f));
        math::vec3 through_air(1.0f);
        if (air != nullptr && !b.sky_planet) {
            // Through the planet's air to the camera (0 when the planet hides the body), in atmosphere_transmittance's
            // local frame (+Y up).
            const math::vec3 up = math::normalize(-air->center);
            const float y = std::clamp(math::dot(at_camera.direction, up), -1.0f, 1.0f);
            through_air = atmosphere_transmittance(air->medium, std::max(air->altitude, 0.0f),
                                                   math::vec3(std::sqrt(std::max(1.0f - y * y, 0.0f)), y, 0.0f));
        }
        RenderLight light{.kind = LightKind::directional,
                          .direction = -at_camera.direction,
                          .radiance = at_camera.illuminance * through_air};
        light.size = at_camera.angular_radius;
        light.reflected = static_cast<std::int32_t>(k);
        world.lights.push_back(light);
        // Scattered by the planet's air: the night sky's moonlight, its ambient light and haze.
        if (air != nullptr && !b.sky_planet && air->sun_count < PlanetSky::max_suns &&
            luminance(at_camera.illuminance) >= reflected_sky_threshold * direct) {
            air->suns.at(air->sun_count++) = {.direction = at_camera.direction,
                                              .illuminance = at_camera.illuminance,
                                              .angular_radius = at_camera.angular_radius,
                                              .reflected = true};
        }
    }
}

}  // namespace veach::render
