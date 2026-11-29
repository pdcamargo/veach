// Render scale and dynamic resolution (docs/specs/render-scale/spec.md, ADR 0128): the internal resolution, the
// high-DPI cap, the dynamic controller, the views the renderer resolves, and the transient pool letting old sizes go.
// The upsampling itself is tested by images (`render scale: 75% upsampled matches native`, rscale.AC5).

#include "support/test_support.hpp"

#include <veach/render/render_graph.hpp>
#include <veach/render/renderer.hpp>
#include <veach/rhi/rhi.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <memory>

using namespace veach;

namespace {

/// What the GPU would take at `scale`: a fixed part (shadows, the clouds at the output's size) and a part that follows
/// the pixels shaded.
double model_ms(float scale, double fixed_ms, double pixel_ms) {
    return fixed_ms + pixel_ms * static_cast<double>(scale) * static_cast<double>(scale);
}

/// Runs the controller `frames` frames against the model, with the frames-in-flight lag a GPU timing has; returns the
/// scales it chose, one per frame.
std::vector<float> run(render::DynamicScale& state, const RenderScale& settings, std::uint32_t frames, double fixed_ms,
                       double pixel_ms, float cap = 1.0f) {
    std::vector<float> scales;
    double gpu_ms = 0.0;  // the first frame has no timing yet
    for (std::uint32_t i = 0; i < frames; ++i) {
        const float s = render::next_dynamic_scale(state, settings, cap, gpu_ms);
        scales.push_back(s);
        // The timing that arrives is two frames old (frames in flight).
        gpu_ms = model_ms(scales.size() >= 3 ? scales[scales.size() - 3] : scales.front(), fixed_ms, pixel_ms);
    }
    return scales;
}

}  // namespace

TEST_CASE("[rscale.AC1] the internal resolution is the output's times the scale, never above it") {
    CHECK(render::scaled_size(2560, 1440, 0.75f) == std::pair<std::uint32_t, std::uint32_t>{1920, 1080});
    CHECK(render::scaled_size(3024, 1834, 0.75f) == std::pair<std::uint32_t, std::uint32_t>{2268, 1376});
    CHECK(render::scaled_size(2560, 1440, 1.0f) == std::pair<std::uint32_t, std::uint32_t>{2560, 1440});
    CHECK(render::scaled_size(2560, 1440, 1.5f) == std::pair<std::uint32_t, std::uint32_t>{2560, 1440});
    CHECK(render::scaled_size(3, 2, 0.1f) == std::pair<std::uint32_t, std::uint32_t>{1, 1});

    // On a 2x Retina window, at most 1.5 rendered pixels per point: 75%. At 1x, or headless, no cap. 0 turns it off.
    const RenderScale defaults;
    CHECK(render::render_scale_cap(defaults, 2.0f) == doctest::Approx(0.75f));
    CHECK(render::render_scale_cap(defaults, 1.0f) == doctest::Approx(1.0f));
    CHECK(render::render_scale_cap(RenderScale{.max_pixels_per_point = 0.0f}, 2.0f) == doctest::Approx(1.0f));
    // Dynamic: its max_scale, still under the cap, never under min_scale.
    const RenderScale dynamic{.mode = RenderScaleMode::dynamic, .scale = 0.75f, .min_scale = 0.5f, .max_scale = 0.9f};
    CHECK(render::render_scale_cap(dynamic, 1.0f) == doctest::Approx(0.9f));
    CHECK(render::render_scale_cap(dynamic, 2.0f) == doctest::Approx(0.75f));
    CHECK(render::render_scale_cap(RenderScale{.mode = RenderScaleMode::dynamic, .min_scale = 0.8f}, 2.0f) ==
          doctest::Approx(0.8f));
    // Below native resolution the jitter takes 16 positions, at it 8 (taa.AC1).
    CHECK(render::taa_jitter_period(1.0f) == 8);
    CHECK(render::taa_jitter_period(0.75f) == 16);
}

