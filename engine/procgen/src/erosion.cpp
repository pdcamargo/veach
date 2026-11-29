// veach: canonical
// Erosion of a heightfield (erosion.hpp). Canonical (ADR 0043): double + - * / sqrt, a fixed order everywhere; the
// parallel steps read the previous state only and gather in a fixed neighbor order; the priority flood pops by
// (height, index), a strict total order, so every standard library pops the same sequence.

#include <veach/procgen/erosion.hpp>

#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <queue>
#include <utility>

namespace veach::procgen {

namespace {

// The eight neighbors in a fixed order, and each one's opposite.
constexpr std::array<int, 8> dx8{1, -1, 0, 0, 1, -1, 1, -1};
constexpr std::array<int, 8> dy8{0, 0, 1, -1, 1, -1, -1, 1};
constexpr std::array<int, 8> opposite{1, 0, 3, 2, 5, 4, 7, 6};
constexpr double sqrt2 = 1.4142135623730951;
/// What a filled depression rises by per node toward its spill point, so every node keeps a lower neighbor.
constexpr double flood_epsilon = 1.0e-4;
/// Held nodes: the grid's border ring (rivers leave through it; the first flood may cut it down) and fixed ones.
constexpr std::uint8_t border = 1;
constexpr std::uint8_t fixed = 2;

struct Solver {
    const ErosionSettings& s;
    JobSystem* jobs;
    std::uint32_t w, h;
    std::size_t n;
    std::array<std::ptrdiff_t, 8> offset{};
    std::array<double, 8> dist{};

    std::vector<double> z, sed, z2, sed2;
    std::vector<std::uint8_t> held;
    std::vector<std::uint32_t> rcv;
    std::vector<double> rdist;
    std::vector<std::uint32_t> order, donor_start, donors;
    std::vector<double> area;
    std::vector<double> shed;                          ///< weathering debris each node sends to its receiver
    std::vector<double> out;                           ///< collapse: 8 per node, what it sends each neighbor
    std::vector<std::uint64_t> keys, keys2;            ///< multiple flow: heights' ordered bits
    std::vector<std::uint32_t> by_height, by_height2;  ///< multiple flow: nodes lowest first

    std::vector<Stratum> strata;

    [[nodiscard]] const Stratum& layer(double at) const {
        const auto it = std::upper_bound(strata.begin(), strata.end(), at,
                                         [](double v, const Stratum& l) { return v < l.bottom_m; });
        return it == strata.begin() ? strata.front() : *(it - 1);
    }

    /// Rows [0, h) in fixed bands, in parallel when there are jobs.
    void rows(const char* label, const std::function<void(std::size_t, std::size_t)>& fn) const {
        if (jobs != nullptr) {
            jobs->parallel_for(label, h, 8, [&](std::size_t begin, std::size_t end) { fn(begin, end); });
        } else {
            fn(0, h);
        }
    }

