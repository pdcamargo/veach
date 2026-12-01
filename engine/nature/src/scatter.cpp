#include <veach/nature/scatter.hpp>

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <set>

// Canonical (ADR 0043): only + - * /, sqrt, floor, veach::dmath and veach::hash below; no std::sin, no fused
// multiply-add (the build turns contraction off), no unordered iteration feeding the output.

namespace veach::nature {

namespace {

constexpr double pi = 3.14159265358979323846;

struct Face {
    math::dvec3 n;
    math::dvec3 s;
    math::dvec3 t;
};

constexpr std::array<Face, 6> faces{{
    {{1.0, 0.0, 0.0}, {0.0, 0.0, -1.0}, {0.0, 1.0, 0.0}},
    {{-1.0, 0.0, 0.0}, {0.0, 0.0, 1.0}, {0.0, 1.0, 0.0}},
    {{0.0, 1.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 0.0, -1.0}},
    {{0.0, -1.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 0.0, 1.0}},
    {{0.0, 0.0, 1.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}},
    {{0.0, 0.0, -1.0}, {-1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}},
}};

double dot(const math::dvec3& a, const math::dvec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

math::dvec3 cross(const math::dvec3& a, const math::dvec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

math::dvec3 normalized(const math::dvec3& v) {
    const double l = std::sqrt(dot(v, v));
    return l > 0.0 ? math::dvec3(v.x / l, v.y / l, v.z / l) : math::dvec3(0.0, 1.0, 0.0);
}

double smooth(double x) {
    const double c = std::clamp(x, 0.0, 1.0);
    return c * c * (3.0 - 2.0 * c);
}

std::uint64_t bits(double v) {
    return std::bit_cast<std::uint64_t>(v);
}

std::uint64_t word(std::int64_t v) {
    return static_cast<std::uint64_t>(v);
}

/// Value noise on the integer lattice, trilinear with smoothstep weights, 0 to 1.
double value_noise(const math::dvec3& p, std::uint64_t seed) {
    const double fx = std::floor(p.x);
    const double fy = std::floor(p.y);
    const double fz = std::floor(p.z);
    const auto ix = static_cast<std::int64_t>(fx);
    const auto iy = static_cast<std::int64_t>(fy);
    const auto iz = static_cast<std::int64_t>(fz);
    const double tx = smooth(p.x - fx);
    const double ty = smooth(p.y - fy);
    const double tz = smooth(p.z - fz);
    const auto corner = [&](std::int64_t dx, std::int64_t dy, std::int64_t dz) {
        return unit_double(hash(seed, word(ix + dx), word(iy + dy), word(iz + dz)));
    };
    const auto lerp = [](double a, double b, double t) {
        return a + (b - a) * t;
    };
    const double x00 = lerp(corner(0, 0, 0), corner(1, 0, 0), tx);
    const double x10 = lerp(corner(0, 1, 0), corner(1, 1, 0), tx);
    const double x01 = lerp(corner(0, 0, 1), corner(1, 0, 1), tx);
    const double x11 = lerp(corner(0, 1, 1), corner(1, 1, 1), tx);
    return lerp(lerp(x00, x10, ty), lerp(x01, x11, ty), tz);
}

/// A quaternion (x y z w) taking +Y to `up` by the shortest arc, then turned `yaw` radians about it.
std::array<double, 4> orientation(const math::dvec3& up, double yaw) {
    // Shortest arc from (0, 1, 0) to up: (cross, 1 + dot), normalized.
    const double d = up.y;
    std::array<double, 4> a{up.z, 0.0, -up.x, 1.0 + d};  // cross((0,1,0), up) = (up.z, 0, -up.x)
    if (d < -0.999999) {
        a = {1.0, 0.0, 0.0, 0.0};  // upside down: half a turn about X
    }
    const double la = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2] + a[3] * a[3]);
    for (double& c : a) {
        c /= la;
    }
    // Yaw about the model's own +Y first: q = a * (0, sin(yaw/2), 0, cos(yaw/2)).
    const double s = dmath::sin(0.5 * yaw);
    const double c = dmath::cos(0.5 * yaw);
    return {a[0] * c - a[2] * s, a[1] * c + a[3] * s, a[2] * c + a[0] * s, a[3] * c - a[1] * s};
}

/// The rotation (x y z w) whose columns are the unit, orthogonal axes x, y, z (canonical: sqrt only).
std::array<double, 4> quaternion_of(const math::dvec3& x, const math::dvec3& y, const math::dvec3& z) {
    const double trace = x.x + y.y + z.z;
    std::array<double, 4> q{};
    if (trace > 0.0) {
        const double t = std::sqrt(trace + 1.0) * 2.0;
        q = {(y.z - z.y) / t, (z.x - x.z) / t, (x.y - y.x) / t, 0.25 * t};
    } else if (x.x > y.y && x.x > z.z) {
        const double t = std::sqrt(1.0 + x.x - y.y - z.z) * 2.0;
        q = {0.25 * t, (y.x + x.y) / t, (z.x + x.z) / t, (y.z - z.y) / t};
    } else if (y.y > z.z) {
        const double t = std::sqrt(1.0 + y.y - x.x - z.z) * 2.0;
        q = {(y.x + x.y) / t, 0.25 * t, (z.y + y.z) / t, (z.x - x.z) / t};
    } else {
        const double t = std::sqrt(1.0 + z.z - x.x - y.y) * 2.0;
        q = {(z.x + x.z) / t, (z.y + y.z) / t, 0.25 * t, (x.y - y.x) / t};
    }
    return q;
}

struct Candidate {
    std::uint32_t layer = 0;
    std::uint64_t hash = 0;
    math::dvec3 direction;
    double chance = 0.0;  ///< density x slot area x clusters: the acceptance before the weight
};

}  // namespace

std::size_t ScatterCellHash::operator()(const ScatterCell& c) const noexcept {
    return static_cast<std::size_t>(hash(c.face, static_cast<std::uint32_t>(c.i), static_cast<std::uint32_t>(c.j)));
}

ScatterGrid::ScatterGrid(double radius_m, double cell_m) : radius_(radius_m) {
    const double edge = 0.5 * pi * radius_m;  // a face edge's arc, roughly
    n_ = static_cast<std::int32_t>(std::max(1.0, std::floor(edge / std::max(cell_m, 1e-3) + 0.5)));
    cell_m_ = edge / static_cast<double>(n_);
}

math::dvec3 ScatterGrid::direction(std::uint8_t face, double u, double v) const {
    const Face& f = faces.at(face % 6);
    const double a = dmath::tan(u * (0.25 * pi));
    const double b = dmath::tan(v * (0.25 * pi));
    return normalized(f.n + f.s * a + f.t * b);
}

math::dvec3 ScatterGrid::direction(const ScatterCell& c, double a, double b) const {
    const double n = static_cast<double>(n_);
    return direction(c.face, -1.0 + 2.0 * (static_cast<double>(c.i) + a) / n,
                     -1.0 + 2.0 * (static_cast<double>(c.j) + b) / n);
}

ScatterCell ScatterGrid::cell_of(const math::dvec3& direction) const {
    const math::dvec3 a(std::abs(direction.x), std::abs(direction.y), std::abs(direction.z));
    std::uint8_t face = 0;
    if (a.x >= a.y && a.x >= a.z) {
        face = direction.x >= 0.0 ? 0 : 1;
    } else if (a.y >= a.z) {
        face = direction.y >= 0.0 ? 2 : 3;
    } else {
        face = direction.z >= 0.0 ? 4 : 5;
    }
    const Face& f = faces.at(face);
    const double along = dot(direction, f.n);
    const double u = dmath::atan(dot(direction, f.s) / along) / (0.25 * pi);
    const double v = dmath::atan(dot(direction, f.t) / along) / (0.25 * pi);
    const double n = static_cast<double>(n_);
    const auto index = [&](double x) {
        return std::clamp(static_cast<std::int32_t>(std::floor((x + 1.0) * 0.5 * n)), 0, n_ - 1);
    };
    return {face, index(u), index(v)};
}

std::vector<ScatterCell> ScatterGrid::cells_near(const math::dvec3& point, double distance_m) const {
    const math::dvec3 here = normalized(point);
    const ScatterCell origin = cell_of(here);
    const auto reach = static_cast<std::int32_t>(std::ceil(distance_m / cell_m_)) + 1;
    const double n = static_cast<double>(n_);
    std::set<ScatterCell> seen;
    std::vector<std::pair<double, ScatterCell>> found;
    const double limit = distance_m + 0.75 * cell_m_;
    for (std::int32_t dj = -reach; dj <= reach; ++dj) {
        for (std::int32_t di = -reach; di <= reach; ++di) {
            // Past a face's edge the face's grid continues on its plane; the cell found there is the neighbor face's.
            const double u = std::clamp(-1.0 + 2.0 * (static_cast<double>(origin.i + di) + 0.5) / n, -1.9, 1.9);
            const double v = std::clamp(-1.0 + 2.0 * (static_cast<double>(origin.j + dj) + 0.5) / n, -1.9, 1.9);
            const ScatterCell c = cell_of(direction(origin.face, u, v));
            if (!seen.insert(c).second) {
                continue;
            }
            const math::dvec3 center = direction(c, 0.5, 0.5) * std::sqrt(dot(point, point));
            const math::dvec3 d = center - point;
            const double distance = std::sqrt(dot(d, d));
            if (distance <= limit) {
                found.emplace_back(distance, c);
            }
        }
    }
    std::sort(found.begin(), found.end());
    std::vector<ScatterCell> out;
    out.reserve(found.size());
    for (const auto& [distance, c] : found) {
        out.push_back(c);
    }
    return out;
}

double cluster_at(const ScatterLayer& layer, std::uint64_t seed, const math::dvec3& point) {
    if (layer.cluster_m <= 0.0) {
        return 1.0;
    }
    const std::uint64_t s = hash(seed, layer.cluster_id != 0 ? layer.cluster_id : layer.id, 0xC1u);
    const math::dvec3 q = point / layer.cluster_m;
    const double n = 0.62 * value_noise(q, s) + 0.38 * value_noise(q * 2.37 + math::dvec3(17.3, 5.1, 11.7), s + 1);
    // Value noise of two octaves sits near 0.5; the threshold puts about `cover` of the land above it.
    const double threshold = 0.5 + 0.32 * (0.5 - std::clamp(layer.cluster_cover, 0.0, 1.0));
    const double edge = std::max(layer.cluster_edge, 1e-3);
    double inside = smooth((n - (threshold - edge)) / (2.0 * edge));
    if (layer.cluster_outside) {
        inside = 1.0 - inside;
    }
    return layer.cluster_floor + (1.0 - layer.cluster_floor) * inside;
}

std::vector<ScatterInstance> place(const ScatterGrid& grid, const ScatterCell& cell,
                                   std::span<const ScatterLayer> layers, const ScatterSampler& sampler,
                                   std::uint64_t seed) {
    const double radius = grid.radius_m();
    // The cell's area on the datum sphere, from its corners (two triangles).
    const math::dvec3 c00 = grid.direction(cell, 0.0, 0.0) * radius;
    const math::dvec3 c10 = grid.direction(cell, 1.0, 0.0) * radius;
    const math::dvec3 c01 = grid.direction(cell, 0.0, 1.0) * radius;
    const math::dvec3 c11 = grid.direction(cell, 1.0, 1.0) * radius;
    const auto area = [](const math::dvec3& a, const math::dvec3& b, const math::dvec3& c) {
        const math::dvec3 x = cross(b - a, c - a);
        return 0.5 * std::sqrt(dot(x, x));
    };
    const double cell_area = area(c00, c10, c11) + area(c00, c11, c01);
    const auto cell_words = [&] {
        return std::array<std::uint64_t, 3>{cell.face, static_cast<std::uint32_t>(cell.i),
                                            static_cast<std::uint32_t>(cell.j)};
    }();

    // 1. Candidates: one per slot, kept with the chance before the weight.
    std::vector<Candidate> candidates;
    for (std::uint32_t l = 0; l < layers.size(); ++l) {
        const ScatterLayer& layer = layers[l];
        if (layer.density <= 0.0 || layer.items.empty() || layer.cover) {
            continue;
        }
        const auto per_edge = static_cast<std::uint32_t>(
            std::clamp(std::floor(grid.cell_m() / std::max(layer.spacing_m, 0.05) + 0.5), 1.0, 128.0));
        const double slot_area = cell_area / static_cast<double>(per_edge * per_edge);
        const double base = std::min(1.0, layer.density * slot_area);
        const std::uint64_t cell_hash = hash(seed, layer.id, cell_words[0], cell_words[1], cell_words[2]);
        for (std::uint32_t b = 0; b < per_edge; ++b) {
            for (std::uint32_t a = 0; a < per_edge; ++a) {
                const std::uint64_t h = hash(cell_hash, b * per_edge + a);
                const double accept = unit_double(h);
                if (accept >= base) {
                    continue;
                }
                const double ju = 0.15 + 0.7 * unit_double(mix64(h ^ 0x01u));
                const double jv = 0.15 + 0.7 * unit_double(mix64(h ^ 0x02u));
                const math::dvec3 dir = grid.direction(cell, (static_cast<double>(a) + ju) / per_edge,
                                                       (static_cast<double>(b) + jv) / per_edge);
                const double chance = base * cluster_at(layer, seed, dir * radius);
                if (accept >= chance) {
                    continue;
                }
                candidates.push_back({l, h, dir, chance});
            }
        }
    }
    if (candidates.empty()) {
        return {};
    }

    // 2. The ground under each candidate and its slope: three radii each (here, and 1.5 m along two tangents).
    std::vector<math::dvec3> directions;
    directions.reserve(candidates.size() * 3);
    const double step = 1.5 / radius;
    for (const Candidate& c : candidates) {
        const math::dvec3 ref = std::abs(c.direction.y) < 0.9 ? math::dvec3(0.0, 1.0, 0.0) : math::dvec3(1.0, 0.0, 0.0);
        const math::dvec3 e1 = normalized(cross(c.direction, ref));
        const math::dvec3 e2 = cross(c.direction, e1);
        directions.push_back(c.direction);
        directions.push_back(normalized(c.direction + e1 * step));
        directions.push_back(normalized(c.direction + e2 * step));
    }
    std::vector<double> radii(directions.size());
    sampler.radii(directions, radii);
    std::vector<ScatterPoint> points(candidates.size());
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const math::dvec3 p0 = directions[3 * i] * radii[3 * i];
        const math::dvec3 p1 = directions[3 * i + 1] * radii[3 * i + 1];
        const math::dvec3 p2 = directions[3 * i + 2] * radii[3 * i + 2];
        math::dvec3 normal = normalized(cross(p1 - p0, p2 - p0));
        if (dot(normal, candidates[i].direction) < 0.0) {
            normal = -normal;
        }
        points[i] = {candidates[i].direction, radii[3 * i], normal, 1.0 - dot(normal, candidates[i].direction)};
    }

