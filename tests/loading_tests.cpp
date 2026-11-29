// The loading screen (docs/specs/loading-screen/spec.md, ADR 0127): holds, checks, the cover, the terrain's loading
// mode and its class cache.

#include <doctest/doctest.h>

#include "support/terrain_fields.hpp"
#include "support/test_support.hpp"

#include <veach/core/jobs.hpp>
#include <veach/render/text.hpp>
#include <veach/runtime/loading.hpp>
#include <veach/veach.hpp>
#include <veach/voxel/terrain.hpp>

#include <filesystem>
#include <format>
#include <memory>
#include <string>

using namespace veach;

namespace {

/// A headless engine with a check that becomes ready once `ready_after` frames have passed.
struct Loaded {
    test::TempProject project{"loading"};
    std::unique_ptr<Engine> engine;
    std::shared_ptr<int> frames = std::make_shared<int>(0);

    explicit Loaded(int ready_after, std::string script = "--!strict\n") {
        project.write("veach.project.json", R"({"name": "loading"})");
        project.write("main.luau", script);
        engine = std::make_unique<Engine>(test::headless_config(project.path(), "main.luau", 0));
        REQUIRE(engine->init().has_value());
        auto* checks = services(engine->world()).find<LoadingChecks>();
        REQUIRE(checks != nullptr);
        checks->add("test", "Test", [frames = frames, ready_after](World&) {
            ++*frames;
            LoadingProgress p;
            p.ready = *frames > ready_after;
            p.fraction = std::min(1.0, static_cast<double>(*frames) / static_cast<double>(ready_after));
            if (!p.ready) {
                p.detail = std::format("{} / {}", *frames, ready_after);
            }
            return p;
        });
        REQUIRE(engine->start().has_value());
    }
    [[nodiscard]] std::uint64_t steps() const { return engine->world().get<Time>().fixed_step; }
};

}  // namespace

TEST_CASE("[loading.AC1] a LoadingScreen holds the fixed steps until every check is ready, frames keep running") {
    Loaded l(10);
    begin_loading(l.engine->world(), "Somewhere");
    CHECK(services(l.engine->world()).get<SimulationHolds>().held());
    for (int i = 0; i < 8; ++i) {
        REQUIRE(l.engine->frame());
    }
    CHECK(l.steps() == 0);  // held: no step ran, but the frames did (the checks were asked each one)
    CHECK(*l.frames == 8);
    CHECK(loading(l.engine->world()));
    for (int i = 0; i < 10; ++i) {
        REQUIRE(l.engine->frame());
    }
    // Ready after its 11th answer and three ready frames in a row; the steps run from then on.
    const Entity e = l.engine->world().lookup("loading");
    REQUIRE(e);
    CHECK_FALSE(loading(l.engine->world()));
    CHECK_FALSE(services(l.engine->world()).get<SimulationHolds>().held());
    CHECK(l.steps() > 0);
    CHECK(l.steps() < 10);
}

TEST_CASE("[loading.AC2] the cover and its text draw over everything, then fade out and the component goes") {
    Loaded l(3);
    l.engine->world().entity("hud").set(ScreenText{.text = "HUD"});
    begin_loading(l.engine->world(), "Landing at the canyon");
    REQUIRE(l.engine->frame());
    const Entity e = l.engine->world().lookup("loading");
    REQUIRE(e);
    const Entity cover = e.lookup("cover");
    const Entity text = e.lookup("text");
    REQUIRE(cover);
    REQUIRE(text);
    CHECK(cover.get<ScreenFill>().opacity == doctest::Approx(1.0f));
    CHECK(cover.get<ScreenFill>().layer > 0);
    CHECK(text.get<ScreenText>().layer > cover.get<ScreenFill>().layer);
    const std::string shown = text.get<ScreenText>().text;
    CHECK(shown.starts_with("Landing at the canyon"));
    CHECK(shown.find("Test: 1 / 3") != std::string::npos);
    // Ready, then fading for fade_s (0.6 s of fixed frames headless), then gone with its overlay.
    bool faded = false;
    for (int i = 0; i < 60 && e.has<LoadingScreen>(); ++i) {
        REQUIRE(l.engine->frame());
        if (e.has<LoadingScreen>() && e.get<LoadingScreen>().ready) {
            const Entity c = e.lookup("cover");
            faded = faded || (c && c.get<ScreenFill>().opacity < 1.0f);
        }
    }
    CHECK(faded);
    CHECK_FALSE(e.has<LoadingScreen>());
    CHECK_FALSE(e.lookup("cover"));
    CHECK(l.engine->world().lookup("hud"));
}

TEST_CASE("[loading.AC3] the progress figure never falls and the text shows the title, a bar and what is left") {
    LoadingScreen s{.title = "Title", .progress = 0.5f, .status = "Ground: 3 / 6 pieces"};
    const std::string t = loading_text(s);
    CHECK(t.starts_with("Title\n\n["));
    CHECK(t.find("################................]  50 %") != std::string::npos);
    CHECK(t.ends_with("Ground: 3 / 6 pieces"));
    s.ready = true;
    CHECK(loading_text(s).find("Ground") == std::string::npos);

    Loaded l(6);
    begin_loading(l.engine->world(), "X");
    float last = 0.0f;
    const Entity e = l.engine->world().lookup("loading");
    for (int i = 0; i < 6; ++i) {
        REQUIRE(l.engine->frame());
        const float p = e.get<LoadingScreen>().progress;
        CHECK(p >= last);
        last = p;
    }
    CHECK(last > 0.5f);
    begin_loading(l.engine->world(), "Y");  // a jump: a new figure
    CHECK(e.get<LoadingScreen>().progress == 0.0f);
}

