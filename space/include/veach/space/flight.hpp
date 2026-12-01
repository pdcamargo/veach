#pragma once

// veach: canonical
// Flight policy (ADR 0059, 0080; docs/specs/first-slice/spec.md): the travel governor, the handoff bands between
// frames and physics scenes, and the core flight model (assisted Newtonian with an in-system cruise drive). Pure
// functions of their inputs in + − × ÷ √ and veach::dmath, so a craft flown by the same controls flies the same bits
// everywhere. Meters and seconds, never scaled: the same at every s (ADR 0049).
//
// Every vector here is in the body-fixed frame of the body flown over (ADR 0080: the assist works on the
// surface-relative velocity in every frame, so its reference never changes at a handoff). Horizontal axes come from
// the craft's own heading, parallel-transported, never from the spin axis: east and north are 0/0 at a pole (the
// seams sweep's finding).

#include <veach/core/math.hpp>
#include <veach/space/realization.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace veach::space {

/// ADR 0059's cap law: |v| ≤ max(v_floor, d / τ), d the height above the ground.
struct Governor {
    double tau_near = 5.0;    ///< s: descent and atmospheric flight
    double tau_cruise = 7.0;  ///< s: the cruise drive
    double v_floor = 100.0;   ///< m/s: below d = v_floor · τ the floor rules
    double tau_travel = 2.5;  ///< s: the travel drive between bodies (ADR 0146)
    [[nodiscard]] double cap(double height) const;
    [[nodiscard]] double cruise_cap(double height) const;
};

/// Where a craft changes frame or physics scene (ADR 0080 decision 3). Altitudes are above the body's radius; the
/// surface bands are above the ground. Gaps between each pair are hysteresis.
struct HandoffBands {
    double body_fixed_below = 0.0;  ///< inertial → body-fixed: the atmosphere top (100 km × s_a for airless bodies)
    double inertial_above = 0.0;    ///< body-fixed → inertial: 1.1 × that
    double surface_below = 500.0;   ///< free flight → the surface physics scene
    double surface_above = 750.0;   ///< and back
    /// Until continuous collision detection exists, nothing enters the surface scene faster than this; a faster craft
    /// is slowed to it at the band (ADR 0080's consequence: SP-13 lost a body entering at 425 m/s).
    double surface_entry_speed = 150.0;

    [[nodiscard]] static HandoffBands of(const RealizedBody& body, double s_a);
};

enum class FlightFrame : std::uint8_t { inertial, body_fixed };
enum class FlightScene : std::uint8_t { free_flight, surface };

/// The move a craft makes at this tick boundary, if any.
enum class Handoff : std::uint8_t { none, to_body_fixed, to_inertial, to_surface, to_free_flight };

/// Altitude above the radius, height above the ground.
[[nodiscard]] Handoff decide_handoff(const HandoffBands& bands, FlightFrame frame, FlightScene scene, double altitude,
                                     double height);

/// A craft's heading: its up (follows −ĝ with a time constant) and its forward, kept tangent by projection after
/// every change of up (parallel transport, no north). Body-fixed axes.
struct Heading {
    math::dvec3 up{0.0, 1.0, 0.0};
    math::dvec3 forward{0.0, 0.0, -1.0};
    [[nodiscard]] math::dvec3 right() const;
    /// The rotation whose +Y is up and whose −Z is forward.
    [[nodiscard]] math::dquat rotation() const;
};
/// Moves up toward `target_up` by `alpha` (renormalized, no trigonometry), re-projects forward, then turns it about up
/// by `yaw` radians (positive turns left).
[[nodiscard]] Heading transport(const Heading& h, const math::dvec3& target_up, double alpha, double yaw);
/// 1 − exp(−dt / τ): the per-step fraction of a first-order filter.
[[nodiscard]] double filter_alpha(double dt, double tau);

/// Stick input, already de-quantized: lift, right and forward in [-1, 1] (fractions of the cap), yaw in [-1, 1]
/// (fraction of the yaw rate), engine in [0, 1] (on above 0.5).
struct FlightControls {
    double lift = 0.0;
    double right = 0.0;
    double forward = 0.0;
    double yaw = 0.0;
    double engine = 0.0;
    /// [0, 1]: above 0.5 the thrusters' authority becomes CraftParams::boost_acceleration (an afterburner).
    double boost = 0.0;
    /// [0, 1]: above 0.5 and above the atmosphere top, the cruise drive flies the craft at a circular orbit's speed
    /// along its heading, engine or not (release it and the engine to coast in that orbit).
    double orbit = 0.0;
    /// Decoupled flight (VCH-229): the assist closes on `hold_velocity` instead of the stick's target, so the craft
    /// keeps its course whichever way it points (dodges, flip-and-burn). The landing limit still applies.
    bool hold = false;
    math::dvec3 hold_velocity{0.0};
};

