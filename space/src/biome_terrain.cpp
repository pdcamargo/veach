// veach: canonical (the lowered graph and every program made from it; the palette colors are display data)
// A body's terrain from its planet type and biomes (biomes.hpp): feature kinds lowered to procgen field-graph nodes,
// biomes blended by their masks in priority order, caves carved in the cave band, and the query over the same nodes.

#include <veach/space/biomes.hpp>

#include "erosion_internal.hpp"
#include "surface_internal.hpp"

#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>
#include <veach/core/suggest.hpp>
#include <veach/procgen/sandbox.hpp>
#include <veach/space/realization.hpp>
#include <veach/water/ocean.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <functional>
#include <limits>

namespace veach::space {

namespace {

using nlohmann::json;
constexpr float big = std::numeric_limits<float>::max();

// ---- the kinds ------------------------------------------------------------------------------------------------------

constexpr std::array<std::string_view, 3> continents_params{"continent_wavelength", "mountain_wavelength", "amplitude"};
constexpr std::array<std::string_view, 3> basins_params{"wavelength", "octaves", "amplitude"};
constexpr std::array<std::string_view, 5> detail_params{"wavelength", "octaves", "amplitude", "shore", "shore_keep"};
constexpr std::array<std::string_view, 7> volcano_params{"cell",    "chance",        "radius",   "height",
                                                         "caldera", "caldera_depth", "variation"};
constexpr std::array<std::string_view, 5> crater_params{"cell", "chance", "radius", "depth", "rim"};
constexpr std::array<std::string_view, 7> canyon_params{"profile", "wavelength", "octaves",  "width",
                                                        "depth",   "steps",      "sharpness"};
constexpr std::array<std::string_view, 6> mesa_params{"wavelength", "octaves", "threshold",
                                                      "height",     "steps",   "sharpness"};
constexpr std::array<std::string_view, 3> dune_params{"wavelength", "octaves", "height"};
constexpr std::array<std::string_view, 3> flat_params{"level", "strength", "reach"};
constexpr std::array<std::string_view, 2> shore_params{"rise", "band"};
constexpr std::array<std::string_view, 4> cave_params{"wavelength", "octaves", "width", "size"};
constexpr std::array<std::string_view, 2> graph_params{"nodes", "output"};
constexpr std::array<std::string_view, 15> canyon2_params{"profile",     "wavelength", "octaves",     "width", "depth",
                                                          "widening",    "gorge",      "gorge_width", "rim",   "buttes",
                                                          "tributaries", "reach",      "layers",      "cliff", "bench"};
constexpr std::array<std::string_view, 19> canyon3_params{
    "profile",     "wavelength", "octaves", "width",         "depth", "widening", "gorge",
    "gorge_width", "rim",        "buttes",  "tributaries",   "reach", "forks",    "layers",
    "formations",  "cliff",      "bench",   "joint_spacing", "joints"};
constexpr std::array<std::string_view, 22> canyon4_params{
    "profile", "wavelength",    "octaves",     "width",  "depth",       "widening",   "gorge",      "gorge_width",
    "rim",     "buttes",        "tributaries", "reach",  "forks",       "layers",     "formations", "cliff",
    "bench",   "joint_spacing", "joints",      "blocks", "block_shift", "block_joint"};
constexpr std::array<std::string_view, 9> range2_params{
    "belt_wavelength", "belt_width", "wavelength", "height", "octaves", "warp", "massifs", "base", "valleys"};
constexpr std::array<std::string_view, 8> range_params{"belt_wavelength", "belt_width", "wavelength", "height",
                                                       "octaves",         "warp",       "peaks",      "foothills"};
constexpr std::array<std::string_view, 7> rift_params{"wavelength", "width",    "depth",   "floor",
                                                      "steps",      "shoulder", "segments"};
constexpr std::array<std::string_view, 7> escarpment_params{"wavelength", "octaves", "threshold", "height",
                                                            "edge",       "layers",  "cliff"};
constexpr std::array<std::string_view, 10> cave2_params{
    "cell", "chance", "radius", "spacing", "height", "width", "wavelength", "undulation", "chambers", "chamber_height"};

constexpr std::array<std::string_view, 13> cave3_params{"cell",           "chance",    "radius", "height", "width",
                                                        "wavelength",     "depth",     "dive",   "roof",   "chambers",
                                                        "chamber_height", "roughness", "mouth"};

constexpr std::array<FeatureKindInfo, 21> kinds{{
    {"space:continents@1", "continents and ridged ranges in planet meters (the planetary band; fixed node ids)",
     continents_params, true},
    {"space:basins@1", "rolling basins in planet meters (a moon's planetary band; fixed node ids)", basins_params,
     true},
    {"space:detail@1", "the meter band: rocks and hummocks that never scale (fixed node id)", detail_params, true},
    {"space:volcanoes@1", "scattered cones with a caldera (veach:spots@1)", volcano_params, false},
    {"space:craters@1", "scattered bowls with a raised rim (veach:spots@1)", crater_params, false},
    {"space:canyons@1", "meandering channels carved down, terraced canyons or smooth river valleys (superseded by @2)",
     canyon_params, false},
    {"space:canyons@2",
     "a deep meandering gorge cut into the plateau: walls of rock layers (cliffs over benches), a river-cut inner "
     "gorge, side canyons and amphitheaters eaten back into the rim, buttes left standing; or a smooth river valley",
     canyon2_params, false},
    {"space:canyons@3",
     "a canyon system: a meandering main canyon with a drainage network of side canyons and their forks eaten back "
     "into the plateau (amphitheaters at their heads, promontories between), buttes and temples left standing, walls "
     "of horizontal rock layers (sheer cliffs over talus and benches) broken along joints, an inner gorge; or a "
     "smooth river valley",
     canyon3_params, false},
    {"space:canyons@4",
     "space:canyons@3 whose walls break into joint blocks (ADR 0142): each block of rock (meters across) stands out "
     "from or back into the wall by its own few meters, so cliffs, ledges and benches step across the joints and a "
     "wall reads as fractured rock; plateaus and floors stay whole",
     canyon4_params, false},
    {"space:ranges@1",
     "mountain ranges: chains of parallel ridges along long belts, peaks and saddles along each crest, ridged "
     "spurs and gullies on the flanks",
     range_params, false},
    {"space:ranges@2",
     "mountain ranges: a chain along a long belt, the main divide down its middle, massifs and passes, ridges and "
     "spurs branching off it with valleys between (a warped ridged multifractal)",
     range2_params, false},
    {"space:rifts@1",
     "rifts and trenches: long straight-sided valleys sunk between stepped fault walls, raised "
     "shoulders, flat floors",
     rift_params, false},
    {"space:escarpments@1",
     "cliff lines: plateaus raised over a steep layered face where a noise is high; a high threshold leaves mesas and "
     "buttes",
     escarpment_params, false},
    {"space:mesas@1", "stepped table-top plateaus where a noise is high", mesa_params, false},
    {"space:dunes@1", "ridged waves of sand", dune_params, false},
    {"space:flats@1", "the ground pulled toward a level: beaches, salt pans, swamps", flat_params, false},
    {"space:shore@1",
     "the ground pushed away from the sea level (ADR 0151): a beach rising out of the water and a shelf dropping off "
     "under it, so the waterline is one clean line",
     shore_params, false},
    {"space:caves@1", "tunnels in the cave band below the surface, opening where they reach it (superseded by @2)",
     cave_params, false},
    {"space:caves@2",
     "cave systems: passages along rock-bed levels that open where a slope or cliff cuts them, chambers on the "
     "levels, in scattered systems (the rest of the band provably solid)",
     cave2_params, false},
    {"space:caves@3",
     "cave systems that follow the ground (ADR 0152): rounded passages at a depth below the surface that dives and "
     "rises, coming up to the air at mouths, chambers swelling along them; never sealed under the ground",
     cave3_params, false},
    {"space:graph@1",
     "your own field-graph nodes: inputs p, q, height (and temperature, moisture, altitude in a "
     "biome); output: the new height",
     graph_params, false},
}};

// ---- graph building -------------------------------------------------------------------------------------------------

struct Builder {
    json nodes = json::array();
    std::string lat;  ///< the latitude node, made first: the input of constants

    std::string node(const std::string& id, std::string_view type, json inputs, json params = json::object()) {
        nodes.push_back({{"id", id}, {"type", type}, {"inputs", std::move(inputs)}, {"params", std::move(params)}});
        return id;
    }
    std::string remap(const std::string& id, const std::string& x, double f0, double f1, double t0, double t1) {
        return node(id, "veach:remap@1", {{"x", x}}, {{"from", {f0, f1}}, {"to", {t0, t1}}});
    }
    std::string scale(const std::string& id, const std::string& x, double k) { return remap(id, x, 0.0, 1.0, 0.0, k); }
    std::string constant(const std::string& id, double v) { return remap(id, lat, 0.0, 1.0, v, v); }
    std::string add(const std::string& id, const std::string& a, const std::string& b) {
        return node(id, "veach:add@1", {{"a", a}, {"b", b}});
    }
    std::string mul(const std::string& id, const std::string& a, const std::string& b) {
        return node(id, "veach:mul@1", {{"a", a}, {"b", b}});
    }
    std::string clamp(const std::string& id, const std::string& x, double lo, double hi) {
        return node(id, "veach:clamp@1", {{"x", x}}, {{"min", lo}, {"max", hi}});
    }
    std::string blend(const std::string& id, const std::string& a, const std::string& b, const std::string& t) {
        return node(id, "veach:blend@1", {{"a", a}, {"b", b}, {"t", t}});
    }
    std::string fbm(const std::string& id, const std::string& p, const json& wavelength, double octaves,
                    double gain = 0.5, double amplitude = 1.0) {
        json params = {{"wavelength", wavelength}, {"octaves", octaves}};
        if (gain != 0.5) {
            params["gain"] = gain;
        }
        if (amplitude != 1.0) {
            params["amplitude"] = amplitude;
        }
        return node(id, "veach:fbm@1", {{"p", p}}, std::move(params));
    }
    std::string abs(const std::string& id, const std::string& x) { return node(id, "veach:abs@1", {{"x", x}}); }
    std::string cells(const std::string& id, const std::string& p, const json& cell) {
        return node(id, "veach:cells@1", {{"p", p}}, {{"cell", cell}});
    }
    std::string min(const std::string& id, const std::string& a, const std::string& b) {
        return node(id, "veach:min@1", {{"a", a}, {"b", b}});
    }
    std::string max(const std::string& id, const std::string& a, const std::string& b) {
        return node(id, "veach:max@1", {{"a", a}, {"b", b}});
    }
    /// clamp(remap(x, [f0, f1] -> [t0, t1])) to the target range.
    std::string ramp(const std::string& id, const std::string& x, double f0, double f1, double t0, double t1) {
        return clamp(id, remap(id + "_raw", x, f0, f1, t0, t1), std::min(t0, t1), std::max(t0, t1));
    }
    std::string window(const std::string& id, const std::string& x, const TerrainWindow& w) {
        json params = json::object();
        if (w.lo0 > -big) {
            params["above"] = {w.lo0, w.lo1};
        }
        if (w.hi0 < big) {
            params["below"] = {w.hi0, w.hi1};
        }
        return node(id, "veach:window@1", {{"x", x}}, std::move(params));
    }
};

bool restricts(const TerrainWindow& w) {
    return w.lo0 > -big || w.hi0 < big;
}

/// What lowering a feature needs from the body.
struct Ctx {
    double relief = 1.0;        ///< m, realized
    double relief_scale = 1.0;  ///< s_p^relief_exponent: planet_m heights to meters
    double planet_m = 1.0;      ///< s_p: realized meters per planet_m along the ground
    double sea_m = 0.0;         ///< the sea level above the radius (0 without a sea, and for planet features)
    bool has_sea = false;       ///< the planet type has a sea level (set before the biomes and the finish)
    std::string where;          ///< for errors: "<file> (<owner>) feature '<id>'"
};

std::unexpected<Error> invalid(const Ctx& ctx, std::string_view message, std::string hint = {}) {
    return make_error(ErrorCode::biome_invalid, std::format("{}: {}", ctx.where, message), std::move(hint));
}

/// A horizontal length: {"planet_m": x} (scales with the planet, sampled at p) or {"m": x} (never, at q). Returns
/// the graph's length object and the position input.
Result<std::pair<json, std::string>> horizontal(const Ctx& ctx, const json& params, std::string_view key,
                                                const json& fallback) {
    const json& v = params.contains(key) ? params[std::string(key)] : fallback;
    if (v.is_object() && v.size() == 1) {
        for (const auto& [unit, input] : {std::pair{"planet_m", "p"}, std::pair{"m", "q"}}) {
            if (v.contains(unit) && v[unit].is_number() && v[unit].get<double>() > 0.0) {
                return std::pair{json{{unit, v[unit].get<double>()}}, std::string(input)};
            }
        }
    }
    return invalid(ctx,
                   std::format("'{}' must be a positive length like {{\"planet_m\": 400000}} or {{\"m\": 80}}", key),
                   "planet_m lengths scale with the planet (ADR 0049); m lengths never do");
}

/// A height in realized meters: {"relief": f} (of the body's relief), {"planet_m": x} (× s_p^relief_exponent) or
/// {"m": x}.
Result<double> height(const Ctx& ctx, const json& params, std::string_view key, const json& fallback) {
    const json& v = params.contains(key) ? params[std::string(key)] : fallback;
    if (v.is_object() && v.size() == 1) {
        if (v.contains("relief") && v["relief"].is_number()) {
            return v["relief"].get<double>() * ctx.relief;
        }
        if (v.contains("planet_m") && v["planet_m"].is_number()) {
            return v["planet_m"].get<double>() * ctx.relief_scale;
        }
        if (v.contains("m") && v["m"].is_number()) {
            return v["m"].get<double>();
        }
    }
    return invalid(
        ctx,
        std::format("'{}' must be a height like {{\"relief\": 0.2}}, {{\"planet_m\": 2000}} or {{\"m\": 30}}", key),
        "relief is a fraction of the body's relief; planet_m scales like relief (ADR 0049); m never does");
}

Result<double> number(const Ctx& ctx, const json& params, std::string_view key, double fallback, double lo, double hi) {
    if (!params.contains(key)) {
        return fallback;
    }
    const json& v = params[std::string(key)];
    if (!v.is_number() || !(v.get<double>() >= lo && v.get<double>() <= hi)) {
        return invalid(ctx, std::format("'{}' must be a number from {} to {}", key, lo, hi));
    }
    return v.get<double>();
}

Result<std::array<double, 2>> range(const Ctx& ctx, const json& params, std::string_view key,
                                    std::array<double, 2> fallback) {
    if (!params.contains(key)) {
        return fallback;
    }
    const json& v = params[std::string(key)];
    if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number()) {
        return invalid(ctx, std::format("'{}' must be [lo, hi]", key));
    }
    return std::array<double, 2>{v[0].get<double>(), v[1].get<double>()};
}

/// What a lowered feature gives: a new height, or (caves) a cave field.
struct Lowered {
    std::string height;     ///< the new height node (empty for caves)
    std::string delta;      ///< what it adds to the height (its own range only: biomes blend deltas, not heights)
    std::string cave;       ///< the cave node: meters, positive inside a tunnel
    double cave_min = 0.0;  ///< its lowest value (closed rock)
    /// A cave that follows the ground (space:caves@3): builds its cave node from the node of the depth below the
    /// generated surface (meters, positive in rock), once the whole height is known.
    std::function<std::string(Builder&, const std::string& depth)> cave_at_depth = {};
    [[nodiscard]] bool is_cave() const { return !cave.empty() || static_cast<bool>(cave_at_depth); }
};

/// The names a raw graph fragment may read.
struct FragmentInputs {
    std::string height, temperature, moisture, altitude;
};

/// A length object (from horizontal()) times k, in the same unit.
json times(const json& length, double k) {
    json out = length;
    for (auto& [unit, value] : out.items()) {
        value = value.get<double>() * k;
    }
    return out;
}

double magnitude(const json& length) {
    return length.begin().value().get<double>();
}

/// The two lengths share a unit (one position input), or an error naming both.
Result<> same_unit(const Ctx& ctx, const std::pair<json, std::string>& a, std::string_view a_name,
                   const std::pair<json, std::string>& b, std::string_view b_name) {
    if (a.second != b.second) {
        return invalid(ctx, std::format("'{}' and '{}' must both be planet_m or both be m", a_name, b_name),
                       "they are lengths of one shape, sampled at one position");
    }
    return {};
}

/// Distance to a noise's zero line in units of a half width: veach:fbm@1's slope where it crosses zero has a median
/// of about 1.2 per wavelength (1 octave 0.96, 2 octaves 1.21, 3 octaves 1.48), so |n| L / (1.2 (W / 2)) is about 1
/// at W / 2 from the line. The slope varies along the line (10th to 90th percentile 0.45 to 2.2), and so does the
/// width: wider where the noise is flat.
double zero_line_scale(double wavelength, double half_width) {
    return wavelength / (1.2 * half_width);
}

#define VEACH_TRY(var, expr)                 \
    auto var = (expr);                       \
    if (!var) {                              \
        return std::unexpected(var.error()); \
    }

/// space:canyons@2 (docs/guides/biomes.md). The erosion e in [0, 1] (0 the plateau, 1 the floor) falls from the
/// river to the rim; side canyons cut into it near the main one, a noise makes the rims irregular and another
/// lowers it where buttes stand. The cut surface h - depth e is then layered: veach:strata@1 over its absolute height
/// turns it into cliffs over benches, the same beds on every wall and butte (horizontal strata), and an inner gorge
/// is cut below the floor. A "valley" is the same plan, smooth and without layers.
Result<Lowered> lower_canyon(Builder& g, const Ctx& ctx, const json& params, const std::string& s,
                             const std::string& base) {
    const std::string profile = params.value("profile", "canyon");
    if (profile != "canyon" && profile != "valley") {
        return invalid(ctx, std::format("'profile' is '{}'", profile),
                       "\"canyon\" (layered walls, buttes, an inner gorge) or \"valley\" (a smooth river valley)");
    }
    const bool canyon = profile == "canyon";
    VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"planet_m", 800000}}));
    VEACH_TRY(octaves, number(ctx, params, "octaves", 2, 1, 6));
    VEACH_TRY(width, horizontal(ctx, params, "width", {{"planet_m", 36000}}));
    VEACH_TRY(depth, height(ctx, params, "depth", {{"relief", 0.3}}));
    VEACH_TRY(widening, number(ctx, params, "widening", 0.4, 0.0, 0.9));
    VEACH_TRY(gorge, number(ctx, params, "gorge", canyon ? 0.2 : 0.0, 0.0, 1.0));
    VEACH_TRY(gorge_width, number(ctx, params, "gorge_width", 0.12, 0.02, 0.5));
    VEACH_TRY(rim, number(ctx, params, "rim", 0.3, 0.0, 1.0));
    VEACH_TRY(buttes, number(ctx, params, "buttes", canyon ? 0.9 : 0.0, 0.0, 2.0));
    VEACH_TRY(tributaries, number(ctx, params, "tributaries", 0.85, 0.0, 1.0));
    VEACH_TRY(reach, number(ctx, params, "reach", 3.0, 1.2, 8.0));
    VEACH_TRY(layers, number(ctx, params, "layers", 6, 1, 40));
    VEACH_TRY(cliff, range(ctx, params, "cliff", {0.35, 0.7}));
    VEACH_TRY(bench, number(ctx, params, "bench", 0.5, 0.0, 0.9));
    if (auto ok = same_unit(ctx, *w, "wavelength", *width, "width"); !ok) {
        return std::unexpected(ok.error());
    }
    if (!(magnitude(width->first) < 0.5 * magnitude(w->first))) {
        return invalid(ctx, "'width' must be under half the 'wavelength'",
                       "the wavelength is the course's meander scale; the width the canyon's, rim to rim");
    }
    // On the sphere: a heightfield, the same at every altitude (VCH-160).
    const std::string at = w->second + "s";
    const double L = magnitude(w->first);
    const double W = magnitude(width->first);
    const double k = zero_line_scale(L, 0.5 * W);

    // x: 0 on the river, 1 at the rim (the width breathing along the course by `widening`).
    g.fbm(s + "course", at, w->first, *octaves);
    g.abs(s + "dist", s + "course");
    g.fbm(s + "wide_n", at, times(w->first, 0.3), 1);
    g.ramp(s + "wide", s + "wide_n", -0.8, 0.8, k * (1.0 + 0.7 * *widening), k * (1.0 - 0.7 * *widening));
    g.mul(s + "x", s + "dist", s + "wide");
    // The erosion: 1 - x'^2 (x' from 0 at 12 % of the half width to 1 at the rim): steep upper walls over a broad
    // floor, the profile of a canyon widened by its walls' retreat.
    g.ramp(s + "xr", s + "x", 0.12, 1.0, 0.0, 1.0);
    g.remap(s + "main", g.mul(s + "xr2", s + "xr", s + "xr"), 0.0, 1.0, 1.0, 0.0);
    g.ramp(s + "near", s + "x", 1.0, *reach, 1.0, 0.0);
    std::string carve = s + "main";
    if (*tributaries > 0.0) {
        // Side canyons: a second noise's zero lines, 0.45 of the width across and spaced about one width apart,
        // cut as deep as `tributaries` where they meet the canyon and rising to the plateau by `reach` half widths
        // from the river. Then gullies at a third of that scale, only where the ground is already cut: walls broken
        // into spurs, buttresses and amphitheaters.
        const double side = 0.45 * W;
        g.fbm(s + "side_n", at, times(width->first, 1.4), 2);
        g.abs(s + "side_d", s + "side_n");
        g.ramp(s + "side_line", s + "side_d", 0.0, 1.0 / zero_line_scale(1.4 * W, 0.5 * side), 1.0, 0.0);
        g.mul(s + "side_near", s + "side_line", s + "near");
        g.scale(s + "side", s + "side_near", *tributaries);
        carve = g.max(s + "carve", s + "main", s + "side");
        g.fbm(s + "gully_n", at, times(width->first, 0.45), 2);
        g.abs(s + "gully_d", s + "gully_n");
        g.ramp(s + "gully_line", s + "gully_d", 0.0, 1.0 / zero_line_scale(0.45 * W, 0.07 * W), 0.7, 0.0);
        g.ramp(s + "cut_by", carve, 0.02, 0.35, 0.0, 1.0);
        g.mul(s + "gully", s + "gully_line", s + "cut_by");
        carve = g.max(s + "gullied", carve, g.add(s + "gully_lift", carve, s + "gully"));
    }
    if (*rim > 0.0) {
        // Irregular rims and walls, near the canyon only (never pits out on the plateau).
        g.fbm(s + "rim_n", at, times(width->first, 0.5), 3);
        g.mul(s + "rim_near", s + "rim_n", s + "near");
        g.scale(s + "rim_amp", s + "rim_near", *rim);
        carve = g.add(s + "ragged", carve, s + "rim_amp");
    }
    if (*buttes > 0.0) {
        // Where a noise is high the erosion stops short: buttes and temples standing in the canyon, never in the
        // gorge. Subtracting can only raise the ground back toward the plateau.
        g.fbm(s + "butte_n", at, times(width->first, 0.6), 2);
        g.ramp(s + "butte_raw", s + "butte_n", 0.0, 0.4, 0.0, 1.0);
        g.ramp(s + "butte_zone", s + "x", *gorge_width, 2.5 * *gorge_width, 0.0, 1.0);
        g.mul(s + "butte_in", s + "butte_raw", s + "butte_zone");
        g.scale(s + "butte", s + "butte_in", -*buttes);
        carve = g.add(s + "stands", carve, s + "butte");
    }
    g.clamp(s + "e", carve, 0.0, 1.0);
    if (!canyon) {
        // A smooth valley: a smoothstep of the erosion (U-shaped), no layers.
        g.window(s + "u", s + "e", TerrainWindow{0.0f, 1.0f, big, big});
        const std::string delta = g.scale(s + "cut", s + "u", -*depth);
        return Lowered{g.add(s + "sum", base, delta), delta, {}};
    }
    // The cut surface, then the layers over its absolute height (so beds line up across walls and buttes), faded in
    // over the first 6 % of the cut so the plateau stays as it was.
    const std::string cut = g.scale(s + "cut", s + "e", -*depth);
    g.add(s + "z0", base, cut);
    g.node(s + "strata", "veach:strata@1", {{"x", s + "z0"}},
           {{"thickness", *depth / *layers}, {"cliff", {(*cliff)[0], (*cliff)[1]}}, {"bench", *bench}});
    // Thin beds inside each layer: ledges a fifth as tall, at half strength.
    g.node(s + "fine", "veach:strata@1", {{"x", s + "z0"}},
           {{"thickness", 0.2 * *depth / *layers}, {"cliff", {0.4, 0.7}}, {"bench", 0.4}});
    g.add(s + "layered", s + "strata", g.scale(s + "fine_half", s + "fine", 0.5));
    g.window(s + "wall", s + "e", TerrainWindow{0.0f, 0.06f, big, big});
    g.mul(s + "beds", s + "layered", s + "wall");
    std::string delta = g.add(s + "walls", cut, s + "beds");
    if (*gorge > 0.0) {
        // The inner gorge: a steep V cut below the floor by the river, flat at its bottom.
        g.ramp(s + "gorge", s + "x", 0.2 * *gorge_width, *gorge_width, 1.0, 0.0);
        delta = g.add(s + "gorged", delta, g.scale(s + "gorge_cut", s + "gorge", -*gorge * *depth));
    }
    return Lowered{g.add(s + "sum", base, delta), delta, {}};
}