    /// Priority flood with epsilon (Barnes, Lehman and Mulla 2014): from the held nodes inward in order of height,
    /// every node left in a depression rises to just above the node it was reached from; the rise is sediment. With
    /// `breach`, a depression whose way out leads down to a lower outlet is drained instead: the path it was reached
    /// along is cut down below it (Lindsay 2016's breaching), as a river cuts through a barrier.
    void flood(bool breach) {
        using Item = std::pair<double, std::uint32_t>;
        std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
        std::vector<std::uint32_t> pit;
        std::size_t pit_head = 0;
        std::vector<std::uint8_t> seen(n, 0);
        std::vector<std::uint32_t> parent;
        std::vector<std::uint32_t> root;
        if (breach) {
            parent.assign(n, 0);
            root.assign(n, 0);
        }
        for (std::size_t i = 0; i < n; ++i) {
            if (held[i] != 0) {
                seen[i] = 1;
                open.emplace(z[i], static_cast<std::uint32_t>(i));
                if (breach) {
                    parent[i] = static_cast<std::uint32_t>(i);
                    root[i] = static_cast<std::uint32_t>(i);
                }
            }
        }
        while (pit_head < pit.size() || !open.empty()) {
            std::uint32_t c = 0;
            if (pit_head < pit.size()) {
                c = pit[pit_head++];
            } else {
                c = open.top().second;
                open.pop();
            }
            const auto cx = static_cast<int>(c % w);
            const auto cy = static_cast<int>(c / w);
            for (std::size_t k = 0; k < 8; ++k) {
                const int x = cx + dx8[k];
                const int y = cy + dy8[k];
                if (x < 0 || y < 0 || x >= static_cast<int>(w) || y >= static_cast<int>(h)) {
                    continue;
                }
                const std::size_t m = static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x);
                if (seen[m] != 0) {
                    continue;
                }
                seen[m] = 1;
                const double floor = z[c] + flood_epsilon;
                if (breach) {
                    parent[m] = c;
                    root[m] = root[c];
                }
                // The grid's border is open (a river leaves the region and keeps cutting beyond it); held nodes inside
                // (the sea) are a fixed level.
                const bool open_out = breach && held[root[c]] == border;
                if (breach && z[m] <= floor && (open_out || z[root[c]] + flood_epsilon < z[m])) {
                    // Cut the way out down below m, step by step, never below a fixed outlet.
                    const double bottom =
                        open_out ? -std::numeric_limits<double>::infinity() : z[root[c]] + 0.5 * flood_epsilon;
                    double target = z[m] - flood_epsilon;
                    std::uint32_t q = c;
                    while ((held[q] == 0 || held[q] == border) && z[q] > target) {
                        sed[q] = std::max(sed[q] - (z[q] - target), 0.0);
                        z[q] = target;
                        if (held[q] == border) {
                            break;
                        }
                        target = std::max(target - flood_epsilon, bottom);
                        q = parent[q];
                    }
                    open.emplace(z[m], static_cast<std::uint32_t>(m));
                } else if (z[m] <= floor) {
                    sed[m] += floor - z[m];
                    z[m] = floor;
                    pit.push_back(static_cast<std::uint32_t>(m));
                } else {
                    open.emplace(z[m], static_cast<std::uint32_t>(m));
                }
            }
        }
    }

    /// Each free node's steepest lower neighbor (itself when none is lower).
    void receivers() {
        rows("erosion: receivers", [&](std::size_t j0, std::size_t j1) {
            for (std::size_t i = j0 * w; i < j1 * w; ++i) {
                rcv[i] = static_cast<std::uint32_t>(i);
                rdist[i] = s.cell_m;
                if (held[i] != 0) {
                    continue;
                }
                double best = 0.0;
                for (std::size_t k = 0; k < 8; ++k) {
                    const std::size_t m = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(i) + offset[k]);
                    const double slope = (z[i] - z[m]) / dist[k];
                    if (slope > best) {
                        best = slope;
                        rcv[i] = static_cast<std::uint32_t>(m);
                        rdist[i] = dist[k];
                    }
                }
            }
        });
    }

