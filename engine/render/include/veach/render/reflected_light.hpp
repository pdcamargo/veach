#pragma once

// Light reflected by bodies (docs/specs/reflected-light/spec.md, ADR 0102): moonlight on a planet's night side,
// planetshine on a moon, any lit body onto any other. A module describes the bodies (ReflectedBody, in
// ResolvedSky::reflectors); the renderer picks at most two per frame (resolve_reflected_light) and lights every
// receiver with each as a sphere-shaped light whose brightness follows its phase, albedo and distance seen from that
// receiver. Positions are camera-relative kilometers, as in PlanetSky.
//
// The model: a Lambertian sphere of albedo a and radius R, lit by illuminance E, seen from distance d at phase angle
// alpha (between the directions from its center to the sun and to the receiver), gives the receiver
//     E_r = (2/3) a E (R / d)^2 Phi(alpha),  Phi(alpha) = (sin alpha + (pi - alpha) cos alpha) / pi,
// the classic Lambert phase law (Phi(0) = 1; (2/3) a is the geometric albedo). The full Moon (a = 0.12, R/d =
// 1/221, E = 128,000 lux) gives 0.21 lux; the full Earth seen from the Moon (a = 0.3, R/d = 1/60) 7 lux.

#include <veach/core/math.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace veach::render {

/// A body that reflects a sun's light onto others. Filled by a module (the space toolbox) during extraction.
struct ReflectedBody {
    math::vec3 center{0.0f};  ///< relative to the camera, km
    float radius = 0.0f;      ///< km
    /// The body's albedo as a Lambertian sphere (its Bond albedo, per channel), its air included: what the lit disk
    /// returns, seen from afar. Not the geometric albedo (which is 2/3 of it for a Lambertian sphere).
    math::vec3 albedo{0.12f};
    math::vec3 sun_direction{0.0f, 1.0f, 0.0f};  ///< from the body toward the sun that lights it (unit)
    math::vec3 sun_illuminance{0.0f};            ///< lux at the body, rgb, any eclipse of that sun already applied
    /// It is the PlanetSky's planet: within its air the ambient table already holds its light (the ground's bounce and
    /// the sky), so its reflected light fades in from the top of its air to twice that radius, as the table fades out.
    bool sky_planet = false;
    /// km: the sky planet's top of the air (its reflected light starts there); 0 for others.
    float air_top = 0.0f;
    bool operator==(const ReflectedBody&) const = default;
};

/// The Lambert phase law Phi(alpha): the brightness of a Lambertian sphere at phase angle alpha (radians, 0 = full,
/// pi = new) relative to full.
[[nodiscard]] float lambert_phase(float alpha);
/// The fraction of the disk that is lit, seen at phase angle alpha: (1 + cos alpha) / 2.
[[nodiscard]] float lit_fraction(float alpha);

/// What a body sends to a receiver.
struct ReflectedSample {
    math::vec3 illuminance{0.0f};            ///< lux on a surface facing the body's center
    math::vec3 direction{0.0f, 1.0f, 0.0f};  ///< from the receiver toward the body's center
    float angular_radius = 0.0f;             ///< radians
    float phase_angle = 0.0f;                ///< radians: 0 full, pi new
};

/// How much of a body's reflected light reaches a receiver at distance `distance` from its center (km): 0 on and near
/// the body (it does not light itself; within 5 % of its radius, where relief lives), 1 beyond; for the sky planet, 0
/// inside its air (the ambient table holds that light) rising to 1 at twice the air's top. The twin of
/// reflected_fade in shaders/veach/sky_lights.slang.
[[nodiscard]] float reflected_fade(const ReflectedBody& body, float distance);

/// The light `body` sends to a receiver at `point` (camera-relative km), before any air or shadow on the way.
[[nodiscard]] ReflectedSample reflected_light(const ReflectedBody& body, math::vec3 point);

/// The bodies the frame lights with (at most this many; ResolvedSky::reflected).
inline constexpr std::size_t max_reflected_lights = 2;

/// A body other than the sky's planet whose light at the camera is under this share of the brightest sun's (at the
/// top of the air) is no light: our Moon is 1.6e-6 of the Sun, Venus at its brightest 1e-9, a star.
inline constexpr float reflected_min_relative = 1e-7f;

/// A reflected body's illuminance at the camera, relative to the brightest direct light there, below which its light
/// is not scattered into the planet's sky (the ambient table and aerial perspective); and, inside a planet's air, below
/// which no reflected light is used at all (in daylight what is in view is sunlit or behind the day sky). Moonlight in
/// a day sky is two millionths of the sun.
inline constexpr float reflected_sky_threshold = 1e-3f;

}  // namespace veach::render
