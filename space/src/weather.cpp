// veach: canonical (weather.hpp): + − × ÷ √, floor and veach::dmath; seeded values from veach::hash.
#include <veach/space/weather.hpp>

#include "surface_internal.hpp"

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>
#include <veach/space/clock.hpp>
#include <veach/space/gen/atmosphere.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <utility>

namespace veach::space {

namespace {

namespace sg = ::space::gen;
using math::dvec3;

constexpr double pi = 3.141592653589793238462643383279502884;
constexpr double deg = pi / 180.0;
constexpr double day_s = 86'400.0;
constexpr double earth_spin = 7.2921159e-5;         ///< rad/s
constexpr double earth_density = 1.225;             ///< kg/m³
constexpr double earth_pressure = 101'325.0;        ///< Pa
constexpr double gas_constant = 8.314462618;        ///< J/(mol K)
constexpr double roughness = 0.03;                  ///< m: z0 of open grassland
constexpr double gust_spacing = 150.0;              ///< m (real meters): the gusts' lattice
constexpr std::int64_t gust_period = 300;           ///< ticks (5 s)
constexpr double cos_inflow = 0.90630778703664994;  ///< cos 25°: friction turns surface winds across isobars
constexpr double sin_inflow = 0.42261826174069944;
constexpr double equator_soft = 0.13917310096006544;  ///< sin 8°: the rotational wind fades toward the equator
constexpr std::uint32_t extratropical_slots = 24;     ///< even slots north, odd south
constexpr std::uint32_t tropical_slots = 6;
constexpr std::int64_t eruption_period = 3 * ticks_per_day;

// Domains (ADR 0044: hashes of stable names).
constexpr std::uint64_t domain_system = hash_id("weather:system");
constexpr std::uint64_t domain_system_offset = hash_id("weather:system.offset");
constexpr std::uint64_t domain_eruption = hash_id("weather:eruption");
constexpr std::uint64_t domain_eruption_offset = hash_id("weather:eruption.offset");
constexpr std::uint64_t domain_gust_along = hash_id("weather:gust.along");
constexpr std::uint64_t domain_gust_across = hash_id("weather:gust.across");
constexpr std::uint64_t domain_humidity = hash_id("weather:humidity");
constexpr std::uint64_t domain_convection = hash_id("weather:convection");
constexpr std::uint64_t domain_climate = hash_id("weather:climate");

double length(const dvec3& v) {
    return std::sqrt(math::dot(v, v));
}

dvec3 unit(const dvec3& v) {
    return v / length(v);
}

double clamp01(double x) {
    return std::clamp(x, 0.0, 1.0);
}

/// Hermite smoothstep from e0 to e1 (either order).
double smoothstep(double e0, double e1, double x) {
    const double t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0 - 2.0 * t);
}

/// (1 − t²)² on (−1, 1), 0 outside: a compact C1 bump.
double bump(double t) {
    if (t <= -1.0 || t >= 1.0) {
        return 0.0;
    }
    const double a = 1.0 - t * t;
    return a * a;
}

/// 16 x² (1 − x)²: a life envelope, 0 at both ends, 1 in the middle.
double envelope(double x) {
    const double a = x * (1.0 - x);
    return 16.0 * a * a;
}

std::int64_t floor_div(std::int64_t a, std::int64_t b) {
    std::int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) {
        --q;
    }
    return q;
}

std::uint64_t pack(std::int64_t x, std::int64_t y, std::int64_t z) {
    constexpr std::uint64_t mask = (std::uint64_t{1} << 21) - 1u;
    constexpr std::int64_t bias = std::int64_t{1} << 20;
    return (static_cast<std::uint64_t>(x + bias) & mask) | ((static_cast<std::uint64_t>(y + bias) & mask) << 21) |
           ((static_cast<std::uint64_t>(z + bias) & mask) << 42);
}

double signed_unit(std::uint64_t h) {
    return unit_double(h) * 2.0 - 1.0;
}

struct Noise2 {
    double a = 0.0, b = 0.0;
};
Noise2 value_noise2(std::uint64_t key_a, std::uint64_t key_b, const dvec3& p, std::int64_t tick, std::int64_t period) {
    const double fx0 = std::floor(p.x), fy0 = std::floor(p.y), fz0 = std::floor(p.z);
    const auto ix = static_cast<std::int64_t>(fx0), iy = static_cast<std::int64_t>(fy0),
               iz = static_cast<std::int64_t>(fz0);
    const auto smooth = [](double t) {
        return t * t * (3.0 - 2.0 * t);
    };
    const double sx = smooth(p.x - fx0), sy = smooth(p.y - fy0), sz = smooth(p.z - fz0);
    const std::int64_t knot = floor_div(tick, period);
    const double st = smooth(static_cast<double>(tick - knot * period) / static_cast<double>(period));
    const auto blend = [&](const double* c) {
        const double x00 = c[0] + (c[1] - c[0]) * sx, x10 = c[2] + (c[3] - c[2]) * sx;
        const double x01 = c[4] + (c[5] - c[4]) * sx, x11 = c[6] + (c[7] - c[6]) * sx;
        const double y0 = x00 + (x10 - x00) * sy, y1 = x01 + (x11 - x01) * sy;
        return y0 + (y1 - y0) * sz;
    };
    double out_a[2] = {0.0, 0.0}, out_b[2] = {0.0, 0.0};
    for (std::int64_t t = 0; t < 2; ++t) {
        double ca[8], cb[8];
        const auto k = static_cast<std::uint64_t>(knot + t);
        for (std::int64_t c = 0; c < 8; ++c) {
            const std::uint64_t corner = pack(ix + (c & 1), iy + ((c >> 1) & 1), iz + ((c >> 2) & 1));
            ca[c] = signed_unit(hash(key_a, corner, k));
            cb[c] = key_b != 0 ? signed_unit(hash(key_b, corner, k)) : 0.0;
        }
        out_a[t] = blend(ca);
        out_b[t] = blend(cb);
    }
    return {out_a[0] + (out_a[1] - out_a[0]) * st, out_b[0] + (out_b[1] - out_b[0]) * st};
}

