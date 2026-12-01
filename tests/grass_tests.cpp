// Grass as geometric blades on world tiles (ADR 0140, docs/specs/grass/spec.md): the veach:blades@1 tile, the cover
// lattice of abutting tiles, and the blades the renderer builds from them (they stand, hold still under sub-pixel
// camera moves, and lie down under a body). The rendering cases run on the platform's GPU (Metal in the pre-push gate,
// DX12/WARP in hosted CI), without temporal AA so each frame stands alone.

#include "support/gpu_device.hpp"
#include "support/test_support.hpp"
#include "test_shaders.hpp"
#include "test_shaders_materials.hpp"

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>
#include <veach/nature/model.hpp>
#include <veach/nature/scatter.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/render/renderer.hpp>
#include <veach/render/scene_renderer.hpp>
#include <veach/runtime/grass.hpp>
#include <veach/veach.hpp>

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace veach;

namespace {

nature::Model blade_tile(const char* params = R"({"tile_m": 2.0, "density": 64})") {
    auto model = nature::builtin_generators().generate("veach:blades@1", nlohmann::json::parse(params), 7);
    REQUIRE(model.has_value());
    return std::move(*model);
}

/// A flat test ground for the cover lattice: full weight everywhere.
class FlatGround final : public nature::ScatterSampler {
public:
    explicit FlatGround(double radius) : radius_(radius) {}
    void radii(std::span<const math::dvec3> directions, std::span<double> out) const override {
        for (std::size_t i = 0; i < directions.size(); ++i) {
            out[i] = radius_ + 3.0 * dmath::sin(directions[i].x * 900.0);
        }
    }
    void weights(const nature::ScatterCell&, std::span<const nature::ScatterPoint> points, std::size_t layer_count,
                 std::span<double> out) const override {
        for (std::size_t i = 0; i < points.size() * layer_count; ++i) {
            out[i] = 0.25 + 0.75 * std::clamp(points[i / layer_count].direction.z * 40.0 + 0.5, 0.0, 1.0);
        }
    }

private:
    double radius_;
};

math::dvec3 rotate(const std::array<double, 4>& q, const math::dvec3& v) {
    const math::dvec3 u(q[0], q[1], q[2]);
    const math::dvec3 t = 2.0 * math::cross(u, v);
    return v + q[3] * t + math::cross(u, t);
}

MaterialAsset material_of(const nature::Material& m) {
    MaterialAsset asset;
    asset.name = m.name;
    asset.kind = m.kind;
    asset.base_color = math::vec4(m.base_color[0], m.base_color[1], m.base_color[2], m.base_color[3]);
    asset.metallic = m.metallic;
    asset.roughness = m.roughness;
    asset.custom = math::vec4(m.custom[0], m.custom[1], m.custom[2], m.custom[3]);
    asset.double_sided = m.double_sided;
    return asset;
}

/// A blade tile standing on nothing before a constant blue sky, a sun, a camera without temporal AA.
struct Stage {
    test::TempProject project{"grass"};
    std::unique_ptr<rhi::Device> device;
    World world;
    AssetServer assets{world, project.path()};
    std::unique_ptr<render::Renderer> renderer;
    Entity camera;
    std::vector<render::GrassInteraction> bodies;

    explicit Stage(std::unique_ptr<rhi::Device> d) : device(std::move(d)) {
        world.import<CoreModule>();
        world.component<Camera>();
        world.component<RuntimeMeshInstance>();
        world.component<DirectionalLight>();
        world.component<Sky>();
        renderer = std::make_unique<render::Renderer>(*device);
        renderer->add_feature(std::make_unique<render::SceneRenderer>(
            render::SceneShaders{test_shaders::path_tracer(), test_shaders::realtime_visibility(),
                                 test_shaders::realtime_shade_bins()},
            test_shaders::material_kinds, assets));
        renderer->add_extractor("bodies",
                                [this](const World&, render::RenderWorld& out) { out.grass_bodies = bodies; });
        world.entity("sky").set(Sky{.mode = SkyMode::constant, .color = math::vec3(0.2f, 0.3f, 0.5f)});
        const math::vec3 shine = -math::normalize(math::vec3(0.3f, 0.8f, 0.6f));
        world.entity("sun")
            .set(Transform{{0.0, 0.0, 0.0}, math::quatLookAtRH(shine, math::vec3(0, 1, 0)), math::vec3(1.0f)})
            .set(DirectionalLight{math::vec3(1.0f), 5.0f});
        camera =
            world.entity("camera").set(Camera{math::radians(60.0f), 0.1f, true}).set(AntiAliasing{.temporal = false});
        const nature::Model tile = blade_tile();
        render::MeshData data;
        for (const nature::Vertex& v : tile.lods[0].vertices) {
            MeshVertex m;
            m.position = v.position;
            m.normal = v.normal;
            m.tangent = v.tangent;
            m.uv = v.uv;
            data.vertices.push_back(m);
        }
        data.indices = tile.lods[0].indices;
        data.grass_reach = tile.blade_reach;
        data.materials = {renderer->meshes().add_material(material_of(tile.materials[0]))};
        world.entity("tile")
            .set(Transform{{0.0, 0.0, 0.0}, math::quat(1.0f, 0.0f, 0.0f, 0.0f), math::vec3(1.0f)})
            .set(RuntimeMeshInstance{*renderer->meshes().add(data)});
    }
    /// The camera at `position`, looking along -Z, pitched down by `pitch` radians.
    void look_from(math::dvec3 position, float pitch = 0.0f) {
        camera.set(Transform{position, math::angleAxis(-pitch, math::vec3(1.0f, 0.0f, 0.0f)), math::vec3(1.0f)});
    }
    render::Image capture() {
        render::Image out;
        renderer->request_capture([&](Result<render::Image> image) {
            REQUIRE(image.has_value());
            out = std::move(*image);
        });
        propagate_transforms(world);
        renderer->extract(world);
        renderer->render();
        return out;
    }
};

/// The grass's pixels (greener than the blue sky), and the highest row any reaches (0 at the top).
struct Covered {
    std::size_t pixels = 0;
    std::uint32_t top = 0xFFFFFFFFu;
    double mean_row = 0.0;
};

Covered covered(const render::Image& image) {
    Covered c;
    double rows = 0.0;
    for (std::uint32_t y = 0; y < image.height; ++y) {
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * image.width + x) * 4;
            if (image.rgba[i + 1] > image.rgba[i + 2]) {
                ++c.pixels;
                c.top = std::min(c.top, y);
                rows += y;
            }
        }
    }
    c.mean_row = c.pixels > 0 ? rows / static_cast<double>(c.pixels) : 0.0;
    return c;
}

}  // namespace

