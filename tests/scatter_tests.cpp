// The scatter (docs/specs/scatter/spec.md, ADR 0124): canonical placement per cell, cover and canopy placement, the
// grid, edits and the journal. The committed hashes run on the macOS gate and on Windows CI: the same seed, layers and
// ground must place the same instances, bit for bit, on both.

#include "support/test_support.hpp"

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>
#include <veach/nature/scatter.hpp>
#include <veach/physics/module.hpp>
#include <veach/platform/clock.hpp>
#include <veach/render/impostors.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/runtime/scatter.hpp>
#include <veach/veach.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <set>
#include <vector>

using namespace veach;

namespace {

constexpr double radius = 60'000.0;

/// A canonical test ground: rolling hills from dmath (+ - * / and sin only), and two layers' weights: the first
/// grows on gentle slopes, the second everywhere.
class TestGround final : public ScatterSource {
public:
    /// `rocks_collide`: the rocks layer's boulders get colliders too (0.5 to 2 m: the smallest under min_size_m).
    explicit TestGround(bool rocks_collide = false) {
        ScatterLayerSpec trees;
        trees.name = "test/trees";
        trees.placement = {.id = hash_id(trees.name),
                           .density = 0.03,
                           .spacing_m = 4.5,
                           .cluster_m = 400.0,
                           .cluster_cover = 0.5,
                           .items = {{.weight = 2.0, .size_m = {8.0, 14.0}, .variants = 3},
                                     {.weight = 1.0, .size_m = {10.0, 18.0}, .variants = 2}}};
        trees.items = {{.preset = "veach:oak", .collides = true}, {.preset = "veach:spruce", .collides = true}};
        ScatterLayerSpec rocks;
        rocks.name = "test/rocks";
        rocks.placement = {.id = hash_id(rocks.name),
                           .density = 0.01,
                           .spacing_m = 5.0,
                           .items = {{.weight = 1.0, .size_m = {0.5, 2.0}, .align = 1.0, .sink_m = 0.2}}};
        rocks.items = {{.preset = "veach:boulder", .collides = rocks_collide}};
        ScatterLayerSpec grass;
        grass.name = "test/grass";
        grass.placement = {.id = hash_id(grass.name),
                           .density = 1.5,
                           .spacing_m = 0.6,
                           .cover = true,
                           .items = {{.weight = 1.0, .size_m = {0.8, 1.2}}, {.weight = 1.0, .size_m = {0.8, 1.2}}}};
        grass.items = {{.preset = "veach:meadow"}, {.preset = "veach:meadow"}};
        layers_ = {trees, rocks, grass};
    }
    [[nodiscard]] double radius_m() const override { return radius; }
    [[nodiscard]] std::uint64_t seed() const override { return 42; }
    [[nodiscard]] std::span<const ScatterLayerSpec> layers() const override { return layers_; }
    void radii(std::span<const math::dvec3> directions, std::span<double> out) const override {
        for (std::size_t i = 0; i < directions.size(); ++i) {
            const math::dvec3& d = directions[i];
            out[i] = radius + 40.0 * dmath::sin(d.x * 300.0) * dmath::sin(d.z * 270.0) + 8.0 * dmath::sin(d.y * 2100.0);
        }
    }
    void weights(const nature::ScatterCell&, std::span<const nature::ScatterPoint> points, std::size_t layer_count,
                 std::span<double> out) const override {
        for (std::size_t i = 0; i < points.size(); ++i) {
            for (std::size_t l = 0; l < layer_count; ++l) {
                out[i * layer_count + l] = l == 0 ? std::clamp(1.0 - points[i].slope / 0.15, 0.0, 1.0) : 1.0;
            }
        }
    }

private:
    std::vector<ScatterLayerSpec> layers_;
};

std::vector<nature::ScatterLayer> placement(const TestGround& g) {
    std::vector<nature::ScatterLayer> out;
    for (const ScatterLayerSpec& l : g.layers()) {
        out.push_back(l.placement);
    }
    return out;
}

}  // namespace

TEST_CASE("[scatter.AC1] placement is a pure function of the seed, the layers and the ground (committed hashes)") {
    const TestGround ground;
    const auto layers = placement(ground);
    const nature::ScatterGrid grid(radius, 64.0);
    const nature::ScatterCell cell = grid.cell_of(math::normalize(math::dvec3(0.3, 0.8, -0.2)));
    const std::vector<nature::ScatterInstance> a = nature::place(grid, cell, layers, ground, ground.seed());
    const std::vector<nature::ScatterInstance> b = nature::place(grid, cell, layers, ground, ground.seed());
    REQUIRE_FALSE(a.empty());
    CHECK(nature::instances_hash(a) == nature::instances_hash(b));
    std::printf("scatter AC1: %zu instances, hash %016llx\n", a.size(),
                static_cast<unsigned long long>(nature::instances_hash(a)));
    CHECK(nature::instances_hash(a) == 0x61da4a8163065ed4ull);
    // Another seed is another forest.
    CHECK(nature::instances_hash(nature::place(grid, cell, layers, ground, 43)) != nature::instances_hash(a));
}