/// Value noise in [−1, 1]: trilinear over a lattice (p in lattice units) with smoothstep weights, and linear between
/// two time knots `period` ticks apart, with the same weights.
double value_noise(std::uint64_t key, const dvec3& p, std::int64_t tick, std::int64_t period) {
    return value_noise2(key, 0, p, tick, period).a;
}

double molar_mass(std::string_view gas) {
    if (gas == sg::gas_n2) {
        return 0.0280134;
    }
    if (gas == sg::gas_o2) {
        return 0.0319988;
    }
    if (gas == sg::gas_ar) {
        return 0.039948;
    }
    if (gas == sg::gas_co2) {
        return 0.0440095;
    }
    if (gas == sg::gas_ch4) {
        return 0.0160425;
    }
    if (gas == sg::gas_h2) {
        return 0.00201588;
    }
    return 0.0040026;  // He and anything else light
}

/// Molar heat capacity at constant pressure, J/(mol K): diatomic, monatomic, CO2, CH4.
double molar_heat_capacity(std::string_view gas) {
    if (gas == sg::gas_ar || gas == "He") {
        return 20.79;
    }
    if (gas == sg::gas_co2) {
        return 37.1;
    }
    if (gas == sg::gas_ch4) {
        return 35.7;
    }
    return 29.1;
}

/// The local east and north at unit `up` (sun.hpp's convention: east = (−sin λ, 0, −cos λ)).
struct Axes {
    dvec3 east, north;
};
Axes axes_at(const dvec3& up) {
    const double c = std::sqrt(std::max(0.0, 1.0 - up.y * up.y));
    const dvec3 east = c > 1e-9 ? dvec3(up.z, 0.0, -up.x) / c : dvec3(0.0, 0.0, -1.0);
    return {east, math::cross(up, east)};
}

dvec3 direction_at(double latitude, double longitude) {
    const double cl = dmath::cos(latitude);
    return {cl * dmath::cos(longitude), dmath::sin(latitude), -cl * dmath::sin(longitude)};
}

const sg::BodyRecord* record_of(const StarSystem& system, std::uint32_t index) {
    for (const sg::BodyRecord& b : system.record.bodies) {
        if (b.index == index) {
            return &b;
        }
    }
    return nullptr;
}

/// The CO2 frost point at pressure p (Clausius-Clapeyron through 194.7 K at 1 atm, L/R = 3150 K).
double co2_frost_k(double p) {
    return 1.0 / (1.0 / 194.7 - dmath::log(p / earth_pressure) / 3150.0);
}

/// Methane's boiling point at pressure p (through 111.7 K at 1 atm, L/R = 985 K).
double methane_boiling_k(double p) {
    return 1.0 / (1.0 / 111.7 - dmath::log(p / earth_pressure) / 985.0);
}

constexpr double methane_melting_k = 90.7;

struct Band {
    double zonal_surface = 0.0;       ///< m/s east
    double meridional_surface = 0.0;  ///< m/s north
    double zonal_free = 0.0;
    double jet = 0.0;       ///< m/s east at the tropopause
    double humidity = 0.0;  ///< the rain belt at the convergence, the dry belt at the Hadley edge
    double pressure = 0.0;  ///< the semi-permanent belts, as a fraction of the mean surface pressure
};

Band band_at(const WeatherBody& b, double phi_t) {
    Band out;
    const double a = std::min(std::abs(phi_t), 0.5 * pi);
    const auto n = static_cast<double>(b.cells_per_hemisphere);
    const double width = 0.5 * pi / n;
    const double k = std::min(std::floor(a / width), n - 1.0);
    const double s = dmath::sin(pi * a / width);
    double amp = 1.0;
    if (b.cells_per_hemisphere > 1) {
        amp = k == 0.0 ? 0.8 : k == n - 1.0 ? 0.45 : 1.0;
    }
    out.zonal_surface = -b.band_wind * amp * s;
    out.meridional_surface = -0.3 * b.band_wind * amp * s * (phi_t < 0.0 ? -1.0 : 1.0);
    out.zonal_free = 1.4 * out.zonal_surface;
    if (b.cells_per_hemisphere == 1) {
        out.jet = b.jet * dmath::cos(phi_t);  // a slow rotator's superrotation
    } else {
        for (std::uint32_t edge = 1; edge < b.cells_per_hemisphere; ++edge) {
            out.jet += b.jet * (edge == 1 ? 1.0 : 0.8) * bump((a - static_cast<double>(edge) * width) / (width / 3.0));
        }
        out.humidity = 0.2 * bump(a / (width / 3.0)) - 0.15 * bump((a - width) / (width / 3.0));
        // Low at the equatorial trough and every rising edge, high where the air sinks (the subtropical highs):
        // the pressure that balances the bands' winds.
        out.pressure = -0.003 * dmath::cos(pi * a / width);
    }
    return out;
}

void fold(std::uint64_t& h, double v) {
    h = hash(h, std::bit_cast<std::uint64_t>(v));
}
void fold(std::uint64_t& h, std::uint64_t v) {
    h = hash(h, v);
}
void fold(std::uint64_t& h, const dvec3& v) {
    fold(h, v.x);
    fold(h, v.y);
    fold(h, v.z);
}

}  // namespace

std::string_view to_string(Condensable v) {
    switch (v) {
        case Condensable::water: return "water";
        case Condensable::methane: return "methane";
        case Condensable::carbon_dioxide: return "carbon_dioxide";
        case Condensable::none: break;
    }
    return "none";
}

