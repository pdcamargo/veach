// veach: canonical
// Rivers and lakes on a heightfield (hydrology.hpp). Canonical (ADR 0043): double + - * / sqrt and veach::dmath, a
// fixed order everywhere; the flood pops by (height, index), a strict total order, and crosses flats first in first
// out, so every standard library visits the nodes in the same sequence.

#include <veach/procgen/hydrology.hpp>

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <deque>
#include <format>
#include <queue>
#include <utility>

namespace veach::procgen {

namespace {

constexpr std::array<int, 8> dx8{1, -1, 0, 0, 1, -1, 1, -1};
constexpr std::array<int, 8> dy8{0, 0, 1, -1, 1, -1, -1, 1};
constexpr double sqrt2 = 1.4142135623730951;
constexpr std::int32_t none = -1;

std::unexpected<Error> invalid(std::string_view message, std::string hint = {}) {
    return make_error(ErrorCode::procgen_erosion_invalid, std::format("hydrology: {}", message), std::move(hint));
}

double unit(std::uint64_t h) {
    return static_cast<double>(h >> 11) * (1.0 / 9007199254740992.0);
}

struct Grid {
    std::uint32_t w = 0;
    std::uint32_t h = 0;
    std::size_t n = 0;
    [[nodiscard]] bool border(std::size_t k) const {
        const std::size_t i = k % w;
        const std::size_t j = k / w;
        return i == 0 || j == 0 || i + 1 == w || j + 1 == h;
    }
    /// Neighbor `k` of node `c`, or -1 off the grid.
    [[nodiscard]] std::int64_t neighbor(std::size_t c, std::size_t k) const {
        const auto x = static_cast<std::int64_t>(c % w) + dx8[k];
        const auto y = static_cast<std::int64_t>(c / w) + dy8[k];
        if (x < 0 || y < 0 || x >= static_cast<std::int64_t>(w) || y >= static_cast<std::int64_t>(h)) {
            return -1;
        }
        return y * static_cast<std::int64_t>(w) + x;
    }
};

/// The priority flood from the outlets: the filled surface, each node's downstream node (none at an outlet) and the
/// order the nodes were reached in (every node after its downstream one). A neighbor no higher than the node it is
/// reached from joins a first-in-first-out queue that runs before the heap: flats are crossed breadth first.
struct Flood {
    std::vector<double> filled;
    std::vector<std::int32_t> down;
    std::vector<std::uint32_t> order;
};

Flood flood(const Grid& g, const std::vector<double>& z, const std::vector<std::uint8_t>& outlet) {
    Flood f;
    f.filled.assign(g.n, 0.0);
    f.down.assign(g.n, none);
    f.order.reserve(g.n);
    using Item = std::pair<double, std::uint32_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
    std::deque<std::uint32_t> flat;
    std::vector<std::uint8_t> seen(g.n, 0);
    for (std::size_t k = 0; k < g.n; ++k) {
        if (g.border(k) || outlet[k] != 0) {
            seen[k] = 1;
            f.filled[k] = z[k];
            open.emplace(z[k], static_cast<std::uint32_t>(k));
        }
    }
    while (!flat.empty() || !open.empty()) {
        std::uint32_t c = 0;
        if (!flat.empty()) {
            c = flat.front();
            flat.pop_front();
        } else {
            c = open.top().second;
            open.pop();
        }
        f.order.push_back(c);
        for (std::size_t k = 0; k < 8; ++k) {
            const std::int64_t m = g.neighbor(c, k);
            if (m < 0 || seen[static_cast<std::size_t>(m)] != 0) {
                continue;
            }
            const auto u = static_cast<std::size_t>(m);
            seen[u] = 1;
            f.down[u] = static_cast<std::int32_t>(c);
            if (z[u] <= f.filled[c]) {
                f.filled[u] = f.filled[c];
                flat.push_back(static_cast<std::uint32_t>(u));
            } else {
                f.filled[u] = z[u];
                open.emplace(z[u], static_cast<std::uint32_t>(u));
            }
        }
    }
    return f;
}

/// Drainage area: every node's own cell and everything upstream of it.
std::vector<double> drainage(const Grid& g, const Flood& f, double cell_area) {
    std::vector<double> area(g.n, cell_area);
    for (std::size_t r = f.order.size(); r-- > 0;) {
        const std::uint32_t c = f.order[r];
        if (f.down[c] != none) {
            area[static_cast<std::size_t>(f.down[c])] += area[c];
        }
    }
    return area;
}

/// The distance from node k (grid units) to the segment a-b, and where along it (0 to 1).
std::pair<double, double> to_segment(double px, double py, double ax, double ay, double bx, double by) {
    const double ex = bx - ax;
    const double ey = by - ay;
    const double len2 = ex * ex + ey * ey;
    double t = len2 > 0.0 ? ((px - ax) * ex + (py - ay) * ey) / len2 : 0.0;
    t = std::clamp(t, 0.0, 1.0);
    const double qx = ax + ex * t - px;
    const double qy = ay + ey * t - py;
    return {std::sqrt(qx * qx + qy * qy), t};
}

}  // namespace

Result<HydrologyResult> hydrology(std::span<const float> height, const HydrologySettings& s) {
    const auto start = std::chrono::steady_clock::now();
    if (s.width < 8 || s.height < 8 || height.size() != std::size_t{s.width} * s.height) {
        return invalid(std::format("the grid is {} x {} with {} heights", s.width, s.height, height.size()),
                       "at least 8 x 8 nodes, width * height heights");
    }
    if (!(s.cell_m > 0.0) || (!s.outlet.empty() && s.outlet.size() != height.size())) {
        return invalid("cell_m must be positive and the outlet mask empty or one per node");
    }
    if (!(s.width_m[0] > 0.0 && s.width_m[0] <= s.width_m[1] && s.depth_m[0] > 0.0 && s.depth_m[0] <= s.depth_m[1] &&
          s.bank_slope > 0.0 && s.manning > 0.0 && s.lake_radius_m[0] > 0.0 &&
          s.lake_radius_m[0] <= s.lake_radius_m[1] && s.lake_depth_m[0] >= 0.0 &&
          s.lake_depth_m[0] <= s.lake_depth_m[1] && s.dry_m > 0.0 && s.border >= 0.0 && s.border < 0.5)) {
        return invalid("a width, depth, radius or rate is out of range",
                       "ranges are [lo, hi] with 0 < lo <= hi; bank_slope, manning and dry_m positive");
    }
    const Grid g{s.width, s.height, height.size()};
    const double cell = s.cell_m;
    const double cell_area = cell * cell;
    std::vector<std::uint8_t> outlet = s.outlet.empty() ? std::vector<std::uint8_t>(g.n, 0) : s.outlet;
    std::vector<double> z(height.begin(), height.end());
    // The sea reaches every node below its level connected to an outlet (the outlets come from a coarse mask).
    {
        std::deque<std::uint32_t> open;
        for (std::size_t k = 0; k < g.n; ++k) {
            if (outlet[k] != 0) {
                open.push_back(static_cast<std::uint32_t>(k));
            }
        }
        while (!open.empty()) {
            const std::uint32_t c = open.front();
            open.pop_front();
            for (std::size_t d = 0; d < 8; ++d) {
                const std::int64_t m = g.neighbor(c, d);
                if (m >= 0 && outlet[static_cast<std::size_t>(m)] == 0 &&
                    z[static_cast<std::size_t>(m)] <= s.sea_level_m) {
                    outlet[static_cast<std::size_t>(m)] = 1;
                    open.push_back(static_cast<std::uint32_t>(m));
                }
            }
        }
    }

    // ---- basins dug on valley floors, where the drainage says a valley is.
    std::uint32_t dug = 0;
    if (s.lakes > 0) {
        const Flood f = flood(g, z, outlet);
        const std::vector<double> area = drainage(g, f, cell_area);
        const double reach = s.lake_radius_m[1] / cell;
        const double margin = std::max(s.border * static_cast<double>(std::min(g.w, g.h)), reach + 4.0);
        std::vector<std::pair<std::uint64_t, std::uint32_t>> candidates;
        for (std::size_t k = 0; k < g.n; ++k) {
            const double i = static_cast<double>(k % g.w);
            const double j = static_cast<double>(k / g.w);
            if (i < margin || j < margin || i > g.w - 1 - margin || j > g.h - 1 - margin || outlet[k] != 0 ||
                f.filled[k] > z[k] || area[k] < s.lake_area_m2[0] || area[k] > s.lake_area_m2[1] || f.down[k] == none ||
                z[k] <= s.sea_level_m + 2.0) {
                continue;
            }
            // A gentle valley floor: over a basin's radius the river falls less than the shallowest basin is deep.
            const auto d = static_cast<std::size_t>(f.down[k]);
            const double run = (k % g.w != d % g.w && k / g.w != d / g.w ? sqrt2 : 1.0) * cell;
            if ((z[k] - z[d]) / run * s.lake_radius_m[0] > s.lake_rise_m[1] + s.lake_depth_m[0]) {
                continue;
            }
            candidates.emplace_back(hash(s.seed, hash_id("veach:hydrology.lake"), k), static_cast<std::uint32_t>(k));
        }
        std::sort(candidates.begin(), candidates.end());
        std::vector<std::uint32_t> chosen;
        const double spacing = s.lake_spacing_m / cell;
        for (const auto& [key, k] : candidates) {
            if (chosen.size() >= s.lakes) {
                break;
            }
            const double i = static_cast<double>(k % g.w);
            const double j = static_cast<double>(k / g.w);
            const bool clear = std::none_of(chosen.begin(), chosen.end(), [&](std::uint32_t c) {
                const double di = static_cast<double>(c % g.w) - i;
                const double dj = static_cast<double>(c / g.w) - j;
                return di * di + dj * dj < spacing * spacing;
            });
            if (!clear) {
                continue;
            }
            chosen.push_back(k);
            const double radius =
                (s.lake_radius_m[0] + (s.lake_radius_m[1] - s.lake_radius_m[0]) * unit(hash(key, 1))) / cell;
            const double depth = s.lake_depth_m[0] + (s.lake_depth_m[1] - s.lake_depth_m[0]) * unit(hash(key, 2));
            // Longer along the valley than across it: the axis is the river's direction here.
            const auto d = static_cast<std::size_t>(f.down[k]);
            double ax = static_cast<double>(d % g.w) - i;
            double ay = static_cast<double>(d / g.w) - j;
            const double al = std::sqrt(ax * ax + ay * ay);
            ax /= al;
            ay /= al;
            const double stretch = 1.0 + 0.6 * unit(hash(key, 3));
            // The water stands about `rise` over the valley floor at the basin's center, held by a dam across the
            // valley on its downstream side (a moraine or a landslide); the floor inside is dug `depth` deeper.
            const double rise = s.lake_rise_m[0] + (s.lake_rise_m[1] - s.lake_rise_m[0]) * unit(hash(key, 4));
            const double crest = z[k] + rise + 1.0;
            const auto r = static_cast<std::int64_t>(std::ceil(radius * stretch * 1.7)) + 1;
            for (std::int64_t y = static_cast<std::int64_t>(j) - r; y <= static_cast<std::int64_t>(j) + r; ++y) {
                for (std::int64_t x = static_cast<std::int64_t>(i) - r; x <= static_cast<std::int64_t>(i) + r; ++x) {
                    if (x < 1 || y < 1 || x >= static_cast<std::int64_t>(g.w) - 1 ||
                        y >= static_cast<std::int64_t>(g.h) - 1) {
                        continue;
                    }
                    const double px = static_cast<double>(x) - i;
                    const double py = static_cast<double>(y) - j;
                    const double along = (px * ax + py * ay) / stretch;
                    const double across = -px * ay + py * ax;
                    const double q = (along * along + across * across) / (radius * radius);
                    double& zz = z[static_cast<std::size_t>(y) * g.w + static_cast<std::size_t>(x)];
                    if (q < 1.0) {
                        zz -= depth * (1.0 - q) * (1.0 - q);  // the valley floor dug, its slopes kept (no walls)
                    }
                    // The dam: a ridge on the ring just outside, on the downstream half.
                    const double ring = std::sqrt(q);
                    const double down = std::clamp(along / (0.35 * radius), 0.0, 1.0);
                    const double bump = std::clamp(1.0 - std::fabs(ring - 1.15) / 0.4, 0.0, 1.0);
                    const double weight = down * down * (3.0 - 2.0 * down) * bump * bump * (3.0 - 2.0 * bump);
                    if (weight > 0.0 && crest > zz) {
                        zz += (crest - zz) * weight;
                    }
                }
            }
            ++dug;
        }
    }

    // ---- lakes and filled hollows.
    const Flood f = flood(g, z, outlet);
    HydrologyResult out;
    out.kind.assign(g.n, HydrologyResult::dry);
    std::vector<double> level(g.n, -std::numeric_limits<double>::infinity());
    {
        std::vector<std::int32_t> group(g.n, none);
        std::vector<std::uint32_t> members;
        for (std::size_t k = 0; k < g.n; ++k) {
            if (outlet[k] != 0 || g.border(k)) {
                out.kind[k] = HydrologyResult::outlet;
            }
            if (group[k] != none || !(f.filled[k] > z[k])) {
                continue;
            }
            // One depression: its nodes reached through each other, all at one spill level.
            members.clear();
            members.push_back(static_cast<std::uint32_t>(k));
            group[k] = static_cast<std::int32_t>(k);
            double deepest = 0.0;
            for (std::size_t head = 0; head < members.size(); ++head) {
                const std::uint32_t c = members[head];
                deepest = std::max(deepest, f.filled[c] - z[c]);
                for (std::size_t d = 0; d < 8; ++d) {
                    const std::int64_t m = g.neighbor(c, d);
                    if (m < 0) {
                        continue;
                    }
                    const auto u = static_cast<std::size_t>(m);
                    if (group[u] == none && f.filled[u] > z[u] && f.filled[u] == f.filled[c]) {
                        group[u] = static_cast<std::int32_t>(k);
                        members.push_back(static_cast<std::uint32_t>(u));
                    }
                }
            }
            const bool lake =
                deepest >= s.lake_min_depth_m && static_cast<double>(members.size()) * cell_area >= s.lake_min_area_m2;
            for (const std::uint32_t c : members) {
                if (lake) {
                    out.kind[c] = HydrologyResult::lake;
                    level[c] = f.filled[c];
                } else {
                    z[c] = f.filled[c];  // sediment
                }
            }
            if (lake) {
                ++out.lake_count;
                out.lake_nodes += static_cast<std::uint32_t>(members.size());
            }
        }
    }
    out.dug = dug;
    out.area.resize(g.n);
    const std::vector<double> area = drainage(g, f, cell_area);
    for (std::size_t k = 0; k < g.n; ++k) {
        out.area[k] = static_cast<float>(area[k]);
    }

    // ---- rivers: their nodes, widths, depths and surfaces, downstream first.
    std::vector<double> width(g.n, 0.0);
    std::vector<double> depth(g.n, 0.0);
    const bool rivers = s.river_area_m2 > 0.0;
    const double full = std::max(s.full_area_m2, s.river_area_m2);
    std::vector<std::uint8_t> is_river(g.n, 0);
    for (const std::uint32_t c : f.order) {
        if (!rivers || out.kind[c] != HydrologyResult::dry || area[c] < s.river_area_m2) {
            continue;
        }
        is_river[c] = 1;
        out.kind[c] = HydrologyResult::river;
        ++out.river_nodes;
        const double grow = std::sqrt(area[c] / full);
        width[c] = std::clamp(s.width_m[1] * grow, s.width_m[0], s.width_m[1]);
        depth[c] = std::clamp(s.depth_m[1] * grow, s.depth_m[0], s.depth_m[1]);
        double w = f.filled[c] - s.bank_m * std::min(width[c] / s.width_m[1] * 2.0, 1.0);
        const std::int32_t d = f.down[c];
        if (d != none) {
            const auto u = static_cast<std::size_t>(d);
            if (is_river[u] != 0 || out.kind[u] == HydrologyResult::lake) {
                w = std::max(w, level[u]);
            } else if (out.kind[u] == HydrologyResult::outlet) {
                w = std::max(w, std::max(s.sea_level_m, f.filled[u]));
            }
        }
        level[c] = w;
    }

    // Centerlines: each river node toward its main upstream node (the largest area, then the lowest index) and its
    // downstream one, smoothed by passes that each read the last.
    std::vector<std::int32_t> up(g.n, none);
    for (std::size_t k = 0; k < g.n; ++k) {
        const std::int32_t d = f.down[k];
        if (is_river[k] == 0 || d == none || is_river[static_cast<std::size_t>(d)] == 0) {
            continue;
        }
        const auto u = static_cast<std::size_t>(d);
        if (up[u] == none || area[k] > area[static_cast<std::size_t>(up[u])]) {
            up[u] = static_cast<std::int32_t>(k);
        }
    }
    std::vector<double> px(g.n);
    std::vector<double> py(g.n);
    for (std::size_t k = 0; k < g.n; ++k) {
        px[k] = static_cast<double>(k % g.w);
        py[k] = static_cast<double>(k / g.w);
    }
    for (std::uint32_t pass = 0; pass < s.smoothing; ++pass) {
        std::vector<double> nx = px;
        std::vector<double> ny = py;
        for (std::size_t k = 0; k < g.n; ++k) {
            const std::int32_t d = f.down[k];
            if (is_river[k] == 0 || up[k] == none || d == none || is_river[static_cast<std::size_t>(d)] == 0) {
                continue;
            }
            const auto a = static_cast<std::size_t>(up[k]);
            const auto b = static_cast<std::size_t>(d);
            nx[k] = 0.25 * px[a] + 0.5 * px[k] + 0.25 * px[b];
            ny[k] = 0.25 * py[a] + 0.5 * py[k] + 0.25 * py[b];
        }
        px = std::move(nx);
        py = std::move(ny);
    }

    // Each river reach (a node to its downstream one) cuts the nodes near it; a node keeps the reach whose water's
    // edge is nearest (the first such reach in index order on a tie).
    struct Near {
        double edge = std::numeric_limits<double>::infinity();  ///< m outside the water's edge (negative inside)
        double offset = 0.0;                                    ///< m from the centerline
        double half = 0.0;
        double depth = 0.0;
        double level = 0.0;
        double fx = 0.0, fy = 0.0;  ///< velocity, m/s
    };
    std::vector<Near> near(g.n);
    for (std::size_t k = 0; k < g.n; ++k) {
        const std::int32_t d = f.down[k];
        if (is_river[k] == 0 || d == none) {
            continue;
        }
        const auto b = static_cast<std::size_t>(d);
        const bool into_river = is_river[b] != 0;
        const double wa = width[k];
        const double wb = into_river ? width[b] : width[k];
        const double da = depth[k];
        const double db = into_river ? depth[b] : depth[k];
        const double la = level[k];
        const double lb = into_river || out.kind[b] == HydrologyResult::lake ? level[b] : level[k];
        const double ax = px[k];
        const double ay = py[k];
        const double bx = into_river ? px[b] : static_cast<double>(b % g.w);
        const double by = into_river ? py[b] : static_cast<double>(b / g.w);
        const double ex = bx - ax;
        const double ey = by - ay;
        const double len = std::sqrt(ex * ex + ey * ey);
        if (!(len > 0.0)) {
            continue;
        }
        // Manning: v = R^(2/3) S^(1/2) / n, the hydraulic radius about the depth.
        const double slope = std::max((la - lb) / (len * cell), 1.0e-4);
        const double speed =
            std::clamp(dmath::cbrt(0.5 * (da + db) * 0.5 * (da + db)) * std::sqrt(slope) / s.manning, 0.1, 4.0);
        const double reach =
            (0.5 * std::max(wa, wb) + std::max(da, db) / s.bank_slope + std::max(s.bank_m, 1.0) / s.bank_slope) / cell +
            2.0;
        const auto x0 = static_cast<std::int64_t>(std::floor(std::min(ax, bx) - reach));
        const auto x1 = static_cast<std::int64_t>(std::ceil(std::max(ax, bx) + reach));
        const auto y0 = static_cast<std::int64_t>(std::floor(std::min(ay, by) - reach));
        const auto y1 = static_cast<std::int64_t>(std::ceil(std::max(ay, by) + reach));
        for (std::int64_t y = std::max<std::int64_t>(y0, 0); y <= std::min<std::int64_t>(y1, g.h - 1); ++y) {
            for (std::int64_t x = std::max<std::int64_t>(x0, 0); x <= std::min<std::int64_t>(x1, g.w - 1); ++x) {
                const auto [dist, t] = to_segment(static_cast<double>(x), static_cast<double>(y), ax, ay, bx, by);
                // At least a cell and a quarter each side: a channel narrower than the grid would be smoothed away by
                // the map's B-spline, its bed drawn above its water.
                const double half = std::max(0.5 * (wa + (wb - wa) * t), 1.25 * cell);
                const double edge = dist * cell - half;
                Near& n = near[static_cast<std::size_t>(y) * g.w + static_cast<std::size_t>(x)];
                if (edge < n.edge) {
                    n.edge = edge;
                    n.offset = dist * cell;
                    n.half = half;
                    n.depth = da + (db - da) * t;
                    n.level = la + (lb - la) * t;
                    n.fx = ex / len * speed;
                    n.fy = ey / len * speed;
                }
            }
        }
    }

    // Cut the channels and their banks; the water is where a channel's bed lies under its surface.
    out.flow_x.assign(g.n, 0.0f);
    out.flow_y.assign(g.n, 0.0f);
    for (std::size_t k = 0; k < g.n; ++k) {
        const Near& n = near[k];
        if (!(n.edge < std::numeric_limits<double>::infinity()) || out.kind[k] == HydrologyResult::outlet) {
            continue;
        }
        double target = 0.0;
        if (n.offset < n.half) {
            const double r = n.offset / n.half;
            target = n.level - n.depth * (1.0 - r * r);
        } else {
            target = n.level + (n.offset - n.half) * s.bank_slope;
        }
        z[k] = std::min(z[k], target);
        if (out.kind[k] == HydrologyResult::lake) {
            continue;  // the lake's own level stands
        }
        if (n.offset < n.half && z[k] < n.level) {
            if (out.kind[k] != HydrologyResult::river) {
                out.kind[k] = HydrologyResult::river;
                ++out.river_nodes;
            }
            level[k] = n.level;
            out.flow_x[k] = static_cast<float>(n.fx);
            out.flow_y[k] = static_cast<float>(n.fy);
        } else if (out.kind[k] == HydrologyResult::river && !(z[k] < level[k])) {
            out.kind[k] = HydrologyResult::dry;  // a river node whose channel passes beside it
            --out.river_nodes;
        } else if (out.kind[k] == HydrologyResult::river) {
            out.flow_x[k] = static_cast<float>(n.fx);
            out.flow_y[k] = static_cast<float>(n.fy);
        }
    }

    // ---- around the water: the nearest water node (two raster passes, each node taking a neighbor's source when it
    // is nearer), its level and flow.
    std::vector<std::int32_t> source(g.n, none);
    std::vector<double> dist2(g.n, std::numeric_limits<double>::infinity());
    for (std::size_t k = 0; k < g.n; ++k) {
        if (out.kind[k] == HydrologyResult::river || out.kind[k] == HydrologyResult::lake) {
            source[k] = static_cast<std::int32_t>(k);
            dist2[k] = 0.0;
        }
    }
    const auto relax = [&](std::size_t k, std::int64_t m) {
        if (m < 0) {
            return;
        }
        const std::int32_t src = source[static_cast<std::size_t>(m)];
        if (src == none) {
            return;
        }
        const double dx = static_cast<double>(k % g.w) - static_cast<double>(static_cast<std::size_t>(src) % g.w);
        const double dy = static_cast<double>(k / g.w) - static_cast<double>(static_cast<std::size_t>(src) / g.w);
        const double d2 = dx * dx + dy * dy;
        if (d2 < dist2[k]) {
            dist2[k] = d2;
            source[k] = src;
        }
    };
    for (int sweep = 0; sweep < 2; ++sweep) {
        for (std::size_t k = 0; k < g.n; ++k) {
            relax(k, g.neighbor(k, 1));  // -x
            relax(k, g.neighbor(k, 3));  // -y
            relax(k, g.neighbor(k, 5));  // -x -y
            relax(k, g.neighbor(k, 6));  // +x -y
        }
        for (std::size_t k = g.n; k-- > 0;) {
            relax(k, g.neighbor(k, 0));  // +x
            relax(k, g.neighbor(k, 2));  // +y
            relax(k, g.neighbor(k, 4));  // +x +y
            relax(k, g.neighbor(k, 7));  // -x +y
        }
    }
    out.ground.resize(g.n);
    out.level.resize(g.n);
    out.distance.resize(g.n);
    for (std::size_t k = 0; k < g.n; ++k) {
        out.ground[k] = static_cast<float>(z[k]);
        const std::int32_t src = source[k];
        const bool wet = out.kind[k] == HydrologyResult::river || out.kind[k] == HydrologyResult::lake;
        if (wet) {
            out.level[k] = static_cast<float>(level[k]);
            out.distance[k] = 0.0f;
            continue;
        }
        if (src == none) {
            out.level[k] = static_cast<float>(z[k] - s.dry_m);
            out.distance[k] = 1.0e9f;
            continue;
        }
        const auto u = static_cast<std::size_t>(src);
        // Near the water its level, never above the ground; farther than dry_reach_m from any, well under it.
        const double away = std::sqrt(dist2[k]) * cell;
        // A bank above the water: the water's level, under it (a surface drawn there meets the bank at the
        // shoreline). Ground below the nearest water (a hollow beside a river, a floodplain under a lake's level
        // beyond its dam): well under the ground, so no surface drawn there shows through it.
        const bool bank = level[u] <= z[k] - s.dry_m;
        out.level[k] = static_cast<float>(away < s.dry_reach_m && bank ? level[u] : z[k] - 5.0);
        out.distance[k] = static_cast<float>(std::sqrt(dist2[k]) * cell);
        out.flow_x[k] = out.flow_x[u];
        out.flow_y[k] = out.flow_y[u];
    }
    out.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return out;
}

std::uint64_t hydrology_hash(const HydrologyResult& r) {
    std::uint64_t h = hash_id("veach:hydrology");
    for (const std::vector<float>* v : {&r.ground, &r.level, &r.flow_x, &r.flow_y, &r.distance}) {
        h = hash(h, v->size());
        for (const float x : *v) {
            h = hash(h, std::bit_cast<std::uint32_t>(x));
        }
    }
    for (const std::uint8_t k : r.kind) {
        h = hash(h, k);
    }
    return h;
}

}  // namespace veach::procgen
