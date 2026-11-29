// veach: canonical
// veach:grass@1 (docs/specs/procedural-models/spec.md, ADR 0117): a clump of ground cover — bent cards around a
// center, each drawing a row of blades (or stalks, or fronds) in the NatureGrass material from its UV. Meant for the
// GPU scatter in bulk (VCH-159): one clump mesh drawn hundreds of thousands of times, its LODs dropping cards.

#include "build.hpp"
#include "generators.hpp"

#include <algorithm>
#include <cmath>

namespace veach::nature::detail {

namespace {

constexpr std::array<std::string_view, 4> grass_styles{"blades", "stalks", "fronds", "tendrils"};

}  // namespace

Result<nlohmann::json> resolve_grass(const nlohmann::json& params) {
    Params p(params, "", "veach:grass@1");
    p.integer("cards", 7, 1, 64);
    p.number("height_m", 0.45, 0.01, 10.0);
    p.number("height_v", 0.3, 0.0, 0.9);
    p.number("width_m", 0.35, 0.01, 10.0);
    p.number("radius_m", 0.18, 0.0, 10.0);
    p.number("lean", 0.25, 0.0, 1.5);
    p.number("curl", 0.0, -2.0, 2.0);
    p.integer("segments", 3, 1, 8);
    p.integer("blades", 9, 1, 40);
    p.number("blade_width", 0.45, 0.05, 1.0);
    p.choice("style", "blades", grass_styles);
    p.color("color", {0.09, 0.2, 0.035});
    p.color("color_tip", {0.3, 0.36, 0.1});
    p.number("color_v", 0.3, 0.0, 1.0);
    p.number("root_dark", 0.6, 0.0, 1.0);
    p.number("normals", 0.7, 0.0, 1.0);
    p.number("roughness", 0.7, 0.0, 1.0);
    p.number("glow", 0.0, 0.0, 100.0);
    p.text("scan", "");
    p.pair("cells", {1.0, 1.0}, 1.0, 16.0);
    return p.finish();
}

Result<Model> generate_grass(const nlohmann::json& j, std::uint64_t seed) {
    const std::uint64_t s = hash(seed, hash_id("veach:grass"));
    const auto cards = j.at("cards").get<std::uint32_t>();
    const double height = get(j, "height_m"), height_v = get(j, "height_v");
    const double width = get(j, "width_m"), radius = get(j, "radius_m");
    const double lean = get(j, "lean"), curl = get(j, "curl"), normals = get(j, "normals");
    const auto segments = j.at("segments").get<std::uint32_t>();
    const std::array<double, 2> cells{std::floor(j.at("cells")[0].get<double>()),
                                      std::floor(j.at("cells")[1].get<double>())};
    const dvec3 up(0.0, 1.0, 0.0);

    Model model;
    model.generator = "veach:grass@1";
    model.branches.push_back(
        Branch{.parent = -1, .level = 0, .axis = {0.0f, 1.0f, 0.0f}, .length = static_cast<float>(height)});
    struct Settings {
        std::uint32_t keep;  // one card in this many
        std::uint32_t segments;
        float min_screen;
    };
    const std::array<Settings, 3> lods{Settings{1, segments, 0.1f}, Settings{2, std::max(1u, segments - 1), 0.04f},
                                       Settings{4, 1, 0.01f}};
    for (const Settings& settings : lods) {
        MeshBuilder b;
        std::uint32_t kept = 0;
        for (std::uint32_t i = 0; i < cards; ++i) {
            Random r(s, hash_id("card"), i);
            const bool keep = (i % settings.keep) == 0;
            if (!keep && !(kept == 0 && i + 1 == cards)) {
                continue;
            }
            ++kept;
            const double yaw = 2.0 * pi * (static_cast<double>(i) + 0.5 * r.unit()) / cards * 2.618;
            const dvec3 facing(dmath::cos(yaw), 0.0, dmath::sin(yaw));
            const dvec3 across = math::cross(up, facing);
            const double offset = radius * std::sqrt(r.unit());
            const double around = r.unit() * 2.0 * pi;
            const dvec3 base(offset * dmath::cos(around), 0.0, offset * dmath::sin(around));
            const double h = height * (1.0 + height_v * r.signed_unit());
            // Kept cards widen so the LOD keeps about the same coverage.
            const double w = width * std::sqrt(static_cast<double>(settings.keep)) * (0.8 + 0.4 * r.unit());
            const dvec2 cell(std::floor(r.unit() * cells[0]), std::floor(r.unit() * cells[1]));
            const double card_lean = lean * (0.5 + r.unit());
            std::uint32_t previous = 0;
            const std::uint32_t n = settings.segments;
            for (std::uint32_t k = 0; k <= n; ++k) {
                const double v = static_cast<double>(k) / n;
                // A parabola forward (lean) with a little sideways curl.
                const dvec3 center = base + up * (h * v * (1.0 - 0.25 * card_lean * v)) +
                                     facing * (h * card_lean * v * v) + across * (h * curl * 0.3 * v * v);
                const dvec3 slope =
                    safe_normalize(up * (1.0 - 0.5 * card_lean * v) + facing * (2.0 * card_lean * v), up);
                const dvec3 card_normal = safe_normalize(math::cross(across, slope), facing);
                const dvec3 n_shade = safe_normalize(card_normal * (1.0 - normals) + up * normals, up);
                const std::uint32_t first = b.vertex_count();
                b.vertex(center - across * (0.5 * w), n_shade, across, 1.0,
                         dvec2(cell.x + 0.002, cell.y + 0.001 + 0.997 * v), 0);
                b.vertex(center + across * (0.5 * w), n_shade, across, 1.0,
                         dvec2(cell.x + 0.998, cell.y + 0.001 + 0.997 * v), 0);
                if (k > 0) {
                    b.triangle(previous, previous + 1, first, 0);
                    b.triangle(previous + 1, first + 1, first, 0);
                }
                previous = first;
            }
        }
        Lod lod = b.take(true);
        lod.min_screen = settings.min_screen;
        model.lods.push_back(std::move(lod));
    }
    Material m;
    m.name = "grass";
    m.kind = "NatureGrass";
    const dvec3 c = get_color(j, "color");
    m.base_color = {static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z), 1.0f};
    m.roughness = static_cast<float>(get(j, "roughness"));
    const std::string style = j.at("style").get<std::string>();
    const double style_index = style == "stalks" ? 1.0 : style == "fronds" ? 2.0 : style == "tendrils" ? 3.0 : 0.0;
    const double cell_word = ((cells[0] - 1.0) * 16.0 + (cells[1] - 1.0)) / 255.0;
    m.custom = {pack3(j.at("blades").get<double>() / 40.0, get(j, "blade_width"), get(j, "color_v")),
                pack_rgb(get_color(j, "color_tip")), pack3(style_index / 3.0, get(j, "root_dark"), cell_word),
                static_cast<float>(cards)};
    const double glow = get(j, "glow");
    const dvec3 tip = get_color(j, "color_tip");
    m.emissive = {static_cast<float>(tip.x * glow), static_cast<float>(tip.y * glow), static_cast<float>(tip.z * glow)};
    m.scan = j.at("scan").get<std::string>();
    m.masked = true;
    m.double_sided = true;
    model.materials.push_back(m);
    finish_bounds(model);
    return model;
}

}  // namespace veach::nature::detail
