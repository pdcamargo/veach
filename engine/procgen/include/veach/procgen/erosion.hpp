#pragma once

// Erosion of a heightfield (VCH-175, docs/adr/0118-terrain-from-generated-erosion-maps.md): run once when a world is
// generated, its result cached and read back by field programs as a map (field_map.hpp). Generic: a grid of heights
// in meters, rock layers by absolute height, and the processes that shape real relief:
//
// - Rivers (detachment-limited stream power, Braun and Willett 2013): each node drains to its steepest neighbor;
//   water gathers down the drainage tree (drainage area A); a river lowers its bed by incision * erodibility *
//   sqrt(A) * slope per iteration, solved implicitly down the tree, so a channel never cuts below the node it drains
//   to. Depressions are filled to their spill point (priority flood): lakes become flats of sediment.
// - Weathering: steep rock wears back by weathering * slope per iteration, soft layers faster than hard, and the debris
//   falls to the node below as sediment. Soft beds under a hard one retreat and undercut it.
// - Collapse (thermal erosion): wherever a face is steeper than its material stands (a hard bed's cliff, a soft
//   bed's slope, loose debris at its angle of repose) the excess slides down as sediment: cliffs in hard beds, slopes
//   in soft ones, talus aprons at their feet.
// - Rivers carry sediment away easily (sediment_erodibility), so canyon floors stay open; sediment shields the rock
//   under it from weathering.
// - Optionally (ADR 0119): water spreads to every lower neighbor (multiple flow directions), so a plateau's sheetwash
//   gathers into a few hollows instead of running down the grid's eight directions in parallel rills; and gentle
//   ground creeps (hillslope diffusion), which fills small rills faster than water cuts them, so only channels that
//   gather enough water grow: the spacing of side canyons comes from the two rates, not from the grid.
//
// Nodes on the grid's border ring and below base_level_m (the sea) are held at their heights: rivers leave through
// them. Canonical (ADR 0043): double + - * / sqrt in a fixed order; the parallel steps compute every node from the
// previous state and gather in a fixed neighbor order, so the result is the same bits on any number of threads and on
// every machine.

#include <veach/core/error.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace veach {
class JobSystem;
}

namespace veach::procgen {

/// A rock layer of a column, from bottom_m (absolute height, m) up to the next layer's bottom. Below the first layer,
/// the first; above the last, the last.
struct Stratum {
    double bottom_m = 0.0;
    double erodibility = 1.0;  ///< multiplies ErosionSettings::incision: rivers cut soft rock faster
    double weathering = 1.0;   ///< multiplies ErosionSettings::weathering: soft rock wears back faster
    double talus = 1.5;        ///< the steepest slope (rise over run) it stands at before it collapses
};

struct ErosionSettings {
    std::uint32_t width = 0;  ///< nodes along x (rows are y)
    std::uint32_t height = 0;
    double cell_m = 1.0;  ///< node spacing, meters
    std::uint32_t iterations = 200;
    /// Stream power per iteration: a river lowers its bed by incision * erodibility * sqrt(A / m^2) * slope meters,
    /// A its drainage area.
    double incision = 1.0e-3;
    double channel_area_m2 = 0.0;  ///< rivers cut only where the drainage area is at least this
    /// Rock wears back by weathering * stratum weathering * slope meters per iteration (at most a quarter cell), the
    /// slope less weathering_slope.
    double weathering = 0.0;
    double weathering_slope = 0.0;  ///< faces gentler than this (soil-covered) do not weather; above, by the excess
    /// How much of the debris a node sheds each iteration also leaves the sediment pile and moves on (0 to 1).
    double talus_rate = 0.5;
    std::uint32_t talus_steps = 2;      ///< collapse passes per iteration
    double sediment_talus = 0.6;        ///< loose debris's angle of repose (tan): 31 degrees
    double sediment_erodibility = 4.0;  ///< rivers move sediment this much faster than rock of erodibility 1
    double shield_m = 2.0;              ///< sediment this thick halves the weathering of the rock under it
    double sediment_decay = 0.0;        ///< the share of each node's sediment that leaves per iteration (0 to 1)
    double uplift_m = 0.0;              ///< per iteration, every free node (times `uplift` per node when given)
    std::vector<float> uplift;          ///< optional, width * height multipliers of uplift_m
    /// Nodes at or below it are held (the sea: rivers end there).
    double base_level_m = -std::numeric_limits<double>::infinity();
    std::vector<Stratum> strata;     ///< sorted by bottom_m; empty: one layer of the defaults
    std::vector<std::uint8_t> held;  ///< optional, width * height: nonzero nodes keep their heights (outlets)
    /// Recompute receivers, the drainage tree and areas every this many iterations (between, the last ones stand:
    /// they change little from one iteration to the next). Every flood recomputes them.
    std::uint32_t drainage_every = 1;
    std::uint32_t flood_every = 8;  ///< fill depressions every this many iterations (and before the first)
    /// Depressions with a lower way out (the open border, or a held node below them) drain by cutting that way down
    /// (a river through a barrier, a talus dam) instead of filling; only those below every outlet fill (lakes).
    bool breach = true;
    double roughness_m = 0.0;  ///< +- half this of noise on the free nodes, from `seed`: channels branch
    std::uint64_t seed = 0;
    /// Drainage area by multiple flow directions (Quinn et al. 1991): each node's water splits to all its lower
    /// neighbors by slope times contour length. Rivers still cut toward the steepest one. False: all of it to the
    /// steepest (D8), whose channels follow the grid's eight directions.
    bool multiple_flow = false;
    /// Hillslope creep per iteration: each node moves toward its neighbors by diffusion times their height
    /// differences (cardinal neighbors whole, diagonal half; at most 0.15, the stable limit), only across slopes
    /// gentler than diffusion_slope: cliffs stand, soil-mantled ground rounds and small rills fill.
    double diffusion = 0.0;
    double diffusion_slope = 0.5;
};

struct ErosionResult {
    std::vector<float> height;    ///< eroded, meters
    std::vector<float> sediment;  ///< loose material on top (talus, alluvium, lake fill), meters
    std::vector<float> area;      ///< drainage area through each node at the end, m^2
    double milliseconds = 0.0;    ///< wall-clock time (not canonical, for reports)
    /// The same per process: depressions, drainage (receivers, tree, area), rivers, weathering, collapse.
    std::array<double, 5> phase_ms{};
};

/// Erodes `height` (width * height values, row-major). Fails with procgen.map_invalid when the grid or a setting is
/// out of range. `jobs` (optional) runs the per-node steps in parallel; the result is the same bits without it.
[[nodiscard]] Result<ErosionResult> erode(std::span<const float> height, const ErosionSettings& settings,
                                          JobSystem* jobs = nullptr);

/// Hash of a result's height, sediment and area bits (tests commit it: the same on every platform).
[[nodiscard]] std::uint64_t erosion_hash(const ErosionResult& result);

}  // namespace veach::procgen