TEST_CASE("[rscale.AC2] dynamic resolution settles on the target without pumping") {
    const RenderScale settings{
        .mode = RenderScaleMode::dynamic, .scale = 0.75f, .min_scale = 0.5f, .max_scale = 1.0f, .target_ms = 16.6f};
    SUBCASE("over budget: it steps down, then holds") {
        // 4 ms fixed plus 24 ms of pixels at 100%: 17.5 ms at 75%, 16.6 at about 71%.
        render::DynamicScale state;
        const std::vector<float> scales = run(state, settings, 600, 4.0, 24.0);
        CHECK(scales.front() == doctest::Approx(0.75f));
        const float settled = scales.back();
        CHECK(model_ms(settled, 4.0, 24.0) <= 16.6);
        CHECK(model_ms(settled, 4.0, 24.0) >= 0.8 * 16.6);
        // Over the last five seconds: no change at all (the dead band holds it).
        for (std::size_t i = scales.size() - 300; i < scales.size(); ++i) {
            CHECK(scales[i] == settled);
        }
        // Each step is at most 10% down; changes are at least a settling time apart.
        std::size_t last_change = 0;
        for (std::size_t i = 1; i < scales.size(); ++i) {
            if (scales[i] != scales[i - 1]) {
                CHECK(scales[i - 1] - scales[i] <= 0.1f + 1e-4f);
                CHECK(i - last_change >= render::dynamic_scale_latency + render::dynamic_scale_window);
                last_change = i;
            }
        }
    }
    SUBCASE("plenty of headroom: it climbs slowly to the top") {
        render::DynamicScale state;
        const std::vector<float> scales = run(state, settings, 900, 2.0, 6.0);
        CHECK(scales.back() == doctest::Approx(1.0f));
        for (std::size_t i = 1; i < scales.size(); ++i) {
            CHECK(scales[i] - scales[i - 1] <= 0.05f + 1e-4f);  // at most 5% up a step
        }
    }
    SUBCASE("a GPU that can't make it: the lowest scale") {
        render::DynamicScale state;
        CHECK(run(state, settings, 900, 20.0, 30.0).back() == doctest::Approx(0.5f));
    }
    SUBCASE("in the dead band: it holds where it started") {
        render::DynamicScale state;
        const std::vector<float> scales = run(state, settings, 600, 6.0, 15.0);  // 14.4 ms at 75%
        for (const float s : scales) {
            CHECK(s == doctest::Approx(0.75f));
        }
    }
    SUBCASE("no timings (headless): it holds") {
        render::DynamicScale state;
        for (int i = 0; i < 100; ++i) {
            CHECK(render::next_dynamic_scale(state, settings, 1.0f, 0.0) == doctest::Approx(0.75f));
        }
    }
    SUBCASE("a lower cap (a Retina window) moves it at once") {
        render::DynamicScale state;
        CHECK(render::next_dynamic_scale(state, settings, 1.0f, 0.0) == doctest::Approx(0.75f));
        CHECK(render::next_dynamic_scale(state, settings, 0.6f, 10.0) == doctest::Approx(0.6f));
    }
    SUBCASE("one slow frame in eight does not move it") {
        render::DynamicScale state;
        float s = render::next_dynamic_scale(state, settings, 1.0f, 0.0);
        for (int i = 0; i < 400; ++i) {
            s = render::next_dynamic_scale(state, settings, 1.0f, i % 8 == 0 ? 60.0 : 15.0);
        }
        CHECK(s == doctest::Approx(0.75f));
    }
}

namespace {

/// Records the primary view the features see.
class ScaleProbe final : public render::RenderFeature {
public:
    explicit ScaleProbe(render::RenderView& seen) : seen_(seen) {}
    [[nodiscard]] std::string_view name() const override { return "test.scale_probe"; }
    [[nodiscard]] Result<> prepare(rhi::Device& /*device*/) override { return {}; }
    void record(render::RenderGraph& /*graph*/, const render::FrameContext& frame) override {
        if (frame.view != nullptr) {
            seen_ = *frame.view;
        }
    }

private:
    render::RenderView& seen_;
};

struct ScaleFixture {
    std::unique_ptr<rhi::Device> device = std::move(*rhi::create_device({}));
    render::Renderer renderer{*device};
    World world;
    render::RenderView seen;
    Entity camera;

    ScaleFixture() {
        world.import<CoreModule>();
        renderer.add_feature(std::make_unique<ScaleProbe>(seen));
        camera = world.entity("camera").set(Transform{}).set(Camera{math::radians(60.0f), 0.1f, true});
    }
    const render::RenderView& render() {
        propagate_transforms(world);
        renderer.extract(world);
        renderer.render();
        return seen;
    }
};

}  // namespace

TEST_CASE("[rscale.AC3] the renderer resolves each view's internal resolution before features record") {
    ScaleFixture f;
    // No RenderScale: native (headless has no high-DPI cap).
    const render::RenderView& native = f.render();
    CHECK(native.render_width == 1280);
    CHECK(native.render_height == 720);
    CHECK(native.render_scale == 1.0f);

    f.camera.set(RenderScale{.scale = 0.75f});
    const render::RenderView& scaled = f.render();
    CHECK(scaled.width == 1280);  // the output stays
    CHECK(scaled.render_width == 960);
    CHECK(scaled.render_height == 540);
    CHECK(f.renderer.render_scale_status().scale == doctest::Approx(0.75f));
    CHECK(std::abs(scaled.jitter.x) < 0.5f);

    // Dynamic, headless: it holds its starting scale (reproducible runs) and says it is not adapting.
    f.camera.set(RenderScale{.mode = RenderScaleMode::dynamic, .scale = 0.6f});
    for (int i = 0; i < 30; ++i) {
        CHECK(f.render().render_width == 768);
    }
    CHECK_FALSE(f.renderer.render_scale_status().adapting);
    CHECK(f.renderer.render_scale_status().mode == RenderScaleMode::dynamic);

    // Without temporal AA there is no upsampling: native.
    f.camera.set(AntiAliasing{.temporal = false});
    CHECK(f.render().render_width == 1280);
    CHECK(f.renderer.render_scale_status().scale == 1.0f);
}

TEST_CASE("[rscale.AC4] the transient pool lets go of sizes no frame uses any more") {
    std::unique_ptr<rhi::Device> device = std::move(*rhi::create_device({}));
    render::TransientPool pool(*device);
    const auto frame = [&](std::uint32_t width) {
        (void)*pool.acquire({width, 64, rhi::Format::rgba16_float, rhi::TextureUsage::storage, "t"});
        pool.release_all();
    };
    // Ten sizes, one after another, as dynamic resolution moves: only the recent ones stay.
    for (std::uint32_t size = 100; size < 110; ++size) {
        for (std::uint64_t i = 0; i < render::TransientPool::keep_frames / 2; ++i) {
            frame(size);
        }
    }
    CHECK(pool.size() <= 4);
    // A size in use every frame is kept.
    for (std::uint64_t i = 0; i < 3 * render::TransientPool::keep_frames; ++i) {
        frame(200);
    }
    CHECK(pool.size() == 1);
}
