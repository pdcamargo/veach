// The screen-space text overlay (docs/specs/text-overlay/spec.md, VCH-192): the CPU layout (anchors, offsets, scale,
// lines, glyphs), the component from Luau and MCP, the overlay's place after every other feature and its pass on the
// null RHI, and the pixels on the platform's GPU against a CPU reference.

#include "support/gpu_device.hpp"
#include "support/test_support.hpp"

#include <veach/platform/window.hpp>
#include <veach/render/renderer.hpp>
#include <veach/render/text.hpp>
#include <veach/runtime/mcp_server.hpp>
#include <veach/runtime/replay.hpp>
#include <veach/veach.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <string>

using namespace veach;
using json = nlohmann::json;

namespace {

ScreenText block(std::string text, TextAnchor anchor, math::vec2 offset = {16.0f, 16.0f}, float scale = 1.0f) {
    return ScreenText{.text = std::move(text), .anchor = anchor, .offset = offset, .scale = scale};
}

/// A feature that draws a pass into scene_color, to see where the overlay lands among the others.
class MarkerFeature final : public render::RenderFeature {
public:
    explicit MarkerFeature(std::string name) : name_(std::move(name)) {}
    [[nodiscard]] std::string_view name() const override { return name_; }
    [[nodiscard]] Result<> prepare(rhi::Device&) override { return {}; }
    void record(render::RenderGraph& graph, const render::FrameContext& frame) override {
        graph.add_graphics_pass(
            name_, [&](render::PassBuilder& b) { b.color_target(frame.scene_color, rhi::LoadOp::load); },
            [](render::PassContext&) {});
    }

private:
    std::string name_;
};

/// A world with windows and ScreenText, rendered by a bare Renderer: the clear, then whatever features it is given.
struct Bare {
    std::unique_ptr<rhi::Device> device;
    World world;
    std::unique_ptr<render::Renderer> renderer;
    Entity window;

    explicit Bare(std::unique_ptr<rhi::Device> d) : device(std::move(d)) {
        world.import<CoreModule>();
        world.component<Window>();
        world.component<PrimaryWindow>();
        world.component<ScreenText>();
        renderer = std::make_unique<render::Renderer>(*device);
        renderer->add_extractor("screen_text", render::extract_screen_text);
        window = world.entity("window").add<PrimaryWindow>();
    }
    void frame(std::uint32_t width, std::uint32_t height) {
        window.set(Window{.width = width, .height = height});
        renderer->extract(world);
        renderer->render();
    }
    render::Image capture(std::uint32_t width, std::uint32_t height) {
        render::Image out;
        renderer->request_capture([&](Result<render::Image> image) {
            REQUIRE(image.has_value());
            out = std::move(*image);
        });
        frame(width, height);
        REQUIRE(out.width == width);
        return out;
    }
};

/// What the overlay should make of a cleared frame, pixel by pixel, from the layout: each block's panel, then its
/// glyphs' shadows one font pixel down and right, then its glyphs, blended with straight alpha (0..1 rgb).
std::vector<math::vec3> reference(const std::vector<ScreenText>& blocks, std::uint32_t width, std::uint32_t height) {
    const math::vec3 clear(render::background_color[0], render::background_color[1], render::background_color[2]);
    std::vector<math::vec3> image(std::size_t{width} * height, clear);
    const auto blend = [&](int x, int y, math::vec3 color, float alpha) {
        if (x >= 0 && y >= 0 && x < static_cast<int>(width) && y < static_cast<int>(height)) {
            math::vec3& p = image[(static_cast<std::size_t>(y) * width) + static_cast<std::size_t>(x)];
            p = color * alpha + p * (1.0f - alpha);
        }
    };
    const auto glyph_bit = [](const render::TextGlyph& g, std::uint32_t scale, int x, int y) {
        const int fx = (x - static_cast<int>(g.rect.min.x)) / static_cast<int>(scale);
        const int fy = (y - static_cast<int>(g.rect.min.y)) / static_cast<int>(scale);
        return ((render::font_glyph(g.glyph)[static_cast<std::size_t>(fy)] >> fx) & 1u) != 0u;
    };
    for (const ScreenText& b : blocks) {
        const render::TextLayout layout = render::layout_text(b, width, height);
        for (int y = static_cast<int>(layout.bounds.min.y); y < static_cast<int>(layout.bounds.max.y); ++y) {
            for (int x = static_cast<int>(layout.bounds.min.x); x < static_cast<int>(layout.bounds.max.x); ++x) {
                blend(x, y, math::vec3(0.0f), b.background * b.opacity);
            }
        }
        for (const bool shadow : {true, false}) {
            const int shift = shadow ? static_cast<int>(layout.scale) : 0;
            for (const render::TextGlyph& g : layout.glyphs) {
                for (int y = static_cast<int>(g.rect.min.y); y < static_cast<int>(g.rect.max.y); ++y) {
                    for (int x = static_cast<int>(g.rect.min.x); x < static_cast<int>(g.rect.max.x); ++x) {
                        if (glyph_bit(g, layout.scale, x, y)) {
                            blend(x + shift, y + shift, shadow ? math::vec3(0.0f) : b.color,
                                  shadow ? 0.85f * b.opacity : b.opacity);
                        }
                    }
                }
            }
        }
    }
    return image;
}

}  // namespace

