#pragma once

// veach: canonical
// The canonical weather (docs/specs/weather/spec.md, ADR 0112, VCH-154 phase 1): a clock function (ADR 0057) of the
// universe seed, the body and the tick, so any machine, any server and any tick agree without syncing state, a tick
// far ahead is evaluated directly (catch-up is free) and the forecast is the same function at future ticks.
// Canonical (ADR 0043): + − × ÷ √, floor and veach::dmath; every seeded value is veach::hash (ADR 0044).
//
// The model, per body with an atmosphere:
//
//   bands     prevailing winds from rotation: n circulation cells per hemisphere (Hadley, Ferrel, polar on an
//             Earth-like rotator) from the Held-Hou width of the Hadley cell, n = round(90° / φ_H) in [1, 7], so
//             slow rotators get one wide cell; trade easterlies, westerlies and polar easterlies alternate, with jets
//             at the cells' edges aloft (one superrotating jet on a slow rotator). The bands follow the thermal
//             equator, half the subsolar latitude (seasons from the rails).
//   systems   moving highs and lows (and tropical cyclones on warm wet worlds), each a slot whose generations are
//             drawn by hash(seed, "weather:system", body, slot, generation): where it is born, how strong, how big
//             and how long it lives; it drifts along its band in closed form. Its wind is the gradient of a
//             compact pressure bump turned by the hemisphere's rotation (lows counterclockwise in the north), with
//             surface friction turning it 25° across the isobars into lows.
//   climate   the mean temperature and moisture per sim cell (sim_cells.hpp), from the biome stage's climate fields
//             when the body has a planet terrain, else a closed form, plus the season, the day (the sun's lagged
//             elevation: afternoon convection) and the systems' lift.
//   channels  wind at a point and height (log profile to 10 m, the boundary layer, the jet at the tropopause),
//             gusts (value noise in space and tick), pressure, temperature, humidity, cloud cover and type,
//             precipitation rate and kind from what condenses on the body (water, methane, CO2) and its temperature,
//             dust lifted by wind on dry worlds, ash from a per-cell eruption schedule on volcanic ground, storms
//             (thresholds on those channels), visibility, air density.
//
// Scale (ADR 0049): the pattern is the physical planet's, on the body's unit sphere: band count, system sizes in
// angle and their drift in angle per second come from the physical radius, so a planet at s = 0.01 carries Earth's
// weather map shrunk onto it, with Earth's timing. Wind speeds are physical m/s at every scale (they push craft);
// heights in the air follow s_a (the boundary layer, cloud base, tropopause); gust and roughness lengths are real
// meters.
//
//   auto model = veach::space::WeatherModel::make(system, home, veach::space::closed_form_climate(*system, home));
//   veach::space::WeatherTick w = model->at(tick);            // the systems and the sun at this tick
//   veach::space::WeatherSample s = model->sample(w, position_body_fixed, height_above_ground);

#include <veach/core/math.hpp>
#include <veach/space/realization.hpp>
#include <veach/space/sim_cells.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace veach::space {

/// What condenses and falls on a body (a first classifier from the atmosphere record; the composition gains
/// condensables of its own later).
enum class Condensable : std::uint8_t { none, water, methane, carbon_dioxide };

/// What falls.
enum class Precipitation : std::uint8_t {
    none,
    rain,
    sleet,
    snow,
    acid_rain,  ///< water rain in CO2-rich air (carbonic, pH below 5)
    methane_rain,
    methane_snow,
    carbon_dioxide_snow,
};

/// What the wind carries.
enum class Airborne : std::uint8_t { none, dust, ash };

/// The storm at a point: the strongest of the thresholds that holds.
enum class Storm : std::uint8_t { none, gale, thunderstorm, tropical_cyclone, blizzard, dust_storm, ash_storm };

enum class PressureKind : std::uint8_t { low, high, tropical };

[[nodiscard]] std::string_view to_string(Condensable value);
[[nodiscard]] std::string_view to_string(Precipitation value);
[[nodiscard]] std::string_view to_string(Airborne value);
[[nodiscard]] std::string_view to_string(Storm value);
[[nodiscard]] std::string_view to_string(PressureKind value);

/// One sim cell's climate means.
struct CellClimate {
    double temperature_c = 0.0;  ///< annual mean at the ground
    double moisture = 0.0;       ///< 0 (desert) to 1 (wet)
    double volcanic = 0.0;       ///< 0 to 1: how much of the cell is active volcanic ground (eruptions, ash)
};

/// The closed-form climate (no planet terrain): the body's mean temperature with an equator-to-pole drop, moisture
/// by atmosphere kind with seeded value noise. One entry per sim cell.
[[nodiscard]] std::vector<CellClimate> closed_form_climate(const StarSystem& system, const RealizedBody& body);