TEST_CASE("[scatter.AC2] instance ids are unique and every instance stands on the ground, inside its cell") {
    const TestGround ground;
    const auto layers = placement(ground);
    const nature::ScatterGrid grid(radius, 64.0);
    std::set<std::uint64_t> ids;
    std::size_t count = 0;
    for (const nature::ScatterCell& c : grid.cells_near(math::dvec3(0.0, radius, 0.0), 200.0)) {
        for (const nature::ScatterInstance& s : nature::place(grid, c, layers, ground, ground.seed())) {
            ids.insert(s.id);
            ++count;
            const math::dvec3 dir = math::normalize(s.position);
            std::array<double, 1> r{};
            ground.radii(std::span(&dir, 1), r);
            const double sink = s.layer == 1 ? 0.2 : 0.0;
            CHECK(std::abs(math::length(s.position) - (r[0] - sink)) < 0.05);
            CHECK(grid.cell_of(dir) == c);
        }
    }
    CHECK(count > 100);
    CHECK(ids.size() == count);
}

TEST_CASE("[scatter.AC3] density: a flat, full-weight layer places about density x area") {
    const TestGround ground;
    auto layers = placement(ground);
    const nature::ScatterGrid grid(radius, 64.0);
    std::size_t rocks = 0;
    double area = 0.0;
    for (const nature::ScatterCell& c : grid.cells_near(math::dvec3(radius, 0.0, 0.0), 400.0)) {
        area += grid.cell_m() * grid.cell_m();
        for (const nature::ScatterInstance& s : nature::place(grid, c, layers, ground, ground.seed())) {
            rocks += s.layer == 1 ? 1 : 0;
        }
    }
    const double expected = 0.01 * area;
    CHECK(static_cast<double>(rocks) > 0.8 * expected);
    CHECK(static_cast<double>(rocks) < 1.2 * expected);
}

TEST_CASE("[scatter.AC4] the grid: a cell's center is in that cell, cells near a point are near it") {
    const nature::ScatterGrid grid(radius, 64.0);
    CHECK(std::abs(grid.cell_m() - 64.0) < 1.0);
    for (std::uint8_t face = 0; face < 6; ++face) {
        const nature::ScatterCell c{face, grid.cells_per_edge() / 3, grid.cells_per_edge() - 1};
        CHECK(grid.cell_of(grid.direction(c, 0.5, 0.5)) == c);
    }
    // Across a cube edge: cells from both faces.
    const math::dvec3 edge = math::normalize(math::dvec3(1.0, 1.0, 0.0)) * radius;
    std::set<std::uint8_t> faces;
    for (const nature::ScatterCell& c : grid.cells_near(edge, 150.0)) {
        faces.insert(c.face);
        CHECK(math::length(grid.direction(c, 0.5, 0.5) * radius - edge) < 150.0 + grid.cell_m());
    }
    CHECK(faces.size() == 2);
}

TEST_CASE("[scatter.AC5] ground cover and far canopies are deterministic (committed hashes)") {
    const TestGround ground;
    const auto layers = placement(ground);
    const nature::ScatterGrid grid(radius, 64.0);
    const nature::ScatterCell cell = grid.cell_of(math::normalize(math::dvec3(0.3, 0.8, -0.2)));
    const auto cover = nature::place_cover(grid, cell, layers, 2, ground, ground.seed());
    CHECK(cover.size() > 2000);
    std::printf("scatter AC5: %zu clumps, hash %016llx\n", cover.size(),
                static_cast<unsigned long long>(nature::instances_hash(cover)));
    CHECK(nature::instances_hash(cover) == 0x6c1effb3a2f2b758ull);
    const nature::ScatterGrid regions(radius, 256.0);
    const auto blobs = nature::place_canopy(regions, regions.cell_of(math::normalize(math::dvec3(0.3, 0.8, -0.2))),
                                            layers, ground, ground.seed());
    CHECK_FALSE(blobs.empty());
    std::uint64_t h = hash(0xB10Bu, blobs.size());
    for (const nature::CanopyBlob& b : blobs) {
        h = hash(h, std::bit_cast<std::uint64_t>(b.base.x), std::bit_cast<std::uint64_t>(b.base.y),
                 std::bit_cast<std::uint64_t>(b.base.z), std::bit_cast<std::uint64_t>(b.radius_m), b.item);
    }
    std::printf("scatter AC5: %zu crowns, hash %016llx\n", blobs.size(), static_cast<unsigned long long>(h));
    CHECK(h == 0x3b996c727291f000ull);
}

