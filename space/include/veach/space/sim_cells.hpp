#pragma once

// veach: canonical
// A body's simulation cells (ADR 0057): the cube-sphere quadtree of ADR 0050's surface keys at level 5, 6,144 cells
// per body at every scale (a cell is about 290 km across at s = 1 and 2.9 km at s = 0.01). Cell ids are save keys:
// changing the level, the face layout or the projection is a save migration (ADR 0055).
//
// The projection is gnomonic (a direction's face is its largest axis; u and v are the other two over it), with
// SP-07's face layout (docs/research/spikes/seams-sweep.md), so the mapping is + − × ÷ and √ only. Cells near a
// face's corners cover about a fifth of the area of those at its center.

#include <veach/core/math.hpp>

#include <array>
#include <cstdint>

namespace veach::space {

inline constexpr std::uint32_t sim_cell_level = 5;
inline constexpr std::uint32_t sim_cells_per_edge = 1u << sim_cell_level;  ///< 32
inline constexpr std::uint32_t sim_cell_count = 6u * sim_cells_per_edge * sim_cells_per_edge;

/// One cell: its face (0 to 5: +X, −X, +Y, −Y, +Z, −Z) and its column i (along u) and row j (along v).
struct SimCell {
    std::uint32_t face = 0;
    std::uint32_t i = 0;
    std::uint32_t j = 0;

    /// 0 to 6,143: face-major, then row, then column.
    [[nodiscard]] constexpr std::uint32_t index() const {
        return (face * sim_cells_per_edge + j) * sim_cells_per_edge + i;
    }
    [[nodiscard]] static constexpr SimCell of_index(std::uint32_t index) {
        return {index / (sim_cells_per_edge * sim_cells_per_edge), index % sim_cells_per_edge,
                (index / sim_cells_per_edge) % sim_cells_per_edge};
    }
    /// ADR 0050's SurfaceKey: face (3 bits), level (5), then u and v (28 bits each) at the cell's level.
    [[nodiscard]] constexpr std::uint64_t key() const {
        return (std::uint64_t{face} << 61) | (std::uint64_t{sim_cell_level} << 56) | (std::uint64_t{i} << 28) |
               std::uint64_t{j};
    }
    friend constexpr bool operator==(const SimCell&, const SimCell&) = default;
};

/// A face's center and the axes u and v run along: d = center + u·eu + v·ev, u and v in [−1, 1].
struct CubeFace {
    math::dvec3 center, eu, ev;
};
inline constexpr std::array<CubeFace, 6> cube_faces{{
    {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
    {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
    {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},
    {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
    {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},
    {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}},
}};

/// Where a direction falls on the cube: its face and u, v in [−1, 1].
struct FacePoint {
    std::uint32_t face = 0;
    double u = 0.0;
    double v = 0.0;
};
/// Any nonzero direction (it need not be unit length).
[[nodiscard]] FacePoint face_point(const math::dvec3& direction);
/// The unit direction at (face, u, v); u and v may lie outside [−1, 1] (past the face's edge, toward its neighbor).
[[nodiscard]] math::dvec3 face_direction(std::uint32_t face, double u, double v);

/// The cell holding a direction.
[[nodiscard]] SimCell sim_cell_of(const math::dvec3& direction);
/// The unit direction through a cell's center.
[[nodiscard]] math::dvec3 sim_cell_center(SimCell cell);

/// A smooth reading of a per-cell value at a direction: the four cell centers around it and their bilinear weights
/// on its face. Centers past the face's edge are the neighboring face's cells under them, so the weights blend across
/// edges as well (the seam left is the change of projection, not a jump to the edge cell's value).
struct CellBlend {
    std::array<std::uint32_t, 4> cells{};  ///< indices
    std::array<double, 4> weights{};       ///< sum to 1
};
[[nodiscard]] CellBlend sim_cell_blend(const math::dvec3& direction);

}  // namespace veach::space