/// The median slope of veach:fbm@1 (gain 0.5, lacunarity 2) where it crosses zero, per wavelength: 0.96 for one
/// octave, 1.21 for two, 1.48 for three, about 0.26 more per octave after.
double zero_slope(double octaves) {
    return 0.96 + 0.26 * (octaves - 1.0);
}

/// space:canyons@3 (docs/guides/biomes.md, ADR 0114). A potential e in [0, 1] (0 the plateau, 1 the river) from a
/// drainage network: the main canyon (1 - x^2 from the river to its rim), side canyons that join it (their floors
/// rise from the main floor to the plateau by `reach` half widths out, so they eat back into the plateau and end in
/// amphitheaters), their forks (the same again off the side canyons, a third the size) and chutes on every wall.
/// Buttes stand where a noise stops the erosion short. Joints (veach:cells@1's cell walls) notch the cut surface,
/// and veach:strata@1 over its absolute height turns it into sheer cliffs over talus and benches: the same horizontal
/// beds in every wall, broken along the joints.
///
/// space:canyons@4 (ADR 0142) adds joint blocks: every distance across a canyon (main, side and fork) moves by a
/// veach:blocks@1 value per block of `blocks` meters (on the sphere: columns through every bed) times `block_shift`
/// meters, so the wall's whole profile (its cut, beds and cliffs) stands out or back block by block, a shift along
/// the ground: the flat plateau and floors it moves over stay flat.
Result<Lowered> lower_canyon3(Builder& g, const Ctx& ctx, const json& params, const std::string& s,
                              const std::string& base, bool blocks_default = false) {
    const std::string profile = params.value("profile", "canyon");
    if (profile != "canyon" && profile != "valley") {
        return invalid(ctx, std::format("'profile' is '{}'", profile),
                       "\"canyon\" (layered walls, buttes, an inner gorge) or \"valley\" (a smooth river valley)");
    }
    const bool canyon = profile == "canyon";
    VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"planet_m", 400000}}));
    VEACH_TRY(octaves, number(ctx, params, "octaves", 4, 1, 6));
    VEACH_TRY(width, horizontal(ctx, params, "width", {{"planet_m", 50000}}));
    VEACH_TRY(depth, height(ctx, params, "depth", {{"relief", 0.3}}));
    VEACH_TRY(widening, number(ctx, params, "widening", 0.4, 0.0, 0.9));
    VEACH_TRY(gorge, number(ctx, params, "gorge", canyon ? 0.15 : 0.0, 0.0, 1.0));
    VEACH_TRY(gorge_width, number(ctx, params, "gorge_width", 0.08, 0.02, 0.5));
    VEACH_TRY(rim, number(ctx, params, "rim", 0.35, 0.0, 1.0));
    VEACH_TRY(buttes, number(ctx, params, "buttes", canyon ? 1.0 : 0.0, 0.0, 2.0));
    VEACH_TRY(tributaries, number(ctx, params, "tributaries", 0.95, 0.0, 1.0));
    VEACH_TRY(reach, number(ctx, params, "reach", 4.0, 1.5, 10.0));
    VEACH_TRY(forks, number(ctx, params, "forks", 0.85, 0.0, 1.0));
    VEACH_TRY(layers, number(ctx, params, "layers", 10, 1, 40));
    VEACH_TRY(formations, number(ctx, params, "formations", 3, 1, 12));
    VEACH_TRY(cliff, range(ctx, params, "cliff", {0.1, 0.4}));
    VEACH_TRY(bench, number(ctx, params, "bench", 0.2, 0.0, 0.9));
    VEACH_TRY(spacing, horizontal(ctx, params, "joint_spacing", times(width->first, 0.05)));
    VEACH_TRY(joints, number(ctx, params, "joints", canyon ? 0.3 : 0.0, 0.0, 1.0));
    VEACH_TRY(block_m, height(ctx, params, "blocks", {{"m", 16}}));
    VEACH_TRY(block_shift, height(ctx, params, "block_shift", {{"m", blocks_default && canyon ? 5.0 : 0.0}}));
    VEACH_TRY(block_joint, number(ctx, params, "block_joint", 0.12, 0.01, 0.25));
    for (const auto& [other, name] : {std::pair{&*width, "width"}, std::pair{&*spacing, "joint_spacing"}}) {
        if (auto ok = same_unit(ctx, *w, "wavelength", *other, name); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (!(magnitude(width->first) < 0.5 * magnitude(w->first))) {
        return invalid(ctx, "'width' must be under half the 'wavelength'",
                       "the wavelength is the course's meander scale; the width the main canyon's, rim to rim");
    }
    if ((*cliff)[0] < 0.05 || (*cliff)[0] > (*cliff)[1] || (*cliff)[1] > 0.95) {
        return invalid(ctx, "'cliff' must be [lo, hi] with 0.05 <= lo <= hi <= 0.95",
                       "the share of each layer's height that stands as a cliff");
    }
    const std::string at = w->second + "s";  // on the sphere: a heightfield
    const double L = magnitude(w->first);
    const double W = magnitude(width->first);
    const auto line = [](double wavelength, double octs, double half_width) {
        return wavelength / (zero_slope(octs) * half_width);
    };
    // The course's zero line is steeper than one noise's: the finer octaves add slope (measured: about 1.6 times).
    const double k = 0.62 * line(L, *octaves, 0.5 * W);
    // A wall's profile across: 1 - (x + x^2) / 2 from the floor (x = 0) to the rim (x = 1), steeper toward the rim
    // but never flat, so the layers' cliffs spread over the whole wall.
    const auto profile_of = [&](const std::string& id, const std::string& xr) {
        g.mul(id + "_q", xr, g.remap(id + "_1x", xr, 0.0, 1.0, 1.0, 2.0));
        return g.remap(id, id + "_q", 0.0, 2.0, 1.0, 0.0);
    };

    // x: 0 on the river, 1 at the main rim (the width breathing along the course by `widening`).
    g.fbm(s + "course", at, w->first, *octaves);
    g.abs(s + "dist", s + "course");
    g.fbm(s + "wide_n", at, times(w->first, 0.35), 1);
    g.ramp(s + "wide", s + "wide_n", -0.8, 0.8, k * (1.0 + 0.7 * *widening), k * (1.0 - 0.7 * *widening));
    g.mul(s + "x", s + "dist", s + "wide");
    // Joint blocks (canyons@4): a distance across a canyon of half width `half` (realized m) moved by the block's
    // shift, in that distance's units.
    // A valley has no blocks by default; one given a shift (an erosion region's input inherits its feature's params)
    // has them: the region erodes jointed walls, and its eroded walls keep them as ledges and blocks (ADR 0142).
    const bool blocky = *block_shift > 0.0;
    const double W_m = W * (width->first.contains("planet_m") ? ctx.planet_m : 1.0);
    if (blocky) {
        g.node(s + "blocks", "veach:blocks@1", {{"p", "qs"}}, {{"cell", {{"m", *block_m}}}, {"joint", *block_joint}});
    }
    const auto jointed = [&](const std::string& id, const std::string& xv, double half) {
        if (!blocky) {
            return xv;
        }
        return g.add(id + "_jointed", xv, g.scale(id + "_shift", s + "blocks", *block_shift / half));
    };
    const std::string x_main = jointed(s + "x", s + "x", 0.5 * W_m);
    // The main canyon: a floor 10 % of the half width wide, walls up to the rim.
    g.ramp(s + "xr", x_main, 0.1, 1.0, 0.0, 1.0);
    std::string carve = profile_of(s + "main", s + "xr");
    if (*tributaries > 0.0) {
        // The floors of the side canyons: from the main floor near the river up to the plateau `reach` half widths
        // out (headward erosion: the farther from the river, the younger and shallower).
        g.ramp(s + "floor1", s + "x", 0.2, *reach, *tributaries, 0.0);
        // Side canyons: a noise's zero lines about 1.7 widths apart, each 0.36 of the main width rim to rim, the same
        // 1 - x^2 across, as deep as their floor.
        const double W1 = 0.36 * W;
        g.fbm(s + "side_n", at, times(width->first, 1.7), 2);
        g.abs(s + "side_d", s + "side_n");
        g.scale(s + "x1", s + "side_d", line(1.7 * W, 2, 0.5 * W1));
        g.ramp(s + "x1r", jointed(s + "x1", s + "x1", 0.5 * 0.36 * W_m), 0.08, 1.0, 0.0, 1.0);
        profile_of(s + "side_p", s + "x1r");
        g.mul(s + "side", s + "side_p", s + "floor1");
        carve = g.max(s + "carve1", carve, s + "side");
        if (*forks > 0.0) {
            // Forks: the same off the side canyons and the main walls, a third the size: their floors follow the
            // side canyons' (near one, `forks` of its floor) and rise within 2.5 of its half widths.
            const double W2 = 0.13 * W;
            g.ramp(s + "near1", s + "x1", 0.3, 2.5, *forks, 0.0);
            g.mul(s + "floor2a", s + "near1", s + "floor1");
            g.ramp(s + "floor2b", s + "x", 0.3, 1.6, *forks, 0.0);
            g.max(s + "floor2", s + "floor2a", s + "floor2b");
            g.fbm(s + "fork_n", at, times(width->first, 0.6), 2);
            g.abs(s + "fork_d", s + "fork_n");
            g.scale(s + "x2", s + "fork_d", line(0.6 * W, 2, 0.5 * W2));
            g.ramp(s + "x2r", jointed(s + "x2", s + "x2", 0.5 * 0.13 * W_m), 0.05, 1.0, 0.0, 1.0);
            profile_of(s + "fork_p", s + "x2r");
            g.mul(s + "fork", s + "fork_p", s + "floor2");
            carve = g.max(s + "carve2", carve, s + "fork");
        }
        // Chutes: gullies a twentieth of the width across, only on walls already cut: spurs and buttresses.
        g.fbm(s + "chute_n", at, times(width->first, 0.2), 2);
        g.abs(s + "chute_d", s + "chute_n");
        g.ramp(s + "chute_line", s + "chute_d", 0.0, 1.0 / line(0.2 * W, 2, 0.025 * W), 0.12, 0.0);
        g.window(s + "on_wall", carve, TerrainWindow{0.02f, 0.4f, 0.6f, 0.98f});
        g.mul(s + "chute", s + "chute_line", s + "on_wall");
        carve = g.add(s + "chuted", carve, s + "chute");
    }
    if (*rim > 0.0) {
        // Irregular rims: the erosion scaled by 1 +- `rim`, so the plateau keeps no pits.
        g.fbm(s + "rim_n", at, times(width->first, 0.45), 3, 0.5, *rim);
        g.mul(s + "rim_d", carve, s + "rim_n");
        carve = g.add(s + "ragged", carve, s + "rim_d");
    }
    if (*buttes > 0.0) {
        // Buttes and temples: where a noise is high the erosion stops short, by `buttes` (1: back to the plateau;
        // less leaves a temple standing on a bench). Never in the inner canyon by the river.
        g.fbm(s + "butte_n", at, times(width->first, 0.3), 2);
        g.ramp(s + "butte_raw", s + "butte_n", 0.0, 0.5, 0.0, 1.0);
        g.ramp(s + "butte_zone", s + "x", 2.0 * *gorge_width, 4.0 * *gorge_width, 0.0, 1.0);
        g.mul(s + "butte_in", s + "butte_raw", s + "butte_zone");
        g.scale(s + "butte", s + "butte_in", -*buttes);
        carve = g.add(s + "stands", carve, s + "butte");
    }
    g.clamp(s + "e", carve, 0.0, 1.0);
    if (!canyon) {
        // A smooth valley: a smoothstep of the erosion (U-shaped), no layers.
        g.window(s + "u", s + "e", TerrainWindow{0.0f, 1.0f, big, big});
        const std::string delta = g.scale(s + "cut", s + "u", -*depth);
        return Lowered{g.add(s + "sum", base, delta), delta, {}};
    }
    // The cut surface; joints notch it where the ground is cut (veach:cells@1's walls, two sizes), then the layers
    // over its absolute height turn it into cliffs and benches, faded in over the first 5 % of the cut.
    const double T = *depth / *layers;
    std::string cut = g.scale(s + "cut", s + "e", -*depth);
    g.window(s + "wall", s + "e", TerrainWindow{0.0f, 0.05f, big, big});
    if (*joints > 0.0) {
        g.cells(s + "joint_c", at, spacing->first);
        g.ramp(s + "joint_a", s + "joint_c", 0.0, 0.3, -1.0, 0.0);
        g.cells(s + "joint_f", at, times(spacing->first, 0.4));
        g.ramp(s + "joint_b", s + "joint_f", 0.0, 0.3, -0.4, 0.0);
        g.add(s + "joint", s + "joint_a", s + "joint_b");
        g.mul(s + "joint_w", s + "joint", s + "wall");
        cut = g.add(s + "jointed", cut, g.scale(s + "notch", s + "joint_w", *joints * T));
    }
    g.add(s + "z0", base, cut);
    // Beds, then formations over the bedded surface: a few thick units (each its own cliff band over a slope) made of
    // the thinner beds. Both maps are monotone, so their composition is: the layers never fold.
    g.node(s + "strata", "veach:strata@1", {{"x", s + "z0"}},
           {{"thickness", T}, {"cliff", {(*cliff)[0], (*cliff)[1]}}, {"bench", *bench}});
    g.add(s + "z1", s + "z0", s + "strata");
    g.node(s + "units", "veach:strata@1", {{"x", s + "z1"}},
           {{"thickness", *depth / *formations}, {"cliff", {0.25, 0.6}}, {"bench", 0.4}});
    g.add(s + "layering", s + "strata", s + "units");
    g.mul(s + "beds", s + "layering", s + "wall");
    std::string delta = g.add(s + "walls", cut, s + "beds");
    if (*gorge > 0.0) {
        // The inner gorge: a steep V cut below the floor by the river.
        g.ramp(s + "gorge", s + "x", 0.25 * *gorge_width, *gorge_width, 1.0, 0.0);
        delta = g.add(s + "gorged", delta, g.scale(s + "gorge_cut", s + "gorge", -*gorge * *depth));
    }
    return Lowered{g.add(s + "sum", base, delta), delta, {}};
}

/// space:ranges@1: belts along a low noise's zero lines; inside a belt, ridges along the belt (the levels of the same
/// noise, folded, so crests run parallel to it), warped, with peaks and saddles along each crest and a ridged
/// multifractal (each octave weighted by the one before) for spurs and gullies on the flanks.
Result<Lowered> lower_ranges(Builder& g, const Ctx& ctx, const json& params, const std::string& s,
                             const std::string& base) {
    VEACH_TRY(bw, horizontal(ctx, params, "belt_wavelength", {{"planet_m", 2500000}}));
    VEACH_TRY(bwidth, horizontal(ctx, params, "belt_width", {{"planet_m", 420000}}));
    VEACH_TRY(lw, horizontal(ctx, params, "wavelength", {{"planet_m", 30000}}));
    VEACH_TRY(top, height(ctx, params, "height", {{"relief", 0.75}}));
    VEACH_TRY(octaves, number(ctx, params, "octaves", 5, 1, 8));
    VEACH_TRY(warp, number(ctx, params, "warp", 1.2, 0.0, 2.0));
    VEACH_TRY(peaks, number(ctx, params, "peaks", 0.6, 0.0, 1.0));
    VEACH_TRY(foothills, number(ctx, params, "foothills", 0.3, 0.0, 0.95));
    if (auto ok = same_unit(ctx, *bw, "belt_wavelength", *bwidth, "belt_width"); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = same_unit(ctx, *bw, "belt_wavelength", *lw, "wavelength"); !ok) {
        return std::unexpected(ok.error());
    }
    const std::string at = bw->second + "s";  // a heightfield
    const double Lb = magnitude(bw->first);
    const double kb = zero_line_scale(Lb, 0.5 * magnitude(bwidth->first));
    // Belt noise units per ridge spacing: its levels 1 / kr apart are about one wavelength apart on the ground.
    const double kr = Lb / (1.2 * magnitude(lw->first));
    g.fbm(s + "belt", at, bw->first, 2);
    g.abs(s + "belt_d", s + "belt");
    g.scale(s + "belt_x", s + "belt_d", kb);
    // The belt's height envelope: full on the line, foothills toward its edge.
    g.window(s + "core", s + "belt_x", TerrainWindow{-big, -big, static_cast<float>(*foothills), 1.0f});
    // Crests along the belt: its noise warped and folded onto one ridge spacing.
    g.fbm(s + "warp_n", at, times(lw->first, 2.5), 2);
    g.add(s + "belt_w", s + "belt", g.scale(s + "warp", s + "warp_n", *warp / kr));
    g.scale(s + "levels", s + "belt_w", kr);
    g.node(s + "fold", "veach:fold@1", {{"x", s + "levels"}}, {{"period", 1.0}});
    g.remap(s + "crest", s + "fold", 0.0, 0.5, 1.0, 0.0);
    g.mul(s + "crest2", s + "crest", s + "crest");  // concave flanks, sharp crests
    // Peaks and saddles along each crest.
    g.fbm(s + "peak_n", at, times(lw->first, 1.8), 2);
    g.ramp(s + "peak", s + "peak_n", -0.5, 0.5, 1.0 - *peaks, 1.0);
    g.mul(s + "chain", s + "crest2", s + "peak");
    // Peaks, spurs and gullies: a ridged multifractal from 1.5 ridge spacings down, each octave weighted by the one
    // before (sharp crests stay sharp, valleys smooth out).
    std::string ridged, weight;
    double amplitude = 1.0, total = 0.0;
    for (int o = 0; o < static_cast<int>(*octaves); ++o) {
        const std::string os = std::format("{}r{}", s, o);
        g.fbm(os + "_n", at, times(lw->first, 1.5 * amplitude), 1);  // amplitude is 0.5^o, exactly
        g.node(os + "_ridge", "veach:ridge@1", {{"x", os + "_n"}}, {{"offset", 1.0}});
        std::string term = os + "_ridge";
        if (!weight.empty()) {
            term = g.mul(os + "_weighted", term, weight);
        }
        if (o + 1 < static_cast<int>(*octaves)) {
            weight = g.clamp(os + "_w", g.scale(os + "_w_raw", term, 2.0), 0.0, 1.0);
        }
        const std::string scaled = g.scale(os + "_a", term, amplitude);
        ridged = ridged.empty() ? scaled : g.add(os + "_sum", ridged, scaled);
        total += amplitude;
        amplitude *= 0.5;
    }
    g.scale(s + "spurs", ridged, 1.0 / total);
    g.add(s + "shape", g.scale(s + "chain_w", s + "chain", 0.12), g.scale(s + "spurs_w", s + "spurs", 1.0));
    g.mul(s + "ranged", s + "shape", s + "core");
    const std::string delta = g.scale(s + "lift", s + "ranged", *top);
    return Lowered{g.add(s + "sum", base, delta), delta, {}};
}

/// space:ranges@2 (ADR 0114): a chain along a belt (a low noise's zero line): the belt lifts the ground as a bell (the
/// main divide down its middle, foothills to its edges), massifs and passes along it, and a ridged multifractal from
/// `wavelength` down `octaves` octaves carves it: each octave a noise's zero lines turned into sharp crests (warped by
/// another noise, so they wander like real divides), weighted by the octave above it, so spurs branch off the ridges
/// and fine crests stand only on high ground while valleys stay smooth.
Result<Lowered> lower_ranges2(Builder& g, const Ctx& ctx, const json& params, const std::string& s,
                              const std::string& base) {
    VEACH_TRY(bw, horizontal(ctx, params, "belt_wavelength", {{"planet_m", 2500000}}));
    VEACH_TRY(bwidth, horizontal(ctx, params, "belt_width", {{"planet_m", 360000}}));
    VEACH_TRY(lw, horizontal(ctx, params, "wavelength", {{"planet_m", 40000}}));
    VEACH_TRY(top, height(ctx, params, "height", {{"relief", 1.0}}));
    VEACH_TRY(octaves, number(ctx, params, "octaves", 7, 2, 10));
    VEACH_TRY(warp, number(ctx, params, "warp", 0.6, 0.0, 2.0));
    VEACH_TRY(massifs, number(ctx, params, "massifs", 0.5, 0.0, 1.0));
    VEACH_TRY(base_share, number(ctx, params, "base", 0.15, 0.0, 0.9));
    VEACH_TRY(valleys, number(ctx, params, "valleys", 3, 0, 10));
    if (auto ok = same_unit(ctx, *bw, "belt_wavelength", *bwidth, "belt_width"); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = same_unit(ctx, *bw, "belt_wavelength", *lw, "wavelength"); !ok) {
        return std::unexpected(ok.error());
    }
    const std::string at = bw->second + "s";  // a heightfield
    const double kb = zero_line_scale(magnitude(bw->first), 0.5 * magnitude(bwidth->first));
    g.fbm(s + "belt", at, bw->first, 2);
    g.abs(s + "belt_d", s + "belt");
    g.scale(s + "belt_x", s + "belt_d", kb);
    // The bell: 1 on the divide, a smoothstep down to 0 at the belt's edge.
    g.window(s + "bell", s + "belt_x", TerrainWindow{-big, -big, 0.0f, 1.0f});
    // Massifs and passes along the belt.
    g.fbm(s + "massif_n", at, times(bwidth->first, 0.7), 2);
    g.ramp(s + "massif", s + "massif_n", -0.6, 0.6, 1.0 - *massifs, 1.0);
    g.mul(s + "lift", s + "bell", s + "massif");
    // The carving, octave o at wavelength L / 2^o. The `valleys` coarse octaves are min(|n|, |m|) of two noises: V
    // valleys along either noise's zero lines, joined into a network as drainage is, and a sharp crest where the two
    // meet (a divide); the first two warped so divides wander. The finer octaves are ridged ((1 - |n|)^2: sharp
    // crests, spurs). Each octave is weighted by the one above it: fine crests stand only on high ground, valley
    // floors stay smooth.
    std::string carved, weight;
    double amplitude = 1.0, total = 0.0;
    for (int o = 0; o < static_cast<int>(*octaves); ++o) {
        const std::string os = std::format("{}r{}", s, o);
        std::string n = g.fbm(os + "_n", at, times(lw->first, amplitude), 1);  // amplitude is 0.5^o, exactly
        if (o < 2 && *warp > 0.0) {
            g.fbm(os + "_w", at, times(lw->first, 2.3 * amplitude), 1, 0.5, *warp);
            n = g.add(os + "_nw", n, os + "_w");
        }
        std::string term;
        if (o < static_cast<int>(*valleys)) {
            g.fbm(os + "_m", at, times(lw->first, 1.37 * amplitude), 1);
            g.min(os + "_v", g.abs(os + "_na", n), g.abs(os + "_ma", os + "_m"));
            term = g.clamp(os + "_vs", g.scale(os + "_v_raw", os + "_v", 2.2), 0.0, 1.0);
        } else {
            term = g.node(os + "_ridge", "veach:ridge@1", {{"x", n}}, {{"offset", 1.0}});
        }
        if (!weight.empty()) {
            term = g.mul(os + "_weighted", term, weight);
        }
        if (o + 1 < static_cast<int>(*octaves)) {
            weight = g.clamp(os + "_wt", g.scale(os + "_wt_raw", term, 1.6), 0.0, 1.0);
        }
        const std::string scaled = g.scale(os + "_a", term, amplitude);
        carved = carved.empty() ? scaled : g.add(os + "_sum", carved, scaled);
        total += amplitude;
        amplitude *= 0.5;
    }
    g.scale(s + "relief", carved, (1.0 - *base_share) / (0.55 * total));
    g.add(s + "shape", s + "relief", g.constant(s + "base", *base_share));
    g.mul(s + "ranged", s + "shape", s + "lift");
    const std::string delta = g.scale(s + "raise", s + "ranged", *top);
    return Lowered{g.add(s + "sum", base, delta), delta, {}};
}

/// space:rifts@1: a long, gently wavering zero line of a one-octave noise; the ground sinks between walls stepped in
/// fault blocks (a terrace of the sink), the flanks rise as shoulders, and a second noise breaks the line into
/// segments.
Result<Lowered> lower_rifts(Builder& g, const Ctx& ctx, const json& params, const std::string& s,
                            const std::string& base) {
    VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"planet_m", 1800000}}));
    VEACH_TRY(width, horizontal(ctx, params, "width", {{"planet_m", 50000}}));
    VEACH_TRY(depth, height(ctx, params, "depth", {{"relief", 0.4}}));
    VEACH_TRY(floor, number(ctx, params, "floor", 0.35, 0.0, 0.9));
    VEACH_TRY(steps, number(ctx, params, "steps", 3, 1, 12));
    VEACH_TRY(shoulder, height(ctx, params, "shoulder", {{"relief", 0.06}}));
    VEACH_TRY(segments, number(ctx, params, "segments", 0.6, 0.05, 1.0));
    if (auto ok = same_unit(ctx, *w, "wavelength", *width, "width"); !ok) {
        return std::unexpected(ok.error());
    }
    const std::string at = w->second + "s";  // a heightfield
    const double k = zero_line_scale(magnitude(w->first), 0.5 * magnitude(width->first));
    g.fbm(s + "line_n", at, w->first, 1);
    g.fbm(s + "waver", at, times(w->first, 0.15), 2, 0.5, 0.04);
    g.add(s + "line", s + "line_n", s + "waver");
    g.abs(s + "dist", s + "line");
    g.scale(s + "x", s + "dist", k);
    g.window(s + "sink", s + "x", TerrainWindow{-big, -big, static_cast<float>(*floor), 1.0f});
    g.node(s + "blocks", "veach:terrace@1", {{"x", s + "sink"}}, {{"steps", *steps}, {"sharpness", 7.0}});
    g.window(s + "flank", s + "x", TerrainWindow{0.9f, 1.15f, 1.4f, 2.6f});
    g.add(s + "shape", g.scale(s + "down", s + "blocks", -*depth), g.scale(s + "up", s + "flank", *shoulder));
    // Segments: where a noise along the line is above a level set by `segments` (1: the whole line).
    g.fbm(s + "seg_n", at, times(w->first, 0.4), 2);
    const double level = 0.6 - 1.2 * *segments;
    g.window(s + "seg", s + "seg_n",
             TerrainWindow{static_cast<float>(level), static_cast<float>(level + 0.25), big, big});
    const std::string delta = g.mul(s + "rift", s + "shape", s + "seg");
    return Lowered{g.add(s + "sum", base, delta), delta, {}};
}

