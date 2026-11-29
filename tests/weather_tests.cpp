// The canonical weather (docs/specs/weather/spec.md, VCH-154 phase 1): a clock function of the seed, the body and
// the tick, wind from rotation and moving systems, precipitation from composition, storms, the forecast, flight
// drag, and the same channels for agents (MCP) and scripts (veach.call).
// The hashes below were committed from macOS arm64; Windows x64 CI checks them (canonical code, ADR 0043).

#include "slice.hpp"
#include "support/test_support.hpp"

#include <veach/core/dmath.hpp>
#include <veach/runtime/mcp_tools.hpp>
#include <veach/script/script_functions.hpp>
#include <veach/space/flight.hpp>
#include <veach/space/gen/address.hpp>
#include <veach/space/gen/atmosphere.hpp>
#include <veach/space/realization.hpp>
#include <veach/space/sim_cells.hpp>
#include <veach/space/universe.hpp>
#include <veach/space/weather.hpp>
#include <veach/space/weather_module.hpp>
#include <veach/space/weather_override.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <memory>
#include <ostream>  // doctest prints string_view and string operands (MSVC needs it declared)
#include <set>
#include <string>
#include <vector>

using namespace veach;
namespace vs = veach::space;
namespace sg = ::space::gen;
using math::dvec3;

namespace {

constexpr std::uint64_t slice_seed = 42;
const std::uint64_t slice_system = sg::parse_system_address("S:1000400100008000")->value;
constexpr double deg = 0.017453292519943295;
constexpr double pi = 3.141592653589793;
constexpr std::int64_t hour = 3600 * 60;
constexpr std::int64_t day = 24 * hour;

std::shared_ptr<const vs::StarSystem> realized(double scale) {
    auto s = vs::realize({.seed = slice_seed, .system = slice_system, .scale = scale});
    REQUIRE_MESSAGE(s.has_value(), (s ? std::string() : s.error().message));
    return std::make_shared<const vs::StarSystem>(std::move(*s));
}

std::shared_ptr<const vs::WeatherModel> model_of(const std::shared_ptr<const vs::StarSystem>& system,
                                                 std::uint32_t body) {
    return vs::WeatherModel::make(system, body, vs::closed_form_climate(*system, system->bodies.at(body)));
}

std::string hex(std::uint64_t v) {
    return std::format("0x{:016x}", v);
}

double length(const dvec3& v) {
    return std::sqrt(math::dot(v, v));
}

dvec3 up_at(double lat_deg, double lon_deg) {
    const double lat = lat_deg * deg, lon = lon_deg * deg;
    return {std::cos(lat) * std::cos(lon), std::sin(lat), -std::cos(lat) * std::sin(lon)};
}

struct Local {
    dvec3 east, north;
};
Local local(const dvec3& up) {
    const double c = std::sqrt(1.0 - up.y * up.y);
    const dvec3 east = dvec3(up.z, 0.0, -up.x) / c;
    return {east, math::cross(up, east)};
}

/// Every 7th cell, so the hash covers every face and latitude without the whole grid.
std::vector<vs::WeatherSample> some_cells(const vs::WeatherModel& m, std::int64_t tick) {
    const vs::WeatherTick w = m.at(tick);
    std::vector<vs::WeatherSample> out;
    for (std::uint32_t c = 0; c < vs::sim_cell_count; c += 7) {
        out.push_back(m.sample(w, vs::sim_cell_center(vs::SimCell::of_index(c)) * m.body().radius, 10.0));
    }
    return out;
}

/// The slice system's bodies with air: b1 and b2 water, b3 and b4 thin cold CO2, b5, b6 and b8 methane.
constexpr std::uint32_t temperate = 1, carbon_dioxide = 3, methane = 5, airless = 9;

}  // namespace