struct CraftParams {
    double max_acceleration = 40.0;  ///< m/s²: the assist's thruster authority (about 4 g)
    double assist_tau = 0.5;         ///< s: how fast the assist closes on its target velocity
    double yaw_rate = 0.6;           ///< rad/s at full stick
    /// The cruise drive hands over to the thrusters at the atmosphere top at the speed they can brake from with this
    /// deceleration over the atmosphere's depth: v = √(2 a h_top).
    double entry_braking = 20.0;
    /// m²: the drag coefficient times the frontal area (the slice's 4 × 2 m box face, C_d about 1). The air's drag
    /// is a force the physics applies, not part of the assist's command: the assist closes on its target velocity
    /// against it like against any other push, so wind drifts and buffets a craft by what its authority leaves.
    double drag_area = 8.0;
    /// m/s²: the thrusters' authority with the boost held. The same as max_acceleration (no boost) unless set.
    double boost_acceleration = 40.0;
    /// m/s²: near the ground the assist asks for no faster descent than √(2 a h) − a · assist_tau (the craft trails
    /// its target by a τ, so it flies the curve itself), so a full stick down lands instead of striking at the
    /// governor's floor speed. 0: off.
    double landing_braking = 0.0;
    /// m/s: the slowest descent the landing limit asks for at the ground.
    double touchdown_speed = 2.0;
    /// s: the last meters, the landing limit asks for no more than the height over this (an exponential approach).
    double landing_tau = 1.5;
    /// m/s²: coasting above the atmosphere top with the engine off, the stick pushes the craft directly along its
    /// nose, roof and right (Newtonian: prograde, radial and normal burns change the orbit); the boost multiplies it
    /// by boost_acceleration / max_acceleration. 0: off.
    double orbit_thrust = 10.0;
    /// m/s² per direction in the heading's axes (right, left, up, down, forward, back): what a ship's thrusters push
    /// with (VCH-207). The assist clamps each axis of its command to it (times boost_acceleration /
    /// max_acceleration with the boost), and brakes a descent with no more than the upward authority leaves over
    /// gravity. All zero: max_acceleration in every direction (the box craft).
    std::array<double, 6> axis_acceleration{};
    [[nodiscard]] bool per_axis() const;
};

/// A craft's flight assist as a component (Scriptable; VCH-173's direction): the tunables of the governor and the
/// craft, read by whatever flies it each step, so Luau and MCP can change them. Defaults: the slice's craft, with an
/// afterburner and the landing limit on.
struct FlightAssist {
    double max_acceleration = 40.0;     ///< m/s², CraftParams
    double boost_acceleration = 160.0;  ///< m/s² with the boost held (about 16 g)
    double assist_tau = 0.5;            ///< s
    double yaw_rate = 0.6;              ///< rad/s
    double entry_braking = 20.0;        ///< m/s²
    double drag_area = 8.0;             ///< m²
    double landing_braking = 20.0;      ///< m/s² (0: off)
    double touchdown_speed = 2.0;       ///< m/s
    double landing_tau = 1.5;           ///< s
    double tau_near = 5.0;              ///< s, Governor
    double tau_cruise = 7.0;            ///< s
    double v_floor = 100.0;             ///< m/s
    double orbit_thrust = 10.0;         ///< m/s², CraftParams: direct thrust coasting above the air
    double tau_travel = 2.5;            ///< s, Governor: the travel drive between bodies
    /// m/s² per direction, CraftParams::axis_acceleration (0: max_acceleration). A ship's, from its thrusters.
    double accel_right = 0.0;
    double accel_left = 0.0;
    double accel_up = 0.0;
    double accel_down = 0.0;
    double accel_forward = 0.0;
    double accel_back = 0.0;
    double pitch_rate = 0.0;  ///< rad/s, the nose up and down coasting above the air (0: yaw_rate)
    [[nodiscard]] CraftParams params() const;
    [[nodiscard]] Governor governor() const;
};