/// space:escarpments@1: where a noise rises through `threshold` the ground steps up by `height` over a narrow
/// `edge`; the face is layered (veach:strata@1 over its absolute height): cliff lines and, with a high threshold,
/// mesas and buttes.
Result<Lowered> lower_escarpments(Builder& g, const Ctx& ctx, const json& params, const std::string& s,
                                  const std::string& base) {
    VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"planet_m", 250000}}));
    VEACH_TRY(octaves, number(ctx, params, "octaves", 4, 1, 8));
    VEACH_TRY(threshold, number(ctx, params, "threshold", 0.2, -1.0, 1.0));
    VEACH_TRY(top, height(ctx, params, "height", {{"relief", 0.1}}));
    VEACH_TRY(edge, number(ctx, params, "edge", 0.05, 0.005, 0.5));
    VEACH_TRY(layers, number(ctx, params, "layers", 4, 1, 20));
    VEACH_TRY(cliff, range(ctx, params, "cliff", {0.45, 0.8}));
    g.fbm(s + "noise", w->second + "s", w->first, *octaves);  // a heightfield
    g.ramp(s + "step", s + "noise", *threshold, *threshold + *edge, 0.0, 1.0);
    const std::string lift = g.scale(s + "lift", s + "step", *top);
    g.add(s + "z0", base, lift);
    g.node(s + "strata", "veach:strata@1", {{"x", s + "z0"}},
           {{"thickness", std::fabs(*top) / *layers}, {"cliff", {(*cliff)[0], (*cliff)[1]}}, {"bench", 0.15}});
    g.window(s + "face", s + "step", TerrainWindow{0.0f, 0.04f, 0.96f, 1.0f});
    g.mul(s + "beds", s + "strata", s + "face");
    const std::string delta = g.add(s + "scarp", lift, s + "beds");
    return Lowered{g.add(s + "sum", base, delta), delta, {}};
}