TEST_CASE("[text.AC1] a block is placed against its anchor, inward by its offset, on whole pixels") {
    // "ab" at scale 1: 16 x 8 px of text, 3 px of panel around it: a 22 x 14 panel.
    constexpr std::uint32_t w = 640;
    constexpr std::uint32_t h = 360;
    const math::vec2 size{22.0f, 14.0f};
    const math::vec2 off{10.0f, 20.0f};
    const std::array<std::pair<TextAnchor, math::vec2>, 9> expected{{
        {TextAnchor::top_left, {10.0f, 20.0f}},
        {TextAnchor::top, {std::floor((w - size.x) / 2.0f) + 10.0f, 20.0f}},
        {TextAnchor::top_right, {w - 10.0f - size.x, 20.0f}},
        {TextAnchor::left, {10.0f, std::floor((h - size.y) / 2.0f) + 20.0f}},
        {TextAnchor::center, {std::floor((w - size.x) / 2.0f) + 10.0f, std::floor((h - size.y) / 2.0f) + 20.0f}},
        {TextAnchor::right, {w - 10.0f - size.x, std::floor((h - size.y) / 2.0f) + 20.0f}},
        {TextAnchor::bottom_left, {10.0f, h - 20.0f - size.y}},
        {TextAnchor::bottom, {std::floor((w - size.x) / 2.0f) + 10.0f, h - 20.0f - size.y}},
        {TextAnchor::bottom_right, {w - 10.0f - size.x, h - 20.0f - size.y}},
    }};
    for (const auto& [anchor, corner] : expected) {
        CAPTURE(static_cast<int>(anchor));
        const render::TextLayout l = render::layout_text(block("ab", anchor, off), w, h);
        CHECK(l.scale == 1);
        CHECK(l.lines == 1);
        CHECK(l.bounds.min == corner);
        CHECK(l.bounds.max == corner + size);
        CHECK(l.text.min == corner + 3.0f);
        CHECK(l.text.max == corner + size - 3.0f);
        REQUIRE(l.glyphs.size() == 2);
        CHECK(l.glyphs[0].glyph == render::glyph_index(U'a'));
        CHECK(l.glyphs[0].rect.min == l.text.min);
        CHECK(l.glyphs[1].rect.min == l.text.min + math::vec2(8.0f, 0.0f));
        CHECK(l.glyphs[1].rect.max == l.text.min + math::vec2(16.0f, 8.0f));
        for (const render::TextGlyph& g : l.glyphs) {
            CHECK(g.rect.min == math::floor(g.rect.min));  // whole pixels: crisp glyphs
        }
    }
    // A fractional offset rounds to whole pixels.
    CHECK(render::layout_text(block("ab", TextAnchor::top_left, {10.4f, 19.6f}), w, h).bounds.min ==
          math::vec2(10.0f, 20.0f));
}

TEST_CASE("[text.AC2] the scale is automatic from the target height, or set, in whole font pixels") {
    ScreenText automatic{.text = "x"};
    CHECK(render::text_scale(automatic, 360) == 1);
    CHECK(render::text_scale(automatic, 720) == 1);
    CHECK(render::text_scale(automatic, 1080) == 2);
    CHECK(render::text_scale(automatic, 1440) == 3);
    CHECK(render::text_scale(automatic, 2160) == 4);
    automatic.scale = 2.6f;
    CHECK(render::text_scale(automatic, 360) == 3);
    automatic.scale = 0.2f;
    CHECK(render::text_scale(automatic, 2160) == 1);
    // Everything scales: glyphs, line pitch, padding and the shadow's offset (a font pixel).
    const render::TextLayout l = render::layout_text(ScreenText{.text = "a\nb"}, 1920, 1080);
    CHECK(l.scale == 2);
    REQUIRE(l.glyphs.size() == 2);
    CHECK(l.glyphs[0].rect.max - l.glyphs[0].rect.min == math::vec2(16.0f));
    CHECK(l.glyphs[1].rect.min.y - l.glyphs[0].rect.min.y == 20.0f);
    CHECK(l.bounds.max - l.bounds.min == math::vec2(16.0f + 12.0f, 36.0f + 12.0f));
}

