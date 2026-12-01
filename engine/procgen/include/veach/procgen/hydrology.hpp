#pragma once

// Rivers and lakes on a heightfield (VCH-155, docs/adr/0148-lakes-and-rivers-from-drainage.md): run once at
// generation over an eroded region (erosion.hpp), its result cached with the region's map. Generic: a grid of heights
// in meters, the nodes where water leaves (the sea, the border), and the rules of where water stands and runs:
//
// - Drainage: a priority flood from the outlets (Barnes, Lehman and Mulla 2014) gives every node the filled surface
//   (the lowest level water can drain from it at) and the node it drains to; flats and filled hollows are crossed
//   breadth first, so their paths are straight. Water gathers down that tree (the drainage area).
// - Lakes: depressions at least `lake_min_depth_m` deep and `lake_min_area_m2` large fill with water to their spill
//   level; smaller hollows fill with sediment (flats). `lakes` more are made where none would stand: basins dug on
//   valley floors (a glacial or landslide hollow) whose water then fills to the spill, so the shore follows the
//   valley's contours and the river runs in at one end and out at the other.
// - Rivers: where the drainage area reaches `river_area_m2`, a channel along the drainage path, its centerline
//   smoothed, as wide and deep as the area says (hydraulic geometry: both grow as its square root), its surface a
//   little below the ground it runs through, falling downstream and never below the water it runs into. The ground is
//   cut to the channel's profile and to banks at `bank_slope`; flow speed by Manning's formula from the surface's
//   slope and the depth.
// - Around the water: each dry node knows its distance to the nearest water and that water's level (below its own
//   ground), so a surface drawn at the level never shows above the land, and the water's flow extends past its edge.
//
// Canonical (ADR 0043): double + - * / sqrt and veach::dmath in a fixed order, the flood popping by (height, index);
// the same bits on every machine.

#include <veach/core/error.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace veach::procgen {

struct HydrologySettings {
    std::uint32_t width = 0;  ///< nodes along x (rows are y)
    std::uint32_t height = 0;
    double cell_m = 1.0;  ///< node spacing, meters
    /// Optional, width * height: nonzero nodes are outlets (the open sea: water leaves there, none stands inland of
    /// it). The border ring always is.
    std::vector<std::uint8_t> outlet;
    double sea_level_m = -std::numeric_limits<double>::infinity();  ///< a river ends at the sea no lower than this

    // Rivers.
    double river_area_m2 = 0.0;                ///< a river starts where the drainage area reaches this (0: no rivers)
    double full_area_m2 = 0.0;                 ///< the area at which a river is `width_m[1]` wide and `depth_m[1]` deep
    std::array<double, 2> width_m{6.0, 40.0};  ///< the narrowest and widest
    std::array<double, 2> depth_m{0.8, 4.0};
    double bank_m = 0.8;          ///< a river's surface lies this far below the ground it runs through (at full width)
    double bank_slope = 0.35;     ///< the steepest a cut bank stands (rise over run)
    double manning = 0.035;       ///< the channel's roughness (Manning's n)
    std::uint32_t smoothing = 4;  ///< passes over each river's centerline

    // Lakes.
    double lake_min_depth_m = 1.0;  ///< a depression this deep, or deeper, holds a lake
    double lake_min_area_m2 = 0.0;  ///< and this large
    std::uint32_t lakes = 0;        ///< basins dug on valley floors
    std::array<double, 2> lake_radius_m{150.0, 300.0};
    std::array<double, 2> lake_depth_m{6.0, 12.0};  ///< a dug basin's floor under its water's surface
    std::array<double, 2> lake_rise_m{3.0, 8.0};     ///< its surface over the valley floor (a dam holds it)
    /// The drainage area of the valley floor a dug basin sits on: [lo, hi], m^2.
    std::array<double, 2> lake_area_m2{0.0, std::numeric_limits<double>::infinity()};
    double lake_spacing_m = 1000.0;  ///< between dug basins, center to center
    double border = 0.15;            ///< the share of each side next to the border where no basin is dug

    double dry_m = 0.2;          ///< on dry ground near water the level is at least this far below it
    double dry_reach_m = 60.0;   ///< farther from water than this, the level is 5 m under the ground
    std::uint64_t seed = 0;
};

struct HydrologyResult {
    enum Kind : std::uint8_t { dry = 0, river = 1, lake = 2, outlet = 3 };
    std::vector<float> ground;  ///< the ground after: channels and dug basins cut, small hollows filled, meters
    /// The water's surface, meters. On dry nodes the nearest water's where that lies at least dry_m under the
    /// node's ground (a bank) and within dry_reach_m; elsewhere 5 m under the ground.
    std::vector<float> level;
    std::vector<float> flow_x;    ///< the water's velocity along +x, m/s (dry nodes: the nearest water's)
    std::vector<float> flow_y;    ///< along +y
    std::vector<float> distance;  ///< to the nearest water node, meters (0 in the water; 1e9 with none)
    std::vector<float> area;      ///< drainage area, m^2
    std::vector<std::uint8_t> kind;
    std::uint32_t lake_count = 0;  ///< lakes standing (dug or found)
    std::uint32_t dug = 0;         ///< basins dug
    std::uint32_t river_nodes = 0;
    std::uint32_t lake_nodes = 0;
    double milliseconds = 0.0;  ///< wall-clock (not canonical, for reports)
};

/// Rivers and lakes on `height` (width * height values, row-major). Fails with procgen.map_invalid when the grid or a
/// setting is out of range.
[[nodiscard]] Result<HydrologyResult> hydrology(std::span<const float> height, const HydrologySettings& settings);

/// Hash of a result's ground, level, flow, distance and kind bits (tests commit it: the same on every platform).
[[nodiscard]] std::uint64_t hydrology_hash(const HydrologyResult& result);

}  // namespace veach::procgen