    /// The drainage tree: donors by receiver (in node order), then an order with every receiver before its donors.
    void tree() {
        std::fill(donor_start.begin(), donor_start.end(), 0u);
        for (std::size_t i = 0; i < n; ++i) {
            if (rcv[i] != i) {
                ++donor_start[rcv[i] + 1];
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            donor_start[i + 1] += donor_start[i];
        }
        std::vector<std::uint32_t> fill(donor_start.begin(), donor_start.end() - 1);
        for (std::size_t i = 0; i < n; ++i) {
            if (rcv[i] != i) {
                donors[fill[rcv[i]]++] = static_cast<std::uint32_t>(i);
            }
        }
        std::size_t count = 0;
        std::vector<std::uint32_t> todo;
        for (std::size_t b = 0; b < n; ++b) {
            if (rcv[b] != b) {
                continue;
            }
            todo.push_back(static_cast<std::uint32_t>(b));
            while (!todo.empty()) {
                const std::uint32_t c = todo.back();
                todo.pop_back();
                order[count++] = c;
                for (std::uint32_t d = donor_start[c]; d < donor_start[c + 1]; ++d) {
                    todo.push_back(donors[d]);
                }
            }
        }
    }

    /// Drainage area, from the tips of the tree down; with multiple_flow, from the highest node down, each sharing
    /// its water among its lower neighbors.
    void drainage() {
        const double cell_area = s.cell_m * s.cell_m;
        std::fill(area.begin(), area.end(), cell_area);
        if (s.multiple_flow) {
            spread();
            return;
        }
        for (std::size_t k = n; k-- > 0;) {
            const std::uint32_t i = order[k];
            if (rcv[i] != i) {
                area[rcv[i]] += area[i];
            }
        }
    }

    /// Nodes by height, lowest first (ties by index): an LSD radix sort of the heights' ordered bits, 16 at a time.
    void sort_by_height() {
        keys.resize(n);
        keys2.resize(n);
        by_height.resize(n);
        by_height2.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto bits = std::bit_cast<std::uint64_t>(z[i]);
            keys[i] = (bits >> 63) != 0 ? ~bits : bits | (std::uint64_t{1} << 63);
            by_height[i] = static_cast<std::uint32_t>(i);
        }
        std::vector<std::uint32_t> count(65537);
        for (int pass = 0; pass < 4; ++pass) {
            const int shift = 16 * pass;
            std::fill(count.begin(), count.end(), 0u);
            for (std::size_t i = 0; i < n; ++i) {
                ++count[((keys[i] >> shift) & 0xFFFFu) + 1];
            }
            for (std::size_t b = 0; b < 65536; ++b) {
                count[b + 1] += count[b];
            }
            for (std::size_t i = 0; i < n; ++i) {
                const std::uint32_t at = count[(keys[i] >> shift) & 0xFFFFu]++;
                keys2[at] = keys[i];
                by_height2[at] = by_height[i];
            }
            keys.swap(keys2);
            by_height.swap(by_height2);
        }
    }