/// space:caves@2: cave systems scattered on the body (veach:spots@1 in meters); inside one, passages run along
/// rock-bed levels `spacing` apart in absolute altitude (veach:altitude@1 folded, undulating), so they come out
/// wherever a valley, a slope or a canyon wall cuts a level; chambers swell on the levels. The output is meters,
/// positive inside, clamped to +-8 m, and -60 m outside a system: a box away from every system proves solid in the
/// cave band (ADR 0053), so only systems near a viewer cost sampling.
Result<Lowered> lower_caves(Builder& g, const Ctx& ctx, const json& params, const std::string& s) {
    VEACH_TRY(cell, horizontal(ctx, params, "cell", {{"m", 2400}}));
    VEACH_TRY(chance, number(ctx, params, "chance", 0.5, 0.0, 1.0));
    VEACH_TRY(radius, range(ctx, params, "radius", {0.25, 0.45}));
    VEACH_TRY(spacing, height(ctx, params, "spacing", {{"m", 45}}));
    VEACH_TRY(tall, height(ctx, params, "height", {{"m", 6}}));
    VEACH_TRY(wide, height(ctx, params, "width", {{"m", 6}}));
    VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"m", 160}}));
    VEACH_TRY(undulation, height(ctx, params, "undulation", {{"m", 12}}));
    VEACH_TRY(chambers, number(ctx, params, "chambers", 0.3, 0.0, 1.0));
    VEACH_TRY(chamber_tall, height(ctx, params, "chamber_height", {{"m", 18}}));
    if (!((*radius)[0] > 0.0 && (*radius)[0] <= (*radius)[1] && (*radius)[1] <= 0.5)) {
        return invalid(ctx, "'radius' must be [lo, hi] with 0 < lo <= hi <= 0.5 (fractions of the cell)");
    }
    if (!(*spacing > *chamber_tall && *spacing > *tall)) {
        return invalid(ctx, "'spacing' must be more than 'height' and 'chamber_height'",
                       "levels are that far apart in altitude; a passage or chamber fits between two");
    }
    const std::string& at = w->second;
    const double L = magnitude(w->first);
    // Systems: 1 - d / r inside, 0 outside; the gate is -60 m outside and opens from 0.3 in.
    g.node(s + "systems", "veach:spots@1", {{"p", cell->second}},
           {{"cell", cell->first}, {"chance", *chance}, {"radius", {(*radius)[0], (*radius)[1]}}});
    g.remap(s + "gate", s + "systems", 0.3, 1.3, 0.0, 200.0);
    // The levels: the distance to the nearest bed, its altitude undulating by `undulation`.
    g.node(s + "alt", "veach:altitude@1", {{"p", at}}, {{"range", {-30000.0, 30000.0}}});
    g.fbm(s + "undulate", at, times(w->first, 2.5), 2, 0.5, *undulation / 1.5);
    g.add(s + "alt_w", s + "alt", s + "undulate");
    g.node(s + "level", "veach:fold@1", {{"x", s + "alt_w"}}, {{"period", *spacing}});
    // Passages: the bed's slab, cut by a band along a noise's zero lines (meters from the line, about).
    g.remap(s + "slab", s + "level", 0.0, 1.0, 0.5 * *tall, 0.5 * *tall - 1.0);
    g.fbm(s + "course", at, w->first, 2);
    g.abs(s + "course_d", s + "course");
    g.remap(s + "band", s + "course_d", 0.0, 1.0, 0.5 * *wide, 0.5 * *wide - L / 1.2);
    std::string open = g.min(s + "passage", s + "slab", s + "band");
    if (*chambers > 0.0) {
        // Chambers: taller slabs where a noise is high, `chambers` of the level's area or so.
        const double c0 = 0.6 - 0.9 * *chambers;
        g.fbm(s + "room_n", at, times(w->first, 0.5), 2);
        g.remap(s + "room", s + "room_n", c0, c0 + 1.0, 0.0, 0.5 * L / 1.2);
        g.remap(s + "room_slab", s + "level", 0.0, 1.0, 0.5 * *chamber_tall, 0.5 * *chamber_tall - 1.0);
        g.min(s + "chamber", s + "room", s + "room_slab");
        open = g.max(s + "open", open, s + "chamber");
    }
    g.clamp(s + "tight", open, -8.0, 8.0);
    return Lowered{{}, {}, g.min(s + "cave", s + "tight", s + "gate"), -60.0};
}

/// space:caves@3 (ADR 0152): cave systems that follow the ground. Inside a system (veach:spots@1 on the sphere),
/// passages run along a noise's zero lines, as @2's, but at a depth below the generated surface instead of on
/// altitude levels: a second noise sets the passage's depth, from `mouth` meters above the ground where it is zero (a
/// mouth: the passage comes up into the air) to `depth` (the deepest it dives), and every passage climbs out of the
/// ground toward its system's edge. A passage is a rounded tunnel (an ellipse `width` by `height`, its floor flat),
/// chambers swell on it where a third noise is high (a dome `chamber_height` tall), its walls are rough, and a roof
/// thinner than `roof` opens to the sky instead of standing as a shell. Below `depth` and a passage's height the field
/// is closed rock, so the band under it proves solid. The depth is the final ground's, so the cave node is built once
/// the whole height is known (Lowered::cave_at_depth). Meters, positive inside, clamped to +-8 m, -60 m outside a
/// system.
Result<Lowered> lower_caves3(const Ctx& ctx, const json& params, const std::string& s) {
    VEACH_TRY(cell, horizontal(ctx, params, "cell", {{"m", 2400}}));
    VEACH_TRY(chance, number(ctx, params, "chance", 0.5, 0.0, 1.0));
    VEACH_TRY(radius, range(ctx, params, "radius", {0.25, 0.45}));
    VEACH_TRY(tall, height(ctx, params, "height", {{"m", 5}}));
    VEACH_TRY(wide, height(ctx, params, "width", {{"m", 6}}));
    VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"m", 160}}));
    VEACH_TRY(deep, height(ctx, params, "depth", {{"m", 30}}));
    VEACH_TRY(dive, horizontal(ctx, params, "dive", {{"m", 400}}));
    VEACH_TRY(roof, height(ctx, params, "roof", {{"m", 3}}));
    VEACH_TRY(chambers, number(ctx, params, "chambers", 0.3, 0.0, 1.0));
    VEACH_TRY(chamber_tall, height(ctx, params, "chamber_height", {{"m", 14}}));
    VEACH_TRY(rough, height(ctx, params, "roughness", {{"m", 0.6}}));
    VEACH_TRY(mouth, height(ctx, params, "mouth", {{"m", 2}}));
    if (!((*radius)[0] > 0.0 && (*radius)[0] <= (*radius)[1] && (*radius)[1] <= 0.5)) {
        return invalid(ctx, "'radius' must be [lo, hi] with 0 < lo <= hi <= 0.5 (fractions of the cell)");
    }
    if (!(*tall > 0.5 && *wide > 0.5 && *chamber_tall > *tall)) {
        return invalid(ctx, "'height' and 'width' must be above 0.5 m and 'chamber_height' above 'height'",
                       "a passage is an ellipse width by height; a chamber is a dome taller than the passage");
    }
    if (!(*deep > *roof + 0.5 * *tall && *roof >= 0.0 && *mouth >= 0.0)) {
        return invalid(ctx, "'depth' must be more than 'roof' plus half the 'height'; 'roof' and 'mouth' at least 0",
                       "a passage dives from `mouth` above the ground to `depth` below it; a roof thinner than `roof` "
                       "opens");
    }
    // Plan noises on the sphere (a heightfield: the passages' plan is the same at every depth); roughness in 3D.
    const auto on_sphere = [](const std::string& at) {
        return at == "q" ? std::string("qs") : std::string("ps");
    };
    const double L = magnitude(w->first);
    const double half_w = 0.5 * *wide, half_h = 0.5 * *tall;
    const double r_edge = magnitude(cell->first) * (*radius)[0];  // a system's radius at least, in the cell's unit
    const double rise_to = half_h + *roof + 2.0;                  // a passage's center this far up is out of the rock
    Lowered out{{}, {}, {}, -60.0, {}};
    out.cave_at_depth = [=, cell = *cell, w = *w, dive = *dive, chance = *chance, radius = *radius, deep = *deep,
                         roof = *roof, chambers = *chambers, chamber_tall = *chamber_tall, rough = *rough,
                         mouth = *mouth](Builder& g, const std::string& depth) {
        // Systems: 1 - d / r inside, 0 outside. The gate is -60 m outside (the band proves solid) and open from 0.1 in;
        // `edge` is meters in from the rim (at least: r is the smallest system's).
        g.node(s + "systems", "veach:spots@1", {{"p", on_sphere(cell.second)}},
               {{"cell", cell.first}, {"chance", chance}, {"radius", {radius[0], radius[1]}}});
        g.remap(s + "gate", s + "systems", 0.05, 0.1, 0.0, 60.0);
        const std::string edge = g.scale(s + "edge", s + "systems", r_edge);
        // The course: meters from a noise's zero line, about.
        const std::string at = on_sphere(w.second);
        g.fbm(s + "course", at, w.first, 2);
        g.abs(s + "course_d", s + "course");
        const std::string b = g.scale(s + "b", s + "course_d", L / 1.2);
        // The passage's depth: from `mouth` above the ground at the dive noise's zero lines down to `deep`, and up out
        // of the rock toward the system's rim (half a meter a meter), so a passage never ends sealed at the rim.
        g.fbm(s + "dive_n", on_sphere(dive.second), dive.first, 2);
        g.abs(s + "dive_a", s + "dive_n");
        g.ramp(s + "center_dive", s + "dive_a", 0.0, 0.5, -mouth, deep);
        g.remap(s + "center_rim", edge, 0.0, 1.0, -rise_to, 0.5 - rise_to);
        const std::string center = g.min(s + "center", s + "center_dive", s + "center_rim");
        // a: meters below the passage's center.
        // Clamped first: the depth's range over the whole body is the altitude's (tens of kilometers), and its square
        // would carry that into the bounds (and their rounding error into every box's margin).
        const std::string near_depth = g.clamp(s + "depth", depth, -40.0, deep + 40.0);
        g.add(s + "a_raw", near_depth, g.scale(s + "center_up", center, -1.0));
        const std::string a = g.clamp(s + "a", s + "a_raw", -60.0, 60.0);
        // The tunnel: an ellipse, (1 - (b / half_w)^2 - (a / half_h)^2) half_w / 2 (about meters at its wall).
        g.scale(s + "bn", b, 1.0 / half_w);
        g.mul(s + "bn2", s + "bn", s + "bn");
        g.scale(s + "an", a, 1.0 / half_h);
        g.mul(s + "an2", s + "an", s + "an");
        g.add(s + "q", s + "bn2", s + "an2");
        std::string open = g.remap(s + "passage", s + "q", 0.0, 1.0, 0.5 * half_w, 0.0);
        // Its floor: flat, 0.6 of the half height under the center; a chamber's lower, at 0.35 of its height.
        std::string floor_at = g.constant(s + "floor_at", 0.6 * half_h);
        if (chambers > 0.0) {
            // Chambers on the passages: where a noise is high and near the course, a dome whose half height grows as
            // the square root of the way in, up to half of chamber_height (rc = chamber_height / 8).
            const double c0 = 0.6 - 0.9 * chambers;
            const double rc_max = chamber_tall / 8.0;
            g.fbm(s + "room_n", at, times(w.first, 0.5), 2);
            g.remap(s + "room", s + "room_n", c0, c0 + 1.0, 0.0, 0.5 * L / 1.2);
            g.remap(s + "near", b, 0.0, 1.0, 2.0 * half_w, 2.0 * half_w - 1.0);
            g.min(s + "rc_raw", s + "room", s + "near");
            const std::string rc = g.clamp(s + "rc", s + "rc_raw", -60.0, rc_max);
            g.mul(s + "a2", a, a);
            g.scale(s + "dome", s + "a2", -1.0 / (2.0 * chamber_tall));
            g.add(s + "chamber", rc, s + "dome");
            open = g.max(s + "open", open, s + "chamber");
            floor_at = g.ramp(s + "rc01", rc, 0.0, rc_max, 0.6 * half_h, 0.35 * chamber_tall);
        }
        g.add(s + "floor", floor_at, g.scale(s + "a_down", a, -1.0));
        open = g.min(s + "floored", open, s + "floor");
        if (rough > 0.0) {
            g.fbm(s + "rough", "q", {{"m", 9.0}}, 2, 0.5, rough);
            open = g.add(s + "rough_walls", open, s + "rough");
        }
        // A roof thinner than `roof` opens: max(0, roof - depth) more, so rock thinner than that between the passage
        // and the sky is air (a skylight, a mouth's lip) instead of a shell.
        g.remap(s + "thin_raw", near_depth, 0.0, 1.0, roof, roof - 1.0);
        g.max(s + "thin", s + "thin_raw", g.constant(s + "zero", 0.0));
        open = g.add(s + "opened", open, s + "thin");
        g.clamp(s + "tight", open, -8.0, 8.0);
        return g.min(s + "cave", s + "tight", s + "gate");
    };
    return out;
}

