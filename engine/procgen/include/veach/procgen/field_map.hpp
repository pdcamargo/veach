#pragma once

// Field maps (VCH-175, docs/adr/0118-terrain-from-generated-erosion-maps.md): gridded data on a patch of a body's
// sphere that a field program reads through veach:map@1. A generator computes the data once (an erosion simulation,
// for one), keeps it in a cache, and every sample of the program reads it back the same way on every machine:
// a field program stays a pure function of position given its maps (ADR 0074 rule 1).
//
// The chart is a gnomonic (tangent-plane) projection around a center direction: a direction d lands at
// (d . east, d . north) / (d . center), in units of the tangent plane at distance 1. Grid node (i, j) sits at
// ((i - (width - 1) / 2) cell, (j - (height - 1) / 2) cell). Samples are a uniform cubic B-spline of the nodes:
// smooth (C2, no creases at cell edges), never outside the range of the 16 nodes around them, so a box's range is
// the min and max of the nodes its footprint touches (a pyramid answers that in a few lookups).
//
// Outside the grid a sample is the channel's `outside` value: every channel's outer two rings of nodes must hold it,
// so the map fades into the program around it with no seam.
//
// Canonical (ADR 0043): + - * / and sqrt in double, in a fixed order, from float nodes.

#include <veach/core/error.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace veach::procgen {

/// Where a map lies on the sphere.
struct MapChart {
    std::array<double, 3> center{0.0, 0.0, 1.0};  ///< unit
    std::array<double, 3> east{1.0, 0.0, 0.0};    ///< unit, orthogonal to center
    std::array<double, 3> north{0.0, 1.0, 0.0};   ///< unit, orthogonal to both
    double cell = 0.0;                            ///< node spacing on the tangent plane (radians near the center)
    std::uint32_t width = 0;                      ///< nodes along east
    std::uint32_t height = 0;                     ///< nodes along north

    /// The chart around a direction, east and north from the body's +Y spin axis (at a pole, +X is east).
    [[nodiscard]] static MapChart around(const std::array<double, 3>& unit_direction, double cell, std::uint32_t width,
                                         std::uint32_t height);
    /// The unit direction of node (i, j).
    [[nodiscard]] std::array<double, 3> node_direction(double i, double j) const;
};

/// One map: a chart and named channels of width * height floats, row-major (j rows of i), shared and immutable.
class FieldMap {
public:
    struct Channel {
        std::string name;
        std::vector<float> values;  ///< width * height, row-major
        float outside = 0.0f;       ///< the value outside the grid; the outer two rings must hold it
    };

    /// Fails with procgen.map_invalid when the chart is degenerate, a channel's size is wrong, a value is not finite
    /// or a channel's border rings differ from its outside value.
    [[nodiscard]] static Result<std::shared_ptr<const FieldMap>> make(MapChart chart, std::vector<Channel> channels);

    [[nodiscard]] const MapChart& chart() const { return chart_; }
    [[nodiscard]] std::size_t channel_count() const { return channels_.size(); }
    [[nodiscard]] const Channel& channel(std::size_t c) const { return channels_[c]; }
    /// The channel's index, or -1.
    [[nodiscard]] std::ptrdiff_t find(std::string_view name) const;

    /// The B-spline value at a unit direction (the outside value beyond the grid). Canonical.
    [[nodiscard]] double sample(std::size_t channel, const std::array<double, 3>& unit_direction) const;
    /// Every sample within `angle` radians of a unit direction lies in the returned [lo, hi] (exact, before the
    /// float rounding of the program's register).
    [[nodiscard]] std::array<double, 2> range(std::size_t channel, const std::array<double, 3>& unit_direction,
                                              double angle) const;
    /// [lo, hi] of every sample anywhere.
    [[nodiscard]] std::array<double, 2> bounds(std::size_t channel) const;
    /// |sample(d1) - sample(d2)| <= lipschitz * angle(d1, d2), radians.
    [[nodiscard]] double lipschitz(std::size_t channel) const { return lipschitz_[channel]; }
    /// Hash of the chart and every channel's name, outside value and bits: the map's identity.
    [[nodiscard]] std::uint64_t hash() const { return hash_; }

    FieldMap() = default;

private:
    struct Level {
        std::uint32_t w = 0, h = 0;
        std::vector<float> lo, hi;  ///< per block of 2^level nodes a side
    };
    MapChart chart_;
    std::vector<Channel> channels_;
    std::vector<std::vector<Level>> pyramid_;  ///< per channel; level 0 is the nodes
    std::vector<double> lipschitz_;
    double max_angle_ = 0.0;  ///< the farthest node's angle from the center
    std::uint64_t hash_ = 0;
};

/// Writes a map to a file (a cache: little-endian floats, the chart, the channels, the map's hash last), atomically:
/// to a temporary name, then renamed. Fails with core.io_failed.
[[nodiscard]] Result<> save_field_map(const FieldMap& map, const std::filesystem::path& path);
/// Reads a file save_field_map wrote, checking its format and hash. core.io_failed when absent or unreadable,
/// procgen.map_invalid when truncated or from another format (delete it: it is generated again).
[[nodiscard]] Result<std::shared_ptr<const FieldMap>> load_field_map(const std::filesystem::path& path);

/// A map a field program can read by name (BodyConstants::maps).
struct NamedMap {
    std::string name;
    std::shared_ptr<const FieldMap> map;
};

}  // namespace veach::procgen
