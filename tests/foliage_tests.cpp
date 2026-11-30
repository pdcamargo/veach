// Foliage that holds still and reads green (ADR 0133, docs/specs/procedural-models/spec.md nature.AC6 and AC7,
// docs/specs/scatter/spec.md scatter.AC9): grass cards filtered for the pixel they cover, leaf cards whose
// crown-leaning normals face the viewer from either side and let the light through, and the ground map snapping batches
// sit on, kept on its texel grid. The rendering cases run on the platform's GPU (Metal in the pre-push gate, DX12/WARP
// in hosted CI), without temporal AA so each frame stands alone.

#include "support/gpu_device.hpp"
#include "support/test_support.hpp"
#include "test_shaders.hpp"
#include "test_shaders_materials.hpp"

#include <veach/nature/model.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/render/renderer.hpp>
#include <veach/render/scene_renderer.hpp>

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace veach;

namespace {

/// A card 2 m wide and 2 m tall facing +Z, centered on the origin, uv 0..1 across and base to tip, every vertex
/// normal `normal` (a crown's lean, or the card's own +Z).
render::MeshData card(math::vec3 normal) {
    render::MeshData data;
    const std::array<std::array<float, 2>, 4> corners{{{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}}};
    for (const auto& [x, y] : corners) {
        MeshVertex v;
        v.position = {x, y, 0.0f};
        v.normal = {normal.x, normal.y, normal.z};
        v.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
        v.uv = {0.5f * (x + 1.0f) * 0.996f + 0.002f, 0.5f * (y + 1.0f) * 0.996f + 0.002f};
        data.vertices.push_back(v);
    }
    data.indices = {0, 1, 2, 0, 2, 3};
    return data;
}

/// The record a generator's material asks for (as NatureModels makes it), without scans.
MaterialAsset material_of(const nature::Material& m) {
    MaterialAsset asset;
    asset.name = m.name;
    asset.kind = m.kind;
    asset.base_color = math::vec4(m.base_color[0], m.base_color[1], m.base_color[2], m.base_color[3]);
    asset.metallic = m.metallic;
    asset.roughness = m.roughness;
    asset.emissive = math::vec3(m.emissive[0], m.emissive[1], m.emissive[2]);
    asset.custom = math::vec4(m.custom[0], m.custom[1], m.custom[2], m.custom[3]);
    asset.alpha_mode = m.masked ? AlphaMode::mask : AlphaMode::opaque;
    asset.alpha_cutoff = 0.5f;
    asset.double_sided = m.double_sided;
    return asset;
}

/// The first material of `generator`'s model for `params` (its leaves: the plant's slot 1).
nature::Material generated_material(const char* generator, const char* params, std::size_t slot) {
    auto model = nature::builtin_generators().generate(generator, nlohmann::json::parse(params), 7);
    REQUIRE(model.has_value());
    REQUIRE(model->materials.size() > slot);
    return model->materials[slot];
}

/// One card before a constant blue sky, a sun, a camera without temporal AA.
struct Stage {
    test::TempProject project{"foliage"};
    std::unique_ptr<rhi::Device> device;
    World world;
    AssetServer assets{world, project.path()};
    std::unique_ptr<render::Renderer> renderer;
    Entity camera;
    Entity sun;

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
        world.entity("sky").set(Sky{.mode = SkyMode::constant, .color = math::vec3(0.2f, 0.3f, 0.5f)});
        sun = world.entity("sun");
        sun_from(math::vec3(0.3f, 0.6f, 1.0f));
        camera =
            world.entity("camera").set(Camera{math::radians(60.0f), 0.1f, true}).set(AntiAliasing{.temporal = false});
    }
    /// The sun shining from `toward` (the direction the light comes from).
    void sun_from(math::vec3 toward) {
        const math::vec3 shine = -math::normalize(toward);
        const math::quat q =
            math::quatLookAtRH(shine, std::abs(shine.y) > 0.99f ? math::vec3(0, 0, 1) : math::vec3(0, 1, 0));
        sun.set(Transform{{0.0, 0.0, 0.0}, q, math::vec3(1.0f)}).set(DirectionalLight{math::vec3(1.0f), 5.0f});
    }
    Entity add(const char* name, const render::MeshData& mesh, const MaterialAsset& material) {
        render::MeshData data = mesh;
        data.materials = {renderer->meshes().add_material(material)};
        return world.entity(name)
            .set(Transform{{0.0, 0.0, 0.0}, math::quat(1.0f, 0.0f, 0.0f, 0.0f), math::vec3(1.0f)})
            .set(RuntimeMeshInstance{*renderer->meshes().add(data)});
    }
    /// The camera at `position` looking along -Z (or +Z when `behind`).
    void look_from(math::dvec3 position, bool behind = false) {
        const math::quat q =
            behind ? math::angleAxis(3.14159265f, math::vec3(0.0f, 1.0f, 0.0f)) : math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        camera.set(Transform{position, q, math::vec3(1.0f)});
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

/// What the card covers of an image: its pixels (greener than the blue sky) and their mean color.
struct Covered {
    std::size_t pixels = 0;
    math::vec3 mean{0.0f};
};

Covered covered(const render::Image& image) {
    Covered c;
    math::dvec3 sum(0.0);
    for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4) {
        const int r = image.rgba[i], g = image.rgba[i + 1], b = image.rgba[i + 2];
        if (g > b) {
            ++c.pixels;
            sum += math::dvec3(r, g, b);
        }
    }
    if (c.pixels > 0) {
        c.mean = math::vec3(sum / static_cast<double>(c.pixels));
    }
    return c;
}

}  // namespace

