// veach: canonical
// Field maps (field_map.hpp): gnomonic charts, B-spline samples and box ranges from a min/max pyramid. Canonical:
// + - * / sqrt and floor in double, in a fixed order (ADR 0043).

#include <veach/procgen/field_map.hpp>

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <fstream>
#include <iterator>

namespace veach::procgen {

namespace {

using Vec = std::array<double, 3>;

double dot(const Vec& a, const Vec& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Vec cross(const Vec& a, const Vec& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Vec normalized(const Vec& v) {
    const double len = std::sqrt(dot(v, v));
    return {v[0] / len, v[1] / len, v[2] / len};
}

/// Below this cosine from the center a direction is past every grid node (max_angle_ is at most acos(0.2)).
constexpr double min_cos = 0.1;

/// The uniform cubic B-spline's four weights at t in [0, 1].
std::array<double, 4> bspline(double t) {
    const double s = 1.0 - t;
    const double t2 = t * t;
    const double t3 = t2 * t;
    return {s * s * s / 6.0, (3.0 * t3 - 6.0 * t2 + 4.0) / 6.0, (-3.0 * t3 + 3.0 * t2 + 3.0 * t + 1.0) / 6.0, t3 / 6.0};
}

}  // namespace

MapChart MapChart::around(const std::array<double, 3>& d, double cell, std::uint32_t width, std::uint32_t height) {
    const Vec c = normalized(d);
    Vec east = cross({0.0, 1.0, 0.0}, c);
    if (dot(east, east) < 1.0e-12) {
        east = {1.0, 0.0, 0.0};
    }
    east = normalized(east);
    const Vec north = cross(c, east);
    return {.center = c, .east = east, .north = north, .cell = cell, .width = width, .height = height};
}

std::array<double, 3> MapChart::node_direction(double i, double j) const {
    const double x = (i - 0.5 * static_cast<double>(width - 1)) * cell;
    const double y = (j - 0.5 * static_cast<double>(height - 1)) * cell;
    return normalized({center[0] + x * east[0] + y * north[0], center[1] + x * east[1] + y * north[1],
                       center[2] + x * east[2] + y * north[2]});
}

Result<std::shared_ptr<const FieldMap>> FieldMap::make(MapChart chart, std::vector<Channel> channels) {
    const auto fail = [](std::string message, std::string hint = {}) {
        return make_error(ErrorCode::procgen_map_invalid, std::format("field map: {}", message), std::move(hint));
    };
    const auto unit = [](const Vec& v) {
        return std::fabs(dot(v, v) - 1.0) < 1.0e-9;
    };
    if (chart.width < 5 || chart.height < 5 || !(chart.cell > 0.0) || !unit(chart.center) || !unit(chart.east) ||
        !unit(chart.north) || std::fabs(dot(chart.center, chart.east)) > 1.0e-9 ||
        std::fabs(dot(chart.center, chart.north)) > 1.0e-9 || std::fabs(dot(chart.east, chart.north)) > 1.0e-9) {
        return fail(
            std::format("the chart is degenerate ({} x {} nodes, cell {})", chart.width, chart.height, chart.cell),
            "at least 5 x 5 nodes, a positive cell, and orthonormal center, east and north (MapChart::around)");
    }
    const double half_x = 0.5 * static_cast<double>(chart.width - 1) * chart.cell;
    const double half_y = 0.5 * static_cast<double>(chart.height - 1) * chart.cell;
    const double corner = std::sqrt(half_x * half_x + half_y * half_y);
    if (corner > 4.0) {
        return fail(std::format("the chart reaches {:.2f} tangent units from its center", corner),
                    "a map covers a patch of the sphere well under a hemisphere (corners within 75 degrees)");
    }
    if (channels.empty()) {
        return fail("no channels");
    }
    const std::size_t w = chart.width;
    const std::size_t h = chart.height;
    for (const Channel& c : channels) {
        if (c.values.size() != w * h) {
            return fail(
                std::format("channel '{}' has {} values; the chart has {} x {} nodes", c.name, c.values.size(), w, h));
        }
        for (const float v : c.values) {
            if (!std::isfinite(v)) {
                return fail(std::format("channel '{}' holds a value that is not finite", c.name));
            }
        }
        for (std::size_t j = 0; j < h; ++j) {
            for (std::size_t i = 0; i < w; ++i) {
                const bool ring = i < 2 || j < 2 || i + 2 >= w || j + 2 >= h;
                if (ring && c.values[j * w + i] != c.outside) {
                    return fail(
                        std::format("channel '{}' is {} at node ({}, {}) of its border; its outside value is {}",
                                    c.name, c.values[j * w + i], i, j, c.outside),
                        "the outer two rings of nodes must hold the outside value, so the map fades into the "
                        "program around it; taper the data there");
                }
            }
        }
    }

    auto map = std::make_shared<FieldMap>();
    map->max_angle_ = dmath::atan(corner);
    // The gnomonic projection stretches by at most 1 / cos^2 of the angle from the center (radially), and the
    // clamped coordinates stop changing past the grid.
    const double cos_max = dmath::cos(map->max_angle_);
    const double stretch = 1.0 / (cos_max * cos_max);
    std::uint64_t id =
        veach::hash(hash_id("veach:field_map"), chart.width, chart.height, std::bit_cast<std::uint64_t>(chart.cell));
    for (const double v : {chart.center[0], chart.center[1], chart.center[2], chart.east[0], chart.east[1],
                           chart.east[2], chart.north[0], chart.north[1], chart.north[2]}) {
        id = veach::hash(id, std::bit_cast<std::uint64_t>(v));
    }
    for (const Channel& c : channels) {
        id = veach::hash(id, hash_id(c.name), std::bit_cast<std::uint32_t>(c.outside));
        for (const float v : c.values) {
            id = veach::hash(id, std::bit_cast<std::uint32_t>(v));
        }
        // A B-spline's derivative along an axis is a quadratic B-spline of the nodes' differences: at most the
        // largest difference per cell. Both axes: sqrt(2) times it.
        double diff = 0.0;
        for (std::size_t j = 0; j < h; ++j) {
            for (std::size_t i = 0; i < w; ++i) {
                const double v = c.values[j * w + i];
                if (i + 1 < w) {
                    diff = std::max(diff, std::fabs(static_cast<double>(c.values[j * w + i + 1]) - v));
                }
                if (j + 1 < h) {
                    diff = std::max(diff, std::fabs(static_cast<double>(c.values[(j + 1) * w + i]) - v));
                }
            }
        }
        map->lipschitz_.push_back(1.4142135623730951 * diff / chart.cell * stretch * (1.0 + 1.0e-9));

        // The pyramid: level 0 the nodes, each level above min and max over 2 x 2 blocks of the one below.
        std::vector<Level> levels;
        levels.push_back({static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), c.values, c.values});
        while (levels.back().w > 1 || levels.back().h > 1) {
            const Level& below = levels.back();
            Level up;
            up.w = (below.w + 1) / 2;
            up.h = (below.h + 1) / 2;
            up.lo.resize(std::size_t{up.w} * up.h);
            up.hi.resize(std::size_t{up.w} * up.h);
            for (std::uint32_t j = 0; j < up.h; ++j) {
                for (std::uint32_t i = 0; i < up.w; ++i) {
                    float lo = below.lo[std::size_t{2 * j} * below.w + 2 * i];
                    float hi = below.hi[std::size_t{2 * j} * below.w + 2 * i];
                    for (std::uint32_t dj = 0; dj < 2; ++dj) {
                        for (std::uint32_t di = 0; di < 2; ++di) {
                            const std::uint32_t bi = std::min(2 * i + di, below.w - 1);
                            const std::uint32_t bj = std::min(2 * j + dj, below.h - 1);
                            lo = std::min(lo, below.lo[std::size_t{bj} * below.w + bi]);
                            hi = std::max(hi, below.hi[std::size_t{bj} * below.w + bi]);
                        }
                    }
                    up.lo[std::size_t{j} * up.w + i] = lo;
                    up.hi[std::size_t{j} * up.w + i] = hi;
                }
            }
            levels.push_back(std::move(up));
        }
        map->pyramid_.push_back(std::move(levels));
    }
    map->hash_ = id;
    map->chart_ = chart;
    map->channels_ = std::move(channels);
    return std::shared_ptr<const FieldMap>(std::move(map));
}

std::ptrdiff_t FieldMap::find(std::string_view name) const {
    for (std::size_t c = 0; c < channels_.size(); ++c) {
        if (channels_[c].name == name) {
            return static_cast<std::ptrdiff_t>(c);
        }
    }
    return -1;
}

double FieldMap::sample(std::size_t channel, const std::array<double, 3>& d) const {
    const Channel& c = channels_[channel];
    const MapChart& m = chart_;
    const double dc = dot(d, m.center);
    if (!(dc > min_cos)) {
        return c.outside;
    }
    const double last_x = static_cast<double>(m.width - 1);
    const double last_y = static_cast<double>(m.height - 1);
    const double gx = std::min(std::max(dot(d, m.east) / dc / m.cell + 0.5 * last_x, 0.0), last_x);
    const double gy = std::min(std::max(dot(d, m.north) / dc / m.cell + 0.5 * last_y, 0.0), last_y);
    // The cell [ix, ix + 1] holding g (the last node's cell is the one before it, at t = 1).
    const double fx = std::min(std::floor(gx), last_x - 1.0);
    const double fy = std::min(std::floor(gy), last_y - 1.0);
    const std::array<double, 4> wx = bspline(gx - fx);
    const std::array<double, 4> wy = bspline(gy - fy);
    const auto ix = static_cast<std::int64_t>(fx);
    const auto iy = static_cast<std::int64_t>(fy);
    const std::int64_t w = m.width;
    const std::int64_t h = m.height;
    const float* v = c.values.data();
    // ref + sum w (node - ref): exactly ref where the 16 nodes are equal, so a flat patch folds to a constant.
    const double ref = v[iy * w + ix];
    double sum = 0.0;
    for (std::int64_t b = 0; b < 4; ++b) {
        const std::int64_t row = std::min(std::max(iy - 1 + b, std::int64_t{0}), h - 1) * w;
        double line = 0.0;
        for (std::int64_t a = 0; a < 4; ++a) {
            const std::int64_t col = std::min(std::max(ix - 1 + a, std::int64_t{0}), w - 1);
            line += wx[static_cast<std::size_t>(a)] * (static_cast<double>(v[row + col]) - ref);
        }
        sum += wy[static_cast<std::size_t>(b)] * line;
    }
    return ref + sum;
}

std::array<double, 2> FieldMap::bounds(std::size_t channel) const {
    const Level& top = pyramid_[channel].back();
    return {top.lo[0], top.hi[0]};
}

std::array<double, 2> FieldMap::range(std::size_t channel, const std::array<double, 3>& d, double angle) const {
    const Channel& c = channels_[channel];
    const MapChart& m = chart_;
    const double outside = c.outside;
    const double dc = std::min(std::max(dot(d, m.center), -1.0), 1.0);
    const double alpha = dmath::acos(dc);
    if (alpha - angle > max_angle_ + 1.0e-9) {
        return {outside, outside};  // the whole box is past the grid
    }
    if (!(alpha + angle < 1.2) || !(dc > min_cos)) {
        return bounds(channel);
    }
    // The footprint in node coordinates: the projection stretches by at most 1 / cos^2 of the largest angle in the
    // box (capped at the grid's), plus the B-spline's reach of two nodes.
    const double far = std::min(alpha + angle, max_angle_);
    const double cf = dmath::cos(far);
    const double reach = angle / (cf * cf) / m.cell * (1.0 + 1.0e-9) + 1.0e-9;
    const double last_x = static_cast<double>(m.width - 1);
    const double last_y = static_cast<double>(m.height - 1);
    const double gx = dot(d, m.east) / dc / m.cell + 0.5 * last_x;
    const double gy = dot(d, m.north) / dc / m.cell + 0.5 * last_y;
    const auto clamp_node = [](double g, double last) {
        return static_cast<std::int64_t>(std::min(std::max(g, 0.0), last));
    };
    const std::int64_t i0 = clamp_node(std::floor(gx - reach) - 2.0, last_x);
    const std::int64_t i1 = clamp_node(std::floor(gx + reach) + 2.0, last_x);
    const std::int64_t j0 = clamp_node(std::floor(gy - reach) - 2.0, last_y);
    const std::int64_t j1 = clamp_node(std::floor(gy + reach) + 2.0, last_y);
    // The smallest pyramid level where the footprint spans at most 3 blocks a side.
    const std::vector<Level>& levels = pyramid_[channel];
    std::size_t level = 0;
    while (level + 1 < levels.size() && std::max(i1 - i0, j1 - j0) >= (std::int64_t{2} << level)) {
        ++level;
    }
    const Level& l = levels[level];
    double lo = outside;
    double hi = outside;
    bool first = true;
    for (std::int64_t bj = j0 >> level; bj <= j1 >> level; ++bj) {
        for (std::int64_t bi = i0 >> level; bi <= i1 >> level; ++bi) {
            const std::size_t k = static_cast<std::size_t>(bj) * l.w + static_cast<std::size_t>(bi);
            lo = first ? l.lo[k] : std::min(lo, static_cast<double>(l.lo[k]));
            hi = first ? l.hi[k] : std::max(hi, static_cast<double>(l.hi[k]));
            first = false;
        }
    }
    if (alpha + angle > max_angle_) {
        lo = std::min(lo, outside);  // part of the box is past the grid
        hi = std::max(hi, outside);
    }
    return {lo, hi};
}

// ---- the cache file -------------------------------------------------------------------------------------------------

namespace {

constexpr std::array<char, 8> map_magic{'V', 'E', 'A', 'C', 'H', 'M', 'A', 'P'};
constexpr std::uint32_t map_format = 1;

template <class T>
void put(std::string& out, T v) {
    const auto bytes = std::bit_cast<std::array<char, sizeof(T)>>(v);
    out.append(bytes.begin(), bytes.end());
}

struct Reader {
    const std::string& in;
    std::size_t at = 0;
    bool ok = true;
    template <class T>
    T get() {
        std::array<char, sizeof(T)> bytes{};
        if (at + sizeof(T) > in.size()) {
            ok = false;
            return T{};
        }
        std::copy_n(in.begin() + static_cast<std::ptrdiff_t>(at), sizeof(T), bytes.begin());
        at += sizeof(T);
        return std::bit_cast<T>(bytes);
    }
};

}  // namespace

Result<> save_field_map(const FieldMap& map, const std::filesystem::path& path) {
    const MapChart& c = map.chart();
    std::string out(map_magic.begin(), map_magic.end());
    put(out, map_format);
    put(out, static_cast<std::uint32_t>(map.channel_count()));
    put(out, c.width);
    put(out, c.height);
    put(out, c.cell);
    for (const std::array<double, 3>* v : {&c.center, &c.east, &c.north}) {
        for (const double x : *v) {
            put(out, x);
        }
    }
    for (std::size_t k = 0; k < map.channel_count(); ++k) {
        const FieldMap::Channel& ch = map.channel(k);
        put(out, static_cast<std::uint32_t>(ch.name.size()));
        out += ch.name;
        put(out, ch.outside);
        for (const float v : ch.values) {
            put(out, v);
        }
    }
    put(out, map.hash());
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::filesystem::path temp = path;
    temp += ".tmp";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        file.write(out.data(), static_cast<std::streamsize>(out.size()));
        if (!file) {
            return make_error(ErrorCode::io_failed, std::format("field map: could not write {}", temp.generic_string()),
                              "check the cache directory exists and is writable");
        }
    }
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        return make_error(ErrorCode::io_failed,
                          std::format("field map: could not rename {} to {}: {}", temp.generic_string(),
                                      path.generic_string(), ec.message()));
    }
    return {};
}