std::string_view to_string(Precipitation v) {
    switch (v) {
        case Precipitation::rain: return "rain";
        case Precipitation::sleet: return "sleet";
        case Precipitation::snow: return "snow";
        case Precipitation::acid_rain: return "acid_rain";
        case Precipitation::methane_rain: return "methane_rain";
        case Precipitation::methane_snow: return "methane_snow";
        case Precipitation::carbon_dioxide_snow: return "carbon_dioxide_snow";
        case Precipitation::none: break;
    }
    return "none";
}

std::string_view to_string(Airborne v) {
    switch (v) {
        case Airborne::dust: return "dust";
        case Airborne::ash: return "ash";
        case Airborne::none: break;
    }
    return "none";
}

std::string_view to_string(Storm v) {
    switch (v) {
        case Storm::gale: return "gale";
        case Storm::thunderstorm: return "thunderstorm";
        case Storm::tropical_cyclone: return "tropical_cyclone";
        case Storm::blizzard: return "blizzard";
        case Storm::dust_storm: return "dust_storm";
        case Storm::ash_storm: return "ash_storm";
        case Storm::none: break;
    }
    return "none";
}

std::string_view to_string(PressureKind v) {
    switch (v) {
        case PressureKind::high: return "high";
        case PressureKind::tropical: return "tropical";
        case PressureKind::low: break;
    }
    return "low";
}

std::string_view condition(const WeatherSample& s) {
    if (!s.atmosphere) {
        return "vacuum";
    }
    if (s.storm_kind != Storm::none) {
        return to_string(s.storm_kind);
    }
    if (s.precipitation_kind != Precipitation::none) {
        if (s.precipitation_kind == Precipitation::rain && s.precipitation >= 8.0) {
            return "heavy_rain";
        }
        return to_string(s.precipitation_kind);
    }
    if (s.airborne_kind == Airborne::dust && s.airborne >= 0.2) {
        return "dust";
    }
    if (s.airborne_kind == Airborne::ash && s.airborne >= 0.2) {
        return "ash_fall";
    }
    if (s.visibility < 1000.0) {
        return "fog";
    }
    if (s.cloud_cover >= 0.85) {
        return "overcast";
    }
    if (s.cloud_cover >= 0.5) {
        return "mostly_cloudy";
    }
    if (s.cloud_cover >= 0.2) {
        return "partly_cloudy";
    }
    return "clear";
}

std::vector<CellClimate> closed_form_climate(const StarSystem& system, const RealizedBody& body) {
    std::vector<CellClimate> out(sim_cell_count);
    const auto* air = detail::air_of(system, body);
    const sg::BodyRecord* record = record_of(system, body.index);
    const double physical_radius = record != nullptr ? record->radius_m : body.radius;
    double mean_c = detail::mean_temperature_k(system, body) - 273.15;
    double base = 0.0;
    if (air != nullptr && air->kind == sg::atmosphere_temperate) {
        mean_c += 33.0;  // surface.cpp's greenhouse for temperate worlds (the atmosphere stage has none yet)
        base = 0.6;
    } else if (air != nullptr && air->kind == sg::atmosphere_hazy) {
        base = 0.5;
    } else if (air != nullptr && air->kind == sg::atmosphere_carbon_dioxide) {
        base = 0.1;
    }
    const std::uint64_t key = hash(system.config.seed, domain_climate, body.address);
    const double lattice = physical_radius / 1.5e6;
    for (std::uint32_t c = 0; c < sim_cell_count; ++c) {
        const dvec3 up = sim_cell_center(SimCell::of_index(c));
        const double latitude = dmath::asin(std::clamp(up.y, -1.0, 1.0));
        const double n = value_noise(key, up * lattice, 0, 1);
        out[c].temperature_c = mean_c + 12.0 - 36.0 * up.y * up.y;
        out[c].moisture = clamp01(base + 0.25 * n - 0.15 * base * bump((std::abs(latitude) - 0.45) / 0.2));
        out[c].volcanic = 0.0;
    }
    return out;
}

