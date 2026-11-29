// veach: canonical (ADR 0043): only integer arithmetic and IEEE + − × ÷.
#include <veach/space/clock.hpp>

#include <cmath>

namespace veach::space {

std::int64_t warp_rate(const TimeWarp& warp) {
    const std::int64_t r = warp.requested < warp.limit ? warp.requested : warp.limit;
    return r < 1 ? 1 : (r > max_warp ? max_warp : r);
}

std::int64_t warp_step(std::int64_t requested, int direction, std::int64_t top) {
    // The rung at or below `requested`, then one up or down.
    std::int64_t rung = 1;
    while (rung * 10 <= requested && rung * 10 <= max_warp) {
        rung *= 10;
    }
    if (direction > 0) {
        rung *= 10;
    } else if (direction < 0) {
        rung = rung < requested ? rung : rung / 10;
    }
    const std::int64_t hi = top < 1 ? 1 : (top > max_warp ? max_warp : top);
    return rung < 1 ? 1 : (rung > hi ? hi : rung);
}

std::int64_t period_q_from_seconds(double seconds) {
    return std::llround(seconds * static_cast<double>(ticks_per_second * period_q_per_tick));
}

double seconds_from_period_q(std::int64_t period_q) {
    return static_cast<double>(period_q) / static_cast<double>(ticks_per_second * period_q_per_tick);
}

std::uint64_t phase_residue(std::int64_t tick, std::int64_t epoch_tick, std::int64_t period_q) {
    // Δtick mod p, non-negative. |Δtick| < 2^54, so the subtraction can't overflow.
    std::int64_t m = (tick - epoch_tick) % period_q;
    if (m < 0) {
        m += period_q;
    }
    // (m × 2^16) mod p, one bit at a time: r < p ≤ 2^63, so 2r < 2^64 fits in uint64. ADR 0047's
    // ((Δtick mod p) × 2^16) mod p in int64 overflows as soon as p ≥ 2^47, i.e. for periods over 1.13 years.
    const auto p = static_cast<std::uint64_t>(period_q);
    auto r = static_cast<std::uint64_t>(m);
    for (int i = 0; i < period_q_bits; ++i) {
        r <<= 1;
        if (r >= p) {
            r -= p;
        }
    }
    return r;
}

double phase(std::int64_t tick, std::int64_t epoch_tick, std::int64_t period_q) {
    const double f = static_cast<double>(phase_residue(tick, epoch_tick, period_q)) / static_cast<double>(period_q);
    // Above 2^53 the conversion can round r up to p; 1.0 is the same angle as 0.
    return f < 1.0 ? f : 0.0;
}

}  // namespace veach::space
