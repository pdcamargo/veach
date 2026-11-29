#pragma once

// Erosion regions of a body's terrain (ADR 0115; biome_terrain.cpp builds the terrain around them).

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
[[nodiscard]] inline std::string beds_node(const ErosionRegionSpec& spec) {
    return "erosion/" + spec.id + "/beds";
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
