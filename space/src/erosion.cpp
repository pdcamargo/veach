// veach: canonical (every map made here, its center and its cache key; the timings and the log are not)
// Erosion regions (ADR 0118, erosion_internal.hpp): find each region's place on the input terrain, sample the
// ground there, erode it over a rock column (veach/procgen/erosion.hpp), and keep the result as a field map, in
// memory and on disk, keyed by everything it is made from.

#include "erosion_internal.hpp"

#include <veach/core/dmath.hpp>
#include <veach/core/env.hpp>
#include <veach/core/hash.hpp>
#include <veach/core/log.hpp>
#include <veach/procgen/erosion.hpp>
#include <veach/procgen/hydrology.hpp>
#include <veach/space/ocean.hpp>
#include <veach/space/realization.hpp>
#include <veach/water/ocean.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <mutex>

namespace veach::space::detail {

namespace {

using math::dvec3;
using nlohmann::json;

/// The generator's version: part of every cache key. Bump it when the erosion, the sampling or the channels change.
constexpr std::string_view generator = "space:erosion@2";
/// The rivers and lakes' version (ADR 0148): part of the key of a region with water.
constexpr std::string_view hydrology_generator = "space:hydrology@3";

constexpr double pi = 3.141592653589793238462643383279502884;

struct RegionError {
    const ErosionRegionSpec& spec;
    const PlanetTypeSpec& type;
    [[nodiscard]] std::unexpected<Error> operator()(std::string_view message, std::string hint = {}) const {
        return make_error(ErrorCode::biome_invalid,
                          std::format("{} ({}) erosion region '{}': {}", type.source, type.id, spec.id, message),
                          std::move(hint));
    }
};

/// A number from an object, with a default and a range.
Result<double> number(const RegionError& err, const json& object, std::string_view where, std::string_view key,
                      double fallback, double lo, double hi) {
    if (!object.contains(key)) {
        return fallback;
    }
    const json& v = object[std::string(key)];
    if (!v.is_number() || !(v.get<double>() >= lo && v.get<double>() <= hi)) {
        return err(std::format("'{}.{}' must be a number from {} to {}", where, key, lo, hi));
    }
    return v.get<double>();
}

Result<> only(const RegionError& err, const json& object, std::string_view where,
              std::initializer_list<std::string_view> keys) {
    for (const auto& [key, value] : object.items()) {
        if (std::find(keys.begin(), keys.end(), key) == keys.end()) {
            std::string list;
            for (const std::string_view k : keys) {
                list += std::format("{}{}", list.empty() ? "" : ", ", k);
            }
            return err(std::format("'{}' has no field '{}'", where, key), std::format("its fields are {}", list));
        }
    }
    return {};
}

Result<Beds> beds_of(const RegionError& err, const ErosionRegionSpec& spec, double relief);

#define VEACH_TRY_NUM(var, ...)                   \
    double var = 0.0;                             \
    if (auto got_ = number(__VA_ARGS__); !got_) { \
        return std::unexpected(got_.error());     \
    } else {                                      \
        var = *got_;                              \
    }

/// A layer's rates from {"erodibility", "weathering", "talus"}, over defaults.
Result<procgen::Stratum> rock_of(const RegionError& err, const json& v, std::string_view where,
                                 procgen::Stratum fallback) {
    if (!v.is_object()) {
        return err(std::format("'{}' must be an object of erodibility, weathering and talus", where));
    }
    if (auto ok = only(err, v, where, {"erodibility", "weathering", "talus"}); !ok) {
        return std::unexpected(ok.error());
    }
    VEACH_TRY_NUM(e, err, v, where, "erodibility", fallback.erodibility, 0.0, 100.0);
    VEACH_TRY_NUM(w, err, v, where, "weathering", fallback.weathering, 0.0, 100.0);
    VEACH_TRY_NUM(t, err, v, where, "talus", fallback.talus, 0.05, 50.0);
    return procgen::Stratum{.bottom_m = 0.0, .erodibility = e, .weathering = w, .talus = t};
}

/// The region's settings from its data, in realized meters (lengths follow the relief and the cell).
Result<procgen::ErosionSettings> settings_of(const RegionError& err, const ErosionRegionSpec& spec, double relief,
                                             double cell_m, double z_lo, double z_hi, std::uint64_t seed,
                                             std::uint64_t beds_seed) {
    const json& e = spec.erosion;
    if (auto ok =
            only(err, e, "erosion",
                 {"iterations", "incision", "weathering", "talus_rate", "talus_steps", "sediment_talus",
                  "sediment_erodibility", "shield", "uplift", "rock", "flood_every", "roughness", "channel",
                  "sediment_decay", "weathering_slope", "drainage_every", "routing", "diffusion", "diffusion_slope"});
        !ok) {
        return std::unexpected(ok.error());
    }
    procgen::ErosionSettings s;
    s.width = spec.nodes;
    s.height = spec.nodes;
    s.cell_m = cell_m;
    VEACH_TRY_NUM(iterations, err, e, "erosion", "iterations", 300, 1, 5000);
    VEACH_TRY_NUM(incision, err, e, "erosion", "incision", 0.004, 0.0, 10.0);
    VEACH_TRY_NUM(weathering, err, e, "erosion", "weathering", 0.01, 0.0, 1.0);
    VEACH_TRY_NUM(talus_rate, err, e, "erosion", "talus_rate", 0.5, 0.0, 1.0);
    VEACH_TRY_NUM(talus_steps, err, e, "erosion", "talus_steps", 2, 0, 16);
    VEACH_TRY_NUM(sediment_talus, err, e, "erosion", "sediment_talus", 0.6, 0.05, 5.0);
    VEACH_TRY_NUM(sediment_erodibility, err, e, "erosion", "sediment_erodibility", 4.0, 0.0, 100.0);
    VEACH_TRY_NUM(shield, err, e, "erosion", "shield", 0.5, 0.001, 100.0);
    VEACH_TRY_NUM(flood_every, err, e, "erosion", "flood_every", 16, 1, 1000);
    VEACH_TRY_NUM(drainage_every, err, e, "erosion", "drainage_every", 2, 1, 1000);
    VEACH_TRY_NUM(roughness, err, e, "erosion", "roughness", 0.05, 0.0, 10.0);
    VEACH_TRY_NUM(channel, err, e, "erosion", "channel", 100, 0, 1.0e6);
    VEACH_TRY_NUM(sediment_decay, err, e, "erosion", "sediment_decay", 0.01, 0.0, 1.0);
    VEACH_TRY_NUM(weathering_slope, err, e, "erosion", "weathering_slope", 0.2, 0.0, 10.0);
    VEACH_TRY_NUM(diffusion, err, e, "erosion", "diffusion", 0.0, 0.0, 0.15);
    VEACH_TRY_NUM(diffusion_slope, err, e, "erosion", "diffusion_slope", 0.5, 0.001, 100.0);
    bool multiple_flow = false;
    if (e.contains("routing")) {
        const json& r = e["routing"];
        if (!r.is_string() || (r != "mfd" && r != "d8")) {
            return err("'erosion.routing' must be \"mfd\" or \"d8\"",
                       "mfd: water spreads to every lower neighbor, so plateaus grow a few side canyons, not a comb of "
                       "parallel rills; d8: all of it to the steepest (the grid's eight directions)");
        }
        multiple_flow = r == "mfd";
    }
    double uplift = 0.0;
    if (e.contains("uplift")) {
        const json& u = e["uplift"];
        if (!u.is_object() || u.size() != 1 || !u.contains("relief") || !u["relief"].is_number()) {
            return err("'erosion.uplift' must be like {\"relief\": 0.1}", "the total rise over the run, in reliefs");
        }
        uplift = u["relief"].get<double>() * relief;
    }
    s.iterations = static_cast<std::uint32_t>(iterations);
    s.incision = incision;
    s.weathering = weathering * cell_m;  // a fraction of a cell per iteration on a slope of 1
    s.talus_rate = talus_rate;
    s.talus_steps = static_cast<std::uint32_t>(talus_steps);
    s.sediment_talus = sediment_talus;
    s.sediment_erodibility = sediment_erodibility;
    s.shield_m = shield * cell_m;
    s.flood_every = static_cast<std::uint32_t>(flood_every);
    s.drainage_every = static_cast<std::uint32_t>(drainage_every);
    s.uplift_m = uplift / iterations;
    s.roughness_m = roughness * cell_m;
    s.channel_area_m2 = channel * cell_m * cell_m;  // in nodes' areas
    s.sediment_decay = sediment_decay;
    s.weathering_slope = weathering_slope;
    s.multiple_flow = multiple_flow;
    s.diffusion = diffusion;
    s.diffusion_slope = diffusion_slope;
    s.seed = seed;

    procgen::Stratum rock{.bottom_m = 0.0, .erodibility = 1.0, .weathering = 1.0, .talus = 1.2};
    if (e.contains("rock")) {
        auto r = rock_of(err, e["rock"], "erosion.rock", rock);
        if (!r) {
            return std::unexpected(r.error());
        }
        rock = *r;
    }
    const json& st = spec.strata;
    if (st.empty()) {
        s.strata = {rock};
        return s;
    }
    // The column: beds `thickness` thick (in reliefs) over absolute height, each a soft part under a hard part that
    // is `cliff` of the bed (a share drawn per bed), exactly the beds of the veach:strata@1 node the terrain lays over
    // the eroded ground (beds_of): the hard parts the erosion left as cliffs are the ones that node sharpens.
    const auto beds = beds_of(err, spec, relief);
    if (!beds) {
        return std::unexpected(beds.error());
    }
    procgen::Stratum hard{.bottom_m = 0.0, .erodibility = 0.3, .weathering = 0.03, .talus = 4.0};
    procgen::Stratum soft{.bottom_m = 0.0, .erodibility = 1.5, .weathering = 1.0, .talus = 0.7};
    for (const auto& [key, into] : {std::pair{"hard", &hard}, std::pair{"soft", &soft}}) {
        if (st.contains(key)) {
            auto r = rock_of(err, st[key], std::format("strata.{}", key), *into);
            if (!r) {
                return std::unexpected(r.error());
            }
            *into = *r;
        }
    }
    const double t = beds->thickness_m;
    const auto first = static_cast<std::int64_t>(std::floor(z_lo / t)) - 2;
    const auto last = static_cast<std::int64_t>(std::floor(z_hi / t)) + 2;
    for (std::int64_t k = first; k <= last; ++k) {
        const std::uint64_t h = veach::hash(beds_seed, static_cast<std::uint64_t>(k));
        const double c =
            beds->cliff[0] + (beds->cliff[1] - beds->cliff[0]) * (static_cast<double>(h >> 40) * (1.0 / 16777216.0));
        s.strata.push_back(soft);
        s.strata.back().bottom_m = static_cast<double>(k) * t;
        s.strata.push_back(hard);
        s.strata.back().bottom_m = (static_cast<double>(k) + 1.0 - c) * t;
    }
    return s;
}

Result<Beds> beds_of(const RegionError& err, const ErosionRegionSpec& spec, double relief) {
    const json& st = spec.strata;
    if (auto ok = only(err, st, "strata", {"thickness", "cliff", "bench", "hard", "soft", "colors"}); !ok) {
        return std::unexpected(ok.error());
    }
    VEACH_TRY_NUM(thickness, err, st, "strata", "thickness", 0.04, 0.002, 1.0);
    VEACH_TRY_NUM(bench, err, st, "strata", "bench", 0.2, 0.0, 0.9);
    Beds b{.thickness_m = thickness * relief, .cliff = {0.25, 0.55}, .bench = bench};
    if (st.contains("cliff")) {
        const json& c = st["cliff"];
        if (!c.is_array() || c.size() != 2 || !c[0].is_number() || !c[1].is_number() || c[0].get<double>() < 0.05 ||
            c[0].get<double>() > c[1].get<double>() || c[1].get<double>() > 0.95) {
            return err("'strata.cliff' must be [lo, hi] with 0.05 <= lo <= hi <= 0.95",
                       "the share of each bed that is hard rock, standing as a cliff");
        }
        b.cliff = {c[0].get<double>(), c[1].get<double>()};
    }
    return b;
}

}  // namespace

Result<Beds> beds_of(const ErosionRegionSpec& spec, const PlanetTypeSpec& type, double relief) {
    return beds_of(RegionError{spec, type}, spec, relief);
}

json strata_shape(const ErosionRegionSpec& spec) {
    json shape = spec.strata;
    if (shape.is_object()) {
        shape.erase("colors");
    }
    return shape;
}

Result<StrataColors> strata_colors_of(const ErosionRegionSpec& spec, const PlanetTypeSpec& type) {
    const RegionError err{spec, type};
    StrataColors out;
    if (!spec.strata.is_object() || !spec.strata.contains("colors")) {
        return out;
    }
    const json& c = spec.strata["colors"];
    if (!c.is_object()) {
        return err("'strata.colors' must be an object: {\"formations\": [...], \"soft\", \"vary\"}");
    }
    if (auto ok = only(err, c, "strata.colors", {"formations", "soft", "vary"}); !ok) {
        return std::unexpected(ok.error());
    }
    VEACH_TRY_NUM(soft, err, c, "strata.colors", "soft", 0.85, 0.0, 2.0);
    VEACH_TRY_NUM(vary, err, c, "strata.colors", "vary", 0.08, 0.0, 0.5);
    out.soft = static_cast<float>(soft);
    out.vary = static_cast<float>(vary);
    const auto srgb = [](double v) {
        return static_cast<float>(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));  // display data
    };
    if (!c.contains("formations") || !c["formations"].is_array() || c["formations"].empty()) {
        return err("'strata.colors.formations' must be a list of {\"color\": [r, g, b], \"beds\": [lo, hi]}",
                   "the rock formations from the plateau down, each a run of beds of one color (sRGB, 0 to 1)");
    }
    for (const json& f : c["formations"]) {
        const json& color = f.is_object() && f.contains("color") ? f["color"] : json();
        if (!f.is_object() || !color.is_array() || color.size() != 3 || !color[0].is_number() ||
            !color[1].is_number() || !color[2].is_number()) {
            return err("every formation needs a \"color\": [r, g, b] (sRGB, 0 to 1)");
        }
        if (auto ok = only(err, f, "strata.colors.formations[]", {"color", "beds"}); !ok) {
            return std::unexpected(ok.error());
        }
        StrataColors::Formation formation;
        for (int k = 0; k < 3; ++k) {
            const double v = color[static_cast<std::size_t>(k)].get<double>();
            if (!(v >= 0.0 && v <= 1.0)) {
                return err("a formation's color must be [r, g, b] from 0 to 1 (sRGB)");
            }
            formation.color[k] = srgb(v);
        }
        if (f.contains("beds")) {
            const json& b = f["beds"];
            if (!b.is_array() || b.size() != 2 || !b[0].is_number_integer() || !b[1].is_number_integer() ||
                b[0].get<int>() < 1 || b[0].get<int>() > b[1].get<int>() || b[1].get<int>() > 64) {
                return err("a formation's 'beds' must be [lo, hi], whole beds, 1 <= lo <= hi <= 64",
                           "how many beds of the region's strata it spans, drawn per run");
            }
            formation.beds = {b[0].get<int>(), b[1].get<int>()};
        }
        out.formations.push_back(formation);
    }
    return out;
}

