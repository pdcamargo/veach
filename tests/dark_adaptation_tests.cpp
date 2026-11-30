// Dark adaptation (docs/specs/dark-adaptation/spec.md, ADR 0107) and the tight glare of bloom: auto-exposure under a
// uniform constant sky at night and day luminances, against the same sky at a fixed exposure, on the platform's GPU
// (Metal in the pre-push gate, DX12/WARP in hosted CI).

#include "support/gpu_device.hpp"
#include "support/test_support.hpp"
#include "test_shaders.hpp"
#include "test_shaders_materials.hpp"

#include <veach/platform/window.hpp>
#include <veach/render/bloom.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/render/renderer.hpp>
#include <veach/render/scene_renderer.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>

using namespace veach;

namespace {

/// A small grey box in the middle of a constant sky; the sky's pixels away from it are what the tests read. The
/// extractor turns auto-exposure on (snapping every frame) unless `fixed_ev` is set.
struct Scene {
    test::TempProject project{"dark-adaptation"};
    std::unique_ptr<rhi::Device> device;
    World world;
    AssetServer assets{world, project.path()};
    std::unique_ptr<render::Renderer> renderer;
    Entity camera;
    Entity sky;
    std::optional<float> fixed_ev;
    AssetId lamp_material;
    Entity lamp_entity;

    static MaterialAsset lamp_of(float nits) {
        return {.name = "lamp",
                .base_color = {0.0f, 0.0f, 0.0f, 1.0f},
                .metallic = 0.0f,
                .roughness = 1.0f,
                .emissive = math::vec3(1.0f),
                .emissive_strength = nits};
    }
    /// The lamp at `nits` in the middle of the view, or out of it (0).
    void lamp(float nits) {
        if (nits > 0.0f) {
            REQUIRE(renderer->meshes().update_material(lamp_material, lamp_of(nits)).has_value());
        }
        lamp_entity.set(
            Transform{{0.0, 0.0, nits > 0.0f ? -15.0 : 15.0}, math::quat(1.0f, 0.0f, 0.0f, 0.0f), math::vec3(0.3f)});
    }

    explicit Scene(std::unique_ptr<rhi::Device> d) : device(std::move(d)) {
        world.import<CoreModule>();
        world.component<Camera>();
        world.component<RuntimeMeshInstance>();
        world.component<Sky>();
        world.component<Bloom>();
        world.component<DarkAdaptation>();
        world.component<AntiAliasing>();
        world.component<AmbientOcclusion>();
        world.component<Window>();
        world.component<PrimaryWindow>();
        renderer = std::make_unique<render::Renderer>(*device);
        renderer->add_feature(std::make_unique<render::SceneRenderer>(
            render::SceneShaders{test_shaders::path_tracer(), test_shaders::realtime_visibility(),
                                 test_shaders::realtime_shade_bins()},
            test_shaders::material_kinds, assets));
        renderer->add_extractor("exposure", [this](const World&, render::RenderWorld& out) {
            for (render::RenderView& v : out.views) {
                if (fixed_ev) {
                    v.auto_exposure.reset();
                } else {
                    v.auto_exposure = render::AutoExposureSettings{.reset = true};
                }
            }
        });
        render::MeshStore& meshes = renderer->meshes();
        render::MeshData data;
        for (const auto& [x, y, z] : {std::array{-1.0f, -1.0f, 0.0f}, std::array{1.0f, -1.0f, 0.0f},
                                      std::array{1.0f, 1.0f, 0.0f}, std::array{-1.0f, 1.0f, 0.0f}}) {
            MeshVertex vertex;
            vertex.position = {x, y, z};
            vertex.normal = {0.0f, 0.0f, 1.0f};
            data.vertices.push_back(vertex);
        }
        data.indices = {0, 1, 2, 0, 2, 3};
        data.materials = {meshes.add_material(
            {.name = "grey", .base_color = {0.5f, 0.5f, 0.5f, 1.0f}, .metallic = 0.0f, .roughness = 0.9f})};
        world.entity("card")
            .set(Transform{{0.0, 0.0, -20.0}, math::quat(1.0f, 0.0f, 0.0f, 0.0f), math::vec3(1.0f)})
            .set(RuntimeMeshInstance{*meshes.add(data)});
        // A small lamp, 0.6 m at 15 m: about 0.08 % of the image (behind the camera until lamp() turns it on).
        lamp_material = meshes.add_material(lamp_of(1.0f));
        data.materials = {lamp_material};
        lamp_entity = world.entity("lamp").set(RuntimeMeshInstance{*meshes.add(data)});
        lamp(0.0f);
        sky = world.entity("sky");
        camera = world.entity("camera")
                     .set(Camera{.fov_y = math::radians(60.0f), .near_plane = 0.1f})
                     .set(Transform{})
                     .set(AntiAliasing{.temporal = false})
                     .set(AmbientOcclusion{.enabled = false});
        world.entity("window").add<PrimaryWindow>().set(Window{.width = 320, .height = 180});
    }