TEST_CASE("[weather.AC1] the sim cells tile the sphere, and their blend is continuous across face edges") {
    std::set<std::uint32_t> faces;
    for (std::uint32_t c = 0; c < vs::sim_cell_count; ++c) {
        const vs::SimCell cell = vs::SimCell::of_index(c);
        CHECK(cell.index() == c);
        CHECK(vs::sim_cell_of(vs::sim_cell_center(cell)) == cell);
        faces.insert(static_cast<std::uint32_t>(cell.key() >> 61));
    }
    CHECK(faces.size() == 6);
    // Either side of an edge, the four cells and weights blend to nearly the same point.
    for (const dvec3 d : {dvec3(1.0, 1.0 - 1e-9, 0.3), dvec3(1.0, 1.0 + 1e-9, 0.3), dvec3(0.4, -1.0, 1.0 - 1e-9),
                          dvec3(0.4, -1.0, 1.0 + 1e-9)}) {
        const vs::CellBlend b = vs::sim_cell_blend(d);
        dvec3 p{0.0};
        double sum = 0.0;
        for (std::size_t k = 0; k < 4; ++k) {
            p += vs::sim_cell_center(vs::SimCell::of_index(b.cells[k])) * b.weights[k];
            sum += b.weights[k];
        }
        CHECK(sum == doctest::Approx(1.0));
        CHECK(length(p / length(p) - d / length(d)) < 0.03);
    }
}

TEST_CASE("[weather.AC2] the weather is canonical: committed hashes of its systems and channels") {
    struct Expected {
        double scale;
        std::uint32_t body;
        std::uint64_t systems;
        std::uint64_t channels;
    };
    // Regenerate only on purpose: a different value means the weather model, dmath, the hash, the realization or
    // the sim cells changed. INFO prints the new values.
    constexpr Expected expected[] = {
        {0.01, temperate, 0x7a6380ae910fa8e7ULL, 0x7fe1a754220cb2d5ULL},
        {1.0, temperate, 0x4052de1981cf188cULL, 0x94e51968f3e6b445ULL},
        {0.01, carbon_dioxide, 0xa97a011bbd3a9f0dULL, 0xb67de351e87b94ccULL},
        {0.01, methane, 0x5c15fe1a07ea8281ULL, 0xf873f9a2db97db9eULL},
    };
    for (const Expected& e : expected) {
        const auto system = realized(e.scale);
        const auto m = model_of(system, e.body);
        std::uint64_t systems = 0, channels = 0;
        for (const std::int64_t tick : {std::int64_t{0}, day + 7, 30 * day + 123}) {
            systems = hash(systems, vs::weather_hash(m->at(tick)));
            channels = hash(channels, vs::weather_hash(some_cells(*m, tick)));
        }
        INFO("s = " << e.scale << " b" << e.body << ": systems " << hex(systems) << ", channels " << hex(channels));
        CHECK(systems == e.systems);
        CHECK(channels == e.channels);
    }
}

TEST_CASE("[weather.AC3] catch-up is free: a tick evaluated directly equals the same tick reached step by step") {
    const auto system = realized(0.01);
    const auto m = model_of(system, temperate);
    const dvec3 p = up_at(37.0, -20.0) * (m->body().radius + 50.0);
    const std::int64_t start = 12 * day, end = start + 36'000;
    // Live: every tick of ten minutes, in order.
    vs::WeatherSample live;
    for (std::int64_t t = start; t <= end; ++t) {
        live = m->sample(m->at(t), p, 50.0);
    }
    // Dormant, then caught up: the last tick alone, from a model built fresh.
    const auto fresh = model_of(system, temperate);
    const vs::WeatherSample direct = fresh->sample(fresh->at(end), p, 50.0);
    CHECK(vs::weather_hash(std::span(&direct, 1)) == vs::weather_hash(std::span(&live, 1)));
    // A year ahead is one evaluation too, whatever was asked before.
    const std::int64_t year = start + 365 * day;
    const std::uint64_t ahead = vs::weather_hash(some_cells(*m, year));
    static_cast<void>(some_cells(*fresh, start));
    CHECK(vs::weather_hash(some_cells(*fresh, year)) == ahead);
}

TEST_CASE("[weather.AC4] the forecast is the weather at future ticks") {
    const auto system = realized(0.01);
    const auto m = model_of(system, temperate);
    const dvec3 p = up_at(-12.0, 140.0) * m->body().radius;
    const auto f = m->forecast(p, 10.0, 5 * day, 3 * hour, 16);
    REQUIRE(f.size() == 16);
    for (std::size_t i = 0; i < f.size(); ++i) {
        const vs::WeatherSample s = m->sample(m->at(5 * day + 3 * hour * static_cast<std::int64_t>(i)), p, 10.0);
        CHECK(vs::weather_hash(std::span(&f[i], 1)) == vs::weather_hash(std::span(&s, 1)));
    }
}

