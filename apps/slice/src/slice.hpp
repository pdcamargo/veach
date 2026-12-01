#pragma once

// The first slice (docs/specs/first-slice/spec.md, VCH-115 closing VCH-091): spawn in orbit of a seed-generated
// planet, fly a craft down through the atmosphere-top handoff into the surface physics scene without a loading
// screen, land, get out as a character and dig a hole, with the same code at any scale. The universe (frames on
// rails, terrain, gravity, sky) is space::UniverseModule's; this module is the game on top of it: the craft, the
// character, the camera, the dig, the logged readout.
//
// A startup script sets the Universe (seed, system, scale) on an entity, and optionally Slice on another:
//
//   veach.spawn("universe"):set(c.Universe, { seed = "42", system = "S:1000400100008000", scale = 0.01 })
//
// Controls are analog actions on the gamepad (and keys), read each fixed step, so a run records and replays through
// --record/--replay. The Autopilot below stands in for a player: the tests inject its controls as gamepad events,
// and VEACH_SLICE_AUTOPILOT=1 flies it inside the app (with VEACH_SLICE_SHOTS=dir it takes the milestone
// screenshots and logs frame times).

#include <veach/veach.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace slice {

/// Per-run options. Scriptable. The defaults are the tests' run: in orbit over the flattest daylit land at 20° to 40°
/// north. The playtest's bookmarks (scripts/slice_*.luau, docs/guides/playing-the-slice.md) start elsewhere.
struct Slice {
    double orbit_altitude = 0.0;  ///< the craft starts this high over the landing site, m; 0: one radius
    bool autopilot = false;       ///< fly itself (the demo); VEACH_SLICE_AUTOPILOT=1 turns it on too
    /// "orbit": in a circular orbit over the site; "ground": landed at the site, engine off.
    std::string start = "orbit";
    /// Where the site is. "auto": the flattest daylit land at 20° to 40° north; "near": the flattest land near
    /// `latitude`, `longitude`; "coast": land by the sea, facing it; "rain" or "snow": on land under that falling
    /// now; "canyon": in the eroded canyon country; "river", "lake": on a river's bank or a lake's
    /// shore, facing the water (ADR 0149), near `latitude`, `longitude` when set; "aurora": near the pole that is in night now, at local midnight;
    /// "place": the flattest land near `latitude`, `longitude` kept where it is, the clock skipping ahead to
    /// `local_time` there (10:00 when unset).
    std::string site = "auto";
    double latitude = 0.0;     ///< degrees north: where "near", "place" and "coast" look
    double longitude = 0.0;    ///< degrees east
    double local_time = -1.0;  ///< hours: when 0 to 24, the site's longitude moves to where this is the solar time
    bool hud = true;           ///< the on-screen readout (ScreenText)
    /// degrees: when in [-90, 90], the site's longitude moves to where the sun stands this high now (setting, or for
    /// below -6 in the night's first half); it wins over local_time.
    double sun_elevation = -1000.0;
    double camera_pitch = 0.0;  ///< degrees: the camera starts looking this far up (the aurora, the night sky)
    double camera_yaw = 0.0;    ///< degrees: the camera starts turned this far right around the craft
    double camera_turn = 0.0;   ///< degrees a second the camera keeps turning right (measurements in slow motion)
    /// "ship" (the default): a ship space:ship@1 generates from ship_type, ship_style and ship_seed (VCH-207): its
    /// collider is its parts' convex hulls, its mass and its FlightAssist's authority per axis come from its parts
    /// (docs/guides/ships.md). "box": the 20 t box of the first slice.
    std::string craft = "ship";
    std::string ship_type = "space:shuttle";
    std::string ship_style = "space:style.industrial@1";
    std::string ship_seed = "1";
    /// How the craft is flown (VCH-229): "steer" (the default) the mouse aims and the nose follows, any attitude, a
    /// throttle lever (the craft's FlightSteer); "assist" the heading assist, always level, Q/E yaw (the autopilot's).
    std::string flight = "steer";
    /// The body the slice starts on or over (ADR 0146): "" (home), "moon" (home's largest moon with terrain) or a
    /// body's name ("b9"). Its site is chosen the same way; on a moon also with the planet up in its sky.
    std::string body;
};

