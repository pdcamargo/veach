#pragma once

// Canonical scatter placement (VCH-159, ADR 0124): which trees, bushes and rocks exist on a body and where, as a pure
// function of a seed, the scatter layers and the ground. Canonical code (ADR 0043): + - * /, sqrt, floor,
// veach::dmath and counter-based hashing only, so a harvest on one machine removes the same tree on every other one
// and on the server. Nothing here knows the ECS or the renderer: veach::runtime's ScatterModule places cells around
// the viewers on jobs and draws them (veach/runtime/scatter.hpp); the space toolbox fills the layers from biome scatter
// sets and samples its terrain (space/scatter.hpp).
//
// The body's sphere is cut into cells on the six faces of a cube (tangent-warped, so a cell is close to square and
// close to `cell_m` on a side everywhere). A layer lays a grid of slots `spacing_m` apart over each cell; each slot
// holds one candidate at a hashed spot inside it. A candidate survives with probability density x slot area x the
// layer's cluster noise (forests and clearings) x its weight at that point (the biome's rules and mask, from the
// sampler). Survivors pick an item, a size and a yaw from their hash. The instance id is the hash of the layer, the
// cell and the slot: stable, unique, and what an edit names.

#include <veach/core/math.hpp>

#include <array>
#include <compare>
#include <cstdint>
#include <span>
#include <vector>

namespace veach::nature {

/// A cell of a body's scatter grid: a cube face and a column and row on it.
struct ScatterCell {
    std::uint8_t face = 0;  ///< 0 +X, 1 -X, 2 +Y, 3 -Y, 4 +Z, 5 -Z
    std::int32_t i = 0;     ///< column, 0 .. cells_per_edge - 1
    std::int32_t j = 0;     ///< row
    friend auto operator<=>(const ScatterCell&, const ScatterCell&) = default;
};

struct ScatterCellHash {
    [[nodiscard]] std::size_t operator()(const ScatterCell& c) const noexcept;
};

/// The cells of one body. `cells_per_edge` follows from the radius and the cell size, so the grid is a pure function
/// of the two.
class ScatterGrid {
public:
    ScatterGrid() = default;
    /// About `cell_m` per cell at `radius_m` (at least one cell per face edge).
    ScatterGrid(double radius_m, double cell_m);

    [[nodiscard]] double radius_m() const { return radius_; }
    [[nodiscard]] std::int32_t cells_per_edge() const { return n_; }
    /// A cell's edge on the datum sphere, roughly (at the face's center).
    [[nodiscard]] double cell_m() const { return cell_m_; }

