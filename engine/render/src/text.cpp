// The screen-space text overlay (veach/render/text.hpp, shaders/text.slang, docs/specs/text-overlay/spec.md).

#include <veach/render/text.hpp>

#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>

#include "veach_render_shaders.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <utility>

namespace veach::render {

namespace {

constexpr std::array<std::uint8_t, font_glyph_count * font_glyph_size> font_bytes{
#include "text_font.inl"
};

constexpr std::uint32_t kind_panel = 0;
constexpr std::uint32_t kind_glyph = 1;
constexpr float shadow_alpha = 0.85f;  ///< × the block's opacity

/// Mirrors TextQuad in shaders/text.slang (a StructuredBuffer element).
struct TextQuad {
    math::vec4 rect{0.0f};   ///< min x, min y, max x, max y, pixels
    math::vec4 color{0.0f};  ///< straight alpha
    std::uint32_t glyph = 0;
    std::uint32_t scale = 1;
    std::uint32_t kind = kind_panel;
    std::uint32_t pad = 0;
};
static_assert(sizeof(TextQuad) == 48);

/// Mirrors `Params` in shaders/text.slang (ADR 0027 layout rules).
struct TextParams {
    rhi::DescriptorHandle quads;
    rhi::DescriptorHandle font;
    float width = 0.0f;
    float height = 0.0f;
};
static_assert(rhi::parameters_match<TextParams>(veach_render_shaders::layout::text,
                                                {VEACH_PARAM(TextParams, quads), VEACH_PARAM(TextParams, font),
                                                 VEACH_PARAM(TextParams, width), VEACH_PARAM(TextParams, height)}));

/// The font as the shader reads it: four bytes to a uint, the first in the low bits.
std::array<std::uint32_t, font_bytes.size() / 4> packed_font() {
    std::array<std::uint32_t, font_bytes.size() / 4> words{};
    for (std::size_t i = 0; i < font_bytes.size(); ++i) {
        words.at(i / 4) |= std::uint32_t{font_bytes.at(i)} << (8 * (i % 4));
    }
    return words;
}

/// One code point from `s` at `i` (advanced past it); an invalid or truncated sequence is U+FFFD for one byte.
char32_t next_code_point(std::string_view s, std::size_t& i) {
    const auto byte = [&](std::size_t k) {
        return static_cast<unsigned char>(s[k]);
    };
    const unsigned char lead = byte(i);
    std::size_t length = 1;
    char32_t cp = lead;
    if (lead >= 0xC2 && lead <= 0xDF) {
        length = 2;
        cp = lead & 0x1Fu;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        length = 3;
        cp = lead & 0x0Fu;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        length = 4;
        cp = lead & 0x07u;
    } else if (lead >= 0x80) {
        ++i;
        return 0xFFFD;
    }
    if (i + length > s.size()) {
        ++i;
        return 0xFFFD;
    }
    for (std::size_t k = 1; k < length; ++k) {
        if ((byte(i + k) & 0xC0u) != 0x80u) {
            ++i;
            return 0xFFFD;
        }
        cp = (cp << 6) | (byte(i + k) & 0x3Fu);
    }
    i += length;
    return cp;
}

}  // namespace

std::span<const std::uint8_t, font_glyph_size> font_glyph(std::uint32_t glyph) {
    const std::uint32_t g = glyph < font_glyph_count ? glyph : glyph_missing;
    return std::span<const std::uint8_t, font_glyph_size>(font_bytes.data() + std::size_t{g} * font_glyph_size,
                                                          font_glyph_size);
}

std::uint32_t glyph_index(char32_t code_point) {
    if (code_point >= 32 && code_point <= 126) {
        return static_cast<std::uint32_t>(code_point - 32);
    }
    return code_point == 0xB0 ? glyph_degree : glyph_missing;
}

std::vector<std::uint32_t> glyphs_of(std::string_view utf8_line) {
    std::vector<std::uint32_t> out;
    std::size_t i = 0;
    while (i < utf8_line.size()) {
        const char32_t cp = next_code_point(utf8_line, i);
        if (cp == U'\r') {
            continue;  // Windows line ends
        }
        out.push_back(cp == U'\t' ? glyph_index(U' ') : glyph_index(cp));
    }
    return out;
}

std::uint32_t text_scale(const ScreenText& text, std::uint32_t target_height) {
    const float wanted = text.scale > 0.0f ? text.scale : static_cast<float>(target_height) / 540.0f;
    return static_cast<std::uint32_t>(std::max(1.0f, std::round(std::min(wanted, 64.0f))));
}

TextLayout layout_text(const ScreenText& text, std::uint32_t target_width, std::uint32_t target_height) {
    TextLayout out;
    out.scale = text_scale(text, target_height);
    const auto s = static_cast<float>(out.scale);
    const float glyph = static_cast<float>(font_glyph_size) * s;

    std::vector<std::vector<std::uint32_t>> lines;
    std::size_t start = 0;
    while (true) {
        const std::size_t end = text.text.find('\n', start);
        lines.push_back(
            glyphs_of(std::string_view(text.text).substr(start, end == std::string::npos ? end : end - start)));
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    std::size_t widest = 0;
    for (const auto& line : lines) {
        widest = std::max(widest, line.size());
    }
    if (widest == 0) {
        return out;  // nothing to draw
    }
    out.lines = static_cast<std::uint32_t>(lines.size());

    const float text_w = static_cast<float>(widest) * glyph;
    const float text_h = static_cast<float>((out.lines - 1) * text_line_pitch + font_glyph_size) * s;
    const float pad = static_cast<float>(text_padding) * s;
    const float panel_w = text_w + 2.0f * pad;
    const float panel_h = text_h + 2.0f * pad;
    const auto w = static_cast<float>(target_width);
    const auto h = static_cast<float>(target_height);
    const math::vec2 offset{std::round(text.offset.x), std::round(text.offset.y)};

    // -1: against the left or top edge, 0: centered, 1: against the right or bottom edge.
    const auto a = static_cast<int>(text.anchor);
    const int column = a % 3 - 1;
    const int row = a / 3 - 1;
    const float x0 = column < 0   ? offset.x
                     : column > 0 ? w - offset.x - panel_w
                                  : std::floor((w - panel_w) / 2.0f) + offset.x;
    const float y0 = row < 0   ? offset.y
                     : row > 0 ? h - offset.y - panel_h
                               : std::floor((h - panel_h) / 2.0f) + offset.y;
    out.bounds = {{x0, y0}, {x0 + panel_w, y0 + panel_h}};
    out.text = {{x0 + pad, y0 + pad}, {x0 + pad + text_w, y0 + pad + text_h}};

    for (std::size_t l = 0; l < lines.size(); ++l) {
        const auto& line = lines[l];
        const float line_w = static_cast<float>(line.size()) * glyph;
        const float slack = text_w - line_w;
        const float lx = out.text.min.x + (column < 0 ? 0.0f : column > 0 ? slack : std::floor(slack / (2.0f * s)) * s);
        const float ly = out.text.min.y + static_cast<float>(l * text_line_pitch) * s;
        for (std::size_t i = 0; i < line.size(); ++i) {
            if (line[i] == glyph_index(U' ')) {
                continue;
            }
            const float gx = lx + static_cast<float>(i) * glyph;
            out.glyphs.push_back({.rect = {{gx, ly}, {gx + glyph, ly + glyph}}, .glyph = line[i]});
        }
    }
    return out;
}

void extract_screen_text(const World& world, RenderWorld& out) {
    struct Found {
        std::int32_t layer = 0;
        std::uint64_t id = 0;
        bool fill = false;
        std::uint32_t index = 0;
    };
    std::vector<Found> found;
    std::vector<ScreenText> blocks;
    std::vector<ScreenFill> fills;
    world.each([&](Entity e, const ScreenText& text) {
        if (text.visible && text.opacity > 0.0f && !text.text.empty()) {
            found.push_back({text.layer, e.id(), false, static_cast<std::uint32_t>(blocks.size())});
            blocks.push_back(text);
        }
    });
    world.each([&](Entity e, const ScreenFill& fill) {
        if (fill.visible && fill.opacity > 0.0f) {
            found.push_back({fill.layer, e.id(), true, static_cast<std::uint32_t>(fills.size())});
            fills.push_back(fill);
        }
    });
    if (found.empty()) {
        return;
    }
    std::ranges::sort(
        found, [](const Found& a, const Found& b) { return a.layer != b.layer ? a.layer < b.layer : a.id < b.id; });
    TextFrame& frame = out.emplace<TextFrame>();
    frame.blocks.reserve(blocks.size());
    frame.fills.reserve(fills.size());
    for (const Found& f : found) {
        if (f.fill) {
            frame.order.push_back({true, static_cast<std::uint32_t>(frame.fills.size())});
            frame.fills.push_back(fills[f.index]);
        } else {
            frame.order.push_back({false, static_cast<std::uint32_t>(frame.blocks.size())});
            frame.blocks.push_back(std::move(blocks[f.index]));
        }
    }
}

struct TextRenderer::Impl {
    rhi::Device* device = nullptr;
    rhi::PipelineHandle pipeline;
    rhi::BufferHandle font;
    std::vector<rhi::BufferHandle> quads;  ///< upload memory, one per frame in flight
    std::vector<std::uint64_t> capacity;   ///< each one's, in quads
    std::vector<TextQuad> staging;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    ~Impl() {
        if (device == nullptr) {
            return;
        }
        device->wait_idle();
        for (const rhi::BufferHandle b : quads) {
            if (b.is_valid()) {
                device->destroy(b);
            }
        }
        if (font.is_valid()) {
            device->destroy(font);
        }
        if (pipeline.is_valid()) {
            device->destroy(pipeline);
        }
    }

    /// The quads of every block and fill, in order: a fill's one quad over the target; each block's panel, then its
    /// glyphs' shadows, then its glyphs.
    void build(const TextFrame& frame, std::uint32_t width, std::uint32_t height) {
        staging.clear();
        for (const TextFrame::Item& item : frame.order) {
            if (item.fill) {
                const ScreenFill& fill = frame.fills[item.index];
                staging.push_back({.rect = {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)},
                                   .color = {math::clamp(fill.color, math::vec3(0.0f), math::vec3(1.0f)),
                                             std::clamp(fill.opacity, 0.0f, 1.0f)}});
                continue;
            }
            const ScreenText& block = frame.blocks[item.index];
            const TextLayout layout = layout_text(block, width, height);
            if (layout.glyphs.empty()) {
                continue;
            }
            const float opacity = std::clamp(block.opacity, 0.0f, 1.0f);
            const math::vec3 color = math::clamp(block.color, math::vec3(0.0f), math::vec3(1.0f));
            const auto rect = [](const TextRect& r, float shift) {
                return math::vec4(r.min + shift, r.max + shift);
            };
            if (const float panel = std::clamp(block.background, 0.0f, 1.0f) * opacity; panel > 0.0f) {
                staging.push_back({.rect = rect(layout.bounds, 0.0f), .color = {0.0f, 0.0f, 0.0f, panel}});
            }
            const auto shadow = static_cast<float>(layout.scale);  // one font pixel down and right
            for (const TextGlyph& g : layout.glyphs) {
                staging.push_back({.rect = rect(g.rect, shadow),
                                   .color = {0.0f, 0.0f, 0.0f, shadow_alpha * opacity},
                                   .glyph = g.glyph,
                                   .scale = layout.scale,
                                   .kind = kind_glyph});
            }
            for (const TextGlyph& g : layout.glyphs) {
                staging.push_back({.rect = rect(g.rect, 0.0f),
                                   .color = {color, opacity},
                                   .glyph = g.glyph,
                                   .scale = layout.scale,
                                   .kind = kind_glyph});
            }
        }
    }

    /// This frame's slot's upload buffer, grown to hold `count` quads.
    Result<rhi::BufferHandle> buffer(std::uint32_t slot, std::uint64_t count) {
        const std::size_t i = slot % quads.size();
        if (quads[i].is_valid() && capacity[i] >= count) {
            return quads[i];
        }
        if (quads[i].is_valid()) {
            device->destroy(quads[i]);  // released once the frames using it are done (ADR 0030)
            quads[i] = {};
        }
        const std::uint64_t grown = std::max<std::uint64_t>(std::bit_ceil(count), 256);
        auto b = device->create_buffer({.size = grown * sizeof(TextQuad),
                                        .usage = rhi::BufferUsage::storage,
                                        .memory = rhi::MemoryType::upload,
                                        .debug_name = "text overlay quads",
                                        .stride = sizeof(TextQuad)});
        if (!b) {
            return std::unexpected(b.error());
        }
        quads[i] = *b;
        capacity[i] = grown;
        return *b;
    }
};

TextRenderer::TextRenderer() : impl_(std::make_unique<Impl>()) {}
TextRenderer::~TextRenderer() = default;

Result<> TextRenderer::prepare(rhi::Device& device) {
    Impl& s = *impl_;
    s.device = &device;
    rhi::GraphicsPipelineDesc d;
    d.library = &veach_render_shaders::text();
    d.vertex_entry = "text_vs";
    d.fragment_entry = "text_fs";
    d.color_formats = {scene_color_format};
    d.blend = {rhi::BlendMode::alpha};
    d.cull = rhi::CullMode::none;
    d.debug_name = "text overlay";
    auto pipeline = device.create_graphics_pipeline(d);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    s.pipeline = *pipeline;
    const auto words = packed_font();
    auto font = device.create_buffer({.size = sizeof(words),
                                      .usage = rhi::BufferUsage::storage,
                                      .debug_name = "text overlay font",
                                      .stride = sizeof(std::uint32_t)},
                                     std::as_bytes(std::span(words)));
    if (!font) {
        return std::unexpected(font.error());
    }
    s.font = *font;
    s.quads.assign(device.frames_in_flight(), {});
    s.capacity.assign(device.frames_in_flight(), 0);
    return {};
}

void TextRenderer::record(RenderGraph& graph, const FrameContext& frame) {
    const TextFrame* text = frame.world.get<TextFrame>();
    if (text == nullptr || text->order.empty() || frame.width == 0 || frame.height == 0) {
        return;
    }
    VEACH_ZONE("text overlay: record");
    Impl& s = *impl_;
    s.build(*text, frame.width, frame.height);
    if (s.staging.empty()) {
        return;
    }
    auto buffer = s.buffer(s.device->current_frame().slot, s.staging.size());
    if (!buffer) {
        log::error("render", buffer.error());
        return;
    }
    if (void* mapped = s.device->map(*buffer); mapped != nullptr) {
        std::memcpy(mapped, s.staging.data(), s.staging.size() * sizeof(TextQuad));
    }
    const GraphResource quads = graph.import(*buffer, "text overlay quads", rhi::ResourceState::shader_read);
    const GraphResource font = graph.import(s.font, "text overlay font", rhi::ResourceState::shader_read);
    const auto count = static_cast<std::uint32_t>(s.staging.size());
    const float width = static_cast<float>(frame.width);
    const float height = static_cast<float>(frame.height);
    graph.add_graphics_pass(
        "text overlay",
        [&](PassBuilder& b) {
            b.color_target(frame.scene_color, rhi::LoadOp::load);
            b.read(quads);
            b.read(font);
        },
        [=, pipeline = s.pipeline](PassContext& ctx) {
            ctx.cmd.set_pipeline(pipeline);
            ctx.cmd.set_parameters(TextParams{.quads = ctx.device.descriptor(ctx.buffer(quads)),
                                              .font = ctx.device.descriptor(ctx.buffer(font)),
                                              .width = width,
                                              .height = height});
            ctx.cmd.draw(6, count);
        });
}

}  // namespace veach::render