/// The logged readout, published every fixed step on the "slice" entity (Scriptable): what the player would see on
/// a HUD, and what the autopilot reads. Body-fixed quantities are relative to the surface.
struct SliceReadout {
    std::int64_t tick = 0;                              ///< universe tick, end of the step
    std::int64_t step = 0;                              ///< fixed steps since the craft spawned
    std::string mode;                                   ///< coasting, cruise, assisted, landed, on_foot
    std::string frame;                                  ///< the subject's: inertial or body_fixed
    std::string scene;                                  ///< free_flight or surface
    double scale = 0.0;                                 ///< s_p
    double altitude = 0.0;                              ///< above the body's radius, m
    double height = 0.0;                                ///< above the ground (the field), m
    double speed = 0.0;                                 ///< surface-relative, m/s
    double cap = 0.0;                                   ///< the governor's cap (cruise: the cruise limit), m/s
    double top = 0.0;                                   ///< the atmosphere top above the radius, m
    double v_up = 0.0, v_right = 0.0, v_forward = 0.0;  ///< surface-relative velocity in the subject's heading
    double to_right = 0.0, to_forward = 0.0;            ///< the landing site from the subject, in its tangent plane
    double latitude = 0.0, longitude = 0.0;             ///< degrees
    double local_solar_time = 0.0;                      ///< hours
    double sun_elevation = 0.0;                         ///< degrees
    double wind = 0.0;                                  ///< the canonical wind at the craft, m/s (with gusts)
    double air_density = 0.0;                           ///< kg/m³ at the craft
    double sea_altitude = 0.0;                          ///< above the sea's still level (the radius without a sea), m
    double orbital_speed = 0.0;                         ///< inertial (the planet's non-rotating frame), m/s
    double circular_speed = 0.0;                        ///< a circular orbit's speed here, m/s
    double periapsis = 0.0;  ///< of the craft's two-body orbit, above the radius, m (negative: underground)
    double apoapsis = 0.0;   ///< above the radius, m; -1 when not bound
    std::int64_t warp = 1;   ///< universe ticks per fixed step (TimeWarp)
    std::int64_t warp_requested = 1;
    std::string warp_limited_by;  ///< why the warp is held back, if it is
    bool boost = false;           ///< the afterburner is on
    std::string limited_by;       ///< why the assist cannot do what is asked ("underpowered: ..."), "" when it can
    double braking = 0.0;         ///< m/s²: what the assist brakes a descent with near the ground (the craft's)
    double craft_length = 0.0, craft_width = 0.0, craft_height = 0.0;  ///< the craft collider's box, m
    std::uint32_t engine_swaps = 0;                                    ///< F4 engine swaps so far
    std::string weather;         ///< the condition at the subject ("clear", "rain"...), forced weather included
    std::string weather_forced;  ///< the condition F3 forces (WeatherOverride), "" for the natural weather
    std::string forecast;        ///< the next hours at the subject: "3 h rain, 6 h overcast, 9 h clear"
    double temperature = 0.0;    ///< °C at the subject
    double precipitation = 0.0;  ///< mm/h at the subject
    double wind_heading = 0.0;   ///< degrees, where the wind blows from (0 north, 90 east)
    bool engine = false;
    bool landed = false;
    double walked = 0.0;     ///< on foot: m from where the character got out
    double depth = 0.0;      ///< on foot: the feet below the undug ground there, m
    std::uint32_t digs = 0;  ///< brush ops applied
    std::uint32_t colliders = 0;
    std::uint32_t scatter_colliders = 0;  ///< trees and rocks with a collider around the craft and the pilot
    double pitch = 0.0;                   ///< degrees: the craft's nose above its heading (coasting above the air)
    std::uint32_t jumps = 0;              ///< on foot
    double heading = 0.0;                 ///< degrees clockwise from north: where the subject (craft or pilot) faces
    double view_heading = 0.0;            ///< on foot: where the camera looks (the walk's reference); else the heading
    double view_forward = 0.0, view_right = 0.0;  ///< on foot: the velocity along the view, m/s
    double px = 0.0, py = 0.0, pz = 0.0;          ///< the subject's position, body-fixed, from the center, m
    std::int64_t hash_hi = 0, hash_lo = 0;        ///< the canonical state hash, split for JSON and Luau
    std::int64_t landing_hi = 0, landing_lo = 0;  ///< the hash 2 s after touchdown (0 before)
    std::string body;                             ///< the body flown over or walked on ("b1", "b9")
    std::string target;                           ///< where travel goes from here ("" when nowhere)
    double target_distance = 0.0;                 ///< m from the subject to the target's site (0 without a target)
    double gravity = 0.0;                         ///< m/s² at the subject, from the body flown over
    std::string flight;                           ///< "steer" or "assist" (FlightSteer::enabled)
    double throttle = 0.0;                        ///< steer: the lever, [-0.25, 1]
    double roll = 0.0;        ///< degrees: the craft's roof from the vertical plane through its nose (steer)
    double aim_offset = 0.0;  ///< degrees between the nose and the reticle (steer)
    bool drift = false;       ///< steer: decoupled, the velocity held
};

