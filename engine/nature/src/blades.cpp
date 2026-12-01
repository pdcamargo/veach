// veach: canonical
// veach:blades@1 (docs/specs/grass/spec.md, ADR 0140): a square tile of grass blades on a jittered grid, drawn as
// geometry: each blade a strip of segments the renderer bends every frame (the cubic Bézier of its lean, the wind and
// whatever tramples it), sets on the ground as drawn and thins with distance. Tiles abut on the scatter's cover
// lattice, so a field is one continuous carpet, not clumps.
//
// The vertices are not positions: they carry each blade's data in the renderer's grass layout (render::grass_vertex,
// shaders/veach/grass.slang), which the renderer turns into the blade:
//   position  the blade's root on the tile (x, 0, z), model space, the tile centered on the origin
//   normal    x the facing's angle about +Y (radians), y the blade's rank (0..1: which blades thinning keeps first),
//             z its stiffness (the wind and trampling bend it by 1 / stiffness, below 8) plus 8 x its tip's roundness
//             in fifteenths
//   tangent   x its width at the root (m), y its height (m), z its rest lean (0..1), w its hash (0..1)
//   uv        x across (0 one edge, 1 the other, 0.5 the tip), y along (0 root, 1 tip)
// LODs keep the blades of rank below 1, 1/2, 1/4 and 1/8 with fewer segments; the renderer's thinning has removed
// the others before a LOD hands over, so the swap shows nothing.

#include "build.hpp"
#include "generators.hpp"

#include <algorithm>
#include <cmath>

