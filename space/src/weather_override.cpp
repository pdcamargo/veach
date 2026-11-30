// Forced weather (docs/specs/weather/spec.md, "Forcing the weather"; ADR 0131): WeatherOverride's profiles, its fade
// eased per fixed step, and the overrides applied over the canonical weather. Visual and gameplay tier: nothing here
// feeds the canonical function or the air that flight reads.

#include <veach/core/time.hpp>
#include <veach/space/sun.hpp>
#include <veach/space/universe.hpp>
#include <veach/space/weather_module.hpp>
#include <veach/space/weather_override.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>

namespace veach::space {

namespace {

constexpr double deg = 3.14159265358979323846 / 180.0;

constexpr std::array<std::string_view, 8> conditions{"clear", "partly_cloudy", "mostly_cloudy", "overcast",
                                                     "rain",  "heavy_rain",    "thunderstorm",  "snow"};

/// Each condition's weather (heights at s_a = 1): a deck before rain is low and closed, a thunderstorm a closed base
/// under cumulonimbus to the tropopause.
std::optional<ForcedWeather> profile_of(std::string_view condition) {
    if (condition == "clear") {
        return ForcedWeather{.cover = 0.0, .base_m = 1000.0, .top_m = 3000.0, .visibility_m = 60000.0};
    }
    if (condition == "partly_cloudy") {
        return ForcedWeather{.cover = 0.35, .type = 0.3, .base_m = 1100.0, .top_m = 3600.0, .visibility_m = 40000.0};
    }
    if (condition == "mostly_cloudy") {
        return ForcedWeather{.cover = 0.65, .type = 0.25, .base_m = 1000.0, .top_m = 3500.0, .visibility_m = 30000.0};
    }
    if (condition == "overcast") {
        return ForcedWeather{.cover = 1.0, .type = 0.0, .base_m = 700.0, .top_m = 2200.0, .visibility_m = 20000.0};
    }
    if (condition == "rain") {
        return ForcedWeather{
            .cover = 1.0, .type = 0.1, .precipitation = 3.0, .base_m = 500.0, .top_m = 4000.0, .visibility_m = 8000.0};
    }
    if (condition == "heavy_rain") {
        return ForcedWeather{
            .cover = 1.0, .type = 0.4, .precipitation = 10.0, .base_m = 450.0, .top_m = 6000.0, .visibility_m = 3000.0};
    }
    if (condition == "thunderstorm") {
        return ForcedWeather{.cover = 1.0,
                             .type = 1.0,
                             .precipitation = 16.0,
                             .base_m = 600.0,
                             .top_m = 11000.0,
                             .storm = 1.0,
                             .visibility_m = 2000.0};
    }
    if (condition == "snow") {
        return ForcedWeather{.cover = 1.0,
                             .type = 0.05,
                             .precipitation = 1.5,
                             .base_m = 400.0,
                             .top_m = 2500.0,
                             .snow = 1.0,
                             .visibility_m = 1500.0};
    }
    return std::nullopt;
}

double lerp(double a, double b, double t) {
    return a + (b - a) * t;
}

/// Moves `v` toward `target` by `step` of the way from where the fade started (linear in time).
double ease(double v, double target, double step) {
    return std::abs(target - v) <= step ? target : v + (target > v ? step : -step);
}

std::optional<std::uint32_t> body_of(const UniverseWorld& u, const std::string& name) {
    if (name.empty()) {
        return std::nullopt;
    }
    if (const RealizedBody* b = u.system().find(name); b != nullptr) {
        return b->index;
    }
    return std::numeric_limits<std::uint32_t>::max();  // a body that is not there: on none
}

}  // namespace

std::span<const std::string_view> forced_conditions() {
    return conditions;
}

std::optional<ForcedWeather> forced_weather(const WeatherOverride& o) {
    std::optional<ForcedWeather> f = profile_of(o.condition);
    if (!f) {
        if (!o.condition.empty() || (o.coverage < 0.0f && o.precipitation < 0.0f)) {
            return std::nullopt;
        }
        f = ForcedWeather{.cover = 0.5, .type = 0.2};  // a plain deck of the given cover
    }
    if (o.coverage >= 0.0f) {
        f->cover = std::clamp(static_cast<double>(o.coverage), 0.0, 1.0);
    }
    if (o.precipitation >= 0.0f) {
        f->precipitation = static_cast<double>(o.precipitation);
        f->cover = std::max(f->cover, f->precipitation > 0.0 ? 0.9 : 0.0);
    }
    return f;
}

std::vector<ActiveWeatherOverride> weather_overrides(const World& world, const UniverseWorld& universe,
                                                     std::uint32_t body) {
    std::vector<ActiveWeatherOverride> out;
    if (!universe.ready()) {
        return out;
    }
    world.each([&](Entity e, const WeatherOverride& o) {
        if (!(o.weight > 0.0f)) {
            return;
        }
        if (const auto only = body_of(universe, o.body); only && *only != body) {
            return;
        }
        const WeatherOverrideState* state = e.try_get<WeatherOverrideState>();
        std::optional<ForcedWeather> f;
        if (state != nullptr && state->started) {
            f = ForcedWeather{.cover = state->cover,
                              .type = state->type,
                              .precipitation = state->precipitation,
                              .base_m = state->base_m,
                              .top_m = state->top_m,
                              .storm = state->storm,
                              .snow = state->snow,
                              .visibility_m = state->visibility_m};
        } else {
            f = forced_weather(o);
        }
        if (!f) {
            return;
        }
        const double radius = std::max(o.radius, 0.0);
        out.push_back({.weather = *f,
                       .weight = std::clamp(static_cast<double>(o.weight), 0.0, 1.0),
                       .center = local_frame(o.latitude * deg, o.longitude * deg).up,
                       .radius = radius,
                       .edge = o.edge > 0.0 ? std::min(o.edge, radius) : 0.25 * radius,
                       .ground_speed = std::max(static_cast<double>(o.ground_speed), 1.0)});
    });
    return out;
}

double override_weight(const ActiveWeatherOverride& o, const math::dvec3& position, double radius_m) {
    if (o.radius <= 0.0) {
        return o.weight;
    }
    const double r = math::length(position);
    if (!(r > 0.0)) {
        return 0.0;
    }
    const double away = std::acos(std::clamp(math::dot(position / r, o.center), -1.0, 1.0)) * radius_m;
    const double edge = std::max(o.edge, 1.0);
    const double t = std::clamp((o.radius - away) / edge, 0.0, 1.0);
    return o.weight * t * t * (3.0 - 2.0 * t);
}

double apply_weather_overrides(std::span<const ActiveWeatherOverride> overrides, const math::dvec3& position,
                               double radius_m, double s_a, WeatherSample& s) {
    double most = 0.0;
    if (!s.atmosphere) {
        return most;
    }
    for (const ActiveWeatherOverride& o : overrides) {
        const double w = override_weight(o, position, radius_m);
        if (!(w > 0.0)) {
            continue;
        }
        most = std::max(most, w);
        const ForcedWeather& f = o.weather;
        const bool had_cloud = s.cloud_cover > 0.02 && s.cloud_top > s.cloud_base;
        s.cloud_cover = lerp(s.cloud_cover, f.cover, w);
        s.cloud_type = lerp(s.cloud_type, f.type, w);
        if (f.cover > 0.02) {
            s.cloud_base = had_cloud ? lerp(s.cloud_base, f.base_m * s_a, w) : f.base_m * s_a;
            s.cloud_top = had_cloud ? lerp(s.cloud_top, f.top_m * s_a, w) : f.top_m * s_a;
        }
        const double natural_rate = s.precipitation;
        s.precipitation = lerp(natural_rate, f.precipitation, w);
        if (s.precipitation < 0.05) {
            s.precipitation = 0.0;
            s.precipitation_kind = Precipitation::none;
        } else if (f.precipitation > 0.0 && (w >= 0.5 || s.precipitation_kind == Precipitation::none)) {
            // What falls is the forced kind, in the family of what the body condenses.
            const Precipitation natural = s.precipitation_kind;
            const bool methane = natural == Precipitation::methane_rain || natural == Precipitation::methane_snow;
            if (f.snow >= 0.5) {
                s.precipitation_kind = methane ? Precipitation::methane_snow
                                       : natural == Precipitation::carbon_dioxide_snow
                                           ? Precipitation::carbon_dioxide_snow
                                           : Precipitation::snow;
                const double cold = std::min(s.temperature_c, -3.0);
                s.temperature_c = lerp(s.temperature_c, cold, w);
                s.surface_temperature_c = lerp(s.surface_temperature_c, std::min(s.surface_temperature_c, -3.0), w);
            } else {
                s.precipitation_kind = methane                               ? Precipitation::methane_rain
                                       : natural == Precipitation::acid_rain ? Precipitation::acid_rain
                                                                             : Precipitation::rain;
                if (!methane) {
                    s.temperature_c = lerp(s.temperature_c, std::max(s.temperature_c, 3.0), w);
                    s.surface_temperature_c = lerp(s.surface_temperature_c, std::max(s.surface_temperature_c, 3.0), w);
                }
            }
        }
        // The storm: a forced thunderstorm, or the natural one calmed by forced fair weather (a gale, a dust storm
        // and the like come from the wind and the ground, which stay canonical).
        const bool wet_storm = s.storm_kind == Storm::thunderstorm || s.storm_kind == Storm::tropical_cyclone ||
                               s.storm_kind == Storm::blizzard;
        if (f.storm > 0.0) {
            s.storm = lerp(s.storm, f.storm, w);
            if (w >= 0.5 && s.precipitation_kind != Precipitation::none) {
                s.storm_kind = Storm::thunderstorm;
            }
        } else if (wet_storm) {
            s.storm = lerp(s.storm, 0.0, w);
        }
        if (s.storm < 0.05) {
            s.storm = 0.0;
            s.storm_kind = Storm::none;
        }
        if (f.precipitation > 0.0 || f.cover >= 0.95) {
            s.humidity = lerp(s.humidity, std::max(s.humidity, 0.95), w);
        }
        s.visibility = lerp(s.visibility, std::min(f.visibility_m, s.visibility * 4.0), w);
    }
    return most;
}

WeatherSample weather_effective(const World& world, Weather& weather, std::uint32_t body, const math::dvec3& position,
                                double height, std::int64_t tick, double* forced) {
    WeatherSample s = weather.sample(body, position, height, tick);
    double most = 0.0;
    if (const auto* universe = services(world).find<UniverseWorld>(); universe != nullptr && universe->ready()) {
        const std::vector<ActiveWeatherOverride> overrides = weather_overrides(world, *universe, body);
        if (!overrides.empty()) {
            const RealizedBody& b = universe->system().bodies.at(body);
            most = apply_weather_overrides(overrides, position, b.radius, universe->system().scale.s_a, s);
        }
    }
    if (forced != nullptr) {
        *forced = most;
    }
    return s;
}

WeatherOverrideModule::WeatherOverrideModule(World& world) {
    world.module<WeatherOverrideModule>();
    world.component<WeatherOverride>()
        .member(&WeatherOverride::enabled, "enabled")
        .member(&WeatherOverride::condition, "condition")
        .member(&WeatherOverride::coverage, "coverage")
        .member(&WeatherOverride::precipitation, "precipitation")
        .member(&WeatherOverride::body, "body")
        .member(&WeatherOverride::latitude, "latitude")
        .member(&WeatherOverride::longitude, "longitude")
        .member(&WeatherOverride::radius, "radius")
        .member(&WeatherOverride::edge, "edge")
        .member(&WeatherOverride::fade, "fade")
        .member(&WeatherOverride::ground_speed, "ground_speed")
        .member(&WeatherOverride::weight, "weight")
        .add<Scriptable>();
    world.component<WeatherOverrideState>()
        .member(&WeatherOverrideState::cover, "cover")
        .member(&WeatherOverrideState::type, "type")
        .member(&WeatherOverrideState::precipitation, "precipitation")
        .member(&WeatherOverrideState::base_m, "base_m")
        .member(&WeatherOverrideState::top_m, "top_m")
        .member(&WeatherOverrideState::storm, "storm")
        .member(&WeatherOverrideState::snow, "snow")
        .member(&WeatherOverrideState::visibility_m, "visibility_m")
        .member(&WeatherOverrideState::started, "started")
        .add<Scriptable>();

    // Each fixed step (whatever the time warp, so a recording replays it): the weight toward 1 while the override
    // forces something, toward 0 otherwise, and the forced weather toward the condition's, both over `fade` seconds.
    world.system<WeatherOverride>("WeatherOverrideFade")
        .kind<phase::Simulation>()
        .each([](Entity e, WeatherOverride& o) {
            const double fade = std::max(static_cast<double>(o.fade), 1e-3);
            const double step = fixed_delta_seconds / fade;
            const std::optional<ForcedWeather> target = forced_weather(o);
            const bool on = o.enabled && target.has_value();
            WeatherOverrideState state =
                e.has<WeatherOverrideState>() ? e.get<WeatherOverrideState>() : WeatherOverrideState{};
            if (target) {
                if (!state.started || o.weight <= 0.0f) {
                    // Fading in from the natural weather: start at the profile (the weight does the blending).
                    state = WeatherOverrideState{.cover = target->cover,
                                                 .type = target->type,
                                                 .precipitation = target->precipitation,
                                                 .base_m = target->base_m,
                                                 .top_m = target->top_m,
                                                 .storm = target->storm,
                                                 .snow = target->snow,
                                                 .visibility_m = target->visibility_m,
                                                 .started = true};
                } else {
                    // A new condition while forced: the weather turns toward it at the same pace.
                    state.cover = ease(state.cover, target->cover, step);
                    state.type = ease(state.type, target->type, step);
                    state.precipitation =
                        ease(state.precipitation, target->precipitation, step * std::max(target->precipitation, 1.0));
                    state.base_m = ease(state.base_m, target->base_m, step * 1000.0);
                    state.top_m = ease(state.top_m, target->top_m, step * 10000.0);
                    state.storm = ease(state.storm, target->storm, step);
                    state.snow = ease(state.snow, target->snow, step);
                    state.visibility_m = ease(state.visibility_m, target->visibility_m, step * 60000.0);
                }
            }
            const double weight = ease(static_cast<double>(o.weight), on ? 1.0 : 0.0, step);
            if (static_cast<float>(weight) != o.weight) {
                o.weight = static_cast<float>(weight);
            }
            e.set<WeatherOverrideState>(state);
        });
}

}  // namespace veach::space