namespace {

/// A [lo, hi] pair of positive numbers from an object, with a default.
Result<std::array<double, 2>> pair_of(const RegionError& err, const json& object, std::string_view where,
                                      std::string_view key, std::array<double, 2> fallback, double hi_limit) {
    if (!object.contains(key)) {
        return fallback;
    }
    const json& v = object[std::string(key)];
    if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number() || !(v[0].get<double>() > 0.0) ||
        !(v[0].get<double>() <= v[1].get<double>()) || !(v[1].get<double>() <= hi_limit)) {
        return err(std::format("'{}.{}' must be [lo, hi] with 0 < lo <= hi <= {}", where, key, hi_limit));
    }
    return std::array<double, 2>{v[0].get<double>(), v[1].get<double>()};
}

#define VEACH_TRY_PAIR(var, ...)                   \
    std::array<double, 2> var{};                   \
    if (auto got_ = pair_of(__VA_ARGS__); !got_) { \
        return std::unexpected(got_.error());      \
    } else {                                       \
        var = *got_;                               \
    }

}  // namespace

Result<WaterLook> water_of(const ErosionRegionSpec& spec, const PlanetTypeSpec& type) {
    const RegionError err{spec, type};
    const json& w = spec.water;
    WaterLook out;
    if (w.empty()) {
        return out;
    }
    if (!w.is_object()) {
        return err("'water' must be an object: {\"rivers\": {...}, \"lakes\": {...}}");
    }
    VEACH_TRY_PAIR(calm, err, w, "water", "calm_m", (std::array<double, 2>{15.0, 60.0}), 1.0e4);
    VEACH_TRY_NUM(banks, err, w, "water", "banks_m", 40.0, 0.0, 1.0e4);
    VEACH_TRY_NUM(wetness, err, w, "water", "wetness", 0.5, 0.0, 2.0);
    out.present = true;
    out.calm_m = calm;
    out.banks_m = banks;
    out.wetness = wetness;
    return out;
}

