// Weather on the ground (veach/render/surface_weather.hpp, docs/specs/surface-weather/spec.md).

#include <veach/render/surface_weather.hpp>

#include <veach/core/log.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/interpolation.hpp>
#include <veach/ecs/phases.hpp>
#include <veach/ecs/services.hpp>
#include <veach/render/renderer.hpp>

#include "surface_weather_internal.hpp"

#include <algorithm>
#include <cmath>

namespace veach {

namespace {

constexpr double hour_s = 3600.0;
/// mm of water a surface holds before it is soaked: wetness 1.
constexpr double soak_mm = 0.5;
/// The share of the rain on soaked ground that stays (the rest runs off or sinks in) to fill the puddles.
constexpr double pooling = 0.8;
/// mm of standing water at which the puddles are full.
constexpr double full_puddles_mm = 2.0;
/// Snow falls as snow and lies at or below this ground temperature (°C); warmer, it melts as it lands.
constexpr double snow_lies_c = 1.0;

}  // namespace

SurfaceWeatherState step_surface_weather(SurfaceWeatherState state, const SurfaceWeatherInput& input, double seconds) {
    const double h = std::max(seconds, 0.0) / hour_s;  // hours
    const double rain = std::max(static_cast<double>(input.rain), 0.0);
    double snowfall = std::max(static_cast<double>(input.snowfall), 0.0);
    const double t = input.temperature;
    double water_in = rain * h;  // mm reaching the surface as water
    if (t > snow_lies_c) {
        water_in += snowfall * h;  // it melts as it lands
        snowfall = 0.0;
    }
    double snow = state.snow_mm + snowfall * h;
    if (t > 0.0 && snow > 0.0) {
        // Degree-hours, and rain on snow: 0.2 mm/h per °C, 0.15 mm/h per mm/h of rain.
        const double melt = std::min(snow, (0.2 * t + 0.15 * rain) * h);
        snow -= melt;
        water_in += melt;
    }
    double wetness = state.wetness;
    double water = state.water_mm;
    const double soak = std::min(water_in, (1.0 - wetness) * soak_mm);
    wetness += soak / soak_mm;
    water += (water_in - soak) * pooling;
    // Puddles drain and evaporate: about 1 mm/h, faster when warm; under snow nothing dries.
    const double warm = std::max(t, 0.0);
    if (snow < 0.05) {
        water = std::max(water - (0.25 + 0.015 * warm) * h, 0.0);
        if (water_in <= 0.0 && water <= 0.0) {
            // Drying: soaked to dry in about 2.5 h at 0 °C, 50 minutes at 20 °C.
            wetness -= (0.4 + 0.04 * warm) * h;
        }
    }
    state.wetness = static_cast<float>(std::clamp(wetness, 0.0, 1.0));
    state.water_mm = static_cast<float>(std::clamp(water, 0.0, 50.0));
    state.snow_mm = static_cast<float>(std::clamp(snow, 0.0, 2000.0));
    state.rain = static_cast<float>(rain);
    state.snowfall = static_cast<float>(std::max(static_cast<double>(input.snowfall), 0.0));
    state.temperature = input.temperature;
    state.started = true;
    return state;
}

SurfaceWeatherLook surface_weather_look(const SurfaceWeatherState& state) {
    SurfaceWeatherLook look;
    look.wetness = std::clamp(state.wetness, 0.0f, 1.0f);
    look.puddles = std::pow(std::clamp(state.water_mm / static_cast<float>(full_puddles_mm), 0.0f, 1.0f), 0.7f);
    // 1 mm of water in snow (a centimeter) covers most of what faces up; ten times as deep as its water.
    look.snow = 1.0f - std::exp(-std::max(state.snow_mm, 0.0f) / 1.0f);
    look.snow_depth_m = std::max(state.snow_mm, 0.0f) * 0.01f;
    look.rain = 1.0f - std::exp(-std::max(state.rain, 0.0f) / 4.0f);
    return look;
}

}  // namespace veach

