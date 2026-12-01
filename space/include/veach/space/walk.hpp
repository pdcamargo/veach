#pragma once

// veach: canonical
// A character on foot on a body, third person (docs/specs/first-slice/spec.md, VCH-199): the stick or W/S/A/D walk
// relative to the camera's heading, the character turns to face where it walks, the mouse or Q/E turn the view around
// it, a jump leaves the ground. Pure functions in + − × ÷ √ and veach::dmath, like flight.hpp, so the same keys walk
// the same bits everywhere. Every vector is in the body-fixed frame; up is radial and comes from the caller.

#include <veach/core/math.hpp>
#include <veach/space/flight.hpp>

#include <optional>

namespace veach::space {

/// How a character walks and how its camera follows it (Scriptable, on the character's entity): read by whatever
/// moves it each step, so Luau and MCP can change them.
struct CharacterControl {
    double walk_speed = 5.0;       ///< m/s at full stick
    double run_speed = 10.0;       ///< m/s with run held
    double turn_rate = 1.5;        ///< rad/s: the view at full Q/E or right stick
    double face_rate = 8.0;        ///< rad/s: how fast the character turns to face where it walks
    double jump_speed = 4.5;       ///< m/s straight up at take-off (0: no jump); about a meter high under 1 g
    double camera_distance = 5.0;  ///< m behind the character (display)
    double camera_height = 2.0;    ///< m over its feet (display)
    /// Display (VCH-231): the camera turns around a pivot this high over the feet and this far right of the
    /// character's middle (over the shoulder); slopes pull it in no closer than camera_min_distance (it climbs over
    /// the shoulders instead), and closer than camera_fade_distance to the body the character is not drawn.
    double camera_pivot = 1.7;
    double camera_shoulder = 0.45;
    double camera_min_distance = 1.6;
    double camera_fade_distance = 0.9;
};

/// One step's input, already de-quantized: forward and right in [-1, 1] (a stick or W/S, A/D), turn in [-1, 1] (Q/E
/// or the right stick, positive turns left), look in radians this step (the mouse, positive turns left).
struct WalkInput {
    double forward = 0.0;
    double right = 0.0;
    double turn = 0.0;
    double look = 0.0;
    bool run = false;
    bool jump = false;  ///< the jump key went down this step
};

struct WalkStep {
    Heading view;                     ///< the camera's heading (canonical: the walk is relative to it)
    Heading facing;                   ///< the character's
    std::optional<math::dvec3> move;  ///< the walking velocity (with a jump's up), m/s; empty: standing
    bool jumped = false;
};

/// Carries the view and the facing to `up` (`alpha` of the way, flight.hpp's transport), turns the view by the turn
/// and the look, walks along it, turns the facing toward the walk by at most face_rate × dt, and jumps when asked and
/// `supported` (on the ground). Forward alone with the view and the facing equal walks exactly along the facing.
[[nodiscard]] WalkStep walk(const CharacterControl& control, const Heading& view, const Heading& facing,
                            const math::dvec3& up, double alpha, const WalkInput& input, bool supported, double dt);

}  // namespace veach::space
