// Render interpolation between fixed steps (docs/specs/render-interpolation/spec.md, ADR 0138, VCH-194).

#include "support/test_support.hpp"

#include <veach/core/time.hpp>
#include <veach/ecs/frames.hpp>
#include <veach/ecs/interpolation.hpp>
#include <veach/runtime/engine.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstring>

using namespace veach;

namespace {

World make_world() {
    World world;
    world.import<CoreModule>();
    return world;
}

math::quat about_y(float angle) {
    return math::angleAxis(angle, math::vec3(0.0f, 1.0f, 0.0f));
}

/// One fixed step as the engine runs it: the pose written, propagated, recorded.
void step(World& world, PoseInterpolation& interpolation, std::uint64_t n, Entity e, const Transform& t) {
    e.set(t);
    propagate_transforms(world);
    interpolation.record_step(world, n);
}

bool bitwise(const FrameTransform& a, const FrameTransform& b) {
    return std::memcmp(&a.translation, &b.translation, sizeof(a.translation)) == 0 &&
           std::memcmp(&a.basis, &b.basis, sizeof(a.basis)) == 0 && a.frame == b.frame;
}

}  // namespace

TEST_CASE("[interp.AC1] blend: translation in double, rotation by slerp, scale by lerp; the ends exactly") {
    FrameTransform a;
    a.translation = {1.0e7, 0.0, 0.0};
    a.basis = math::mat3_cast(about_y(0.0f)) * 2.0f;
    FrameTransform b;
    b.translation = {1.0e7 + 2.0, 4.0, 0.0};
    b.basis = math::mat3_cast(about_y(1.0f)) * 4.0f;
    const FrameTransform mid = blend(a, b, 0.25);
    CHECK(mid.translation.x == doctest::Approx(1.0e7 + 0.5).epsilon(1e-15));
    CHECK(mid.translation.y == doctest::Approx(1.0));
    CHECK(math::length(mid.basis[0]) == doctest::Approx(2.5f));
    CHECK(math::angle(mid.rotation()) == doctest::Approx(0.25f).epsilon(1e-4));
    CHECK(math::length(blend(a, b, 0.0).translation - a.translation) == 0.0);
    CHECK(math::length(blend(a, b, 1.0).translation - b.translation) == 0.0);
}

TEST_CASE("[interp.AC2] poses between two steps by alpha, the stepped ones back after; moved or snapped poses kept") {
    World world = make_world();
    PoseInterpolation interpolation;
    Entity craft = world.entity("craft");
    Entity teleported = world.entity("teleported");
    step(world, interpolation, 1, craft, {.translation = {0.0, 0.0, 0.0}});
    teleported.set(Transform{.translation = {0.0, 0.0, 0.0}});
    propagate_transforms(world);
    interpolation.record_step(world, 1);
    craft.set(Transform{.translation = {2.0, 0.0, 0.0}, .rotation = about_y(0.2f)});
    teleported.set(Transform{.translation = {5000.0, 0.0, 0.0}});
    propagate_transforms(world);
    interpolation.record_step(world, 2);
    const FrameTransform last = craft.get<FrameTransform>();

    CHECK(interpolation.apply(world, 0.25, {}) == 1);  // the teleport snapped
    CHECK(craft.get<FrameTransform>().translation.x == doctest::Approx(0.5));
    CHECK(math::angle(craft.get<FrameTransform>().rotation()) == doctest::Approx(0.05f).epsilon(1e-3));
    CHECK(teleported.get<FrameTransform>().translation.x == 5000.0);
    interpolation.restore(world);
    CHECK(bitwise(craft.get<FrameTransform>(), last));

    // A pose moved after the step (a per-frame system) is shown as it is.
    craft.set(Transform{.translation = {3.0, 0.0, 0.0}});
    propagate_transforms(world);
    CHECK(interpolation.apply(world, 0.5, {}) == 0);
    CHECK(craft.get<FrameTransform>().translation.x == 3.0);
    interpolation.restore(world);

    // alpha 1 is the last step: nothing to blend.
    CHECK(interpolation.apply(world, 1.0, {}) == 0);
}

TEST_CASE("[interp.AC3] frames blend too, and frame_pose sees it; a pose that changed frame snaps") {
    World world = make_world();
    PoseInterpolation interpolation;
    Entity orbit = world.entity("orbit").set(ReferenceFrame{.position = {100.0, 0.0, 0.0}});
    Entity other = world.entity("other").set(ReferenceFrame{});
    Entity probe = world.entity("probe").child_of(orbit).set(Transform{});
    propagate_transforms(world);
    interpolation.record_step(world, 7);
    orbit.set(ReferenceFrame{.position = {110.0, 0.0, 0.0}, .orientation = math::dquat(about_y(0.4f))});
    probe.child_of(other);  // moves to another frame this step
    propagate_transforms(world);
    interpolation.record_step(world, 8);

    CHECK(interpolation.apply(world, 0.5, {}) == 1);
    const Result<FramePose> pose = frame_pose(world, orbit, Entity{});
    REQUIRE(pose);
    CHECK(pose->position.x == doctest::Approx(105.0));
    CHECK(probe.get<FrameTransform>().frame == other.id());
    interpolation.restore(world);
    const Result<FramePose> back = frame_pose(world, orbit, Entity{});
    REQUIRE(back);
    CHECK(back->position.x == 110.0);
}

TEST_CASE("[interp.AC4] render_tick and render_elapsed: the last step without blending, the step before plus alpha") {
    World world = make_world();
    world.set(Time{.frame = 10, .fixed_step = 10, .delta = fixed_delta_seconds, .elapsed = 10.0 * fixed_delta_seconds});
    CHECK(render_tick(world).first == 10);
    CHECK(render_tick(world).second == 0.0);
    CHECK(render_elapsed(world) == doctest::Approx(10.0 / 60.0));
    world.set(RenderTime{.alpha = 0.25, .elapsed = 9.25 / 60.0, .delta = 0.5 / 60.0, .frame = 10});
    CHECK(render_tick(world).first == 9);
    CHECK(render_tick(world).second == 0.25);
    CHECK(render_elapsed(world) == doctest::Approx(9.25 / 60.0));
}

TEST_CASE("[interp.AC5] headless runs show the last step: alpha 1, the render time the simulation's") {
    test::TempProject project("interpolation");
    Engine engine(test::headless_config(project.path(), {}, 3));
    REQUIRE(engine.init().has_value());
    REQUIRE(engine.start().has_value());
    for (int i = 0; i < 3; ++i) {
        static_cast<void>(engine.frame());
        const RenderTime& shown = engine.world().get<RenderTime>();
        CHECK(shown.alpha == 1.0);
        CHECK(shown.elapsed == engine.world().get<Time>().elapsed);
        CHECK(shown.delta == doctest::Approx(fixed_delta_seconds));
    }
    engine.shutdown();
}