TEST_CASE("[scatter.AC6] a harvest is a canonical edit: the instance is gone from every query, the journal hashes") {
    test::TempProject project("scatter-module");
    project.write("veach.project.json", R"({"name": "scatter"})");
    Engine engine(test::headless_config(project.path(), {}, 0));  // the null RHI
    engine.import<NatureModule>();
    engine.import<ScatterModule>();
    REQUIRE(engine.init().has_value());
    World& world = engine.world();
    auto& bodies = services(world).get<ScatterBodies>();
    const Entity frame = world.entity("planet");
    bodies.add(frame, std::make_shared<TestGround>());
    const math::dvec3 here(0.0, radius, 0.0);
    bodies.place_now(frame, here, 120.0);
    const std::vector<nature::ScatterInstance> before = bodies.near(frame, here, 100.0);
    REQUIRE_FALSE(before.empty());
    const std::uint64_t id = before.front().id;
    REQUIRE(bodies.remove_instance(frame, id, 7));
    REQUIRE(bodies.remove_instance(frame, id, 8));  // idempotent: one edit
    CHECK(bodies.journal(frame).size() == 1);
    for (const nature::ScatterInstance& s : bodies.near(frame, here, 100.0)) {
        CHECK(s.id != id);
    }
    // Placed again (the cell evicted and revisited), it stays removed.
    bodies.add(frame, std::make_shared<TestGround>());
    bodies.place_now(frame, here, 120.0);
    for (const nature::ScatterInstance& s : bodies.near(frame, here, 100.0)) {
        CHECK(s.id != id);
    }
    std::printf("scatter AC6: journal hash %016llx\n", static_cast<unsigned long long>(bodies.journal_hash(frame)));
    CHECK(bodies.journal_hash(frame) == 0x6daf3031735a2125ull);
    CHECK_FALSE(bodies.remove_instance(world.entity("nowhere"), id, 9));
}

namespace {

/// A fresh engine at the test ground with a physics scene in its frame, for the scatter.AC8 runs.
struct ColliderRun {
    test::TempProject project{"scatter-colliders"};
    std::unique_ptr<Engine> engine;
    Entity frame;
    physics::SceneId scene{};
    ScatterBodies* bodies = nullptr;
    physics::PhysicsWorld* physics = nullptr;

    explicit ColliderRun(bool rocks_collide = false) {
        project.write("veach.project.json", R"({"name": "scatter"})");
        engine = std::make_unique<Engine>(test::headless_config(project.path(), {}, 0));  // the null RHI
        engine->import<PhysicsModule>();
        engine->import<NatureModule>();
        engine->import<ScatterModule>();
        REQUIRE(engine->init().has_value());
        World& world = engine->world();
        bodies = &services(world).get<ScatterBodies>();
        physics = &physics_world(world);
        frame = world.entity("planet");
        bodies->add(frame, std::make_shared<TestGround>(rocks_collide));
        scene = *physics->create_scene({.name = "pad", .frame = {.frame = frame.id()}, .origin = {0.0, radius, 0.0}});
    }
};

}  // namespace