    // 3. The weights, then the survivors' choices.
    std::vector<double> weights(points.size() * layers.size());
    sampler.weights(cell, points, layers.size(), weights);
    struct Survivor {
        std::size_t candidate = 0;
        std::uint32_t item = 0;
        double radius = 0.0;  ///< the ground under it, refined when the item has a footing
        bool keep = true;
    };
    std::vector<Survivor> survivors;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const Candidate& c = candidates[i];
        const double weight = std::clamp(weights[i * layers.size() + c.layer], 0.0, 1.0);
        if (unit_double(c.hash) >= c.chance * weight) {
            continue;
        }
        const ScatterLayer& layer = layers[c.layer];
        double total = 0.0;
        for (const ScatterChoice& item : layer.items) {
            total += std::max(item.weight, 0.0);
        }
        if (total <= 0.0) {
            continue;
        }
        double pick = unit_double(mix64(c.hash ^ 0x51u)) * total;
        std::uint32_t item = 0;
        for (; item + 1 < layer.items.size(); ++item) {
            pick -= std::max(layer.items[item].weight, 0.0);
            if (pick < 0.0) {
                break;
            }
        }
        survivors.push_back({i, item, points[i].radius_m, true});
    }

    // 4. Footing (ADR 0141): the ground under each item with a footprint, found on the distance field by secant steps
    // from the radii's (a field with 3D detail leaves those off by up to meters), then rock under it. Batched per
    // step: every footed survivor's point at once.
    std::vector<std::size_t> footed;
    for (std::size_t k = 0; k < survivors.size(); ++k) {
        const Survivor& v = survivors[k];
        if (layers[candidates[v.candidate].layer].items[v.item].footprint > 0.0) {
            footed.push_back(k);
        }
    }
    if (!footed.empty()) {
        std::vector<math::dvec3> at(footed.size());
        std::vector<double> d(footed.size());
        std::vector<double> r_prev(footed.size());
        std::vector<double> d_prev(footed.size());
        const auto measure = [&] {
            for (std::size_t f = 0; f < footed.size(); ++f) {
                const Survivor& v = survivors[footed[f]];
                at[f] = candidates[v.candidate].direction * v.radius;
            }
            return sampler.distances(at, d);
        };
        if (measure()) {
            constexpr int secant_steps = 4;
            for (int round = 0; round < secant_steps; ++round) {
                for (std::size_t f = 0; f < footed.size(); ++f) {
                    Survivor& v = survivors[footed[f]];
                    double move = -d[f];
                    if (round > 0 && std::abs(d[f] - d_prev[f]) > 1e-9) {
                        move = -d[f] * (v.radius - r_prev[f]) / (d[f] - d_prev[f]);
                    }
                    move = std::clamp(move, -4.0, 4.0);
                    r_prev[f] = v.radius;
                    d_prev[f] = d[f];
                    v.radius += move;
                }
                measure();
            }
            // On the surface (within 5 cm), and rock under it: a cave's mouth or an overhang's lip has air there.
            std::vector<math::dvec3> below(2 * footed.size());
            std::vector<double> solid(2 * footed.size());
            for (std::size_t f = 0; f < footed.size(); ++f) {
                const Survivor& v = survivors[footed[f]];
                const math::dvec3& dir = candidates[v.candidate].direction;
                below[2 * f] = dir * (v.radius - 0.5);
                below[2 * f + 1] = dir * (v.radius - 2.0);
            }
            sampler.distances(below, solid);
            for (std::size_t f = 0; f < footed.size(); ++f) {
                Survivor& v = survivors[footed[f]];
                v.keep = std::abs(d[f]) <= 0.05 && solid[2 * f] < 0.0 && solid[2 * f + 1] < 0.0;
            }
        }
    }

    // 5. The survivors' instances.
    std::vector<ScatterInstance> out;
    for (const Survivor& v : survivors) {
        if (!v.keep) {
            continue;
        }
        const Candidate& c = candidates[v.candidate];
        const ScatterChoice& choice = layers[c.layer].items[v.item];
        const ScatterPoint& p = points[v.candidate];
        if (choice.max_slope_deg > 0.0 &&
            dot(p.normal, p.direction) < dmath::cos(choice.max_slope_deg * (pi / 180.0))) {
            continue;
        }
        const double align = std::clamp(choice.align, 0.0, 1.0);
        const math::dvec3 up = normalized(p.direction * (1.0 - align) + p.normal * align);
        const double yaw = 2.0 * pi * unit_double(mix64(c.hash ^ 0x54u));
        ScatterInstance s;
        s.id = mix64(c.hash ^ 0x1D5u);
        s.layer = c.layer;
        s.item = v.item;
        s.variant = choice.variants > 1
                        ? static_cast<std::uint32_t>(mix64(c.hash ^ 0x53u) % std::uint64_t{choice.variants})
                        : 0u;
        s.size_m = choice.size_m[0] + (choice.size_m[1] - choice.size_m[0]) * unit_double(mix64(c.hash ^ 0x52u));
        double sink = choice.sink_m;
        if (choice.bury > 0.0) {
            sink += choice.bury * s.size_m;
        }
        if (choice.footprint > 0.0) {
            // A base turned off the ground's plane by the tilt between its up and the normal drops by the footprint's
            // radius times the tangent of that tilt on the downhill side: it goes down by that.
            const double cosine = std::clamp(dot(up, p.normal), 0.25, 1.0);
            const double tangent = std::sqrt(std::max(1.0 - cosine * cosine, 0.0)) / cosine;
            sink += choice.footprint * s.size_m * tangent;
        }
        s.position = p.direction * (v.radius - sink);
        s.rotation = orientation(up, yaw);
        s.up = p.direction;
        s.sink_m = sink;
        out.push_back(s);
    }
    return out;
}

