// The planet lab's weather overlay (weather_overlay.hpp): one runtime mesh in the home planet's body-fixed frame.

#include "weather_overlay.hpp"

#include <veach/render/mesh_store.hpp>
#include <veach/space/sim_cells.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace planet_lab {

namespace {

namespace vs = veach::space;
namespace math = veach::math;
using math::dvec3;

constexpr double pi = 3.141592653589793238462643383279502884;

dvec3 unit(const dvec3& v) {
    return v / std::sqrt(math::dot(v, v));
}

// Material slots.
enum Slot : std::uint32_t {
    wind0 = 0,  // six speed bins
    rain = 6,
    sleet,
    snow,
    acid_rain,
    methane_rain,
    methane_snow,
    co2_snow,
    dust,
    ash,
    storm,
    deep_low,
    low,
    high,
    deep_high,
    low_center,
    high_center,
    tropical_center,
    slot_count,
};

constexpr std::array<std::array<float, 3>, slot_count> colors{{
    {0.15f, 0.35f, 1.0f}, {0.1f, 0.8f, 1.0f},    {0.25f, 1.0f, 0.35f}, {1.0f, 0.95f, 0.15f}, {1.0f, 0.55f, 0.1f},
    {1.0f, 0.12f, 0.08f}, {0.15f, 0.4f, 1.0f},   {0.55f, 0.85f, 1.0f}, {1.0f, 1.0f, 1.0f},   {0.7f, 1.0f, 0.1f},
    {1.0f, 0.5f, 0.12f},  {1.0f, 0.82f, 0.6f},   {0.8f, 0.88f, 1.0f},  {0.85f, 0.62f, 0.3f}, {0.35f, 0.35f, 0.35f},
    {1.0f, 0.1f, 0.9f},   {0.85f, 0.05f, 0.05f}, {1.0f, 0.5f, 0.4f},   {0.45f, 0.6f, 1.0f},  {0.1f, 0.25f, 0.95f},
    {1.0f, 0.05f, 0.05f}, {0.05f, 0.25f, 1.0f},  {1.0f, 0.0f, 1.0f},
}};

std::uint32_t wind_slot(double speed) {
    constexpr std::array<double, 5> edges{3.0, 6.0, 10.0, 15.0, 22.0};
    std::uint32_t k = 0;
    while (k < edges.size() && speed >= edges.at(k)) {
        ++k;
    }
    return wind0 + k;
}

std::uint32_t precipitation_slot(const vs::WeatherSample& s) {
    switch (s.precipitation_kind) {
        case vs::Precipitation::rain: return rain;
        case vs::Precipitation::sleet: return sleet;
        case vs::Precipitation::snow: return snow;
        case vs::Precipitation::acid_rain: return acid_rain;
        case vs::Precipitation::methane_rain: return methane_rain;
        case vs::Precipitation::methane_snow: return methane_snow;
        case vs::Precipitation::carbon_dioxide_snow: return co2_snow;
        case vs::Precipitation::none: break;
    }
    return s.airborne_kind == vs::Airborne::ash ? ash : dust;
}

struct Builder {
    veach::render::MeshData data;