TEST_CASE("[scatter.AC8] colliders along the probes' paths: canonical, ahead of a fast probe, gone when harvested") {
    // A spot in a forest of the test ground, from a scout that places the cells first.
    const math::dvec3 here = [] {
        ColliderRun scout;
        const math::dvec3 top(0.0, radius, 0.0);
        scout.bodies->place_now(scout.frame, top, 1500.0);
        std::size_t best = 0;
        math::dvec3 out = top;
        for (const nature::ScatterInstance& s : scout.bodies->near(scout.frame, top, 1500.0)) {
            const auto trees = std::ranges::count_if(scout.bodies->near(scout.frame, s.position, 30.0),
                                                     [](const nature::ScatterInstance& n) { return n.layer == 0; });
            if (s.layer == 0 && static_cast<std::size_t>(trees) > best) {
                best = static_cast<std::size_t>(trees);
                out = s.position + s.up * 1.0;
            }
        }
        return out;
    }();
    ColliderRun run;
    const auto collides_near = [&](const math::dvec3& at, double r) {
        std::set<std::uint64_t> ids;
        for (const nature::ScatterInstance& s : run.bodies->near(run.frame, at, r)) {
            if (s.layer == 0) {  // the trees collide; the rocks and the grass of the test ground do not
                ids.insert(s.id);
            }
        }
        return ids;
    };

    // At rest: every tree within 30 m, none farther; the cells placed on the spot (no stream ran).
    const std::array<ScatterProbe, 1> still{{{.position = here}}};
    const ScatterColliderStats first = run.bodies->update_colliders(run.frame, *run.physics, run.scene, still);
    CHECK(first.cells_placed > 0);
    const std::vector<std::uint64_t> ids = run.bodies->collider_ids(run.frame);
    const std::set<std::uint64_t> expected = collides_near(here, 30.0);
    REQUIRE_FALSE(expected.empty());
    CHECK(std::set<std::uint64_t>(ids.begin(), ids.end()) == expected);
    CHECK(std::ranges::is_sorted(ids));
    CHECK(first.colliders == expected.size());
    CHECK(run.physics->scene_info(run.scene).bodies == expected.size());
    // A ray across a trunk 1.5 m over its foot hits its collider.
    std::optional<nature::ScatterInstance> tree;
    for (const nature::ScatterInstance& s : run.bodies->near(run.frame, here, 30.0)) {
        if (s.id == *expected.begin()) {
            tree = s;
        }
    }
    REQUIRE(tree.has_value());
    const math::dvec3 side = math::normalize(math::cross(tree->up, math::dvec3(1.0, 0.0, 0.0)));
    const math::dvec3 from = tree->position + tree->up * 1.5 - side * 3.0 - run.physics->origin_at(run.scene);
    run.physics->step();
    CHECK(run.physics->cast_ray(run.scene, from, math::vec3(side * 6.0), physics::RayFilter::static_only));

    // Again: nothing changes (no flicker, no work).
    const ScatterColliderStats again = run.bodies->update_colliders(run.frame, *run.physics, run.scene, still);
    CHECK(again.added == 0);
    CHECK(again.removed == 0);
    CHECK(again.cells_placed == 0);

    // A probe at 100 m/s promotes the trees along the next second of its path, 100 m ahead, not behind it.
    const math::dvec3 east(1.0, 0.0, 0.0);
    const std::array<ScatterProbe, 1> fast{{{.position = here, .velocity = east * 100.0}}};
    run.bodies->update_colliders(run.frame, *run.physics, run.scene, fast);
    const std::vector<std::uint64_t> moving = run.bodies->collider_ids(run.frame);
    run.bodies->place_now(run.frame, here, 200.0);
    const std::set<std::uint64_t> ahead = collides_near(here + east * 90.0, 10.0);
    const std::set<std::uint64_t> behind = collides_near(here - east * 90.0, 10.0);
    REQUIRE_FALSE(ahead.empty());
    REQUIRE_FALSE(behind.empty());
    for (const std::uint64_t id : ahead) {
        CHECK(std::ranges::binary_search(moving, id));
    }
    for (const std::uint64_t id : behind) {
        CHECK_FALSE(std::ranges::binary_search(moving, id));
    }

    // Harvested: its collider goes on the next update.
    REQUIRE(run.bodies->remove_instance(run.frame, *expected.begin(), 3));
    run.bodies->update_colliders(run.frame, *run.physics, run.scene, still);
    CHECK_FALSE(std::ranges::binary_search(run.bodies->collider_ids(run.frame), *expected.begin()));

    // The frame's ScatterCollision off: every collider goes.
    run.frame.set(ScatterCollision{.enabled = false});
    const ScatterColliderStats off = run.bodies->update_colliders(run.frame, *run.physics, run.scene, still);
    CHECK(off.colliders == 0);
    CHECK(run.physics->scene_info(run.scene).bodies == 0);

    // The same probes in fresh engines make the same colliders in the same order.
    ColliderRun a;
    ColliderRun b;
    for (ColliderRun* r : {&a, &b}) {
        r->bodies->update_colliders(r->frame, *r->physics, r->scene, fast);
    }
    CHECK(a.bodies->collider_ids(a.frame) == b.bodies->collider_ids(b.frame));

    // A craft-sized box at 100 m/s at a trunk 150 m ahead, the colliders updated along its path each step: the trunk
    // is there before it arrives, and the box stops at the bark instead of tunneling (1.7 m a step, 4 m deep).
    // A tree with 150 m of clear approach (no other tree within 5 m of the line), so it is the trunk the box meets.
    run.bodies->place_now(run.frame, here, 700.0);
    const std::vector<nature::ScatterInstance> forest = run.bodies->near(run.frame, here, 700.0);
    std::optional<nature::ScatterInstance> mark;
    math::dvec3 dir{0.0};
    for (const nature::ScatterInstance& t : forest) {
        const math::dvec3 d = math::normalize(math::cross(t.up, math::dvec3(0.0, 0.0, 1.0)));
        if (t.layer != 0 || math::length(t.position - here) > 500.0) {
            continue;
        }
        const bool clear = std::ranges::none_of(forest, [&](const nature::ScatterInstance& o) {
            const double k = math::dot(o.position - t.position, d);
            return o.layer == 0 && o.id != t.id && k > -155.0 && k < 3.0 &&
                   math::length((o.position - t.position) - d * k) < 5.0;
        });
        if (clear) {
            mark = t;
            dir = d;
            break;
        }
    }
    REQUIRE(mark.has_value());
    ColliderRun fly;
    const math::dvec3 aim = mark->position + mark->up * 2.0;
    const auto box =
        fly.physics->add_body(fly.scene, {.shape = physics::Shape::box(math::vec3(2.0f, 1.0f, 2.0f)),
                                          .position = aim - dir * 150.0 - fly.physics->origin_at(fly.scene),
                                          .linear_velocity = dir * 100.0,
                                          .linear_damping = 0.0f,
                                          .max_linear_velocity = 1000.0f,
                                          .mass = 20'000.0,
                                          .allow_sleeping = false,
                                          .lock_rotation = true,
                                          .gravity = false});
    REQUIRE(box.has_value());
    double ahead_of_trunk = -1e9;
    bool promoted_early = false;
    for (int i = 0; i < 180; ++i) {
        const physics::BodyMotion m = fly.physics->motion(*box);
        const std::array<ScatterProbe, 1> probe{{{.position = m.position, .velocity = m.velocity}}};
        fly.bodies->update_colliders(fly.frame, *fly.physics, fly.scene, probe);
        if (math::length(m.position - aim) > 60.0 &&
            std::ranges::binary_search(fly.bodies->collider_ids(fly.frame), mark->id)) {
            promoted_early = true;
        }
        fly.physics->step();
        ahead_of_trunk = std::max(ahead_of_trunk, math::dot(fly.physics->motion(*box).position - aim, dir));
    }
    const double speed = math::length(fly.physics->motion(*box).velocity);
    MESSAGE("the box ended " << -ahead_of_trunk << " m short of the trunk's axis at " << speed << " m/s");
    CHECK(promoted_early);
    CHECK(ahead_of_trunk < -1.5);  // its center never got past the bark's near side less its half depth
    CHECK(ahead_of_trunk > -4.0);  // and it did reach the trunk
    CHECK(speed < 20.0);
}