std::vector<ScatterInstance> place_cover(const ScatterGrid& grid, const ScatterCell& cell,
                                         std::span<const ScatterLayer> layers, std::uint32_t layer_index,
                                         const ScatterSampler& sampler, std::uint64_t seed) {
    const ScatterLayer& layer = layers[layer_index];
    if (!layer.cover || layer.density <= 0.0 || layer.items.empty()) {
        return {};
    }
    const double radius = grid.radius_m();
    // The ground on a 33 x 33 lattice (2 m), the weights on a 9 x 9 one (8 m), over the cell's face coordinates.
    constexpr std::uint32_t hn = 33;
    constexpr std::uint32_t wn = 9;
    std::vector<math::dvec3> directions(hn * hn);
    for (std::uint32_t b = 0; b < hn; ++b) {
        for (std::uint32_t a = 0; a < hn; ++a) {
            directions[b * hn + a] = grid.direction(cell, a / double(hn - 1), b / double(hn - 1));
        }
    }
    std::vector<double> radii(directions.size());
    sampler.radii(directions, radii);
    const auto height_at = [&](double u, double v) {
        const double x = std::clamp(u, 0.0, 1.0) * (hn - 1);
        const double y = std::clamp(v, 0.0, 1.0) * (hn - 1);
        const auto i = std::min(static_cast<std::uint32_t>(std::floor(x)), hn - 2);
        const auto j = std::min(static_cast<std::uint32_t>(std::floor(y)), hn - 2);
        const double fx = x - i;
        const double fy = y - j;
        const double r0 = radii[j * hn + i] + (radii[j * hn + i + 1] - radii[j * hn + i]) * fx;
        const double r1 = radii[(j + 1) * hn + i] + (radii[(j + 1) * hn + i + 1] - radii[(j + 1) * hn + i]) * fx;
        return r0 + (r1 - r0) * fy;
    };
    std::vector<ScatterPoint> points(wn * wn);
    const std::uint32_t step = (hn - 1) / (wn - 1);
    for (std::uint32_t b = 0; b < wn; ++b) {
        for (std::uint32_t a = 0; a < wn; ++a) {
            const std::uint32_t i = std::min(a * step, hn - 2);
            const std::uint32_t j = std::min(b * step, hn - 2);
            const math::dvec3 p0 = directions[j * hn + i] * radii[j * hn + i];
            const math::dvec3 p1 = directions[j * hn + i + 1] * radii[j * hn + i + 1];
            const math::dvec3 p2 = directions[(j + 1) * hn + i] * radii[(j + 1) * hn + i];
            const math::dvec3 dir = directions[(b * step) * hn + a * step];
            math::dvec3 normal = normalized(cross(p1 - p0, p2 - p0));
            if (dot(normal, dir) < 0.0) {
                normal = -normal;
            }
            points[b * wn + a] = {dir, radii[(b * step) * hn + a * step], normal, 1.0 - dot(normal, dir)};
        }
    }
    std::vector<double> weights(points.size() * layers.size());
    sampler.weights(cell, points, layers.size(), weights);
    const auto weight_at = [&](double u, double v) {
        const double x = std::clamp(u, 0.0, 1.0) * (wn - 1);
        const double y = std::clamp(v, 0.0, 1.0) * (wn - 1);
        const auto i = std::min(static_cast<std::uint32_t>(std::floor(x)), wn - 2);
        const auto j = std::min(static_cast<std::uint32_t>(std::floor(y)), wn - 2);
        const double fx = x - i;
        const double fy = y - j;
        const auto w = [&](std::uint32_t a, std::uint32_t b) {
            return std::clamp(weights[(b * wn + a) * layers.size() + layer_index], 0.0, 1.0);
        };
        const double w0 = w(i, j) + (w(i + 1, j) - w(i, j)) * fx;
        const double w1 = w(i, j + 1) + (w(i + 1, j + 1) - w(i, j + 1)) * fx;
        return w0 + (w1 - w0) * fy;
    };
    double total = 0.0;
    for (const ScatterChoice& item : layer.items) {
        total += std::max(item.weight, 0.0);
    }
    if (total <= 0.0) {
        return {};
    }
    const auto per_edge = static_cast<std::uint32_t>(
        std::clamp(std::floor(grid.cell_m() / std::max(layer.spacing_m, 0.05) + 0.5), 1.0, 256.0));
    const double slot_area = grid.cell_m() * grid.cell_m() / static_cast<double>(per_edge * per_edge);
    const double base = std::min(1.0, layer.density * slot_area);
    const std::uint64_t cell_hash =
        hash(seed, layer.id, cell.face, static_cast<std::uint32_t>(cell.i), static_cast<std::uint32_t>(cell.j));
    const std::uint64_t patch_seed = hash(seed, layer.id, 0xFA7Cu);
    std::vector<ScatterInstance> out;
    const auto pick_item = [&](double drift) {
        double pick = std::clamp(drift, 0.0, 0.999999) * total;
        std::uint32_t item = 0;
        for (; item + 1 < layer.items.size(); ++item) {
            pick -= std::max(layer.items[item].weight, 0.0);
            if (pick < 0.0) {
                break;
            }
        }
        return item;
    };
    if (layer.tiles) {
        // Grass tiles: one per slot at its center, its edges along the cell's lattice (turned by quarter turns, so
        // neighbors still abut), as wide as the slot there plus a sliver of overlap. Every slot with weight gets one:
        // density varies per blade, never by holes in the carpet.
        const double share = std::min(layer.density, 1.0);
        const double half = 0.5 / per_edge;
        for (std::uint32_t b = 0; b < per_edge; ++b) {
            for (std::uint32_t a = 0; a < per_edge; ++a) {
                const std::uint64_t h = hash(cell_hash, b * per_edge + a);
                const double u = (a + 0.5) / per_edge;
                const double v = (b + 0.5) / per_edge;
                const math::dvec3 dir = grid.direction(cell, u, v);
                const double weight = share * cluster_at(layer, seed, dir * radius) * weight_at(u, v);
                if (weight < 0.02) {
                    continue;
                }
                const math::dvec3 du = grid.direction(cell, u + half, v) - grid.direction(cell, u - half, v);
                const math::dvec3 dv = grid.direction(cell, u, v + half) - grid.direction(cell, u, v - half);
                const double edge = std::max(std::sqrt(dot(du, du)), std::sqrt(dot(dv, dv))) * radius;
                const math::dvec3 x0 = normalized(du - dir * dot(du, dir));
                const math::dvec3 z0 = cross(x0, dir);
                // A quarter turn picked by the hash: (x, z) -> (z, -x) each.
                math::dvec3 x = x0;
                math::dvec3 z = z0;
                for (std::uint64_t k = mix64(h ^ 0x54u) % 4; k > 0; --k) {
                    const math::dvec3 t = x;
                    x = z;
                    z = -t;
                }
                const double drift = value_noise(dir * (radius / std::max(layer.patch_m, 1.0)), patch_seed);
                const std::uint32_t item = pick_item(drift);
                const ScatterChoice& choice = layer.items[item];
                ScatterInstance s;
                s.id = mix64(h ^ 0x1D5u);
                s.layer = layer_index;
                s.item = item;
                s.variant = choice.variants > 1
                                ? static_cast<std::uint32_t>(mix64(h ^ 0x53u) % std::uint64_t{choice.variants})
                                : 0u;
                s.size_m = edge * 1.03;
                s.position = dir * (height_at(u, v) - choice.sink_m);
                s.rotation = quaternion_of(x, dir, z);
                s.up = dir;
                s.weight = std::min(weight, 1.0);
                out.push_back(s);
            }
        }
        return out;
    }
    for (std::uint32_t b = 0; b < per_edge; ++b) {
        for (std::uint32_t a = 0; a < per_edge; ++a) {
            const std::uint64_t h = hash(cell_hash, b * per_edge + a);
            const double accept = unit_double(h);
            if (accept >= base) {
                continue;
            }
            const double u = (a + 0.1 + 0.8 * unit_double(mix64(h ^ 0x01u))) / per_edge;
            const double v = (b + 0.1 + 0.8 * unit_double(mix64(h ^ 0x02u))) / per_edge;
            const math::dvec3 dir = grid.direction(cell, u, v);
            const double chance = base * cluster_at(layer, seed, dir * radius) * weight_at(u, v);
            if (accept >= chance) {
                continue;
            }
            // Items in drifts: a smooth noise picks along the weights, a little hash breaks the edges.
            const double drift = value_noise(dir * (radius / std::max(layer.patch_m, 1.0)), patch_seed);
            double pick = std::clamp(drift + 0.18 * (unit_double(mix64(h ^ 0x51u)) - 0.5), 0.0, 0.999999) * total;
            std::uint32_t item = 0;
            for (; item + 1 < layer.items.size(); ++item) {
                pick -= std::max(layer.items[item].weight, 0.0);
                if (pick < 0.0) {
                    break;
                }
            }
            const ScatterChoice& choice = layer.items[item];
            ScatterInstance s;
            s.id = mix64(h ^ 0x1D5u);
            s.layer = layer_index;
            s.item = item;
            s.variant = choice.variants > 1
                            ? static_cast<std::uint32_t>(mix64(h ^ 0x53u) % std::uint64_t{choice.variants})
                            : 0u;
            s.size_m = choice.size_m[0] + (choice.size_m[1] - choice.size_m[0]) * unit_double(mix64(h ^ 0x52u));
            s.position = dir * (height_at(u, v) - choice.sink_m);
            s.rotation = orientation(dir, 2.0 * pi * unit_double(mix64(h ^ 0x54u)));
            s.up = dir;
            out.push_back(s);
        }
    }
    return out;
}