/// The body's weather constants, derived once from its records.
struct WeatherBody {
    std::uint64_t seed = 0;     ///< the universe seed
    std::uint64_t address = 0;  ///< the body's address: the hash id
    std::uint32_t index = 0;
    bool atmosphere = false;
    double radius = 0.0;            ///< m, realized
    double physical_radius = 0.0;   ///< m
    double s_a = 1.0;               ///< heights in the air × s_a
    double gravity = 0.0;           ///< m/s²
    double spin_rate = 0.0;         ///< rad/s about +Y
    double day_s = 0.0;             ///< sidereal day, s
    double surface_pressure = 0.0;  ///< Pa, mean
    double surface_density = 0.0;   ///< kg/m³ at the ground, physical
    double scale_height = 0.0;      ///< m, realized
    double top = 0.0;               ///< m above the radius, realized
    double lapse_rate = 0.0;        ///< K per physical m
    double tropopause = 0.0;        ///< m, realized
    double boundary_layer = 0.0;    ///< m, realized
    double co2_fraction = 0.0;
    Condensable condensable = Condensable::none;
    double wetness = 0.0;          ///< 0 to 1: how much of the condensable cycles
    bool acidic = false;           ///< water rain falls as acid rain
    bool dusty = false;            ///< loose dry regolith the wind can lift
    double dust_threshold = 0.0;   ///< m/s at 10 m: the wind that lifts dust
    double base_visibility = 0.0;  ///< m in clear air
    std::uint32_t cells_per_hemisphere = 1;
    double hadley_edge = 0.0;          ///< rad: Held-Hou's φ_H, before rounding to cells
    double surface_wind_factor = 1.0;  ///< surface winds × this against Earth's (from the air's density)
    double band_wind = 0.0;            ///< m/s: the surface bands' amplitude
    double jet = 0.0;                  ///< m/s: the jets at the tropopause
    double system_radius = 0.0;        ///< rad (chord on the unit sphere): a typical system's radius
    double system_life_s = 0.0;        ///< s: a typical extratropical system's life
    double seasonal_k = 0.0;           ///< K: the seasonal swing's amplitude
    double diurnal_k = 0.0;            ///< K: the day's swing
    std::int32_t node = -1;            ///< the body's node in the orbit tree
    std::int32_t star_node = -1;
    std::int64_t lag_ticks = 0;  ///< the convection's lag behind the sun (2 hours of a 24-hour day)
};

/// A high, low or tropical cyclone at a tick.
struct PressureSystem {
    std::uint32_t slot = 0;
    std::int64_t generation = 0;
    PressureKind kind = PressureKind::low;
    math::dvec3 center{0.0};  ///< unit, body-fixed
    math::dvec3 front{0.0};   ///< unit: the center of its cloud shield (lows lead east and poleward)
    double latitude = 0.0;    ///< rad (display)
    double longitude = 0.0;   ///< rad (display)
    double radius = 0.0;      ///< chord on the unit sphere
    double peak_wind = 0.0;   ///< m/s at full strength
    double wind = 0.0;        ///< m/s now (peak × the life envelope)
    double pressure = 0.0;    ///< Pa: the anomaly at its center now (negative for lows)
    double life = 0.0;        ///< 0 (born) to 1 (gone)
    double intensity = 0.0;   ///< 0 to 1: the life envelope
    std::int64_t born = 0;    ///< tick
    std::int64_t dies = 0;    ///< tick
    double sense = 1.0;       ///< +1 cyclonic (lows), −1 anticyclonic (highs)
};

/// What the weather of a body is at one tick, before any point is asked: its systems and its sun.
struct WeatherTick {
    std::int64_t tick = 0;
    math::dvec3 sun{0.0, 1.0, 0.0};      ///< unit, body-fixed, toward the star
    math::dvec3 sun_lag{0.0, 1.0, 0.0};  ///< the same lag_ticks earlier (the day's convection peaks after noon)
    double subsolar_latitude = 0.0;      ///< rad
    double thermal_equator = 0.0;        ///< rad: the bands' equator
    std::vector<PressureSystem> systems;
};