namespace {

/// The test ground's hills as a distance field with 3D detail, as a planet's is: the radii answer 0.8 m above the
/// surface (the biome height before what only the density adds), the field grows 1.4 per meter along the radius, and
/// over a band of the land (direction.z above 0.02) a cave runs 0.4 to 6 m below the surface.
class FootingGround final : public nature::ScatterSampler {
public:
    static double surface(const math::dvec3& d) {
        return radius + 40.0 * dmath::sin(d.x * 300.0) * dmath::sin(d.z * 270.0) + 8.0 * dmath::sin(d.y * 2100.0);
    }
    void radii(std::span<const math::dvec3> directions, std::span<double> out) const override {
        for (std::size_t i = 0; i < directions.size(); ++i) {
            out[i] = surface(directions[i]) + 0.8;
        }
    }
    void weights(const nature::ScatterCell&, std::span<const nature::ScatterPoint> points, std::size_t layer_count,
                 std::span<double> out) const override {
        std::fill(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(points.size() * layer_count), 1.0);
    }
    bool distances(std::span<const math::dvec3> points, std::span<double> out) const override {
        for (std::size_t i = 0; i < points.size(); ++i) {
            const double r = math::length(points[i]);
            const math::dvec3 d = points[i] / r;
            const double depth = surface(d) - r;
            out[i] = -1.4 * depth;
            if (d.z > 0.02 && depth > 0.4 && depth < 6.0) {
                out[i] = std::min(depth - 0.4, 6.0 - depth);  // air in the cave
            }
        }
        return true;
    }
};

}  // namespace

