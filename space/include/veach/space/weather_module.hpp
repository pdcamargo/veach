#pragma once

// The weather in a world (docs/specs/weather/spec.md, VCH-154): the canonical weather (veach/space/weather.hpp) of a
// realized universe's bodies, as a service, and its channels for agents and scripts alike. UniverseModule imports it.
//
//   auto& weather = veach::services(world).get<veach::space::Weather>();
//   veach::space::WeatherSample s = weather.sample(home, position_body_fixed, height_above_ground, tick);
//
// The same three functions are MCP tools (`--mcp`) and Luau functions (`veach.call(name, args)`), with the same
// arguments and results:
//
//   weather_at { body?, latitude?, longitude?, position?, height?, tick? }
//       Every channel at a point: wind (speed, the direction it comes from, gusts), pressure, temperature,
//       humidity, clouds, precipitation and its kind, dust or ash, the storm, visibility, air density, a one-word
//       condition. `position` is body-fixed meters; otherwise latitude/longitude in degrees on the ground. `height`
//       is meters above the ground (default 10). Defaults: the home body, the universe's tick.
//   forecast { body?, latitude, longitude, height?, from_tick?, step_hours?, count? }
//       The same channels, summarized, at `count` ticks (default 8, at most 240) `step_hours` apart (default 3)
//       from `from_tick` (default: now): the forecast is the weather function at future ticks.
//   weather_systems { body?, tick? }
//       The body's highs, lows and tropical cyclones at a tick: where, how strong, how big, how old, which are
//       storms; and its circulation (cells per hemisphere, what condenses).
//
// 64-bit integers (ticks) are decimal strings in arguments and results (ADR 0046). All three are read-only.

#include <veach/space/biomes.hpp>
#include <veach/space/weather.hpp>
#include <veach/water/ocean.hpp>

#include <mutex>

#include <veach/veach.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <memory>

namespace veach::space {

class UniverseWorld;

/// A body's climate per sim cell from its planet terrain (the biome stage's temperature and moisture at each cell's
/// center; volcanic ground from lava biomes and volcano features). `jobs` may be null (then serial).
[[nodiscard]] std::vector<CellClimate> terrain_climate(const PlanetTerrain& planet, const RealizedBody& body,
                                                       JobSystem* jobs);

/// The weather of a realized universe's bodies. A service of WeatherModule.
class Weather {
public:
    Weather(const UniverseWorld& universe, JobSystem* jobs) : universe_(&universe), jobs_(jobs) {}

    /// The model of `body`, built on first use: from its planet terrain's climate if it has one (home and its moons),
    /// else the closed form; rebuilt when the universe or that terrain changes. Null before the universe is ready.
    [[nodiscard]] std::shared_ptr<const WeatherModel> model(std::uint32_t body);
    /// The systems and the sun at `tick` (the last tick asked is kept per body).
    [[nodiscard]] const WeatherTick& at(std::uint32_t body, std::int64_t tick);
    [[nodiscard]] WeatherSample sample(std::uint32_t body, const math::dvec3& position, double height,
                                       std::int64_t tick);
    [[nodiscard]] WeatherModel::Air air(std::uint32_t body, const math::dvec3& position, double height,
                                        std::int64_t tick);
    /// The ground's distance from the body's center under a direction: its planet terrain's height, else its radius.
    [[nodiscard]] double ground_radius(std::uint32_t body, const math::dvec3& direction) const;
    /// Forgets every model (they are rebuilt on next use).
    void clear() { entries_.clear(); }

private:
    struct Entry {
        std::shared_ptr<const WeatherModel> model;
        const void* system = nullptr;   ///< the StarSystem it was built for
        const void* terrain = nullptr;  ///< the PlanetTerrain it was built from (null: closed form)
        std::shared_ptr<WeatherTick> last;
    };
    const UniverseWorld* universe_;
    JobSystem* jobs_;
    std::map<std::uint32_t, Entry> entries_;
};

/// The weather's wind as the sea reads it (water::WindField, ADR 0110 decision 4): the mean wind 10 m above the
/// surface, canonical like the rest of the weather. The last tick's systems are kept, so the sea's per-tick reads share
/// them.
class WeatherWind final : public water::WindField {
public:
    explicit WeatherWind(std::shared_ptr<const WeatherModel> model) : model_(std::move(model)) {}
    [[nodiscard]] math::dvec3 wind_at(const math::dvec3& body_fixed, std::int64_t tick) const override;
    [[nodiscard]] const WeatherModel* model() const { return model_.get(); }

private:
    std::shared_ptr<const WeatherModel> model_;
    mutable std::mutex mutex_;
    mutable std::shared_ptr<const WeatherTick> last_;
};

/// A weather sample as the MCP tools and veach.call return it (degrees, hPa, the wind's local components).
[[nodiscard]] nlohmann::json weather_json(const WeatherSample& s, const math::dvec3& position);

struct WeatherModule {
    explicit WeatherModule(World& world);
};

}  // namespace veach::space
