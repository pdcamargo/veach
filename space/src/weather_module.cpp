// The weather service and its MCP tools and Luau functions (weather_module.hpp).
#include <veach/space/weather_module.hpp>
#include <veach/space/weather_override.hpp>

#include <veach/core/suggest.hpp>
#include <veach/runtime/mcp_tools.hpp>
#include <veach/script/script_functions.hpp>
#include <veach/space/clock.hpp>
#include <veach/space/universe.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace veach::space {

namespace {

using math::dvec3;
using nlohmann::json;

constexpr double pi = 3.141592653589793238462643383279502884;
constexpr double deg = pi / 180.0;
constexpr std::uint32_t max_forecast = 240;

std::unexpected<Error> invalid(std::string message, std::string hint = {}) {
    return make_error(ErrorCode::mcp_invalid_arguments, std::move(message), std::move(hint));
}

double length(const dvec3& v) {
    return std::sqrt(math::dot(v, v));
}

/// UniverseWorld::local_sun's convention: latitude from +Y, longitude atan2(−z, x).
dvec3 up_at(double latitude, double longitude) {
    return {std::cos(latitude) * std::cos(longitude), std::sin(latitude), -std::cos(latitude) * std::sin(longitude)};
}

struct Local {
    dvec3 east, north;
};
Local local_axes(const dvec3& up) {
    const double c = std::sqrt(std::max(0.0, 1.0 - up.y * up.y));
    const dvec3 east = c > 1e-9 ? dvec3(up.z, 0.0, -up.x) / c : dvec3(0.0, 0.0, -1.0);
    return {east, math::cross(up, east)};
}

json wind_json(const dvec3& v, const Local& axes) {
    const double east = math::dot(v, axes.east), north = math::dot(v, axes.north);
    const double speed = std::sqrt(east * east + north * north);
    double from = std::atan2(-east, -north) / deg;  // where it blows from, clockwise from north
    if (from < 0.0) {
        from += 360.0;
    }
    return {{"speed", speed},
            {"from_deg", speed > 1e-9 ? from : 0.0},
            {"east", east},
            {"north", north},
            {"vector", json::array({v.x, v.y, v.z})}};
}

Result<double> number(const json& args, const char* name, double fallback) {
    if (!args.contains(name)) {
        return fallback;
    }
    const json& v = args.at(name);
    if (!v.is_number() || !std::isfinite(v.get<double>())) {
        return invalid(std::format("'{}' must be a number", name));
    }
    return v.get<double>();
}

/// A tick: a decimal string (ADR 0046) or a JSON integer below 2^53.
Result<std::int64_t> tick_argument(const json& args, const char* name, std::int64_t fallback) {
    if (!args.contains(name)) {
        return fallback;
    }
    const json& v = args.at(name);
    std::int64_t tick = -1;
    if (v.is_number_integer()) {
        tick = v.get<std::int64_t>();
    } else if (v.is_string()) {
        const std::string text = v.get<std::string>();
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), tick);
        if (text.empty() || ec != std::errc{} || end != text.data() + text.size()) {
            tick = -1;
        }
    }
    if (tick < 0 || tick >= tick_limit) {
        return invalid(std::format("'{}' must be a universe tick in [0, 2^53) as a decimal string", name),
                       std::format("For example \"{}\": \"216000\" (an hour in: 60 ticks per second).", name));
    }
    return tick;
}

struct Where {
    std::uint32_t body = 0;
    dvec3 position{0.0};
    double height = 10.0;
    std::int64_t tick = 0;
};

Result<const RealizedBody*> body_argument(const UniverseWorld& u, const json& args) {
    if (!args.contains("body")) {
        return &u.home();
    }
    if (!args["body"].is_string()) {
        return invalid("'body' must be a body name (\"b1\")");
    }
    const std::string name = args["body"].get<std::string>();
    if (const RealizedBody* b = u.system().find(name); b != nullptr) {
        return b;
    }
    std::vector<std::string> names;
    for (const RealizedBody& b : u.system().bodies) {
        names.push_back(b.name);
    }
    const std::string hint = did_you_mean(name, names);
    return invalid(std::format("no body '{}' in this universe", name),
                   hint.empty() ? std::format("Bodies: {}.", json(names).dump()) : hint);
}