    /// The unit direction at face coordinates (u, v) in [-1, 1] (canonical).
    [[nodiscard]] math::dvec3 direction(std::uint8_t face, double u, double v) const;
    /// The point of cell `c` at (a, b) in [0, 1] across it.
    [[nodiscard]] math::dvec3 direction(const ScatterCell& c, double a, double b) const;
    /// The cell a direction falls in (not canonical at exact cell borders: use it to find cells, never to place).
    [[nodiscard]] ScatterCell cell_of(const math::dvec3& direction) const;
    /// Every cell whose center, on the sphere through `point`, is within `distance_m` (+ half a cell's diagonal) of
    /// `point` (body frame), nearest first: a reach along the ground at the point's height.
    [[nodiscard]] std::vector<ScatterCell> cells_near(const math::dvec3& point, double distance_m) const;

private:
    double radius_ = 1.0;
    double cell_m_ = 1.0;
    std::int32_t n_ = 1;
};

/// What a survivor may become: an item of its layer, picked by `weight`.
struct ScatterChoice {
    double weight = 1.0;
    std::array<double, 2> size_m{1.0, 1.0};  ///< the instance's size (its model's height is scaled to it)
    double align = 0.0;          ///< 0 upright (trees), 1 along the ground's normal (rocks), between: partly
    double sink_m = 0.0;         ///< how far below the ground its origin goes (a rock's buried part, a trunk's flare)
    std::uint32_t variants = 1;  ///< how many seeds of its model a layer shares
    // Footing (ADR 0141): 0 leaves an item placed as before (its hashes unchanged). With `footprint` above 0 the
    // ground under it is found on the sampler's distance field (ScatterSampler::distances), a spot with no solid
    // ground under it (a cave's mouth, an overhang) or no surface is skipped, and its origin goes down by the
    // footprint's drop across the slope, so its downhill side never shows air.
    double footprint = 0.0;      ///< the radius of what touches the ground, as a share of the size (a trunk ~0.03)
    double bury = 0.0;           ///< a share of the size added to sink_m (a rock's buried part, growing with it)
    double max_slope_deg = 0.0;  ///< none where the ground is steeper than this (0: no limit)
};

/// One scatter layer: a biome's scatter set, flattened.
struct ScatterLayer {
    std::uint64_t id = 0;    ///< stable: hash_id("<biome>/<set>"); instance ids and the slot hashes use it
    double density = 0.0;    ///< instances per square meter where the weight and the clusters are 1
    double spacing_m = 4.0;  ///< the slot grid: about the closest two instances come
    /// Clusters (forests and clearings, scree fields): a smooth noise of this wavelength; 0 for none.
    double cluster_m = 0.0;
    double cluster_cover = 0.5;  ///< the share of the land the clusters cover
    double cluster_edge = 0.15;  ///< how soft their edges are, in the noise's units
    double cluster_floor = 0.0;  ///< the density outside the clusters, as a fraction
    /// The layer id whose cluster noise this layer reads (0: its own): layers sharing it grow in the same forests.
    std::uint64_t cluster_id = 0;
    bool cluster_outside = false;  ///< grows outside the clusters (the clearings) and `cluster_floor` inside
    /// Ground cover (grass carpets, VCH-184): placed by place_cover, not place: dense clumps from a lattice of the
    /// sampler's answers (heights every 2 m, weights every 8 m), and items picked in patches `patch_m` wide so a
    /// field's color varies in drifts, not per clump. Visual tier: deterministic, but nothing gameplay reads.
    bool cover = false;
    double patch_m = 18.0;
    /// Ground cover drawn as tiles of grass blades (veach:blades@1, docs/specs/grass/spec.md): one tile per slot,
    /// `spacing_m` apart, abutting along the cell's lattice so the field is continuous; every slot with any weight
    /// gets its tile, and the weight (times `density`, at most 1) is the share of its blades that grow.
    bool tiles = false;
    std::vector<ScatterChoice> items;
};

/// A surface point the sampler weighs: where it is, its ground and its slope.
struct ScatterPoint {
    math::dvec3 direction{0.0, 1.0, 0.0};  ///< unit, body frame
    double radius_m = 0.0;                 ///< the ground's distance from the center
    math::dvec3 normal{0.0, 1.0, 0.0};     ///< the ground's normal
    double slope = 0.0;                    ///< 1 - cos(angle from up), as terrain rules read it
};

/// What placement asks the world. Canonical implementations only: the same answers on every platform.
class ScatterSampler {
public:
    virtual ~ScatterSampler() = default;
    ScatterSampler() = default;
    ScatterSampler(const ScatterSampler&) = delete;
    ScatterSampler& operator=(const ScatterSampler&) = delete;
    ScatterSampler(ScatterSampler&&) = delete;
    ScatterSampler& operator=(ScatterSampler&&) = delete;