Result<Lowered> lower_feature(Builder& g, const Ctx& ctx, const FeatureSpec& f, const std::string& s,
                              const std::string& h, const FragmentInputs& climate) {
    const json& params = f.params;
    if (f.kind == "space:continents@1") {
        VEACH_TRY(cw, horizontal(ctx, params, "continent_wavelength", {{"planet_m", 3000000}}));
        VEACH_TRY(mw, horizontal(ctx, params, "mountain_wavelength", {{"planet_m", 600000}}));
        VEACH_TRY(amplitude, height(ctx, params, "amplitude", {{"relief", 1.0}}));
        // Fixed ids: the planetary band of the legacy graph (space:terrain.rocky), bit for bit.
        g.fbm("continents", cw->second, cw->first, 6);
        g.fbm("mountains", mw->second, mw->first, 5);
        g.node("ridges", "veach:ridge@1", {{"x", "mountains"}}, {{"offset", 1.0}});
        g.remap("peaks", "ridges", 0.0, 1.0, 0.35, 1.0);
        g.remap("land", "continents", -1.0, 1.0, 0.0, 0.6);
        g.remap("mask_raw", "continents", 0.05, 0.3, 0.0, 1.0);
        g.clamp("mask", "mask_raw", 0.0, 1.0);
        g.blend("height", "land", "peaks", "mask");
        const std::string raise = g.scale("raise", "height", *amplitude);
        return Lowered{h.empty() ? raise : g.add(s + "sum", h, raise), raise, {}};
    }
    if (f.kind == "space:basins@1") {
        VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"planet_m", 800000}}));
        VEACH_TRY(octaves, number(ctx, params, "octaves", 6, 1, 12));
        VEACH_TRY(amplitude, height(ctx, params, "amplitude", {{"relief", 1.0}}));
        g.fbm("basins", w->second, w->first, *octaves);
        const std::string raise = g.remap("basins_height", "basins", -1.0, 1.0, 0.0, *amplitude);
        return Lowered{h.empty() ? raise : g.add(s + "sum", h, raise), raise, {}};
    }
    if (f.kind == "space:detail@1") {
        VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"m", 300}}));
        VEACH_TRY(octaves, number(ctx, params, "octaves", 8, 1, 16));
        VEACH_TRY(amplitude, height(ctx, params, "amplitude", {{"m", 30}}));
        VEACH_TRY(shore, height(ctx, params, "shore", {{"m", 0.0}}));
        VEACH_TRY(shore_keep, number(ctx, params, "shore_keep", 0.1, 0.0, 1.0));
        g.fbm("detail", w->second, w->first, *octaves, 0.5, *amplitude);
        std::string down = g.scale(s + "neg", "detail", -1.0);
        if (*shore > 0.0 && ctx.has_sea && !h.empty()) {
            // Calm near the sea (ADR 0151): the band grows from shore_keep at the sea level to its whole strength
            // `shore` meters above or below it, and never moves ground across the waterline: on land it lowers the
            // ground by at most half its height over the sea, under the sea it raises it by at most half its depth.
            // On a flat coast hummocks a few meters high had risen as sandbars and islets and sunk as puddles; the
            // shoreline is now the smooth contour of the ground under the band. The bounds on the other side (raising
            // land, deepening the sea) are 2.5 times the height, not none: a steeper bound's interval kept deep boxes
            // from proving solid, and it only keeps hummocks low right at the shore.
            const std::string a = g.add(s + "shore_a", h, g.constant(s + "shore_sea", -ctx.sea_m));
            g.abs(s + "shore_abs", a);
            const std::string fade = g.ramp(s + "shore_fade", s + "shore_abs", 0.0, *shore, *shore_keep, 1.0);
            const std::string faded = g.mul(s + "shore_faded", down, fade);
            g.scale(s + "shore_half", a, -0.5);
            g.min(s + "shore_under", a, g.constant(s + "shore_zero", 0.0));
            g.max(s + "shore_over", a, s + "shore_zero");
            const std::string lo =
                g.add(s + "shore_lo", s + "shore_half", g.scale(s + "shore_under3", s + "shore_under", 3.0));
            const std::string hi =
                g.add(s + "shore_hi", s + "shore_half", g.scale(s + "shore_over3", s + "shore_over", 3.0));
            down = g.min(s + "shore_kept", g.max(s + "shore_above", faded, lo), hi);
        }
        return Lowered{h.empty() ? down : g.add(s + "sum", h, down), down, {}};
    }
    const std::string base = h.empty() ? g.constant(s + "zero", 0.0) : h;
    if (f.kind == "space:volcanoes@1" || f.kind == "space:craters@1") {
        const bool volcano = f.kind == "space:volcanoes@1";
        VEACH_TRY(cell,
                  horizontal(ctx, params, "cell", volcano ? json{{"planet_m", 300000}} : json{{"planet_m", 120000}}));
        VEACH_TRY(chance, number(ctx, params, "chance", volcano ? 0.12 : 0.5, 0.0, 1.0));
        VEACH_TRY(radius, range(ctx, params, "radius", volcano ? std::array{0.12, 0.3} : std::array{0.08, 0.4}));
        if (!((*radius)[0] > 0.0 && (*radius)[0] <= (*radius)[1] && (*radius)[1] <= 0.5)) {
            return invalid(ctx, "'radius' must be [lo, hi] with 0 < lo <= hi <= 0.5 (fractions of the cell)");
        }
        const std::string v = g.node(s + "spots", "veach:spots@1", {{"p", cell->second}},
                                     {{"cell", cell->first}, {"chance", *chance}, {"radius", *radius}});
        std::string delta;
        if (volcano) {
            VEACH_TRY(top, height(ctx, params, "height", {{"relief", 0.45}}));
            VEACH_TRY(caldera, number(ctx, params, "caldera", 0.2, 0.02, 0.6));
            VEACH_TRY(pit_depth, number(ctx, params, "caldera_depth", 0.3, 0.0, 1.0));
            VEACH_TRY(variation, number(ctx, params, "variation", 0.4, 0.0, 0.9));
            // Concave flanks up to the rim at 1 - caldera, a steep-walled pit inside it.
            const double rim = 1.0 - *caldera;
            g.clamp(s + "rise", g.remap(s + "rise_raw", v, 0.0, rim, 0.0, 1.0), 0.0, 1.0);
            g.mul(s + "flank", s + "rise", s + "rise");
            g.window(s + "pit", v,
                     TerrainWindow{static_cast<float>(rim), static_cast<float>(1.0 - 0.55 * *caldera), big, big});
            g.add(s + "shape", s + "flank", g.scale(s + "pit_down", s + "pit", -*pit_depth));
            // Neighbors differ in height: a noise at about the cells' size.
            json wavelength = cell->first;
            for (auto& [unit, value] : wavelength.items()) {
                value = value.get<double>() * 0.8;
            }
            g.fbm(s + "size_noise", cell->second, wavelength, 2);
            g.remap(s + "size", s + "size_noise", -1.0, 1.0, 1.0 - *variation, 1.0 + 0.5 * *variation);
            g.mul(s + "sized", s + "shape", s + "size");
            delta = g.scale(s + "lift", s + "sized", *top);
        } else {
            VEACH_TRY(depth, height(ctx, params, "depth", {{"relief", 0.08}}));
            VEACH_TRY(rim, number(ctx, params, "rim", 0.35, 0.0, 2.0));
            g.window(s + "bowl", v, TerrainWindow{0.25f, 0.75f, big, big});
            g.window(s + "rim", v, TerrainWindow{0.0f, 0.2f, 0.2f, 0.35f});
            g.add(s + "shape", g.scale(s + "rim_up", s + "rim", *rim), g.scale(s + "bowl_down", s + "bowl", -1.0));
            delta = g.scale(s + "lift", s + "shape", *depth);
        }
        return Lowered{g.add(s + "sum", base, delta), delta, {}};
    }
    if (f.kind == "space:canyons@1") {
        const std::string profile = params.value("profile", "canyon");
        if (profile != "canyon" && profile != "valley") {
            return invalid(ctx, std::format("'profile' is '{}'", profile),
                           "\"canyon\" (terraced walls, a flat floor) or \"valley\" (a smooth river valley)");
        }
        VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"planet_m", 400000}}));
        VEACH_TRY(octaves, number(ctx, params, "octaves", 3, 1, 8));
        VEACH_TRY(width, number(ctx, params, "width", 0.06, 0.005, 0.5));
        VEACH_TRY(depth, height(ctx, params, "depth", {{"relief", 0.18}}));
        VEACH_TRY(steps, number(ctx, params, "steps", 4, 1, 16));
        VEACH_TRY(sharpness, number(ctx, params, "sharpness", 5, 1, 32));
        // The channel follows the noise's zero line: 1 where |n| is below 0.4 of the width, 0 beyond the width. (A
        // window over the noise itself, not its square: the bounds stay tight enough for terrain to skip chunks.)
        g.fbm(s + "course", w->second, w->first, *octaves);
        const auto half = static_cast<float>(*width);
        g.window(s + "channel", s + "course", TerrainWindow{-half, -0.4f * half, 0.4f * half, half});
        std::string cut = s + "channel";
        if (profile == "canyon") {
            cut = g.node(s + "walls", "veach:terrace@1", {{"x", cut}}, {{"steps", *steps}, {"sharpness", *sharpness}});
        }
        const std::string delta = g.scale(s + "cut", cut, -*depth);
        return Lowered{g.add(s + "sum", base, delta), delta, {}};
    }
    if (f.kind == "space:canyons@2") {
        return lower_canyon(g, ctx, params, s, base);
    }
    if (f.kind == "space:canyons@3") {
        return lower_canyon3(g, ctx, params, s, base);
    }
    if (f.kind == "space:canyons@4") {
        return lower_canyon3(g, ctx, params, s, base, true);
    }
    if (f.kind == "space:ranges@1") {
        return lower_ranges(g, ctx, params, s, base);
    }
    if (f.kind == "space:ranges@2") {
        return lower_ranges2(g, ctx, params, s, base);
    }
    if (f.kind == "space:rifts@1") {
        return lower_rifts(g, ctx, params, s, base);
    }
    if (f.kind == "space:escarpments@1") {
        return lower_escarpments(g, ctx, params, s, base);
    }
    if (f.kind == "space:caves@2") {
        return lower_caves(g, ctx, params, s);
    }
    if (f.kind == "space:caves@3") {
        return lower_caves3(ctx, params, s);
    }
    if (f.kind == "space:mesas@1") {
        VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"planet_m", 150000}}));
        VEACH_TRY(octaves, number(ctx, params, "octaves", 3, 1, 8));
        VEACH_TRY(threshold, number(ctx, params, "threshold", 0.35, -1.0, 1.0));
        VEACH_TRY(top, height(ctx, params, "height", {{"relief", 0.12}}));
        VEACH_TRY(steps, number(ctx, params, "steps", 2, 1, 16));
        VEACH_TRY(sharpness, number(ctx, params, "sharpness", 6, 1, 32));
        g.fbm(s + "noise", w->second, w->first, *octaves);
        g.clamp(s + "rise", g.remap(s + "rise_raw", s + "noise", *threshold, *threshold + 0.12, 0.0, 1.0), 0.0, 1.0);
        g.node(s + "steps", "veach:terrace@1", {{"x", s + "rise"}}, {{"steps", *steps}, {"sharpness", *sharpness}});
        const std::string delta = g.scale(s + "lift", s + "steps", *top);
        return Lowered{g.add(s + "sum", base, delta), delta, {}};
    }
    if (f.kind == "space:dunes@1") {
        VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"m", 180}}));
        VEACH_TRY(octaves, number(ctx, params, "octaves", 2, 1, 6));
        VEACH_TRY(top, height(ctx, params, "height", {{"m", 12}}));
        g.fbm(s + "noise", w->second, w->first, *octaves);
        g.node(s + "crests", "veach:ridge@1", {{"x", s + "noise"}}, {{"offset", 1.0}});
        const std::string delta = g.remap(s + "lift", s + "crests", 0.0, 1.0, -0.5 * *top, 0.5 * *top);
        return Lowered{g.add(s + "sum", base, delta), delta, {}};
    }
    if (f.kind == "space:flats@1") {
        // A level may also be an altitude, {"altitude": f}: f × relief above the sea level (ADR 0115), so beaches
        // and frozen seas follow each body's sea.
        const bool at_altitude = params.contains("level") && params["level"].is_object() &&
                                 params["level"].size() == 1 && params["level"].contains("altitude") &&
                                 params["level"]["altitude"].is_number();
        VEACH_TRY(level, at_altitude
                             ? Result<double>(ctx.sea_m + params["level"]["altitude"].get<double>() * ctx.relief)
                             : height(ctx, params, "level", {{"relief", 0.0}}));
        VEACH_TRY(strength, number(ctx, params, "strength", 0.7, 0.0, 1.0));
        VEACH_TRY(reach, height(ctx, params, "reach", {{"relief", 0.1}}));
        // strength × (level - height), toward the level, by at most `reach` (which keeps the range, and so the
        // terrain's bounds, small).
        g.add(s + "gap", g.constant(s + "level", *level), g.scale(s + "below", base, -1.0));
        g.scale(s + "pull_raw", s + "gap", *strength);
        const std::string delta = g.clamp(s + "pull", s + "pull_raw", -std::fabs(*reach), std::fabs(*reach));
        return Lowered{g.add(s + "sum", base, delta), delta, {}};
    }
    if (f.kind == "space:shore@1") {
        // A step through the waterline (ADR 0151): rise × (2 smoothstep(-band, band, height - sea) - 1), so the ground
        // climbs out of the sea over a beach and drops to a shelf under it, the waterline itself left where it was.
        VEACH_TRY(rise, height(ctx, params, "rise", {{"m", 4.0}}));
        VEACH_TRY(band, height(ctx, params, "band", {{"m", 0.6}}));
        if (!(*band > 0.0)) {
            return invalid(ctx, "'band' must be above 0", "the height above and below the sea level the step spans");
        }
        const std::string a = g.add(s + "a", base, g.constant(s + "sea", -ctx.sea_m));
        g.window(s + "step", a, TerrainWindow{static_cast<float>(-*band), static_cast<float>(*band), big, big});
        const std::string delta = g.remap(s + "lift", s + "step", 0.0, 1.0, -*rise, *rise);
        return Lowered{g.add(s + "sum", base, delta), delta, {}};
    }
    if (f.kind == "space:caves@1") {
        VEACH_TRY(w, horizontal(ctx, params, "wavelength", {{"m", 80}}));
        VEACH_TRY(octaves, number(ctx, params, "octaves", 2, 1, 6));
        VEACH_TRY(width, number(ctx, params, "width", 0.12, 0.01, 0.5));
        VEACH_TRY(size, height(ctx, params, "size", {{"m", 5}}));
        // Tubes where two noises are both near zero.
        json w2 = w->first;
        for (auto& [unit, value] : w2.items()) {
            value = value.get<double>() * 0.9;
        }
        g.fbm(s + "a", w->second, w->first, *octaves);
        g.fbm(s + "b", w->second, w2, *octaves);
        g.node(s + "a2", "veach:ridge@1", {{"x", s + "a"}}, {{"offset", 0.0}});
        g.node(s + "b2", "veach:ridge@1", {{"x", s + "b"}}, {{"offset", 0.0}});
        g.add(s + "ab", s + "a2", s + "b2");
        g.remap(s + "open", s + "ab", 0.0, *width * *width, *size, 0.0);
        return Lowered{{}, {}, g.clamp(s + "tube", s + "open", -*size, *size), -*size};
    }
    if (f.kind == "space:graph@1") {
        if (!params.contains("nodes") || !params["nodes"].is_array() || !params.contains("output") ||
            !params["output"].is_string()) {
            return invalid(
                ctx, "a graph feature needs \"nodes\" (field-graph nodes) and \"output\" (a node id)",
                "inputs it may read: p (planet meters), q (meters), ps and qs (the same on the body's sphere: a "
                "heightfield), height; in a biome also temperature, moisture and altitude");
        }
        std::set<std::string, std::less<>> local;
        for (const json& n : params["nodes"]) {
            if (!n.is_object() || !n.contains("id") || !n["id"].is_string()) {
                return invalid(ctx, "every node of a graph feature needs a string \"id\"");
            }
            local.insert(n["id"].get<std::string>());
        }
        const auto map = [&](const std::string& ref) -> Result<std::string> {
            if (local.contains(ref)) {
                return s + ref;
            }
            if (ref == "p" || ref == "q" || ref == "ps" || ref == "qs") {
                return ref;
            }
            const std::string* from = ref == "height"        ? &base
                                      : ref == "temperature" ? &climate.temperature
                                      : ref == "moisture"    ? &climate.moisture
                                      : ref == "altitude"    ? &climate.altitude
                                                             : nullptr;
            if (from == nullptr || from->empty()) {
                return invalid(
                    ctx, std::format("a node reads '{}', which is not one of its nodes or inputs", ref),
                    "inputs: p, q, ps, qs, height; temperature, moisture and altitude only in a biome's features");
            }
            return *from;
        };
        for (json n : params["nodes"]) {
            n["id"] = s + n["id"].get<std::string>();
            if (n.contains("inputs") && n["inputs"].is_object()) {
                for (auto& [port, ref] : n["inputs"].items()) {
                    if (!ref.is_string()) {
                        continue;  // procgen reports it
                    }
                    VEACH_TRY(mapped, map(ref.get<std::string>()));
                    ref = *mapped;
                }
            }
            g.nodes.push_back(std::move(n));
        }
        VEACH_TRY(out, map(params["output"].get<std::string>()));
        return Lowered{*out, g.add(s + "delta", *out, g.scale(s + "delta_neg", base, -1.0)), {}};
    }
    return make_error(ErrorCode::biome_unknown, std::format("{}: unknown feature kind '{}'", ctx.where, f.kind));
}

#undef VEACH_TRY

/// Replaces {"hook": "name"} anywhere in `v` with the hook's output.
Result<> substitute(json& v, const std::map<std::string, double>& outputs, const std::string& where) {
    if (v.is_object()) {
        if (v.size() == 1 && v.contains("hook") && v["hook"].is_string()) {
            const auto it = outputs.find(v["hook"].get<std::string>());
            if (it == outputs.end()) {
                return make_error(ErrorCode::biome_invalid,
                                  std::format("{}: reads hook output '{}', which the biome does not declare", where,
                                              v["hook"].get<std::string>()),
                                  "declare it in the biome's \"hook_outputs\" with a default");
            }
            v = it->second;
            return {};
        }
        for (auto& [key, child] : v.items()) {
            if (auto ok = substitute(child, outputs, where); !ok) {
                return ok;
            }
        }
    } else if (v.is_array()) {
        for (json& child : v) {
            if (auto ok = substitute(child, outputs, where); !ok) {
                return ok;
            }
        }
    }
    return {};
}

/// Runs a biome's hook once for the body: its outputs (defaults passed in as ctx.params under the same names).
Result<std::map<std::string, double>> run_hook(const BiomeSpec& biome, const std::string& source,
                                               const StarSystem& system, const RealizedBody& body) {
    procgen::Sandbox sandbox;
    auto hook = sandbox.load(source, biome.hook);
    if (!hook) {
        return std::unexpected(hook.error());
    }
    const double s_p = system.scale.s_p;
    const auto* record = detail::air_of(system, body);
    const auto* physics = detail::physics_of(system, body);
    const bool air = record != nullptr && record->present();
    const bool habitable = physics != nullptr && physics->potentially_habitable;
    std::vector<std::string> names;
    std::vector<procgen::HookParam> params{
        {"radius_m", body.radius / s_p},
        {"gravity", body.surface_gravity},
        {"temperature_k", detail::mean_temperature_k(system, body)},
        {"relief_m", body.relief_physical},
        {"habitable", habitable ? 1.0 : 0.0},
        {"moon", body.parent != 0 ? 1.0 : 0.0},
        {"atmosphere", air ? 1.0 : 0.0},
    };
    for (const auto& [name, value] : biome.hook_outputs) {
        params.push_back({name, value});
    }
    std::vector<std::array<std::byte, 8>> bytes(biome.hook_outputs.size());
    std::vector<procgen::HookOutput> outputs;
    std::size_t i = 0;
    for (const auto& [name, value] : biome.hook_outputs) {
        const double d = value;
        bytes[i] = std::bit_cast<std::array<std::byte, 8>>(d);
        outputs.push_back({name, bytes[i]});
        ++i;
    }
    // The outputs start as zeroed buffers; a hook writes each with buffer.writef64(outputs.<name>, 0, value).
    auto ran =
        sandbox.run(*hook, {.seed = hash(body.terrain_seed, hash_id(biome.id)), .params = params, .outputs = outputs});
    if (!ran) {
        return std::unexpected(
            Error{ran.error().code,
                  std::format("{} ({}): hook {}: {}", biome.source, biome.id, biome.hook, ran.error().message),
                  ran.error().hint});
    }
    std::map<std::string, double> out;
    i = 0;
    for (const auto& [name, value] : biome.hook_outputs) {
        out[name] = std::bit_cast<double>(bytes[i]);
        ++i;
    }
    return out;
}

TerrainWindow intersect(const TerrainWindow& a, const TerrainWindow& b) {
    return {std::max(a.lo0, b.lo0), std::max(a.lo1, b.lo1), std::min(a.hi0, b.hi0), std::min(a.hi1, b.hi1)};
}

TerrainWindow scaled(const TerrainWindow& w, float k) {
    const auto s = [k](float v) {
        return v == big || v == -big ? v : v * k;
    };
    return {s(w.lo0), s(w.lo1), s(w.hi0), s(w.hi1)};
}

TerrainWindow offset(const TerrainWindow& w, float d) {
    const auto o = [d](float v) {
        return v == big || v == -big ? v : v + d;
    };
    return {o(w.lo0), o(w.lo1), o(w.hi0), o(w.hi1)};
}

/// The level under which `cover` of the sphere's area lies: the planet features' height `base` evaluated at the
/// centers of 32 × 32 equal-angle cells per cube face, each weighted by its solid angle (canonical: + - * / and a
/// sort with the cell index breaking ties).
double sea_level_for_cover(const procgen::FieldProgram& base, double radius, double cover) {
    const std::vector<math::dvec3> directions = water::ocean_mask_directions(32);
    const procgen::Lattice lattice{.spacing_m = 0.5, .origin_m = {0.0, 0.0, 0.0}};
    std::vector<procgen::LatticePoint> points;
    std::vector<double> weights;
    points.reserve(directions.size());
    weights.reserve(directions.size());
    double total = 0.0;
    for (const math::dvec3& d : directions) {
        const math::dvec3 p = d * radius;
        points.push_back({static_cast<std::int64_t>(std::floor(p.x / 0.5 + 0.5)),
                          static_cast<std::int64_t>(std::floor(p.y / 0.5 + 0.5)),
                          static_cast<std::int64_t>(std::floor(p.z / 0.5 + 0.5))});
        // dΩ = (1 + u²)(1 + v²) / (1 + u² + v²)^(3/2) dα dβ for the face's u = tan α, v = tan β; on the unit
        // sphere (1 + u² + v²)^(-1/2) is the major component.
        const double ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
        const double major = std::max({ax, ay, az});
        const double u = (ax == major ? ay : ax) / major;
        const double v = (az == major ? ay : az) / major;
        const double w = (1.0 + u * u) * (1.0 + v * v) * major * major * major;
        weights.push_back(w);
        total += w;
    }
    std::vector<float> heights(points.size());
    procgen::evaluate(base, lattice, points, heights);
    std::vector<std::uint32_t> order(points.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = static_cast<std::uint32_t>(i);
    }
    std::ranges::sort(order, [&](std::uint32_t x, std::uint32_t y) {
        return heights[x] != heights[y] ? heights[x] < heights[y] : x < y;
    });
    const double target = cover * total;
    double below = 0.0;
    for (const std::uint32_t i : order) {
        below += weights[i];
        if (below >= target) {
            return heights[i];
        }
    }
    return heights[order.back()];
}

}  // namespace