Result<const UniverseWorld*> ready_universe(World& world) {
    const auto* u = services(world).find<UniverseWorld>();
    if (u == nullptr || !u->ready()) {
        return make_error(ErrorCode::mcp_invalid_arguments, "no realized universe in this world",
                          "Spawn one first: veach.spawn(\"universe\"):set(c.Universe, { seed = \"42\", system = "
                          "\"S:1000400100008000\", scale = 0.01 }), then step a frame.");
    }
    return u;
}

/// body, position (or latitude/longitude on the ground), height, tick.
Result<Where> where_argument(World& world, Weather& weather, const json& args, bool needs_place) {
    auto u = ready_universe(world);
    if (!u) {
        return std::unexpected(u.error());
    }
    auto body = body_argument(**u, args);
    if (!body) {
        return std::unexpected(body.error());
    }
    Where w;
    w.body = (*body)->index;
    auto tick = tick_argument(args, "tick", (*u)->tick());
    auto height = number(args, "height", 10.0);
    if (!tick || !height) {
        return std::unexpected(!tick ? tick.error() : height.error());
    }
    w.tick = *tick;
    w.height = std::max(*height, 0.0);
    if (args.contains("position")) {
        const json& p = args["position"];
        if (!p.is_array() || p.size() != 3 || !p[0].is_number() || !p[1].is_number() || !p[2].is_number()) {
            return invalid("'position' must be [x, y, z], body-fixed meters from the body's center");
        }
        w.position = {p[0].get<double>(), p[1].get<double>(), p[2].get<double>()};
        if (length(w.position) <= 0.0) {
            return invalid("'position' must not be the body's center");
        }
        if (!args.contains("height")) {
            w.height = std::max(length(w.position) - weather.ground_radius(w.body, w.position), 0.0);
        }
        return w;
    }
    if (needs_place && (!args.contains("latitude") || !args.contains("longitude"))) {
        return invalid("give 'latitude' and 'longitude' (degrees), or 'position'");
    }
    auto latitude = number(args, "latitude", 0.0);
    auto longitude = number(args, "longitude", 0.0);
    if (!latitude || !longitude) {
        return std::unexpected(!latitude ? latitude.error() : longitude.error());
    }
    if (*latitude < -90.0 || *latitude > 90.0) {
        return invalid("'latitude' must be in [-90, 90] degrees");
    }
    const dvec3 up = up_at(*latitude * deg, *longitude * deg);
    w.position = up * (weather.ground_radius(w.body, up) + w.height);
    return w;
}

std::string dec(std::int64_t v) {
    return std::to_string(v);
}

json place_json(const dvec3& position) {
    const double r = length(position);
    return {{"latitude", std::asin(std::clamp(position.y / r, -1.0, 1.0)) / deg},
            {"longitude", std::atan2(-position.z, position.x) / deg}};
}

}  // namespace

std::vector<CellClimate> terrain_climate(const PlanetTerrain& planet, const RealizedBody& body, JobSystem* jobs) {
    std::vector<CellClimate> out(sim_cell_count);
    // Each chunk of cells is one batch through the terrain's programs (a point at a time costs a program setup each).
    auto run = [&](std::size_t begin, std::size_t end) {
        std::vector<dvec3> positions;
        for (std::size_t c = begin; c < end; ++c) {
            positions.push_back(sim_cell_center(SimCell::of_index(static_cast<std::uint32_t>(c))) * body.radius);
        }
        const std::vector<TerrainPoint> points = planet.query(positions);
        for (std::size_t c = begin; c < end; ++c) {
            const TerrainPoint& p = points[c - begin];
            double volcanic = 0.0;
            for (const TerrainPoint::Weight& w : p.biomes) {
                if (w.biome.find("lava") != std::string::npos || w.biome.find("volcan") != std::string::npos) {
                    volcanic += w.weight;
                }
            }
            for (const TerrainPoint::Contribution& f : p.features) {
                if (f.feature.find("volcan") != std::string::npos && f.meters > 1.0) {
                    volcanic += 0.5;
                }
            }
            out[c] = {.temperature_c = p.temperature_c, .moisture = p.moisture, .volcanic = std::min(volcanic, 1.0)};
        }
    };
    if (jobs != nullptr) {
        jobs->parallel_for("weather climate", out.size(), 256, run);
    } else {
        run(0, out.size());
    }
    return out;
}