namespace {

Result<procgen::HydrologySettings> hydrology_of(const ErosionRegionSpec& spec, const PlanetTypeSpec& type,
                                               double size_m, double cell_m, double sea_m, std::uint64_t seed) {
    const RegionError err{spec, type};
    const json& w = spec.water;
    if (auto ok = only(err, w, "water", {"rivers", "lakes", "calm_m", "banks_m", "wetness", "dry_m"}); !ok) {
        return std::unexpected(ok.error());
    }
    procgen::HydrologySettings s;
    s.width = spec.nodes;
    s.height = spec.nodes;
    s.cell_m = cell_m;
    s.sea_level_m = sea_m;
    s.seed = seed;
    const double region_area = size_m * size_m;
    VEACH_TRY_NUM(dry, err, w, "water", "dry_m", 0.2, 0.01, 100.0);
    s.dry_m = dry;
    if (w.contains("rivers")) {
        const json& r = w["rivers"];
        if (!r.is_object()) {
            return err("'water.rivers' must be an object");
        }
        if (auto ok = only(err, r, "water.rivers",
                           {"area", "full", "width_m", "depth_m", "bank_m", "bank_slope", "manning", "smoothing"});
            !ok) {
            return std::unexpected(ok.error());
        }
        VEACH_TRY_NUM(area, err, r, "water.rivers", "area", 0.004, 1.0e-7, 1.0);
        VEACH_TRY_NUM(full, err, r, "water.rivers", "full", 0.1, 1.0e-7, 4.0);
        VEACH_TRY_PAIR(width, err, r, "water.rivers", "width_m", (std::array<double, 2>{6.0, 40.0}), 1.0e4);
        VEACH_TRY_PAIR(depth, err, r, "water.rivers", "depth_m", (std::array<double, 2>{0.8, 4.0}), 1.0e3);
        VEACH_TRY_NUM(bank, err, r, "water.rivers", "bank_m", 0.8, 0.0, 100.0);
        VEACH_TRY_NUM(bank_slope, err, r, "water.rivers", "bank_slope", 0.35, 0.01, 10.0);
        VEACH_TRY_NUM(manning, err, r, "water.rivers", "manning", 0.035, 0.005, 1.0);
        VEACH_TRY_NUM(smoothing, err, r, "water.rivers", "smoothing", 4, 0, 32);
        s.river_area_m2 = area * region_area;
        s.full_area_m2 = full * region_area;
        s.width_m = width;
        s.depth_m = depth;
        s.bank_m = bank;
        s.bank_slope = bank_slope;
        s.manning = manning;
        s.smoothing = static_cast<std::uint32_t>(smoothing);
    }
    s.lake_min_depth_m = 1.0;
    s.lake_min_area_m2 = 2000.0;
    if (w.contains("lakes")) {
        const json& l = w["lakes"];
        if (!l.is_object()) {
            return err("'water.lakes' must be an object");
        }
        if (auto ok = only(err, l, "water.lakes",
                           {"count", "radius_m", "depth_m", "rise_m", "on", "spacing_m", "min_depth_m", "min_area_m2",
                            "border"});
            !ok) {
            return std::unexpected(ok.error());
        }
        VEACH_TRY_NUM(count, err, l, "water.lakes", "count", 0, 0, 64);
        VEACH_TRY_PAIR(radius, err, l, "water.lakes", "radius_m", (std::array<double, 2>{150.0, 300.0}), 1.0e5);
        VEACH_TRY_PAIR(depth, err, l, "water.lakes", "depth_m", (std::array<double, 2>{6.0, 12.0}), 1.0e3);
        VEACH_TRY_PAIR(rise, err, l, "water.lakes", "rise_m", (std::array<double, 2>{3.0, 8.0}), 1.0e3);
        VEACH_TRY_PAIR(on, err, l, "water.lakes", "on", (std::array<double, 2>{0.002, 0.05}), 4.0);
        VEACH_TRY_NUM(spacing, err, l, "water.lakes", "spacing_m", 1000.0, 0.0, 1.0e6);
        VEACH_TRY_NUM(min_depth, err, l, "water.lakes", "min_depth_m", 1.0, 0.0, 1.0e3);
        VEACH_TRY_NUM(min_area, err, l, "water.lakes", "min_area_m2", 2000.0, 0.0, 1.0e9);
        VEACH_TRY_NUM(border, err, l, "water.lakes", "border", 0.2, 0.0, 0.45);
        s.lakes = static_cast<std::uint32_t>(count);
        s.lake_radius_m = radius;
        s.lake_depth_m = depth;
        s.lake_rise_m = rise;
        s.lake_area_m2 = {on[0] * region_area, on[1] * region_area};
        s.lake_spacing_m = spacing;
        s.lake_min_depth_m = min_depth;
        s.lake_min_area_m2 = min_area;
        s.border = border;
    }
    return s;
}

}  // namespace