TEST_CASE("[weather.AC5] prevailing winds from rotation: alternating bands, fewer on slow rotators") {
    const auto system = realized(0.01);
    for (const vs::RealizedBody& body : system->bodies) {
        const auto m = model_of(system, body.index);
        const vs::WeatherBody& b = m->body();
        if (!b.atmosphere) {
            continue;
        }
        INFO(body.name << ": " << b.cells_per_hemisphere << " cells, Hadley edge " << b.hadley_edge / deg);
        // Held-Hou: one cell when the Hadley cell would reach the pole, else round(90° / φ_H).
        if (b.hadley_edge >= 0.45 * pi) {
            CHECK(b.cells_per_hemisphere == 1);
        } else {
            const auto n = std::clamp(std::lround(90.0 / (b.hadley_edge / deg)), 1L, 7L);
            CHECK(b.cells_per_hemisphere == static_cast<std::uint32_t>(n));
        }
        if (b.cells_per_hemisphere < 2) {
            continue;
        }
        // No systems, no season: the bands alone. Cell k's surface wind is easterly for even k, westerly for odd.
        vs::WeatherTick w = m->at(0);
        w.systems.clear();
        w.thermal_equator = 0.0;
        const double width = 90.0 / static_cast<double>(b.cells_per_hemisphere);
        for (std::uint32_t k = 0; k < b.cells_per_hemisphere; ++k) {
            for (const double hemisphere : {1.0, -1.0}) {
                const dvec3 up = up_at(hemisphere * (static_cast<double>(k) + 0.5) * width, 30.0);
                const vs::WeatherSample s = m->sample(w, up * b.radius, 10.0);
                const double east = math::dot(s.wind_mean, local(up).east);
                INFO("cell " << k << " hemisphere " << hemisphere << " east " << east);
                CHECK((k % 2 == 0 ? east < -0.2 : east > 0.2));
            }
        }
        // The trade winds blow toward the equator in both hemispheres.
        for (const double hemisphere : {1.0, -1.0}) {
            const dvec3 up = up_at(hemisphere * 0.5 * width, 0.0);
            const double north = math::dot(m->sample(w, up * b.radius, 10.0).wind_mean, local(up).north);
            CHECK(north * hemisphere < 0.0);
        }
    }
    // b6 turns in 12 hours, b5 in 48: the fast rotator has more bands.
    CHECK(model_of(system, 6)->body().cells_per_hemisphere > model_of(system, 5)->body().cells_per_hemisphere);
}

TEST_CASE("[weather.AC6] lows turn counterclockwise in the north and clockwise in the south, friction turns winds in") {
    const auto system = realized(1.0);
    const auto m = model_of(system, temperate);
    const vs::WeatherBody& b = m->body();
    for (const double hemisphere : {1.0, -1.0}) {
        for (const vs::PressureKind kind : {vs::PressureKind::low, vs::PressureKind::high}) {
            vs::WeatherTick w = m->at(0);
            w.systems.clear();
            vs::PressureSystem s;
            s.kind = kind;
            s.sense = kind == vs::PressureKind::high ? -1.0 : 1.0;
            s.center = up_at(hemisphere * 50.0, 10.0);
            s.front = s.center;
            s.radius = 0.15;
            s.wind = 30.0;
            s.intensity = 1.0;
            s.pressure = -s.sense * 2000.0;
            w.systems.push_back(s);
            // Around a ring at the steepest gradient: the circulation (counterclockwise seen from above is
            // positive) aloft, and the flow out across the ring at 10 m.
            double circulation = 0.0, outflow = 0.0;
            const Local axes = local(s.center);
            for (int i = 0; i < 24; ++i) {
                const double a = 2.0 * pi * i / 24.0;
                const dvec3 out = axes.east * std::cos(a) + axes.north * std::sin(a);
                const dvec3 p = s.center + out * (0.15 / std::sqrt(3.0));
                const dvec3 u = p / length(p);
                const dvec3 around = math::cross(u, out);
                circulation += math::dot(m->sample(w, u * b.radius, b.boundary_layer).wind_mean, around);
                outflow += math::dot(m->sample(w, u * b.radius, 10.0).wind_10m, out);
            }
            INFO("hemisphere " << hemisphere << " " << vs::to_string(kind) << ": circulation " << circulation
                               << ", outflow " << outflow);
            const double low = kind == vs::PressureKind::low ? 1.0 : -1.0;
            CHECK(circulation * low * hemisphere > 0.0);
            CHECK(outflow * low < 0.0);  // into lows, out of highs
            const vs::WeatherSample center = m->sample(w, s.center * b.radius, 10.0);
            CHECK(center.pressure_anomaly * low < 0.0);
        }
    }
}