TEST_CASE(
    "[nature.AC6] a grass card far away keeps its coverage and holds it as the camera moves by a fraction of a pixel" *
    doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    Stage stage(std::move(device));
    // Forty blades on a 2 m card: a blade every 5 cm, half a pixel at 60 m.
    const nature::Material grass =
        generated_material("veach:grass@1", R"({"blades": 40, "blade_width": 0.45, "cards": 1})", 0);
    stage.add("card", card(math::vec3(0.0f, 0.0f, 1.0f)), material_of(grass));
    // 720 pixels high, 60 degrees: a 2 m card is 1247 / d pixels high and wide at d meters.
    const auto share = [&](double d, double shift_px) {
        const double meters_per_pixel = d / 623.5;
        stage.look_from({shift_px * meters_per_pixel, 0.0, d});
        const double side = 1247.0 / d;
        return static_cast<double>(covered(stage.capture()).pixels) / (side * side);
    };
    const double near = share(5.0, 0.0);  // 8 pixels a blade
    CHECK(near > 0.1);
    std::vector<double> far;
    for (int k = 0; k < 8; ++k) {
        far.push_back(share(60.0, k / 8.0));  // ~21 pixels a side, the blades merged in pairs
    }
    const auto [lo, hi] = std::minmax_element(far.begin(), far.end());
    double mean = 0.0;
    for (const double s : far) {
        mean += s / static_cast<double>(far.size());
    }
    INFO("near " << near << ", far " << mean << " (" << *lo << " to " << *hi << ")");
    // As much of it is grass as up close (within a third), whichever fraction of a pixel the camera stands at.
    CHECK(mean == doctest::Approx(near).epsilon(0.35));
    CHECK(*hi - *lo < 0.3 * mean);
}