    void vertex(const dvec3& p, const dvec3& n) {
        veach::MeshVertex v;
        v.position = {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
        v.normal = {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
        data.vertices.push_back(v);
    }
    void triangle(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& n, std::uint32_t slot) {
        const auto base = static_cast<std::uint32_t>(data.vertices.size());
        vertex(a, n);
        vertex(b, n);
        vertex(c, n);
        data.indices.insert(data.indices.end(), {base, base + 1, base + 2});
        data.triangle_slots.push_back(slot);
    }
    void quad(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& d, const dvec3& n, std::uint32_t slot) {
        triangle(a, b, c, n, slot);
        triangle(a, c, d, n, slot);
    }
};

/// A cell's patch on the shell, shrunk about its center by `scale`.
void cell_patch(Builder& b, vs::SimCell cell, double radius, double scale, std::uint32_t slot) {
    const double n = static_cast<double>(vs::sim_cells_per_edge);
    const double cu = (static_cast<double>(cell.i) + 0.5) / n * 2.0 - 1.0;
    const double cv = (static_cast<double>(cell.j) + 0.5) / n * 2.0 - 1.0;
    const double h = scale / n;
    const auto corner = [&](double su, double sv) {
        return vs::face_direction(cell.face, cu + su * h, cv + sv * h) * radius;
    };
    b.quad(corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1), vs::sim_cell_center(cell), slot);
}

/// A flat disc on the shell around unit `center`, `angle` radians across.
void disc(Builder& b, const dvec3& center, double angle, double radius, std::uint32_t slot) {
    const dvec3 e = unit(std::abs(center.y) < 0.9 ? math::cross(dvec3(0.0, 1.0, 0.0), center)
                                                  : math::cross(dvec3(1.0, 0.0, 0.0), center));
    const dvec3 f = math::cross(center, e);
    constexpr int segments = 20;
    for (int i = 0; i < segments; ++i) {
        const double a0 = 2.0 * pi * i / segments, a1 = 2.0 * pi * (i + 1) / segments;
        const dvec3 p0 = unit(center + (e * std::cos(a0) + f * std::sin(a0)) * angle) * radius;
        const dvec3 p1 = unit(center + (e * std::cos(a1) + f * std::sin(a1)) * angle) * radius;
        b.triangle(center * radius, p0, p1, center, slot);
    }
}

/// An arrow along tangent `dir` (unit) from unit `at`, `length` and `width` in radians, on the shell.
void arrow(Builder& b, const dvec3& at, const dvec3& dir, double length, double width, double radius,
           std::uint32_t slot) {
    const dvec3 side = math::cross(at, dir);
    const auto p = [&](double along, double across) {
        return unit(at + dir * (along * length) + side * (across * width)) * radius;
    };
    const double back = -0.5, neck = 0.15;
    b.quad(p(back, -0.5), p(neck, -0.5), p(neck, 0.5), p(back, 0.5), at, slot);
    b.triangle(p(neck, -1.4), p(0.5, 0.0), p(neck, 1.4), at, slot);
}

}  // namespace

std::string next_weather_mode(const std::string& mode) {
    constexpr std::array<const char*, 5> order{"", "all", "wind", "precipitation", "pressure"};
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (mode == order.at(i)) {
            return order.at((i + 1) % order.size());
        }
    }
    return "";
}