TEST_CASE(
    "[scatter.AC11] footing: on the distance field, rock under it, no steeper than its limit, sunk by the slope") {
    const FootingGround ground;
    const nature::ScatterChoice rock{
        .weight = 1.0, .size_m = {1.0, 3.0}, .align = 0.6, .footprint = 0.35, .bury = 0.1, .max_slope_deg = 12.0};
    const std::vector<nature::ScatterLayer> footed{
        {.id = hash_id("test/footed"), .density = 0.02, .spacing_m = 4.0, .items = {rock}}};
    nature::ScatterChoice plain_rock = rock;
    plain_rock.footprint = 0.0;
    plain_rock.bury = 0.0;
    plain_rock.max_slope_deg = 0.0;
    const std::vector<nature::ScatterLayer> plain{
        {.id = hash_id("test/footed"), .density = 0.02, .spacing_m = 4.0, .items = {plain_rock}}};
    const nature::ScatterGrid grid(radius, 64.0);
    // Across the cave's edge (z = 0.02 of the radius is 1.2 km from the equator).
    const math::dvec3 center = math::normalize(math::dvec3(0.3, 0.8, 0.0171)) * radius;
    std::size_t placed = 0, without = 0, cave_plain = 0, steep_plain = 0;
    double most_sink = 0.0;
    std::uint64_t h = 0;
    for (const nature::ScatterCell& c : grid.cells_near(center, 300.0)) {
        const auto with = nature::place(grid, c, footed, ground, 7);
        h = hash(h, nature::instances_hash(with));
        for (const nature::ScatterInstance& s : with) {
            ++placed;
            const math::dvec3 dir = math::normalize(s.position);
            const double foot = math::length(s.position) + s.sink_m;
            std::array<double, 3> d{};
            const std::array<math::dvec3, 3> at{dir * foot, dir * (foot - 0.5), dir * (foot - 2.0)};
            ground.distances(at, d);
            CHECK(std::abs(d[0]) < 0.05);  // on the field's surface, not the radii's 0.8 m above it
            CHECK(d[1] < 0.0);             // rock under it: never over the cave
            CHECK(d[2] < 0.0);
            CHECK(s.sink_m >= 0.1 * s.size_m - 1e-9);
            most_sink = std::max(most_sink, s.sink_m / s.size_m);
        }
        for (const nature::ScatterInstance& s : nature::place(grid, c, plain, ground, 7)) {
            ++without;
            const math::dvec3 dir = math::normalize(s.position);
            const double r = math::length(s.position);
            std::array<double, 1> d{};
            const std::array<math::dvec3, 1> below{dir * (r - 2.5)};
            ground.distances(below, d);
            cave_plain += d[0] > 0.0 ? 1 : 0;
            // The slope the placement read, from three radii 1.5 m apart.
            const math::dvec3 ref = std::abs(dir.y) < 0.9 ? math::dvec3(0, 1, 0) : math::dvec3(1, 0, 0);
            const math::dvec3 e1 = math::normalize(math::cross(dir, ref));
            const math::dvec3 e2 = math::cross(dir, e1);
            const std::array<math::dvec3, 3> dirs{dir, math::normalize(dir + e1 * (1.5 / radius)),
                                                  math::normalize(dir + e2 * (1.5 / radius))};
            std::array<double, 3> rr{};
            ground.radii(dirs, rr);
            const math::dvec3 n =
                math::normalize(math::cross(dirs[1] * rr[1] - dirs[0] * rr[0], dirs[2] * rr[2] - dirs[0] * rr[0]));
            steep_plain +=
                d[0] <= 0.0 && std::abs(math::dot(n, dir)) < dmath::cos(8.0 * 3.14159265358979323846 / 180.0) ? 1 : 0;
        }
    }
    MESSAGE(placed << " footed rocks, " << without << " without footing (" << cave_plain << " over the cave, "
                   << steep_plain << " steeper than 8 degrees); deepest sink " << most_sink << " of the size");
    REQUIRE(placed > 100);
    CHECK(cave_plain > 10);                               // the plain placement does put rocks over the cave...
    CHECK(steep_plain > 10);                              // ...and on steep ground,
    CHECK(placed + cave_plain + steep_plain >= without);  // which the footing skips, and nothing else
    CHECK(most_sink > 0.1 + 0.01);                        // tilted bases sink by their footprint's drop
    std::printf("scatter AC11: hash %016llx\n", static_cast<unsigned long long>(h));
    CHECK(h == 0xb2bfe6e5e005a353ull);
}