TEST_CASE("[grass.AC1] a blade tile: a jittered grid of blades as data, LODs that keep the lowest ranks") {
    const nature::Model model = blade_tile();
    REQUIRE(model.lods.size() == 4);
    CHECK(model.blade_reach > 0.4f);
    REQUIRE(model.materials.size() == 1);
    CHECK(model.materials[0].kind == "NatureBlade");
    CHECK(model.materials[0].double_sided);
    CHECK_FALSE(model.materials[0].masked);
    // 16 x 16 blades on 2 m; each LOD keeps the ranks below 1, 1/2, 1/4, 1/8, evenly (the 8 x 8 dither).
    const std::array<double, 4> keep{1.0, 0.5, 0.25, 0.125};
    for (std::size_t k = 0; k < model.lods.size(); ++k) {
        const nature::Lod& lod = model.lods[k];
        std::size_t roots = 0;
        for (const nature::Vertex& v : lod.vertices) {
            CHECK(std::abs(v.position[0]) <= 1.0f);
            CHECK(std::abs(v.position[2]) <= 1.0f);
            CHECK(v.position[1] == 0.0f);
            CHECK(v.normal[1] < keep.at(k));  // rank
            CHECK(v.tangent[0] > 0.0f);       // width
            CHECK(v.tangent[1] > 0.0f);       // height
            if (v.uv[1] == 0.0f && v.uv[0] == 0.0f) {
                ++roots;
            }
        }
        CAPTURE(k);
        CHECK(roots == static_cast<std::size_t>(256.0 * keep.at(k)));
    }
    // The finest LOD bends in four segments: 7 triangles a blade.
    CHECK(model.lods[0].triangle_count() == 256 * 7);
    CHECK(model.lods[3].triangle_count() == 32);
    // Canonical: the same bits everywhere (the presets' hashes are committed in nature.AC1).
    CHECK(nature::model_hash(model) == nature::model_hash(blade_tile()));
}

TEST_CASE(
    "[grass.AC2] grass tiles abut along the cover lattice, every slot with weight gets one, its blades share it") {
    constexpr double radius = 60'000.0;
    const nature::ScatterGrid grid(radius, 64.0);
    const nature::ScatterCell cell = grid.cell_of(math::normalize(math::dvec3(0.31, 0.8, -0.2)));
    nature::ScatterLayer layer;
    layer.id = hash_id("test/meadow");
    layer.density = 1.0;
    layer.spacing_m = 2.0;
    layer.cover = true;
    layer.tiles = true;
    layer.items = {{.weight = 1.0, .size_m = {2.0, 2.0}, .variants = 3}};
    const std::vector<nature::ScatterLayer> layers{layer};
    const FlatGround ground(radius);
    const auto tiles = nature::place_cover(grid, cell, layers, 0, ground, 42);
    REQUIRE(tiles.size() == 32 * 32);  // 64 m / 2 m, every slot
    std::uint64_t h = nature::instances_hash(tiles);
    for (const nature::ScatterInstance& t : tiles) {
        CHECK(t.weight > 0.0);
        CHECK(t.weight <= 1.0);
        h = hash(h, std::bit_cast<std::uint64_t>(t.weight));
        // Upright on the radial up, edges along the lattice: a quarter turn of the cell's u direction.
        const math::dvec3 up = rotate(t.rotation, math::dvec3(0.0, 1.0, 0.0));
        CHECK(math::dot(up, t.up) == doctest::Approx(1.0).epsilon(1e-9));
    }
    // Neighbors along a row sit one tile apart (the tile is its slot plus 3 %), and their x axes are parallel or
    // perpendicular (quarter turns).
    for (std::size_t i = 0; i + 1 < tiles.size(); ++i) {
        if ((i + 1) % 32 == 0) {
            continue;
        }
        const nature::ScatterInstance& a = tiles[i];
        const nature::ScatterInstance& b = tiles[i + 1];
        const double gap = math::length(a.position - b.position);
        CHECK(gap == doctest::Approx(a.size_m / 1.03).epsilon(0.02));
        const double turn = std::abs(
            math::dot(rotate(a.rotation, math::dvec3(1.0, 0.0, 0.0)), rotate(b.rotation, math::dvec3(1.0, 0.0, 0.0))));
        CHECK((turn > 0.999 || turn < 0.01));
    }
    std::printf("grass AC2: %zu tiles, hash %016llx\n", tiles.size(), static_cast<unsigned long long>(h));
    CHECK(h == 0x0045bdff087de7c3ull);
}

