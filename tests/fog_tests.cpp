// Fog (ADR 0150, VCH-227): the state's easing, the density a Fog gives, and the extractor's forced and off cases.

#include <veach/render/fog.hpp>
#include <veach/render/renderer.hpp>

#include <doctest/doctest.h>

#include <cmath>

using namespace veach;
namespace vr = veach::render;

TEST_CASE("[fog] the state takes the first input, eases toward later ones, and jumps when told") {
    FogState s = step_fog({}, FogInput{.amount = 0.8f, .floor_m = 500.0f}, 1.0 / 60.0);
    CHECK(s.started);
    CHECK(s.amount == doctest::Approx(0.8f));
    CHECK(s.floor_m == doctest::Approx(500.0f));
    // 20 s of time constant: a minute brings it most of the way, a frame barely.
    const FogState frame = step_fog(s, FogInput{.amount = 0.0f, .floor_m = 510.0f}, 1.0 / 60.0);
    CHECK(frame.amount > 0.79f);
    FogState minute = s;
    for (int i = 0; i < 3600; ++i) {
        minute = step_fog(minute, FogInput{.amount = 0.0f, .floor_m = 510.0f}, 1.0 / 60.0);
    }
    CHECK(minute.amount < 0.8f * std::exp(-2.5f));
    CHECK(minute.floor_m == doctest::Approx(510.0f).epsilon(0.001));
    // A floor far away (the next valley) is taken at once; so is a jump.
    CHECK(step_fog(s, FogInput{.amount = 0.8f, .floor_m = 900.0f}, 1.0 / 60.0).floor_m == 900.0f);
    CHECK(step_fog(s, FogInput{.amount = 0.1f, .floor_m = 500.0f, .jump = true}, 1.0 / 60.0).amount ==
          doctest::Approx(0.1f));
}

TEST_CASE("[fog] the density at the floor goes as the amount squared over the visibility, none on a clear day") {
    const Fog fog;
    const vr::FogFrame full = vr::fog_frame(fog, 1.0f, 0.0f);
    CHECK(full.density == doctest::Approx(3.912f / fog.visibility_m));
    CHECK(full.height_m == doctest::Approx(fog.height_m));
    const vr::FogFrame half = vr::fog_frame(fog, 0.5f, 0.0f);
    const float a = (0.5f - 0.05f) / 0.95f;
    CHECK(half.density == doctest::Approx(a * a * full.density));
    CHECK(half.height_m < full.height_m);
    // Below 0.05 (a clear afternoon's) nothing at all: the pass skips it and the picture is the air's alone.
    CHECK(vr::fog_frame(fog, 0.0f, 0.0f).density == 0.0f);
    CHECK(vr::fog_frame(fog, 0.05f, 0.0f).density == 0.0f);
    CHECK(vr::fog_frame(fog, 0.05f, 0.0f).haze == 0.0f);
    CHECK(vr::fog_frame(Fog{.density = 2.0f}, 1.0f, 0.0f).density == doctest::Approx(2.0f * full.density));
}

TEST_CASE("[fog] the extractor: nothing without a Fog or when off, the state's amount, forced fields over it") {
    World world;
    world.component<Fog>();
    world.component<FogState>();
    const vr::Extractor extract = vr::fog_extractor();
    vr::RenderWorld none;
    extract(world, none);
    CHECK(none.get<vr::FogFrame>() == nullptr);

    Entity e = world.entity("fog").set(Fog{}).set(FogState{.amount = 0.6f, .floor_m = 300.0f, .started = true});
    vr::RenderWorld state;
    extract(world, state);
    REQUIRE(state.get<vr::FogFrame>() != nullptr);
    CHECK(state.get<vr::FogFrame>()->floor_m == 300.0f);
    CHECK(state.get<vr::FogFrame>()->density == doctest::Approx(vr::fog_frame(Fog{}, 0.6f, 300.0f).density));

    e.set(Fog{.amount = 1.0f, .floor_m = 0.0f});
    vr::RenderWorld forced;
    extract(world, forced);
    REQUIRE(forced.get<vr::FogFrame>() != nullptr);
    CHECK(forced.get<vr::FogFrame>()->floor_m == 0.0f);
    CHECK(forced.get<vr::FogFrame>()->density == doctest::Approx(3.912f / Fog{}.visibility_m));

    e.set(Fog{.enabled = false});
    vr::RenderWorld off;
    extract(world, off);
    CHECK(off.get<vr::FogFrame>() == nullptr);
}