/// Controls in 1/65536 fixed point, as the input path delivers them. On foot (space::walk): forward and right walk
/// relative to the view, yaw and look turn the view, boost runs, jump jumps. Coasting above the air with the engine
/// off: lift, right and forward are direct thrust (FlightCommand::thrust), pitch tilts the nose.
struct Controls {
    std::int32_t lift = 0;     ///< [-1, 1]: up, fraction of the cap
    std::int32_t right = 0;    ///< [-1, 1]: strafe right (on foot: step right)
    std::int32_t forward = 0;  ///< [-1, 1]: ahead (on foot: walk)
    std::int32_t yaw = 0;      ///< [-1, 1]: turn left (on foot: the view)
    std::int32_t engine = 0;   ///< [0, 1]: thrusters on above 0.5
    std::int32_t look = 0;     ///< radians this step, positive left: the mouse (and J/L) turning the view on foot
    std::int32_t pitch = 0;    ///< [-1, 1]: nose up, coasting above the air
    bool exit = false;         ///< get out of the landed craft, or back in when standing next to it
    bool dig = false;          ///< dig in front of the character
    bool boost = false;        ///< the afterburner (FlightAssist::boost_acceleration); on foot: run
    bool orbit = false;        ///< above the atmosphere: fly a circular orbit along the heading
    bool warp_up = false;      ///< time warp one rung up (edge)
    bool warp_down = false;    ///< one rung down (edge)
    bool jump = false;         ///< on foot: jump (edge)
    bool travel = false;       ///< travel to the TravelTarget (held): out of the air, across, over its site
    // Steered flight (FlightSteer, VCH-229); the heading assist ignores these.
    std::int32_t aim_yaw = 0;      ///< radians this step, positive left: the mouse moving the reticle
    std::int32_t aim_pitch = 0;    ///< radians this step, positive up
    std::int32_t stick_yaw = 0;    ///< [-1, 1]: the right stick moving the reticle (times FlightSteer::aim_rate)
    std::int32_t stick_pitch = 0;  ///< [-1, 1]
    std::int32_t roll = 0;         ///< [-1, 1]: Q/E, the left stick's x; positive rolls right
    std::int32_t strafe = 0;       ///< [-1, 1]: A/D
    std::int32_t rise = 0;         ///< [-1, 1]: R/F, the triggers: up and down along the roof
    bool drift = false;            ///< held: decoupled flight
    bool engine_toggle = false;    ///< Space: engine on or off (edge)
    bool operator==(const Controls&) const = default;
};

