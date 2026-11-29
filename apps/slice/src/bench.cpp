// The slice's benchmark flight (slice.hpp, VCH-170): a scripted player that flies the slice's typical session from the
// ground start, so tools/scripts/slice_bench.py can time every part of it. Reads the readout only, like the autopilot.

#include "slice.hpp"

#include <algorithm>
#include <cmath>

namespace slice {

namespace {

constexpr double low_height = 80.0;  ///< m over the ground while flying low and fast
constexpr int second = 60;           ///< fixed steps

std::int32_t quantize(double x) {
    return static_cast<std::int32_t>(std::nearbyint(std::clamp(x, -1.0, 1.0) * veach::axis_one));
}

}  // namespace

BenchPilot::BenchPilot(Route route) : route_(route) {}

std::string_view BenchPilot::name(Phase p) {
    switch (p) {
        case Phase::settle: return "ground_start";
        case Phase::takeoff: return "takeoff";
        case Phase::low: return "low_flight";
        case Phase::climb: return "climb";
        case Phase::insert: return "orbit_insert";
        case Phase::orbit: return "orbit";
        case Phase::orbit_warp_1000: return "orbit_warp_1000";
        case Phase::orbit_warp_10000: return "orbit_warp_10000";
        case Phase::descend: return "descent";
        case Phase::land: return "landing";
        case Phase::ground: return "landed";
        case Phase::ground_warp_1000: return "ground_warp_1000";
        case Phase::ground_warp_10000: return "ground_warp_10000";
        case Phase::done: return "done";
    }
    return "?";
}

void BenchPilot::enter(Phase p) {
    phase_ = p;
    timer_ = 0;
}

Controls BenchPilot::next(const SliceReadout& r) {
    Controls c;
    const double cap = std::max(r.cap, 1.0);
    ++timer_;
    // A target velocity (up, forward) in m/s, as fractions of the cap.
    double up = 0.0, forward = 0.0;
    const auto hold_height = [&](double h) {
        return std::clamp((h - r.height) * 0.5, -30.0, 30.0);
    };
    switch (phase_) {
        case Phase::settle:
            if (timer_ >= 10 * second) {
                enter(route_ == Route::warp ? Phase::ground_warp_1000 : Phase::takeoff);
            }
            break;
        case Phase::takeoff:
            c.engine = veach::axis_one;
            up = 20.0;
            if (r.height > 0.6 * low_height) {
                enter(Phase::low);
            }
            break;
        case Phase::low:
            c.engine = veach::axis_one;
            c.boost = true;
            up = hold_height(low_height);
            forward = cap;
            if (timer_ >= (route_ == Route::low ? 30 : 40) * second) {
                enter(route_ == Route::low ? Phase::done : Phase::climb);
            }
            break;
        case Phase::climb:
            c.engine = veach::axis_one;
            c.boost = true;
            up = cap;
            if (r.altitude > 2.5 * r.top) {
                enter(Phase::insert);
            }
            break;
        case Phase::insert:
            c.engine = veach::axis_one;
            c.orbit = true;
            if (timer_ >= 2 * second) {
                enter(Phase::orbit);
            }
            break;
        case Phase::orbit:
            if (timer_ >= 10 * second) {
                enter(Phase::orbit_warp_1000);
            }
            break;
        case Phase::orbit_warp_1000:
            c.warp_up = timer_ <= 6 && timer_ % 2 == 1;  // three edges: 10x, 100x, 1000x
            if (timer_ >= 10 * second) {
                enter(Phase::orbit_warp_10000);
            }
            break;
        case Phase::orbit_warp_10000:
            c.warp_up = timer_ == 1;
            c.warp_down = timer_ >= 8 * second && timer_ <= 8 * second + 8 && timer_ % 2 == 1;
            if (timer_ >= 9 * second) {
                enter(Phase::descend);
            }
            break;
        case Phase::descend:
            c.engine = veach::axis_one;
            if (r.altitude > r.top) {
                up = -cap;
            } else {
                const double h = r.height - 50.0;
                up = -std::min(std::max(std::sqrt(40.0 * std::max(h, 0.0)) - 10.0, std::min(2.0, h)), cap);
                if (h <= 0.5 && std::abs(r.v_up) < 1.0) {
                    enter(Phase::land);
                }
            }
            break;
        case Phase::land:
            c.engine = veach::axis_one;
            up = -std::clamp(r.height * 0.25, 0.5, 5.0);
            if ((r.height < 0.6 && r.speed < 1.0) || (r.speed < 0.05 && r.height < 1.5 && timer_ >= 120)) {
                enter(Phase::ground);
            }
            break;
        case Phase::ground:
            if (r.landed && timer_ >= 3 * second) {
                enter(Phase::ground_warp_1000);
            }
            break;
        case Phase::ground_warp_1000:
            c.warp_up = timer_ <= 6 && timer_ % 2 == 1;
            if (timer_ >= 15 * second) {
                enter(Phase::ground_warp_10000);
            }
            break;
        case Phase::ground_warp_10000:
            c.warp_up = timer_ == 1;
            if (timer_ >= 15 * second) {
                enter(Phase::done);
            }
            break;
        case Phase::done: break;
    }
    c.lift = quantize(up / cap);
    c.forward = quantize(forward / cap);
    return c;
}

}  // namespace slice