void WeatherOverlay::update(veach::World& world, const std::string& mode, std::int64_t tick, const vs::UniverseWorld& u,
                            vs::Weather& weather) {
    auto* store = veach::services(world).find<veach::render::MeshStore>();
    if (store == nullptr) {
        return;
    }
    const vs::RealizedBody& home = u.home();
    const auto model = weather.model(home.index);
    const std::int64_t half_hour = 30 * 60 * 60;
    const std::string key = std::format("{}|{}|{}", mode, tick / half_hour, static_cast<const void*>(model.get()));
    if (key == key_) {
        return;
    }
    key_ = key;
    if (mode.empty() || model == nullptr || !model->atmosphere()) {
        if (entity_.is_valid()) {
            entity_.remove<veach::RuntimeMeshInstance>();
        }
        return;
    }
    if (materials_.empty()) {
        for (std::uint32_t s = 0; s < slot_count; ++s) {
            const auto c = colors.at(s);
            materials_.push_back(store->add_material({.name = std::format("weather overlay {}", s),
                                                      .base_color = {c[0], c[1], c[2], 1.0f},
                                                      .metallic = 0.0f,
                                                      .roughness = 1.0f,
                                                      .emissive = {c[0], c[1], c[2]},
                                                      .emissive_strength = 8000.0f,
                                                      .double_sided = true}));
        }
    }

    const vs::WeatherTick& w = weather.at(home.index, tick);
    const std::vector<vs::WeatherSample> cells = model->cells(w);
    const double shell = home.radius + 1.2 * home.relief + 0.004 * home.radius;
    const double cell_angle = 0.5 * pi / static_cast<double>(vs::sim_cells_per_edge);  // at a face's center
    const bool all = mode == "all";
    Builder b;
    if (all || mode == "precipitation") {
        for (std::uint32_t c = 0; c < vs::sim_cell_count; ++c) {
            const vs::WeatherSample& s = cells[c];
            const vs::SimCell cell = vs::SimCell::of_index(c);
            const bool falls = s.precipitation >= 0.2;
            const bool blows = s.airborne >= 0.15;
            if (s.storm_kind != vs::Storm::none) {
                cell_patch(b, cell, shell * 1.0004, 0.45, storm);
            }
            if (falls || blows) {
                const double amount = falls ? std::clamp(s.precipitation / 8.0, 0.0, 1.0) : s.airborne;
                cell_patch(b, cell, shell, 0.55 + 0.4 * amount, precipitation_slot(s));
            }
        }
    }
    if (mode == "pressure") {
        // Bins of the anomaly against the mean surface pressure (on Earth: 3.5 and 8 hPa; the belts alone stay under 3
        // hPa).
        const double mean = model->body().surface_pressure;
        for (std::uint32_t c = 0; c < vs::sim_cell_count; ++c) {
            const double f = cells[c].pressure_anomaly / mean;
            if (std::abs(f) < 0.0035) {
                continue;
            }
            const std::uint32_t slot = f < -0.008 ? deep_low : f < 0.0 ? low : f < 0.008 ? high : deep_high;
            cell_patch(b, vs::SimCell::of_index(c), shell, 0.95, slot);
        }
    }
    if (all || mode == "wind") {
        for (std::uint32_t c = 0; c < vs::sim_cell_count; ++c) {
            const vs::SimCell cell = vs::SimCell::of_index(c);
            if (cell.i % 2 != 0 || cell.j % 2 != 0) {
                continue;  // every other cell each way: 1,536 arrows
            }
            const vs::WeatherSample& s = cells[c];
            const double speed = std::sqrt(math::dot(s.wind_10m, s.wind_10m));
            if (speed < 0.05) {
                continue;
            }
            const dvec3 at = vs::sim_cell_center(cell);
            const double length = cell_angle * 2.0 * std::clamp(0.35 + speed / 15.0, 0.35, 1.0);
            arrow(b, at, s.wind_10m / speed, length, cell_angle * 0.28, shell * 1.0008, wind_slot(speed));
        }
    }
    if (all || mode == "pressure") {
        for (const vs::PressureSystem& s : w.systems) {
            const std::uint32_t slot = s.kind == vs::PressureKind::low    ? low_center
                                       : s.kind == vs::PressureKind::high ? high_center
                                                                          : tropical_center;
            disc(b, s.center, std::max(0.12 * s.radius, 0.6 * cell_angle) * (0.5 + 0.5 * s.intensity), shell * 1.0012,
                 slot);
        }
    }
    b.data.materials = materials_;
    if (b.data.indices.empty()) {
        if (entity_.is_valid()) {
            entity_.remove<veach::RuntimeMeshInstance>();
        }
        return;
    }
    if (mesh_.lo == 0) {
        auto added = store->add(std::move(b.data));
        if (!added) {
            veach::log::error("planet-lab", added.error());
            return;
        }
        mesh_ = *added;
    } else if (auto ok = store->update(mesh_, std::move(b.data)); !ok) {
        veach::log::error("planet-lab", ok.error());
        return;
    }
    if (!entity_.is_valid()) {
        entity_ = world.entity("weather_overlay").child_of(u.fixed_frame(home.index)).set(veach::Transform{});
    }
    entity_.set(veach::RuntimeMeshInstance{mesh_});
}

}  // namespace planet_lab