namespace veach::render {

void register_surface_weather(World& world) {
    world.component<SurfaceWeather>()
        .member(&SurfaceWeather::enabled, "enabled")
        .member(&SurfaceWeather::wetness, "wetness")
        .member(&SurfaceWeather::puddles, "puddles")
        .member(&SurfaceWeather::snow, "snow")
        .member(&SurfaceWeather::rain, "rain")
        .member(&SurfaceWeather::snowfall, "snowfall")
        .member(&SurfaceWeather::temperature, "temperature")
        .member(&SurfaceWeather::speed, "speed")
        .member(&SurfaceWeather::darkening, "darkening")
        .member(&SurfaceWeather::ripples, "ripples")
        .member(&SurfaceWeather::streaks, "streaks")
        .add<Scriptable>();
    world.component<SurfaceWeatherState>()
        .member(&SurfaceWeatherState::wetness, "wetness")
        .member(&SurfaceWeatherState::water_mm, "water_mm")
        .member(&SurfaceWeatherState::snow_mm, "snow_mm")
        .member(&SurfaceWeatherState::rain, "rain")
        .member(&SurfaceWeatherState::snowfall, "snowfall")
        .member(&SurfaceWeatherState::temperature, "temperature")
        .member(&SurfaceWeatherState::started, "started")
        .add<Scriptable>();
    auto system = std::make_shared<SurfaceWeatherSystem>();
    if (Services* registry = find_services(world)) {
        registry->provide<SurfaceWeatherSystem>(*system);
    }
    // Each fixed step: what falls (the component's fields, else the source's) moves the state. The state lives on
    // the SurfaceWeather entity; a world without one gets one from a source that has weather to give.
    world.system("SurfaceWeatherStep").kind<phase::PostSimulation>().immediate().run([system](Iter& it) {
        World w = it.world();
        Entity owner;
        w.each([&](Entity e, const SurfaceWeather&) {
            if (!owner) {
                owner = e;
            }
        });
        std::optional<SurfaceWeatherInput> input;
        if (SurfaceWeatherSource* source = system->source()) {
            input = source->sample(w);
        }
        if (!owner) {
            if (!input) {
                return;  // nothing falls anywhere: no state to keep
            }
            owner = w.entity("surface_weather").set(SurfaceWeather{});
        }
        const SurfaceWeather settings = owner.get<SurfaceWeather>();
        SurfaceWeatherInput in = input.value_or(SurfaceWeatherInput{});
        if (settings.rain >= 0.0f) {
            in.rain = settings.rain;
        }
        if (settings.snowfall >= 0.0f) {
            in.snowfall = settings.snowfall;
        }
        if (settings.temperature >= -273.0f) {
            in.temperature = settings.temperature;
        }
        SurfaceWeatherState state =
            owner.has<SurfaceWeatherState>() ? owner.get<SurfaceWeatherState>() : SurfaceWeatherState{};
        if (in.history) {
            state = *in.history;  // a jump: what the weather's recent history left here
            state.started = true;
        }
        const double fixed = w.has<Time>() && w.get<Time>().delta > 0.0 ? w.get<Time>().delta : 1.0 / 60.0;
        const double elapsed = in.elapsed_s >= 0.0 ? in.elapsed_s : fixed;
        state = step_surface_weather(state, in, elapsed * std::max(in.speed, 0.0f) * std::max(settings.speed, 0.0f));
        owner.set(state);
        if (w.has<Time>() && w.get<Time>().fixed_step % 600 == 0) {
            log::debug("render",
                       "ground weather: wet {:.2f}, water {:.2f} mm, snow {:.2f} mm (rain {:.1f}, snow {:.1f} mm/h, "
                       "{:.0f} C, x{:.0f})",
                       state.wetness, state.water_mm, state.snow_mm, in.rain, in.snowfall, in.temperature, in.speed);
        }
    });
}

Extractor surface_weather_extractor() {
    return [](const World& world, RenderWorld& out) {
        const SurfaceWeather* settings = nullptr;
        const SurfaceWeatherState* state = nullptr;
        world.each([&](Entity e, const SurfaceWeather& s) {
            if (settings == nullptr) {
                settings = &s;
                state = e.try_get<SurfaceWeatherState>();
            }
        });
        if (settings == nullptr || !settings->enabled) {
            return;
        }
        SurfaceWeatherFrame f;
        f.look = surface_weather_look(state != nullptr ? *state : SurfaceWeatherState{});
        if (settings->wetness >= 0.0f) {
            f.look.wetness = std::clamp(settings->wetness, 0.0f, 1.0f);
        }
        if (settings->puddles >= 0.0f) {
            f.look.puddles = std::clamp(settings->puddles, 0.0f, 1.0f);
        }
        if (settings->snow >= 0.0f) {
            f.look.snow = std::clamp(settings->snow, 0.0f, 1.0f);
            f.look.snow_depth_m = std::max(f.look.snow_depth_m, 0.05f * f.look.snow);
        }
        if (state == nullptr && settings->rain >= 0.0f) {
            f.look.rain = 1.0f - std::exp(-settings->rain / 4.0f);
        }
        f.darkening = std::max(settings->darkening, 0.0f);
        f.ripples = std::max(settings->ripples, 0.0f);
        f.streaks = std::max(settings->streaks, 0.0f);
        const std::pair<std::int64_t, double> shown = render_tick(world);
        f.time_s = (static_cast<double>(shown.first) + shown.second) / 60.0;
        if (f.look.wetness <= 0.0f && f.look.puddles <= 0.0f && f.look.snow <= 0.0f && f.look.rain <= 0.0f) {
            return;  // dry and bare: the shading skips it
        }
        out.emplace<SurfaceWeatherFrame>(f);
    };
}

}  // namespace veach::render