TEST_CASE(
    "[weather.AC7] what falls comes from the composition: rain or snow, methane, CO2 frost, acid rain, dust, ash") {
    const auto system = realized(0.01);
    const auto kinds_of = [](const vs::WeatherModel& m) {
        std::set<std::string> kinds;
        for (std::int64_t t = 0; t < 5 * day; t += day) {
            for (const vs::WeatherSample& s : some_cells(m, t)) {
                if (s.precipitation_kind != vs::Precipitation::none) {
                    kinds.insert(std::string(vs::to_string(s.precipitation_kind)));
                }
                if (s.airborne_kind != vs::Airborne::none) {
                    kinds.insert(std::string(vs::to_string(s.airborne_kind)));
                }
            }
        }
        return kinds;
    };
    const auto water = kinds_of(*model_of(system, temperate));
    CHECK(water.contains("rain"));
    for (const std::string& k : water) {
        CHECK((k == "rain" || k == "snow" || k == "sleet"));
    }
    const auto ch4 = kinds_of(*model_of(system, methane));
    CHECK_FALSE(ch4.empty());
    for (const std::string& k : ch4) {
        CHECK((k == "methane_rain" || k == "methane_snow"));
    }
    const auto co2 = kinds_of(*model_of(system, carbon_dioxide));
    CHECK(co2.contains("carbon_dioxide_snow"));
    CHECK(co2.contains("dust"));
    CHECK_FALSE(co2.contains("rain"));

    // Water rain under CO2-rich air is acid rain.
    vs::StarSystem acid = *system;
    sg::AtmosphereComposition& air = acid.atmospheres.at(temperate - 1);
    for (std::uint32_t i = 0; i < air.gas_count; ++i) {
        if (air.gases.at(i).gas == sg::gas_co2) {
            air.gases.at(0).fraction -= 0.05 - air.gases.at(i).fraction;
            air.gases.at(i).fraction = 0.05;
        }
    }
    const auto acid_model = model_of(std::make_shared<const vs::StarSystem>(std::move(acid)), temperate);
    CHECK(acid_model->body().acidic);
    CHECK(kinds_of(*acid_model).contains("acid_rain"));

    // Volcanic ground throws ash on its eruption schedule.
    std::vector<vs::CellClimate> volcanic = vs::closed_form_climate(*system, system->bodies.at(temperate));
    for (vs::CellClimate& c : volcanic) {
        c.volcanic = 1.0;
    }
    CHECK(kinds_of(*vs::WeatherModel::make(system, temperate, std::move(volcanic))).contains("ash"));

    // No air, no weather.
    const auto vacuum = model_of(system, airless);
    const vs::WeatherSample none = vacuum->sample(vacuum->at(0), dvec3(0.0, system->bodies[airless].radius, 0.0), 10.0);
    CHECK_FALSE(none.atmosphere);
    CHECK(none.wind == dvec3(0.0));
    CHECK(vs::condition(none) == "vacuum");
}

TEST_CASE("[weather.AC8] storms are thresholds on the channels, and a tropical cyclone's core is one") {
    const auto system = realized(1.0);
    const auto m = model_of(system, temperate);
    vs::WeatherTick w = m->at(0);
    w.systems.clear();
    vs::PressureSystem s;
    s.kind = vs::PressureKind::tropical;
    s.center = up_at(15.0, 60.0);
    s.front = s.center;
    s.radius = 0.06;
    s.wind = 50.0;
    s.intensity = 1.0;
    s.pressure = -5000.0;
    w.systems.push_back(s);
    const vs::WeatherSample eye = m->sample(w, up_at(15.0, 60.5) * m->body().radius, 10.0);
    CHECK(eye.storm_kind == vs::Storm::tropical_cyclone);
    CHECK(eye.precipitation > 5.0);
    // Over a month of the real model: every storm meets its threshold.
    std::uint32_t storms = 0;
    for (std::int64_t t = 0; t < 30 * day; t += 2 * day) {
        for (const vs::WeatherSample& c : some_cells(*m, t)) {
            if (c.storm_kind == vs::Storm::none) {
                continue;
            }
            ++storms;
            const double v10 = length(c.wind_10m) * std::sqrt(m->body().surface_density / 1.225);
            switch (c.storm_kind) {
                case vs::Storm::gale: CHECK(v10 > 15.0); break;
                case vs::Storm::thunderstorm: CHECK(c.precipitation > 4.0); break;
                case vs::Storm::blizzard: CHECK(c.precipitation_kind == vs::Precipitation::snow); break;
                default: break;
            }
        }
    }
    CHECK(storms > 0);
}

