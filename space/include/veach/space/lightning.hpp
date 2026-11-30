#pragma once

// The storms' lightning (docs/specs/clouds/spec.md, ADR 0143, VCH-202): where the weather the clouds draw has a storm,
// strokes strike around the camera, in the cloud and to the ground, as veach::Lightning entities (the engine draws the
// channel and the flash). Visual tier, driven by the canonical storm (and the forced layer): the strikes are a
// counter hash of the place's cell and the half-second, so the same run sees the same strikes, but nothing in the
// simulation reads them. Each strike carries its thunder for games: when it is heard at the camera and how loud.
//
//   world.each([](const veach::space::Thunder& t) { if (t.heard && !played(t)) play_thunder(t.loudness); });

#include <veach/veach.hpp>

#include <cstdint>

namespace veach::space {

/// On any one entity: the storms' lightning around the camera. Without one, these defaults. Scriptable.
struct StormLightning {
    bool enabled = true;
    double rate = 1.0;          ///< strikes, times this (a full storm: about one a minute per 4 km² cell)
    double radius = 15000.0;    ///< m around the camera where strikes happen
    double ground_share = 0.3;  ///< the share of strokes that reach the ground (the rest stay in the cloud)
};

/// Next to a stroke's veach::Lightning, for games (written by the module; never write it). The stroke's entity stays
/// until two seconds after its thunder is heard. Scriptable.
struct Thunder {
    std::int64_t tick = 0;    ///< universe tick of the stroke
    double distance_m = 0.0;  ///< from the camera when it struck
    double delay_s = 0.0;     ///< seconds until it is heard (sound at 343 m/s)
    double loudness = 0.0;    ///< 0 to 1: a clap overhead is 1, a rumble 15 km away about 0.05
    bool cloud_to_ground = false;
    bool heard = false;  ///< true from the tick it reaches the camera
};

}  // namespace veach::space
