// veach: canonical
// The canonical sea of a round body (veach/water/ocean.hpp): + - * /, sqrt, floor and veach::dmath only.

#include <veach/water/ocean.hpp>

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <deque>

namespace veach::water {

namespace {

constexpr double quarter_pi = 0.78539816339744830961566084581988;
constexpr double half_pi = 1.5707963267948966192313216916398;

const std::array<ChartFace, chart_faces> faces{{
    {{1.0, 0.0, 0.0}, {0.0, 0.0, -1.0}, {0.0, 1.0, 0.0}},
    {{-1.0, 0.0, 0.0}, {0.0, 0.0, 1.0}, {0.0, 1.0, 0.0}},
    {{0.0, 1.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 0.0, -1.0}},
    {{0.0, -1.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 0.0, 1.0}},
    {{0.0, 0.0, 1.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}},
    {{0.0, 0.0, -1.0}, {-1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}},
}};

math::dvec3 unit(const math::dvec3& v) {
    return v / std::sqrt(math::dot(v, v));
}

double smoothstep01(double x) {
    x = std::clamp(x, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}

/// Cell coordinate of a face angle on a grid of `cells` uniform in angle: [0, cells).
double cell_coordinate(double angle, std::uint32_t cells) {
    return (angle + quarter_pi) / half_pi * static_cast<double>(cells);
}

double cell_center_angle(std::uint32_t i, std::uint32_t cells) {
    return -quarter_pi + (static_cast<double>(i) + 0.5) * half_pi / static_cast<double>(cells);
}

/// Bilinear corners over cell centers, clamped to the grid: lower index and fraction per axis.
void bilinear(double angle, std::uint32_t cells, std::uint32_t& i0, double& f) {
    const double u = std::clamp(cell_coordinate(angle, cells) - 0.5, 0.0, static_cast<double>(cells - 1));
    const double fl = std::floor(u);
    i0 = static_cast<std::uint32_t>(fl);
    f = u - fl;
    if (i0 + 1 >= cells) {
        i0 = cells > 1 ? cells - 2 : 0;
        f = cells > 1 ? 1.0 : 0.0;
    }
}

}  // namespace

// ---- chart ---------------------------------------------------------------------------------------------------------

const ChartFace& chart_face(std::uint32_t face) {
    return faces.at(face);
}

std::uint32_t face_of(const math::dvec3& d) {
    const double ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
    if (ax >= ay && ax >= az) {
        return d.x >= 0.0 ? 0u : 1u;
    }
    if (ay >= az) {
        return d.y >= 0.0 ? 2u : 3u;
    }
    return d.z >= 0.0 ? 4u : 5u;
}

math::dvec2 face_angles(std::uint32_t face, const math::dvec3& d) {
    const ChartFace& f = faces.at(face);
    const double m = math::dot(d, f.normal);
    return {dmath::atan2(math::dot(d, f.s), m), dmath::atan2(math::dot(d, f.t), m)};
}

math::dvec3 face_direction(std::uint32_t face, math::dvec2 angles) {
    const ChartFace& f = faces.at(face);
    return unit(f.normal + f.s * dmath::tan(angles.x) + f.t * dmath::tan(angles.y));
}

void chart_axes(std::uint32_t face, const math::dvec3& d, math::dvec3& ex, math::dvec3& ey) {
    const ChartFace& f = faces.at(face);
    ex = unit(f.s - d * math::dot(f.s, d));
    ey = unit(f.t - d * math::dot(f.t, d));
}

ChartBlend chart_blend(const math::dvec3& d, double band_angle) {
    ChartBlend out;
    std::array<ChartWeight, chart_faces> all{};
    std::uint32_t n = 0;
    for (std::uint32_t f = 0; f < chart_faces; ++f) {
        if (math::dot(d, faces.at(f).normal) <= 0.05) {
            continue;
        }
        const math::dvec2 a = face_angles(f, d);
        const double inside = quarter_pi - std::max(std::fabs(a.x), std::fabs(a.y));
        const double w = band_angle > 0.0 ? smoothstep01(0.5 + inside / band_angle) : (inside >= 0.0 ? 1.0 : 0.0);
        if (w > 0.0) {
            all.at(n++) = {f, w, a};
        }
    }
    // At most three faces meet; keep the heaviest (ties by face) if a huge band reaches more.
    std::stable_sort(all.begin(), all.begin() + n,
                     [](const ChartWeight& a, const ChartWeight& b) { return a.weight > b.weight; });
    n = std::min<std::uint32_t>(n, 3);
    std::sort(all.begin(), all.begin() + n, [](const ChartWeight& a, const ChartWeight& b) { return a.face < b.face; });
    double sum2 = 0.0;
    for (std::uint32_t i = 0; i < n; ++i) {
        sum2 += all.at(i).weight * all.at(i).weight;
    }
    const double norm = sum2 > 0.0 ? 1.0 / std::sqrt(sum2) : 0.0;
    for (std::uint32_t i = 0; i < n; ++i) {
        out.faces.at(i) = all.at(i);
        out.faces.at(i).weight *= norm;
    }
    out.count = n;
    return out;
}

// ---- inputs --------------------------------------------------------------------------------------------------------

SteadyWind::SteadyWind(double speed, double heading, math::dvec3 pole)
    : speed_(speed), sin_heading_(dmath::sin(heading)), cos_heading_(dmath::cos(heading)), pole_(unit(pole)) {}

math::dvec3 SteadyWind::wind_at(const math::dvec3& body_fixed, std::int64_t) const {
    const math::dvec3 d = unit(body_fixed);
    const math::dvec3 e = math::cross(pole_, d);
    const double len = std::sqrt(math::dot(e, e));
    if (len < 1e-9) {
        return math::dvec3(0.0);
    }
    const math::dvec3 east = e / len;
    const math::dvec3 north = math::cross(d, east);
    return (north * cos_heading_ + east * sin_heading_) * speed_;
}

double tide_amplitude(double gm_ratio, double radius_m, double distance_m) {
    const double r2 = radius_m * radius_m;
    return 1.5 * gm_ratio * (r2 * r2) / (distance_m * distance_m * distance_m);
}

double equilibrium_tide(std::span<const TideRaiser> raisers, const math::dvec3& direction) {
    double h = 0.0;
    for (const TideRaiser& r : raisers) {
        const double c = math::dot(direction, r.direction);
        h += r.amplitude_m * (1.5 * c * c - 0.5);
    }
    return h;
}

// ---- the mask -------------------------------------------------------------------------------------------------------

math::dvec3 OceanMask::cell_direction(std::uint32_t face, std::uint32_t i, std::uint32_t j) const {
    return face_direction(face, {cell_center_angle(i, cells), cell_center_angle(j, cells)});
}

std::size_t OceanMask::cell_of(const math::dvec3& direction) const {
    const std::uint32_t f = face_of(direction);
    const math::dvec2 a = face_angles(f, direction);
    const auto clamp_cell = [&](double angle) {
        const double c = std::floor(cell_coordinate(angle, cells));
        return static_cast<std::uint32_t>(std::clamp(c, 0.0, static_cast<double>(cells - 1)));
    };
    return index(f, clamp_cell(a.x), clamp_cell(a.y));
}

double OceanMask::ground_at(const math::dvec3& direction) const {
    if (cells == 0 || ground_m.empty()) {
        return 0.0;
    }
    const std::uint32_t f = face_of(direction);
    const math::dvec2 a = face_angles(f, direction);
    std::uint32_t i0 = 0, j0 = 0;
    double fi = 0.0, fj = 0.0;
    bilinear(a.x, cells, i0, fi);
    bilinear(a.y, cells, j0, fj);
    const std::uint32_t i1 = std::min(i0 + 1, cells - 1);
    const std::uint32_t j1 = std::min(j0 + 1, cells - 1);
    const auto g = [&](std::uint32_t i, std::uint32_t j) {
        return static_cast<double>(ground_m[index(f, i, j)]);
    };
    return (g(i0, j0) * (1.0 - fi) + g(i1, j0) * fi) * (1.0 - fj) + (g(i0, j1) * (1.0 - fi) + g(i1, j1) * fi) * fj;
}

std::uint64_t OceanMask::hash() const {
    std::uint64_t h = veach::hash(hash_id("veach:water.mask"), cells, ground_m.size());
    for (std::size_t i = 0; i < ground_m.size(); ++i) {
        h = veach::hash(h, std::bit_cast<std::uint32_t>(ground_m[i]), kind[i], reach[i]);
    }
    return h;
}

std::vector<math::dvec3> ocean_mask_directions(std::uint32_t cells) {
    OceanMask m;
    m.cells = cells;
    std::vector<math::dvec3> out;
    out.reserve(static_cast<std::size_t>(chart_faces) * cells * cells);
    for (std::uint32_t f = 0; f < chart_faces; ++f) {
        for (std::uint32_t j = 0; j < cells; ++j) {
            for (std::uint32_t i = 0; i < cells; ++i) {
                out.push_back(m.cell_direction(f, i, j));
            }
        }
    }
    return out;
}

OceanMask build_ocean_mask(std::uint32_t cells, std::vector<float> ground_m, std::uint32_t min_ocean_cells) {
    OceanMask m;
    m.cells = cells;
    m.ground_m = std::move(ground_m);
    const std::size_t total = static_cast<std::size_t>(chart_faces) * cells * cells;
    m.ground_m.resize(total, 0.0f);
    m.kind.assign(total, OceanMask::land);
    m.reach.assign(total, 0);
    // The four neighbors of each cell, across face edges by stepping the center's angles one cell over.
    const double step = half_pi / static_cast<double>(cells);
    const auto neighbors = [&](std::size_t index, std::array<std::size_t, 4>& out) {
        const auto f = static_cast<std::uint32_t>(index / (static_cast<std::size_t>(cells) * cells));
        const std::size_t rest = index % (static_cast<std::size_t>(cells) * cells);
        const auto j = static_cast<std::uint32_t>(rest / cells);
        const auto i = static_cast<std::uint32_t>(rest % cells);
        const double a = cell_center_angle(i, cells);
        const double b = cell_center_angle(j, cells);
        const std::array<math::dvec2, 4> around{{{a - step, b}, {a + step, b}, {a, b - step}, {a, b + step}}};
        for (std::size_t k = 0; k < 4; ++k) {
            out.at(k) = m.cell_of(face_direction(f, around.at(k)));
        }
    };
    std::vector<std::int32_t> region(total, -1);
    std::vector<std::uint32_t> sizes;
    std::deque<std::size_t> queue;
    std::array<std::size_t, 4> around{};
    for (std::size_t start = 0; start < total; ++start) {
        if (region[start] >= 0 || !(m.ground_m[start] < 0.0f)) {
            continue;
        }
        const auto id = static_cast<std::int32_t>(sizes.size());
        sizes.push_back(0);
        region[start] = id;
        queue.push_back(start);
        while (!queue.empty()) {
            const std::size_t c = queue.front();
            queue.pop_front();
            ++sizes.back();
            neighbors(c, around);
            for (const std::size_t n : around) {
                if (region[n] < 0 && m.ground_m[n] < 0.0f) {
                    region[n] = id;
                    queue.push_back(n);
                }
            }
        }
    }
    for (std::size_t c = 0; c < total; ++c) {
        if (region[c] >= 0) {
            const bool ocean = sizes[static_cast<std::size_t>(region[c])] >= min_ocean_cells;
            m.kind[c] = ocean ? OceanMask::ocean : OceanMask::basin;
            ocean ? ++m.ocean_cells : ++m.basin_cells;
        }
    }
    for (std::size_t c = 0; c < total; ++c) {
        if (m.kind[c] != OceanMask::ocean) {
            continue;
        }
        m.reach[c] = 1;
        neighbors(c, around);
        for (const std::size_t n : around) {
            m.reach[n] = 1;
        }
    }
    return m;
}

// ---- the ocean
// -------------------------------------------------------------------------------------------------------

Ocean::Ocean(OceanDesc desc) : desc_(std::move(desc)) {
    desc_.sea_state.cells = std::max(desc_.sea_state.cells, 1u);
    desc_.sea_state.directions = std::max(desc_.sea_state.directions, 1u);
    desc_.sea_state.speed_step = std::max(desc_.sea_state.speed_step, 0.01);
}

double Ocean::key_speed(const SeaKey& key) const {
    return static_cast<double>(key.speed) * desc_.sea_state.speed_step;
}

double Ocean::key_angle(const SeaKey& key) const {
    return static_cast<double>(key.direction) * two_pi / static_cast<double>(desc_.sea_state.directions);
}

std::shared_ptr<const std::vector<std::array<KeyWeight, 4>>> Ocean::face_sea_state(std::uint32_t face,
                                                                                   std::int64_t tick) const {
    const std::lock_guard lock(mutex_);
    const auto key = std::pair{face, tick};
    if (const auto it = states_.find(key); it != states_.end()) {
        return it->second;
    }
    const SeaStateSettings& s = desc_.sea_state;
    const std::uint32_t c = s.cells;
    auto cells = std::make_shared<std::vector<std::array<KeyWeight, 4>>>(static_cast<std::size_t>(c) * c);
    const double max_bucket = std::floor(s.max_speed / s.speed_step);
    for (std::uint32_t j = 0; j < c; ++j) {
        for (std::uint32_t i = 0; i < c; ++i) {
            const math::dvec3 d = face_direction(face, {cell_center_angle(i, c), cell_center_angle(j, c)});
            const math::dvec3 w = desc_.wind ? desc_.wind->wind_at(d * desc_.radius_m, tick) : math::dvec3(0.0);
            math::dvec3 ex, ey;
            chart_axes(face, d, ex, ey);
            const double wx = math::dot(w, ex);
            const double wy = math::dot(w, ey);
            const double speed = std::sqrt(wx * wx + wy * wy);
            double sb = std::min(speed / s.speed_step, max_bucket);
            double s0 = std::floor(sb);
            if (s0 >= max_bucket) {
                s0 = std::max(max_bucket - 1.0, 0.0);
            }
            const double fs = std::clamp(sb - s0, 0.0, 1.0);
            double angle = speed > 0.0 ? dmath::atan2(wy, wx) : 0.0;
            angle = angle < 0.0 ? angle + two_pi : angle;
            const double db = angle / (two_pi / static_cast<double>(s.directions));
            const double d0 = std::floor(db);
            const double fd = db - d0;
            const auto dir0 = static_cast<std::uint32_t>(d0) % s.directions;
            const std::uint32_t dir1 = (dir0 + 1) % s.directions;
            const auto sp0 = static_cast<std::uint32_t>(s0);
            std::array<KeyWeight, 4>& out = (*cells)[static_cast<std::size_t>(j) * c + i];
            out[0] = {{face, sp0, dir0}, (1.0 - fs) * (1.0 - fd)};
            out[1] = {{face, sp0, dir1}, (1.0 - fs) * fd};
            out[2] = {{face, sp0 + 1, dir0}, fs * (1.0 - fd)};
            out[3] = {{face, sp0 + 1, dir1}, fs * fd};
        }
    }
    // Keep the two latest ticks of each face.
    std::erase_if(states_, [&](const auto& e) { return e.first.first == face && e.first.second + 1 < tick; });
    states_[key] = cells;
    return cells;
}

std::vector<KeyWeight> Ocean::sea_state(std::uint32_t face, math::dvec2 angles, std::int64_t tick) const {
    const auto cells = face_sea_state(face, tick);
    const std::uint32_t c = desc_.sea_state.cells;
    std::uint32_t i0 = 0, j0 = 0;
    double fi = 0.0, fj = 0.0;
    bilinear(angles.x, c, i0, fi);
    bilinear(angles.y, c, j0, fj);
    const std::uint32_t i1 = std::min(i0 + 1, c - 1);
    const std::uint32_t j1 = std::min(j0 + 1, c - 1);
    std::map<SeaKey, double> merged;
    const auto add = [&](std::uint32_t i, std::uint32_t j, double w) {
        if (w <= 0.0) {
            return;
        }
        for (const KeyWeight& k : (*cells)[static_cast<std::size_t>(j) * c + i]) {
            if (k.weight > 0.0) {
                merged[k.key] += k.weight * w;
            }
        }
    };
    add(i0, j0, (1.0 - fi) * (1.0 - fj));
    add(i1, j0, fi * (1.0 - fj));
    add(i0, j1, (1.0 - fi) * fj);
    add(i1, j1, fi * fj);
    std::vector<KeyWeight> out;
    out.reserve(merged.size());
    for (const auto& [key, w] : merged) {
        out.push_back({key, w});
    }
    return out;
}

std::shared_ptr<const Spectrum> Ocean::spectrum(const SeaKey& key) const {
    const std::lock_guard lock(mutex_);
    if (const auto it = spectra_.find(key); it != spectra_.end()) {
        return it->second;
    }
    auto s = std::make_shared<const Spectrum>(draw_spectrum(desc_.waves, key.face, key_speed(key), key_angle(key)));
    constexpr std::size_t max_spectra = 96;
    if (spectrum_order_.size() >= max_spectra) {
        spectra_.erase(spectrum_order_.front());
        spectrum_order_.erase(spectrum_order_.begin());
    }
    spectra_[key] = s;
    spectrum_order_.push_back(key);
    return s;
}

std::shared_ptr<const WaveGrids> Ocean::grids(const SeaKey& key, std::int64_t tick) const {
    const std::lock_guard lock(mutex_);
    const auto at = std::pair{key, tick};
    if (const auto it = grids_.find(at); it != grids_.end()) {
        return it->second;
    }
    auto g = std::make_shared<const WaveGrids>(evolve(*spectrum(key), desc_.waves.choppiness, tick));
    std::erase_if(grids_, [&](const auto& e) { return e.first.second + 1 < tick || e.first.second > tick + 1; });
    grids_[at] = g;
    return g;
}

WaveSample Ocean::face_waves(std::uint32_t face, math::dvec2 angles, std::int64_t tick) const {
    WaveSample out;
    const double x = angles.x * desc_.radius_m;
    const double y = angles.y * desc_.radius_m;
    for (const KeyWeight& k : sea_state(face, angles, tick)) {
        if (k.key.speed == 0) {
            continue;  // calm
        }
        out += grids(k.key, tick)->sample(x, y) * k.weight;
    }
    return out;
}

Displacement Ocean::displacement(const math::dvec3& direction, std::int64_t tick) const {
    Displacement out;
    const ChartBlend blend = chart_blend(direction, desc_.blend_band_m / desc_.radius_m);
    for (std::uint32_t i = 0; i < blend.count; ++i) {
        const ChartWeight& f = blend.faces.at(i);
        const WaveSample s = face_waves(f.face, f.angles, tick) * f.weight;
        math::dvec3 ex, ey;
        chart_axes(f.face, direction, ex, ey);
        out.horizontal += ex * s.dx + ey * s.dy;
        out.height_m += s.h;
        out.velocity += ex * s.vx + ey * s.vy + direction * s.vh;
    }
    return out;
}

std::vector<TideRaiser> Ocean::tide_raisers(std::int64_t tick) const {
    if (!desc_.tide) {
        return {};
    }
    const std::lock_guard lock(mutex_);
    if (const auto it = raisers_.find(tick); it != raisers_.end()) {
        return it->second;
    }
    std::vector<TideRaiser> r = desc_.tide->raisers(tick);
    std::erase_if(raisers_, [&](const auto& e) { return e.first + 1 < tick || e.first > tick + 1; });
    raisers_[tick] = r;
    return r;
}

double Ocean::tide_at(const math::dvec3& direction, std::int64_t tick) const {
    if (!desc_.tide) {
        return 0.0;
    }
    const std::vector<TideRaiser> r = tide_raisers(tick);
    return equilibrium_tide(r, direction);
}

bool Ocean::has_water(const math::dvec3& direction) const {
    return !desc_.mask || desc_.mask->cells == 0 || desc_.mask->reach[desc_.mask->cell_of(direction)] != 0;
}

std::optional<double> Ocean::height_at(const math::dvec3& body_fixed, std::int64_t tick) const {
    const math::dvec3 p = unit(body_fixed);
    if (!has_water(p)) {
        return std::nullopt;
    }
    // The chart point whose displaced position lands over p: g + D(g) = p, by fixed-point steps.
    math::dvec3 g = p;
    Displacement d;
    for (int i = 0; i < 4; ++i) {
        d = displacement(g, tick);
        g = unit(p * desc_.radius_m - d.horizontal);
    }
    d = displacement(g, tick);
    return tide_at(p, tick) + d.height_m;
}

std::optional<WaterSample> Ocean::sample(const math::dvec3& body_fixed, std::int64_t tick) const {
    const math::dvec3 p = unit(body_fixed);
    if (!has_water(p)) {
        return std::nullopt;
    }
    math::dvec3 g = p;
    Displacement d;
    for (int i = 0; i < 4; ++i) {
        d = displacement(g, tick);
        g = unit(p * desc_.radius_m - d.horizontal);
    }
    d = displacement(g, tick);
    WaterSample out;
    out.level_m = tide_at(p, tick);
    out.height_m = out.level_m + d.height_m;
    out.velocity = d.velocity;
    // The normal from the heights half a meter along the face's axes (the canonical waves are >= 5 m long).
    constexpr double e = 0.5;
    math::dvec3 ex, ey;
    chart_axes(face_of(p), p, ex, ey);
    const double hx = height_at(p * desc_.radius_m + ex * e, tick).value_or(out.height_m);
    const double hy = height_at(p * desc_.radius_m + ey * e, tick).value_or(out.height_m);
    out.normal = unit(p * e - ex * (hx - out.height_m) - ey * (hy - out.height_m));
    if (desc_.mask && !desc_.mask->ground_m.empty()) {
        out.depth_m = out.level_m - desc_.mask->ground_at(p);
    }
    return out;
}

}  // namespace veach::water