    /// The ground's distance from the center along each unit direction.
    virtual void radii(std::span<const math::dvec3> directions, std::span<double> out) const = 0;
    /// Each layer's weight (0 to 1: its rules times its biome's mask) at each point of cell `cell`:
    /// out[point * layer_count + layer].
    virtual void weights(const ScatterCell& cell, std::span<const ScatterPoint> points, std::size_t layer_count,
                         std::span<double> out) const = 0;
    /// The signed distance to the ground at body-frame points (negative inside rock, about meters near the surface):
    /// what an item's footing refines its ground on. False when the sampler has no such field (footing then keeps
    /// the radii's ground).
    virtual bool distances(std::span<const math::dvec3> /*points*/, std::span<double> /*out*/) const { return false; }
};

/// A placed instance.
struct ScatterInstance {
    std::uint64_t id = 0;  ///< hash(seed, layer id, cell, slot): what edits name
    std::uint32_t layer = 0;
    std::uint32_t item = 0;
    std::uint32_t variant = 0;
    math::dvec3 position{0.0};                           ///< body frame: the origin of its model
    std::array<double, 4> rotation{0.0, 0.0, 0.0, 1.0};  ///< quaternion x y z w, body frame
    double size_m = 1.0;
    math::dvec3 up{0.0, 1.0, 0.0};  ///< the radial up there
    double weight = 1.0;            ///< a grass tile (ScatterLayer::tiles): the share of its blades that grow
    /// How far the canonical ground lies above the origin, along `up` (its total sink): what a renderer moves the
    /// instance by to sit it on a coarser drawn ground (visual only). Not hashed: it follows from the rest.
    double sink_m = 0.0;
};

/// Every instance of every layer in `cell`, in a fixed order (layer, then slot). Pure and thread-safe.
[[nodiscard]] std::vector<ScatterInstance> place(const ScatterGrid& grid, const ScatterCell& cell,
                                                 std::span<const ScatterLayer> layers, const ScatterSampler& sampler,
                                                 std::uint64_t seed);

/// The ground cover of layer `layer` (a `cover` layer) in `cell`: one candidate per slot, its ground and weight from
/// lattices over the cell (bilinear), so a cell of tens of thousands of clumps costs about a thousand samples.
/// Pure and thread-safe.
[[nodiscard]] std::vector<ScatterInstance> place_cover(const ScatterGrid& grid, const ScatterCell& cell,
                                                       std::span<const ScatterLayer> layers, std::uint32_t layer,
                                                       const ScatterSampler& sampler, std::uint64_t seed);

/// One tree of a far region (the far tier, HLOD): where a tree of `item`'s `variant` stands for the trees around it,
/// drawn as that model's impostor (ADR 0149).
struct CanopyBlob {
    math::dvec3 base{0.0};  ///< body frame, on the ground
    math::dvec3 up{0.0, 1.0, 0.0};
    double height_m = 1.0;  ///< the tree's size (the item's size_m)
    double radius_m = 1.0;  ///< the crown's horizontal radius, widened for the trees it stands for
    std::uint32_t layer = 0;
    std::uint32_t item = 0;
    std::uint32_t variant = 0;  ///< which of the item's variants
    double yaw = 0.0;           ///< radians about `up`
    double widen = 1.0;         ///< trees this one stands for where the weight is 1, at least 1
};

/// The canopy of region `region` of a coarse grid (hundreds of meters a cell): the layers' tall items (`min_size_m`
/// and up) on a slot grid about 1.6 x their spacing, each crown widened for the trees it stands for, the ground and
/// weights from lattices over the region. Visual tier (deterministic, never read by gameplay): what the far tier draws
/// instead of placing every tree. Pure and thread-safe.
[[nodiscard]] std::vector<CanopyBlob> place_canopy(const ScatterGrid& regions, const ScatterCell& region,
                                                   std::span<const ScatterLayer> layers, const ScatterSampler& sampler,
                                                   std::uint64_t seed, double min_size_m = 5.0);

/// Integer-only hash of placed instances (ids, choices and every double's bits): what the tests commit.
[[nodiscard]] std::uint64_t instances_hash(std::span<const ScatterInstance> instances);

/// The layer's cluster value at a body-frame point, 0 to 1 (1 deep inside a cluster; cluster_floor outside).
[[nodiscard]] double cluster_at(const ScatterLayer& layer, std::uint64_t seed, const math::dvec3& point);

}  // namespace veach::nature
