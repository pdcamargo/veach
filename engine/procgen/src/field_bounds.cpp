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

std::vector<FieldRange> lattice_range(const FieldProgram& program, const Lattice& lattice, const LatticePoint& center,
                                      double radius_m) {
    std::vector<Value> global, varied;
    static_cast<void>(pass(program, -1.0, &global));
    static_cast<void>(pass(program, std::max(radius_m, 0.0), &varied));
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
            case Op::altitude: out = leaf; break;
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
                out.e = (slope + 1.0) * (a.e + 8.0 * float_eps * mag(a)) + 16.0 * float_eps * t;
                break;
            }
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
    }
    std::vector<FieldRange> out;
    out.reserve(program.outputs.size());
    for (const FieldOutput& o : program.outputs) {
        out.push_back({reg[o.reg].lo, reg[o.reg].hi, reg[o.reg].e});
    }
    return out;
}

namespace {}  // namespace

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