std::span<const FeatureKindInfo> feature_kinds() {
    return kinds;
}

struct PlanetTerrain::Impl {
    struct Query {
        procgen::FieldProgram program;
        std::vector<std::string> names;  ///< its outputs, sorted
    };
    std::vector<Query> queries;
    std::shared_ptr<const procgen::FieldProgram> climate;  ///< outputs: moisture, temperature
    std::vector<std::string> biome_ids;                    ///< in blend order
    std::vector<bool> masked;                              ///< whether each has an envelope
    struct Feature {
        std::string name;
        int biome = -1;  ///< index in biome_ids, -1 planet-wide
    };
    std::vector<Feature> features;
    bool caves = false;
    bool open_caves = false;  ///< a cave that follows the ground (space:caves@3): the query has "cave_open"
    double relief = 1.0;
    std::map<std::string, math::vec3, std::less<>> palette;
    std::string body_name;
    double mean_c = 0.0;
    double radius = 0.0;
    double sea_m = 0.0;  ///< altitude 0 (the surface rules see meters above the radius)
    /// The colored beds of the first eroded region whose strata have colors (ADR 0122): the surface paints them.
    struct Strata {
        detail::Beds beds;
        std::uint64_t seed = 0;  ///< the beds node's: each bed's cliff share
        detail::StrataColors colors;
        math::dvec3 center{0.0};  ///< the region's center direction
        double size_m = 0.0;
    };
    std::optional<Strata> strata;
    /// The regions with rivers and lakes (ADR 0151): their maps' water and flow channels.
    struct Water {
        std::shared_ptr<const procgen::FieldMap> map;
        std::size_t water = 0, flow_e = 0, flow_n = 0, bank = 0, level = 0, weight = 0;
    };
    std::vector<Water> water;
};

namespace {

/// Which terrain build_terrain makes (ADR 0118).
struct ErosionPass {
    bool input = false;                                          ///< every region's input params, everywhere
    const std::vector<detail::ErodedRegion>* regions = nullptr;  ///< the final terrain over these regions
};

Result<std::shared_ptr<const PlanetTerrain>> build_terrain(const StarSystem& system, const RealizedBody& body,
                                                           const BiomeCatalog& catalog, const TerrainOptions& options,
                                                           const PlanetTypeSpec* type, const ErosionPass& erosion);

}  // namespace

Result<std::shared_ptr<const PlanetTerrain>> planet_terrain(const StarSystem& system, const RealizedBody& body,
                                                            const BiomeCatalog& catalog,
                                                            const TerrainOptions& options) {
    if (!body.solid) {
        return make_error(ErrorCode::biome_invalid, std::format("{} has no surface", body.name),
                          "only rocky and icy bodies have terrain");
    }
    const PlanetTypeSpec* type = nullptr;
    if (!options.planet_type.empty()) {
        type = catalog.planet_type(options.planet_type);
        if (type == nullptr) {
            std::vector<std::string> ids;
            for (const auto& [id, t] : catalog.planet_types()) {
                ids.push_back(id);
            }
            return make_error(
                ErrorCode::biome_unknown,
                std::format("no planet type '{}'{}", options.planet_type, detail::suggestion(options.planet_type, ids)),
                "leave planet_type empty to pick by the types' 'when', or name one the catalog has");
        }
    } else {
        auto selected = catalog.select(system, body);
        if (!selected) {
            return std::unexpected(selected.error());
        }
        type = *selected;
    }
    // Erosion (ADR 0118): the terrain with each region's input params, the regions eroded from it, then the terrain
    // reading their maps.
    bool erodes = false;
    for (const ErosionRegionSpec& r : type->erosion) {
        erodes = erodes || detail::region_enabled(*type, r, options);
    }
    if (!erodes) {
        return build_terrain(system, body, catalog, options, type, {});
    }
    auto input = build_terrain(system, body, catalog, options, type, {.input = true});
    if (!input) {
        return std::unexpected(input.error());
    }
    auto regions = detail::erode_regions(system, body, *type, **input, options);
    if (!regions) {
        return std::unexpected(regions.error());
    }
    return build_terrain(system, body, catalog, options, type, {.regions = &*regions});
}

