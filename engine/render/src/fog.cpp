// Fog (veach/render/fog.hpp, ADR 0150).

#include <veach/render/fog.hpp>

#include <veach/core/log.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/phases.hpp>
#include <veach/ecs/services.hpp>
#include <veach/render/renderer.hpp>

#include "fog_internal.hpp"

#include <algorithm>
#include <cmath>

namespace veach {

namespace {

/// The amount's time constant (s): a dawn fog forms and lifts over minutes of the day, never between two frames.
constexpr double amount_tau_s = 20.0;
/// The floor's (s): it is world-anchored already; this only smooths the source's lattice steps.
constexpr double floor_tau_s = 3.0;
constexpr float unset_floor = -1.0e8f;

}  // namespace

FogState step_fog(FogState state, const FogInput& input, double seconds) {
    if (input.jump || !state.started) {
        state.amount = std::clamp(input.amount, 0.0f, 1.0f);
        state.floor_m = input.floor_m;
        state.started = true;
        return state;
    }
    const auto ease = [&](float from, float to, double tau) {
        const double k = 1.0 - std::exp(-std::max(seconds, 0.0) / tau);
        return static_cast<float>(from + (to - from) * k);
    };
    state.amount = std::clamp(ease(state.amount, input.amount, amount_tau_s), 0.0f, 1.0f);
    // A floor many meters away (a flight over a ridge to the next valley) moves at once: easing it would sweep the
    // layer through the air in view.
    state.floor_m = std::abs(input.floor_m - state.floor_m) > 200.0f ? input.floor_m
                                                                     : ease(state.floor_m, input.floor_m, floor_tau_s);
    return state;
}

}  // namespace veach

namespace veach::render {

namespace {

constexpr float fog_threshold = 0.05f;

}  // namespace

FogFrame fog_frame(const Fog& settings, float amount, float floor_m) {
    FogFrame f;
    // Below an amount of 0.05 there is no fog (the clear day's air is the atmosphere's alone, and the pass skips it).
    const float a = std::clamp((amount - fog_threshold) / (1.0f - fog_threshold), 0.0f, 1.0f);
    const float density = std::max(settings.density, 0.0f);
    f.density = density * (a * a) * 3.912f / std::max(settings.visibility_m, 1.0f);
    // A thin fog hugs the ground; a thick one stands higher.
    f.height_m = std::max(settings.height_m, 0.5f) * (0.45f + 0.55f * a);
    f.floor_m = floor_m;
    f.mist = std::clamp(settings.mist, 0.0f, 1.0f);
    f.mist_m = std::max(settings.mist_m, 1.0f);
    // The haze the fog leaves higher: a whitening of the distance, about 40 km of visibility at an amount of 1 (the
    // air's own haze adds to it).
    f.haze = density * std::max(settings.haze, 0.0f) * (3.912f / 30000.0f) * (0.75f * a);
    f.haze_height_m = 250.0f + 350.0f * a;
    f.albedo = math::clamp(settings.color, math::vec3(0.0f), math::vec3(1.0f));
    f.g = std::clamp(settings.glow, 0.0f, 0.95f);
    return f;
}

void register_fog(World& world) {
    world.component<Fog>()
        .member(&Fog::enabled, "enabled")
        .member(&Fog::amount, "amount")
        .member(&Fog::floor_m, "floor_m")
        .member(&Fog::visibility_m, "visibility_m")
        .member(&Fog::height_m, "height_m")
        .member(&Fog::density, "density")
        .member(&Fog::mist, "mist")
        .member(&Fog::mist_m, "mist_m")
        .member(&Fog::haze, "haze")
        .member(&Fog::color, "color")
        .member(&Fog::glow, "glow")
        .member(&Fog::speed, "speed")
        .add<Scriptable>();
    world.component<FogState>()
        .member(&FogState::amount, "amount")
        .member(&FogState::floor_m, "floor_m")
        .member(&FogState::started, "started")
        .add<Scriptable>();
    auto system = std::make_shared<FogSystem>();
    if (Services* registry = find_services(world)) {
        registry->provide<FogSystem>(*system);
    }
    // Each fixed step: the source's fog (or the component's forced fields) moves the state, kept on the Fog entity; a
    // world without one gets one once a source has fog to give.
    world.system("FogStep").kind<phase::PostSimulation>().immediate().run([system](Iter& it) {
        World w = it.world();
        Entity owner;
        w.each([&](Entity e, const Fog&) {
            if (!owner) {
                owner = e;
            }
        });
        std::optional<FogInput> input;
        if (FogSource* source = system->source()) {
            input = source->sample(w);
        }
        if (!owner) {
            if (!input) {
                return;
            }
            owner = w.entity("fog").set(Fog{});
        }
        const Fog settings = owner.get<Fog>();
        FogInput in = input.value_or(FogInput{});
        if (settings.amount >= 0.0f) {
            in.amount = settings.amount;
        }
        if (settings.floor_m > unset_floor) {
            in.floor_m = settings.floor_m;
        }
        FogState state = owner.has<FogState>() ? owner.get<FogState>() : FogState{};
        const double fixed = w.has<Time>() && w.get<Time>().delta > 0.0 ? w.get<Time>().delta : 1.0 / 60.0;
        state = step_fog(state, in, fixed * std::max(settings.speed, 0.0f));
        owner.set(state);
        if (w.has<Time>() && w.get<Time>().fixed_step % 600 == 100) {
            log::debug("render", "fog: amount {:.2f} (wanted {:.2f}), floor {:.0f} m", state.amount, in.amount,
                       state.floor_m);
        }
    });
}

Extractor fog_extractor() {
    return [](const World& world, RenderWorld& out) {
        const Fog* settings = nullptr;
        const FogState* state = nullptr;
        world.each([&](Entity e, const Fog& f) {
            if (settings == nullptr) {
                settings = &f;
                state = e.try_get<FogState>();
            }
        });
        if (settings == nullptr || !settings->enabled) {
            return;
        }
        float amount = state != nullptr ? state->amount : 0.0f;
        float floor_m = state != nullptr ? state->floor_m : 0.0f;
        if (settings->amount >= 0.0f) {
            amount = settings->amount;
        }
        if (settings->floor_m > unset_floor) {
            floor_m = settings->floor_m;
        }
        const FogFrame f = fog_frame(*settings, amount, floor_m);
        if (f.density <= 0.0f && f.haze <= 0.0f) {
            return;
        }
        out.emplace<FogFrame>(f);
    };
}

}  // namespace veach::render