/// Mouse-steered flight (Scriptable; VCH-229, docs/guides/ships.md#flying-a-ship): the mouse (or the right stick) moves
/// an aim reticle, a direction in the world; the nose turns toward it at the craft's pitch and yaw rates
/// (FlightAssist, from its thrusters), with any attitude: loops, rolls, flying inverted. W/S move a throttle lever
/// (the assist flies the nose's way at that fraction of the cap: coupled flight), Q/E roll, A/D strafe (or roll),
/// R/F up and down along the roof; held, drift decouples the velocity from the nose. Near the ground the assist
/// levels the craft again (hover and landing as without it). `enabled` false: the heading assist (Q/E yaw, the
/// craft always level), which the autopilot flies.
struct FlightSteer {
    bool enabled = true;
    double aim_limit = 0.6;       ///< rad: the reticle stays within this of the nose (about 34°)
    double aim_rate = 2.5;        ///< rad/s the reticle moves at full right stick
    double mouse_scale = 1.0;     ///< times the mouse's radians
    double response = 2.5;        ///< 1/s: the turn rate asked per radian between the nose and the reticle
    double turn_tau = 0.18;       ///< s: how fast the turn rate follows what is asked (the ship's rotational inertia)
    double roll_rate = 0.0;       ///< rad/s at full roll (0: twice the yaw rate, at least 1.2)
    double level_height = 15.0;   ///< m over the ground: below, the assist holds the craft level (hover, landing)
    double level_band = 35.0;     ///< m above level_height over which the levelling fades out
    double level_tau = 0.35;      ///< s: how fast it levels
    double throttle_rate = 0.8;   ///< throttle per second with W/S held
    double reverse = 0.25;        ///< with the lever at 0, S held backs up at this share of the cap
    bool roll_on_strafe = false;  ///< A/D roll instead of strafing
    bool invert_y = false;        ///< the mouse and stick pitch the reticle down when moved up
};

/// What FlightSteer flies with (canonical state, body-fixed).
struct SteerState {
    math::dquat attitude{1.0, 0.0, 0.0, 0.0};  ///< the craft's rotation: +Y its roof, −Z its nose
    math::dvec3 rate{0.0};                     ///< angular velocity, rad/s
    math::dvec3 aim{0.0, 0.0, -1.0};           ///< the reticle's direction
    double throttle = 0.0;                     ///< the lever, [0, 1]
    bool drift = false;
    math::dvec3 drift_velocity{0.0};  ///< held while drifting
};

/// One step's steering input, de-quantized.
struct SteerInput {
    double aim_yaw = 0.0;    ///< rad this step, positive left (the mouse, the stick times aim_rate · dt)
    double aim_pitch = 0.0;  ///< rad this step, positive up
    double roll = 0.0;       ///< [-1, 1], positive rolls right
    double throttle = 0.0;   ///< [-1, 1]: the lever's speed
    bool turn = true;        ///< false: the reticle moves (the view) but the craft does not turn (landed)
};

/// The craft's turn rates, rad/s.
struct SteerRates {
    double yaw = 0.6;
    double pitch = 0.6;
    double roll = 1.2;
};
[[nodiscard]] SteerRates steer_rates(const FlightSteer& s, const FlightAssist& a);

/// How much the assist levels a steered craft `height` over the ground: 1 under level_height, 0 above it plus the
/// band, linear between.
[[nodiscard]] double steer_level(const FlightSteer& s, double height);

/// The axes the assist works in for an attitude: up its roof, forward its nose.
[[nodiscard]] Heading attitude_axes(const math::dquat& attitude);

/// The rotation by `angle` radians about the unit `axis` (canonical: dmath).
[[nodiscard]] math::dquat axis_angle(const math::dvec3& axis, double angle);

/// One step of FlightSteer: moves the reticle and the throttle, turns the craft toward the reticle within its rates,
/// rolls it, and levels it toward `level_up` by `level` (steer_level; near the ground the nose follows only the
/// reticle's bearing and the roof returns to level_up). Rotation eases toward what is asked over turn_tau.
[[nodiscard]] SteerState steer(const FlightSteer& s, const SteerRates& rates, const SteerState& state,
                               const SteerInput& in, const math::dvec3& level_up, double level, double dt);

/// Where a craft's travel drive goes (Scriptable; ADR 0146, docs/specs/moons/spec.md): the body it flies to while the
/// pilot holds travel. Empty: automatic, the largest moon with terrain from its planet, the planet from its moon.
struct TravelTarget {
    std::string body;  ///< a body's name ("b9"), "moon" (its planet's largest moon with terrain) or "" (automatic)
};

/// A vehicle a character can get into and out of (Scriptable): how close the character must stand, and whether
/// someone is in it now (written by the game).
struct Boardable {
    double reach = 7.0;  ///< m from the vehicle's center
    bool occupied = false;
};

struct FlightState {
    math::dvec3 position{0.0};  ///< body-fixed, from the body's center
    math::dvec3 velocity{0.0};  ///< relative to the surface (body-fixed)
    Heading heading;
    double altitude = 0.0;  ///< above the radius
    double height = 0.0;    ///< above the ground
    math::dvec3 gravity{0.0};
    math::dvec3 spin{0.0};  ///< the body's angular velocity (body-fixed, rad/s): the orbit drive's frame correction
    double pitch = 0.0;     ///< rad, the nose above the heading's horizon: the direct thrust's axes
    /// The local up the landing limit brakes along. Zero: the heading's up (a craft whose up follows gravity). A
    /// steered craft (FlightSteer) flies any attitude, so its heading is its own axes and this is gravity's up.
    math::dvec3 vertical{0.0};
};