#undef VEACH_TRY_PAIR
#undef VEACH_TRY_NUM

namespace {

/// Where `feature` changes the input ground most: the largest |meters| on a latitude-longitude grid, then two finer
/// grids around the best. Ties keep the first found (canonical: the queries are). With `inland_m`, only where no
/// point on three rings out to that distance is open sea (`ocean`: below sea level and reaching the ocean; a dry basin
/// below sea level is land), so the region's rivers leave through its border, not into the sea: the best place that
/// passes, trying places in order of score.
Result<std::optional<dvec3>> place_of(const RegionError& err, const PlanetTerrain& input, const RealizedBody& body,
                                      const std::string& feature, const std::vector<std::string>& avoid,
                                      double inland_m, double coast_m, double max_latitude, double area_m,
                                      const std::function<bool(const dvec3&, double)>& ocean) {
    const auto names = input.features();
    if (std::find(names.begin(), names.end(), feature) == names.end()) {
        std::string list;
        for (const std::string& n : names) {
            list += (list.empty() ? "" : ", ") + n;
        }
        return err(std::format("'at' names '{}', which this body's terrain does not have", feature),
                   std::format("its features are {}", list));
    }
    const auto direction = [](double lat, double lon) {
        return dvec3{dmath::cos(lat) * dmath::cos(lon), dmath::sin(lat), -dmath::cos(lat) * dmath::sin(lon)};
    };
    const std::optional<double> sea = input.sea_level_m();
    const double relief = std::max(body.relief, 1.0);
    // Whether the ground is dry on rings of 12 points at a third, two thirds and all of inland_m around a place.
    const auto inland = [&](double lat, double lon) {
        if (!sea || !(inland_m > 0.0 || coast_m > 0.0)) {
            return true;
        }
        const bool by_sea = coast_m > 0.0;  // the opposite test: some point on the rings is open sea
        const double ring_m = by_sea ? coast_m : inland_m;
        const dvec3 up = direction(lat, lon);
        const dvec3 east{-dmath::sin(lon), 0.0, -dmath::cos(lon)};  // unit: d direction / d longitude
        const dvec3 north = math::cross(up, east);
        std::vector<dvec3> ring;
        for (int r = 1; r <= 3; ++r) {
            const double d = ring_m * r / 3.0;
            for (int k = 0; k < 12; ++k) {
                const double t = 2.0 * pi * k / 12.0;
                ring.push_back(
                    math::normalize(up * body.radius + east * (d * dmath::cos(t)) + north * (d * dmath::sin(t))) *
                    body.radius);
            }
        }
        const std::vector<TerrainPoint> points = input.query(ring);
        for (std::size_t k = 0; k < points.size(); ++k) {
            if (ocean(ring[k], points[k].height_m)) {
                return by_sea;
            }
        }
        return !by_sea;
    };
    // With area_m, each place is scored over a 5 x 5 grid across the middle 70 % of a square that side: the mean
    // change rather than the change at one point.
    const int grid = area_m > 0.0 ? 5 : 1;
    const auto best_of = [&](const std::vector<std::pair<double, double>>& places) {
        std::vector<dvec3> positions;
        positions.reserve(places.size() * static_cast<std::size_t>(grid * grid));
        for (const auto& [lat, lon] : places) {
            const dvec3 up = direction(lat, lon);
            const dvec3 east{-dmath::sin(lon), 0.0, -dmath::cos(lon)};
            const dvec3 north = math::cross(up, east);
            for (int a = 0; a < grid; ++a) {
                for (int b = 0; b < grid; ++b) {
                    const double x = grid == 1 ? 0.0 : (a / (grid - 1.0) - 0.5) * 0.7 * area_m;
                    const double y = grid == 1 ? 0.0 : (b / (grid - 1.0) - 0.5) * 0.7 * area_m;
                    positions.push_back(math::normalize(up * body.radius + east * x + north * y) * body.radius);
                }
            }
        }
        const std::vector<TerrainPoint> points = input.query(positions);
        std::vector<std::pair<double, std::size_t>> ranked;  // (-score, index): best first, ties by index
        for (std::size_t i = 0; i < places.size(); ++i) {
            // The feature's change, less what the features to avoid change there (a canyon on a plateau, not
            // through a range).
            double here = 0.0;
            double other = 0.0;
            const std::size_t first = i * static_cast<std::size_t>(grid * grid);
            for (std::size_t q = first; q < first + static_cast<std::size_t>(grid * grid); ++q) {
                for (const TerrainPoint::Contribution& c : points[q].features) {
                    if (c.feature == feature) {
                        here += std::fabs(c.meters);
                    } else if (std::find(avoid.begin(), avoid.end(), c.feature) != avoid.end()) {
                        other += std::fabs(c.meters);
                    }
                }
            }
            here /= grid * grid;
            other /= grid * grid;
            // Dry ground only (at the center): a landform the sea has drowned is not the one asked for.
            const TerrainPoint& center = points[first + static_cast<std::size_t>(grid * grid / 2)];
            const bool dry = !sea || center.height_m > *sea + 0.02 * relief;
            const bool latitude = std::fabs(places[i].first) <= max_latitude * pi / 180.0;
            if (dry && latitude && here > 0.0 && here - other > 0.0) {
                ranked.emplace_back(-(here - other), i);
            }
        }
        std::sort(ranked.begin(), ranked.end());
        for (const auto& [negative, i] : ranked) {
            if (inland(places[i].first, places[i].second)) {
                return std::pair{places[i], -negative};
            }
        }
        return std::pair{places.front(), -1.0};
    };
    std::vector<std::pair<double, double>> places;
    const double deg = pi / 180.0;
    for (int i = 0; i < 100; ++i) {
        const double lat = (-89.1 + 178.2 * i / 99.0) * deg;
        const int columns = std::max(8, static_cast<int>(200.0 * dmath::cos(lat)));
        for (int j = 0; j < columns; ++j) {
            places.emplace_back(lat, (-180.0 + 360.0 * (j + 0.5) / columns) * deg);
        }
    }
    auto [at, score] = best_of(places);
    if (!(score > 0.0)) {
        return std::nullopt;  // the feature shapes no dry ground on this body (its biome may not occur here)
    }
    for (const double span : {1.8 * deg, 0.25 * deg}) {
        places.clear();
        for (int a = -7; a <= 7; ++a) {
            for (int b = -7; b <= 7; ++b) {
                places.emplace_back(at.first + span * a / 7.0, at.second + span * b / 7.0);
            }
        }
        const auto [finer, finer_score] = best_of(places);
        if (finer_score > 0.0) {  // the coarse place itself passed: the finer grid holds it
            at = finer;
        }
    }
    return direction(at.first, at.second);
}

/// The region's map from the input ground and the eroded one: the change, faded to 0 over the border band (and 0 on
/// the outer two rings), the fade itself (the weight of the region's input params), the sediment and the flow; with
/// `detail.cliffs` (ADR 0142) also the eroded ground's slope (rise over run, central differences), faded the same:
/// where the cliffs' rock detail goes. Regions without it keep their four channels bit for bit.
Result<std::shared_ptr<const procgen::FieldMap>> map_of(const procgen::MapChart& chart, const ErosionRegionSpec& spec,
                                                        std::span<const float> input,
                                                        const procgen::ErosionResult& eroded,
                                                        const procgen::HydrologyResult* water, const WaterLook& look,
                                                        double datum_m, double cell_m) {
    const std::uint32_t n = spec.nodes;
    const double band = std::max(spec.blend * static_cast<double>(n - 1), 4.0);
    const bool cliffs = spec.detail.contains("cliffs");
    std::vector<procgen::FieldMap::Channel> ch(cliffs ? 5 : 4);
    ch[0].name = "delta";
    ch[1].name = "weight";
    ch[2].name = "sediment";
    ch[3].name = "flow";
    if (cliffs) {
        ch[4].name = "slope";
    }
    // Rivers and lakes (ADR 0148): the water's surface over the region's ground (positive: its depth; at most
    // -dry_m on land; outside -1), the surface above the datum (the sea level: what the drawn water's mesh reads),
    // the water's velocity along the chart's east and north, where the meter band calms near the water (outside 1),
    // and the banks' wetness (outside 0).
    const std::size_t first_water = ch.size();
    if (water != nullptr) {
        for (const char* name : {"water", "level", "flow_e", "flow_n", "calm", "bank"}) {
            ch.push_back({.name = name, .values = {}, .outside = 0.0f});
        }
        ch[first_water].outside = -1.0f;
        ch[first_water + 4].outside = 1.0f;
    }
    for (auto& c : ch) {
        c.values.resize(std::size_t{n} * n);
    }
    const std::span<const float> ground = water != nullptr ? std::span<const float>(water->ground) : eroded.height;
    const double cell_area = cell_m * cell_m;
    const double full = dmath::log2(static_cast<double>(n) * static_cast<double>(n));
    for (std::uint32_t j = 0; j < n; ++j) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::size_t k = std::size_t{j} * n + i;
            const double d = static_cast<double>(std::min(std::min(i, j), std::min(n - 1 - i, n - 1 - j)));
            const double x = std::clamp((d - 2.0) / (band - 2.0), 0.0, 1.0);
            const double t = d < 2.0 ? 0.0 : x * x * (3.0 - 2.0 * x);
            const double flow =
                std::clamp(dmath::log2(static_cast<double>(eroded.area[k]) / cell_area) / full, 0.0, 1.0);
            ch[0].values[k] = static_cast<float>(t * (static_cast<double>(ground[k]) - input[k]));
            ch[1].values[k] = static_cast<float>(t);
            ch[2].values[k] = static_cast<float>(t * eroded.sediment[k]);
            ch[3].values[k] = static_cast<float>(t * flow);
            if (cliffs) {
                const std::size_t i0 = i > 0 ? k - 1 : k;
                const std::size_t i1 = i + 1 < n ? k + 1 : k;
                const std::size_t j0 = j > 0 ? k - n : k;
                const std::size_t j1 = j + 1 < n ? k + n : k;
                const double gx = (static_cast<double>(eroded.height[i1]) - static_cast<double>(eroded.height[i0])) /
                                  (static_cast<double>(i1 - i0) * cell_m);
                const double gy = (static_cast<double>(eroded.height[j1]) - static_cast<double>(eroded.height[j0])) /
                                  (static_cast<double>((j1 - j0) / n) * cell_m);
                ch[4].values[k] = static_cast<float>(t * std::sqrt(gx * gx + gy * gy));
            }
            if (water != nullptr) {
                const double above = static_cast<double>(water->level[k]) - static_cast<double>(water->ground[k]);
                ch[first_water].values[k] = static_cast<float>(t * above - (1.0 - t));
                ch[first_water + 1].values[k] =
                    static_cast<float>(t * (static_cast<double>(water->level[k]) - datum_m));
                ch[first_water + 2].values[k] = static_cast<float>(t * water->flow_x[k]);
                ch[first_water + 3].values[k] = static_cast<float>(t * water->flow_y[k]);
                const double away = water->distance[k];
                const double c =
                    std::clamp((away - look.calm_m[0]) / std::max(look.calm_m[1] - look.calm_m[0], 1e-6), 0.0, 1.0);
                ch[first_water + 4].values[k] = static_cast<float>(1.0 - t * (1.0 - c * c * (3.0 - 2.0 * c)));
                const double b = look.banks_m > 0.0 ? std::clamp(1.0 - away / look.banks_m, 0.0, 1.0) : 0.0;
                ch[first_water + 5].values[k] = static_cast<float>(t * b * b);
            }
            if (t == 0.0) {
                for (auto& c : ch) {
                    c.values[k] = c.outside == 0.0f ? 0.0f : c.outside;  // not -0: the border holds it bit for bit
                }
            }
        }
    }
    return procgen::FieldMap::make(chart, std::move(ch));
}