TEST_CASE("[weather.AC9] flight feels the wind: drag against the air motion, none in vacuum") {
    const vs::CraftParams p;
    const dvec3 wind{10.0, 0.0, 0.0};
    CHECK(vs::drag_force(p, 0.0, dvec3(100.0, 0.0, 0.0), wind) == dvec3(0.0));
    CHECK(vs::drag_force(p, 1.2, wind, wind) == dvec3(0.0));   // drifting with the air
    const dvec3 f = vs::drag_force(p, 1.2, dvec3(0.0), wind);  // hovering: pushed downwind
    CHECK(f.x == doctest::Approx(0.5 * 1.2 * 100.0 * p.drag_area));
    // The air the craft reads is the sample's wind and density.
    const auto system = realized(0.01);
    const auto m = model_of(system, temperate);
    const vs::WeatherTick w = m->at(3 * day);
    const dvec3 at = up_at(5.0, 5.0) * (m->body().radius + 200.0);
    const vs::WeatherModel::Air air = m->air(w, at, 200.0);
    const vs::WeatherSample s = m->sample(w, at, 200.0);
    CHECK(air.wind == s.wind);
    CHECK(air.density == s.air_density);
    CHECK(air.density < m->body().surface_density);
    CHECK(m->air(w, up_at(5.0, 5.0) * (m->body().radius + 2.0 * m->body().top), 1e5).density == 0.0);
}

TEST_CASE("[weather.AC10] a planet's weather costs little: every sim cell at one tick") {
    const auto system = realized(1.0);
    const auto m = model_of(system, temperate);
    const auto t0 = std::chrono::steady_clock::now();
    const vs::WeatherTick w = m->at(7 * day);
    const auto t1 = std::chrono::steady_clock::now();
    const auto cells = m->cells(w);
    const auto t2 = std::chrono::steady_clock::now();
    const auto air = m->air(w, up_at(1.0, 2.0) * m->body().radius, 10.0);
    const auto t3 = std::chrono::steady_clock::now();
    const auto us = [](auto a, auto b) {
        return std::chrono::duration<double, std::micro>(b - a).count();
    };
    MESSAGE(std::format("systems at a tick {:.1f} us, {} cells {:.0f} us, one air sample {:.1f} us", us(t0, t1),
                        cells.size(), us(t1, t2), us(t2, t3)));
    CHECK(cells.size() == vs::sim_cell_count);
    CHECK(air.density > 0.0);
}

namespace {

/// The slice app headless on the null RHI: a realized universe with a terrain-built home planet.
struct WeatherRun {
    WeatherRun() {
        const std::vector<std::string> args{"--project", std::string(VEACH_SOURCE_DIR) + "/apps/slice", "--headless",
                                            "--script", "scripts/slice_s0.01.luau"};
        const std::vector<std::string_view> views(args.begin(), args.end());
        auto config = resolve_config({.name = "t", .default_project = {}}, views);
        REQUIRE(config.has_value());
        config->log_to_console = false;
        engine = std::make_unique<Engine>(std::move(*config));
        slice::import_modules(*engine);
        REQUIRE(engine->init().has_value());
        REQUIRE(engine->start().has_value());
        REQUIRE(engine->frame());
        REQUIRE(engine->services().get<vs::UniverseWorld>().ready());
    }
    test::LogCapture logs;
    std::unique_ptr<Engine> engine;
};

}  // namespace

