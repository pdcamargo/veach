#include <veach/ecs/components.hpp>
#include <veach/ecs/frames.hpp>
#include <veach/ecs/interpolation.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace veach {

namespace {

bool same(const FrameTransform& a, const FrameTransform& b) {
    // Bitwise: PreExtract's propagation of unchanged Transforms gives the step's values exactly; anything else was
    // moved by a per-frame system and is shown as it is.
    return a.frame == b.frame && std::memcmp(&a.translation, &b.translation, sizeof(a.translation)) == 0 &&
           std::memcmp(&a.basis, &b.basis, sizeof(a.basis)) == 0;
}

/// The angle between two rotations (radians).
double angle_between(const math::dquat& a, const math::dquat& b) {
    const double d = std::min(std::abs(math::dot(math::normalize(a), math::normalize(b))), 1.0);
    return 2.0 * std::acos(d);
}

math::dquat rotation_of(const math::mat3& basis, math::vec3& scale) {
    scale = {math::length(basis[0]), math::length(basis[1]), math::length(basis[2])};
    const auto axis = [&](int i) {
        const float s = scale[i];
        math::dvec3 unit(0.0);
        unit[i] = 1.0;
        return s > 0.0f ? math::dvec3(basis[i] / s) : unit;
    };
    return math::normalize(math::quat_cast(math::dmat3(axis(0), axis(1), axis(2))));
}

}  // namespace

double render_elapsed(const World& world) {
    if (const RenderTime* r = world.try_get<RenderTime>()) {
        return r->elapsed;
    }
    const Time* time = world.try_get<Time>();
    return time != nullptr ? time->elapsed : 0.0;
}

std::pair<std::int64_t, double> render_tick(const World& world) {
    const Time* time = world.try_get<Time>();
    const auto step = static_cast<std::int64_t>(time != nullptr ? time->fixed_step : 0);
    const RenderTime* r = world.try_get<RenderTime>();
    if (r == nullptr || r->alpha >= 1.0 || step == 0) {
        return {step, 0.0};
    }
    return {step - 1, std::clamp(r->alpha, 0.0, 1.0)};
}

FrameTransform blend(const FrameTransform& a, const FrameTransform& b, double t) {
    math::vec3 scale_a{1.0f};
    math::vec3 scale_b{1.0f};
    const math::dquat qa = rotation_of(a.basis, scale_a);
    const math::dquat qb = rotation_of(b.basis, scale_b);
    const math::mat3 r(math::mat3_cast(math::slerp(qa, qb, t)));
    const math::vec3 scale = math::mix(scale_a, scale_b, static_cast<float>(t));
    FrameTransform out;
    out.translation = math::mix(a.translation, b.translation, t);
    out.basis = math::mat3(r[0] * scale.x, r[1] * scale.y, r[2] * scale.z);
    out.frame = b.frame;
    return out;
}

void PoseInterpolation::record_step(World& world, std::uint64_t step) {
    step_ = step;
    world.each([&](Entity e, const FrameTransform& ft) {
        auto [it, added] = poses_.try_emplace(e.id());
        Pose& p = it->second;
        // A pose without the step before (new, or not seen for a while) has no motion to blend.
        p.previous = added || p.step + 1 != step ? ft : p.last;
        p.last = ft;
        p.step = step;
    });
    world.each([&](Entity e, const ReferenceFrame& f) {
        auto [it, added] = frames_.try_emplace(e.id());
        Frame& r = it->second;
        const bool fresh = added || r.step + 1 != step;
        r.previous_position = fresh ? f.position : r.last_position;
        r.previous_orientation = fresh ? f.orientation : r.last_orientation;
        r.last_position = f.position;
        r.last_orientation = f.orientation;
        r.step = step;
    });
    // Entities gone (or out of the query) for a while are let go.
    if (step % 600 == 0) {
        std::erase_if(poses_, [&](const auto& p) { return p.second.step + 1 < step; });
        std::erase_if(frames_, [&](const auto& f) { return f.second.step + 1 < step; });
    }
}

std::size_t PoseInterpolation::apply(World& world, double alpha, const RenderInterpolation& settings) {
    blended_poses_.clear();
    blended_frames_.clear();
    const double t = std::clamp(alpha, 0.0, 1.0);
    if (t >= 1.0) {
        return 0;
    }
    const double snap_m = settings.snap_distance_m;
    const auto snap_angle = static_cast<double>(settings.snap_angle);
    world.each([&](Entity e, ReferenceFrame& f) {
        const auto it = frames_.find(e.id());
        if (it == frames_.end()) {
            return;
        }
        const Frame& r = it->second;
        if (r.previous_position == r.last_position && r.previous_orientation == r.last_orientation) {
            return;  // still
        }
        if (r.step != step_ || f.position != r.last_position || f.orientation != r.last_orientation ||
            math::length(r.last_position - r.previous_position) > snap_m ||
            angle_between(r.previous_orientation, r.last_orientation) > snap_angle) {
            return;
        }
        f.position = math::mix(r.previous_position, r.last_position, t);
        f.orientation = math::slerp(math::normalize(r.previous_orientation), math::normalize(r.last_orientation), t);
        blended_frames_.push_back(e.id());
    });
    if (!blended_frames_.empty()) {
        update_frames(world);  // FrameLink caches each frame's rotation
    }
    world.each([&](Entity e, FrameTransform& ft) {
        const auto it = poses_.find(e.id());
        if (it == poses_.end()) {
            return;
        }
        const Pose& p = it->second;
        if (p.step != step_ || p.previous.frame != p.last.frame || !same(ft, p.last) ||
            math::length(p.last.translation - p.previous.translation) > snap_m) {
            return;
        }
        if (std::memcmp(&p.previous, &p.last, sizeof(FrameTransform)) == 0) {
            return;  // still
        }
        math::vec3 scale{1.0f};
        if (angle_between(rotation_of(p.previous.basis, scale), rotation_of(p.last.basis, scale)) > snap_angle) {
            return;
        }
        ft = blend(p.previous, p.last, t);
        blended_poses_.push_back(e.id());
    });
    return blended_poses_.size() + blended_frames_.size();
}

void PoseInterpolation::restore(World& world) {
    for (const ecs::entity_t id : blended_poses_) {
        const Entity e(world, id);
        if (e.is_alive()) {
            if (FrameTransform* ft = e.try_get_mut<FrameTransform>()) {
                *ft = poses_.at(id).last;
            }
        }
    }
    for (const ecs::entity_t id : blended_frames_) {
        const Entity e(world, id);
        if (e.is_alive()) {
            if (ReferenceFrame* f = e.try_get_mut<ReferenceFrame>()) {
                const Frame& r = frames_.at(id);
                f->position = r.last_position;
                f->orientation = r.last_orientation;
            }
        }
    }
    if (!blended_frames_.empty()) {
        update_frames(world);
    }
    blended_poses_.clear();
    blended_frames_.clear();
}

void PoseInterpolation::clear() {
    poses_.clear();
    frames_.clear();
    blended_poses_.clear();
    blended_frames_.clear();
}

}  // namespace veach
