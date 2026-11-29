// veach: canonical (walk.hpp).

#include <veach/space/walk.hpp>

#include <veach/core/dmath.hpp>

#include <algorithm>
#include <cmath>

namespace veach::space {

WalkStep walk(const CharacterControl& control, const Heading& view, const Heading& facing, const math::dvec3& up,
              double alpha, const WalkInput& input, bool supported, double dt) {
    WalkStep out;
    const double turn = std::clamp(input.turn, -1.0, 1.0) * control.turn_rate * dt + input.look;
    out.view = transport(view, up, alpha, turn);
    out.facing = transport(facing, up, alpha, 0.0);

    // Along the view: forward and right scaled separately, so forward alone is the view's forward times a number (the
    // same bits as walking along the facing when the two are equal), and the diagonal no faster than straight.
    double forward = std::clamp(input.forward, -1.0, 1.0);
    double right = std::clamp(input.right, -1.0, 1.0);
    const double stick = std::sqrt(forward * forward + right * right);
    if (stick > 1.0) {
        forward /= stick;
        right /= stick;
    }
    const double speed = input.run ? control.run_speed : control.walk_speed;
    if (forward != 0.0 || right != 0.0) {
        math::dvec3 move = out.view.forward * (forward * speed);
        if (right != 0.0) {
            move += out.view.right() * (right * speed);
        }
        out.move = move;
        // Face the walk: the signed angle from the facing to it about up (positive turns left), at most face_rate.
        const math::dvec3 dir = move - out.facing.up * math::dot(move, out.facing.up);
        const double along = math::dot(out.facing.forward, dir);
        const double across = math::dot(math::cross(out.facing.forward, dir), out.facing.up);
        const double angle = dmath::atan2(across, along);
        const double most = control.face_rate * dt;
        const double yaw = std::clamp(angle, -most, most);
        if (std::abs(yaw) > 1e-9) {
            out.facing = transport(out.facing, out.facing.up, 0.0, yaw);
        }
    }
    if (input.jump && supported && control.jump_speed > 0.0) {
        out.move = out.move.value_or(math::dvec3(0.0)) + out.facing.up * control.jump_speed;
        out.jumped = true;
    }
    return out;
}

}  // namespace veach::space