/// The channels at a point. Vectors are body-fixed and horizontal (tangent to the sphere).
struct WeatherSample {
    bool atmosphere = false;
    std::uint32_t cell = 0;         ///< the sim cell
    double height = 0.0;            ///< m above the ground, as asked
    math::dvec3 wind{0.0};          ///< m/s at the height, with gusts: what a craft feels
    math::dvec3 wind_mean{0.0};     ///< m/s at the height, without gusts
    math::dvec3 wind_10m{0.0};      ///< m/s, mean, 10 m above the ground
    double gust = 0.0;              ///< m/s: the peak gust speed at 10 m
    double pressure = 0.0;          ///< Pa at the ground
    double pressure_anomaly = 0.0;  ///< Pa: the systems' part of it
    double temperature_c = 0.0;     ///< at the height
    double surface_temperature_c = 0.0;
    double humidity = 0.0;       ///< 0 to 1, of the condensable
    double cloud_cover = 0.0;    ///< 0 to 1
    double cloud_type = 0.0;     ///< 0 stratiform to 1 cumulonimbus
    double cloud_base = 0.0;     ///< m above the ground (realized)
    double cloud_top = 0.0;      ///< m above the ground (realized)
    double precipitation = 0.0;  ///< mm/h, liquid equivalent
    Precipitation precipitation_kind = Precipitation::none;
    double airborne = 0.0;  ///< 0 to 1: dust or ash in the air
    Airborne airborne_kind = Airborne::none;
    double storm = 0.0;  ///< 0 to 1
    Storm storm_kind = Storm::none;
    double visibility = 0.0;   ///< m
    double fog = 0.0;          ///< 0 to 1: radiation fog (saturated, calm air by night and at dawn); in visibility too
    double air_density = 0.0;  ///< kg/m³ at the height
};

/// A one-word summary for displays and forecasts: "clear", "partly_cloudy", "overcast", "fog", "rain", "snow",
/// "thunderstorm", "tropical_cyclone", "dust_storm"... (the storm's or the precipitation's kind when there is one).
[[nodiscard]] std::string_view condition(const WeatherSample& s);

class WeatherModel {
public:
    /// The model of `body` (any body: one without an atmosphere answers vacuum). `climate` has sim_cell_count
    /// entries (closed_form_climate, or the planet terrain's, weather_module.hpp).
    [[nodiscard]] static std::shared_ptr<const WeatherModel> make(std::shared_ptr<const StarSystem> system,
                                                                  std::uint32_t body, std::vector<CellClimate> climate);

    [[nodiscard]] const WeatherBody& body() const { return body_; }
    [[nodiscard]] std::span<const CellClimate> climate() const { return climate_; }
    [[nodiscard]] bool atmosphere() const { return body_.atmosphere; }

    /// The systems and the sun at `tick`. Pure: any tick, in any order.
    [[nodiscard]] WeatherTick at(std::int64_t tick) const;

    /// Every channel at a body-fixed position (m from the center) `height` m above the ground (the caller knows the
    /// ground; negative is taken as 0).
    [[nodiscard]] WeatherSample sample(const WeatherTick& w, const math::dvec3& position, double height) const;
    /// Only the wind (with gusts) and the air density: what flight reads each step.
    struct Air {
        math::dvec3 wind{0.0};
        double density = 0.0;
    };
    [[nodiscard]] Air air(const WeatherTick& w, const math::dvec3& position, double height) const;
    /// The air density `height` m above the ground (exponential over the realized scale height; 0 above the top).
    [[nodiscard]] double air_density(double height) const;

    /// The same channels at `count` ticks from `from`, `step` apart: the forecast.
    [[nodiscard]] std::vector<WeatherSample> forecast(const math::dvec3& position, double height, std::int64_t from,
                                                      std::int64_t step, std::uint32_t count) const;
    /// Each sim cell's channels at its center, 10 m up.
    [[nodiscard]] std::vector<WeatherSample> cells(const WeatherTick& w) const;

private:
    struct Pass;  // the bands' and systems' winds at a point, and what the systems do to the air there
    [[nodiscard]] Pass pass(const WeatherTick& w, const math::dvec3& position) const;
    [[nodiscard]] math::dvec3 mean_wind(const Pass& p, double height) const;
    [[nodiscard]] math::dvec3 gusty(const Pass& p, const math::dvec3& position, const math::dvec3& mean, double height,
                                    std::int64_t tick) const;
    [[nodiscard]] CellClimate climate_at(const CellBlend& blend) const;
    [[nodiscard]] double ash_at(const CellBlend& blend, std::int64_t tick) const;

    std::shared_ptr<const StarSystem> system_;
    WeatherBody body_;
    std::vector<CellClimate> climate_;
    bool volcanic_ = false;     ///< any cell can erupt
    double log_surface_ = 1.0;  ///< ln(10 m / z0)
    double log_layer_ = 1.0;    ///< ln(boundary layer / 10 m)
    std::uint64_t gust_along_ = 0, gust_across_ = 0, humidity_noise_ = 0, convection_noise_ = 0;
};

/// A hash over samples (every field's bits, in declaration order): what the cross-platform tests commit.
[[nodiscard]] std::uint64_t weather_hash(std::span<const WeatherSample> samples);
/// A hash over a tick's systems.
[[nodiscard]] std::uint64_t weather_hash(const WeatherTick& w);

}  // namespace veach::space
