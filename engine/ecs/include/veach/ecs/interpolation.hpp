#pragma once

// Render interpolation (docs/specs/render-interpolation/spec.md, ADR 0139). The simulation steps at a fixed 60 Hz; a
// windowed frame shows the poses between the last two steps, by how far the wall clock is into the next step
// (FixedTimestep::alpha), so frames can come at the display's rate (120 Hz) with motion as smooth as the steps allow.
// The engine records every FrameTransform and ReferenceFrame at the end of each step, puts the blended poses in place
// after PreExtract's propagation, and the stepped ones back after Render: simulation, record/replay hashes and
// headless runs (which do not interpolate) never see a blended pose.

#include <veach/core/math.hpp>
#include <veach/ecs/flecs.hpp>
#include <veach/ecs/transform.hpp>

#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace veach {

/// On any entity (Scriptable; the engine reads the first): how windowed frames are paced and blended. Headless runs
/// step once a frame and show the last step, whatever this says.
struct RenderInterpolation {
    bool enabled = true;   ///< blend poses between steps; off: frames show the last step, at most 60 a second
    float max_fps = 0.0f;  ///< frames a second at most while blending; 0: the display's refresh rate
    double snap_distance_m = 1000.0;  ///< a pose that moved farther in one step is shown where it is (teleports, warp)
    float snap_angle = 0.5f;          ///< radians in one step, likewise
};

/// Singleton, written by the engine before Extract, display only: the moment a frame shows. Extractors that animate
/// by time (waves, wind, particles) read it instead of Time, so they move with the blended poses.
struct RenderTime {
    double alpha = 1.0;    ///< between the step before the last (0) and the last (1)
    double elapsed = 0.0;  ///< simulated seconds the frame shows: Time.elapsed less (1 - alpha) steps
    double delta = 0.0;    ///< seconds of simulated time since the last frame shown (0 on a repeated frame)
    std::uint64_t frame = 0;
};

/// The simulated seconds a frame shows: RenderTime's, or Time's last step without the engine (tests).
[[nodiscard]] double render_elapsed(const World& world);
/// The fixed tick a frame shows and how far past it (0 to 1): (tick, fraction) with tick + fraction steps = the
/// render time. Headless: (Time.fixed_step, 0).
[[nodiscard]] std::pair<std::int64_t, double> render_tick(const World& world);

/// Blends the poses of the last two steps for a frame (Engine::frame). Not thread-safe; one per world.
class PoseInterpolation {
public:
    /// After a step's TransformPropagation: every FrameTransform and ReferenceFrame becomes the step's end.
    void record_step(World& world, std::uint64_t step);
    /// After PreExtract: poses not changed since the step blended `alpha` of the way from the step before. Returns
    /// how many were blended.
    std::size_t apply(World& world, double alpha, const RenderInterpolation& settings);
    /// After Render: the stepped poses back.
    void restore(World& world);
    /// Forgets the history (a new world, a jump): the next frames show the last step.
    void clear();

private:
    struct Pose {
        FrameTransform previous, last;
        std::uint64_t step = 0;  ///< the step `last` is from
    };
    struct Frame {
        math::dvec3 previous_position{0.0}, last_position{0.0};
        math::dquat previous_orientation{1.0, 0.0, 0.0, 0.0}, last_orientation{1.0, 0.0, 0.0, 0.0};
        std::uint64_t step = 0;
    };
    std::unordered_map<ecs::entity_t, Pose> poses_;
    std::unordered_map<ecs::entity_t, Frame> frames_;
    std::uint64_t step_ = 0;
    std::vector<ecs::entity_t> blended_poses_, blended_frames_;
};

/// The pose `t` of the way from `a` to `b` (both in the same frame): translation in double, rotation by slerp, scale
/// by lerp.
[[nodiscard]] FrameTransform blend(const FrameTransform& a, const FrameTransform& b, double t);

}  // namespace veach