    /// Multiple flow directions: from the highest node down, each free node's water goes to its lower neighbors in
    /// proportion to slope times contour length (half a cell across, 0.354 diagonally); a node with none (a flat a
    /// flood left) sends it to its receiver, which is always lower.
    void spread() {
        sort_by_height();
        constexpr std::array<double, 8> contour{0.5, 0.5, 0.5, 0.5, 0.354, 0.354, 0.354, 0.354};
        for (std::size_t k = n; k-- > 0;) {
            const std::uint32_t i = by_height[k];
            if (held[i] != 0 || rcv[i] == i) {
                continue;
            }
            std::array<double, 8> share{};
            double total = 0.0;
            for (std::size_t d = 0; d < 8; ++d) {
                const std::size_t m = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(i) + offset[d]);
                if (z[m] < z[i]) {
                    share[d] = (z[i] - z[m]) / dist[d] * contour[d];
                    total += share[d];
                }
            }
            if (!(total > 0.0)) {
                area[rcv[i]] += area[i];
                continue;
            }
            for (std::size_t d = 0; d < 8; ++d) {
                if (share[d] > 0.0) {
                    area[static_cast<std::size_t>(static_cast<std::ptrdiff_t>(i) + offset[d])] +=
                        area[i] * share[d] / total;
                }
            }
        }
    }

    /// Hillslope creep: each free node moves toward its neighbors across gentle slopes; what it gains is sediment,
    /// what it loses comes off its sediment first.
    void creep() {
        if (!(s.diffusion > 0.0)) {
            return;
        }
        rows("erosion: creep", [&](std::size_t j0, std::size_t j1) {
            for (std::size_t i = j0 * w; i < j1 * w; ++i) {
                if (held[i] != 0) {
                    z2[i] = z[i];
                    sed2[i] = sed[i];
                    continue;
                }
                double change = 0.0;
                for (std::size_t k = 0; k < 8; ++k) {
                    const std::size_t m = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(i) + offset[k]);
                    const double d = z[m] - z[i];
                    if (std::fabs(d) < s.diffusion_slope * dist[k]) {
                        change += (k < 4 ? 1.0 : 0.5) * d;
                    }
                }
                change *= s.diffusion;
                z2[i] = z[i] + change;
                sed2[i] = std::max(sed[i] + change, 0.0);
            }
        });
        z.swap(z2);
        sed.swap(sed2);
    }

    /// Stream power, implicit down the tree (receivers first): h' = (h + F h_r') / (1 + F), F = K sqrt(A) / L. Sediment
    /// goes first at its own erodibility, then the rock under it.
    void incise() {
        for (std::size_t k = 0; k < n; ++k) {
            const std::uint32_t i = order[k];
            const std::uint32_t r = rcv[i];
            if (held[i] != 0) {
                continue;
            }
            double zi = z[i] + s.uplift_m * (s.uplift.empty() ? 1.0 : static_cast<double>(s.uplift[i]));
            if (r == i) {
                z[i] = zi;
                continue;
            }
            const double zr = z[r];
            // Channels start where enough water gathers; above that, hillslopes (weathering, collapse) shape the
            // ground.
            const double q = area[i] < s.channel_area_m2 ? 0.0 : s.incision * std::sqrt(area[i]) / rdist[i];
            if (sed[i] > 0.0) {
                const double f = q * s.sediment_erodibility;
                const double cut = zi - (zi + f * zr) / (1.0 + f);
                if (cut <= sed[i]) {
                    sed[i] -= std::max(cut, 0.0);
                    z[i] = zi - cut;
                    continue;
                }
                zi -= sed[i];
                sed[i] = 0.0;
            }
            if (zi > zr) {
                const double f = q * layer(zi).erodibility;
                zi = (zi + f * zr) / (1.0 + f);
            }
            z[i] = zi;
        }
    }

    /// Weathering: steep rock wears back toward its receiver; the debris lands there as sediment.
    /// Fine debris leaves (sheetwash, wind): each node's sediment thins by sediment_decay per iteration, so talus that
    /// no river reaches does not bury the slope forever.
    void decay() {
        if (!(s.sediment_decay > 0.0)) {
            return;
        }
        rows("erosion: decay", [&](std::size_t j0, std::size_t j1) {
            for (std::size_t i = j0 * w; i < j1 * w; ++i) {
                if (held[i] == 0 && sed[i] > 0.0) {
                    const double gone = sed[i] * s.sediment_decay;
                    sed[i] -= gone;
                    z[i] -= gone;
                }
            }
        });
    }

    void weather() {
        if (!(s.weathering > 0.0)) {
            return;
        }
        rows("erosion: weathering", [&](std::size_t j0, std::size_t j1) {
            for (std::size_t i = j0 * w; i < j1 * w; ++i) {
                shed[i] = 0.0;
                if (held[i] != 0 || rcv[i] == i) {
                    continue;
                }
                const double drop = z[i] - z[rcv[i]];
                const double slope = drop / rdist[i];
                const double rate = s.weathering * layer(z[i] - sed[i]).weathering *
                                    std::max(slope - s.weathering_slope, 0.0) / (1.0 + sed[i] / s.shield_m);
                shed[i] = std::min(rate, std::min(0.25 * drop, 0.25 * s.cell_m));
            }
        });
        rows("erosion: weathering gather", [&](std::size_t j0, std::size_t j1) {
            for (std::size_t i = j0 * w; i < j1 * w; ++i) {
                if (held[i] != 0) {
                    continue;
                }
                double in = 0.0;
                for (std::uint32_t d = donor_start[i]; d < donor_start[i + 1]; ++d) {
                    in += shed[donors[d]];
                }
                z[i] = z[i] - shed[i] + in;
                sed[i] += in;
            }
        });
    }

    /// Collapse: what stands steeper than its material allows slides to the lower neighbors, in proportion to the
    /// excess, as sediment.
    void collapse() {
        rows("erosion: collapse", [&](std::size_t j0, std::size_t j1) {
            for (std::size_t i = j0 * w; i < j1 * w; ++i) {
                double* o = out.data() + i * 8;
                for (std::size_t k = 0; k < 8; ++k) {
                    o[k] = 0.0;
                }
                if (held[i] != 0) {
                    continue;
                }
                // Two materials: the rock top stands at its stratum's talus over the neighbors' ground; the loose
                // sediment on it at its angle of repose. Each slides by its own excess, so debris runs off a cliff
                // to pile at its foot instead of softening the face.
                const double rock = z[i] - sed[i];
                const double rock_stand = layer(rock).talus;
                std::array<double, 8> rock_excess{};
                std::array<double, 8> loose_excess{};
                double rock_total = 0.0, rock_most = 0.0, loose_total = 0.0, loose_most = 0.0;
                for (std::size_t k = 0; k < 8; ++k) {
                    const std::size_t m = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(i) + offset[k]);
                    const double r = rock - z[m] - rock_stand * dist[k];
                    if (r > 0.0) {
                        rock_excess[k] = r;
                        rock_total += r;
                        rock_most = std::max(rock_most, r);
                    }
                    const double l = z[i] - z[m] - s.sediment_talus * dist[k];
                    if (sed[i] > 0.0 && l > 0.0) {
                        loose_excess[k] = l;
                        loose_total += l;
                        loose_most = std::max(loose_most, l);
                    }
                }
                if (rock_total > 0.0) {
                    const double move = s.talus_rate * 0.5 * rock_most;
                    for (std::size_t k = 0; k < 8; ++k) {
                        o[k] += move * rock_excess[k] / rock_total;
                    }
                }
                if (loose_total > 0.0) {
                    const double move = std::min(s.talus_rate * 0.5 * loose_most, sed[i]);
                    for (std::size_t k = 0; k < 8; ++k) {
                        o[k] += move * loose_excess[k] / loose_total;
                    }
                }
            }
        });
        rows("erosion: collapse gather", [&](std::size_t j0, std::size_t j1) {
            for (std::size_t i = j0 * w; i < j1 * w; ++i) {
                if (held[i] != 0) {
                    z2[i] = z[i];
                    sed2[i] = sed[i];
                    continue;
                }
                const double* o = out.data() + i * 8;
                double sent = 0.0;
                double in = 0.0;
                for (std::size_t k = 0; k < 8; ++k) {
                    sent += o[k];
                    const std::size_t m = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(i) + offset[k]);
                    in += out[m * 8 + static_cast<std::size_t>(opposite[k])];
                }
                z2[i] = z[i] - sent + in;
                sed2[i] = std::max(sed[i] - sent, 0.0) + in;
            }
        });
        z.swap(z2);
        sed.swap(sed2);
    }
};

}  // namespace