struct Cached {
    std::shared_ptr<const procgen::FieldMap> map;
};

std::mutex& cache_mutex() {
    static std::mutex m;
    return m;
}
std::map<std::uint64_t, Cached>& memory_cache() {
    static std::map<std::uint64_t, Cached> cache;
    return cache;
}

}  // namespace

bool fixed_ids(std::string_view kind) {
    return kind == "space:continents@1" || kind == "space:basins@1" || kind == "space:detail@1";
}

Result<std::vector<ErodedRegion>> erode_regions(const StarSystem& system, const RealizedBody& body,
                                                const PlanetTypeSpec& type, const PlanetTerrain& input,
                                                const TerrainOptions& options) {
    std::vector<ErodedRegion> out;
    const double relief = std::max(body.relief, 1.0);
    // The cache: the caller's, else VEACH_CACHE_DIR's erosion folder (tests and tools share one), else memory only.
    std::filesystem::path cache = options.erosion_cache;
    if (cache.empty()) {
        if (const std::optional<std::string> dir = env("VEACH_CACHE_DIR"); dir && !dir->empty()) {
            cache = std::filesystem::path(*dir) / "erosion";
        }
    }
    // The body's sea level (ADR 0115: drawn from the planet features alone, so the same for the input and the final
    // terrain); none: no sea.
    const std::optional<double> sea_level = input.sea_level_m();
    const double sea_m = sea_level ? *sea_level : -std::numeric_limits<double>::infinity();
    // Rivers end at the sea: where the ground is below sea level and the ocean mask (on the input ground) has ocean.
    // A basin below sea level but cut off from the ocean is dry land.
    std::shared_ptr<const water::OceanMask> ocean;
    for (const ErosionRegionSpec& spec : type.erosion) {
        const std::string name = std::format("{}/erosion.{}", type.id, spec.id);
        if (!region_enabled(type, spec, options)) {
            continue;
        }
        const RegionError err{spec, type};
        const auto start = std::chrono::steady_clock::now();
        const double size_m = spec.size * relief;
        const double cell_m = size_m / static_cast<double>(spec.nodes - 1);
        if (!(size_m < 0.5 * body.radius)) {
            return err(std::format("'size' is {:.0f} m on a body of radius {:.0f} m", size_m, body.radius),
                       "a region is a patch of ground: keep its side under half the radius");
        }

        // The key: the generator, the body, the region's data and the input terrain (its graph and every map). The
        // cliffs' rock detail only adds the slope channel: its presence is in the key, its params (read when the
        // terrain is lowered) are not.
        json detail_key = spec.detail;
        if (detail_key.contains("cliffs")) {
            detail_key["cliffs"] = true;
        }
        json spec_json = {{"id", spec.id},
                                {"at", spec.at},
                                {"size", spec.size},
                                {"nodes", spec.nodes},
                                {"blend", spec.blend},
                                {"input", spec.input},
                                {"erosion", spec.erosion},
                                {"strata", strata_shape(spec)},
                                {"detail", detail_key},
                                {"exclude", spec.exclude},
                                {"avoid", spec.avoid},
                                {"inland", spec.inland},
                                {"max_latitude", spec.max_latitude},
                                {"seek", spec.seek_area ? "area" : "point"}};
        // Rivers and lakes (ADR 0148) and the coast condition only when set: regions without them keep their keys.
        if (spec.coast > 0.0) {
            spec_json["coast"] = spec.coast;
        }
        if (!spec.water.empty()) {
            spec_json["water"] = spec.water;
            spec_json["hydrology"] = hydrology_generator;
        }
        const std::uint64_t key =
            veach::hash(hash_id(generator), body.terrain_seed, hash_id(spec_json.dump()), input.terrain_hash(),
                        std::bit_cast<std::uint64_t>(relief), std::bit_cast<std::uint64_t>(body.radius),
                        std::bit_cast<std::uint64_t>(system.scale.s_p));
        ErodedRegion region{.spec = &spec, .map_name = "erosion." + spec.id, .map = nullptr, .info = {}};
        region.info.name = name;
        region.info.size_m = size_m;
        region.info.cell_m = cell_m;
        region.info.nodes = spec.nodes;
        region.info.key = key;
        const std::filesystem::path file =
            cache.empty() ? std::filesystem::path{} : cache / std::format("{}-{:016x}.vmap", spec.id, key);
        {
            std::lock_guard lock(cache_mutex());
            const auto it = memory_cache().find(key);
            if (it != memory_cache().end()) {
                region.map = it->second.map;
                region.info.source = "memory";
            }
        }
        if (region.map == nullptr && !file.empty() && std::filesystem::exists(file)) {
            auto loaded = procgen::load_field_map(file);
            if (loaded) {
                region.map = *loaded;
                region.info.source = "disk";
            } else {
                log::warn("space", "{}: the cached erosion is unreadable, generating it again: {}", name,
                          loaded.error().message);
            }
        }
        if (region.map == nullptr) {
            // Where, then the input ground on the grid.
            const auto open_sea = [&](const dvec3& p, double height_m) {
                if (!sea_level || height_m > sea_m || input.sea_frozen()) {
                    return false;
                }
                if (ocean == nullptr) {
                    ocean = std::make_shared<const water::OceanMask>(
                        ocean_mask(input, body, body.radius + sea_m, {}, options.jobs));
                }
                return ocean->kind[ocean->cell_of(p)] == water::OceanMask::ocean;
            };
            auto found = place_of(err, input, body, spec.at, spec.avoid, spec.inland * relief, spec.coast * relief,
                                  spec.max_latitude, spec.seek_area ? size_m : 0.0, open_sea);
            if (!found) {
                return std::unexpected(found.error());
            }
            if (!*found) {
                log::info("space", "{}: {} shapes no dry ground on {}; no region there", name, spec.at, body.name);
                continue;
            }
            const dvec3* at = &**found;
            const procgen::MapChart chart =
                procgen::MapChart::around({at->x, at->y, at->z}, cell_m / body.radius, spec.nodes, spec.nodes);
            std::vector<dvec3> positions(std::size_t{spec.nodes} * spec.nodes);
            for (std::uint32_t j = 0; j < spec.nodes; ++j) {
                for (std::uint32_t i = 0; i < spec.nodes; ++i) {
                    const auto d = chart.node_direction(i, j);
                    positions[std::size_t{j} * spec.nodes + i] = dvec3{d[0], d[1], d[2]} * body.radius;
                }
            }
            const std::vector<float> ground = input.heights(positions, options.jobs);
            std::vector<std::uint8_t> held(ground.size(), 0);
            if (sea_level && !input.sea_frozen()) {
                if (ocean == nullptr) {
                    ocean = std::make_shared<const water::OceanMask>(
                        ocean_mask(input, body, body.radius + sea_m, {}, options.jobs));
                }
                for (std::size_t k = 0; k < ground.size(); ++k) {
                    held[k] = ground[k] <= sea_m && ocean->kind[ocean->cell_of(positions[k])] == water::OceanMask::ocean
                                  ? 1
                                  : 0;
                }
            }
            const auto [lo, hi] = std::minmax_element(ground.begin(), ground.end());
            auto settings =
                settings_of(err, spec, relief, cell_m, *lo, *hi, veach::hash(body.terrain_seed, hash_id(name)),
                            veach::hash(body.terrain_seed, hash_id(beds_node(spec))));
            if (!settings) {
                return std::unexpected(settings.error());
            }
            const std::vector<std::uint8_t> outlets = held;
            settings->held = std::move(held);
            auto eroded = procgen::erode(ground, *settings, options.jobs);
            if (!eroded) {
                return err(eroded.error().message, eroded.error().hint);
            }
            std::optional<procgen::HydrologyResult> water;
            auto look = water_of(spec, type);
            if (!look) {
                return std::unexpected(look.error());
            }
            if (look->present) {
                auto hs = hydrology_of(spec, type, size_m, cell_m, sea_level ? sea_m : -1.0e30,
                                       veach::hash(body.terrain_seed, hash_id(name), hash_id("water")));
                if (!hs) {
                    return std::unexpected(hs.error());
                }
                hs->outlet = outlets;
                auto ran = procgen::hydrology(eroded->height, *hs);
                if (!ran) {
                    return err(ran.error().message, ran.error().hint);
                }
                water = std::move(*ran);
                if (const auto dump = env("VEACH_HYDRO_DUMP"); dump && !dump->empty()) {  // DEBUG(remove)
                    std::FILE* fp = std::fopen((*dump + "/" + spec.id + ".ppm").c_str(), "wb");
                    if (fp != nullptr) {
                        const std::uint32_t nn = spec.nodes;
                        std::fprintf(fp, "P6 %u %u 255\n", nn, nn);
                        const auto [glo, ghi] = std::minmax_element(water->ground.begin(), water->ground.end());
                        for (std::uint32_t jj = nn; jj-- > 0;) {
                            for (std::uint32_t ii = 0; ii < nn; ++ii) {
                                const std::size_t kk = std::size_t{jj} * nn + ii;
                                unsigned char px[3];
                                const double v = (water->ground[kk] - *glo) / std::max(*ghi - *glo, 1.0f);
                                const auto gray = static_cast<unsigned char>(40 + 200 * v);
                                px[0] = px[1] = px[2] = gray;
                                if (water->kind[kk] == 1) { px[0] = 0; px[1] = 220; px[2] = 255; }
                                if (water->kind[kk] == 2) { px[0] = 0; px[1] = 60; px[2] = 255; }
                                if (water->kind[kk] == 3) { px[0] = 0; px[1] = 0; px[2] = 90; }
                                std::fwrite(px, 1, 3, fp);
                            }
                        }
                        std::fclose(fp);
                    }
                }
                log::info("space", "{}: {} lakes ({} dug), {} river and {} lake nodes in {:.0f} ms", name,
                          water->lake_count, water->dug, water->river_nodes, water->lake_nodes, water->milliseconds);
            }
            auto map = map_of(chart, spec, ground, *eroded, water ? &*water : nullptr, *look,
                              sea_level ? sea_m : 0.0, cell_m);
            if (!map) {
                return std::unexpected(map.error());
            }
            region.map = *map;
            region.info.source = "generated";
            if (options.on_eroded) {
                const auto& c = chart.center;
                ErosionRegionInfo shown = region.info;
                shown.latitude_deg = dmath::asin(std::clamp(c[1], -1.0, 1.0)) * 180.0 / pi;
                shown.longitude_deg = dmath::atan2(-c[2], c[0]) * 180.0 / pi;
                options.on_eroded(shown, ground, eroded->height, eroded->sediment, eroded->area);
            }
            log::info("space",
                      "{}: eroded {} x {} nodes ({:.1f} m apart) in {:.0f} ms ({} iterations; depressions {:.0f}, "
                      "drainage {:.0f}, rivers {:.0f}, weathering {:.0f}, collapse {:.0f} ms)",
                      name, spec.nodes, spec.nodes, cell_m, eroded->milliseconds, settings->iterations,
                      eroded->phase_ms[0], eroded->phase_ms[1], eroded->phase_ms[2], eroded->phase_ms[3],
                      eroded->phase_ms[4]);
            if (!file.empty()) {
                if (auto saved = procgen::save_field_map(**map, file); !saved) {
                    log::warn("space", "{}: could not cache the erosion: {}", name, saved.error().message);
                }
            }
        }
        {
            std::lock_guard lock(cache_mutex());
            memory_cache()[key] = Cached{region.map};
        }
        const auto& c = region.map->chart().center;
        region.info.latitude_deg = dmath::asin(std::clamp(c[1], -1.0, 1.0)) * 180.0 / pi;
        region.info.longitude_deg = dmath::atan2(-c[2], c[0]) * 180.0 / pi;
        region.info.map_hash = region.map->hash();
        if (!file.empty()) {
            std::error_code ec;
            const auto bytes = std::filesystem::file_size(file, ec);
            region.info.file_bytes = ec ? 0 : static_cast<std::size_t>(bytes);
        }
        region.info.milliseconds =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        out.push_back(std::move(region));
    }
    return out;
}

}  // namespace veach::space::detail