    /// The display value (0..255) of each channel at (0.15, 0.2) of the image after a few frames (auto-exposure snaps
    /// each frame; the pre-exposure catches up by the second).
    std::array<float, 3> sky_color(math::vec3 radiance) {
        sky.set(Sky{.mode = SkyMode::constant, .color = radiance});
        camera.set(Camera{.fov_y = math::radians(60.0f), .near_plane = 0.1f, .ev100 = fixed_ev.value_or(0.0f)});
        render::Image out;
        for (int frame = 0; frame < 4; ++frame) {
            renderer->request_capture([&](Result<render::Image> image) {
                REQUIRE(image.has_value());
                out = std::move(*image);
            });
            propagate_transforms(world);
            renderer->extract(world);
            renderer->render();
        }
        REQUIRE(out.width == 320);
        const std::size_t i = ((static_cast<std::size_t>(36) * out.width) + 48) * 4;
        return {static_cast<float>(out.rgba[i]), static_cast<float>(out.rgba[i + 1]),
                static_cast<float>(out.rgba[i + 2])};
    }
    float sky_grey(float nits) { return sky_color(math::vec3(nits))[1]; }
};

/// Nits whose EV100 (log2(L * 8)) is the center of one of the histogram's 0.25 EV bins (from -8), so metering is exact.
float nits_at(float ev) {
    return std::exp2(ev) / 8.0f;
}

}  // namespace

TEST_CASE(
    "[dark.AC1] limited adaptation keeps a night darker than full adaptation, by the curve, and daylight is as "
    "before" *
    doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    Scene f(std::move(device));
    const DarkAdaptation limited{.mesopic = 0.0f};
    // A moonlit night: metered EV100 -1.875, adapted -2.875 at the -1 stop compensation. Limited: 0.4 of the 10.875
    // stops under the knee (8) is 4.35, under the 4.5 cap: EV100 1.475.
    const float night = nits_at(-1.875f);
    f.camera.set(limited);
    const float limited_night = f.sky_grey(night);
    f.camera.set(DarkAdaptation{.mode = DarkAdaptationMode::full});
    const float full_night = f.sky_grey(night);
    f.fixed_ev = 1.475f;
    CHECK(std::abs(limited_night - f.sky_grey(night)) <= 2.0f);
    f.fixed_ev = -2.875f;
    CHECK(std::abs(full_night - f.sky_grey(night)) <= 2.0f);  // full is the exposure before this setting
    CHECK(limited_night < full_night - 40.0f);
    // A deep night, 5 stops lower: full adaptation stops at the floor (-4), the shortfall at max_stops (4.5).
    f.fixed_ev = std::nullopt;
    f.camera.set(limited);
    const float deep = nits_at(-6.875f);
    const float limited_deep = f.sky_grey(deep);
    f.fixed_ev = 0.5f;
    CHECK(std::abs(limited_deep - f.sky_grey(deep)) <= 2.0f);
    // Darkness (below the histogram, nothing metered: deep space) keeps the floor in both modes.
    f.fixed_ev = std::nullopt;
    const float dark = nits_at(-9.0f);
    const float limited_dark = f.sky_grey(dark);
    f.fixed_ev = -4.0f;
    CHECK(std::abs(limited_dark - f.sky_grey(dark)) <= 2.0f);
    // Daylight: metered 14.125, adapted 13.125, above the knee: both modes match the fixed exposure.
    const float day = nits_at(14.125f);
    f.fixed_ev = 13.125f;
    const float fixed_day = f.sky_grey(day);
    f.fixed_ev = std::nullopt;
    CHECK(std::abs(f.sky_grey(day) - fixed_day) <= 2.0f);
    f.camera.set(DarkAdaptation{.mode = DarkAdaptationMode::full});
    CHECK(std::abs(f.sky_grey(day) - fixed_day) <= 2.0f);
}