TEST_CASE("[text.AC3] lines, alignment, spaces, the degree sign and unknown characters") {
    // Lines align to the anchor's side: left, right, or centered (in whole font pixels).
    const std::string text = "abcd\nab";
    const auto second_line = [&](TextAnchor anchor) {
        const render::TextLayout l = render::layout_text(block(text, anchor), 640, 360);
        REQUIRE(l.glyphs.size() == 6);
        CHECK(l.lines == 2);
        CHECK(l.glyphs[4].rect.min.y == l.text.min.y + 10.0f);  // text_line_pitch
        return l.glyphs[4].rect.min.x - l.text.min.x;
    };
    CHECK(second_line(TextAnchor::top_left) == 0.0f);
    CHECK(second_line(TextAnchor::bottom_right) == 16.0f);
    CHECK(second_line(TextAnchor::center) == 8.0f);

    // A space takes room but draws nothing; a tab is a space; '\r' is dropped.
    const render::TextLayout spaced = render::layout_text(block("a b\tc\r", TextAnchor::top_left), 640, 360);
    REQUIRE(spaced.glyphs.size() == 3);
    CHECK(spaced.glyphs[1].rect.min.x - spaced.glyphs[0].rect.min.x == 16.0f);
    CHECK(spaced.text.max.x - spaced.text.min.x == 40.0f);

    // UTF-8: the degree sign has a glyph; anything else is one box per code point, and a broken byte one box.
    CHECK(render::glyphs_of("12\xC2\xB0"
                            "C") == std::vector<std::uint32_t>{render::glyph_index(U'1'), render::glyph_index(U'2'),
                                                               render::glyph_degree, render::glyph_index(U'C')});
    CHECK(render::glyphs_of("\xC3\xA9\xE2\x82\xAC\xF0\x9F\x9A\x80") ==
          std::vector<std::uint32_t>(3, render::glyph_missing));  // é € and a rocket
    CHECK(render::glyphs_of("\xFF"
                            "a") == std::vector<std::uint32_t>{render::glyph_missing, render::glyph_index(U'a')});
    CHECK(render::glyph_index(U'\x01') == render::glyph_missing);
    CHECK(render::glyph_index(U'~') == 94);
    // The font: 'A' (IBM VGA 8x8) and the degree sign, rows top first, bit x = column x.
    CHECK(std::ranges::equal(render::font_glyph(render::glyph_index(U'A')),
                             std::array<std::uint8_t, 8>{0x0c, 0x1e, 0x33, 0x33, 0x3f, 0x33, 0x33, 0x00}));
    CHECK(std::ranges::equal(render::font_glyph(render::glyph_degree),
                             std::array<std::uint8_t, 8>{0x1c, 0x36, 0x36, 0x1c, 0x00, 0x00, 0x00, 0x00}));
    CHECK(std::ranges::equal(render::font_glyph(1000), render::font_glyph(render::glyph_missing)));

    // Nothing to draw: no glyphs and an empty panel.
    for (const char* empty : {"", "\n", "   "}) {
        const render::TextLayout l = render::layout_text(block(empty, TextAnchor::top_left), 640, 360);
        CHECK(l.glyphs.empty());
        if (std::string_view(empty) != "   ") {
            CHECK(l.bounds.max == l.bounds.min);
        }
    }
}

