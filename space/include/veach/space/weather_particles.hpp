#pragma once

// The weather in the particles (docs/specs/particles/spec.md, ADR 0119): what the toolbox gives the engine's particle
// system. WeatherModule imports it.
//
// - The wind: a veach::WindSampler from the canonical weather (ADR 0112) at the emitter, set on the ParticleSystem
//   service, so every emitter's drag pulls toward the air's real velocity (the engine never names the toolbox, ADR
//   0042). In an inertial frame the air also turns with its body.
// - WeatherParticles: put it on an entity with a ParticleEmitter (usually a wrap box on the camera) and the weather's
//   precipitation and airborne channels at the entity drive it every fixed step: rain, snow, dust or ash, its rate
//   from the precipitation (mm/h) or the airborne share, its look and forces from what falls.
//
//   auto rain = world.entity("weather").child_of(camera).set(veach::Transform{});
//   rain.set(veach::ParticleEmitter{.capacity = 30000, .shape = veach::ParticleShape::box, .extent = {12, 8, 12},
//                                   .wrap = true});
//   rain.set(veach::space::WeatherParticles{});

#include <veach/veach.hpp>

#include <string>

namespace veach::space {

/// Drives the entity's ParticleEmitter from the weather at the entity. Scriptable.
struct WeatherParticles {
    double rain_rate = 2500.0;      ///< particles per second per mm/h of rain (or sleet)
    double snow_rate = 4000.0;      ///< per mm/h (liquid equivalent) of snow
    double airborne_rate = 3000.0;  ///< particles per second with the air full of dust or ash (airborne = 1)
    double max_rate = 40000.0;      ///< the most per second
    /// Demos and tests: >= 0 replaces the weather's precipitation (mm/h), with `override_kind` ("rain", "snow",
    /// "dust", "ash") replacing what falls.
    double override_mm_h = -1.0;
    std::string override_kind;
    std::string kind;  ///< written each step: "rain", "snow", "dust", "ash" or "none"
};

/// Drives the entity's ParticleEmitter as the rain's splashes (VCH-189, docs/specs/surface-weather/spec.md): a
/// `surface` emitter around the entity (usually the camera) spawning droplets that leap from where drops land on the
/// ground, rocks and the craft, at a rate from the rain falling under the clouds there. Snow, dust and dry weather:
/// none. Scriptable.
///
///   world.entity("splashes").child_of(camera).set(veach::Transform{}).set(veach::ParticleEmitter{.capacity = 8000})
///        .set(veach::space::WeatherSplashes{});
struct WeatherSplashes {
    /// Points tried per second per mm/h of rain: those the camera sees landing on a surface in the box become droplets
    /// (a few percent around a chase camera; the rest cost a thread for one frame).
    double rate = 15000.0;
    double max_rate = 300000.0;   ///< the most per second
    double radius = 18.0;         ///< m around the entity (the box's half width; its half height is 1.5 times it)
    double override_mm_h = -1.0;  ///< >= 0: the rain (mm/h) instead of the weather's (demos and tests)
    double rain = 0.0;            ///< written each step: the rain driving it, mm/h
};

struct WeatherParticlesModule {
    explicit WeatherParticlesModule(World& world);
};

}  // namespace veach::space