/// The analog actions in Controls order and their gamepad axes and keys, with dead zones.
struct AxisAction {
    std::string_view name;
    veach::Axis axis;
    veach::Key negative, positive;
    float dead_zone;
};
inline constexpr std::array<AxisAction, 5> axis_actions{{
    {"slice_lift", veach::Axis::gamepad_right_y, veach::Key::f, veach::Key::r, 0.1f},
    {"slice_right", veach::Axis::gamepad_left_x, veach::Key::a, veach::Key::d, 0.1f},
    {"slice_forward", veach::Axis::gamepad_left_y, veach::Key::s, veach::Key::w, 0.1f},
    {"slice_yaw", veach::Axis::gamepad_right_x, veach::Key::e, veach::Key::q, 0.1f},
    {"slice_engine", veach::Axis::gamepad_right_trigger, veach::Key::unknown, veach::Key::space, 0.05f},
}};
struct ButtonAction {
    std::string_view name;
    veach::Key pad, key;
};
inline constexpr ButtonAction exit_action{"slice_exit", veach::Key::gamepad_south, veach::Key::x};
inline constexpr ButtonAction dig_action{"slice_dig", veach::Key::gamepad_west, veach::Key::g};
inline constexpr ButtonAction boost_action{"slice_boost", veach::Key::gamepad_left_shoulder, veach::Key::left_shift};
inline constexpr ButtonAction orbit_action{"slice_orbit", veach::Key::gamepad_north, veach::Key::o};
inline constexpr ButtonAction warp_up_action{"slice_warp_up", veach::Key::gamepad_dpad_up, veach::Key::up};
inline constexpr ButtonAction warp_down_action{"slice_warp_down", veach::Key::gamepad_dpad_down, veach::Key::down};
inline constexpr ButtonAction jump_action{"slice_jump", veach::Key::gamepad_east, veach::Key::space};
inline constexpr ButtonAction pitch_up_action{"slice_pitch_up", veach::Key::gamepad_dpad_right, veach::Key::t};
inline constexpr ButtonAction pitch_down_action{"slice_pitch_down", veach::Key::gamepad_dpad_left, veach::Key::g};
inline constexpr ButtonAction travel_action{"slice_travel", veach::Key::gamepad_right_shoulder, veach::Key::n};
/// Display only (never simulated): the full controls list, and the readout on or off.
inline constexpr ButtonAction help_action{"slice_help", veach::Key::gamepad_back, veach::Key::f1};
inline constexpr ButtonAction hud_action{"slice_hud", veach::Key::unknown, veach::Key::f2};
/// Esc frees the mouse (a click takes it back); Shift+Esc quits.
inline constexpr ButtonAction quit_action{"slice_quit", veach::Key::unknown, veach::Key::escape};
inline constexpr ButtonAction click_action{"slice_click", veach::Key::unknown, veach::Key::mouse_left};
/// Creators and testing: cycles the weather forced over the planet (WeatherOverride): clear, partly cloudy, overcast,
/// rain, thunderstorm, snow, then the natural weather again. Read in the fixed step (a recording replays it); it never
/// touches the canonical state (the craft's air stays the canonical weather's).
inline constexpr ButtonAction weather_action{"slice_weather", veach::Key::unknown, veach::Key::f3};
/// Landed in a ship: swap its main engines for the next in the hangar's list (the same nozzle a tier up, its bell
/// flipped). Read in the fixed step (a recording replays it): the stats, FlightAssist, collider and mass change.
inline constexpr ButtonAction swap_action{"slice_swap", veach::Key::unknown, veach::Key::f4};
/// Steered flight (FlightSteer): the axes and buttons that differ from the heading assist's.
inline constexpr std::array<AxisAction, 6> steer_axes{{
    {"slice_steer_roll", veach::Axis::gamepad_left_x, veach::Key::q, veach::Key::e, 0.12f},
    {"slice_steer_strafe", veach::Axis::none, veach::Key::a, veach::Key::d, 0.0f},
    {"slice_steer_rise", veach::Axis::gamepad_right_trigger, veach::Key::f, veach::Key::r, 0.05f},
    {"slice_steer_sink", veach::Axis::gamepad_left_trigger, veach::Key::unknown, veach::Key::unknown, 0.05f},
    {"slice_steer_aim_x", veach::Axis::gamepad_right_x, veach::Key::unknown, veach::Key::unknown, 0.12f},
    {"slice_steer_aim_y", veach::Axis::gamepad_right_y, veach::Key::unknown, veach::Key::unknown, 0.12f},
}};
inline constexpr ButtonAction drift_action{"slice_drift", veach::Key::gamepad_east, veach::Key::left_ctrl};
inline constexpr ButtonAction engine_toggle_action{"slice_engine_toggle", veach::Key::gamepad_right_stick,
                                                   veach::Key::space};
