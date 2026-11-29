# Screen-space text overlay

**Status:** Implemented
**Area:** render
**Owner:** dev lead

## Summary

Blocks of text drawn over the finished frame, placed against a corner, an edge or the middle of the screen: a HUD's
readouts, a hint line, a warning. Any entity with a `ScreenText` component draws one, in an embedded 8x8 bitmap font,
with a dark panel behind it and a drop shadow under every glyph so it reads on snow and clouds. Every app has it, from
C++, Luau and MCP, on every RHI.

## Motivation

The engine has no text rendering. The first slice needs a HUD (speed, altitude, temperature, prompts) and agents need
a way to label what a screenshot shows. A HUD is something every game wants, so it ships as an engine component, not
app code (ADR 0113). Backlog VCH-192.

## Requirements

- Any entity with a `ScreenText` MUST draw its block, no Transform needed; several blocks per frame draw by `layer`
  (lower first, 0 by default), then in entity-id order (a later one over an earlier one). An entity with a
  `ScreenFill` draws one color over the whole target in the same order (a loading screen's cover, a fade; added for
  the [loading screen](../loading-screen/spec.md)). `visible = false`, `opacity <= 0` or an empty `text` draws
  nothing.
- The block MUST draw over the finished, tone-mapped image (`FrameContext::scene_color`, display-referred
  rgba8_unorm), after every other render feature, whatever order the features were registered in.
- The font MUST be embedded in the source (no download, no new dependency): printable ASCII 32..126 and U+00B0 (the
  degree sign) have glyphs; every other code point, and every invalid UTF-8 byte, draws the missing-glyph box. A tab
  is a space; `\r` is dropped; `\n` starts a line.
- Glyphs MUST land on whole pixels at an integer scale (target pixels per font pixel): `ScreenText::scale` rounded,
  at least 1, or with 0, `round(target height / 540)`, at least 1 (1 at 720p, 2 at 1080p, 3 at 1440p, 4 at 2160p).
- The block's panel (the lines plus `text_padding` = 3 font pixels around them) MUST be placed `offset` pixels inward
  from the anchored corner or edge; along a centered axis `offset` shifts it right or down. Lines advance 8 font pixels
  per character and 10 per line; they align left under a left anchor, right under a right anchor, centered otherwise.
- A dark panel of opacity `background x opacity` MUST draw behind the whole block when `background > 0`; every glyph
  MUST have a black shadow one font pixel down and right, of opacity `0.85 x opacity`. Colors are display-referred,
  straight alpha.
- The layout MUST be a public CPU function (`render::layout_text`) so anchoring and scaling are testable without a
  GPU.
- Drawing MUST be one graphics pass through the render graph that declares every resource it reads, with the glyph
  instances in a per-frame upload buffer and the font in a small storage buffer, and MUST work on Metal, DX12 and the
  null RHI. No pass is recorded when no block draws.

## API sketch

```cpp
// engine/render/include/veach/render/text.hpp
namespace veach {
enum class TextAnchor : std::uint8_t { top_left, top, top_right, left, center, right, bottom_left, bottom, bottom_right };
struct ScreenText {
    std::string text;                 // lines separated by '\n'
    TextAnchor anchor = TextAnchor::top_left;
    math::vec2 offset{16.0f, 16.0f};  // pixels inward from the anchored corner or edge
    float scale = 0.0f;               // 0: automatic from the target height
    math::vec3 color{1.0f, 1.0f, 1.0f};
    float opacity = 1.0f;
    float background = 0.55f;         // the panel's opacity; 0: none
    bool visible = true;
};
}
namespace veach::render {
TextLayout layout_text(const ScreenText& text, std::uint32_t target_width, std::uint32_t target_height);
// TextLayout: glyphs (pixel rect + glyph index), bounds (the panel), text (the lines), scale, lines
class TextRenderer final : public RenderFeature { /* overlay() == true */ };
}
```