TEST_CASE("[scatter.AC12] rocks collide as their mesh: a ray meets the rock's top, a box rests on it, pebbles never") {
    ColliderRun run(true);
    const math::dvec3 top(0.0, radius, 0.0);
    run.bodies->place_now(run.frame, top, 400.0);
    const std::vector<nature::ScatterInstance> all = run.bodies->near(run.frame, top, 400.0);
    // The biggest rock near the top, and a small one.
    std::optional<nature::ScatterInstance> big;
    std::optional<nature::ScatterInstance> small;
    for (const nature::ScatterInstance& s : all) {
        if (s.layer == 1 && (!big || s.size_m > big->size_m)) {
            big = s;
        }
        if (s.layer == 1 && s.size_m < 0.9 && !small) {
            small = s;
        }
    }
    REQUIRE(big.has_value());
    REQUIRE(small.has_value());
    REQUIRE(big->size_m > 1.6);

    // At rest beside each: the big one gets a collider, the one under min_size_m (1 m here; 0.4 by default) none.
    run.frame.set(ScatterCollision{.min_size_m = 1.0});
    const std::array<ScatterProbe, 2> probes{
        {{.position = big->position + big->up * 2.0}, {.position = small->position + small->up * 2.0}}};
    double total_ms = 0.0;
    const double begin = clock::now_seconds();
    run.bodies->update_colliders(run.frame, *run.physics, run.scene, probes);
    total_ms += (clock::now_seconds() - begin) * 1e3;
    const std::vector<std::uint64_t> ids = run.bodies->collider_ids(run.frame);
    CHECK(std::ranges::binary_search(ids, big->id));
    CHECK_FALSE(std::ranges::binary_search(ids, small->id));
    run.physics->step();

    // A ray straight down onto the big rock meets its top within the model's height (a boulder's is 0.72 of its size,
    // its center sunk 0.2 m), not the sphere the colliders used to be (0.67 of the size over the center).
    const math::dvec3 origin = run.physics->origin_at(run.scene);
    const math::dvec3 above = big->position + big->up * (2.0 * big->size_m);
    const auto hit = run.physics->cast_ray(run.scene, above - origin, math::vec3(-big->up * (3.0 * big->size_m)),
                                           physics::RayFilter::static_only);
    REQUIRE(hit.has_value());
    const double top_over_center = 2.0 * big->size_m - hit->fraction * 3.0 * big->size_m;
    MESSAGE("the " << big->size_m << " m boulder's collider top is " << top_over_center << " m over its center");
    CHECK(top_over_center > 0.15 * big->size_m);
    CHECK(top_over_center < 0.45 * big->size_m);

    // A 2 x 1 x 2 m box dropped on it comes to rest on the rock (no terrain collider here: it would fall past it).
    const auto box =
        run.physics->add_body(run.scene, {.shape = physics::Shape::box(math::vec3(1.0f, 0.5f, 1.0f)),
                                          .position = big->position + big->up * (top_over_center + 3.0) - origin,
                                          .rotation = math::normalize(math::dquat(big->rotation[3], big->rotation[0],
                                                                                  big->rotation[1], big->rotation[2])),
                                          .friction = 0.8f,
                                          .mass = 2'000.0});
    REQUIRE(box.has_value());
    run.physics->set_gravity([](const physics::GravityQuery& q) { return -math::normalize(q.position) * 9.81; });
    for (int i = 0; i < 240; ++i) {
        const physics::BodyMotion m = run.physics->motion(*box);
        const std::array<ScatterProbe, 1> p{{{.position = m.position, .velocity = m.velocity}}};
        const double t0 = clock::now_seconds();
        run.bodies->update_colliders(run.frame, *run.physics, run.scene, p);
        total_ms += (clock::now_seconds() - t0) * 1e3;
        run.physics->step();
    }
    const physics::BodyMotion rest = run.physics->motion(*box);
    const double height = math::dot(rest.position - big->position, big->up);
    MESSAGE("the box rests " << height << " m over the rock's center at " << math::length(rest.velocity)
                             << " m/s; update_colliders averaged " << total_ms / 241.0 << " ms a step");
    CHECK(math::length(rest.velocity) < 0.5);
    CHECK(height > 0.0);
    CHECK(height < top_over_center + 1.5);
}

TEST_CASE(
    "[scatter.AC13] impostors: frames on the hemi-octahedral grid, "
    "quads, an atlas that keeps its coverage") {
    // The grid's corners: straight up at the center, the horizon on its border,
    // every frame in the upper hemisphere.
    const math::vec3 top = render::impostor_frame_direction(render::impostor_frames / 2, render::impostor_frames / 2);
    CHECK(top.y > 0.8f);
    CHECK(render::impostor_frame_direction(0, 0).y == doctest::Approx(0.0f));
    for (std::uint32_t j = 0; j < render::impostor_frames; ++j) {
        for (std::uint32_t i = 0; i < render::impostor_frames; ++i) {
            const math::vec3 d = render::impostor_frame_direction(i, j);
            CHECK(math::length(d) == doctest::Approx(1.0f));
            CHECK(d.y >= 0.0f);
        }
    }
    // A quad: four corners of an upright square around the center, two triangles
    // of slot 2, the reach of a turned square and its lift.
    render::MeshData quad;
    render::impostor_quad(quad, math::vec3(1.0f, 5.0f, 0.0f), math::vec3(0.0f, 1.0f, 0.0f),
                          math::vec3(1.0f, 0.0f, 0.0f), 4.0f, 2);
    REQUIRE(quad.vertices.size() == 4);
    CHECK(quad.indices.size() == 6);
    CHECK(quad.triangle_slots == std::vector<std::uint32_t>{2, 2});
    CHECK(quad.vertices[0].position[0] == doctest::Approx(-3.0f));
    CHECK(quad.vertices[2].position[1] == doctest::Approx(9.0f));
    CHECK(quad.vertices[0].tangent[3] == doctest::Approx(4.0f));
    CHECK(quad.impostor_reach >= 4.0f * 2.83f);
    // An atlas from a bake where every frame holds a disc of half its width in a
    // ring of sparse coverage: coarser mips keep about the share of texels
    // passing the cutoff that the finest has, and the disc's color everywhere.
    constexpr std::uint32_t size =
        render::impostor_frames * render::impostor_frame_texels * render::impostor_bake_scale;
    constexpr std::uint32_t frame = render::impostor_frame_texels * render::impostor_bake_scale;
    std::vector<std::byte> albedo(std::size_t{size} * size * 4);
    std::vector<std::byte> normal(std::size_t{size} * size * 4);
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const float dx = static_cast<float>(x % frame) + 0.5f - 0.5f * frame;
            const float dy = static_cast<float>(y % frame) + 0.5f - 0.5f * frame;
            const float r = std::sqrt(dx * dx + dy * dy) / (0.5f * frame);
            const bool covered = r < 0.5f || (r < 0.8f && (x + y) % 3 == 0);
            const std::size_t at = (std::size_t{y} * size + x) * 4;
            albedo[at + 0] = std::byte{40};
            albedo[at + 1] = std::byte{120};
            albedo[at + 2] = std::byte{30};
            albedo[at + 3] = covered ? std::byte{255} : std::byte{0};
            normal[at + 0] = std::byte{128};
            normal[at + 1] = std::byte{255};
            normal[at + 2] = std::byte{128};
            normal[at + 3] = std::byte{100};
        }
    }
    const Result<render::ImpostorAtlas> atlas = render::impostor_atlas(albedo, normal);
    REQUIRE(atlas.has_value());
    REQUIRE(atlas->albedo.mips.size() == render::impostor_mips);
    CHECK(atlas->albedo.format == TextureFormat::rgba8_srgb);
    const auto passing = [&](std::uint32_t k) {
        const std::uint32_t s = (render::impostor_frames * render::impostor_frame_texels) >> k;
        const std::vector<std::byte>& level = atlas->albedo.mips.at(k);
        REQUIRE(level.size() == std::size_t{s} * s * 4);
        std::size_t count = 0;
        std::size_t off_color = 0;
        for (std::size_t i = 0; i < std::size_t{s} * s; ++i) {
            const std::uint32_t a = std::to_integer<std::uint32_t>(level[i * 4 + 3]);
            count += a >= 128 ? 1u : 0u;
            // Texels near the disc, covered or not, carry its color (no dark fringe
            // where filtering reaches them).
            const std::uint32_t g = std::to_integer<std::uint32_t>(level[i * 4 + 1]);
            off_color += a > 0 && (g < 110 || g > 130) ? 1u : 0u;
        }
        CHECK(off_color == 0);
        return static_cast<double>(count) / (static_cast<double>(s) * s);
    };
    const double finest = passing(0);
    CHECK(finest > 0.15);
    for (std::uint32_t k = 1; k < render::impostor_mips; ++k) {
        CHECK(passing(k) == doctest::Approx(finest).epsilon(0.25));
    }
    CHECK_FALSE(render::impostor_atlas(std::span(albedo).first(16), normal).has_value());
}