inline constexpr ButtonAction look_left_action{"slice_look_left", veach::Key::unknown, veach::Key::j};
inline constexpr ButtonAction look_right_action{"slice_look_right", veach::Key::unknown, veach::Key::l};
inline constexpr ButtonAction look_up_action{"slice_look_up", veach::Key::unknown, veach::Key::i};
inline constexpr ButtonAction look_down_action{"slice_look_down", veach::Key::unknown, veach::Key::k};
inline constexpr ButtonAction look_reset_action{"slice_look_reset", veach::Key::gamepad_right_stick, veach::Key::c};
/// In orbit: the camera around the craft, or the wide view of the planet.
inline constexpr ButtonAction view_action{"slice_view", veach::Key::gamepad_left_stick, veach::Key::v};

/// The controls as raw gamepad values: the inverse of each axis's dead zone, so the axis reads `c` back.
[[nodiscard]] std::array<std::int32_t, 5> raw_axes(const Controls& c);

/// A stand-in for the player (canonical: + − × ÷ √ only): descend from orbit over the landing site, hover 5 s at
/// 50 m, land, wait 2 s, get out, walk 8 m, dig three times and step into the hole. Reads the readout only.
/// Route::moon goes to the moon first (ADR 0146): travel out of home's orbit into the moon's sphere of influence,
/// fly a circular orbit around the moon for 5 s and coast in it for 2 s, then down to its site the same way.
class Autopilot {
public:
    enum class Route : std::uint8_t { home, moon };
    enum class Phase : std::uint8_t {
        coast,
        travel,
        moon_orbit,
        moon_coast,
        align,
        descend,
        hover,
        land,
        landed,
        exit,
        walk,
        dig,
        step_in,
        done
    };
    explicit Autopilot(Route route = Route::home) : route_(route) {}
    [[nodiscard]] Controls next(const SliceReadout& r);
    [[nodiscard]] Phase phase() const { return phase_; }
    [[nodiscard]] static std::string_view name(Phase p);
    double hover_min = 1e300, hover_max = -1e300, touchdown_speed = 0.0, landing_offset = 0.0;
    double walked_at_dig = 0.0;
    std::string destination;  ///< Route::moon: the body travel went to (the readout's target when it began)
    double moon_periapsis = 0.0, moon_apoapsis = 0.0;  ///< coasting around the moon: its orbit over its radius, m

private:
    Route route_;
    Phase phase_ = Phase::coast;
    int timer_ = 0;
};

/// The benchmark flight (VCH-170; VEACH_SLICE_BENCH=flight, low or warp, tools/scripts/slice_bench.py): from the
/// ground start, sit 10 s while the ground streams in, take off, fly low (80 m) and fast with the boost. `flight` then
/// climbs to orbit, coasts, warps to 1,000x and 10,000x, descends, lands and warps on the ground; `low` stops after
/// the low flight (the bookmarks); `warp` warps on the ground right after the sit. Each phase names the frames it
/// covers (FrameStats::label). Reads the readout only.
class BenchPilot {
public:
    enum class Route : std::uint8_t { flight, low, warp };
    enum class Phase : std::uint8_t {
        settle,
        takeoff,
        low,
        climb,
        insert,
        orbit,
        orbit_warp_1000,
        orbit_warp_10000,
        descend,
        land,
        ground,
        ground_warp_1000,
        ground_warp_10000,
        done
    };
    explicit BenchPilot(Route route = Route::flight);
    [[nodiscard]] Controls next(const SliceReadout& r);
    [[nodiscard]] Phase phase() const { return phase_; }
    [[nodiscard]] static std::string_view name(Phase p);

private:
    void enter(Phase p);
    Route route_;
    Phase phase_ = Phase::settle;
    int timer_ = 0;
};

struct SliceModule {
    explicit SliceModule(veach::World& world);
};

/// Imports what the slice runs on, in order: PhysicsModule, TerrainModule, space's UniverseModule and SpaceMcpModule,
/// then SliceModule (veach-slice and the tests both use it).
void import_modules(veach::Engine& engine);

}  // namespace slice