std::shared_ptr<const WeatherModel> Weather::model(std::uint32_t body) {
    if (!universe_->ready() || body >= universe_->system().bodies.size()) {
        return nullptr;
    }
    const auto planet = universe_->planet(body);
    Entry& e = entries_[body];
    const void* system = &universe_->system();
    if (e.model == nullptr || e.system != system || e.terrain != planet.get()) {
        const RealizedBody& b = universe_->system().bodies[body];
        const auto start = std::chrono::steady_clock::now();
        std::vector<CellClimate> climate =
            planet != nullptr ? terrain_climate(*planet, b, jobs_) : closed_form_climate(universe_->system(), b);
        e.model = WeatherModel::make(universe_->system_, body, std::move(climate));
        log::info("space", "{}: weather {} ({} climate, {} cells per hemisphere) in {:.1f} ms", b.name,
                  e.model->atmosphere() ? "ready" : "none: no air", planet != nullptr ? "the biomes'" : "a closed-form",
                  e.model->body().cells_per_hemisphere,
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        e.system = system;
        e.terrain = planet.get();
        e.last.reset();
    }
    return e.model;
}

const WeatherTick& Weather::at(std::uint32_t body, std::int64_t tick) {
    static const WeatherTick none;
    const auto m = model(body);
    if (m == nullptr) {
        return none;
    }
    Entry& e = entries_[body];
    if (e.last == nullptr || e.last->tick != tick) {
        e.last = std::make_shared<WeatherTick>(m->at(tick));
    }
    return *e.last;
}

WeatherSample Weather::sample(std::uint32_t body, const dvec3& position, double height, std::int64_t tick) {
    const auto m = model(body);
    return m != nullptr ? m->sample(at(body, tick), position, height) : WeatherSample{};
}

WeatherModel::Air Weather::air(std::uint32_t body, const dvec3& position, double height, std::int64_t tick) {
    const auto m = model(body);
    return m != nullptr ? m->air(at(body, tick), position, height) : WeatherModel::Air{};
}

double Weather::ground_radius(std::uint32_t body, const dvec3& direction) const {
    const RealizedBody& b = universe_->system().bodies.at(body);
    const dvec3 up = direction / length(direction);
    if (const auto planet = universe_->planet(body)) {
        return b.radius + planet->query(up * b.radius).height_m;
    }
    return b.radius;
}

json weather_json(const WeatherSample& s, const dvec3& position) {
    const Local axes = local_axes(position / length(position));
    json out = place_json(position);
    out["atmosphere"] = s.atmosphere;
    out["condition"] = std::string(condition(s));
    out["cell"] = s.cell;
    out["height"] = s.height;
    out["wind"] = wind_json(s.wind, axes);
    out["wind_mean"] = wind_json(s.wind_mean, axes);
    out["wind_10m"] = wind_json(s.wind_10m, axes);
    out["gust"] = s.gust;
    out["pressure_hpa"] = s.pressure * 0.01;
    out["pressure_anomaly_hpa"] = s.pressure_anomaly * 0.01;
    out["temperature_c"] = s.temperature_c;
    out["surface_temperature_c"] = s.surface_temperature_c;
    out["humidity"] = s.humidity;
    out["cloud_cover"] = s.cloud_cover;
    out["cloud_type"] = s.cloud_type;
    out["cloud_base_m"] = s.cloud_base;
    out["cloud_top_m"] = s.cloud_top;
    out["precipitation_mm_h"] = s.precipitation;
    out["precipitation_kind"] = std::string(to_string(s.precipitation_kind));
    out["airborne"] = s.airborne;
    out["airborne_kind"] = std::string(to_string(s.airborne_kind));
    out["storm"] = s.storm;
    out["storm_kind"] = std::string(to_string(s.storm_kind));
    out["visibility_m"] = s.visibility;
    out["fog"] = s.fog;
    out["air_density"] = s.air_density;
    return out;
}

namespace {

json weather_at_schema() {
    return {{"type", "object"},
            {"properties",
             {{"body", {{"type", "string"}, {"description", "A body name (\"b1\"). Default: the home body."}}},
              {"latitude", {{"type", "number"}, {"minimum", -90}, {"maximum", 90}, {"default", 0}}},
              {"longitude", {{"type", "number"}, {"default", 0}}},
              {"position",
               {{"type", "array"},
                {"items", {{"type", "number"}}},
                {"minItems", 3},
                {"maxItems", 3},
                {"description", "Body-fixed meters from the body's center, instead of latitude/longitude."}}},
              {"height", {{"type", "number"}, {"description", "Meters above the ground. Default 10."}}},
              {"canonical",
               {{"type", "boolean"},
                {"default", false},
                {"description", "true: the canonical weather alone, without forced weather (WeatherOverride)."}}},
              {"tick",
               {{"type", "string"},
                {"pattern", "^[0-9]+$"},
                {"description", "Universe tick (60 per second) as a decimal string. Default: the universe's."}}}}},
            {"additionalProperties", false}};
}

json forecast_schema() {
    json s = weather_at_schema();
    s["properties"].erase("tick");
    s["properties"]["from_tick"] = {{"type", "string"},
                                    {"pattern", "^[0-9]+$"},
                                    {"description", "The first tick, a decimal string. Default: the universe's."}};
    s["properties"]["step_hours"] = {{"type", "number"}, {"exclusiveMinimum", 0}, {"default", 3}};
    s["properties"]["count"] = {{"type", "integer"}, {"minimum", 1}, {"maximum", max_forecast}, {"default", 8}};
    return s;
}

json weather_systems_schema() {
    return {{"type", "object"},
            {"properties",
             {{"body", {{"type", "string"}, {"description", "A body name (\"b1\"). Default: the home body."}}},
              {"tick",
               {{"type", "string"},
                {"pattern", "^[0-9]+$"},
                {"description", "Universe tick as a decimal string. Default: the universe's."}}}}},
            {"additionalProperties", false}};
}

/// `canonical: true` asks for the canonical weather alone (no WeatherOverride).
bool canonical_only(const json& args) {
    return args.contains("canonical") && args["canonical"].is_boolean() && args["canonical"].get<bool>();
}

Result<json> weather_at(World& world, Weather& weather, const json& args) {
    auto w = where_argument(world, weather, args, false);
    if (!w) {
        return std::unexpected(w.error());
    }
    double forced = 0.0;
    const WeatherSample s = canonical_only(args)
                                ? weather.sample(w->body, w->position, w->height, w->tick)
                                : weather_effective(world, weather, w->body, w->position, w->height, w->tick, &forced);
    json out = weather_json(s, w->position);
    out["body"] = services(world).get<UniverseWorld>().system().bodies[w->body].name;
    out["tick"] = dec(w->tick);
    out["forced"] = forced;
    return out;
}

Result<json> forecast(World& world, Weather& weather, const json& args) {
    json place = args;
    if (place.contains("from_tick")) {
        place["tick"] = place["from_tick"];
        place.erase("from_tick");
    }
    place.erase("step_hours");
    place.erase("count");
    place.erase("canonical");
    auto w = where_argument(world, weather, place, true);
    if (!w) {
        return std::unexpected(w.error());
    }
    auto step_hours = number(args, "step_hours", 3.0);
    if (!step_hours) {
        return std::unexpected(step_hours.error());
    }
    if (*step_hours <= 0.0) {
        return invalid("'step_hours' must be positive");
    }
    std::int64_t count = 8;
    if (args.contains("count")) {
        if (!args["count"].is_number_integer() || args["count"].get<std::int64_t>() < 1 ||
            args["count"].get<std::int64_t>() > max_forecast) {
            return invalid(std::format("'count' must be an integer in [1, {}]", max_forecast));
        }
        count = args["count"].get<std::int64_t>();
    }
    const auto step = std::max<std::int64_t>(
        static_cast<std::int64_t>(std::llround(*step_hours * 3600.0 * static_cast<double>(ticks_per_second))), 1);
    if (w->tick + step * (count - 1) >= tick_limit) {
        return invalid("the forecast runs past the last tick (2^53)");
    }
    const auto model = weather.model(w->body);
    const Local axes = local_axes(w->position / length(w->position));
    // Forced weather holds as it is now (an override has no end in time).
    const UniverseWorld& universe = services(world).get<UniverseWorld>();
    const std::vector<ActiveWeatherOverride> overrides =
        canonical_only(args) ? std::vector<ActiveWeatherOverride>{} : weather_overrides(world, universe, w->body);
    json entries = json::array();
    for (std::int64_t i = 0; i < count; ++i) {
        const std::int64_t tick = w->tick + step * i;
        WeatherSample s = model->sample(model->at(tick), w->position, w->height);
        if (!overrides.empty()) {
            apply_weather_overrides(overrides, w->position, universe.system().bodies[w->body].radius,
                                    universe.system().scale.s_a, s);
        }
        const json wind = wind_json(s.wind_mean, axes);
        entries.push_back({{"tick", dec(tick)},
                           {"hours_ahead", static_cast<double>(step * i) / (3600.0 * ticks_per_second)},
                           {"condition", std::string(condition(s))},
                           {"temperature_c", s.temperature_c},
                           {"wind_speed", wind["speed"]},
                           {"wind_from_deg", wind["from_deg"]},
                           {"gust", s.gust},
                           {"cloud_cover", s.cloud_cover},
                           {"precipitation_mm_h", s.precipitation},
                           {"precipitation_kind", std::string(to_string(s.precipitation_kind))},
                           {"storm_kind", std::string(to_string(s.storm_kind))},
                           {"pressure_hpa", s.pressure * 0.01},
                           {"visibility_m", s.visibility}});
    }
    json out = place_json(w->position);
    out["body"] = services(world).get<UniverseWorld>().system().bodies[w->body].name;
    out["height"] = w->height;
    out["from_tick"] = dec(w->tick);
    out["step_ticks"] = dec(step);
    out["forecast"] = std::move(entries);
    return out;
}

Result<json> weather_systems(World& world, Weather& weather, const json& args) {
    auto u = ready_universe(world);
    if (!u) {
        return std::unexpected(u.error());
    }
    auto body = body_argument(**u, args);
    auto tick = tick_argument(args, "tick", (*u)->tick());
    if (!body || !tick) {
        return std::unexpected(!body ? body.error() : tick.error());
    }
    const auto model = weather.model((*body)->index);
    const WeatherBody& b = model->body();
    json out = {{"body", (*body)->name},
                {"tick", dec(*tick)},
                {"atmosphere", b.atmosphere},
                {"condensable", std::string(to_string(b.condensable))},
                {"acidic", b.acidic},
                {"dusty", b.dusty},
                {"cells_per_hemisphere", b.cells_per_hemisphere},
                {"hadley_edge_deg", b.hadley_edge / deg},
                {"systems", json::array()}};
    if (!b.atmosphere) {
        return out;
    }
    const WeatherTick& w = weather.at((*body)->index, *tick);
    out["subsolar_latitude_deg"] = w.subsolar_latitude / deg;
    out["thermal_equator_deg"] = w.thermal_equator / deg;
    for (const PressureSystem& s : w.systems) {
        const double longitude = s.longitude > pi ? s.longitude - 2.0 * pi : s.longitude;
        out["systems"].push_back(
            {{"slot", s.slot},
             {"kind", std::string(to_string(s.kind))},
             {"latitude", s.latitude / deg},
             {"longitude", longitude / deg},
             {"radius_km", s.radius * (*body)->radius * 1e-3},
             {"radius_physical_km", s.radius * b.physical_radius * 1e-3},
             {"wind", s.wind},
             {"peak_wind", s.peak_wind},
             {"pressure_anomaly_hpa", s.pressure * 0.01},
             {"life", s.life},
             {"storm", s.kind != PressureKind::high && s.wind * std::sqrt(b.surface_density / 1.225) >= 17.0},
             {"born_tick", dec(s.born)},
             {"dies_tick", dec(s.dies)}});
    }
    return out;
}

}  // namespace

math::dvec3 WeatherWind::wind_at(const math::dvec3& body_fixed, std::int64_t tick) const {
    std::shared_ptr<const WeatherTick> w;
    {
        const std::lock_guard lock(mutex_);
        if (!last_ || last_->tick != tick) {
            last_ = std::make_shared<const WeatherTick>(model_->at(tick));
        }
        w = last_;
    }
    return model_->sample(*w, body_fixed, 10.0).wind_10m;
}

WeatherModule::WeatherModule(World& world) {
    world.module<WeatherModule>();
    Services& registry = services(world);
    const auto* universe = registry.find<UniverseWorld>();
    VEACH_ASSERT(universe != nullptr, "WeatherModule is imported by UniverseModule, after it provides UniverseWorld");
    auto state = std::make_shared<Weather>(*universe, registry.find<JobSystem>());
    registry.provide<Weather>(*state);

    using Handler = Result<json> (*)(World&, Weather&, const json&);
    struct Function {
        const char* name;
        const char* description;
        json schema;
        Handler handler;
    };
    const std::vector<Function> functions{
        {"weather_at",
         "The canonical weather at a point of a body in the realized universe (docs/specs/weather/spec.md): wind "
         "(speed m/s, the direction it blows from, gusts), pressure, temperature, humidity, clouds, precipitation "
         "rate and kind (rain, snow, acid or methane rain, CO2 snow), dust or ash, the storm, visibility, air "
         "density, and a one-word condition. The same bits on every machine; any tick can be asked. Read-only.",
         weather_at_schema(), weather_at},
        {"forecast",
         "The weather at a point at future ticks: the same function as weather_at, summarized per step (condition, "
         "temperature, wind, precipitation, storm). Read-only.",
         forecast_schema(), forecast},
        {"weather_systems",
         "A body's moving highs, lows and tropical cyclones at a tick (where, how strong, how big, how old, which "
         "are storms) and its circulation (cells per hemisphere, what condenses). Read-only.",
         weather_systems_schema(), weather_systems},
    };
    auto* tools = registry.find<McpTools>();
    auto* scripts = registry.find<ScriptFunctions>();
    for (const Function& f : functions) {
        const Handler handler = f.handler;
        const auto call = [state, handler](World& w, const json& args) {
            return handler(w, *state, args);
        };
        if (tools != nullptr) {
            auto added = tools->add({.name = f.name,
                                     .description = f.description,
                                     .input_schema = f.schema,
                                     .handler = [call](World& w, const json& args) -> Result<McpToolOutput> {
                                         auto r = call(w, args);
                                         if (!r) {
                                             return std::unexpected(r.error());
                                         }
                                         return McpToolOutput{std::move(*r)};
                                     }});
            if (!added) {
                log::error("space", added.error());
            }
        }
        if (scripts != nullptr) {
            if (auto added = scripts->add({.name = f.name, .description = f.description, .handler = call}); !added) {
                log::error("space", added.error());
            }
        }
    }
    // Home's sea follows the weather's wind (VCH-155), unless a WindStub on the universe holds it steady (labs, tests).
    world.system<const Universe>("WeatherWindsTheSea").kind<phase::Input>().each([state](Entity e, const Universe&) {
        World w = e.world();
        auto* universe = services(w).find<UniverseWorld>();
        if (universe == nullptr || !universe->ready() || e.has<WindStub>()) {
            return;
        }
        const std::uint32_t home = universe->home().index;
        if (universe->ocean(home) == nullptr) {
            return;
        }
        const auto model = state->model(home);
        const auto* current = dynamic_cast<const WeatherWind*>(universe->wind(home).get());
        if (model != nullptr && (current == nullptr || current->model() != model.get())) {
            universe->set_wind(home, std::make_shared<WeatherWind>(model));
        }
    });
    // A new universe drops every model (they are keyed by it anyway); the observer also keeps the service alive.
    world.observer<const Universe>("WeatherUniverseSet").event(OnSet).each([state](Entity, const Universe&) {
        state->clear();
    });
}

}  // namespace veach::space