TEST_CASE("[dark.AC2] dim light takes the rods' look: reds darken, blues pale, daylight keeps its color" *
          doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    Scene f(std::move(device));
    // A reddish and a bluish sky at 0.01 nits (rods only below 0.005): the same exposure either way (the metered
    // luminance does not depend on the look), so the shift shows in the channels.
    const math::vec3 red(0.8f, 0.2f, 0.1f);
    const math::vec3 blue(0.1f, 0.2f, 0.8f);
    const float dim = 0.01f / (0.2126f * 0.8f + 0.7152f * 0.2f + 0.0722f * 0.1f);
    f.camera.set(DarkAdaptation{.mesopic = 0.0f});
    const std::array<float, 3> red_cones = f.sky_color(red * dim);
    const std::array<float, 3> blue_cones = f.sky_color(blue * dim);
    f.camera.set(DarkAdaptation{.mesopic = 1.0f});
    const std::array<float, 3> red_rods = f.sky_color(red * dim);
    const std::array<float, 3> blue_rods = f.sky_color(blue * dim);
    CHECK(red_rods[0] < red_cones[0] - 10.0f);  // the red goes dark (Purkinje)
    // toward the rods' blue grey
    CHECK(red_rods[2] / std::max(red_rods[0], 1.0f) > red_cones[2] / std::max(red_cones[0], 1.0f) + 0.2f);
    CHECK(blue_rods[1] > blue_cones[1] + 5.0f);  // a blue looks brighter to rods than to cones, and paler
    // In full sunlight the cones see: the same image with or without the setting.
    const std::array<float, 3> day_rods = f.sky_color(red * 3000.0f);
    f.camera.set(DarkAdaptation{.mesopic = 0.0f});
    const std::array<float, 3> day_cones = f.sky_color(red * 3000.0f);
    for (std::size_t c = 0; c < 3; ++c) {
        CHECK(std::abs(day_rods[c] - day_cones[c]) <= 1.0f);
    }
}

TEST_CASE("[bloom.AC6] the glare is tight: most of it within a few texels, the rest falling as 1/r^3") {
    // Each octave of distance carries half the glow of the one inside it (falloff 1); 0 is ADR 0099's equal energy.
    const render::BloomChain tight = render::bloom_chain(1920, 1080, 0.12f);
    const render::BloomChain wide = render::bloom_chain(1920, 1080, 0.12f, 0.0f);
    REQUIRE(tight.levels == wide.levels);
    for (std::uint32_t k = 1; k + 1 < tight.levels; ++k) {
        CHECK(tight.weights.at(k) == doctest::Approx(0.5f * tight.weights.at(k - 1)).epsilon(1e-3));
        CHECK(wide.weights.at(k) == doctest::Approx(wide.weights.at(k - 1)).epsilon(1e-3));
    }
    CHECK(tight.weights.at(0) + tight.weights.at(1) > 0.7f);  // within 4 pixels of 1080
    // Screen-relative still: the 1440p chain puts its glow at the same sizes.
    const render::BloomChain qhd = render::bloom_chain(2560, 1440, 0.12f);
    float hd_octave = 0.0f;
    float qhd_octave = 0.0f;
    for (std::uint32_t k = 0; k < tight.levels; ++k) {
        hd_octave += tight.weights.at(k) * std::log2(tight.scale.at(k));
    }
    for (std::uint32_t k = 0; k < qhd.levels; ++k) {
        qhd_octave += qhd.weights.at(k) * std::log2(qhd.scale.at(k));
    }
    CHECK(std::abs(hd_octave - qhd_octave) < 0.15f);
}

TEST_CASE("[dark.AC4] limited adaptation exposes for a small bright area in view, as an eye looking at a crescent" *
          doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    Scene f(std::move(device));
    // A dim sky (metered 6.125, adapted 5.125; the curve alone: 6.275) and a lamp 9 stops brighter over 0.08 % of
    // the image. Full adaptation's highlight (the brightest 1 %) does not see it; limited's (0.05 %) would keep it
    // under white at 7.987 (its bin's upper edge, 15.25, less log2(16 x 1.2 x 8) = 7.263), and pulls the 2 stops it
    // may: EV100 7.125.
    const float sky = nits_at(6.125f);
    f.lamp(sky * 512.0f);
    f.camera.set(DarkAdaptation{.mesopic = 0.0f});
    const float limited = f.sky_grey(sky);
    f.camera.set(DarkAdaptation{.mode = DarkAdaptationMode::full});
    const float full = f.sky_grey(sky);
    f.fixed_ev = 7.125f;
    CHECK(std::abs(limited - f.sky_grey(sky)) <= 2.0f);
    f.fixed_ev = 5.125f;
    CHECK(std::abs(full - f.sky_grey(sky)) <= 2.0f);
}
