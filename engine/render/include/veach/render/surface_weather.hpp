#pragma once

// Weather on the ground (docs/specs/surface-weather/spec.md, ADR 0143, VCH-187): surfaces that rain wets and snow
// covers. A state around the camera (how wet the ground is, how full its puddles are, how much snow lies) builds up
// while rain or snow falls and goes back after (drying, draining, melting), and the real-time shading applies it to
// every opaque surface: wet ground, rock and bark darken by their porosity and turn glossy; puddles collect on flat
// ground and in hollows with rings where drops land; leaves and blades take a sheen; water runs down steep and smooth
// faces (a craft's hull); snow settles on what faces up. Places under a roof, a canopy or a craft stay dry (the sky
// occlusion's height map).
//
// What drives the state is a SurfaceWeatherSource the module that knows the weather sets (the space toolbox, from the
// canonical weather and its forced layer at the camera, ADR 0112 and 0131); without one, the SurfaceWeather
// component's `rain` and `snowfall` do. Visual tier: nothing in the simulation reads it (ADR 0043).
//
//   world.entity("ground_weather").set(veach::SurfaceWeather{.rain = 6.0f});   // a game making it rain on the ground
//   world.entity("ground_weather").set(veach::SurfaceWeather{.snow = 1.0f});   // or forcing the look directly

#include <veach/core/math.hpp>
#include <veach/ecs/flecs.hpp>
#include <veach/render/renderer.hpp>

#include <memory>
#include <optional>

namespace veach {

/// On any one entity: how surfaces respond to rain and snow. Scriptable. Without one, the module that knows the
/// weather still drives the ground with these defaults. Every field below 0 means "the weather's" (the state's, or,
/// with no weather, none).
struct SurfaceWeather {
    bool enabled = true;  ///< false: dry, bare surfaces whatever falls
    // The look, forced: 0 to 1, replacing the state's.
    float wetness = -1.0f;  ///< how wet surfaces are (darker, glossier)
    float puddles = -1.0f;  ///< how full the puddles are (0 none, 1 flat ground and hollows under water)
    float snow = -1.0f;     ///< how much snow lies (0 none, 1 everything facing up white)
    // What falls, when no module knows the weather (or to replace it): mm/h, liquid equivalent.
    float rain = -1.0f;
    float snowfall = -1.0f;
    float temperature = -300.0f;  ///< °C (melting and drying); below -273: the weather's (10 °C without one)
    float speed = 1.0f;           ///< how fast the ground responds, times this (demos: 60 shows minutes in seconds)
    // How it looks, times these.
    float darkening = 1.0f;  ///< wet porous surfaces' darkening
    float ripples = 1.0f;    ///< the rings drops make on puddles and water films
    float streaks = 1.0f;    ///< water running down steep faces
};

/// What the ground is now around the camera, written by the module each fixed step (never write it). Scriptable.
struct SurfaceWeatherState {
    float wetness = 0.0f;       ///< 0 dry to 1 soaked
    float water_mm = 0.0f;      ///< standing water beyond the soaked surface, mm (the puddles fill from 0.5 mm up)
    float snow_mm = 0.0f;       ///< lying snow, mm of liquid equivalent (about ten times as deep)
    float rain = 0.0f;          ///< mm/h falling now
    float snowfall = 0.0f;      ///< mm/h (liquid equivalent) falling now
    float temperature = 10.0f;  ///< °C
    bool started = false;       ///< false until the first step (or a jump) set it from the weather's history
};

/// What falls on the ground at the camera now, from whoever knows the weather.
struct SurfaceWeatherInput {
    float rain = 0.0f;          ///< mm/h, liquid
    float snowfall = 0.0f;      ///< mm/h, liquid equivalent
    float temperature = 10.0f;  ///< °C at the ground
    /// Simulated seconds this fixed step stands for (time warp); < 0: the fixed step's.
    double elapsed_s = -1.0;
    /// The ground responds this many times faster (forced weather shows its transition in seconds).
    float speed = 1.0f;
    /// When the camera jumped (a teleport, a long time skip) or on the first step: the state the weather's recent
    /// history left there, replacing the current one. nullopt: keep integrating.
    std::optional<SurfaceWeatherState> history;
};

/// Set on the SurfaceWeatherSystem service by a module that knows the weather (the space toolbox). Called on the main
/// thread once per fixed step.
class SurfaceWeatherSource {
public:
    virtual ~SurfaceWeatherSource() = default;
    [[nodiscard]] virtual std::optional<SurfaceWeatherInput> sample(const World& world) = 0;
};

/// The service the module provides (RenderModule).
class SurfaceWeatherSystem {
public:
    void set_source(std::shared_ptr<SurfaceWeatherSource> source) { source_ = std::move(source); }
    [[nodiscard]] SurfaceWeatherSource* source() const { return source_.get(); }

private:
    std::shared_ptr<SurfaceWeatherSource> source_;
};

/// One step of the ground's response over `seconds` of weather (already times the speed): wetting at about 0.5 mm of
/// rain to soak (minutes in steady rain), puddles filling beyond it and draining over an hour, drying over one to a
/// few hours (faster when warm), snow lying while it is below freezing and melting at 0.2 mm/h per °C above it (rain
/// melts it faster), melt water wetting the ground. Pure; the module and the history use it.
[[nodiscard]] SurfaceWeatherState step_surface_weather(SurfaceWeatherState state, const SurfaceWeatherInput& input,
                                                       double seconds);

/// The look a state gives (0 to 1 each), as the shading reads it (SkyFrame's weather block).
struct SurfaceWeatherLook {
    float wetness = 0.0f;
    float puddles = 0.0f;  ///< 0: none; 1: every hollow and flat stretch under water
    float snow = 0.0f;     ///< 0: none; 1: everything facing up covered
    float snow_depth_m = 0.0f;
    float rain = 0.0f;  ///< 0 to 1: how hard it rains now (rings, splashes)
};
[[nodiscard]] SurfaceWeatherLook surface_weather_look(const SurfaceWeatherState& state);

}  // namespace veach

namespace veach::render {

/// The shading's patterns (puddles, snow drifts, rings, runs) are anchored in the world through render space's origin
/// wrapped by this period (as the grass's, 4,200 m): their lattices divide it, so a wrap shows nothing.
inline constexpr double weather_world_period_m = 4200.0;
/// The rings and runs animate with the simulated time wrapped by this period (s); their cycles divide it.
inline constexpr double weather_time_period_s = 600.0;

/// The ground's weather this frame (RenderWorld::emplace<SurfaceWeatherFrame>, from the SurfaceWeather component and
/// its state), read into the SkyFrame's weather block.
struct SurfaceWeatherFrame {
    SurfaceWeatherLook look;
    float darkening = 1.0f;
    float ripples = 1.0f;
    float streaks = 1.0f;
    double time_s = 0.0;  ///< simulated seconds: the rings and runs move with it
};

/// The renderer's "surface_weather" extractor: a SurfaceWeatherFrame from the first SurfaceWeather component and its
/// state, its forced fields over the state's; none when it is off or the ground is dry and bare.
[[nodiscard]] Extractor surface_weather_extractor();

}  // namespace veach::render