TEST_CASE("[weather.AC11] agents and scripts share one API: weather_at, forecast and weather_systems") {
    WeatherRun run;
    World& world = run.engine->world();
    auto& tools = run.engine->services().get<McpTools>();
    auto& weather = run.engine->services().get<vs::Weather>();
    const auto& universe = run.engine->services().get<vs::UniverseWorld>();

    // MCP.
    auto at = tools.call("weather_at", world, {{"latitude", 12.5}, {"longitude", -40.0}, {"tick", "86400"}});
    REQUIRE_MESSAGE(at.has_value(), (at ? "" : at.error().message));
    const nlohmann::json j = std::get<nlohmann::json>(*at);
    CHECK(j["body"] == universe.home().name);
    CHECK(j["tick"] == "86400");
    CHECK(j["atmosphere"] == true);
    CHECK(j["height"] == 10.0);
    // The same bits as the service.
    const dvec3 up = up_at(12.5, -40.0);
    const dvec3 position = up * (weather.ground_radius(universe.home().index, up) + 10.0);
    const vs::WeatherSample s = weather.sample(universe.home().index, position, 10.0, 86'400);
    CHECK(j["temperature_c"].get<double>() == s.temperature_c);
    CHECK(j["condition"] == std::string(vs::condition(s)));

    auto f = tools.call("forecast", world, {{"latitude", 12.5}, {"longitude", -40.0}, {"count", 4}, {"step_hours", 6}});
    REQUIRE_MESSAGE(f.has_value(), (f ? "" : f.error().message));
    const nlohmann::json fj = std::get<nlohmann::json>(*f);
    REQUIRE(fj["forecast"].size() == 4);
    CHECK(fj["step_ticks"] == std::to_string(6 * hour));
    auto systems = tools.call("weather_systems", world, nlohmann::json::object());
    REQUIRE(systems.has_value());
    CHECK(std::get<nlohmann::json>(*systems)["systems"].size() > 0);
    auto bad = tools.call("weather_at", world, {{"body", "b99"}});
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().code == ErrorCode::mcp_invalid_arguments);

    // Luau: the same functions through veach.call, with the same results.
    auto& scripts = run.engine->services().get<ScriptRuntime>();
    auto r = scripts.evaluate(R"(--!strict
local veach = require("@veach")
local w = veach.call("weather_at", { latitude = 12.5, longitude = -40, tick = "86400" })
local f = veach.call("forecast", { latitude = 12.5, longitude = -40, count = 4, step_hours = 6 })
return w.condition, w.temperature_c, #f.forecast, f.forecast[2].tick
)",
                              "weather_call");
    REQUIRE_MESSAGE(r.has_value(), (r ? "" : r.error().message));
    REQUIRE(r->size() == 4);
    CHECK((*r)[0] == j["condition"].get<std::string>());
    CHECK(std::stod((*r)[1]) == doctest::Approx(s.temperature_c).epsilon(1e-12));
    CHECK((*r)[2] == "4");
    CHECK((*r)[3] == fj["forecast"][1]["tick"].get<std::string>());
    auto unknown = scripts.evaluate("return require('@veach').call('weather_att', {})", "weather_typo");
    REQUIRE_FALSE(unknown.has_value());
    CHECK(unknown.error().message.find("weather_at") != std::string::npos);
    CHECK(run.engine->services().get<ScriptFunctions>().find("forecast") != nullptr);
    run.engine->shutdown();
}