namespace {

/// The planet type's terrain: its features and biomes lowered into one graph, compiled for the body. `erosion`
/// selects the pass (ADR 0118): plain (no regions), the input (each region's input params everywhere) or the final
/// (the regions' maps: their params inside, the eroded change added).
Result<std::shared_ptr<const PlanetTerrain>> build_terrain(const StarSystem& system, const RealizedBody& body,
                                                           const BiomeCatalog& catalog, const TerrainOptions& options,
                                                           const PlanetTypeSpec* type, const ErosionPass& erosion) {
    auto out = std::make_shared<PlanetTerrain>();
    auto impl = std::make_shared<PlanetTerrain::Impl>();
    out->type_ = *type;
    const double relief = std::max(body.relief, 1.0);
    impl->relief = relief;
    impl->body_name = body.name;
    impl->radius = body.radius;
    Ctx ctx{.relief = relief,
            .relief_scale = body.relief_physical > 0.0 ? body.relief / body.relief_physical : 1.0,
            .planet_m = system.scale.s_p,
            .where = {}};

    // The biomes in blend order: priority, then id.
    std::vector<const BiomeSpec*> biomes;
    for (const std::string& id : type->biomes) {
        if (!options.disabled_biomes.contains(id)) {
            biomes.push_back(catalog.biome(id));
        }
    }
    std::stable_sort(biomes.begin(), biomes.end(), [](const BiomeSpec* a, const BiomeSpec* b) {
        return a->envelope.priority != b->envelope.priority ? a->envelope.priority < b->envelope.priority
                                                            : a->id < b->id;
    });

    // Hooks, then their outputs into the features' parameters.
    std::vector<std::vector<FeatureSpec>> biome_features;
    for (const BiomeSpec* b : biomes) {
        std::map<std::string, double> hook_values = b->hook_outputs;
        if (!b->hook.empty()) {
            const std::string* source = catalog.hook_source(*b);
            if (source == nullptr) {
                return make_error(ErrorCode::biome_invalid, std::format("{}: hook {} was not read", b->id, b->hook));
            }
            auto ran = run_hook(*b, *source, system, body);
            if (!ran) {
                return std::unexpected(ran.error());
            }
            hook_values = std::move(*ran);
        }
        std::vector<FeatureSpec> features;
        for (FeatureSpec f : b->features) {
            if (!f.enabled || options.disabled_features.contains(b->id + "/" + f.id)) {
                continue;
            }
            if (auto ok =
                    substitute(f.params, hook_values, std::format("{} ({}) feature '{}'", b->source, b->id, f.id));
                !ok) {
                return std::unexpected(ok.error());
            }
            features.push_back(std::move(f));
        }
        biome_features.push_back(std::move(features));
    }

    Builder g;
    g.lat = g.node("climate/lat", "veach:axis@1", {{"p", "p"}}, {{"axis", "y"}});

    // Erosion regions (ADR 0118): the features whose params a region overrides, and each region's map nodes.
    struct Override {
        const ErosionRegionSpec* spec = nullptr;
        json params;
        std::string kind;    ///< the feature kind the params are for (empty: any)
        std::string weight;  ///< the region's weight node (final pass)
    };
    std::map<std::string, Override, std::less<>> overrides;
    const std::vector<detail::ErodedRegion> no_regions;
    const std::vector<detail::ErodedRegion>& regions = erosion.regions != nullptr ? *erosion.regions : no_regions;
    const auto map_node = [&](const detail::ErodedRegion& r, std::string_view channel) {
        const std::string id = std::format("erosion/{}/{}", r.spec->id, channel);
        if (std::none_of(g.nodes.begin(), g.nodes.end(), [&](const json& n) { return n["id"] == id; })) {
            g.node(id, "veach:map@1", {{"p", "ps"}}, {{"map", r.map_name}, {"channel", channel}});
        }
        return id;
    };
    if (erosion.input || erosion.regions != nullptr) {
        for (const ErosionRegionSpec& spec : type->erosion) {
            const auto r = std::find_if(regions.begin(), regions.end(),
                                        [&](const detail::ErodedRegion& e) { return e.spec == &spec; });
            if (!erosion.input && r == regions.end()) {
                continue;  // switched off
            }
            if (erosion.input && !detail::region_enabled(*type, spec, options)) {
                continue;
            }
            for (const auto& [feature, params] : spec.input) {
                if (overrides.contains(feature)) {
                    return make_error(
                        ErrorCode::biome_invalid,
                        std::format("{} ({}): erosion regions '{}' and '{}' both set input params of {}", type->source,
                                    type->id, overrides[feature].spec->id, spec.id, feature),
                        "one region per feature: give each region its own feature");
                }
                overrides[feature] = Override{&spec, params.at("params"), params.value("kind", ""),
                                              r != regions.end() ? map_node(*r, "weight") : ""};
            }
        }
    }
    // Lowers a feature; one a region overrides is lowered with the region's params too (under "<scope>in/", the ids
    // the input pass used) and blended by the region's weight: w in + (1 - w) own, so inside the region the own
    // lowering multiplies a 0 and drops out of every chunk program (ADR 0114 decision 6).
    std::set<std::string, std::less<>> excluded;  // the input pass: features left out of the erosion's ground
    if (erosion.input) {
        for (const ErosionRegionSpec& spec : type->erosion) {
            if (detail::region_enabled(*type, spec, options)) {
                excluded.insert(spec.exclude.begin(), spec.exclude.end());
            }
        }
    }
    const auto lower = [&](const FeatureSpec& f, const std::string& name, const std::string& scope,
                           const std::string& before, const FragmentInputs& inputs) -> Result<Lowered> {
        if (excluded.contains(name)) {
            return Lowered{
                before.empty() ? g.constant(scope + "zero", 0.0) : before, g.constant(scope + "none", 0.0), {}, 0.0};
        }
        auto it = overrides.find(name);
        if (it != overrides.end() && !it->second.kind.empty() && it->second.kind != f.kind) {
            it = overrides.end();  // a project changed the feature's kind: the region erodes it as it is
        }
        if (it == overrides.end()) {
            // Fine detail a region left out of its erosion's ground comes back over the eroded ground, at `keep` of
            // its strength inside the region (canyon country's slickrock is not lumpy).
            for (const detail::ErodedRegion& r : regions) {
                if (std::find(r.spec->exclude.begin(), r.spec->exclude.end(), name) == r.spec->exclude.end()) {
                    continue;
                }
                auto own = lower_feature(g, ctx, f, scope, before, inputs);
                if (!own || own->is_cave()) {
                    return own;
                }
                const double keep = std::clamp(r.spec->detail.value("keep", 0.3), 0.0, 1.0);
                std::string fade = g.remap(scope + "erosion_fade", map_node(r, "weight"), 0.0, 1.0, 1.0, keep);
                if (r.map->find("calm") >= 0) {
                    // Rivers and lakes (ADR 0151): none of it at the water, so it never pokes through or dams it.
                    fade = g.mul(scope + "erosion_calm", fade, map_node(r, "calm"));
                }
                const std::string delta = g.mul(scope + "erosion_kept", own->delta, fade);
                return Lowered{g.add(scope + "erosion_sum", before, delta), delta, {}, 0.0};
            }
            return lower_feature(g, ctx, f, scope, before, inputs);
        }
        if (detail::fixed_ids(f.kind)) {
            return invalid(ctx, std::format("erosion region '{}' sets input params of {}", it->second.spec->id, name),
                           "the planetary band (continents, basins, detail) cannot be overridden; erode its result");
        }
        FeatureSpec in = f;
        in.params.merge_patch(it->second.params);
        const std::size_t first = g.nodes.size();
        auto mine = lower_feature(g, ctx, in, scope + "in/", before, inputs);
        // The same noise as the feature's own lowering (its ids without "in/"): the region's canyon follows the
        // course the canyon has outside it, and the two blend over the border band without a second network.
        const std::string prefix = scope + "in/";
        for (std::size_t k = first; k < g.nodes.size(); ++k) {
            const std::string id = g.nodes[k]["id"].get<std::string>();
            if (id.starts_with(prefix)) {
                g.nodes[k]["seed"] = scope + id.substr(prefix.size());
            }
        }
        if (!mine || erosion.input) {
            return mine;
        }
        if (mine->is_cave()) {
            return invalid(ctx,
                           std::format("erosion region '{}' sets input params of a cave feature", it->second.spec->id),
                           "erosion reshapes the ground; caves are carved after it");
        }
        auto own = lower_feature(g, ctx, f, scope, before, inputs);
        if (!own) {
            return own;
        }
        const std::string& w = it->second.weight;
        const std::string keep = g.remap(scope + "erosion_keep", w, 0.0, 1.0, 1.0, 0.0);
        g.mul(scope + "erosion_own", own->delta, keep);
        g.mul(scope + "erosion_in", mine->delta, w);
        const std::string delta = g.add(scope + "erosion_delta", scope + "erosion_own", scope + "erosion_in");
        return Lowered{g.add(scope + "erosion_sum", before, delta), delta, {}, 0.0};
    };
    json query_outputs = json::object();
    std::string h;  // the height so far (empty: 0)
    std::vector<std::string> caves;
    // Caves that follow the ground (space:caves@3): built from the depth below the final height, after it.
    struct DeferredCave {
        std::function<std::string(Builder&, const std::string&)> make;
        std::string mask;  ///< its biome's (empty: everywhere)
        double closed = 0.0;
        std::string scope;
        std::string query;  ///< its query output's name
    };
    std::vector<DeferredCave> deferred;
    std::string material;
    const auto run_planet = [&](const std::vector<FeatureSpec>& list) -> Result<> {
        for (const FeatureSpec& f : list) {
            const std::string name = type->id + "/" + f.id;
            if (!f.enabled || options.disabled_features.contains(name)) {
                continue;
            }
            ctx.where = std::format("{} ({}) feature '{}'", type->source, type->id, f.id);
            const std::string scope = std::format("{}/", f.id);
            const std::string before = h;
            auto lowered = lower(f, name, scope, h, {});
            if (!lowered) {
                return std::unexpected(lowered.error());
            }
            if (lowered->cave_at_depth) {
                deferred.push_back({lowered->cave_at_depth,
                                    {},
                                    lowered->cave_min,
                                    scope,
                                    std::format("f{:02}", impl->features.size())});
            } else if (!lowered->cave.empty()) {
                caves.push_back(lowered->cave);
                query_outputs[std::format("f{:02}", impl->features.size())] = lowered->cave;
            } else {
                h = lowered->height;
                if (f.kind == "space:continents@1") {
                    material = g.remap("material", "height", 0.2, 0.8, 0.0, 2.0);
                }
                query_outputs[std::format("f{:02}", impl->features.size())] = lowered->delta;
            }
            impl->features.push_back({name, -1});
            out->feature_names_.push_back(name);
        }
        return {};
    };
    if (auto ok = run_planet(type->features); !ok) {
        return std::unexpected(ok.error());
    }
    if (h.empty()) {
        h = g.constant("base/zero", 0.0);
    }
    const std::string h0 = h;

    // The sea level (ADR 0115): a fixed fraction of the relief, or the level under which the body's drawn share of
    // the sphere lies (the planet features' height, which altitude is measured from: the biomes come after).
    double sea_m = 0.0;
    if (type->sea_level) {
        const SeaLevelSpec& sea = *type->sea_level;
        if (sea.cover) {
            const std::uint64_t key = hash(body.terrain_seed, hash_id("space:sea_cover"));
            const double u = 0.5 * (unit_double(hash(key, 0)) + unit_double(hash(key, 1)));
            const double cover = (*sea.cover)[0] + ((*sea.cover)[1] - (*sea.cover)[0]) * u;
            const json base_graph = {
                {"veach_graph", 1},
                {"id", "sea level"},
                {"inputs", {{"p", "p_planet"}, {"q", "p_local"}, {"ps", "sphere_planet"}, {"qs", "sphere_local"}}},
                {"nodes", g.nodes},
                {"outputs", {{"base", h0}}}};
            auto graph = procgen::parse_field_graph(base_graph.dump(), std::format("{} sea level", type->id));
            if (!graph) {
                return std::unexpected(graph.error());
            }
            auto program = procgen::compile(*graph, {.seed = body.terrain_seed,
                                                     .radius_planet_m = body.radius / system.scale.s_p,
                                                     .planet_m_per_m = 1.0 / system.scale.s_p});
            if (!program) {
                return std::unexpected(program.error());
            }
            sea_m = sea_level_for_cover(*program, body.radius, cover);
            out->sea_cover_ = cover;
        } else {
            sea_m = sea.fraction.value_or(0.0) * relief;
        }
        out->sea_level_m_ = sea_m;
    }
    ctx.sea_m = sea_m;
    ctx.has_sea = type->sea_level.has_value();
    impl->sea_m = sea_m;

    // The climate from the planet features' height (latitude: the spin axis is +Y).
    const ClimateSpec& c = type->climate;
    double mean_c = detail::mean_temperature_k(system, body) - 273.15 + c.greenhouse_k;
    if (c.mean_c) {
        mean_c = std::clamp(mean_c, (*c.mean_c)[0], (*c.mean_c)[1]);
    }
    impl->mean_c = mean_c;
    g.mul("climate/lat2", g.lat, g.lat);
    const std::string altitude = g.remap("climate/altitude", h0, sea_m, sea_m + relief, 0.0, 1.0);
    g.clamp("climate/alt", altitude, -0.3, 1.5);
    g.fbm("climate/wet", "p", {{"planet_m", 1800000}}, 4);
    g.fbm("climate/wet_fine", "p", {{"planet_m", 220000}}, 3, 0.5, 0.35);
    g.add("climate/wetness", "climate/wet", "climate/wet_fine");
    g.fbm("climate/warmth", "p", {{"planet_m", 700000}}, 3);
    g.remap("climate/t_lat", "climate/lat2", 0.0, 1.0, mean_c + c.equator_c, mean_c + c.equator_c - c.pole_drop_c);
    g.scale("climate/t_alt", "climate/alt", -c.lapse_c);
    g.scale("climate/t_wobble", "climate/warmth", c.wobble_c);
    g.add("climate/t_sum", "climate/t_lat", "climate/t_alt");
    const std::string temperature = g.add("climate/temperature", "climate/t_sum", "climate/t_wobble");
    g.remap("climate/m_base", "climate/wetness", 0.0, 1.0, 0.5, 0.95);
    g.scale("climate/m_alt", "climate/alt", -0.15);
    g.add("climate/m_sum", "climate/m_base", "climate/m_alt");
    g.remap("climate/m_scaled", "climate/m_sum", 0.0, 1.0, c.moisture_bias, c.moisture_bias + c.moisture_scale);
    const std::string moisture = g.clamp("climate/moisture", "climate/m_scaled", 0.0, 1.0);
    const FragmentInputs climate{.temperature = temperature, .moisture = moisture, .altitude = altitude};

    // The biomes, each over the height so far by its mask.
    for (std::size_t i = 0; i < biomes.size(); ++i) {
        const BiomeSpec& b = *biomes[i];
        const Envelope& e = b.envelope;
        const std::string scope = b.id + "/";
        std::vector<std::string> windows;
        if (restricts(e.temperature)) {
            windows.push_back(g.window(scope + "mask_t", temperature, e.temperature));
        }
        if (restricts(e.moisture)) {
            windows.push_back(g.window(scope + "mask_m", moisture, e.moisture));
        }
        if (restricts(e.altitude)) {
            windows.push_back(g.window(scope + "mask_a", altitude, e.altitude));
        }
        if (e.patch_wavelength_planet_m > 0.0) {
            g.fbm(scope + "patch", "p", {{"planet_m", e.patch_wavelength_planet_m}}, 3);
            windows.push_back(g.window(scope + "mask_p", scope + "patch", e.patch_window));
        }
        std::string mask;
        for (std::size_t w = 0; w < windows.size(); ++w) {
            mask = w == 0 ? windows[w] : g.mul(std::format("{}mask{}", scope, w), mask, windows[w]);
        }
        impl->biome_ids.push_back(b.id);
        impl->masked.push_back(!mask.empty());
        query_outputs[std::format("m{:02}", i)] = mask.empty() ? g.constant(scope + "one", 1.0) : mask;

        std::string hb = h;
        std::string sum;  // the biome's deltas: h + mask × sum
        for (const FeatureSpec& f : biome_features[i]) {
            ctx.where = std::format("{} ({}) feature '{}'", b.source, b.id, f.id);
            const std::string fs = scope + f.id + "/";
            const std::string before = hb;
            auto lowered = lower(f, b.id + "/" + f.id, fs, hb, climate);
            if (!lowered) {
                return std::unexpected(lowered.error());
            }
            if (lowered->cave_at_depth) {
                deferred.push_back({lowered->cave_at_depth, mask, lowered->cave_min, fs,
                                    std::format("f{:02}", impl->features.size())});
            } else if (!lowered->cave.empty()) {
                // Outside its biome a tunnel is closed: blend toward solid by the mask.
                std::string cave = lowered->cave;
                if (!mask.empty()) {
                    cave = g.blend(fs + "masked", g.constant(fs + "closed", lowered->cave_min), cave, mask);
                }
                caves.push_back(cave);
                query_outputs[std::format("f{:02}", impl->features.size())] = lowered->cave;
            } else {
                hb = lowered->height;
                sum = sum.empty() ? lowered->delta : g.add(fs + "total", sum, lowered->delta);
                query_outputs[std::format("f{:02}", impl->features.size())] = lowered->delta;
            }
            impl->features.push_back({b.id + "/" + f.id, static_cast<int>(i)});
            out->feature_names_.push_back(b.id + "/" + f.id);
        }
        if (!sum.empty()) {
            h = g.add(scope + "blend", h, mask.empty() ? sum : g.mul(scope + "masked", sum, mask));
        }
        out->biomes_.push_back(b);
    }
    const std::string unfinished = h;  // before the meter band: the surface a region's beds follow
    if (auto ok = run_planet(type->finish); !ok) {
        return std::unexpected(ok.error());
    }
    // The eroded regions' change, last: the ground they eroded was this height (ADR 0118). Each is a feature of the
    // query ("<type>/erosion.<id>"), and the surface's fields see the eroded ground: the climate's altitude over it
    // (snow follows carved valleys) and, by the region's wetness, its drainage.
    std::string eroded_base = h0;
    std::string wet;
    for (const detail::ErodedRegion& r : regions) {
        const std::string delta = map_node(r, "delta");
        h = g.add(std::format("erosion/{}/sum", r.spec->id), h, delta);
        if (!r.spec->strata.empty()) {
            // The region's beds over the eroded ground (without the meter band, so the plateau stays flat): the same
            // beds the erosion ran over (erosion.cpp), so its hard beds' steep walls become sheer cliff bands over
            // benches, crisp at any grid spacing.
            auto beds = detail::beds_of(*r.spec, *type, relief);
            if (!beds) {
                return std::unexpected(beds.error());
            }
            const std::string id = detail::beds_node(*r.spec);
            if (!impl->strata) {
                auto colors = detail::strata_colors_of(*r.spec, *type);
                if (!colors) {
                    return std::unexpected(colors.error());
                }
                if (!colors->formations.empty()) {
                    const auto& at = r.map->chart().center;
                    impl->strata = PlanetTerrain::Impl::Strata{.beds = *beds,
                                                               .seed = hash(body.terrain_seed, hash_id(id)),
                                                               .colors = std::move(*colors),
                                                               .center = {at[0], at[1], at[2]},
                                                               .size_m = r.info.size_m};
                }
            }
            std::string surface = g.add(id + "_surface", unfinished, delta);
            const auto cliffs = r.spec->detail.find("cliffs");
            std::string rock_mask;  // where the cliffs' rock detail goes: steep eroded ground (ADR 0142)
            if (cliffs != r.spec->detail.end()) {
                // Joint blocks (VCH-185, ADR 0142): each block of the rock (a Voronoi cell on the sphere, so a
                // column through every bed) cuts the beds at its own height, so a wall's cliffs and benches step
                // from block to block across the joints instead of running as one smooth band. Only on steep eroded
                // ground: plateaus, benches and floors keep their beds whole.
                const auto pair = [&](const char* key, double a, double b) {
                    const json v = cliffs->value(key, json::array({a, b}));
                    return std::array<double, 2>{v.at(0).get<double>(), v.at(1).get<double>()};
                };
                const std::array<double, 2> steep = pair("slope", 0.6, 1.1);
                g.node(id + "_steep", "veach:window@1", {{"x", map_node(r, "slope")}},
                       {{"above", {steep[0], steep[1]}}});
                rock_mask = g.mul(id + "_rock", id + "_steep", map_node(r, "weight"));
                g.node(id + "_blocks", "veach:blocks@1", {{"p", "qs"}},
                       {{"cell", {{"m", cliffs->value("cell_m", 14.0)}}}, {"joint", cliffs->value("joint", 0.1)}});
                const std::string offset = g.scale(id + "_offset", id + "_blocks", cliffs->value("depth_m", 6.0));
                surface = g.add(id + "_jointed", surface, g.mul(id + "_offset_masked", offset, rock_mask));
            }
            g.node(id, "veach:strata@1", {{"x", surface}},
                   {{"thickness", beds->thickness_m},
                    {"cliff", {beds->cliff[0], beds->cliff[1]}},
                    {"bench", beds->bench}});
            const double strength = std::clamp(r.spec->detail.value("beds", 1.0), 0.0, 1.0);
            const std::string w =
                strength == 1.0 ? map_node(r, "weight") : g.scale(id + "_strength", map_node(r, "weight"), strength);
            h = g.add(id + "_sum", h, g.mul(id + "_in", id, w));
            if (!rock_mask.empty()) {
                // Thin beds in the walls (ADR 0142): a second, finer layering over the jointed surface, each joint
                // block's at its own height, so a wall breaks into ledges a few meters high, stepped across the
                // joints, over its formations' bands.
                const std::array<double, 2> cliff{
                    cliffs->value("cliff", json::array({0.35, 0.75})).at(0).get<double>(),
                    cliffs->value("cliff", json::array({0.35, 0.75})).at(1).get<double>()};
                const std::string layered = g.add(id + "_layered", surface, id);
                g.node(id + "_thin", "veach:strata@1", {{"x", layered}},
                       {{"thickness", cliffs->value("beds_m", 8.0)},
                        {"cliff", {cliff[0], cliff[1]}},
                        {"bench", cliffs->value("bench", 0.15)}});
                h = g.add(id + "_thin_sum", h, g.mul(id + "_thin_in", id + "_thin", rock_mask));
            }
        }
        eroded_base = g.add(std::format("erosion/{}/base", r.spec->id), eroded_base, delta);
        query_outputs[std::format("f{:02}", impl->features.size())] = delta;
        impl->features.push_back({r.info.name, -1});
        out->feature_names_.push_back(r.info.name);
        out->erosion_.push_back(r.info);
        const double wetness = r.spec->detail.value("wetness", 0.0);
        if (wetness > 0.0) {
            const std::string add = g.scale(std::format("erosion/{}/wet", r.spec->id), map_node(r, "flow"), wetness);
            wet = wet.empty() ? add : g.add(std::format("erosion/{}/wetter", r.spec->id), wet, add);
        }
        if (r.map->find("bank") >= 0) {
            // Wet banks along the rivers and around the lakes (ADR 0151): greener ground, reeds where a biome has them.
            auto look = detail::water_of(*r.spec, *type);
            if (!look) {
                return std::unexpected(look.error());
            }
            if (look->wetness > 0.0) {
                const std::string add =
                    g.scale(std::format("erosion/{}/banks", r.spec->id), map_node(r, "bank"), look->wetness);
                wet = wet.empty() ? add : g.add(std::format("erosion/{}/banks_wetter", r.spec->id), wet, add);
            }
            impl->water.push_back(
                {r.map, static_cast<std::size_t>(r.map->find("water")), static_cast<std::size_t>(r.map->find("flow_e")),
                 static_cast<std::size_t>(r.map->find("flow_n")), static_cast<std::size_t>(r.map->find("bank")),
                 static_cast<std::size_t>(r.map->find("level")), static_cast<std::size_t>(r.map->find("weight"))});
        }
        // Talus and alluvium hold water and plants: debris a hundredth of the relief deep or more is `talus` wetter
        // (grey-green aprons under the cliffs in a desert).
        const double talus = r.spec->detail.value("talus", 0.0);
        if (talus > 0.0) {
            const std::string add = g.ramp(std::format("erosion/{}/talus", r.spec->id), map_node(r, "sediment"), 0.0,
                                           0.01 * relief, 0.0, talus);
            wet = wet.empty() ? add : g.add(std::format("erosion/{}/talus_wetter", r.spec->id), wet, add);
        }
    }
    std::string field_temperature = temperature;
    std::string field_moisture = moisture;
    if (!regions.empty()) {
        const std::string alt = g.remap("erosion/climate/altitude", eroded_base, sea_m, sea_m + relief, 0.0, 1.0);
        g.clamp("erosion/climate/alt", alt, -0.3, 1.5);
        g.scale("erosion/climate/t_alt", "erosion/climate/alt", -c.lapse_c);
        g.add("erosion/climate/t_sum", "climate/t_lat", "erosion/climate/t_alt");
        field_temperature = g.add("erosion/climate/temperature", "erosion/climate/t_sum", "climate/t_wobble");
        g.scale("erosion/climate/m_alt", "erosion/climate/alt", -0.15);
        g.add("erosion/climate/m_sum", "climate/m_base", "erosion/climate/m_alt");
        std::string m = g.remap("erosion/climate/m_scaled", "erosion/climate/m_sum", 0.0, 1.0, c.moisture_bias,
                                c.moisture_bias + c.moisture_scale);
        if (!wet.empty()) {
            m = g.add("erosion/climate/m_wet", m, wet);
        }
        field_moisture = g.clamp("erosion/climate/moisture", m, 0.0, 1.0);
    }
    const std::string density = g.scale("density", h, -1.0);
    std::string open_cave;  // the caves that follow the ground: positive where one opens (the scatter keeps off it)
    if (!deferred.empty()) {
        // The depth below the generated surface, meters (positive in rock): what the cave band's carve sees as -d.
        g.node("caves/altitude", "veach:altitude@1", {{"p", "q"}}, {{"range", {-30000.0, 30000.0}}});
        const std::string depth = g.add("caves/depth", h, g.scale("caves/below", "caves/altitude", -1.0));
        for (const DeferredCave& d : deferred) {
            std::string cave = d.make(g, depth);
            query_outputs[d.query] = cave;
            if (!d.mask.empty()) {
                cave = g.blend(d.scope + "masked", g.constant(d.scope + "closed", d.closed), cave, d.mask);
            }
            caves.push_back(cave);
            open_cave = open_cave.empty() ? cave : g.max(d.scope + "open_max", open_cave, cave);
        }
    }
    std::string cave;
    for (std::size_t i = 0; i < caves.size(); ++i) {
        cave = i == 0 ? caves[i] : g.node(std::format("caves/max{}", i), "veach:max@1", {{"a", cave}, {"b", caves[i]}});
    }
    impl->caves = !cave.empty();

    // The graphs: terrain (density, material, cave), climate (the surface's fields) and the queries.
    const auto graph_json = [&](std::string_view id, const json& outputs) {
        return json{{"veach_graph", 1},
                    {"id", id},
                    {"inputs", {{"p", "p_planet"}, {"q", "p_local"}, {"ps", "sphere_planet"}, {"qs", "sphere_local"}}},
                    {"nodes", g.nodes},
                    {"outputs", outputs}};
    };
    json terrain_outputs = {{"density", density}};
    if (!material.empty()) {
        terrain_outputs["material"] = material;
    }
    if (!cave.empty()) {
        terrain_outputs["cave"] = cave;
    }
    procgen::BodyConstants constants{.seed = body.terrain_seed,
                                     .radius_planet_m = body.radius / system.scale.s_p,
                                     .planet_m_per_m = 1.0 / system.scale.s_p};
    for (const detail::ErodedRegion& r : regions) {
        constants.maps.push_back({r.map_name, r.map});
    }
    const auto compile = [&](std::string_view id, const json& outputs) -> Result<procgen::FieldProgram> {
        auto graph = procgen::parse_field_graph(graph_json(id, outputs).dump(), std::format("{} terrain", type->id));
        if (!graph) {
            return std::unexpected(graph.error());
        }
        return procgen::compile(*graph, constants);
    };
    out->graph_json_ = graph_json(type->id, terrain_outputs).dump(1);
    auto terrain_graph = procgen::parse_field_graph(out->graph_json_, std::format("{} terrain", type->id));
    if (!terrain_graph) {
        return std::unexpected(terrain_graph.error());
    }
    auto terrain = procgen::compile(*terrain_graph, constants);
    if (!terrain) {
        return std::unexpected(terrain.error());
    }
    voxel::ProgramDensitySettings settings{.shape = voxel::BaseShape::sphere,
                                           .radius_m = body.radius,
                                           .density_output = "density",
                                           .material_output = material.empty() ? "" : "material"};
    settings.material = material.empty() ? std::uint8_t{2} : std::uint8_t{0};
    if (!cave.empty()) {
        settings.cave_output = "cave";
        settings.cave_depth_m = type->cave_depth_m;
    }
    auto made = voxel::ProgramDensity::make(std::move(*terrain), std::move(settings));
    if (!made) {
        return std::unexpected(made.error());
    }
    out->density_ = *made;
    out->terrain_hash_ =
        hash(terrain_graph->hash(), std::bit_cast<std::uint64_t>(cave.empty() ? 0.0 : type->cave_depth_m));
    for (const detail::ErodedRegion& r : regions) {
        out->terrain_hash_ = hash(out->terrain_hash_, r.map->hash());  // the data the graph reads
    }

    auto climate_program = compile("climate", {{"temperature", field_temperature}, {"moisture", field_moisture}});
    if (!climate_program) {
        return std::unexpected(climate_program.error());
    }
    impl->climate = std::make_shared<const procgen::FieldProgram>(std::move(*climate_program));

    // Queries: a few outputs per program, so no program runs out of registers.
    query_outputs["base"] = h0;
    query_outputs["height"] = h;
    query_outputs["altitude"] = altitude;
    query_outputs["temperature"] = temperature;
    query_outputs["moisture"] = moisture;
    if (!cave.empty()) {
        query_outputs["cave"] = cave;
    }
    impl->open_caves = !open_cave.empty();
    if (!open_cave.empty()) {
        query_outputs["cave_open"] = open_cave;
    }
    json group = json::object();
    const auto flush = [&]() -> Result<> {
        if (group.empty()) {
            return {};
        }
        auto p = compile(std::format("query{}", impl->queries.size()), group);
        if (!p) {
            return std::unexpected(p.error());
        }
        std::vector<std::string> names;
        for (const auto& [name, ref] : group.items()) {
            names.push_back(name);
        }
        impl->queries.push_back({std::move(*p), std::move(names)});
        group = json::object();
        return {};
    };
    for (const auto& [name, ref] : query_outputs.items()) {
        group[name] = ref;
        if (group.size() == 4) {
            if (auto ok = flush(); !ok) {
                return std::unexpected(ok.error());
            }
        }
    }
    if (auto ok = flush(); !ok) {
        return std::unexpected(ok.error());
    }

    for (const std::string_view name :
         {"vegetation", "rock", "sand", "soil", "snow", "ice", "salt", "lava", "regolith"}) {
        impl->palette[std::string(name)] = detail::palette_color(system, body, name);
    }
    out->impl_ = std::move(impl);
    return std::shared_ptr<const PlanetTerrain>(std::move(out));
}

}  // namespace

