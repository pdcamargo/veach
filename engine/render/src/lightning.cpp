// Lightning (veach/render/lightning.hpp): the strokes' clock, their channels and the frame's flash.

#include <veach/render/lightning.hpp>

#include <veach/ecs/components.hpp>
#include <veach/ecs/phases.hpp>
#include <veach/ecs/transform.hpp>

#include "lightning_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace veach {

namespace {

std::uint32_t mix(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

/// A random number in [-1, 1) from a seed and a counter.
float signed_random(std::uint32_t seed, std::uint32_t k) {
    return static_cast<float>(mix(seed ^ mix(k * 0x9E3779B9u)) >> 8) * (2.0f / 16777216.0f) - 1.0f;
}

/// Midpoint displacement of a ↔ b `levels` deep, the offsets across `up` halving each level from `wander` x its
/// length; appends the pieces.
void displace(const math::vec3& a, const math::vec3& b, const math::vec3& up, float wander, int levels,
              std::uint32_t seed, std::uint32_t& counter, float width, std::vector<LightningSegment>& out) {
    if (levels == 0) {
        out.push_back({a, b, width});
        return;
    }
    const math::vec3 d = b - a;
    const float length = math::length(d);
    math::vec3 across = math::cross(d, up);
    if (math::dot(across, across) < 1e-8f) {
        across = math::cross(d, math::vec3(1.0f, 0.0f, 0.0f));
    }
    across = math::normalize(across);
    const math::vec3 other = math::normalize(math::cross(d, across));
    const float r0 = signed_random(seed, counter++);
    const float r1 = signed_random(seed, counter++);
    const math::vec3 mid = 0.5f * (a + b) + (across * r0 + other * r1) * (wander * length);
    displace(a, mid, up, wander * 0.95f, levels - 1, seed, counter, width, out);
    displace(mid, b, up, wander * 0.95f, levels - 1, seed, counter, width, out);
}

}  // namespace

float lightning_brightness(float age, float duration, std::uint32_t seed) {
    if (age < 0.0f || age > duration) {
        return 0.0f;
    }
    // The stepped leader: dim, growing.
    float b = 0.12f * std::clamp(age / 0.08f, 0.0f, 1.0f);
    constexpr std::array<float, 4> times{0.08f, 0.16f, 0.30f, 0.45f};
    constexpr std::array<float, 4> peaks{1.0f, 0.75f, 0.6f, 0.45f};
    for (std::size_t k = 0; k < times.size(); ++k) {
        const float at = times[k] + 0.02f * signed_random(seed, static_cast<std::uint32_t>(k) + 100u);
        if (at < duration && age >= at) {
            b = std::max(b, peaks[k] * std::exp(-(age - at) / 0.035f));
        }
    }
    b = std::max(b, 0.18f * std::exp(-age / 0.35f));  // the channel's afterglow
    return std::clamp(b * std::clamp((duration - age) / 0.12f, 0.0f, 1.0f), 0.0f, 1.0f);
}

std::vector<LightningSegment> lightning_channel(const math::vec3& top, const math::vec3& ground, const math::vec3& up,
                                                std::uint32_t seed) {
    std::vector<LightningSegment> out;
    out.reserve(320);
    std::uint32_t counter = 0;
    displace(top, ground, up, 0.12f, 7, seed, counter, 1.0f, out);
    const std::size_t trunk = out.size();
    // Branches off the upper half: down and away, a fifth to a third of the channel long, thinner.
    const float length = math::length(top - ground);
    for (std::uint32_t k = 0; k < 4; ++k) {
        const std::size_t at = static_cast<std::size_t>(
            (0.1f + 0.45f * (0.5f + 0.5f * signed_random(seed, 1000u + k))) * static_cast<float>(trunk));
        const math::vec3 start = out[std::min(at, trunk - 1)].b;
        math::vec3 away(signed_random(seed, 1100u + k), 0.0f, signed_random(seed, 1200u + k));
        away -= up * math::dot(away, up);
        if (math::dot(away, away) < 1e-6f) {
            away = math::cross(up, math::vec3(1.0f, 0.0f, 0.0f));
        }
        const float reach = length * (0.2f + 0.13f * (0.5f + 0.5f * signed_random(seed, 1300u + k)));
        const math::vec3 end = start + (math::normalize(away) * 0.6f - up * 0.8f) * reach;
        displace(start, end, up, 0.14f, 5, seed ^ (0x51u + k), counter, 0.45f, out);
    }
    return out;
}

}  // namespace veach

namespace veach::render {

void register_lightning(World& world) {
    world.component<Lightning>()
        .member(&Lightning::cloud_to_ground, "cloud_to_ground")
        .member(&Lightning::height_m, "height_m")
        .member(&Lightning::intensity, "intensity")
        .member(&Lightning::duration, "duration")
        .member(&Lightning::age, "age")
        .member(&Lightning::remove, "remove")
        .member(&Lightning::seed, "seed")
        .add<Scriptable>();
    // Each fixed step: the strokes age; the spent ones go.
    world.system<Lightning>("LightningAge")
        .kind<phase::PostSimulation>()
        .each([](Iter& it, std::size_t row, Lightning& l) {
            const World w = it.world();
            const double dt = w.has<Time>() && w.get<Time>().delta > 0.0 ? w.get<Time>().delta : 1.0 / 60.0;
            l.age += static_cast<float>(dt);
            if (l.remove && l.age > l.duration) {
                it.entity(row).destruct();
            }
        });
}

Extractor lightning_extractor() {
    return [](const World& world, RenderWorld& out) {
        if (out.views.empty()) {
            return;
        }
        const RenderView& view = out.views.front();
        RenderSpaceMap space(world, out.space);
        LightningFrame frame;
        float best = 0.0f;
        world.each([&](const Lightning& l, const FrameTransform& pose) {
            const float brightness = lightning_brightness(l.age, l.duration, l.seed) * std::max(l.intensity, 0.0f);
            if (brightness <= 0.002f) {
                return;
            }
            const std::optional<math::vec3> at = space.point(pose.frame, pose.translation);
            if (!at) {
                return;
            }
            const math::vec3 up = math::normalize(view.up);
            const math::vec3 top = *at + up * std::max(l.height_m, 1.0f);
            if (l.cloud_to_ground) {
                frame.bolts.push_back({lightning_channel(top, *at, up, l.seed), brightness});
            }
            // The flash's light: from the middle of the channel (or the flash in the cloud), 3e10 cd at its peak (a
            // bright stroke: in a daytime storm the clouds light up).
            const math::vec3 center = l.cloud_to_ground ? 0.5f * (top + *at) : top;
            const float d2 = std::max(math::dot(center - view.position, center - view.position), 1.0e4f);
            const float illuminance = 3.0e10f * brightness * (l.cloud_to_ground ? 1.0f : 0.5f) / d2;
            if (illuminance > best) {
                best = illuminance;
                frame.flash_position = center;
                frame.flash_illuminance = illuminance;
                frame.flash_spread_m = std::max(0.6f * l.height_m, 300.0f);
            }
        });
        if (frame.bolts.empty() && best <= 0.0f) {
            return;
        }
        out.emplace<LightningFrame>(std::move(frame));
    };
}

}  // namespace veach::render
