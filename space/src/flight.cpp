// veach: canonical (flight.hpp).

#include <veach/space/flight.hpp>

#include <veach/core/dmath.hpp>

#include <algorithm>
#include <cmath>

namespace veach::space {

namespace {

math::dvec3 unit(const math::dvec3& v) {
    return v / std::sqrt(math::dot(v, v));
}

double length(const math::dvec3& v) {
    return std::sqrt(math::dot(v, v));
}

}  // namespace

double Governor::cap(double height) const {
    return std::max(v_floor, std::max(height, 0.0) / tau_near);
}

double Governor::cruise_cap(double height) const {
    return std::max(v_floor, std::max(height, 0.0) / tau_cruise);
}

HandoffBands HandoffBands::of(const RealizedBody& body, double s_a) {
    HandoffBands b;
    b.body_fixed_below = body.atmosphere_top > 0.0 ? body.atmosphere_top : 100'000.0 * s_a;
    b.inertial_above = 1.1 * b.body_fixed_below;
    return b;
}

Handoff decide_handoff(const HandoffBands& b, FlightFrame frame, FlightScene scene, double altitude, double height) {
    if (scene == FlightScene::surface) {
        return height > b.surface_above ? Handoff::to_free_flight : Handoff::none;
    }
    if (frame == FlightFrame::inertial) {
        return altitude < b.body_fixed_below ? Handoff::to_body_fixed : Handoff::none;
    }
    if (altitude > b.inertial_above) {
        return Handoff::to_inertial;
    }
    return height < b.surface_below ? Handoff::to_surface : Handoff::none;
}

math::dvec3 Heading::right() const {
    return unit(math::cross(forward, up));
}

math::dquat Heading::rotation() const {
    const math::dvec3 x = right();
    const math::dvec3 z = -forward;
    return math::normalize(math::quat_cast(math::dmat3(x, math::cross(z, x), z)));
}

Heading transport(const Heading& h, const math::dvec3& target_up, double alpha, double yaw) {
    Heading out;
    out.up = unit(h.up + (target_up - h.up) * alpha);
    out.forward = unit(h.forward - out.up * math::dot(h.forward, out.up));
    if (yaw != 0.0) {
        out.forward = unit(out.forward * dmath::cos(yaw) + math::cross(out.up, out.forward) * dmath::sin(yaw));
    }
    return out;
}

double filter_alpha(double dt, double tau) {
    return 1.0 - dmath::exp(-dt / tau);
}

double cruise_limit(const Governor& g, const CraftParams& p, double altitude, double height, double top) {
    const double entry = std::sqrt(2.0 * p.entry_braking * top);
    return std::min(g.cruise_cap(height), entry + std::max(altitude - top, 0.0) / g.tau_cruise);
}

math::dvec3 drag_force(const CraftParams& p, double density, const math::dvec3& velocity, const math::dvec3& wind) {
    const math::dvec3 air = velocity - wind;  // the craft's motion through the air
    return air * (-0.5 * density * p.drag_area * length(air));
}

CraftParams FlightAssist::params() const {
    return {.max_acceleration = max_acceleration,
            .assist_tau = assist_tau,
            .yaw_rate = yaw_rate,
            .entry_braking = entry_braking,
            .drag_area = drag_area,
            .boost_acceleration = boost_acceleration,
            .landing_braking = landing_braking,
            .touchdown_speed = touchdown_speed,
            .landing_tau = landing_tau,
            .orbit_thrust = orbit_thrust,
            .axis_acceleration = {accel_right, accel_left, accel_up, accel_down, accel_forward, accel_back}};
}

bool CraftParams::per_axis() const {
    return std::ranges::any_of(axis_acceleration, [](double a) { return a > 0.0; });
}

Governor FlightAssist::governor() const {
    return {.tau_near = tau_near, .tau_cruise = tau_cruise, .v_floor = v_floor, .tau_travel = tau_travel};
}

math::dvec3 circular_orbit_velocity(const math::dvec3& position, const math::dvec3& forward, const math::dvec3& gravity,
                                    const math::dvec3& spin) {
    const math::dvec3 up = unit(position);
    math::dvec3 along = forward - up * math::dot(forward, up);
    if (math::dot(along, along) < 1e-12) {
        along = math::cross(up, math::dvec3(0.0, 1.0, 0.0));  // straight up or down: any horizontal direction
        if (math::dot(along, along) < 1e-12) {
            along = math::dvec3(1.0, 0.0, 0.0);
        }
    }
    const double speed = std::sqrt(length(gravity) * length(position));  // v² = GM / r = |g| r
    return unit(along) * speed - math::cross(spin, position);
}

FlightCommand fly(const Governor& g, const CraftParams& craft, const FlightControls& c, const FlightState& s,
                  double top) {
    FlightCommand out;
    CraftParams p = craft;
    const bool axes = p.per_axis();
    if (axes) {
        // A ship brakes a descent with what its upward thrust leaves over gravity, at most the authored braking.
        const double spare = p.axis_acceleration[2] - length(s.gravity);
        out.underpowered = spare <= 0.0;
        p.landing_braking = std::min(p.landing_braking, 0.8 * std::max(spare, 0.0));
        p.entry_braking = std::min(p.entry_braking, std::max(0.8 * spare, 0.5));
    }
    out.engine = c.engine > 0.5;
    out.cruise = s.altitude > top;
    out.cap = out.cruise ? cruise_limit(g, p, s.altitude, s.height, top) : g.cap(s.height);
    if (out.cruise && c.orbit > 0.5) {
        out.engine = true;
        out.orbit = true;
        out.velocity = circular_orbit_velocity(s.position, s.heading.forward, s.gravity, s.spin);
        return out;
    }
    const Heading& h = s.heading;
    if (!out.engine) {
        if (out.cruise && p.orbit_thrust > 0.0 && (c.lift != 0.0 || c.right != 0.0 || c.forward != 0.0)) {
            // Direct thrust along the pitched nose and roof: prograde and retrograde, radial, normal burns.
            const double cp = dmath::cos(s.pitch);
            const double sp = dmath::sin(s.pitch);
            const math::dvec3 nose = h.forward * cp + h.up * sp;
            const math::dvec3 roof = h.up * cp - h.forward * sp;
            math::dvec3 push = roof * c.lift + h.right() * c.right + nose * c.forward;
            const double amount = length(push);
            if (amount > 1.0) {
                push /= amount;
            }
            out.boost = c.boost > 0.5 && p.boost_acceleration > p.max_acceleration;
            out.thrust = true;
            out.acceleration = push * (p.orbit_thrust * (out.boost ? p.boost_acceleration / p.max_acceleration : 1.0));
        }
        return out;
    }
    math::dvec3 target = (h.up * c.lift + h.right() * c.right + h.forward * c.forward) * out.cap;
    const double speed = length(target);
    if (speed > out.cap) {
        target *= out.cap / speed;
    }
    if (out.cruise) {
        out.velocity = target;
        return out;
    }
    if (p.landing_braking > 0.0 || (axes && craft.landing_braking > 0.0)) {
        // Near the ground, no faster down than the braking curve allows, less the assist's lag behind a target that
        // slows at a (a τ), so the craft itself follows the curve: a keyboard's full stick down lands.
        const double down = -math::dot(target, h.up);
        const double curve = std::sqrt(2.0 * p.landing_braking * std::max(s.height, 0.0));
        const double last_meters = p.landing_tau > 0.0 ? std::max(s.height, 0.0) / p.landing_tau : curve;
        const double limit =
            std::max(p.touchdown_speed, std::min(curve - p.landing_braking * p.assist_tau, last_meters));
        if (down > limit) {
            target += h.up * (down - limit);
        }
    }
    out.boost = c.boost > 0.5 && p.boost_acceleration > p.max_acceleration;
    math::dvec3 a = (target - s.velocity) / p.assist_tau - s.gravity;
    if (axes) {
        // Each axis of the heading within what the thrusters push that way; the boost scales them all.
        const double k = out.boost ? p.boost_acceleration / p.max_acceleration : 1.0;
        const math::dvec3 right = h.right();
        const auto& m = p.axis_acceleration;
        const double x = std::clamp(math::dot(a, right), -m[1] * k, m[0] * k);
        const double y = std::clamp(math::dot(a, h.up), -m[3] * k, m[2] * k);
        const double z = std::clamp(math::dot(a, h.forward), -m[5] * k, m[4] * k);
        out.acceleration = right * x + h.up * y + h.forward * z;
        return out;
    }
    const double authority = out.boost ? p.boost_acceleration : p.max_acceleration;
    const double magnitude = length(a);
    if (magnitude > authority) {
        a *= authority / magnitude;
    }
    out.acceleration = a;
    return out;
}

std::uint32_t sphere_of_influence_body(const StarSystem& system, std::uint32_t current, const math::dvec3& offset,
                                       std::int64_t tick, std::span<const std::uint32_t> reachable,
                                       double exit_margin) {
    const RealizedBody* here = system.body(current);
    if (here == nullptr) {
        return current;
    }
    const auto can_reach = [&](std::uint32_t b) {
        return std::ranges::find(reachable, b) != reachable.end();
    };
    const math::dvec3 center = system.orbits.evaluate(here->node, tick).position;
    std::uint32_t best = current;
    double nearest = 0.0;
    for (const RealizedBody& b : system.bodies) {
        if (b.index == 0 || b.index == current || b.parent != current || !can_reach(b.index)) {
            continue;
        }
        const double r = length(offset - (system.orbits.evaluate(b.node, tick).position - center));
        if (r < b.sphere_of_influence && (best == current || r < nearest)) {
            best = b.index;
            nearest = r;
        }
    }
    if (best != current) {
        return best;
    }
    if (here->parent != 0 && can_reach(here->parent) && length(offset) > exit_margin * here->sphere_of_influence) {
        return here->parent;
    }
    return current;
}

double travel_limit(const Governor& g, const CraftParams& p, double altitude, double height, double top) {
    const double entry = std::sqrt(2.0 * p.entry_braking * top);
    return std::min(std::max(g.v_floor, std::max(height, 0.0) / g.tau_travel),
                    entry + std::max(altitude - top, 0.0) / g.tau_travel);
}

math::dvec3 travel_velocity(const math::dvec3& position, const math::dvec3& aim, double cap, double tau, double radius,
                            double clearance, double braking, double lag) {
    const double clear_radius = radius + clearance;
    const math::dvec3 to = aim - position;
    const double distance = length(to);
    const double rho = length(position);
    if (distance < 1e-9 || rho < 1e-9) {
        return math::dvec3(0.0);
    }
    double speed = std::min(cap, distance / tau);
    if (braking > 0.0) {
        speed = std::min(speed, std::max(std::sqrt(2.0 * braking * distance) - braking * lag, 0.0));
    }
    // The line's closest approach to the center, before the aim; an aim under the clearance (a site) lowers the bar
    // to halfway down to the radius.
    const double t = std::clamp(-math::dot(position, to) / (distance * distance), 0.0, 1.0);
    const double bar = std::min(clear_radius, 0.5 * (radius + length(aim)));
    if (length(position + to * t) >= bar) {
        return to * (speed / distance);
    }
    // Around: along the great circle toward the aim, toward 1.5 × the clearance from the center.
    const math::dvec3 up = position / rho;
    math::dvec3 along = aim - up * math::dot(aim, up);
    if (math::dot(along, along) < 1e-12) {
        along = math::cross(up, math::dvec3(0.0, 1.0, 0.0));  // the aim straight below: any way around
        if (math::dot(along, along) < 1e-12) {
            along = math::dvec3(1.0, 0.0, 0.0);
        }
    }
    const double radial = std::clamp((1.5 * clear_radius - rho) / rho, 0.0, 1.0);
    return unit(unit(along) + up * radial) * speed;
}

}  // namespace veach::space