Result<std::shared_ptr<const FieldMap>> load_field_map(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return make_error(ErrorCode::io_failed, std::format("field map: no file {}", path.generic_string()));
    }
    const std::string in((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto invalid = [&](std::string_view what) {
        return make_error(ErrorCode::procgen_map_invalid,
                          std::format("field map: {} is {}", path.generic_string(), what),
                          "delete the file: the map is generated again, the same bits as before");
    };
    if (in.size() < map_magic.size() || !std::equal(map_magic.begin(), map_magic.end(), in.begin())) {
        return invalid("not a field map");
    }
    Reader r{in, map_magic.size()};
    if (r.get<std::uint32_t>() != map_format) {
        return invalid("from another format version");
    }
    const auto channels = r.get<std::uint32_t>();
    MapChart chart;
    chart.width = r.get<std::uint32_t>();
    chart.height = r.get<std::uint32_t>();
    chart.cell = r.get<double>();
    for (std::array<double, 3>* v : {&chart.center, &chart.east, &chart.north}) {
        for (double& x : *v) {
            x = r.get<double>();
        }
    }
    const std::size_t count = std::size_t{chart.width} * chart.height;
    if (!r.ok || channels > 64 || count > (std::size_t{1} << 26)) {
        return invalid("truncated or corrupt");
    }
    std::vector<FieldMap::Channel> list(channels);
    for (FieldMap::Channel& ch : list) {
        const auto length = r.get<std::uint32_t>();
        if (!r.ok || length > 256 || r.at + length > in.size()) {
            return invalid("truncated");
        }
        ch.name = in.substr(r.at, length);
        r.at += length;
        ch.outside = r.get<float>();
        if (!r.ok || r.at + count * sizeof(float) > in.size()) {
            return invalid("truncated");
        }
        ch.values.resize(count);
        for (float& v : ch.values) {
            v = r.get<float>();
        }
    }
    const auto stored = r.get<std::uint64_t>();
    if (!r.ok || r.at != in.size()) {
        return invalid("truncated or longer than its header says");
    }
    auto map = FieldMap::make(chart, std::move(list));
    if (!map) {
        return std::unexpected(map.error());
    }
    if ((*map)->hash() != stored) {
        return invalid("corrupt (its hash does not match)");
    }
    return map;
}

}  // namespace veach::procgen