std::shared_ptr<const WeatherModel> WeatherModel::make(std::shared_ptr<const StarSystem> system, std::uint32_t index,
                                                       std::vector<CellClimate> climate) {
    auto model = std::make_shared<WeatherModel>();
    model->system_ = system;
    model->climate_ = std::move(climate);
    model->climate_.resize(sim_cell_count);
    model->volcanic_ = std::ranges::any_of(model->climate_, [](const CellClimate& c) { return c.volcanic > 0.0; });
    const RealizedBody& body = system->bodies.at(index);
    WeatherBody& b = model->body_;
    b.seed = system->config.seed;
    b.address = body.address;
    b.index = index;
    b.radius = body.radius;
    const sg::BodyRecord* record = record_of(*system, index);
    b.physical_radius = record != nullptr ? record->radius_m : body.radius;
    b.s_a = system->scale.s_a;
    b.gravity = body.surface_gravity;
    b.node = body.node;
    b.star_node = system->bodies.front().node;
    const Spin& spin = system->orbits.node(body.node).spin;
    b.day_s = spin.period_q > 0 ? seconds_from_period_q(spin.period_q) : 0.0;
    b.spin_rate = b.day_s > 0.0 ? 2.0 * pi / b.day_s : 0.0;
    b.lag_ticks = static_cast<std::int64_t>(std::floor(b.day_s * static_cast<double>(ticks_per_second) / 12.0));

    const auto* air = detail::air_of(*system, body);
    b.atmosphere = body.atmosphere.has_value() && air != nullptr && air->present() && body.atmosphere_top > 0.0;
    if (!b.atmosphere) {
        return model;
    }
    const double p = air->surface_pressure_pa;
    const double t = air->surface_temperature_k;
    double moles = 0.0, mass = 0.0, heat = 0.0;
    for (std::uint32_t i = 0; i < air->gas_count; ++i) {
        const sg::GasShare& g = air->gases.at(i);
        moles += g.fraction;
        mass += g.fraction * molar_mass(g.gas);
        heat += g.fraction * molar_heat_capacity(g.gas);
        if (g.gas == sg::gas_co2) {
            b.co2_fraction = g.fraction;
        }
    }
    const double m = moles > 0.0 ? mass / moles : 0.029;
    const double cp = moles > 0.0 ? heat / moles / m : 1005.0;  // J/(kg K)
    b.surface_pressure = p;
    b.surface_density = p * m / (gas_constant * t);
    b.scale_height = body.atmosphere->rayleigh_height;
    b.top = body.atmosphere_top;
    b.lapse_rate = 0.65 * b.gravity / cp;
    b.tropopause = std::min(1.3 * b.scale_height, 0.8 * b.top);
    b.boundary_layer = std::max(1000.0 * b.s_a, 20.0);

    // What condenses (ADR 0112's first classifier).
    if (air->kind == sg::atmosphere_temperate) {
        b.condensable = Condensable::water;
        b.wetness = 1.0;
    } else if (air->kind == sg::atmosphere_hazy) {
        b.condensable = Condensable::methane;
        b.wetness = 0.5;
    } else if (air->kind == sg::atmosphere_carbon_dioxide) {
        if (t > 273.15 && t < 373.15 && p > 1000.0) {
            b.condensable = Condensable::water;  // liquid water under CO2: carbonic acid rain
            b.wetness = 0.4;
        } else if (t <= 273.15) {
            b.condensable = Condensable::carbon_dioxide;
            b.wetness = 0.2;
        }
    }
    b.acidic = b.condensable == Condensable::water && b.co2_fraction >= 0.01;
    b.dusty = air->aerosol == sg::aerosol_dust || b.condensable == Condensable::none ||
              b.condensable == Condensable::carbon_dioxide;
    b.dust_threshold = std::clamp(7.0 * dmath::pow(earth_density / b.surface_density, 0.25), 4.0, 40.0);
    const double h_physical = b.scale_height / b.s_a;
    const double aerosol_height = air->aerosol_scale_height_m > 0.0 ? air->aerosol_scale_height_m : 1200.0;
    const double extinction =
        air->aerosol_optical_depth / aerosol_height + 1.2e-5 * b.surface_density / earth_density;  // 1/m
    b.base_visibility = std::min(3.912 / extinction, 100'000.0);

    // Bands: Held & Hou (1980), φ_H² = (5/3) g H Δθ/θ₀ / (Ω² R²) with Δθ/θ₀ = 1/3 and H the tropopause.
    const double omega_r = b.spin_rate * b.physical_radius;
    const double phi_h2 =
        omega_r > 0.0 ? (5.0 / 3.0) * b.gravity * (1.3 * h_physical) / 3.0 / (omega_r * omega_r) : 1e9;
    b.hadley_edge = std::sqrt(phi_h2);
    b.cells_per_hemisphere =
        b.hadley_edge >= 0.45 * pi
            ? 1u
            : static_cast<std::uint32_t>(std::clamp(std::floor(0.5 * pi / b.hadley_edge + 0.5), 1.0, 7.0));
    // Surface winds: faster in thin air (weakly: Mars's are two or three times Earth's), slower in dense air (as
    // the inverse square root of density, so they push about as hard: Titan's and Venus's barely blow). The jets
    // aloft follow the weak rule only.
    const double density_ratio = earth_density / b.surface_density;
    const double thin = std::clamp(dmath::pow(density_ratio, 1.0 / 6.0), 0.3, 2.5);
    b.surface_wind_factor = density_ratio >= 1.0 ? thin : std::max(std::sqrt(density_ratio), 0.1);
    b.band_wind = 7.0 * b.surface_wind_factor * (b.cells_per_hemisphere == 1 ? 0.3 : 1.0);
    b.jet = 30.0 * thin * (b.cells_per_hemisphere == 1 ? 1.5 : 1.0);
    const double spin_ratio = b.spin_rate > 0.0 ? std::clamp(earth_spin / b.spin_rate, 0.05, 400.0) : 400.0;
    const double size_m = 1.6e6 * (1.3 * h_physical / 11'000.0) * std::sqrt(spin_ratio);
    b.system_radius = std::clamp(size_m / b.physical_radius, 0.05, 0.6);
    b.system_life_s = std::clamp(5.0 * day_s * std::sqrt(spin_ratio), 2.0 * day_s, 20.0 * day_s);
    b.seasonal_k = 30.0 * std::clamp(dmath::pow(earth_pressure / p, 0.25), 0.1, 1.5);
    b.diurnal_k = 8.0 * std::clamp(dmath::pow(earth_pressure / p, 1.0 / 3.0), 0.05, 8.0);
    model->gust_along_ = hash(b.seed, domain_gust_along, b.address);
    model->gust_across_ = hash(b.seed, domain_gust_across, b.address);
    model->humidity_noise_ = hash(b.seed, domain_humidity, b.address);
    model->convection_noise_ = hash(b.seed, domain_convection, b.address);
    model->log_surface_ = dmath::log(10.0 / roughness);
    model->log_layer_ = dmath::log(b.boundary_layer / 10.0);
    return model;
}

CellClimate WeatherModel::climate_at(const CellBlend& blend) const {
    CellClimate out;
    for (std::size_t k = 0; k < 4; ++k) {
        const CellClimate& c = climate_[blend.cells[k]];
        out.temperature_c += c.temperature_c * blend.weights[k];
        out.moisture += c.moisture * blend.weights[k];
        out.volcanic += c.volcanic * blend.weights[k];
    }
    return out;
}

double WeatherModel::ash_at(const CellBlend& blend, std::int64_t tick) const {
    if (!volcanic_) {
        return 0.0;
    }
    double ash = 0.0;
    for (std::size_t k = 0; k < 4; ++k) {
        const std::uint32_t cell = blend.cells[k];
        const double volcanic = climate_[cell].volcanic;
        if (volcanic <= 0.0) {
            continue;
        }
        const auto offset = range(hash(body_.seed, domain_eruption_offset, body_.address, cell), 0, eruption_period);
        const std::int64_t t = tick + offset;
        const std::int64_t epoch = floor_div(t, eruption_period);
        HashStream s{hash(body_.seed, domain_eruption, body_.address, cell, static_cast<std::uint64_t>(epoch)), 0};
        const double active = s.next_double();
        const double strength = 0.5 + 0.5 * s.next_double();
        if (active < 0.25 * volcanic) {
            const double x = static_cast<double>(t - epoch * eruption_period) / static_cast<double>(eruption_period);
            ash += blend.weights[k] * strength * envelope(x);
        }
    }
    return ash;
}

WeatherTick WeatherModel::at(std::int64_t tick) const {
    WeatherTick w;
    w.tick = tick;
    if (!body_.atmosphere) {
        return w;
    }
    const System& orbits = system_->orbits;
    const auto sun_at = [&](std::int64_t t) {
        const Orientation r = orientation(orbits.node(body_.node).spin, t);
        return r.to_body(unit(orbits.evaluate(body_.star_node, t).position - orbits.evaluate(body_.node, t).position));
    };
    w.sun = sun_at(tick);
    w.sun_lag = sun_at(tick - body_.lag_ticks);
    w.subsolar_latitude = dmath::asin(std::clamp(w.sun.y, -1.0, 1.0));
    w.thermal_equator = 0.5 * w.subsolar_latitude;

    const WeatherBody& b = body_;
    const double width = 0.5 * pi / static_cast<double>(b.cells_per_hemisphere);
    for (std::uint32_t slot = 0; slot < extratropical_slots + tropical_slots; ++slot) {
        const bool tropical = slot >= extratropical_slots;
        if (tropical && (b.cells_per_hemisphere < 2 || b.condensable != Condensable::water)) {
            continue;
        }
        const double life_s = tropical ? 1.4 * b.system_life_s : b.system_life_s;
        const auto generation_ticks =
            static_cast<std::int64_t>(std::floor(1.35 * life_s * static_cast<double>(ticks_per_second)));
        const std::int64_t offset = range(hash(b.seed, domain_system_offset, b.address, slot), 0, generation_ticks);
        const std::int64_t t = tick + offset;
        const std::int64_t generation = floor_div(t, generation_ticks);
        const auto local = static_cast<double>(t - generation * generation_ticks);
        const auto g = static_cast<double>(generation_ticks);
        HashStream s{hash(b.seed, domain_system, b.address, slot, static_cast<std::uint64_t>(generation)), 0};
        // Draws in a fixed order, whatever is used.
        const double d_life = s.next_double(), d_start = s.next_double(), d_kind = s.next_double();
        const double d_lat = s.next_double(), d_lon = s.next_double(), d_peak = s.next_double();
        const double d_size = s.next_double(), d_active = s.next_double();
        const double life_fraction = 0.6 + 0.35 * d_life;
        const double start = (1.0 - life_fraction) * d_start;
        const double x = (local / g - start) / life_fraction;
        if (x < 0.0 || x >= 1.0) {
            continue;
        }
        const double hemisphere = slot % 2 == 0 ? 1.0 : -1.0;
        PressureSystem p;
        p.slot = slot;
        p.generation = generation;
        double lat0 = 0.0, peak = 0.0, radius = 0.0, steer = 0.0, poleward = 0.0;
        if (tropical) {
            p.kind = PressureKind::tropical;
            lat0 = (8.0 + 12.0 * d_lat) * deg;
            const CellClimate genesis = climate_at(sim_cell_blend(direction_at(hemisphere * lat0, 2.0 * pi * d_lon)));
            if (d_active >= 0.6 || genesis.temperature_c < 25.0 || genesis.moisture < 0.5) {
                continue;
            }
            peak = (25.0 + 45.0 * d_peak * d_peak) * b.surface_wind_factor;
            radius = 0.45 * b.system_radius * (0.8 + 0.4 * d_size);
            steer = band_at(b, lat0).zonal_surface;
            poleward = 2.5;
        } else {
            p.kind = d_kind < 0.55 ? PressureKind::low : PressureKind::high;
            double lo = 10.0 * deg, hi = 70.0 * deg;
            if (b.cells_per_hemisphere >= 2) {
                lo = 0.9 * width;
                hi = std::min(2.1 * width, 80.0 * deg);
            }
            lat0 = lo + (hi - lo) * d_lat;
            const double weak = (b.cells_per_hemisphere == 1 ? 0.3 : 1.0) * b.surface_wind_factor;
            const bool low = p.kind == PressureKind::low;
            peak = weak * (low ? 8.0 + 16.0 * d_peak * d_peak : 4.0 + 6.0 * d_peak);
            radius = b.system_radius * (0.7 + 0.7 * d_size) * (low ? 1.0 : 1.3);
            const Band band = band_at(b, lat0);
            steer = std::clamp(band.zonal_free + 0.3 * band.jet, -15.0, 15.0);
            poleward = low ? 1.5 : 0.0;
        }
        const double age_s = x * life_fraction * g / static_cast<double>(ticks_per_second);
        const double lat = std::min(lat0 + poleward * age_s / b.physical_radius, 85.0 * deg);
        const double lon = 2.0 * pi * d_lon + steer * age_s / (b.physical_radius * dmath::cos(lat0));
        p.latitude = hemisphere * lat;
        p.longitude = lon - 2.0 * pi * std::floor(lon / (2.0 * pi));
        p.center = direction_at(p.latitude, p.longitude);
        p.radius = radius;
        p.peak_wind = peak;
        p.life = x;
        p.intensity = envelope(x);
        p.wind = peak * p.intensity;
        p.sense = p.kind == PressureKind::high ? -1.0 : 1.0;
        p.born = tick - static_cast<std::int64_t>(std::floor(x * life_fraction * g));
        p.dies = p.born + static_cast<std::int64_t>(std::floor(life_fraction * g));
        // Gradient-wind balance: |∇p| = ρ U (f + U / r), and the bump's steepest gradient is 1.54 A / L (L: its
        // radius).
        const double f = 2.0 * b.spin_rate * std::max(std::abs(dmath::sin(lat)), equator_soft);
        const double length_m = radius * b.physical_radius;
        const double amplitude = b.surface_density * p.wind * (f * length_m + p.wind) / 1.54;
        p.pressure = -p.sense * std::min(amplitude, 0.08 * b.surface_pressure);
        if (p.kind == PressureKind::high) {
            p.front = p.center;
        } else {
            const Axes a = axes_at(p.center);
            p.front = unit(p.center + (a.east * 0.3 + a.north * (hemisphere * 0.2)) * radius);
        }
        w.systems.push_back(p);
    }
    return w;
}

double WeatherModel::air_density(double altitude) const {
    if (!body_.atmosphere || altitude > body_.top) {
        return 0.0;
    }
    return body_.surface_density * dmath::exp(-std::max(altitude, 0.0) / body_.scale_height);
}

/// The systems' and the bands' winds at a point, and what the systems do to the air there.
struct WeatherModel::Pass {
    dvec3 up{0.0};
    Axes axes{};
    dvec3 v10{0.0};    ///< mean, 10 m
    dvec3 vfree{0.0};  ///< mean, the top of the boundary layer
    dvec3 vjet{0.0};   ///< mean, the tropopause
    double pressure = 0.0;
    double lift = 0.0;
    double band_humidity = 0.0;
    double tropical_core = 0.0;
    double cyclone = 0.0;  ///< a tropical cyclone's core at hurricane strength
};

WeatherModel::Pass WeatherModel::pass(const WeatherTick& w, const dvec3& position) const {
    Pass out;
    out.up = unit(position);
    const dvec3& up = out.up;
    out.axes = axes_at(up);
    const double latitude = dmath::asin(std::clamp(up.y, -1.0, 1.0));
    const Band band = band_at(body_, latitude - w.thermal_equator);
    out.v10 = out.axes.east * band.zonal_surface + out.axes.north * band.meridional_surface;
    out.vfree = out.axes.east * band.zonal_free;
    const dvec3 jet = out.axes.east * band.jet;
    out.band_humidity = band.humidity;
    out.pressure = band.pressure * body_.surface_pressure;
    const double hemisphere = up.y / std::sqrt(up.y * up.y + equator_soft * equator_soft);
    for (const PressureSystem& s : w.systems) {
        const dvec3 d = up - s.center;
        const double q = math::dot(d, d) / (s.radius * s.radius);
        if (q < 1.0) {
            const dvec3 e = d - up * math::dot(d, up);
            const double el = length(e);
            if (el > 1e-12) {
                const dvec3 out_dir = e / el;
                const dvec3 around = math::cross(up, out_dir);                  // counterclockwise seen from above
                const double g = 2.598076211353316 * std::sqrt(q) * (1.0 - q);  // 1 at the steepest gradient
                const double speed = s.wind * g;
                out.vfree += around * (speed * s.sense * hemisphere);
                out.v10 +=
                    (around * (cos_inflow * s.sense * hemisphere) + out_dir * (sin_inflow * -s.sense)) * (0.7 * speed);
            }
            const double shape = (1.0 - q) * (1.0 - q);
            out.pressure += s.pressure * shape;
            if (s.kind == PressureKind::high) {
                out.lift -= 0.3 * s.intensity * shape;
            }
            if (s.kind == PressureKind::tropical && q < 0.36) {
                const double core = s.intensity * (1.0 - q / 0.36) * (1.0 - q / 0.36);
                out.tropical_core = std::max(out.tropical_core, core);
                if (s.wind >= 33.0 * body_.surface_wind_factor) {
                    out.cyclone = std::max(out.cyclone, smoothstep(0.1, 0.4, core));
                }
            }
        }
        if (s.kind != PressureKind::high) {
            const dvec3 df = up - s.front;
            const double qf = math::dot(df, df) / (s.radius * s.radius);
            if (qf < 1.0) {
                out.lift += (s.kind == PressureKind::tropical ? 0.55 : 0.4) * s.intensity * (1.0 - qf) * (1.0 - qf);
            }
        }
    }
    out.vjet = out.vfree + jet;
    return out;
}

dvec3 WeatherModel::mean_wind(const Pass& p, double height) const {
    const WeatherBody& b = body_;
    if (height <= 10.0) {
        const double f = std::max(dmath::log(std::max(height, roughness) / roughness), 0.0) / log_surface_;
        return p.v10 * f;
    }
    if (height <= b.boundary_layer) {
        const double t = dmath::log(height / 10.0) / log_layer_;
        return p.v10 + (p.vfree - p.v10) * t;
    }
    if (height <= b.tropopause) {
        const double t = (height - b.boundary_layer) / (b.tropopause - b.boundary_layer);
        return p.vfree + (p.vjet - p.vfree) * t;
    }
    if (height <= b.top) {
        const double t = (height - b.tropopause) / (b.top - b.tropopause);
        return p.vjet * (1.0 - 0.8 * t);
    }
    return dvec3(0.0);
}

dvec3 WeatherModel::gusty(const Pass& p, const dvec3& position, const dvec3& mean, double height,
                          std::int64_t tick) const {
    const double fade = 1.0 - clamp01(height / body_.boundary_layer);
    if (fade <= 0.0) {
        return mean;
    }
    const dvec3 lattice = position / gust_spacing;
    const Noise2 n = value_noise2(gust_along_, gust_across_, lattice, tick, gust_period);
    const double along = n.a, across = n.b;
    return mean * (1.0 + 0.35 * along * fade) + math::cross(p.up, mean) * (0.2 * across * fade);
}

WeatherModel::Air WeatherModel::air(const WeatherTick& w, const dvec3& position, double height) const {
    Air out;
    if (!body_.atmosphere) {
        return out;
    }
    const double h = std::max(height, 0.0);
    out.density = air_density(length(position) - body_.radius);
    if (out.density <= 0.0) {
        return out;
    }
    const Pass p = pass(w, position);
    out.wind = gusty(p, position, mean_wind(p, h), h, w.tick);
    return out;
}

WeatherSample WeatherModel::sample(const WeatherTick& w, const dvec3& position, double height) const {
    WeatherSample s;
    const double h = std::max(height, 0.0);
    s.height = h;
    s.cell = sim_cell_of(position).index();
    const WeatherBody& b = body_;
    if (!b.atmosphere) {
        return s;
    }
    s.atmosphere = true;
    const Pass p = pass(w, position);
    const dvec3& up = p.up;
    s.wind_mean = mean_wind(p, h);
    s.wind = gusty(p, position, s.wind_mean, h, w.tick);
    s.wind_10m = p.v10;
    const double v10 = length(p.v10);
    s.gust = 1.45 * v10;
    s.pressure_anomaly = p.pressure;
    s.pressure = b.surface_pressure + p.pressure;
    s.air_density = air_density(length(position) - b.radius);

    // Temperature: the cell's mean, the season, the (lagged) day, the lapse rate in the air.
    const CellBlend blend = sim_cell_blend(up);
    const CellClimate climate = climate_at(blend);
    const double mu = std::max(math::dot(up, w.sun_lag), 0.0);
    s.surface_temperature_c = climate.temperature_c + b.seasonal_k * up.y * w.sun.y + b.diurnal_k * (mu - 0.3);
    s.temperature_c = s.surface_temperature_c - b.lapse_rate * std::min(h, b.tropopause) / b.s_a;
    const double t_k = s.surface_temperature_c + 273.15;

    // Humidity and clouds.
    const double freeze_c = b.condensable == Condensable::methane ? methane_melting_k - 273.15 : 0.0;
    const double warm = clamp01((s.surface_temperature_c - freeze_c) / 20.0);
    const double convective_potential = climate.moisture * mu * warm;
    const double large =
        value_noise(humidity_noise_, up * (b.physical_radius / 5.0e5), w.tick, 6 * 3600 * ticks_per_second);
    double rh = b.condensable == Condensable::none
                    ? 0.0
                    : clamp01(climate.moisture + p.lift + p.band_humidity + 0.2 * convective_potential + 0.12 * large);
    s.humidity = rh;
    const double cells =
        value_noise(convection_noise_, up * (b.physical_radius / 4.0e4), w.tick, 3600 * ticks_per_second);
    double convection = 0.0;
    double cover = 0.0;
    double precipitation = 0.0;
    if (b.condensable == Condensable::carbon_dioxide) {
        const double frost = co2_frost_k(b.surface_pressure);
        // CO2 frosts out where the ground is colder than its frost point, in patches.
        cover = smoothstep(frost + 6.0, frost - 1.0, t_k) * smoothstep(0.3, 0.8, 0.5 + 0.3 * large + p.lift);
        precipitation = 0.4 * cover * b.wetness;
    } else if (b.condensable != Condensable::none) {
        cover = smoothstep(0.35, 0.85, rh);
        // Convective cells: sparse (where the cell noise is high), on the warm wet afternoon side.
        convection = smoothstep(0.2, 0.6, convective_potential * smoothstep(0.2, 0.8, cells) + 0.3 * p.tropical_core);
        cover = std::max(cover, 0.8 * convection);
        const double wet = std::max(rh - 0.78, 0.0) / 0.22;  // stratiform rain from near-saturated air
        const double stratiform = 6.0 * wet * wet;
        precipitation = (stratiform + 20.0 * convection * convection + 35.0 * p.tropical_core) * b.wetness *
                        (0.4 + 0.6 * climate.moisture);
    }
    if (b.condensable == Condensable::methane && t_k > methane_boiling_k(b.surface_pressure)) {
        precipitation = 0.0;  // it boils before it lands
    }
    s.cloud_cover = cover;
    s.cloud_type = clamp01(std::max(convection, p.tropical_core));
    if (cover > 0.02) {
        s.cloud_base = (300.0 + 2500.0 * (1.0 - rh)) * b.s_a;
        s.cloud_top = std::min(s.cloud_base + (800.0 + 9000.0 * s.cloud_type) * b.s_a, b.tropopause);
    }
    const double convective_rate = 20.0 * convection * convection * b.wetness;
    if (precipitation >= 0.05) {
        s.precipitation = precipitation;
        switch (b.condensable) {
            case Condensable::water:
                s.precipitation_kind = s.surface_temperature_c > 2.0
                                           ? (b.acidic ? Precipitation::acid_rain : Precipitation::rain)
                                       : s.surface_temperature_c < -1.0 ? Precipitation::snow
                                                                        : Precipitation::sleet;
                break;
            case Condensable::methane:
                s.precipitation_kind =
                    t_k > methane_melting_k ? Precipitation::methane_rain : Precipitation::methane_snow;
                break;
            case Condensable::carbon_dioxide: s.precipitation_kind = Precipitation::carbon_dioxide_snow; break;
            case Condensable::none: break;
        }
    }

    // Dust the wind lifts, ash the eruptions throw.
    double dust = 0.0;
    if (b.dusty) {
        const double dryness =
            (1.0 - climate.moisture) * (1.0 - climate.moisture) * (s.precipitation > 0.0 ? 0.2 : 1.0);
        dust = smoothstep(b.dust_threshold, 1.7 * b.dust_threshold, s.gust) * dryness;
    }
    const double ash = std::min(ash_at(blend, w.tick), 1.0);
    if (ash > 0.02 && ash >= dust) {
        s.airborne = ash;
        s.airborne_kind = Airborne::ash;
    } else if (dust > 0.02) {
        s.airborne = dust;
        s.airborne_kind = Airborne::dust;
    }

    // Storms: thresholds on the channels above, the strongest wins (ties by this order).
    // Gales by the wind's push, not its speed: the speed that pushes as hard in Earth's sea-level air.
    const double v10_earth = v10 * std::sqrt(b.surface_density / earth_density);
    const bool snowing = s.precipitation_kind == Precipitation::snow ||
                         s.precipitation_kind == Precipitation::methane_snow ||
                         s.precipitation_kind == Precipitation::carbon_dioxide_snow;
    const double wet_storms = b.condensable == Condensable::water || b.condensable == Condensable::methane ? 1.0 : 0.0;
    const std::array<std::pair<Storm, double>, 6> storms{{
        {Storm::tropical_cyclone, p.cyclone},
        {Storm::thunderstorm, wet_storms * (snowing ? 0.0 : smoothstep(4.0, 12.0, convective_rate))},
        {Storm::blizzard, snowing ? smoothstep(10.0, 18.0, v10_earth) : 0.0},
        {Storm::dust_storm, s.airborne_kind == Airborne::dust ? smoothstep(0.4, 0.8, dust) : 0.0},
        {Storm::ash_storm, s.airborne_kind == Airborne::ash ? smoothstep(0.3, 0.7, ash) : 0.0},
        {Storm::gale, smoothstep(15.0, 24.0, v10_earth)},
    }};
    for (const auto& [kind, value] : storms) {
        if (value > s.storm + 1e-12) {
            s.storm = value;
            s.storm_kind = kind;
        }
    }
    if (s.storm < 0.05) {
        s.storm = 0.0;
        s.storm_kind = Storm::none;
    }

    // Visibility (Koschmieder: 3.912 / extinction).
    double extinction = 3.912 / b.base_visibility;
    if (s.precipitation > 0.0) {
        const bool frozen = snowing || s.precipitation_kind == Precipitation::sleet;
        extinction += frozen ? 1.2e-3 * dmath::pow(s.precipitation, 0.7) : 2.5e-4 * dmath::pow(s.precipitation, 0.63);
    }
    const double fog =
        smoothstep(0.92, 1.0, rh) * smoothstep(4.0, 1.0, v10) * smoothstep(0.25, -0.05, math::dot(up, w.sun_lag));
    extinction += 0.02 * fog + 0.01 * dust + 0.015 * ash;
    s.fog = fog;
    s.visibility = std::min(3.912 / extinction, 100'000.0);
    return s;
}

std::vector<WeatherSample> WeatherModel::forecast(const dvec3& position, double height, std::int64_t from,
                                                  std::int64_t step, std::uint32_t count) const {
    std::vector<WeatherSample> out;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        out.push_back(sample(at(from + step * static_cast<std::int64_t>(i)), position, height));
    }
    return out;
}

std::vector<WeatherSample> WeatherModel::cells(const WeatherTick& w) const {
    std::vector<WeatherSample> out(sim_cell_count);
    for (std::uint32_t c = 0; c < sim_cell_count; ++c) {
        out[c] = sample(w, sim_cell_center(SimCell::of_index(c)) * body_.radius, 10.0);
    }
    return out;
}

std::uint64_t weather_hash(std::span<const WeatherSample> samples) {
    std::uint64_t h = hash_id("weather:samples");
    fold(h, std::uint64_t{dmath::version});
    for (const WeatherSample& s : samples) {
        fold(h, std::uint64_t{s.atmosphere ? 1u : 0u});
        fold(h, std::uint64_t{s.cell});
        fold(h, s.height);
        fold(h, s.wind);
        fold(h, s.wind_mean);
        fold(h, s.wind_10m);
        fold(h, s.gust);
        fold(h, s.pressure);
        fold(h, s.pressure_anomaly);
        fold(h, s.temperature_c);
        fold(h, s.surface_temperature_c);
        fold(h, s.humidity);
        fold(h, s.cloud_cover);
        fold(h, s.cloud_type);
        fold(h, s.cloud_base);
        fold(h, s.cloud_top);
        fold(h, s.precipitation);
        fold(h, std::uint64_t{static_cast<std::uint8_t>(s.precipitation_kind)});
        fold(h, s.airborne);
        fold(h, std::uint64_t{static_cast<std::uint8_t>(s.airborne_kind)});
        fold(h, s.storm);
        fold(h, std::uint64_t{static_cast<std::uint8_t>(s.storm_kind)});
        fold(h, s.visibility);
        fold(h, s.air_density);
    }
    return h;
}

std::uint64_t weather_hash(const WeatherTick& w) {
    std::uint64_t h = hash_id("weather:tick");
    fold(h, static_cast<std::uint64_t>(w.tick));
    fold(h, w.sun);
    fold(h, w.sun_lag);
    fold(h, w.subsolar_latitude);
    for (const PressureSystem& s : w.systems) {
        fold(h, std::uint64_t{s.slot});
        fold(h, static_cast<std::uint64_t>(s.generation));
        fold(h, std::uint64_t{static_cast<std::uint8_t>(s.kind)});
        fold(h, s.center);
        fold(h, s.front);
        fold(h, s.radius);
        fold(h, s.wind);
        fold(h, s.pressure);
        fold(h, s.life);
        fold(h, static_cast<std::uint64_t>(s.born));
        fold(h, static_cast<std::uint64_t>(s.dies));
    }
    return h;
}

}  // namespace veach::space
