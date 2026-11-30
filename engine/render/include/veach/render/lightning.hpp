#pragma once

// Lightning (docs/specs/clouds/spec.md, ADR 0143, VCH-202): a stroke as an entity. Cloud-to-ground strokes draw a
// jagged, branching channel from the cloud base to the ground; every stroke, in the cloud or to the ground, lights the
// clouds around it from inside and the scene with a flicker of return strokes. Visual tier: what the simulation reads
// about a storm is the weather's (ADR 0043); a module that knows the weather spawns the strokes (the space toolbox,
// from its storms, with the thunder's timing for games), and a game may spawn its own:
//
//   world.entity().child_of(frame).set(veach::Transform{.translation = ground_point})
//        .set(veach::Lightning{.height_m = 1200.0f});
//
// The renderer module advances `age` each fixed step and removes the entity once `duration` has passed (with
// `remove = true`).

#include <veach/core/math.hpp>
#include <veach/render/renderer.hpp>

#include <cstdint>
#include <vector>

namespace veach {

/// A lightning stroke at its entity's position: the ground point it strikes (cloud to ground) or the middle of the
/// flash (in the cloud). Scriptable.
struct Lightning {
    bool cloud_to_ground = true;
    float height_m = 1500.0f;  ///< up from the entity to where the channel leaves the cloud (the base); in-cloud: up
                               ///< to the flash's center
    float intensity = 1.0f;    ///< 1: a typical stroke
    float duration = 0.7f;     ///< s of light: a leader, three or four return strokes and their afterglow
    float age = 0.0f;          ///< s since it started; the module advances it
    bool remove = true;        ///< the module removes the entity once age passes duration (false: keep it, dark)
    std::uint32_t seed = 0;    ///< the channel's shape
};

/// How bright a stroke is `age` s into it, 0 to 1: a dim leader, then return strokes at 0.08, 0.16, 0.3 and 0.45 s,
/// each a flash that decays within a few hundredths of a second, over a fading glow. Pure (the GPU never needs it).
[[nodiscard]] float lightning_brightness(float age, float duration, std::uint32_t seed);

/// One straight piece of a channel, render space (camera-relative is not assumed).
struct LightningSegment {
    math::vec3 a{0.0f};
    math::vec3 b{0.0f};
    float width = 1.0f;  ///< share of the main channel's width (branches are thinner)
};

/// The channel of a cloud-to-ground stroke from `top` down to `ground`, along `up`: midpoint displacement seven levels
/// deep (128 pieces), wandering a few percent of its length, with branches off its upper half. The same seed gives
/// the same channel every frame. Pure.
[[nodiscard]] std::vector<LightningSegment> lightning_channel(const math::vec3& top, const math::vec3& ground,
                                                              const math::vec3& up, std::uint32_t seed);

}  // namespace veach

namespace veach::render {

/// This frame's lightning (RenderWorld::emplace<LightningFrame>): every channel to draw, and the brightest flash for
/// the light it casts (the SkyFrame's flash block).
struct LightningFrame {
    struct Bolt {
        std::vector<LightningSegment> segments;  ///< render space
        float brightness = 0.0f;                 ///< 0 to 1 now, times its intensity
    };
    std::vector<Bolt> bolts;
    math::vec3 flash_position{0.0f};  ///< render space: the brightest flash's light
    float flash_illuminance = 0.0f;   ///< lux at the camera from it
    float flash_spread_m = 1000.0f;   ///< how far through the cloud its glow reaches
};

/// The renderer's "lightning" extractor (the Lightning components); none when no stroke is lit.
[[nodiscard]] Extractor lightning_extractor();

}  // namespace veach::render