TEST_CASE("[scatter.AC14] a layer follows another's clusters: the same patches inside, the clearings outside") {
    // Undergrowth and logs in the forest, flowers in its clearings (VCH-227): cluster_id names the layer whose noise
    // a layer reads; cluster_outside turns it inside out.
    nature::ScatterLayer forest{.id = hash_id("test/forest"), .cluster_m = 300.0, .cluster_cover = 0.5};
    nature::ScatterLayer under = forest;
    under.id = hash_id("test/under");
    under.cluster_floor = 0.1;
    const nature::ScatterLayer own = under;
    under.cluster_id = forest.id;
    nature::ScatterLayer clearing = forest;
    clearing.id = hash_id("test/clearing");
    clearing.cluster_id = forest.id;
    clearing.cluster_outside = true;
    std::size_t differs = 0;
    for (int i = 0; i < 200; ++i) {
        const math::dvec3 p(radius, 37.0 * i, -23.0 * i);
        const double f = nature::cluster_at(forest, 7, p);
        CHECK(nature::cluster_at(under, 7, p) == doctest::Approx(0.1 + 0.9 * f));
        CHECK(nature::cluster_at(clearing, 7, p) == doctest::Approx(1.0 - f));
        differs += std::abs(nature::cluster_at(own, 7, p) - nature::cluster_at(under, 7, p)) > 0.2 ? 1 : 0;
    }
    CHECK(differs > 10);  // its own noise puts its patches elsewhere
}
