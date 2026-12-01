#pragma once

// Erosion regions of a body's terrain (ADR 0118; biome_terrain.cpp builds the terrain around them).

#include <veach/procgen/field_map.hpp>
#include <veach/space/biomes.hpp>

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace veach::space::detail {

/// One region, eroded: its map (channels delta, weight, sediment, flow; 0 outside) and where it is.
struct ErodedRegion {
    const ErosionRegionSpec* spec = nullptr;
    std::string map_name;  ///< what veach:map@1 nodes name it: "erosion.<id>"
    std::shared_ptr<const procgen::FieldMap> map;
    ErosionRegionInfo info;
};

/// A region's beds (its "strata"): the column the erosion runs over and the veach:strata@1 node that sharpens the
/// eroded ground with the same beds (its id seeds both: beds_node()).
struct Beds {
    double thickness_m = 0.0;
    std::array<double, 2> cliff{};  ///< the hard share of a bed, drawn per bed in this range
    double bench = 0.2;             ///< the soft part's slope share (veach:strata@1's bench)
};
[[nodiscard]] Result<Beds> beds_of(const ErosionRegionSpec& spec, const PlanetTypeSpec& type, double relief);

/// The colors of a region's beds (its "strata": {"colors": ...}, ADR 0122): formations from the plateau down, each a
/// run of beds of one color, the list repeating below. Display data: not part of the erosion's cache key.
struct StrataColors {
    struct Formation {
        math::vec3 color{0.5f};         ///< linear
        std::array<int, 2> beds{1, 1};  ///< how many beds, drawn per run
    };
    std::vector<Formation> formations;  ///< empty: the region's beds have no colors
    float soft = 0.85f;                 ///< the soft part of a bed (under its cliff) is this much darker
    float vary = 0.08f;                 ///< each bed's brightness varies by up to this, either way
};
[[nodiscard]] Result<StrataColors> strata_colors_of(const ErosionRegionSpec& spec, const PlanetTypeSpec& type);
/// The region's strata without their colors: what the erosion and the terrain's shape depend on.
[[nodiscard]] nlohmann::json strata_shape(const ErosionRegionSpec& spec);
[[nodiscard]] inline std::string beds_node(const ErosionRegionSpec& spec) {
    return "erosion/" + spec.id + "/beds";
}

/// How a region's rivers and lakes (its "water", ADR 0149) touch the terrain around them: where the meter band calms
/// near the water, how far the banks are wet and how much wetter they make the ground. Part of the cache key (the
/// water's channels are made from it).
struct WaterLook {
    bool present = false;                      ///< the region has water (its map has the water channels)
    std::array<double, 2> calm_m{15.0, 60.0};  ///< the meter band is off within the first, whole past the second
    double banks_m = 40.0;                     ///< the banks are wet this far from the water
    double wetness = 0.5;                      ///< added to the moisture on the banks (greener, reeds)
};
[[nodiscard]] Result<WaterLook> water_of(const ErosionRegionSpec& spec, const PlanetTypeSpec& type);

/// Whether a region is on: neither it ("<type>/erosion.<id>"), nor the feature it is placed at, nor that feature's
/// biome is switched off.
[[nodiscard]] inline bool region_enabled(const PlanetTypeSpec& type, const ErosionRegionSpec& spec,
                                         const TerrainOptions& options) {
    return !options.disabled_features.contains(type.id + "/erosion." + spec.id) &&
           !options.disabled_features.contains(spec.at) &&
           !options.disabled_biomes.contains(spec.at.substr(0, spec.at.find('/')));
}

/// The feature kinds whose nodes have fixed ids (the planetary band): they cannot be lowered twice, so no region may
/// override their params.
[[nodiscard]] bool fixed_ids(std::string_view kind);

/// Erodes every region of `type` not switched off in `options`, starting from `input`: the body's terrain with every
/// region's input params. Each region is read from the memory or disk cache when its key matches, else sampled,
/// eroded and cached. biome.invalid names the region when its data is out of range.
[[nodiscard]] Result<std::vector<ErodedRegion>> erode_regions(const StarSystem& system, const RealizedBody& body,
                                                              const PlanetTypeSpec& type, const PlanetTerrain& input,
                                                              const TerrainOptions& options);

}  // namespace veach::space::detail