TEST_CASE(
    "[weather.AC12] forced weather: a WeatherOverride fades in over the "
    "canonical weather, which stays canonical") {
    WeatherRun run;
    World& world = run.engine->world();
    auto& tools = run.engine->services().get<McpTools>();
    auto& weather = run.engine->services().get<vs::Weather>();
    const auto& universe = run.engine->services().get<vs::UniverseWorld>();
    const std::uint32_t home = universe.home().index;
    const dvec3 up = up_at(12.5, -40.0);
    const dvec3 position = up * (weather.ground_radius(home, up) + 10.0);
    const nlohmann::json where = {{"latitude", 12.5}, {"longitude", -40.0}};

    // The profiles: every condition the slice cycles is known; nothing forced
    // without a condition or a field.
    for (const std::string_view c : vs::forced_conditions()) {
        CHECK(vs::forced_weather(vs::WeatherOverride{.condition = std::string(c)}).has_value());
    }
    CHECK_FALSE(vs::forced_weather(vs::WeatherOverride{}).has_value());
    CHECK_FALSE(vs::forced_weather(vs::WeatherOverride{.condition = "hail"}).has_value());
    CHECK(vs::forced_weather(vs::WeatherOverride{.coverage = 0.8f})->cover == doctest::Approx(0.8));

    // A thunderstorm everywhere, faded in over a second of fixed steps.
    Entity storm = world.entity("storm").set(vs::WeatherOverride{.condition = "thunderstorm", .fade = 1.0f});
    for (int i = 0; i < 30; ++i) {
        REQUIRE(run.engine->frame());
    }
    const float half = storm.get<vs::WeatherOverride>().weight;
    CHECK(half > 0.3f);
    CHECK(half < 0.7f);
    for (int i = 0; i < 40; ++i) {
        REQUIRE(run.engine->frame());
    }
    CHECK(storm.get<vs::WeatherOverride>().weight == 1.0f);
    const std::int64_t tick = universe.tick();
    double forced = 0.0;
    const vs::WeatherSample s = vs::weather_effective(world, weather, home, position, 10.0, tick, &forced);
    CHECK(forced == 1.0);
    CHECK(s.storm_kind == vs::Storm::thunderstorm);
    CHECK(s.cloud_cover == 1.0);
    CHECK(s.precipitation == doctest::Approx(16.0));
    // The wind and the air flight reads are the canonical weather's, bit for bit.
    const vs::WeatherSample canonical = weather.sample(home, position, 10.0, tick);
    CHECK(s.wind == canonical.wind);
    CHECK(s.air_density == canonical.air_density);
    CHECK(s.pressure == canonical.pressure);

    // weather_at reports what is forced, and the canonical weather on request;
    // the forecast holds the override.
    auto at = tools.call("weather_at", world, where);
    REQUIRE_MESSAGE(at.has_value(), (at ? "" : at.error().message));
    const nlohmann::json j = std::get<nlohmann::json>(*at);
    CHECK(j["condition"] == "thunderstorm");
    CHECK(j["forced"] == 1.0);
    nlohmann::json raw = where;
    raw["canonical"] = true;
    auto natural = tools.call("weather_at", world, raw);
    REQUIRE(natural.has_value());
    CHECK(std::get<nlohmann::json>(*natural)["forced"] == 0.0);
    CHECK(std::get<nlohmann::json>(*natural)["cloud_cover"].get<double>() ==
          weather.sample(home, position, 10.0, universe.tick()).cloud_cover);
    nlohmann::json ahead = where;
    ahead["count"] = 3;
    auto f = tools.call("forecast", world, ahead);
    REQUIRE(f.has_value());
    for (const nlohmann::json& step : std::get<nlohmann::json>(*f)["forecast"]) {
        CHECK(step["condition"] == "thunderstorm");
    }

    // A region: forced inside, blended over its edge, natural outside.
    storm.set(vs::WeatherOverride{
        .condition = "snow", .latitude = 12.5, .longitude = -40.0, .radius = 20000.0, .edge = 5000.0, .fade = 0.01f});
    REQUIRE(run.engine->frame());
    const auto overrides = vs::weather_overrides(world, universe, home);
    REQUIRE(overrides.size() == 1);
    const double radius = universe.home().radius;
    const auto at_distance = [&](double m) {
        const dvec3 north = math::normalize(dvec3(0.0, 1.0, 0.0) - up * up.y);
        return math::normalize(up + north * (m / radius)) * radius;
    };
    CHECK(vs::override_weight(overrides.front(), at_distance(0.0), radius) == doctest::Approx(1.0));
    const double edge = vs::override_weight(overrides.front(), at_distance(17500.0), radius);
    CHECK(edge > 0.1);
    CHECK(edge < 0.9);
    CHECK(vs::override_weight(overrides.front(), at_distance(30000.0), radius) == 0.0);
    vs::WeatherSample snow = weather.sample(home, at_distance(0.0), 10.0, universe.tick());
    vs::apply_weather_overrides(overrides, at_distance(0.0), radius, universe.system().scale.s_a, snow);
    CHECK(snow.precipitation_kind == vs::Precipitation::snow);
    CHECK(snow.temperature_c <= -3.0);

    // Turned off, it fades out and the weather is canonical again.
    storm.set(vs::WeatherOverride{.enabled = false, .condition = "snow", .fade = 0.01f, .weight = 1.0f});
    REQUIRE(run.engine->frame());
    REQUIRE(run.engine->frame());
    CHECK(storm.get<vs::WeatherOverride>().weight == 0.0f);
    CHECK(vs::weather_overrides(world, universe, home).empty());
    run.engine->shutdown();
}