TEST_CASE("[text.AC4] ScreenText is reflected and Scriptable: set from Luau, read and written over MCP, display only") {
    test::TempProject project("text-overlay");
    project.write("veach.project.json", R"({"name": "text-overlay"})");
    project.write("main.luau", R"(--!strict
local veach = require("@veach")
local c = veach.components
local hud = veach.spawn("hud")
hud:set(c.ScreenText, { text = "ALT 1.2 km\n-12 °C", anchor = "top_right", color = vector.create(1, 0.5, 0) })
veach.system("ReadHud", "PostSimulation", veach.query(c.ScreenText), function(e, t)
	if t.anchor == "top_right" then
		veach.log.info(`hud {t.anchor} {t.offset.x} {t.background} {t.visible}`)
	end
end)
veach.spawn("hidden"):set(c.ScreenText, { text = "x", visible = false })
)");
    Engine engine(test::headless_config(project.path(), "main.luau", 3));
    REQUIRE(engine.init().has_value());
    test::LogCapture logs;
    REQUIRE(engine.start().has_value());
    for (int i = 0; i < 2; ++i) {
        REQUIRE(engine.frame());
    }
    CHECK_MESSAGE(logs.errors().empty(), logs.errors());
    CHECK(logs.contains("hud top_right 16 0.55"));  // read back in Luau: the enum by name, the vec2 as { x, y }
    const Entity hud = engine.world().lookup("hud");
    REQUIRE(hud);
    const ScreenText& text = hud.get<ScreenText>();
    CHECK(text.text ==
          "ALT 1.2 km\n-12 \xC2\xB0"
          "C");
    CHECK(text.anchor == TextAnchor::top_right);
    CHECK(text.color == math::vec3(1.0f, 0.5f, 0.0f));
    CHECK(text.offset == math::vec2(16.0f, 16.0f));  // defaults for what the script left out
    CHECK(text.background == doctest::Approx(0.55f));
    CHECK(text.visible);

    McpServer server(engine);
    const auto call = [&](const std::string& tool, json arguments) {
        const json r = server.handle({{"jsonrpc", "2.0"},
                                      {"id", 1},
                                      {"method", "tools/call"},
                                      {"params", {{"name", tool}, {"arguments", arguments}}}});
        REQUIRE_FALSE(r["result"].value("isError", false));
        return json::parse(r["result"]["content"][0]["text"].get<std::string>());
    };
    const json got = call("get_component", {{"entity", "hud"}, {"component", "ScreenText"}});
    CHECK(got["anchor"] == "top_right");
    CHECK(got["offset"]["x"] == 16.0);
    call("set_component", {{"entity", "hud"},
                           {"component", "ScreenText"},
                           {"value", {{"text", "LANDED"}, {"anchor", "bottom"}, {"scale", 3}}}});
    CHECK(hud.get<ScreenText>().text == "LANDED");
    CHECK(hud.get<ScreenText>().anchor == TextAnchor::bottom);
    CHECK(hud.get<ScreenText>().scale == 3.0f);

    // DisplayOnly: a HUD's text (with the frame time in it, say) is not simulation state, so a recording replays.
    const StateHash before = simulation_hash(engine.world());
    hud.set(ScreenText{.text = "16.7 ms"});
    CHECK(simulation_hash(engine.world()).total == before.total);
    for (const auto& [name, hash] : before.components) {
        CHECK(name.find("ScreenText") == std::string::npos);
    }
}

TEST_CASE("[text.AC5] overlays record after every other feature, and the pass runs on the null RHI") {
    // A bare renderer: the overlay registered first still draws after a feature registered after it.
    auto device = rhi::create_device({.backend = rhi::Backend::null});
    REQUIRE(device.has_value());
    Bare bare(std::move(*device));
    bare.renderer->add_feature(std::make_unique<render::TextRenderer>());
    bare.renderer->add_feature(std::make_unique<MarkerFeature>("late scene"));
    bare.world.entity("a").set(ScreenText{.text = "first"});
    bare.world.entity("b").set(ScreenText{.text = "second", .anchor = TextAnchor::bottom_right});
    bare.world.entity("c").set(ScreenText{.text = "hidden", .visible = false});
    test::LogCapture logs;
    bare.frame(640, 360);
    CHECK_MESSAGE(logs.errors().empty(), logs.errors());
    const std::string& plan = bare.renderer->last_graph();
    const auto scene = plan.find("late scene [graphics]");
    const auto text = plan.find("text overlay [graphics]");
    REQUIRE(scene != std::string::npos);
    REQUIRE(text != std::string::npos);
    CHECK(text > scene);
    CHECK(plan.find("reads text overlay quads") != std::string::npos);
    CHECK(plan.find("reads text overlay font") != std::string::npos);
    const render::TextFrame* frame = bare.renderer->render_world().get<render::TextFrame>();
    REQUIRE(frame != nullptr);
    REQUIRE(frame->blocks.size() == 2);  // the hidden one is not extracted; entity-id order
    CHECK(frame->blocks[0].text == "first");
    CHECK(frame->blocks[1].text == "second");

    // Nothing to draw: no pass.
    for (const char* name : {"a", "b", "c"}) {
        bare.world.lookup(name).remove<ScreenText>();
    }
    bare.frame(640, 360);
    CHECK(bare.renderer->last_graph().find("text overlay") == std::string::npos);

    // The engine registers the feature in every app: a headless run on the null RHI draws a block, error-free.
    test::TempProject project("text-overlay-null");
    project.write("veach.project.json", R"({"name": "text-overlay-null"})");
    project.write("main.luau", R"(--!strict
local veach = require("@veach")
veach.spawn("hud"):set(veach.components.ScreenText, { text = "hello", anchor = "center" })
)");
    Engine engine(test::headless_config(project.path(), "main.luau", 10));
    REQUIRE(engine.init().has_value());
    REQUIRE(engine.start().has_value());
    for (int i = 0; i < 3; ++i) {
        REQUIRE(engine.frame());
    }
    CHECK_MESSAGE(logs.errors().empty(), logs.errors());
    CHECK(services(engine.world()).get<render::Renderer>().last_graph().find("text overlay [graphics]") !=
          std::string::npos);
}