std::vector<float> PlanetTerrain::heights(std::span<const math::dvec3> positions, JobSystem* jobs) const {
    const Impl& m = *impl_;
    std::vector<float> out(positions.size(), 0.0f);
    const procgen::Lattice lattice{.spacing_m = 0.5, .origin_m = {0.0, 0.0, 0.0}};
    for (const Impl::Query& q : m.queries) {
        const auto at = std::find(q.names.begin(), q.names.end(), "height");
        if (at == q.names.end()) {
            continue;
        }
        const auto column = static_cast<std::size_t>(at - q.names.begin());
        const std::size_t outputs = q.names.size();
        const auto run = [&](std::size_t begin, std::size_t end) {
            std::vector<procgen::LatticePoint> points;
            points.reserve(end - begin);
            for (std::size_t i = begin; i < end; ++i) {
                const math::dvec3& p = positions[i];
                points.push_back({static_cast<std::int64_t>(std::floor(p.x / 0.5 + 0.5)),
                                  static_cast<std::int64_t>(std::floor(p.y / 0.5 + 0.5)),
                                  static_cast<std::int64_t>(std::floor(p.z / 0.5 + 0.5))});
            }
            std::vector<float> values(points.size() * outputs);
            // Specialized to the points' ball: a scatter cell's queries see a biome or two of the planet's (VCH-198).
            procgen::evaluate_local(q.program, lattice, points, values);
            for (std::size_t i = 0; i < points.size(); ++i) {
                out[begin + i] = values[column * points.size() + i];  // planar
            }
        };
        constexpr std::size_t grain = 512;
        if (jobs != nullptr) {
            jobs->parallel_for("planet heights", positions.size(), grain,
                               [&](std::size_t begin, std::size_t end) { run(begin, end); });
        } else {
            for (std::size_t b = 0; b < positions.size(); b += grain) {
                run(b, std::min(b + grain, positions.size()));
            }
        }
        break;
    }
    return out;
}

TerrainPoint PlanetTerrain::query(const math::dvec3& position) const {
    return query(std::span(&position, 1)).front();
}

bool PlanetTerrain::has_inland_water() const {
    return !impl_->water.empty();
}

std::vector<InlandWater> PlanetTerrain::inland_water(std::span<const math::dvec3> positions, JobSystem* jobs) const {
    const Impl& m = *impl_;
    std::vector<InlandWater> out(positions.size());
    if (m.water.empty()) {
        return out;
    }
    out = water_over(positions);
    // Outside every region's water the level is the ground's less a meter (the biome height: no water there).
    std::vector<math::dvec3> outside;
    std::vector<std::size_t> which;
    for (std::size_t k = 0; k < positions.size(); ++k) {
        if (!(out[k].level_m > -1.0e29)) {
            outside.push_back(positions[k]);
            which.push_back(k);
        }
    }
    if (!outside.empty()) {
        const std::vector<float> ground = heights(outside, jobs);
        for (std::size_t i = 0; i < which.size(); ++i) {
            out[which[i]].level_m = static_cast<double>(ground[i]) + out[which[i]].depth_m;
        }
    }
    return out;
}

std::vector<InlandWater> PlanetTerrain::water_over(std::span<const math::dvec3> positions) const {
    const Impl& m = *impl_;
    std::vector<InlandWater> out(positions.size());
    if (m.water.empty()) {
        return out;
    }
    for (std::size_t k = 0; k < positions.size(); ++k) {
        // The point the terrain samples (the half-meter lattice), as its direction.
        const math::dvec3& p = positions[k];
        const math::dvec3 q{std::floor(p.x / 0.5 + 0.5) * 0.5, std::floor(p.y / 0.5 + 0.5) * 0.5,
                            std::floor(p.z / 0.5 + 0.5) * 0.5};
        const double length = std::sqrt(math::dot(q, q));
        if (!(length > 0.0)) {
            continue;
        }
        const math::dvec3 d = q / length;
        const std::array<double, 3> dir{d.x, d.y, d.z};
        InlandWater& w = out[k];
        w.depth_m = -1.0;
        w.level_m = -1.0e30;
        for (const Impl::Water& region : m.water) {
            const double depth = region.map->sample(region.water, dir);
            w.bank = std::max(w.bank, std::clamp(region.map->sample(region.bank, dir), 0.0, 1.0));
            if (depth <= w.depth_m) {
                continue;
            }
            w.depth_m = depth;
            // The surface: the level channel (faded by the region's weight) over the datum.
            const double t = region.map->sample(region.weight, dir);
            if (t > 0.05) {
                w.level_m = m.sea_m + region.map->sample(region.level, dir) / t;
            }
            const procgen::MapChart& c = region.map->chart();
            const math::dvec3 east{c.east[0], c.east[1], c.east[2]};
            const math::dvec3 north{c.north[0], c.north[1], c.north[2]};
            math::dvec3 flow =
                east * region.map->sample(region.flow_e, dir) + north * region.map->sample(region.flow_n, dir);
            flow -= d * math::dot(flow, d);
            w.flow = flow;
        }
        if (!(w.depth_m > 0.0)) {
            w.flow = math::dvec3{0.0};
        }
    }
    return out;
}

std::vector<PlanetTerrain::WaterMap> PlanetTerrain::water_maps() const {
    std::vector<WaterMap> out;
    for (const Impl::Water& w : impl_->water) {
        out.push_back({w.map, impl_->sea_m});
    }
    return out;
}

std::vector<TerrainPoint> PlanetTerrain::query(std::span<const math::dvec3> positions) const {
    const Impl& m = *impl_;
    const procgen::Lattice lattice{.spacing_m = 0.5, .origin_m = {0.0, 0.0, 0.0}};
    std::vector<procgen::LatticePoint> points(positions.size());
    for (std::size_t k = 0; k < positions.size(); ++k) {
        const math::dvec3& position = positions[k];
        points[k] = {static_cast<std::int64_t>(std::floor(position.x / 0.5 + 0.5)),
                     static_cast<std::int64_t>(std::floor(position.y / 0.5 + 0.5)),
                     static_cast<std::int64_t>(std::floor(position.z / 0.5 + 0.5))};
    }
    // One batch per program (its outputs in blocks of positions.size()), then one point at a time.
    std::vector<std::vector<float>> values(m.queries.size());
    for (std::size_t q = 0; q < m.queries.size(); ++q) {
        values[q].resize(m.queries[q].names.size() * points.size());
        procgen::evaluate(m.queries[q].program, lattice, points, values[q]);
    }
    std::vector<TerrainPoint> outs;
    outs.reserve(points.size());
    for (std::size_t k = 0; k < points.size(); ++k) {
        std::map<std::string, double, std::less<>> v;
        for (std::size_t q = 0; q < m.queries.size(); ++q) {
            for (std::size_t i = 0; i < m.queries[q].names.size(); ++i) {
                v[m.queries[q].names[i]] = values[q][i * points.size() + k];
            }
        }
        outs.push_back(point_of(m, v));
    }
    return outs;
}

TerrainPoint PlanetTerrain::point_of(const Impl& m, std::map<std::string, double, std::less<>>& v) {
    TerrainPoint out;
    out.base_height_m = v["base"];
    out.height_m = v["height"];
    out.altitude = v["altitude"];
    out.temperature_c = v["temperature"];
    out.moisture = v["moisture"];
    out.cave_m = m.caves ? v["cave"] : 0.0;
    out.cave_open_m = m.open_caves ? v["cave_open"] : -60.0;
    // Weights: each biome's mask, attenuated by every biome blended over it.
    const std::size_t n = m.biome_ids.size();
    std::vector<double> mask(n), weight(n);
    for (std::size_t i = 0; i < n; ++i) {
        mask[i] = std::clamp(v[std::format("m{:02}", i)], 0.0, 1.0);
    }
    double above = 1.0;
    for (std::size_t i = n; i-- > 0;) {
        weight[i] = (i == 0 && !m.masked[i] ? 1.0 : mask[i]) * above;
        above *= 1.0 - (i == 0 && !m.masked[i] ? 1.0 : mask[i]);
    }
    double best = -1.0;
    for (std::size_t i = 0; i < n; ++i) {
        out.biomes.push_back({m.biome_ids[i], mask[i], weight[i]});
        if (weight[i] > best) {
            best = weight[i];
            out.biome = m.biome_ids[i];
        }
    }
    for (std::size_t j = 0; j < m.features.size(); ++j) {
        const Impl::Feature& f = m.features[j];
        double meters = v[std::format("f{:02}", j)];
        if (f.biome >= 0) {
            meters *= weight[static_cast<std::size_t>(f.biome)];
        }
        out.features.push_back({f.name, meters});
    }
    return out;
}

std::vector<PlanetTerrain::ScatterSet> PlanetTerrain::scatter_sets() const {
    const Impl& m = *impl_;
    std::vector<ScatterSet> out;
    for (const BiomeSpec& b : biomes_) {
        for (const ScatterSpec& s : b.scatter) {
            ScatterSet set{.biome = b.id, .spec = &s, .rules = {}};
            const std::vector<TerrainRule> rules = s.rules.empty() ? std::vector<TerrainRule>{TerrainRule{}} : s.rules;
            for (TerrainRule r : rules) {
                r.altitude = offset(scaled(r.altitude, static_cast<float>(m.relief)), static_cast<float>(m.sea_m));
                r.altitude = intersect(r.altitude, offset(scaled(b.envelope.altitude, static_cast<float>(m.relief)),
                                                          static_cast<float>(m.sea_m)));
                r.field0 = intersect(r.field0, b.envelope.temperature);
                r.field1 = intersect(r.field1, b.envelope.moisture);
                set.rules.push_back(r);
            }
            out.push_back(std::move(set));
        }
    }
    return out;
}

double PlanetTerrain::radius_m() const {
    return impl_->radius;
}

namespace {

/// The surface's rock beds from a region's strata and colors (ADR 0122).
TerrainStrata strata_column(const PlanetTerrain& terrain, const PlanetTerrain::Impl::Strata& st) {
    // The plateau: the ground most of the region stands below (its 90th percentile), on a grid over the region. The
    // first formation's top is there; the formations follow down, bed by bed, the list repeating.
    const math::dvec3 up = math::normalize(st.center);
    const math::dvec3 east = math::normalize(
        math::cross(std::fabs(up.y) < 0.99 ? math::dvec3(0.0, 1.0, 0.0) : math::dvec3(1.0, 0.0, 0.0), up));
    const math::dvec3 north = math::cross(up, east);
    constexpr int grid = 48;
    std::vector<math::dvec3> positions;
    positions.reserve(grid * grid);
    for (int j = 0; j < grid; ++j) {
        for (int i = 0; i < grid; ++i) {
            const double x = ((i + 0.5) / grid - 0.5) * 0.8 * st.size_m;
            const double y = ((j + 0.5) / grid - 0.5) * 0.8 * st.size_m;
            positions.push_back(math::normalize(up * terrain.impl_->radius + east * x + north * y) *
                                terrain.impl_->radius);
        }
    }
    std::vector<double> heights;
    for (const TerrainPoint& p : terrain.query(positions)) {
        heights.push_back(p.height_m);
    }
    std::sort(heights.begin(), heights.end());
    const double plateau = heights[heights.size() * 9 / 10];
    const double t = st.beds.thickness_m;
    const auto top = static_cast<std::int64_t>(std::floor(plateau / t));
    constexpr std::int64_t below = 96;
    constexpr std::int64_t above = 6;
    TerrainStrata out;
    out.thickness_m = t;
    out.bottom_m = static_cast<double>(top - below) * t;
    // Beds from the top down: formation runs drawn by hash of the run's index, each bed's brightness by its own.
    std::vector<TerrainBed> down;
    std::uint64_t run = 0;
    std::size_t formation = 0;
    const auto& list = st.colors.formations;
    while (down.size() < static_cast<std::size_t>(below + 1)) {
        const auto& f = list[formation];
        const std::uint64_t h = hash(st.seed, hash_id("space:strata.run"), run);
        const int beds = f.beds[0] + static_cast<int>(h % static_cast<std::uint64_t>(f.beds[1] - f.beds[0] + 1));
        for (int b = 0; b < beds; ++b) {
            down.push_back({.soft = f.color, .hard = f.color, .hard_from = 0.0f});
        }
        ++run;
        formation = (formation + 1) % list.size();
    }
    down.resize(static_cast<std::size_t>(below + 1));
    out.beds.resize(static_cast<std::size_t>(below + 1 + above));
    for (std::int64_t k = top - below; k <= top + above; ++k) {
        const auto i = static_cast<std::size_t>(k - (top - below));
        TerrainBed bed = k <= top ? down[static_cast<std::size_t>(top - k)] : down.front();
        // The bed's cliff share, as veach:strata@1 draws it: on the laid-down ground its soft part is the bench at
        // its base, `bench` of the soft share high.
        const std::uint64_t h = hash(st.seed, static_cast<std::uint64_t>(k));
        const double c = st.beds.cliff[0] +
                         (st.beds.cliff[1] - st.beds.cliff[0]) * (static_cast<double>(h >> 40) * (1.0 / 16777216.0));
        bed.hard_from = static_cast<float>(st.beds.bench * (1.0 - c));
        const std::uint64_t v = hash(st.seed, hash_id("space:strata.vary"), static_cast<std::uint64_t>(k));
        const float shade = 1.0f + st.colors.vary * (2.0f * static_cast<float>(v >> 40) * (1.0f / 16777216.0f) - 1.0f);
        bed.hard *= shade;
        bed.soft = bed.hard * st.colors.soft;
        out.beds[i] = bed;
    }
    return out;
}

}  // namespace

Result<TerrainSurfaceDesc> PlanetTerrain::surface(const TerrainLayerLibrary& library, bool palette) const {
    const Impl& m = *impl_;
    // Every biome's slots, one per role (in first-use order); a slot's rules are its biome's, inside the biome's
    // envelope (the surface sees temperature and moisture as its fields and the altitude above the radius).
    struct Slot {
        std::string role;
        SlotSpec spec;
        std::vector<TerrainRule> rules;
    };
    std::vector<Slot> slots;
    for (const BiomeSpec& b : biomes_) {
        for (const SlotSpec& s : b.slots) {
            auto it = std::find_if(slots.begin(), slots.end(), [&](const Slot& x) { return x.role == s.role; });
            if (it == slots.end()) {
                slots.push_back({s.role, s, {}});
                it = slots.end() - 1;
            }
            for (TerrainRule r : s.rules) {
                r.altitude = offset(scaled(r.altitude, static_cast<float>(m.relief)), static_cast<float>(m.sea_m));
                r.altitude = intersect(r.altitude, offset(scaled(b.envelope.altitude, static_cast<float>(m.relief)),
                                                          static_cast<float>(m.sea_m)));
                r.field0 = intersect(r.field0, b.envelope.temperature);
                r.field1 = intersect(r.field1, b.envelope.moisture);
                it->rules.push_back(r);
            }
        }
    }
    if (slots.empty() || slots.size() > terrain_surface_slots) {
        std::string roles;
        for (const Slot& s : slots) {
            roles += (roles.empty() ? "" : ", ") + s.role;
        }
        return make_error(ErrorCode::biome_invalid,
                          std::format("planet type {}: its biomes use {} surface layers ({}); a body shows 1 to {}",
                                      type_.id, slots.size(), roles, terrain_surface_slots),
                          "share roles between biomes (each role is one slot whatever biome uses it), or drop a biome; "
                          "more layers per body is VCH-146");
    }
    TerrainSurfaceDesc desc;
    desc.name = std::format("{} {} ({}), {:.0f} C mean, relief {:.0f} m", m.body_name, type_.id,
                            palette ? "palette" : "scanned", m.mean_c, m.relief);
    for (const Slot& s : slots) {
        const auto layer = detail::find_role(library, s.role);
        if (!layer) {
            return make_error(ErrorCode::biome_invalid,
                              std::format("the terrain layer library has no layer for '{}'", s.role),
                              "Name the library's layers by the toolbox's roles (veach::space::surface_layers()), or "
                              "give it a fallback layer.");
        }
        const auto color = m.palette.find(s.spec.palette);
        desc.slots.push_back({.layer = *layer,
                              .rules = s.rules,
                              .use_palette = palette || s.spec.tint.has_value(),
                              .palette = s.spec.tint ? *s.spec.tint
                                                     : (color != m.palette.end() ? color->second : math::vec3(0.5f)) *
                                                           s.spec.palette_scale,
                              .roughness_scale = s.spec.roughness_scale,
                              .strata = s.spec.strata,
                              .rock = s.spec.rock});
    }
    desc.up = TerrainUp::radial;
    desc.datum_m = m.radius;
    desc.field_map_height_m = m.relief;  // far terrain's field map (ADR 0104): its two shells a relief apart
    if (m.strata) {
        desc.strata = strata_column(*this, *m.strata);
    }
    auto climate = m.climate;
    desc.fields = [climate](std::span<const math::dvec3> positions, std::span<std::array<float, 2>> out) {
        const procgen::Lattice lattice{.spacing_m = 0.5, .origin_m = {0.0, 0.0, 0.0}};
        std::vector<procgen::LatticePoint> points(positions.size());
        for (std::size_t i = 0; i < positions.size(); ++i) {
            for (int a = 0; a < 3; ++a) {
                points[i][static_cast<std::size_t>(a)] =
                    static_cast<std::int64_t>(std::floor(positions[i][static_cast<math::length_t>(a)] / 0.5 + 0.5));
            }
        }
        std::vector<float> values(points.size() * 2);
        procgen::evaluate(*climate, lattice, points, values);  // outputs sorted: moisture, temperature
        for (std::size_t i = 0; i < positions.size(); ++i) {
            out[i] = {values[positions.size() + i], values[i]};
        }
    };
    return desc;
}

}  // namespace veach::space
