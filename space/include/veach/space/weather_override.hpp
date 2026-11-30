#pragma once

// Forced weather (docs/specs/weather/spec.md, "Forcing the weather"; ADR 0131): a creator or a test picks the weather
// over a region or a whole body, blended in and out smoothly. A layer over the canonical weather (ADR 0112), visual
// and gameplay tier: the clouds draw it, rain and snow fall from it, the readouts and `weather_at` report it (with how
// much is forced). The canonical function, its hashes, the forecast's function and the wind and air that flight's
// drag reads stay untouched (ADR 0043).
//
//   veach.spawn("storm"):set(c.WeatherOverride, { condition = "thunderstorm" })              -- everywhere
//   veach.spawn("shower"):set(c.WeatherOverride, { condition = "rain", latitude = 12, longitude = -40,
//                                                   radius = 20000 })                       -- a region
//
// The same over MCP with set_component.

#include <veach/space/weather.hpp>

#include <veach/veach.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace veach::space {

class UniverseWorld;
class Weather;

/// On any entity: forces the weather over a region of a body, or the whole of it. Scriptable.
struct WeatherOverride {
    bool enabled = true;  ///< false: the natural weather comes back (over `fade`)
    /// "clear", "partly_cloudy", "mostly_cloudy", "overcast", "rain", "heavy_rain", "thunderstorm" or "snow"; "" with
    /// `coverage` or `precipitation` set forces just those (a plain deck); "" alone forces nothing.
    std::string condition;
    float coverage = -1.0f;       ///< 0 to 1; < 0: the condition's
    float precipitation = -1.0f;  ///< mm/h, liquid equivalent; < 0: the condition's
    std::string body;             ///< a body's name ("b1"); "": every body with weather
    double latitude = 0.0;        ///< degrees: the region's center
    double longitude = 0.0;       ///< degrees east
    double radius = 0.0;          ///< m along the ground; 0: the whole body
    double edge = 0.0;            ///< m inside the rim where it blends into the natural weather; 0: a quarter of radius
    float fade = 8.0f;            ///< s of simulation (fixed steps, whatever the time warp) to turn the weather
    /// How many times faster the ground answers the forced weather (wets, fills its puddles, gathers snow, dries;
    /// veach::SurfaceWeather): a creator's demo shows in seconds what takes minutes to hours. 1: as the weather would.
    float ground_speed = 120.0f;
    float weight = 0.0f;  ///< written each step: how much is blended in now, 0 to 1
};

/// What a WeatherOverride forces once its fade has run: the condition's profile with its own fields. Heights are at
/// s_a = 1 (times s_a where applied).
struct ForcedWeather {
    double cover = 0.0;          ///< 0 to 1
    double type = 0.0;           ///< 0 stratiform to 1 cumulonimbus (WeatherSample::cloud_type)
    double precipitation = 0.0;  ///< mm/h
    double base_m = 1000.0;      ///< the clouds' base above the ground
    double top_m = 3000.0;       ///< their tops above the ground
    double storm = 0.0;          ///< 0 to 1: a thunderstorm
    double snow = 0.0;           ///< 0 rain to 1 snow: what falls
    double visibility_m = 30000.0;
};

/// The profile of a condition with an override's coverage and precipitation over it; nullopt when the override forces
/// nothing (an unknown condition, or "" without either field).
[[nodiscard]] std::optional<ForcedWeather> forced_weather(const WeatherOverride& o);

/// The forced weather an override has reached (eased toward its profile over its fade, so a change of condition turns
/// the weather too), written by the module each fixed step next to WeatherOverride. Scriptable; never write it.
struct WeatherOverrideState {
    double cover = 0.0;
    double type = 0.0;
    double precipitation = 0.0;
    double base_m = 1000.0;
    double top_m = 3000.0;
    double storm = 0.0;
    double snow = 0.0;
    double visibility_m = 30000.0;
    bool started = false;  ///< false until the first step set it to the profile
};

/// One override in effect on a body, ready to apply.
struct ActiveWeatherOverride {
    ForcedWeather weather;
    double weight = 0.0;                ///< 0 to 1, the fade's
    math::dvec3 center{0.0, 1.0, 0.0};  ///< body-fixed unit direction
    double radius = 0.0;                ///< m; 0: everywhere
    double edge = 0.0;                  ///< m
    double ground_speed = 1.0;          ///< WeatherOverride::ground_speed
};

/// The overrides in effect on `body` now (weight above 0), in entity order.
[[nodiscard]] std::vector<ActiveWeatherOverride> weather_overrides(const World& world, const UniverseWorld& universe,
                                                                   std::uint32_t body);

/// How much an override weighs at body-fixed `position` (m): its fade's weight, fading toward its rim.
[[nodiscard]] double override_weight(const ActiveWeatherOverride& o, const math::dvec3& position, double radius_m);

/// `s`, a sample of the canonical weather at body-fixed `position` (m) on a body of `radius_m`, with `overrides`
/// blended over it in order: clouds, precipitation and what falls (rain at 3 °C or more, snow at -3 °C or less, as
/// forced), the storm, humidity and visibility. The wind, pressure and air are left alone. Returns the largest weight
/// applied (0: the sample is canonical).
double apply_weather_overrides(std::span<const ActiveWeatherOverride> overrides, const math::dvec3& position,
                               double radius_m, double s_a, WeatherSample& s);

/// The weather at a point as gameplay, the readouts and `weather_at` see it: the canonical sample with the overrides
/// in effect. `forced`, if given, receives the largest weight applied.
[[nodiscard]] WeatherSample weather_effective(const World& world, Weather& weather, std::uint32_t body,
                                              const math::dvec3& position, double height, std::int64_t tick,
                                              double* forced = nullptr);

/// The conditions WeatherOverride knows, in the order the slice cycles them.
[[nodiscard]] std::span<const std::string_view> forced_conditions();

struct WeatherOverrideModule {
    explicit WeatherOverrideModule(World& world);
};

}  // namespace veach::space
