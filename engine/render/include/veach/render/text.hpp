#pragma once

// Screen-space text overlay (docs/specs/text-overlay/spec.md, VCH-192). Any entity with a ScreenText draws a block of
// text over the finished, tone-mapped frame, in an embedded 8x8 bitmap font (the public-domain IBM VGA glyphs), with
// an optional dark panel behind the block and a one-font-pixel drop shadow under every glyph so it reads on snow and
// clouds. No Transform needed; blocks draw in entity-id order. Registered (reflected, Scriptable) by the RenderModule,
// so every app has it from C++, Luau and MCP alike (ADR 0113):
//
//   world.entity("speed").set(veach::ScreenText{.text = "312 m/s\nALT 1.2 km", .anchor =
//   veach::TextAnchor::top_right}); entity:set(c.ScreenText, { text = "-12 °C", anchor = "bottom_left", color =
//   vector.create(1, 0.8, 0.3) })
//
// The layout is CPU-side and public (layout_text), so it is testable without a GPU. TextRenderer draws it: an overlay
// feature (RenderFeature::overlay), recorded after every other feature, into FrameContext::scene_color.

#include <veach/core/math.hpp>
#include <veach/render/renderer.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace veach {

/// Which corner, edge or middle of the target a ScreenText block is placed against.
enum class TextAnchor : std::uint8_t {
    top_left,
    top,
    top_right,
    left,
    center,
    right,
    bottom_left,
    bottom,
    bottom_right
};

/// A block of text drawn over the frame. Scriptable. Lines are left-aligned under a left anchor, right-aligned under a
/// right anchor and centered under the others.
struct ScreenText {
    std::string text;  ///< lines separated by '\n'; printable ASCII plus UTF-8 '°' (others draw a box)
    TextAnchor anchor = TextAnchor::top_left;
    /// Pixels from the anchored corner or edge to the block's panel, inward (x right from a left edge, left from a
    /// right edge; y down from the top, up from the bottom). Along a centered axis it shifts right (x) or down (y).
    math::vec2 offset{16.0f, 16.0f};
    /// Target pixels per font pixel (rounded, at least 1); 0: automatic from the target height (about 1 per 540 px,
    /// at least 1, rounded: 1 at 720p, 2 at 1080p, 3 at 1440p, 4 at 2160p).
    float scale = 0.0f;
    math::vec3 color{1.0f, 1.0f, 1.0f};  ///< display-referred (it draws over the finished, tone-mapped image)
    float opacity = 1.0f;                ///< the whole block's: glyphs, shadow and panel
    /// Opacity of a dark panel behind the whole block (0: none); a 1-px drop shadow under glyphs always.
    float background = 0.55f;
    bool visible = true;
    /// Draw order: lower layers first, then entity-id order within a layer (ScreenFill shares the layers).
    std::int32_t layer = 0;
};

/// A color over the whole frame, drawn with the ScreenText blocks in layer order: a loading screen's cover, a fade.
/// Scriptable, display only.
struct ScreenFill {
    math::vec3 color{0.0f, 0.0f, 0.0f};  ///< display-referred
    float opacity = 1.0f;
    std::int32_t layer = 0;
    bool visible = true;
};

}  // namespace veach

namespace veach::render {

inline constexpr std::uint32_t font_glyph_size = 8;    ///< pixels on a side
inline constexpr std::uint32_t font_glyph_count = 97;  ///< ASCII 32..126, the degree sign, the missing box
inline constexpr std::uint32_t glyph_degree = 95;      ///< U+00B0
inline constexpr std::uint32_t glyph_missing = 96;     ///< drawn for every character the font has no glyph for
inline constexpr std::uint32_t text_line_pitch = 10;   ///< font pixels from one line's top to the next's
inline constexpr std::uint32_t text_padding = 3;       ///< font pixels of panel around the lines

/// Glyph `glyph`'s 8 rows, top first; bit ix (LSB first) of a row is pixel column ix. Out of range: the missing box.
[[nodiscard]] std::span<const std::uint8_t, font_glyph_size> font_glyph(std::uint32_t glyph);
/// The glyph a Unicode code point draws with: ASCII 32..126 and U+00B0 have their own, everything else the box.
[[nodiscard]] std::uint32_t glyph_index(char32_t code_point);
/// The glyphs of one line of UTF-8 text, one per code point (an invalid byte is one box).
[[nodiscard]] std::vector<std::uint32_t> glyphs_of(std::string_view utf8_line);
/// The integer scale a block draws at on a target `target_height` pixels tall (ScreenText::scale).
[[nodiscard]] std::uint32_t text_scale(const ScreenText& text, std::uint32_t target_height);

/// A rectangle in target pixels: origin at the top-left corner, y down, `max` exclusive.
struct TextRect {
    math::vec2 min{0.0f};
    math::vec2 max{0.0f};
};
struct TextGlyph {
    TextRect rect;  ///< font_glyph_size x scale pixels on a side, on whole pixels
    std::uint32_t glyph = 0;
};
/// Where a ScreenText block's glyphs land on a target. Spaces take room but no glyph.
struct TextLayout {
    std::vector<TextGlyph> glyphs;  ///< in reading order
    TextRect bounds;                ///< the panel: the lines and text_padding around them (empty when nothing draws)
    TextRect text;                  ///< the lines alone
    std::uint32_t scale = 1;
    std::uint32_t lines = 0;
};
/// The block's layout on a target_width x target_height target. Empty (no glyphs, an empty bounds) for text with no
/// characters; visible and opacity are not looked at.
[[nodiscard]] TextLayout layout_text(const ScreenText& text, std::uint32_t target_width, std::uint32_t target_height);

/// The frame's visible blocks and fills (RenderWorld::emplace<TextFrame>, from extract_screen_text): each list in
/// draw order, and `order` interleaving them (layer, then entity id).
struct TextFrame {
    std::vector<ScreenText> blocks;
    std::vector<ScreenFill> fills;
    struct Item {
        bool fill = false;
        std::uint32_t index = 0;  ///< into blocks or fills
    };
    std::vector<Item> order;
};
/// The extractor: every visible ScreenText and ScreenFill with some opacity, by layer then entity id. The RenderModule
/// registers it.
void extract_screen_text(const World& world, RenderWorld& out);

/// Draws the frame's TextFrame over scene_color: one graphics pass ("text overlay"), panels, shadows and glyphs as
/// instanced quads from a per-frame upload buffer, the font as a small storage buffer (shaders/text.slang). An
/// overlay: recorded after every other feature. Nothing is recorded when no block draws.
class TextRenderer final : public RenderFeature {
public:
    TextRenderer();
    ~TextRenderer() override;
    TextRenderer(const TextRenderer&) = delete;
    TextRenderer& operator=(const TextRenderer&) = delete;
    TextRenderer(TextRenderer&&) = delete;
    TextRenderer& operator=(TextRenderer&&) = delete;

    [[nodiscard]] std::string_view name() const override { return "text overlay"; }
    [[nodiscard]] Result<> prepare(rhi::Device& device) override;
    void record(RenderGraph& graph, const FrameContext& frame) override;
    [[nodiscard]] bool overlay() const override { return true; }

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace veach::render