namespace veach::nature::detail {

namespace {

/// The 8 x 8 ordered-dither matrix: thinning by rank keeps an even spread at every level.
constexpr std::array<std::uint8_t, 64> bayer8{0,  32, 8,  40, 2,  34, 10, 42, 48, 16, 56, 24, 50, 18, 58, 26,
                                              12, 44, 4,  36, 14, 46, 6,  38, 60, 28, 52, 20, 62, 30, 54, 22,
                                              3,  35, 11, 43, 1,  33, 9,  41, 51, 19, 59, 27, 49, 17, 57, 25,
                                              15, 47, 7,  39, 13, 45, 5,  37, 63, 31, 55, 23, 61, 29, 53, 21};

}  // namespace

Result<nlohmann::json> resolve_blades(const nlohmann::json& params) {
    Params p(params, "", "veach:blades@1");
    p.number("tile_m", 2.0, 0.25, 8.0);
    p.number("density", 90.0, 1.0, 400.0);
    p.number("height_m", 0.5, 0.02, 3.0);
    p.number("height_v", 0.35, 0.0, 0.9);
    p.number("width_m", 0.038, 0.002, 0.5);
    p.number("width_v", 0.3, 0.0, 0.9);
    p.number("lean", 0.55, 0.0, 1.5);
    p.number("lean_v", 0.5, 0.0, 1.0);
    p.number("tip", 0.0, 0.0, 1.0);
    p.number("stiffness", 1.0, 0.2, 7.5);
    p.integer("segments", 4, 1, 8);
    p.color("color", {0.03, 0.085, 0.012});
    p.color("color_tip", {0.11, 0.2, 0.035});
    p.color("color_dry", {0.26, 0.22, 0.07});
    p.number("dry", 0.35, 0.0, 1.0);
    p.number("color_v", 0.25, 0.0, 1.0);
    p.number("root_dark", 0.55, 0.0, 1.0);
    p.number("ground", 0.2, 0.0, 1.0);
    p.number("normals", 0.6, 0.0, 1.0);
    p.number("roughness", 0.7, 0.05, 1.0);
    p.number("translucency", 0.35, 0.0, 1.0);
    p.number("glow", 0.0, 0.0, 100.0);
    // Patch fields (world-anchored, drawn by the renderer): bare ground, tall wild grass, flowering patches.
    p.number("bare", 0.0, 0.0, 1.0);
    p.number("wild", 0.0, 0.0, 1.0);
    p.number("flowers", 0.0, 0.0, 1.0);
    p.color("flower_color", {0.75, 0.62, 0.08});
    return p.finish();
}

Result<Model> generate_blades(const nlohmann::json& j, std::uint64_t seed) {
    const std::uint64_t s = hash(seed, hash_id("veach:blades"));
    const double tile = get(j, "tile_m");
    const double height = get(j, "height_m"), height_v = get(j, "height_v");
    const double width = get(j, "width_m"), width_v = get(j, "width_v");
    const double lean = get(j, "lean"), lean_v = get(j, "lean_v");
    const double tip = get(j, "tip");
    const double stiffness = get(j, "stiffness");
    const auto segments = j.at("segments").get<std::uint32_t>();
    // Blades on an n x n jittered grid over the tile.
    const auto n =
        static_cast<std::uint32_t>(std::clamp(std::floor(tile * std::sqrt(get(j, "density")) + 0.5), 2.0, 128.0));

    struct Blade {
        dvec3 root;
        double angle, rank, width, height, lean, hash;
    };
    std::vector<Blade> blades;
    blades.reserve(static_cast<std::size_t>(n) * n);
    double tallest = 0.0;
    for (std::uint32_t b = 0; b < n; ++b) {
        for (std::uint32_t a = 0; a < n; ++a) {
            Random r(s, hash_id("blade"), a, b);
            Blade blade;
            const double x = (static_cast<double>(a) + 0.5 + 0.85 * (r.unit() - 0.5)) / n - 0.5;
            const double z = (static_cast<double>(b) + 0.5 + 0.85 * (r.unit() - 0.5)) / n - 0.5;
            blade.root = dvec3(x * tile, 0.0, z * tile);
            blade.angle = r.unit() * 2.0 * pi;
            blade.rank = (static_cast<double>(bayer8.at((b % 8) * 8 + (a % 8))) + r.unit()) / 64.0;
            blade.width = width * (1.0 + width_v * r.signed_unit());
            // Heights skew short: most blades fill the carpet, a few stand out of it.
            const double t = r.unit();
            blade.height = height * (1.0 - height_v + 2.0 * height_v * t * t);
            blade.lean = std::clamp(lean * (1.0 + lean_v * r.signed_unit()), 0.0, 1.5);
            blade.hash = r.unit();
            tallest = std::max(tallest, blade.height);
            blades.push_back(blade);
        }
    }

    Model model;
    model.generator = "veach:blades@1";
    // Taller blades lean further and the wind adds a little: the farthest a blade reaches from its root.
    // Patches of wild grass stand up to twice as tall (shaders/veach/grass.slang's grass_patch_height).
    const double wild = get(j, "wild");
    model.blade_reach = static_cast<float>(tallest * 1.1 * 1.3 * (1.0 + 1.1 * wild));
    model.blade_patches = pack3(get(j, "bare"), wild, get(j, "flowers"));
    struct Settings {
        double keep;  // the ranks below this
        std::uint32_t segments;
    };
    const std::array<Settings, 4> lods{Settings{1.0, segments}, Settings{0.5, std::max(1u, std::min(segments, 3u))},
                                       Settings{0.25, std::max(1u, std::min(segments, 2u))}, Settings{0.125, 1}};
    for (const Settings& settings : lods) {
        Lod lod;
        for (const Blade& blade : blades) {
            if (blade.rank >= settings.keep) {
                continue;
            }
            const auto vertex = [&](double side, double v) {
                Vertex out;
                out.position = {static_cast<float>(blade.root.x), 0.0f, static_cast<float>(blade.root.z)};
                out.normal = {static_cast<float>(blade.angle), static_cast<float>(blade.rank),
                              static_cast<float>(stiffness + 8.0 * std::floor(tip * 15.0 + 0.5))};
                out.tangent = {static_cast<float>(blade.width), static_cast<float>(blade.height),
                               static_cast<float>(blade.lean), static_cast<float>(blade.hash)};
                out.uv = {static_cast<float>(side), static_cast<float>(v)};
                lod.vertices.push_back(out);
                return static_cast<std::uint32_t>(lod.vertices.size() - 1);
            };
            const std::uint32_t m = settings.segments;
            // A strip of quads up the blade; a pointed blade ends in one vertex, a rounded one (tip > 0) in a short
            // edge the renderer narrows.
            std::uint32_t previous_left = vertex(0.0, 0.0);
            std::uint32_t previous_right = vertex(1.0, 0.0);
            for (std::uint32_t k = 1; k <= m; ++k) {
                const double v = static_cast<double>(k) / m;
                if (k == m && tip <= 0.0) {
                    const std::uint32_t apex = vertex(0.5, 1.0);
                    lod.indices.insert(lod.indices.end(), {previous_left, previous_right, apex});
                    lod.triangle_slots.push_back(0);
                    break;
                }
                const std::uint32_t left = vertex(0.0, v);
                const std::uint32_t right = vertex(1.0, v);
                lod.indices.insert(lod.indices.end(),
                                   {previous_left, previous_right, left, previous_right, right, left});
                lod.triangle_slots.insert(lod.triangle_slots.end(), {0u, 0u});
                previous_left = left;
                previous_right = right;
            }
        }
        // Hands over where the renderer's thinning says (the scatter sets the distances); these are for other users.
        lod.min_screen = static_cast<float>(0.02 * settings.keep);
        model.lods.push_back(std::move(lod));
    }

    Material m;
    m.name = "blades";
    m.kind = "NatureBlade";
    const dvec3 c = get_color(j, "color");
    // Alpha carries the flowers' color (packed): blades are opaque and never read it as coverage.
    m.base_color = {static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z),
                    pack_rgb(get_color(j, "flower_color"))};
    m.roughness = static_cast<float>(get(j, "roughness"));
    m.metallic = pack3(get(j, "translucency"), tip, 0.0);
    m.custom = {pack_rgb(get_color(j, "color_tip")), pack_rgb(get_color(j, "color_dry")),
                pack3(get(j, "color_v"), get(j, "root_dark"), get(j, "ground")),
                pack3(get(j, "normals"), get(j, "dry"), 0.0)};
    const double glow = get(j, "glow");
    const dvec3 tip_color = get_color(j, "color_tip");
    m.emissive = {static_cast<float>(tip_color.x * glow), static_cast<float>(tip_color.y * glow),
                  static_cast<float>(tip_color.z * glow)};
    m.double_sided = true;
    model.materials.push_back(m);
    finish_bounds(model);
    return model;
}

}  // namespace veach::nature::detail