std::vector<CanopyBlob> place_canopy(const ScatterGrid& regions, const ScatterCell& region,
                                     std::span<const ScatterLayer> layers, const ScatterSampler& sampler,
                                     std::uint64_t seed, double min_size_m) {
    const double radius = regions.radius_m();
    constexpr std::uint32_t hn = 17;  // the ground every ~16 m of a 256 m region
    constexpr std::uint32_t wn = 9;   // the weights every ~32 m
    std::vector<math::dvec3> directions(hn * hn);
    for (std::uint32_t b = 0; b < hn; ++b) {
        for (std::uint32_t a = 0; a < hn; ++a) {
            directions[b * hn + a] = regions.direction(region, a / double(hn - 1), b / double(hn - 1));
        }
    }
    std::vector<double> radii(directions.size());
    sampler.radii(directions, radii);
    const auto lerp2 = [](std::span<const double> v, std::uint32_t n, std::size_t stride, std::size_t offset, double u,
                          double w) {
        const double x = std::clamp(u, 0.0, 1.0) * (n - 1);
        const double y = std::clamp(w, 0.0, 1.0) * (n - 1);
        const auto i = std::min(static_cast<std::uint32_t>(std::floor(x)), n - 2);
        const auto j = std::min(static_cast<std::uint32_t>(std::floor(y)), n - 2);
        const auto at = [&](std::uint32_t a, std::uint32_t b) {
            return v[(b * n + a) * stride + offset];
        };
        const double fx = x - i;
        const double fy = y - j;
        const double r0 = at(i, j) + (at(i + 1, j) - at(i, j)) * fx;
        const double r1 = at(i, j + 1) + (at(i + 1, j + 1) - at(i, j + 1)) * fx;
        return r0 + (r1 - r0) * fy;
    };
    std::vector<ScatterPoint> points(wn * wn);
    const std::uint32_t step = (hn - 1) / (wn - 1);
    for (std::uint32_t b = 0; b < wn; ++b) {
        for (std::uint32_t a = 0; a < wn; ++a) {
            const std::uint32_t i = std::min(a * step, hn - 2);
            const std::uint32_t j = std::min(b * step, hn - 2);
            const math::dvec3 p0 = directions[j * hn + i] * radii[j * hn + i];
            const math::dvec3 p1 = directions[j * hn + i + 1] * radii[j * hn + i + 1];
            const math::dvec3 p2 = directions[(j + 1) * hn + i] * radii[(j + 1) * hn + i];
            const math::dvec3 dir = directions[(b * step) * hn + a * step];
            math::dvec3 normal = normalized(cross(p1 - p0, p2 - p0));
            if (dot(normal, dir) < 0.0) {
                normal = -normal;
            }
            points[b * wn + a] = {dir, radii[(b * step) * hn + a * step], normal, 1.0 - dot(normal, dir)};
        }
    }
    std::vector<double> weights(points.size() * layers.size());
    sampler.weights(region, points, layers.size(), weights);
    std::vector<CanopyBlob> out;
    for (std::uint32_t l = 0; l < layers.size(); ++l) {
        const ScatterLayer& layer = layers[l];
        if (layer.cover || layer.density <= 0.0) {
            continue;
        }
        // The tall items only, by weight.
        double total = 0.0;
        for (const ScatterChoice& item : layer.items) {
            total += item.size_m[1] >= min_size_m ? std::max(item.weight, 0.0) : 0.0;
        }
        double all = 0.0;
        for (const ScatterChoice& item : layer.items) {
            all += std::max(item.weight, 0.0);
        }
        if (total <= 0.0 || all <= 0.0) {
            continue;
        }
        const double spacing = std::max(1.6 * layer.spacing_m, 7.0);
        const auto per_edge =
            static_cast<std::uint32_t>(std::clamp(std::floor(regions.cell_m() / spacing + 0.5), 1.0, 128.0));
        const double slot = regions.cell_m() / per_edge;
        // Trees one slot stands for where the weight is 1, of the tall items only.
        const double expected = layer.density * slot * slot * (total / all);
        const double base = std::min(1.0, expected);
        const double widen = std::sqrt(std::max(1.0, expected));
        const std::uint64_t region_hash =
            hash(seed, layer.id, 0xCA17u, region.face, static_cast<std::uint32_t>(region.i),
                 static_cast<std::uint32_t>(region.j));
        for (std::uint32_t b = 0; b < per_edge; ++b) {
            for (std::uint32_t a = 0; a < per_edge; ++a) {
                const std::uint64_t h = hash(region_hash, b * per_edge + a);
                const double accept = unit_double(h);
                if (accept >= base) {
                    continue;
                }
                const double u = (a + 0.1 + 0.8 * unit_double(mix64(h ^ 0x01u))) / per_edge;
                const double v = (b + 0.1 + 0.8 * unit_double(mix64(h ^ 0x02u))) / per_edge;
                const math::dvec3 dir = regions.direction(region, u, v);
                const double chance = base * cluster_at(layer, seed, dir * radius) *
                                      std::clamp(lerp2(weights, wn, layers.size(), l, u, v), 0.0, 1.0);
                if (accept >= chance) {
                    continue;
                }
                double pick = unit_double(mix64(h ^ 0x51u)) * total;
                std::uint32_t item = 0;
                for (; item + 1 < layer.items.size(); ++item) {
                    if (layer.items[item].size_m[1] >= min_size_m) {
                        pick -= std::max(layer.items[item].weight, 0.0);
                        if (pick < 0.0) {
                            break;
                        }
                    }
                }
                const ScatterChoice& choice = layer.items[item];
                const double size =
                    choice.size_m[0] + (choice.size_m[1] - choice.size_m[0]) * unit_double(mix64(h ^ 0x52u));
                CanopyBlob blob;
                blob.base = dir * lerp2(radii, hn, 1, 0, u, v);
                blob.up = dir;
                blob.height_m = size;
                blob.radius_m = 0.34 * size * std::min(widen, 2.0);
                blob.layer = l;
                blob.item = item;
                blob.variant = choice.variants > 1
                                   ? static_cast<std::uint32_t>(mix64(h ^ 0x53u) % std::uint64_t{choice.variants})
                                   : 0u;
                blob.yaw = 2.0 * pi * unit_double(mix64(h ^ 0x54u));
                blob.widen = std::max(1.0, expected);
                out.push_back(blob);
            }
        }
    }
    return out;
}

std::uint64_t instances_hash(std::span<const ScatterInstance> instances) {
    std::uint64_t h = hash(0x5CA7u, instances.size());
    for (const ScatterInstance& s : instances) {
        h = hash(h, s.id, s.layer, s.item, s.variant, bits(s.size_m));
        h = hash(h, bits(s.position.x), bits(s.position.y), bits(s.position.z));
        h = hash(h, bits(s.rotation[0]), bits(s.rotation[1]), bits(s.rotation[2]), bits(s.rotation[3]));
    }
    return h;
}

}  // namespace veach::nature