struct FlightCommand {
    bool engine = false;
    bool cruise = false;            ///< the kinematic cruise drive: `velocity` replaces the craft's velocity
    math::dvec3 velocity{0.0};      ///< cruise: the surface-relative velocity to fly at
    math::dvec3 acceleration{0.0};  ///< assisted: thrust per unit mass, body-fixed (gravity comes from the hook)
    double cap = 0.0;               ///< the governor's cap this step
    bool orbit = false;             ///< cruise at a circular orbit's speed (FlightControls::orbit)
    bool boost = false;             ///< the boost's authority was used
    /// Coasting above the atmosphere top, engine off, with the stick off center: `acceleration` is direct thrust per
    /// unit mass (no gravity compensation, no target velocity), CraftParams::orbit_thrust.
    bool thrust = false;
    /// The upward authority cannot hold the craft against gravity here (per-axis craft): the landing limit becomes a
    /// controlled fall at full lift (ADR 0125's limited_by pattern; the readout says why).
    bool underpowered = false;
};

/// The surface-relative velocity of a circular orbit through `position` along `forward` (made horizontal), for a
/// body whose gravity there is `gravity` and which spins at `spin` (body-fixed).
[[nodiscard]] math::dvec3 circular_orbit_velocity(const math::dvec3& position, const math::dvec3& forward,
                                                  const math::dvec3& gravity, const math::dvec3& spin);

/// The cruise drive's speed limit at `altitude`: under the governor's cruise cap, and falling to the thrusters'
/// entry speed at the atmosphere top (`top`, above the radius).
[[nodiscard]] double cruise_limit(const Governor& g, const CraftParams& p, double altitude, double height, double top);

/// ADR 0059's aerodynamic drag, ½ ρ |v − w|² C_d A against the air's motion: the force (N) on a craft moving at
/// `velocity` through air of `density` (kg/m³) that blows at `wind` (both surface-relative, body-fixed, m/s; the
/// canonical weather's, veach/space/weather.hpp). Zero in vacuum.
[[nodiscard]] math::dvec3 drag_force(const CraftParams& p, double density, const math::dvec3& velocity,
                                     const math::dvec3& wind);

/// ADR 0059's assisted Newtonian model with the cruise drive above the atmosphere top (`top`): stick input becomes
/// a target velocity within the cap; cruise flies at it, the thrusters close on it within their authority and
/// counter gravity. Engine off: nothing, except above the top, where the stick is direct thrust
/// (FlightCommand::thrust).
[[nodiscard]] FlightCommand fly(const Governor& g, const CraftParams& p, const FlightControls& c, const FlightState& s,
                                double top);

/// Patched conics between bodies (ADR 0146): the body whose sphere of influence holds a craft that is in `current`'s
/// now, `offset` from its center (system axes, m), at `tick`. A child of `current` among `reachable` whose sphere
/// holds the craft takes it (the nearest, if several); beyond `exit_margin` times `current`'s own sphere its parent
/// does, if that is among `reachable`; otherwise `current` keeps it. Spheres: RealizedBody::sphere_of_influence.
[[nodiscard]] std::uint32_t sphere_of_influence_body(const StarSystem& system, std::uint32_t current,
                                                     const math::dvec3& offset, std::int64_t tick,
                                                     std::span<const std::uint32_t> reachable,
                                                     double exit_margin = 1.05);

/// The travel drive's velocity (ADR 0146), body-fixed like the cruise drive's: toward `aim` at
/// min(`cap`, distance / `tau`), an exponential approach; with `braking` > 0 (m/s², thrusters that close on it with a
/// lag of `lag` s) also no faster than √(2 · braking · distance) − braking · lag, so they can stop at the aim. When
/// the straight line would pass within `radius` + `clearance` of the body's center (for an aim lower than that,
/// within halfway between `radius` and the aim), it flies around instead: along the great circle toward the aim,
/// climbing to 1.5 × (`radius` + `clearance`) from the center if lower (never sinking), until the line is clear.
[[nodiscard]] math::dvec3 travel_velocity(const math::dvec3& position, const math::dvec3& aim, double cap, double tau,
                                          double radius, double clearance, double braking = 0.0, double lag = 0.0);

/// The travel drive's speed limit above the atmosphere top (ADR 0146): the cruise limit's law with the governor's
/// tau_travel, so it still falls to the thrusters' entry speed at the top.
[[nodiscard]] double travel_limit(const Governor& g, const CraftParams& p, double altitude, double height, double top);

}  // namespace veach::space
