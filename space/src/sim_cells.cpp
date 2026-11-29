// veach: canonical (sim_cells.hpp): + − × ÷ and √ only.
#include <veach/space/sim_cells.hpp>

#include <algorithm>
#include <cmath>

namespace veach::space {

namespace {

std::uint32_t cell_index_along(double t) {
    const double x = std::floor((t + 1.0) * 0.5 * static_cast<double>(sim_cells_per_edge));
    return static_cast<std::uint32_t>(std::clamp(x, 0.0, static_cast<double>(sim_cells_per_edge - 1)));
}

}  // namespace

FacePoint face_point(const math::dvec3& d) {
    std::uint32_t best = 0;
    double best_dot = -1e300;
    for (std::uint32_t f = 0; f < 6; ++f) {
        const double dot = math::dot(d, cube_faces[f].center);
        if (dot > best_dot) {
            best_dot = dot;
            best = f;
        }
    }
    const CubeFace& face = cube_faces[best];
    return {best, math::dot(d, face.eu) / best_dot, math::dot(d, face.ev) / best_dot};
}

math::dvec3 face_direction(std::uint32_t face, double u, double v) {
    const CubeFace& f = cube_faces.at(face);
    const math::dvec3 d = f.center + f.eu * u + f.ev * v;
    return d / std::sqrt(math::dot(d, d));
}

SimCell sim_cell_of(const math::dvec3& direction) {
    const FacePoint p = face_point(direction);
    return {p.face, cell_index_along(p.u), cell_index_along(p.v)};
}

math::dvec3 sim_cell_center(SimCell cell) {
    const double n = static_cast<double>(sim_cells_per_edge);
    return face_direction(cell.face, (static_cast<double>(cell.i) + 0.5) / n * 2.0 - 1.0,
                          (static_cast<double>(cell.j) + 0.5) / n * 2.0 - 1.0);
}

CellBlend sim_cell_blend(const math::dvec3& direction) {
    const FacePoint p = face_point(direction);
    const double n = static_cast<double>(sim_cells_per_edge);
    // In cell units, centers at integers: x = (u + 1) n / 2 − 1/2.
    const double x = (p.u + 1.0) * 0.5 * n - 0.5;
    const double y = (p.v + 1.0) * 0.5 * n - 0.5;
    const double x0 = std::floor(x), y0 = std::floor(y);
    const double fx = x - x0, fy = y - y0;
    CellBlend out;
    for (std::uint32_t k = 0; k < 4; ++k) {
        const double cx = x0 + static_cast<double>(k & 1u);
        const double cy = y0 + static_cast<double>(k >> 1u);
        const double wx = (k & 1u) != 0 ? fx : 1.0 - fx;
        const double wy = (k >> 1u) != 0 ? fy : 1.0 - fy;
        out.weights[k] = wx * wy;
        if (cx >= 0.0 && cx < n && cy >= 0.0 && cy < n) {
            out.cells[k] = SimCell{p.face, static_cast<std::uint32_t>(cx), static_cast<std::uint32_t>(cy)}.index();
        } else {
            // Past the edge: the neighbor's cell under that center's direction.
            const math::dvec3 d = face_direction(p.face, (cx + 0.5) / n * 2.0 - 1.0, (cy + 0.5) / n * 2.0 - 1.0);
            out.cells[k] = sim_cell_of(d).index();
        }
    }
    return out;
}

}  // namespace veach::space
