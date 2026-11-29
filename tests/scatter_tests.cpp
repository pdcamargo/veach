// The scatter (docs/specs/scatter/spec.md, ADR 0124): canonical placement per cell, cover and canopy placement, the
// grid, edits and the journal. The committed hashes run on the macOS gate and on Windows CI: the same seed, layers and
// ground must place the same instances, bit for bit, on both.

#include "support/test_support.hpp"

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>
#include <veach/nature/scatter.hpp>
#include <veach/runtime/scatter.hpp>
#include <veach/veach.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <set>
#include <vector>

using namespace veach;

namespace {

constexpr double radius = 60'000.0;

/// A canonical test ground: rolling hills from dmath (+ - * / and sin only), and two layers' weights: the first
/// grows on gentle slopes, the second everywhere.
class TestGround final : public ScatterSource {
public:
    TestGround() {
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
        rocks.items = {{.preset = "veach:boulder"}};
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
