// veach: canonical
// Bounds of a field program's outputs over the lattice domain (field_graph.hpp, lattice_bounds). Interval arithmetic
// over the op list, in double, with each op's Lipschitz constant and a bound on the interpreter's float rounding.
// Canonical: + - * / and fabs only, in a fixed order, so every machine skips the same chunks.

#include <veach/procgen/field_graph.hpp>

#include <veach/core/hash.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

namespace veach::procgen {

namespace {

/// |noise| <= 2: each corner's value g . (d - corner) has two ±1 gradient components on offsets in [-1, 1], and the
/// trilinear blend (fade weights in [0, 1]) never leaves the corners' range.
constexpr double noise_bound = 2.0;
/// |d noise / dq_axis| <= 1 + 1.875 * 4: the blended gradients (|g_axis| <= 1) plus the fade's slope (at most
/// 30 / 16) times the difference of two corner values (at most 4). Times sqrt(3) for the gradient's length.
constexpr double noise_lipschitz = 8.5 * 1.7320508075688772;
/// One float rounding, relative, with slack for the handful of operations inside each op.
constexpr double float_eps = 1.0 / 16777216.0;
/// The noise's own rounding per unit amplitude: the fraction rounded to float (2^-24 per axis, times the gradient
/// bound) and about thirty float operations on values below 4. Generous on purpose.
constexpr double noise_error = 1.0e-5;
/// A sphere position (p R / |p|) moves at most R / |p| per meter of p: 1.25 wherever |p| >= 0.8 R. Deeper the
/// slope bound does not hold, but terrain there is rock by far more than any output's range (as for veach:axis@1).
constexpr double sphere_stretch = 1.25;

/// An interval, a slope term and the rounding bound. `lipschitz` is the Lipschitz constant in Lipschitz mode and the
/// largest change within the radius in variation mode: the ops combine both the same way.
struct Value {
    double lo = 0.0, hi = 0.0, lipschitz = 0.0, error = 0.0;
    [[nodiscard]] double magnitude() const { return std::max(std::fabs(lo), std::fabs(hi)); }
};

float as_float(std::uint32_t bits) {
    return std::bit_cast<float>(bits);
}
double as_double(const std::uint32_t* words) {
    return std::bit_cast<double>(std::uint64_t{words[0]} | (std::uint64_t{words[1]} << 32));
}

/// The product of two intervals.
Value product(const Value& a, const Value& b) {
    const double p[4] = {a.lo * b.lo, a.lo * b.hi, a.hi * b.lo, a.hi * b.hi};
    Value out;
    out.lo = std::min(std::min(p[0], p[1]), std::min(p[2], p[3]));
    out.hi = std::max(std::max(p[0], p[1]), std::max(p[2], p[3]));
    out.lipschitz = a.magnitude() * b.lipschitz + b.magnitude() * a.lipschitz;
    out.error = a.magnitude() * b.error + b.magnitude() * a.error + a.error * b.error;
    return out;
}

/// Adds the rounding of the op's own result.
Value rounded(Value v) {
    v.error += 4.0 * float_eps * v.magnitude();
    return v;
}

/// radius < 0: Lipschitz mode. Otherwise each octave changes by at most the smaller of its slope times the radius
/// and its whole range (4 per unit amplitude).
Value fbm(const std::uint32_t* payload, double radius, double stretch) {
    const std::uint32_t octaves = payload[0];
    const double gain = as_float(payload[3]);
    double amplitude = as_float(payload[4]);
    const std::uint32_t* lattice_f = payload + 5 + octaves;
    double sum = 0.0, lipschitz = 0.0;
    for (std::uint32_t o = 0; o < octaves; ++o) {
        const double a = std::fabs(amplitude) * (1.0 + 1.0e-6);  // the kernel steps the amplitude in float
        sum += a;
        const double slope = a * noise_lipschitz * stretch * std::fabs(as_double(lattice_f + 2 * o));
        lipschitz += radius < 0.0 ? slope : std::min(slope * radius, 2.0 * noise_bound * a);
        amplitude *= gain;
    }
    Value v{-noise_bound * sum, noise_bound * sum, lipschitz, sum * noise_error};
    // The running sum rounds once per octave.
    v.error += static_cast<double>(octaves) * float_eps * v.magnitude();
    return v;
}

/// Every op in order: Lipschitz mode (radius < 0) or variation mode. `per_op` receives each op's result.
std::vector<Value> pass(const FieldProgram& program, double radius, std::vector<Value>* per_op = nullptr) {
    std::vector<Value> reg(max_registers);
    const std::uint32_t* w = program.words.data();
    const std::size_t end = program.words.size();
    for (std::size_t pc = 0; pc < end; pc += op_header_words + w[pc + 5]) {
        const auto op = static_cast<Op>(w[pc]);
        const Value& a = reg[w[pc + 2]];
        const Value& b = reg[w[pc + 3]];
        const Value& c = reg[w[pc + 4]];
        const std::uint32_t* payload = w + pc + op_header_words;
        Value out;
        switch (op) {
            case Op::fbm: out = fbm(payload, radius, w[pc + 2] == 1 ? sphere_stretch : 1.0); break;
            case Op::ridge: {
                // (offset - |a|)^2, with r = offset - |a| in [offset - max|a|, offset - min|a|].
                const double offset = as_float(payload[0]);
                const double abs_lo = a.lo <= 0.0 && a.hi >= 0.0 ? 0.0 : std::min(std::fabs(a.lo), std::fabs(a.hi));
                const Value r{offset - a.magnitude(), offset - abs_lo, a.lipschitz, a.error};
                const double rmax = r.magnitude();
                out.lo = r.lo <= 0.0 && r.hi >= 0.0 ? 0.0 : std::min(r.lo * r.lo, r.hi * r.hi);
                out.hi = rmax * rmax;
                out.lipschitz = 2.0 * rmax * r.lipschitz;
                out.error = 2.0 * rmax * r.error + r.error * r.error;
                break;
            }
            case Op::remap: {
                const double m = as_float(payload[0]);
                const double k = as_float(payload[1]);
                out.lo = std::min(a.lo * m, a.hi * m) + k;
                out.hi = std::max(a.lo * m, a.hi * m) + k;
                out.lipschitz = std::fabs(m) * a.lipschitz;
                out.error = std::fabs(m) * a.error;
                break;
            }
            case Op::clamp: {
                const double lo = as_float(payload[0]);
                const double hi = as_float(payload[1]);
                out.lo = std::min(std::max(a.lo, lo), hi);
                out.hi = std::min(std::max(a.hi, lo), hi);
                out.lipschitz = out.lo == out.hi ? 0.0 : a.lipschitz;
                out.error = a.error;
                break;
            }
            case Op::blend: {
                // a + c (b - a)
                const Value diff{b.lo - a.hi, b.hi - a.lo, a.lipschitz + b.lipschitz, a.error + b.error};
                const Value t = product(c, diff);
                out = {a.lo + t.lo, a.hi + t.hi, a.lipschitz + t.lipschitz, a.error + t.error};
                break;
            }
            case Op::add: out = {a.lo + b.lo, a.hi + b.hi, a.lipschitz + b.lipschitz, a.error + b.error}; break;
            case Op::mul: out = product(a, b); break;
            case Op::axis: {
                // A direction's component, in [-1, 1]; its slope is 1 / |p|, at most 2 / R wherever |p| >= R / 2.
                // Deeper (near a body's center) the slope bound does not hold, but terrain there is all rock by
                // far more than any output's range, and variations never exceed the range.
                const double body_radius = as_double(payload + 1);
                const double slope = body_radius > 0.0 ? 2.0 / body_radius : 1.0e30;
                out = {-1.0, 1.0, radius < 0.0 ? slope : slope * radius, 4.0 * float_eps};
                break;
            }
            case Op::window: {
                const double inv_lo = payload[4] != 0 ? as_float(payload[1]) : 0.0;
                const double inv_hi = payload[5] != 0 ? as_float(payload[3]) : 0.0;
                const double slope = 1.5 * std::max(inv_lo, inv_hi);  // smoothstep's steepest is 1.5 / width
                out = {0.0, 1.0, slope * a.lipschitz, slope * a.error + 8.0 * float_eps};
                break;
            }
            case Op::terrace: {
                const double steps = as_float(payload[0]);
                const double sharpness = as_float(payload[2]);
                const double slope = 1.5 * sharpness;  // the riser's steepest, per unit of a
                // Nondecreasing: from the floor of the step at lo to the top of the step at hi.
                out = {std::floor(a.lo * steps) / steps, std::ceil(a.hi * steps) / steps, slope * a.lipschitz,
                       slope * a.error};
                break;
            }
            case Op::min:
                out = {std::min(a.lo, b.lo), std::min(a.hi, b.hi), std::max(a.lipschitz, b.lipschitz),
                       std::max(a.error, b.error)};
                break;
            case Op::max:
                out = {std::max(a.lo, b.lo), std::max(a.hi, b.hi), std::max(a.lipschitz, b.lipschitz),
                       std::max(a.error, b.error)};
                break;
            case Op::spots: {
                // max over cones 1 - d / r, d on the sphere of radius R: slope 1 / r_lo per cell along the sphere,
                // times R / |p| <= 2 above half the radius, times k cells per realized meter.
                const double k = as_double(payload);
                const double slope = 2.0 * k / static_cast<double>(as_float(payload[7]));
                out = {0.0, 1.0, radius < 0.0 ? slope : slope * radius, 1.0e-6};
                break;
            }
            case Op::abs: {
                const double lo = a.lo <= 0.0 && a.hi >= 0.0 ? 0.0 : std::min(std::fabs(a.lo), std::fabs(a.hi));
                out = {lo, a.magnitude(), a.lipschitz, a.error};
                break;
            }
            case Op::strata: {
                // T (v(f) - f): the soft part falls to -a (1 - bench) at most, the cliff's smoothstep dips c^2 /
                // (12 (1 - bench)) below its start and overshoots f by at most c^2 / (4 (1 - bench)) near its top.
                const double t = as_float(payload[0]);
                const double c_lo = as_float(payload[2]);
                const double c_hi = as_float(payload[3]);
                const double bench = as_float(payload[4]);
                const double soft = 1.0 - bench;
                // d/dx: v' - 1, with v' in [0, 1.5 (1 - bench a) / c] on the cliff and bench on the soft part.
                const double slope = std::max(1.0, 1.5 / c_lo - 1.0);
                out.lo = -t * ((1.0 - c_lo) * soft + c_hi * c_hi / (12.0 * soft));
                out.hi = t * c_hi * c_hi / (4.0 * soft);
                out.lipschitz = slope * a.lipschitz;
                // The input's error through the slope, and the float rounding of u = x / T, which grows with |x|.
                out.error = (slope + 1.0) * (a.error + 8.0 * float_eps * a.magnitude()) + 16.0 * float_eps * t;
                break;
            }
            case Op::altitude: {
                const double lo = as_float(payload[2]);
                const double hi = as_float(payload[3]);
                out = {lo, hi, radius < 0.0 ? 1.0 : radius,
                       4.0 * float_eps * std::max(std::fabs(lo), std::fabs(hi)) + 1.0e-6};
                break;
            }
            case Op::fold: {
                const double period = as_float(payload[0]);
                out = {0.0, 0.5 * period, a.lipschitz, a.error + 8.0 * float_eps * (a.magnitude() + period)};
                break;
            }
            case Op::cells: {
                // F2 - F1: each distance is 1-Lipschitz in cells (the true nearest two, field_eval.cpp), so the
                // difference is 2-Lipschitz; below 1 + sqrt(3) / 2 < 1.9. Computed in double, rounded once.
                const double slope =
                    2.0 * as_double(payload + 3) * (w[pc + 2] == 1 ? sphere_stretch : 1.0) * (1.0 + 1.0e-9);
                out = {0.0, 1.9, radius < 0.0 ? slope : slope * radius, 1.0e-6};
                break;
            }
            case Op::blocks: {
                // A weighted mean of values in [-1, 1]: each weight 1 - smoothstep(0, j, d_k - d1) moves by at most
                // 1.5 / j times twice the distances' 1-Lipschitz slope, and the mean of values two apart by at most the
                // sum of the weights' slopes over their sum (at least 1): under 8 / j per cell, generously.
                const double j = as_float(payload[5]);
                const double slope =
                    (8.0 / j) * as_double(payload + 3) * (w[pc + 2] == 1 ? sphere_stretch : 1.0) * (1.0 + 1.0e-9);
                out = {-1.0, 1.0, radius < 0.0 ? slope : slope * radius, 1.0e-6};
                break;
            }
            case Op::constant: {
                const double v = as_float(payload[0]);
                out = {v, v, 0.0, 0.0};
                break;
            }
            case Op::map: {
                // A B-spline of the channel's nodes: within their range; per meter of p the direction turns by at
                // most 1.25 / R (|p| >= 0.8 R, as for sphere positions). Computed in double, rounded once.
                const FieldMap& map = *program.maps[payload[0]];
                const std::size_t channel = payload[1];
                const std::array<double, 2> all = map.bounds(channel);
                const double slope = map.lipschitz(channel) * sphere_stretch / as_double(payload + 2);
                out = {all[0], all[1], radius < 0.0 ? slope : slope * radius,
                       1.0e-12 * (1.0 + std::max(std::fabs(all[0]), std::fabs(all[1])))};
                break;
            }
        }
        if (radius >= 0.0) {
            out.lipschitz = std::min(out.lipschitz, out.hi - out.lo);  // never more than the whole range
        }
        reg[w[pc + 1]] = rounded(out);
        if (per_op != nullptr) {
            per_op->push_back(reg[w[pc + 1]]);
        }
    }
    std::vector<Value> out;
    out.reserve(program.outputs.size());
    for (const FieldOutput& o : program.outputs) {
        out.push_back(reg[o.reg]);
    }
    return out;
}

// ---- lattice_range: interval arithmetic from the values at a point --------------------------------------------------

/// A closed interval of exact values.
struct Span {
    double lo = 0.0, hi = 0.0;
    double e = 0.0;  ///< the rounding bound of evaluated values (lattice_range)
};

Span meet(Span a, const Value& g) {
    return {std::max(a.lo, g.lo), std::min(a.hi, g.hi), a.e};
}

Span mul_span(Span a, Span b) {
    const double p[4] = {a.lo * b.lo, a.lo * b.hi, a.hi * b.lo, a.hi * b.hi};
    return {std::min(std::min(p[0], p[1]), std::min(p[2], p[3])), std::max(std::max(p[0], p[1]), std::max(p[2], p[3]))};
}

Span abs_span(Span a) {
    if (a.lo <= 0.0 && a.hi >= 0.0) {
        return {0.0, std::max(-a.lo, a.hi)};
    }
    return {std::min(std::fabs(a.lo), std::fabs(a.hi)), std::max(std::fabs(a.lo), std::fabs(a.hi))};
}

double ramp(double x, double e0, double inv) {
    const double t = std::min(std::max((x - e0) * inv, 0.0), 1.0);
    return t * t * (3.0 - 2.0 * t);
}

double terrace_at(double x, double steps, double sharpness) {
    const double y = x * steps;
    const double k = std::floor(y);
    double g = std::min(std::max((y - k - 1.0) * sharpness + 1.0, 0.0), 1.0);
    g = g * g * (3.0 - 2.0 * g);
    return (k + g) / steps;
}

double strata_at(double x, double t, double c_lo, double c_hi, double bench, std::uint64_t seed) {
    const double u = x / t;
    const double k = std::floor(u);
    const double f = u - k;
    const std::uint64_t h = veach::hash(seed, static_cast<std::uint64_t>(static_cast<std::int64_t>(k)));
    const double c = c_lo + (c_hi - c_lo) * (static_cast<double>(h >> 40) * (1.0 / 16777216.0));
    const double a = 1.0 - c;
    double v = 0.0;
    if (f < a) {
        v = bench * f;
    } else {
        const double s = std::min((f - a) / c, 1.0);
        v = bench * a + (1.0 - bench * a) * s * s * (3.0 - 2.0 * s);
    }
    return t * (v - f);
}

}  // namespace

struct RangeCache::Data {
    const FieldProgram* program = nullptr;
    std::size_t words = 0;
    std::uint64_t graph_hash = 0;
    std::vector<Value> global;
    std::vector<std::pair<double, std::vector<Value>>> varied;  ///< by radius, the most recent last
};

RangeCache::RangeCache() : data(std::make_unique<Data>()) {}
RangeCache::~RangeCache() = default;
RangeCache::RangeCache(RangeCache&&) noexcept = default;
RangeCache& RangeCache::operator=(RangeCache&&) noexcept = default;

namespace {

/// The global pass and the variation pass at `radius_m`: from the cache when it holds them for this program.
void passes(const FieldProgram& program, double radius_m, RangeCache::Data* cache, std::vector<Value>& global_out,
            std::vector<Value>& varied_out, const std::vector<Value>*& global, const std::vector<Value>*& varied) {
    const double r = std::max(radius_m, 0.0);
    if (cache == nullptr) {
        static_cast<void>(pass(program, -1.0, &global_out));
        static_cast<void>(pass(program, r, &varied_out));
        global = &global_out;
        varied = &varied_out;
        return;
    }
    if (cache->program != &program || cache->words != program.words.size() || cache->graph_hash != program.graph_hash) {
        cache->program = &program;
        cache->words = program.words.size();
        cache->graph_hash = program.graph_hash;
        cache->global.clear();
        static_cast<void>(pass(program, -1.0, &cache->global));
        cache->varied.clear();
    }
    global = &cache->global;
    for (const auto& [radius, values] : cache->varied) {
        if (radius == r) {
            varied = &values;
            return;
        }
    }
    constexpr std::size_t kept = 16;  // a recursion's sizes: one per level below the box
    if (cache->varied.size() >= kept) {
        cache->varied.erase(cache->varied.begin());
    }
    cache->varied.emplace_back(r, std::vector<Value>{});
    static_cast<void>(pass(program, r, &cache->varied.back().second));
    varied = &cache->varied.back().second;
}

/// lattice_range's pass: every op's span (exact values within the radius, and the rounding bound of evaluated ones),
/// in op order, and the registers at the end.
std::vector<Span> range_ops(const FieldProgram& program, const Lattice& lattice, const LatticePoint& center,
                            double radius_m, std::vector<Span>* per_op, RangeCache::Data* cache = nullptr) {
    std::vector<Value> global_own, varied_own;
    const std::vector<Value>* global_ptr = nullptr;
    const std::vector<Value>* varied_ptr = nullptr;
    passes(program, radius_m, cache, global_own, varied_own, global_ptr, varied_ptr);
    const std::vector<Value>& global = *global_ptr;
    const std::vector<Value>& varied = *varied_ptr;
    thread_local std::vector<float> at;
    at.resize(global.size());
    trace_point(program, lattice, center, at);

    // Each register: the span of its exact values within the radius and the rounding bound of its evaluated ones
    // there. The rounding bound is local too: an op whose input stays where it is flat (a window outside its ramps, a
    // terrace on a tread, a clamp past its limit, a product with a factor near 0) passes on no input error.
    std::vector<Span> reg(max_registers);
    const auto round_of = [](const Span& s) {
        return 4.0 * float_eps * std::max(std::fabs(s.lo), std::fabs(s.hi));
    };
    const auto mag = [](const Span& s) {
        return std::max(std::fabs(s.lo), std::fabs(s.hi));
    };
    const std::uint32_t* w = program.words.data();
    const std::size_t end = program.words.size();
    std::size_t i = 0;
    for (std::size_t pc = 0; pc < end; pc += op_header_words + w[pc + 5], ++i) {
        const auto op = static_cast<Op>(w[pc]);
        const Span a = reg[w[pc + 2]];
        const Span b = reg[w[pc + 3]];
        const Span c = reg[w[pc + 4]];
        const std::uint32_t* payload = w + pc + op_header_words;
        const Value& g = global[i];
        // A leaf: its value here (exact within its rounding bound) plus how far it moves within the radius.
        const double here = static_cast<double>(at[i]);
        const Span leaf{here - g.error - varied[i].lipschitz, here + g.error + varied[i].lipschitz, g.error};
        Span out{g.lo, g.hi, g.error};
        switch (op) {
            case Op::fbm:
            case Op::axis:
            case Op::spots:
            case Op::cells:
            case Op::blocks:
            case Op::altitude: out = leaf; break;
            case Op::map: {
                // The nodes under the box's footprint bound every sample in it (field_map.hpp): tighter than the
                // value here plus the slope, and exactly one value where they are all equal (a map's flat outside).
                const FieldMap& map = *program.maps[payload[0]];
                const double r = as_double(payload + 2);
                const double px = lattice.origin_m[0] + static_cast<double>(center[0]) * lattice.spacing_m;
                const double py = lattice.origin_m[1] + static_cast<double>(center[1]) * lattice.spacing_m;
                const double pz = lattice.origin_m[2] + static_cast<double>(center[2]) * lattice.spacing_m;
                const double len = std::sqrt(px * px + py * py + pz * pz);
                if (len > 0.5 * r) {
                    const std::array<double, 2> span =
                        map.range(payload[1], {px / len, py / len, pz / len}, sphere_stretch * radius_m / r);
                    const double margin = g.error;
                    out = {span[0] == span[1] ? span[0] : span[0] - margin,
                           span[0] == span[1] ? span[1] : span[1] + margin, span[0] == span[1] ? 0.0 : g.error};
                } else {
                    out = leaf;
                }
                break;
            }
            case Op::ridge: {
                const double offset = as_float(payload[0]);
                const Span m = abs_span(a);
                const Span r = abs_span({offset - m.hi, offset - m.lo});
                out = {r.lo * r.lo, r.hi * r.hi, 2.0 * r.hi * a.e + a.e * a.e};
                break;
            }
            case Op::remap: {
                const double m = as_float(payload[0]);
                const double k = as_float(payload[1]);
                out = {std::min(a.lo * m, a.hi * m) + k, std::max(a.lo * m, a.hi * m) + k, std::fabs(m) * a.e};
                break;
            }
            case Op::clamp: {
                const double lo = as_float(payload[0]);
                const double hi = as_float(payload[1]);
                out = {std::min(std::max(a.lo, lo), hi), std::min(std::max(a.hi, lo), hi), a.e};
                if (a.hi + a.e < lo || a.lo - a.e > hi) {
                    out.e = 0.0;  // past a limit: the limit itself
                }
                break;
            }
            case Op::blend: {
                // a + t (b - a); with t in [0, 1] also between a and b.
                const Span d{b.lo - a.hi, b.hi - a.lo, a.e + b.e};
                const Span t = mul_span(c, d);
                out = {a.lo + t.lo, a.hi + t.hi, a.e + mag(c) * d.e + mag(d) * c.e + c.e * d.e};
                if (c.lo >= 0.0 && c.hi <= 1.0) {
                    out.lo = std::max(out.lo, std::min(a.lo, b.lo));
                    out.hi = std::min(out.hi, std::max(a.hi, b.hi));
                }
                break;
            }
            case Op::add: out = {a.lo + b.lo, a.hi + b.hi, a.e + b.e}; break;
            case Op::mul: {
                out = mul_span(a, b);
                out.e = mag(a) * b.e + mag(b) * a.e + a.e * b.e;
                break;
            }
            case Op::window: {
                // Rises, stays at 1, falls: unimodal. Its largest is 1 where the range meets the plateau.
                const bool has_lo = payload[4] != 0;
                const bool has_hi = payload[5] != 0;
                const double lo0 = as_float(payload[0]);
                const double inv_lo = as_float(payload[1]);
                const double hi0 = as_float(payload[2]);
                const double inv_hi = as_float(payload[3]);
                const auto at_x = [&](double x) {
                    return (has_lo ? ramp(x, lo0, inv_lo) : 1.0) * (has_hi ? 1.0 - ramp(x, hi0, inv_hi) : 1.0);
                };
                const double plateau_lo = has_lo ? lo0 + 1.0 / inv_lo : -1.0e300;
                const double plateau_hi = has_hi ? hi0 : 1.0e300;
                const double wa = at_x(a.lo), wb = at_x(a.hi);
                out = {std::min(wa, wb), a.hi >= plateau_lo && a.lo <= plateau_hi ? 1.0 : std::max(wa, wb)};
                // Flat where the evaluated input can be: below the rise, on the plateau or past the fall.
                const double x0 = a.lo - a.e, x1 = a.hi + a.e;
                const auto in = [&](double lo, double hi) {
                    return x0 >= lo && x1 <= hi;
                };
                const bool flat = in(-1.0e300, has_lo ? lo0 : -1.0e300) || in(plateau_lo, plateau_hi) ||
                                  in(has_hi ? hi0 + 1.0 / inv_hi : 1.0e300, 1.0e300);
                out.e = (flat ? 0.0 : 1.5 * std::max(inv_lo, inv_hi) * a.e) + 8.0 * float_eps;
                break;
            }
            case Op::terrace: {
                const double steps = as_float(payload[0]);
                const double sharpness = as_float(payload[2]);
                out = {terrace_at(a.lo, steps, sharpness), terrace_at(a.hi, steps, sharpness)};
                // Flat on one tread: the evaluated input stays in [k, k + 1 - 1 / sharpness) of one step.
                const double y0 = (a.lo - a.e) * steps, y1 = (a.hi + a.e) * steps;
                const bool tread = std::floor(y0) == std::floor(y1) && y1 - std::floor(y1) < 1.0 - 1.0 / sharpness;
                out.e = (tread ? 0.0 : 1.5 * sharpness * a.e) + 4.0 * float_eps * (std::fabs(y1) + 1.0) / steps;
                break;
            }
            case Op::min: out = {std::min(a.lo, b.lo), std::min(a.hi, b.hi), std::max(a.e, b.e)}; break;
            case Op::max: out = {std::max(a.lo, b.lo), std::max(a.hi, b.hi), std::max(a.e, b.e)}; break;
            case Op::abs:
                out = abs_span(a);
                out.e = a.e;
                break;
            case Op::strata: {
                const double t = as_float(payload[0]);
                const double c_lo = as_float(payload[2]);
                const double slope = std::max(1.0, 1.5 / c_lo - 1.0);
                if (a.hi - a.lo < t) {
                    const double mid = 0.5 * (a.lo + a.hi);
                    const double s = strata_at(mid, t, c_lo, as_float(payload[3]), as_float(payload[4]),
                                               std::uint64_t{payload[5]} | (std::uint64_t{payload[6]} << 32));
                    out = {s - slope * 0.5 * (a.hi - a.lo), s + slope * 0.5 * (a.hi - a.lo)};
                }
                // x + strata(x) never falls (each layer's v(f) rises from 0 to 1), so over [lo, hi] the offset lies
                // in [phi(lo) - hi, phi(hi) - lo]: tight where a box sits on a bench of a steep cliff's layer.
                const std::uint64_t seed = std::uint64_t{payload[5]} | (std::uint64_t{payload[6]} << 32);
                const auto phi = [&](double x) {
                    return x + strata_at(x, t, c_lo, as_float(payload[3]), as_float(payload[4]), seed);
                };
                out.lo = std::max(out.lo, phi(a.lo) - a.hi);
                out.hi = std::min(out.hi, phi(a.hi) - a.lo);
                out.e = (slope + 1.0) * (a.e + 8.0 * float_eps * mag(a)) + 16.0 * float_eps * t;
                break;
            }
            case Op::constant: out = {g.lo, g.hi, 0.0}; break;
            case Op::fold: {
                const double period = as_float(payload[0]);
                if (a.hi - a.lo < period) {
                    const double mid = 0.5 * (a.lo + a.hi);
                    const double f = std::fabs(mid - period * std::floor(mid / period + 0.5));
                    out = {f - 0.5 * (a.hi - a.lo), f + 0.5 * (a.hi - a.lo)};
                }
                out.e = a.e + 8.0 * float_eps * (mag(a) + period);
                break;
            }
        }
        out = meet(out, g);
        out.e = std::min(out.e + round_of(out), g.error);  // never worse than the global bound
        reg[w[pc + 1]] = out;
        if (per_op != nullptr) {
            per_op->push_back(out);
        }
    }
    return reg;
}

}  // namespace

std::vector<FieldRange> lattice_range(const FieldProgram& program, const Lattice& lattice, const LatticePoint& center,
                                      double radius_m) {
    const std::vector<Span> reg = range_ops(program, lattice, center, radius_m, nullptr);
    std::vector<FieldRange> out;
    out.reserve(program.outputs.size());
    for (const FieldOutput& o : program.outputs) {
        out.push_back({reg[o.reg].lo, reg[o.reg].hi, reg[o.reg].e});
    }
    return out;
}

std::vector<FieldRange> lattice_range(const FieldProgram& program, const Lattice& lattice, const LatticePoint& center,
                                      double radius_m, RangeCache& cache) {
    const std::vector<Span> reg = range_ops(program, lattice, center, radius_m, nullptr, cache.data.get());
    std::vector<FieldRange> out;
    out.reserve(program.outputs.size());
    for (const FieldOutput& o : program.outputs) {
        out.push_back({reg[o.reg].lo, reg[o.reg].hi, reg[o.reg].e});
    }
    return out;
}

// ---- specialize: folding a program over a box (VCH-168) -------------------------------------------------------------

namespace {

/// Which of an op's three source words are registers (the rest: a position flag, or unused).
std::array<bool, 3> register_inputs(Op op) {
    switch (op) {
        case Op::fbm:
        case Op::axis:
        case Op::spots:
        case Op::altitude:
        case Op::cells:
        case Op::blocks:
        case Op::map:
        case Op::constant: return {false, false, false};
        case Op::ridge:
        case Op::remap:
        case Op::clamp:
        case Op::window:
        case Op::terrace:
        case Op::abs:
        case Op::strata:
        case Op::fold: return {true, false, false};
        case Op::add:
        case Op::mul:
        case Op::min:
        case Op::max: return {true, true, false};
        case Op::blend: return {true, true, true};
    }
    return {false, false, false};
}

/// What an op became: itself, a constant, or the value of another op (an index into the op list).
struct Folded {
    enum Kind : std::uint8_t { live, constant, alias } kind = live;
    float value = 0.0f;
    std::size_t of = 0;
};

/// The evaluator's window at one value, in float (field_eval.cpp).
float window_at(float x, const std::uint32_t* payload) {
    const auto ramp_f = [](float v, float e0, float inv) {
        const float t = std::min(std::max((v - e0) * inv, 0.0f), 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    const float up = payload[4] != 0 ? ramp_f(x, as_float(payload[0]), as_float(payload[1])) : 1.0f;
    const float down = payload[5] != 0 ? 1.0f - ramp_f(x, as_float(payload[2]), as_float(payload[3])) : 1.0f;
    return up * down;
}

}  // namespace

FieldProgram specialize(const FieldProgram& program, const Lattice& lattice, const LatticePoint& center,
                        double radius_m) {
    std::vector<Span> span;
    static_cast<void>(range_ops(program, lattice, center, radius_m, &span));
    const std::uint32_t* w = program.words.data();
    const std::size_t end = program.words.size();
    std::vector<std::size_t> start;  // each op's first word
    for (std::size_t pc = 0; pc < end; pc += op_header_words + w[pc + 5]) {
        start.push_back(pc);
    }
    const std::size_t n = start.size();

    // Fold, in op order. writer[r]: the op whose value register r holds there.
    std::vector<Folded> fold(n);
    std::vector<std::array<std::size_t, 3>> src(n);
    std::array<std::size_t, max_registers> writer{};
    const auto root = [&](std::size_t i) {
        while (fold[i].kind == Folded::alias) {
            i = fold[i].of;
        }
        return i;
    };
    bool changed = false;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t pc = start[i];
        const auto op = static_cast<Op>(w[pc]);
        const std::uint32_t* payload = w + pc + op_header_words;
        const std::array<bool, 3> regs = register_inputs(op);
        for (std::size_t k = 0; k < 3; ++k) {
            src[i][k] = regs[k] ? root(writer[w[pc + 2 + k]]) : 0;
        }
        const auto is_const = [&](std::size_t k) {
            return regs[k] && fold[src[i][k]].kind == Folded::constant;
        };
        const auto value = [&](std::size_t k) {
            return fold[src[i][k]].value;
        };
        // The evaluated input k lies in [lo, hi].
        const auto lo_of = [&](std::size_t k) {
            return span[src[i][k]].lo - span[src[i][k]].e;
        };
        const auto hi_of = [&](std::size_t k) {
            return span[src[i][k]].hi + span[src[i][k]].e;
        };
        Folded f;
        const auto make_const = [&](float v) {
            f = {Folded::constant, v, 0};
        };
        const auto make_alias = [&](std::size_t k) {
            f = {Folded::alias, 0.0f, src[i][k]};
        };
        switch (op) {
            case Op::map:
                // Every node under the box's footprint is one value: the samples are exactly it (field_map.cpp).
                if (span[i].lo == span[i].hi) {
                    make_const(static_cast<float>(span[i].lo));
                }
                break;
            case Op::remap:
                if (is_const(0)) {
                    make_const(value(0) * as_float(payload[0]) + as_float(payload[1]));
                }
                break;
            case Op::clamp: {
                const float lo = as_float(payload[0]), hi = as_float(payload[1]);
                if (is_const(0)) {
                    make_const(std::min(std::max(value(0), lo), hi));
                } else if (hi_of(0) <= static_cast<double>(lo)) {
                    make_const(std::min(lo, hi));
                } else if (lo_of(0) >= static_cast<double>(hi)) {
                    make_const(hi);
                }
                break;
            }
            case Op::window: {
                if (is_const(0)) {
                    make_const(window_at(value(0), payload));
                    break;
                }
                const bool has_lo = payload[4] != 0, has_hi = payload[5] != 0;
                const double lo0 = as_float(payload[0]), hi0 = as_float(payload[2]);
                // Past a ramp's far end by a margin for the float ramp's rounding.
                const double lo1 = has_lo ? lo0 + (1.0 / as_float(payload[1])) * (1.0 + 1.0e-5) + 1.0e-30 : 0.0;
                const double hi1 = has_hi ? hi0 + (1.0 / as_float(payload[3])) * (1.0 + 1.0e-5) + 1.0e-30 : 0.0;
                if ((has_lo && hi_of(0) <= lo0) || (has_hi && lo_of(0) >= std::fabs(hi1) * 1.0e-6 + hi1)) {
                    make_const(0.0f);
                } else if ((!has_lo || lo_of(0) >= std::fabs(lo1) * 1.0e-6 + lo1) && (!has_hi || hi_of(0) <= hi0)) {
                    make_const(1.0f);
                }
                break;
            }
            case Op::abs:
                if (is_const(0)) {
                    make_const(std::fabs(value(0)));
                }
                break;
            case Op::add:
                if (is_const(0) && is_const(1)) {
                    make_const(value(0) + value(1));
                } else if (is_const(0) && value(0) == 0.0f) {
                    make_alias(1);
                } else if (is_const(1) && value(1) == 0.0f) {
                    make_alias(0);
                }
                break;
            case Op::mul:
                if ((is_const(0) && value(0) == 0.0f) || (is_const(1) && value(1) == 0.0f)) {
                    make_const(0.0f);
                } else if (is_const(0) && is_const(1)) {
                    make_const(value(0) * value(1));
                } else if (is_const(0) && value(0) == 1.0f) {
                    make_alias(1);
                } else if (is_const(1) && value(1) == 1.0f) {
                    make_alias(0);
                }
                break;
            case Op::blend:
                if (is_const(0) && is_const(1) && is_const(2)) {
                    make_const(value(0) + value(2) * (value(1) - value(0)));
                } else if (is_const(2) && value(2) == 0.0f) {
                    make_alias(0);
                }
                break;
            case Op::min:
            case Op::max: {
                const bool a_below = hi_of(0) < lo_of(1);
                const bool b_below = hi_of(1) < lo_of(0);
                if (a_below || b_below) {
                    make_alias((op == Op::min) == a_below ? 0 : 1);
                }
                break;
            }
            default: break;
        }
        if (f.kind == Folded::live && (regs[0] || regs[1] || regs[2]) && (!regs[0] || is_const(0)) &&
            (!regs[1] || is_const(1)) && (!regs[2] || is_const(2))) {
            // Every input a constant: the op's value is one too, computed by the interpreter itself.
            FieldProgram one;
            for (std::uint32_t k = 0; k < 3; ++k) {
                if (regs[k]) {
                    one.words.insert(one.words.end(), {static_cast<std::uint32_t>(Op::constant), k, 0u, 0u, 0u, 1u,
                                                       std::bit_cast<std::uint32_t>(value(k))});
                }
            }
            one.words.insert(one.words.end(), {w[pc], 3u, 0u, 1u, 2u, w[pc + 5]});
            one.words.insert(one.words.end(), payload, payload + w[pc + 5]);
            one.outputs.push_back({"v", 3u});
            float v = 0.0f;
            evaluate(one, lattice, std::span(&center, 1), std::span(&v, 1));
            make_const(v);
        }
        changed = changed || f.kind != Folded::live;
        fold[i] = f;
        writer[w[pc + 1]] = i;
    }
    if (!changed) {
        return program;
    }

    // What the outputs need, back to front.
    std::vector<std::size_t> out_op;
    std::vector<bool> needed(n, false);
    for (const FieldOutput& o : program.outputs) {
        out_op.push_back(root(writer[o.reg]));
        needed[out_op.back()] = true;
    }
    for (std::size_t i = n; i-- > 0;) {
        if (!needed[i] || fold[i].kind != Folded::live) {
            continue;
        }
        const std::array<bool, 3> regs = register_inputs(static_cast<Op>(w[start[i]]));
        for (std::size_t k = 0; k < 3; ++k) {
            if (regs[k]) {
                needed[src[i][k]] = true;
            }
        }
    }

    // Each needed op's last use; then registers anew, in op order (a result never shares a register with a source).
    std::vector<std::size_t> last(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        if (!needed[i] || fold[i].kind != Folded::live) {
            continue;
        }
        const std::array<bool, 3> regs = register_inputs(static_cast<Op>(w[start[i]]));
        for (std::size_t k = 0; k < 3; ++k) {
            if (regs[k]) {
                last[src[i][k]] = std::max(last[src[i][k]], i);
            }
        }
    }
    std::vector<bool> pinned(n, false);
    for (const std::size_t o : out_op) {
        pinned[o] = true;
    }
    FieldProgram out;
    out.sphere_radius_m = program.sphere_radius_m;
    out.graph_hash = program.graph_hash;
    out.maps = program.maps;
    std::vector<std::uint32_t> reg_of(n, 0);
    std::vector<std::uint32_t> free_regs;
    for (std::uint32_t r = max_registers; r-- > 0;) {
        free_regs.push_back(r);
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (!needed[i]) {
            continue;
        }
        if (free_regs.empty()) {
            return program;
        }
        const std::uint32_t dst = free_regs.back();
        free_regs.pop_back();
        out.registers = std::max(out.registers, max_registers - static_cast<std::uint32_t>(free_regs.size()));
        reg_of[i] = dst;
        const std::size_t pc = start[i];
        if (fold[i].kind == Folded::constant) {
            out.words.insert(out.words.end(), {static_cast<std::uint32_t>(Op::constant), dst, 0u, 0u, 0u, 1u,
                                               std::bit_cast<std::uint32_t>(fold[i].value)});
        } else {
            const auto op = static_cast<Op>(w[pc]);
            const std::array<bool, 3> regs = register_inputs(op);
            std::array<std::uint32_t, 3> s3{w[pc + 2], w[pc + 3], w[pc + 4]};
            for (std::size_t k = 0; k < 3; ++k) {
                if (regs[k]) {
                    s3[k] = reg_of[src[i][k]];
                }
            }
            out.words.insert(out.words.end(), {w[pc], dst, s3[0], s3[1], s3[2], w[pc + 5]});
            out.words.insert(out.words.end(), w + pc + op_header_words, w + pc + op_header_words + w[pc + 5]);
            if (op == Op::fbm) {
                out.noise_octaves += w[pc + op_header_words];
            }
            // Free sources whose last use this is.
            for (std::size_t k = 0; k < 3; ++k) {
                const std::size_t j = src[i][k];
                if (regs[k] && last[j] == i && !pinned[j]) {
                    last[j] = n;  // freed once
                    free_regs.push_back(reg_of[j]);
                }
            }
        }
    }
    for (std::size_t o = 0; o < program.outputs.size(); ++o) {
        out.outputs.push_back({program.outputs[o].name, reg_of[out_op[o]]});
    }
    return out;
}

std::vector<FieldBound> lattice_bounds(const FieldProgram& program) {
    std::vector<FieldBound> bounds;
    for (const Value& v : pass(program, -1.0)) {
        bounds.push_back({v.lo, v.hi, v.lipschitz, v.error});
    }
    return bounds;
}

std::vector<double> lattice_variation(const FieldProgram& program, double radius_m) {
    std::vector<double> out;
    for (const Value& v : pass(program, std::max(radius_m, 0.0))) {
        out.push_back(v.lipschitz);
    }
    return out;
}

}  // namespace veach::procgen
