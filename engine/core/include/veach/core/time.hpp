#pragma once

// Simulation time. The simulation advances in fixed steps of 1/60 s (ADR 0013).
// Wall-clock time only decides *how many* fixed steps run in a frame; it never
// reaches simulation code. Headless runs use exactly one step per frame, which
// makes them deterministic regardless of machine speed.

#include <cstdint>
#include <string>

namespace veach {

inline constexpr double fixed_timestep_hz = 60.0;
inline constexpr double fixed_delta_seconds = 1.0 / fixed_timestep_hz;

/// Turns variable frame times into a whole number of fixed steps.
class FixedTimestep {
public:
    explicit FixedTimestep(double step_seconds = fixed_delta_seconds, std::uint32_t max_steps_per_frame = 8)
        : step_(step_seconds), max_steps_(max_steps_per_frame) {}

    /// Adds real elapsed time and returns how many fixed steps to run now.
    /// Clamped to max_steps_per_frame so a long stall cannot spiral.
    std::uint32_t advance(double real_seconds) {
        accumulator_ += real_seconds;
        std::uint32_t steps = 0;
        while (accumulator_ >= step_ && steps < max_steps_) {
            accumulator_ -= step_;
            ++steps;
        }
        if (steps == max_steps_ && accumulator_ >= step_) {
            accumulator_ = 0.0;  // drop the backlog instead of falling further behind
        }
        return steps;
    }

    /// Fraction of a step left in the accumulator, for render interpolation.
    [[nodiscard]] double alpha() const { return accumulator_ / step_; }
    [[nodiscard]] double step() const { return step_; }

private:
    double step_;
    std::uint32_t max_steps_;
    double accumulator_ = 0.0;
};

/// The last finished frame's wall-clock timings (the engine's FrameStats service; statistics only, never fed back
/// into simulation). VEACH_FRAME_CSV=path writes one row per frame (docs/guides/profiling.md).
struct FrameStats {
    std::uint64_t frame = 0;  ///< the frame these describe
    std::uint32_t steps = 0;  ///< fixed steps it ran
    double frame_ms = 0.0;    ///< from this frame's start to the next one's (pacing and waits included)
    double cpu_ms = 0.0;      ///< the main thread's work: the frame minus GPU waits and pacing
    double wait_ms = 0.0;     ///< blocked on the GPU: a free frame slot, the next drawable
    double gpu_ms = 0.0;      ///< the GPU's time for the last completed frame
    std::string label;        ///< set by the app (a benchmark's segment), written to the CSV
};

}  // namespace veach