Result<ErosionResult> erode(std::span<const float> height, const ErosionSettings& s, JobSystem* jobs) {
    const auto fail = [](std::string message, std::string hint = {}) {
        return make_error(ErrorCode::procgen_erosion_invalid, std::format("erosion: {}", message), std::move(hint));
    };
    if (s.width < 5 || s.height < 5 || height.size() != std::size_t{s.width} * s.height) {
        return fail(std::format("{} heights for a {} x {} grid", height.size(), s.width, s.height),
                    "at least 5 x 5 nodes, width * height heights, row-major");
    }
    const std::size_t n = height.size();
    if (!(s.cell_m > 0.0) || !(s.incision >= 0.0) || !(s.weathering >= 0.0) || !(s.talus_rate >= 0.0) ||
        s.talus_rate > 1.0 || !(s.sediment_talus > 0.0) || !(s.sediment_erodibility >= 0.0) || !(s.shield_m > 0.0) ||
        s.flood_every == 0 || s.drainage_every == 0 || !(s.diffusion >= 0.0 && s.diffusion <= 0.15) ||
        !(s.diffusion_slope > 0.0)) {
        return fail("a setting is out of range",
                    "cell_m, sediment_talus, shield_m and diffusion_slope positive; incision, weathering and "
                    "sediment_erodibility at least 0; talus_rate 0 to 1; diffusion 0 to 0.15; flood_every and "
                    "drainage_every at least 1");
    }
    if ((!s.uplift.empty() && s.uplift.size() != n) || (!s.held.empty() && s.held.size() != n)) {
        return fail("uplift and held must be empty or hold one value per node");
    }
    for (std::size_t k = 1; k < s.strata.size(); ++k) {
        if (!(s.strata[k - 1].bottom_m < s.strata[k].bottom_m)) {
            return fail("the strata must be sorted by bottom_m, each above the one before");
        }
    }
    for (const Stratum& l : s.strata) {
        if (!(l.erodibility >= 0.0) || !(l.weathering >= 0.0) || !(l.talus > 0.0)) {
            return fail("a stratum's erodibility and weathering must be at least 0 and its talus positive");
        }
    }
    for (const float v : height) {
        if (!std::isfinite(v)) {
            return fail("a height is not finite");
        }
    }
    const auto start = std::chrono::steady_clock::now();

    Solver solver{.s = s, .jobs = jobs, .w = s.width, .h = s.height, .n = n};
    Solver& m = solver;
    for (std::size_t k = 0; k < 8; ++k) {
        m.offset[k] = static_cast<std::ptrdiff_t>(dy8[k]) * static_cast<std::ptrdiff_t>(m.w) + dx8[k];
        m.dist[k] = (k < 4 ? 1.0 : sqrt2) * s.cell_m;
    }
    m.strata = s.strata.empty() ? std::vector<Stratum>{Stratum{}} : s.strata;
    m.z.assign(height.begin(), height.end());
    m.sed.assign(n, 0.0);
    m.z2.assign(n, 0.0);
    m.sed2.assign(n, 0.0);
    m.held.assign(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t x = i % m.w;
        const std::size_t y = i / m.w;
        const bool ring = x == 0 || y == 0 || x + 1 == m.w || y + 1 == m.h;
        m.held[i] = ring ? border : (!s.held.empty() && s.held[i] != 0) || m.z[i] <= s.base_level_m ? fixed : 0;
    }
    if (s.roughness_m > 0.0) {
        // A little canonical noise breaks the grid's symmetry, so channels branch instead of running in parallel
        // along the eight directions.
        for (std::size_t i = 0; i < n; ++i) {
            if (m.held[i] != 0) {
                continue;
            }
            const std::uint64_t r = hash(s.seed, static_cast<std::uint64_t>(i));
            m.z[i] += s.roughness_m * (static_cast<double>(r >> 11) * (1.0 / 9007199254740992.0) - 0.5);
        }
    }
    m.rcv.assign(n, 0);
    m.rdist.assign(n, s.cell_m);
    m.order.assign(n, 0);
    m.donor_start.assign(n + 1, 0);
    m.donors.assign(n, 0);
    m.area.assign(n, 0.0);
    m.shed.assign(n, 0.0);
    m.out.assign(n * 8, 0.0);

    // Wall-clock time per process, for reports only (never part of the result's bits).
    std::array<double, 5> phase{};
    auto mark = std::chrono::steady_clock::now();
    const auto lap = [&](std::size_t k) {
        const auto now = std::chrono::steady_clock::now();
        phase[k] += std::chrono::duration<double, std::milli>(now - mark).count();
        mark = now;
    };
    for (std::uint32_t it = 0; it < s.iterations; ++it) {
        const bool flooded = it % s.flood_every == 0;
        if (flooded) {
            m.flood(s.breach);
        }
        lap(0);
        if (flooded || it % s.drainage_every == 0) {
            m.receivers();
            m.tree();
            m.drainage();
        }
        lap(1);
        m.incise();
        lap(2);
        m.weather();
        m.decay();
        m.creep();
        lap(3);
        for (std::uint32_t t = 0; t < s.talus_steps; ++t) {
            m.collapse();
        }
        lap(4);
    }
    // The final drainage on the final ground.
    m.flood(false);
    m.receivers();
    m.tree();
    m.drainage();

    ErosionResult r;
    r.height.resize(n);
    r.sediment.resize(n);
    r.area.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        r.height[i] = static_cast<float>(m.z[i]);
        r.sediment[i] = static_cast<float>(m.sed[i]);
        r.area[i] = static_cast<float>(m.area[i]);
    }
    r.phase_ms = phase;
    r.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return r;
}

std::uint64_t erosion_hash(const ErosionResult& r) {
    std::uint64_t h = hash_id("veach:erosion");
    for (const std::vector<float>* v : {&r.height, &r.sediment, &r.area}) {
        h = hash(h, v->size());
        for (const float x : *v) {
            h = hash(h, std::bit_cast<std::uint32_t>(x));
        }
    }
    return h;
}

}  // namespace veach::procgen