TEST_CASE("[loading.AC4] a loading screen past its timeout plays anyway and says what was still loading") {
    Loaded l(1'000'000);
    Entity e = begin_loading(l.engine->world(), "Slow");
    LoadingScreen s = e.get<LoadingScreen>();
    s.timeout_s = 0.25;  // 15 fixed frames headless: never the wall clock
    e.set(s);
    test::LogCapture logs;
    for (int i = 0; i < 20; ++i) {
        REQUIRE(l.engine->frame());
    }
    CHECK_FALSE(loading(l.engine->world()));
    CHECK(logs.contains("'Slow' timed out"));
    CHECK(logs.contains("Test:"));
}

TEST_CASE("[loading.AC5] LoadingScreen is Scriptable: a script starts one and the steps hold") {
    Loaded l(4, R"(--!strict
local veach = require("@veach")
local c = veach.components
veach.spawn("loading"):set(c.LoadingScreen, { title = "From Luau" })
)");
    REQUIRE(l.engine->frame());
    CHECK(l.steps() == 0);
    const Entity e = l.engine->world().lookup("loading");
    REQUIRE(e);
    CHECK(e.get<LoadingScreen>().title == "From Luau");
    for (int i = 0; i < 10; ++i) {
        REQUIRE(l.engine->frame());
    }
    CHECK(l.steps() > 0);
}

TEST_CASE("[loading.AC6] the terrain's loading mode settles at the loading lambda, then recovers the full one") {
    const auto rock = test::lumpy_sphere(200.0);
    JobSystem jobs(4);
    voxel::TerrainSettings s;
    s.octree = voxel::OctreeBounds::around_origin(rock->max_extent() + 16.0);
    s.lambda = 4.0;
    s.loading_lambda = 2.0;
    s.asynchronous = false;
    voxel::TerrainBody body(rock, s);
    const std::array<std::array<double, 3>, 1> viewer{{{0.0, 205.0, 0.0}}};
    body.set_viewers(viewer);
    body.set_loading(true);
    voxel::StreamStats st;
    int updates = 0;
    for (; updates < 400 && !st.settled(); ++updates) {
        st = body.update(jobs);
    }
    REQUIRE(st.settled());
    CHECK(st.lambda == doctest::Approx(2.0));
    CHECK(st.full_lambda == doctest::Approx(2.0));
    const std::uint32_t loading_chunks = st.drawn;
    body.set_loading(false);
    for (int i = 0; i < 2000 && !(st.settled() && st.lambda >= 4.0); ++i) {
        st = body.update(jobs);
    }
    CHECK(st.settled());
    CHECK(st.lambda == doctest::Approx(4.0));
    CHECK(st.drawn > loading_chunks);  // the full detail is more chunks
}

TEST_CASE("[loading.AC7] the class cache restores a body's box classes: the same selection, no classification") {
    test::TempProject project("classes");
    const auto rock = test::lumpy_sphere(200.0);
    JobSystem jobs(4);
    voxel::TerrainSettings s;
    s.octree = voxel::OctreeBounds::around_origin(rock->max_extent() + 16.0);
    s.asynchronous = false;
    s.class_cache = project.path() / "cache" / "classes.bin";
    s.class_cache_key = 42;
    const std::array<std::array<double, 3>, 1> viewer{{{0.0, 205.0, 0.0}}};
    std::uint64_t first_hash = 0;
    std::uint32_t first_classified = 0;
    {
        voxel::TerrainBody body(rock, s);
        body.set_viewers(viewer);
        for (int i = 0; i < 200; ++i) {
            const voxel::StreamStats st = body.update(jobs);
            first_classified += st.classified;
        }
        first_hash = body.drawn_hash();
        body.stop();
    }
    REQUIRE(std::filesystem::exists(s.class_cache));
    CHECK(first_classified > 0);
    {
        voxel::TerrainBody body(rock, s);
        body.set_viewers(viewer);
        std::uint32_t classified = 0;
        for (int i = 0; i < 200; ++i) {
            classified += body.update(jobs).classified;
        }
        CHECK(classified == 0);
        CHECK(body.drawn_hash() == first_hash);
    }
    s.class_cache_key = 43;  // another source: the file is ignored
    voxel::TerrainBody other(rock, s);
    other.set_viewers(viewer);
    CHECK(other.update(jobs).classified > 0);
}

TEST_CASE("[loading.AC8] ScreenFill and ScreenText draw by layer, then entity id") {
    test::TempProject project("fill");
    project.write("veach.project.json", R"({"name": "fill"})");
    project.write("main.luau", "--!strict\n");
    Engine engine(test::headless_config(project.path(), "main.luau", 0));
    REQUIRE(engine.init().has_value());
    World& w = engine.world();
    w.entity("top").set(ScreenText{.text = "top", .layer = 2});
    w.entity("cover").set(ScreenFill{.opacity = 0.5f, .layer = 1});
    w.entity("under").set(ScreenText{.text = "under"});
    w.entity("hidden").set(ScreenFill{.visible = false});
    render::RenderWorld out;
    render::extract_screen_text(w, out);
    const render::TextFrame* frame = out.get<render::TextFrame>();
    REQUIRE(frame != nullptr);
    REQUIRE(frame->order.size() == 3);
    CHECK_FALSE(frame->order[0].fill);
    CHECK(frame->blocks[frame->order[0].index].text == "under");
    CHECK(frame->order[1].fill);
    CHECK(frame->fills[frame->order[1].index].opacity == doctest::Approx(0.5f));
    CHECK(frame->blocks[frame->order[2].index].text == "top");
}