```lua
veach.spawn("hud"):set(veach.components.ScreenText, { text = "ALT 1.2 km\n-12 °C", anchor = "top_right" })
```

Over MCP: `set_component { entity = "hud", component = "ScreenText", value = { text = "LANDED", anchor = "bottom" } }`.

## Design notes

- **The overlay hook.** Features recorded in registration order, and an app registers its scene renderer after the
  RenderModule, so the text feature, registered by the RenderModule, would draw under the scene.
  `RenderFeature::overlay()` (default false) fixes that: `Renderer::render` records every non-overlay feature, then
  every overlay, each group in registration order. It is a small extension of the feature contract, not an
  architectural change, so there is no ADR; [rendering guide](../../guides/rendering.md#overlays-drawn-over-the-finished-frame).
- **One draw.** Each block becomes quads in order: its panel, its glyphs' shadows, its glyphs; every block's quads go
  in one instanced draw (6 vertices each) with straight alpha blending, which keeps primitive order, so a later
  block covers an earlier one. The fragment shader reads its glyph's row from the font buffer (8 bytes a glyph, packed
  four to a uint) and discards unset bits.
- **The font.** The IBM VGA 8x8 glyphs as Marcel Sondaar's font8_8 (public domain), taken byte for byte from the copy
  SDL3 ships (`src/render/SDL_render_debug_font.h`), baked into `engine/render/src/text_font.inl`: ASCII 32..126, the
  degree sign, the box. Only the data, no SDL code; THIRD_PARTY_NOTICES.md says so.
- Over a real scene at 1080p: [text_overlay_1080p.png](../../research/spikes/text-overlay/text_overlay_1080p.png)
  (`apps/lab/scripts/text_overlay.luau`).

## Acceptance criteria

- **text.AC1** — A block is placed against each of the nine anchors, inward by its offset (rounded to whole pixels),
  with its glyphs on whole pixels and the panel `text_padding` font pixels around the lines.
- **text.AC2** — The automatic scale is 1, 2, 3 and 4 at 720p, 1080p, 1440p and 2160p (1 below); a set scale rounds
  and is at least 1; glyphs, line pitch and padding scale with it.
- **text.AC3** — Lines align to the anchor's side; spaces take room and draw nothing, a tab is a space, `\r` is
  dropped; the degree sign has its glyph, every other code point and invalid byte one box; text with no characters
  lays out nothing.
- **text.AC4** — `ScreenText` is reflected and Scriptable: set from Luau with the anchor by name (missing fields take
  their defaults), read back in Luau, and read and written over MCP. It is `DisplayOnly`: changing it leaves the
  replay's simulation hash alone.
- **text.AC5** — An overlay registered before another feature still records after it; on the null RHI the
  "text overlay" pass is recorded with its reads declared and no error logged, blocks are extracted in entity-id order
  without hidden ones, no pass is recorded with nothing to draw, and the engine registers the feature in every app.
- **text.AC6** — On the GPU, a frame cleared to the background with two blocks (a panel at scale 3; no panel, half
  transparent, with the degree sign and a box) matches a CPU reference of panels, shadows and glyphs to within 2 of
  255 in every channel of every pixel.
- **loading.AC8** (in the [loading screen](../loading-screen/spec.md)'s tests) — Fills and blocks are extracted by
  layer, then entity id; hidden ones are not.

## Out of scope

Proportional or vector fonts, glyphs beyond ASCII and the degree sign, text placed in the 3D world, word wrap, rich
text (colors or sizes inside a block), and input (clicking or typing in text).

## Open questions

None.

## Links

- ADRs: [ADR 0113](../../adr/0113-features-are-reusable-components.md) (features are components)
- Backlog: VCH-192
- Guides: [rendering](../../guides/rendering.md#overlays-drawn-over-the-finished-frame), [Luau API](../../guides/luau-api.md)
- Code: `engine/render/include/veach/render/text.hpp`, `engine/render/src/text.cpp`, `engine/render/shaders/text.slang`,
  `tests/text_overlay_tests.cpp`