TEST_CASE(
    "[grass.AC3] blades are geometry: they stand, and hold their coverage as the camera moves by part of a pixel" *
    doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    Stage stage(std::move(device));
    // 720 pixels high, 60 degrees: from 6 m, a 2 m tile is about 200 pixels wide.
    std::vector<double> shares;
    std::uint32_t top = 0;
    for (int k = 0; k < 8; ++k) {
        stage.look_from({k / 8.0 * 6.0 / 623.5, 0.6, 6.0}, 0.08f);
        const Covered c = covered(stage.capture());
        shares.push_back(static_cast<double>(c.pixels));
        top = c.top;
    }
    const auto [lo, hi] = std::minmax_element(shares.begin(), shares.end());
    INFO("grass pixels " << *lo << " to " << *hi << ", top row " << top);
    CHECK(*lo > 4000.0);            // a carpet seen from the side, not roots on the ground
    CHECK(top < 360u);              // blades rise above the horizon line through the camera's height
    CHECK(*hi - *lo < 0.03 * *lo);  // no sparkle: the coverage holds within 3 %
}

TEST_CASE("[grass.AC4] a body lays the blades around it down" * doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    Stage stage(std::move(device));
    stage.look_from({0.0, 0.5, 4.0}, 0.05f);
    const Covered standing = covered(stage.capture());
    stage.bodies = {{.position = math::vec3(0.0f, 0.3f, 0.0f), .radius_m = 1.2f, .strength = 1.0f, .reach_m = 1.0f}};
    Covered pressed;
    for (int frame = 0; frame < 3; ++frame) {
        pressed = covered(stage.capture());
    }
    INFO("standing: " << standing.pixels << " pixels, mean row " << standing.mean_row << "; pressed: " << pressed.pixels
                      << ", mean row " << pressed.mean_row);
    // Flattened blades cover less of the view from the side, and lower in it.
    CHECK(static_cast<double>(pressed.pixels) < 0.8 * static_cast<double>(standing.pixels));
    CHECK(pressed.mean_row > standing.mean_row);
}

TEST_CASE("[grass.AC5] the grass's components are registered with the engine") {
    World world;
    world.import<CoreModule>();
    world.import<GrassModule>();
    const Entity e = world.entity("field").set(Grass{.thin_m = 12.0f}).set(GrassInteractor{.radius_m = 2.0f});
    CHECK(e.get<Grass>().thin_m == 12.0f);
    CHECK(e.get<GrassInteractor>().radius_m == 2.0f);
}

TEST_CASE("[grass.AC6] a meadow's tiles carry its patch fields, and their reach holds its wild grass") {
    // Without fields: one even carpet, as before.
    const nature::Model plain = blade_tile();
    CHECK(plain.blade_patches == 0.0f);
    // The fields ride to the renderer packed (bare, wild, flowers: eight bits each), the flowers' color in the
    // material's alpha (blades are opaque).
    const nature::Model meadow = blade_tile(R"({"tile_m": 2.0, "density": 64, "bare": 0.2, "wild": 0.6,
                                                "flowers": 0.4, "flower_color": [1.0, 0.0, 0.0]})");
    const auto packed = static_cast<std::uint32_t>(meadow.blade_patches);
    CHECK((packed >> 16) == 51u);           // bare 0.2
    CHECK(((packed >> 8) & 255u) == 153u);  // wild 0.6
    CHECK((packed & 255u) == 102u);         // flowers 0.4
    CHECK(static_cast<std::uint32_t>(meadow.materials[0].base_color[3]) == 255u * 65536u);
    // Wild patches stand up to 1 + 1.1 x wild times as tall (shaders/veach/grass.slang): the culling reach grows too.
    CHECK(meadow.blade_reach > 1.65f * plain.blade_reach);
    CHECK(nature::model_hash(meadow) != nature::model_hash(plain));
}