TEST_CASE("[nature.AC7] a leaf card faces the viewer whichever way its crown leans, and the sun shines through it" *
          doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    // The procedural oak leaf (no scan): its material, on two cards side by side, the same green.
    const nature::Material leaf = generated_material("veach:plant@1", R"({"leaves": {"shape": "oval"}})", 1);
    const auto brightness = [](math::vec3 c) {
        return c.x + c.y + c.z;
    };

    SUBCASE("the crown's lean toward or away from the camera shades the card alike") {
        Stage stage(std::move(device));
        // A leaf at the crown's far side leans away from the camera (its vertex normals point away from it); the
        // shading once bent such normals to grazing, where the sky's reflection washed the leaf out to grey-white.
        Entity e = stage.add("leaf", card(math::normalize(math::vec3(0.2f, 0.3f, -1.0f))), material_of(leaf));
        stage.look_from({0.0, 0.0, 4.0});
        const Covered away = covered(stage.capture());
        e.destruct();
        stage.add("leaf toward", card(math::normalize(math::vec3(0.2f, 0.3f, 1.0f))), material_of(leaf));
        const Covered toward = covered(stage.capture());
        REQUIRE(away.pixels > 1000);
        REQUIRE(toward.pixels > 1000);
        INFO("away " << away.mean.x << " " << away.mean.y << " " << away.mean.z << ", toward " << toward.mean.x << " "
                     << toward.mean.y << " " << toward.mean.z);
        CHECK(brightness(away.mean) == doctest::Approx(brightness(toward.mean)).epsilon(0.25));
        CHECK(away.mean.y > 1.2f * away.mean.z);  // still green, not the sky's grey-blue
    }

    SUBCASE("lit from behind, a leaf glows where an opaque sheet of its color stays dark") {
        Stage stage(std::move(device));
        stage.sun_from(math::vec3(0.0f, 0.3f, -1.0f));  // behind the card, seen from +Z
        stage.look_from({0.0, 0.0, 4.0});
        Entity e = stage.add("leaf", card(math::vec3(0.0f, 0.0f, 1.0f)), material_of(leaf));
        const Covered through = covered(stage.capture());
        e.destruct();
        MaterialAsset sheet = material_of(leaf);
        sheet.kind = "StandardMaterial";
        sheet.metallic = 0.0f;
        sheet.alpha_mode = AlphaMode::opaque;
        stage.add("sheet", card(math::vec3(0.0f, 0.0f, 1.0f)), sheet);
        const Covered opaque = covered(stage.capture());
        REQUIRE(through.pixels > 1000);
        REQUIRE(opaque.pixels > 1000);
        INFO("leaf " << brightness(through.mean) << ", sheet " << brightness(opaque.mean));
        CHECK(brightness(through.mean) > 1.3f * brightness(opaque.mean));
    }
}

TEST_CASE("[scatter.AC9] the ground map keeps its texel grid as the camera moves and render space changes cell") {
    const math::vec3 up = math::normalize(math::vec3(0.1f, 1.0f, -0.2f));
    const math::dvec3 origin(64.0 * 1000.0, 0.0, -64.0 * 3.0);
    const double texel = 2.0 * render::ground_map_half_m / render::ground_map_texels;
    const auto texel_of = [&](const render::GroundMapFit& fit, math::vec3 p) {
        const math::vec3 d = p - fit.center;
        return math::dvec2(math::dot(d, fit.e1), math::dot(d, fit.e2)) / texel;
    };
    const auto fraction = [](double a, double b) {
        const double d = a - b;
        return std::abs(d - std::round(d));
    };
    const math::vec3 camera(3.3f, 1.7f, -2.1f);
    const math::vec3 ground_point(10.25f, -1.0f, 7.5f);
    const render::GroundMapFit a = render::fit_ground_map(camera, up, origin);
    // The camera moving by fractions of a texel: a point of the ground stays where it was within its texel.
    for (const float step : {0.013f, 0.21f, 0.5f, 3.71f, 40.0f}) {
        const render::GroundMapFit b =
            render::fit_ground_map(camera + math::vec3(step, 0.3f * step, -0.7f * step), up, origin);
        const math::dvec2 ta = texel_of(a, ground_point);
        const math::dvec2 tb = texel_of(b, ground_point);
        CHECK(fraction(ta.x, tb.x) < 1e-3);
        CHECK(fraction(ta.y, tb.y) < 1e-3);
    }
    // Render space moving to the next 64 m cell with the camera where it was: the same texels.
    const math::vec3 cell(64.0f, 0.0f, 0.0f);
    const render::GroundMapFit moved = render::fit_ground_map(camera - cell, up, origin + math::dvec3(cell));
    const math::dvec2 before = texel_of(a, ground_point);
    const math::dvec2 after = texel_of(moved, ground_point - cell);
    CHECK(fraction(before.x, after.x) < 1e-3);
    CHECK(fraction(before.y, after.y) < 1e-3);
    // The map is centered within half a texel of the camera, on the plane across `up`.
    CHECK(math::length(a.center - camera) <= static_cast<float>(texel));
    CHECK(std::abs(math::dot(a.center - camera, up)) < 1e-4f);
}