TEST_CASE("[text.AC6] on the GPU, glyphs, shadows and panels land where the layout says, in their colors" *
          doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    Bare bare(std::move(device));
    bare.renderer->add_feature(std::make_unique<render::TextRenderer>());
    // A panel block at scale 3, and one without a panel, half transparent, with the degree sign and a box.
    const std::vector<ScreenText> blocks{
        ScreenText{.text = "Ag\n#",
                   .anchor = TextAnchor::top_left,
                   .offset = {10.0f, 12.0f},
                   .scale = 3.0f,
                   .color = {1.0f, 0.5f, 0.0f}},
        ScreenText{.text = "-12\xC2\xB0"
                           "C \xC3\xA9",
                   .anchor = TextAnchor::bottom_right,
                   .offset = {8.0f, 6.0f},
                   .scale = 2.0f,
                   .color = {0.2f, 0.9f, 1.0f},
                   .opacity = 0.75f,
                   .background = 0.0f},
    };
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        bare.world.entity(std::format("block{}", i).c_str()).set(blocks[i]);
    }
    constexpr std::uint32_t w = 320;
    constexpr std::uint32_t h = 180;
    const render::Image image = bare.capture(w, h);
    const std::vector<math::vec3> expected = reference(blocks, w, h);
    int lit = 0;
    int wrong = 0;
    int worst = 0;
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t i = (std::size_t{y} * w) + x;
            for (int k = 0; k < 3; ++k) {
                const int want = static_cast<int>(std::lround(expected[i][k] * 255.0f));
                const int got = image.rgba[(i * 4) + static_cast<std::size_t>(k)];
                const int diff = std::abs(want - got);
                worst = std::max(worst, diff);
                if (diff > 2) {
                    ++wrong;
                }
            }
            if (image.rgba[i * 4] > 200) {
                ++lit;  // the first block's orange glyph pixels
            }
        }
    }
    CHECK_MESSAGE(wrong == 0, "channels off by more than 2: ", wrong, " (worst ", worst, ")");
    CHECK(lit > 100);
    // Spot checks: 'A''s top-left lit font pixel (row 0, column 2) is orange, its first column dark panel.
    const render::TextLayout l = render::layout_text(blocks[0], w, h);
    const auto at = [&](float x, float y) {
        const std::size_t i = (static_cast<std::size_t>(y) * w) + static_cast<std::size_t>(x);
        return std::array<int, 3>{image.rgba[i * 4], image.rgba[(i * 4) + 1], image.rgba[(i * 4) + 2]};
    };
    const math::vec2 a = l.glyphs.at(0).rect.min;
    const std::array<int, 3> orange = at(a.x + (2.0f * 3.0f) + 1.0f, a.y + 1.0f);
    CHECK(orange[0] >= 253);
    CHECK(std::abs(orange[1] - 128) <= 2);
    CHECK(orange[2] <= 2);
    const std::array<int, 3> panel = at(a.x + 1.0f, a.y + 1.0f);
    CHECK(panel[0] <= 8);  // the clear color (13, 13, 20) under a 0.55 black panel
}
