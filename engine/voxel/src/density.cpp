// veach: canonical
// Terrain density from a procgen field program (density.hpp). Canonical (ADR 0043): procgen's interpreter, then
// + - * / and sqrt in double in a fixed order, and the integer encoding of voxel.hpp.

#include <veach/core/profile.hpp>
#include <veach/voxel/density.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <vector>

namespace veach::voxel {

namespace {

const procgen::Lattice lod0_lattice{.spacing_m = lod0_cell_meters, .origin_m = {0.0, 0.0, 0.0}};
/// Box bounds run on a lattice 256 times finer than LOD0, so split boxes keep exact integer centers.
constexpr std::int64_t fine = 256;
const procgen::Lattice fine_lattice{.spacing_m = lod0_cell_meters / fine, .origin_m = {0.0, 0.0, 0.0}};

std::uint8_t material_of(float v) {
    return static_cast<std::uint8_t>(std::clamp(std::floor(v + 0.5f), 0.0f, 255.0f));
}

std::int64_t floor_half(std::int64_t v) {
    return v >= 0 ? v / 2 : -((-v + 1) / 2);
}

/// The points [at, at + count) of `box` (per axis, in points) with `program` specialized to them, into planar `out`
/// (out[o * box.size() + i]); while a part has more than `leaf` points along an axis it is halved there and each half
/// specialized again from its parent's program (VCH-198). A coarse chunk spans biomes, features and ramps its parts do
/// not, so each part evaluates fewer ops, and a part's program is specialized from its parent's, already smaller one.
/// At each point every output is the program's (procgen::specialize's guarantee, by induction): the values are the
/// same as one evaluation of the whole box.
void evaluate_split(const procgen::FieldProgram& program, const procgen::Lattice& lattice,
                    const procgen::LatticeBox& box, std::array<std::uint32_t, 3> at, std::array<std::uint32_t, 3> count,
                    std::uint32_t leaf, std::span<float> out) {
    procgen::LatticeBox sub{.step = box.step, .count = count};
    procgen::LatticePoint center{};
    double r2 = 0.0;
    for (std::size_t a = 0; a < 3; ++a) {
        sub.first[a] = box.first[a] + box.step * static_cast<std::int64_t>(at[a]);
        // The center on the lattice (rounded down) and the farthest point's offset from it, in meters.
        const std::int64_t span = box.step * static_cast<std::int64_t>(count[a] - 1);
        center[a] = sub.first[a] + floor_half(span);
        const double reach = static_cast<double>(std::max(center[a] - sub.first[a], sub.first[a] + span - center[a])) *
                             lattice.spacing_m;
        r2 += reach * reach;
    }
    const procgen::FieldProgram local = procgen::specialize(program, lattice, center, std::sqrt(r2));
    if (count[0] > leaf || count[1] > leaf || count[2] > leaf) {
        // Halve every axis longer than a leaf; the parts in z, y, x order.
        std::array<std::uint32_t, 3> parts{};
        for (std::size_t a = 0; a < 3; ++a) {
            parts[a] = count[a] > leaf ? 2u : 1u;
        }
        for (std::uint32_t z = 0; z < parts[2]; ++z) {
            for (std::uint32_t y = 0; y < parts[1]; ++y) {
                for (std::uint32_t x = 0; x < parts[0]; ++x) {
                    const std::array<std::uint32_t, 3> part{x, y, z};
                    std::array<std::uint32_t, 3> part_at{}, part_count{};
                    for (std::size_t a = 0; a < 3; ++a) {
                        const std::uint32_t low = parts[a] == 2 ? (count[a] + 1) / 2 : count[a];
                        part_at[a] = at[a] + (part[a] == 0 ? 0u : low);
                        part_count[a] = part[a] == 0 ? low : count[a] - low;
                    }
                    evaluate_split(local, lattice, box, part_at, part_count, leaf, out);
                }
            }
        }
        return;
    }
    thread_local std::vector<float> part;
    const std::size_t outputs = local.outputs.size();
    const std::size_t total = box.size();
    const std::size_t n = sub.size();
    part.resize(outputs * n);
    procgen::evaluate(local, lattice, sub, part);
    // The part's rows (x runs) into the box's planar arrays.
    for (std::size_t o = 0; o < outputs; ++o) {
        std::size_t k = 0;
        for (std::uint32_t z = 0; z < count[2]; ++z) {
            for (std::uint32_t y = 0; y < count[1]; ++y) {
                const std::size_t row = (std::size_t{at[2] + z} * box.count[1] + (at[1] + y)) * box.count[0] + at[0];
                std::copy_n(part.data() + o * n + k, count[0], out.data() + o * total + row);
                k += count[0];
            }
        }
    }
}

}  // namespace

Result<std::shared_ptr<const ProgramDensity>> ProgramDensity::make(procgen::FieldProgram program,
                                                                   ProgramDensitySettings settings) {
    const auto find = [&](const std::string& name) -> std::ptrdiff_t {
        for (std::size_t i = 0; i < program.outputs.size(); ++i) {
            if (program.outputs[i].name == name) {
                return static_cast<std::ptrdiff_t>(i);
            }
        }
        return -1;
    };
    const auto outputs = [&] {
        std::string list;
        for (const procgen::FieldOutput& o : program.outputs) {
            list += (list.empty() ? "" : ", ") + o.name;
        }
        return list.empty() ? std::string("none") : list;
    };
    const std::ptrdiff_t density = find(settings.density_output);
    if (density < 0) {
        return make_error(
            ErrorCode::voxel_density_invalid,
            std::format("the field program has no output '{}'", settings.density_output),
            std::format("Set ProgramDensitySettings::density_output to one of its outputs ({}).", outputs()));
    }
    std::ptrdiff_t material = -1;
    if (!settings.material_output.empty()) {
        material = find(settings.material_output);
        if (material < 0) {
            return make_error(
                ErrorCode::voxel_density_invalid,
                std::format("the field program has no output '{}'", settings.material_output),
                std::format("Set material_output to one of its outputs ({}), or leave it empty.", outputs()));
        }
    }
    if (settings.shape == BaseShape::sphere && !(settings.radius_m > 0.0)) {
        return make_error(ErrorCode::voxel_density_invalid,
                          std::format("a sphere's radius must be positive, got {} m", settings.radius_m),
                          "Set ProgramDensitySettings::radius_m, in meters.");
    }
    std::ptrdiff_t cave = -1;
    if (!settings.cave_output.empty()) {
        cave = find(settings.cave_output);
        if (cave < 0) {
            return make_error(ErrorCode::voxel_density_invalid,
                              std::format("the field program has no output '{}'", settings.cave_output),
                              std::format("Set cave_output to one of its outputs ({}), or leave it empty.", outputs()));
        }
        if (!(settings.cave_depth_m > 0.0)) {
            return make_error(ErrorCode::voxel_density_invalid,
                              std::format("cave_depth_m is {} m; it must be positive", settings.cave_depth_m),
                              "The cave band reaches this far below the generated surface (ADR 0053: 500 m by "
                              "default).");
        }
    }
    if (settings.classify_depth < 0 || settings.classify_depth > 7) {
        return make_error(ErrorCode::voxel_density_invalid,
                          std::format("classify_depth is {}; it must be 0 to 7", settings.classify_depth),
                          "6 is the default: half-cell pieces at the box's level.");
    }
    if (settings.classify_budget < 0) {
        return make_error(
            ErrorCode::voxel_density_invalid,
            std::format("classify_budget is {}; it must be 0 (no limit) or more", settings.classify_budget),
            "0 (no limit) is the default.");
    }
    auto made = std::make_shared<ProgramDensity>(std::move(program), std::move(settings),
                                                 static_cast<std::size_t>(density), material);
    made->cave_index_ = cave;
    if (cave >= 0) {
        // Not in the extent's margin: a cave only ever raises d (carves air), so it never takes rock past the shape.
        // (A cave that reads the depth below the ground carries the height's whole-body rounding bound, VCH-235.)
        made->cave_bound_ = procgen::lattice_bounds(made->program_)[static_cast<std::size_t>(cave)];
    }
    return std::shared_ptr<const ProgramDensity>(std::move(made));
}

ProgramDensity::ProgramDensity(procgen::FieldProgram program, ProgramDensitySettings settings,
                               std::size_t density_index, std::ptrdiff_t material_index)
    : program_(std::move(program)),
      settings_(std::move(settings)),
      density_index_(density_index),
      material_index_(material_index) {
    bound_ = procgen::lattice_bounds(program_)[density_index_];
    const double scale = std::fabs(settings_.density_scale);
    const double extent = std::max(std::fabs(settings_.radius_m), std::fabs(settings_.height_m));
    // A quantum (a code is negative only below -1/2048 m), the interpreter's error twice (center and point), and the
    // shape's double rounding.
    margin_ = distance_quantum + 2.0 * scale * bound_.error + 1.0e-12 * extent;
    local_margin_ = distance_quantum + 1.0e-12 * extent;
}

double ProgramDensity::shape_at(double x, double y, double z) const {
    switch (settings_.shape) {
        case BaseShape::none: return 0.0;
        case BaseShape::plane: return y - settings_.height_m;
        case BaseShape::sphere: return std::sqrt(x * x + y * y + z * z) - settings_.radius_m;
    }
    return 0.0;
}

ProgramDensity::Range ProgramDensity::shape_range(const std::array<double, 3>& lo,
                                                  const std::array<double, 3>& hi) const {
    switch (settings_.shape) {
        case BaseShape::none: return {0.0, 0.0};
        case BaseShape::plane: return {lo[1] - settings_.height_m, hi[1] - settings_.height_m};
        case BaseShape::sphere: {
            double near2 = 0.0, far2 = 0.0;
            for (std::size_t a = 0; a < 3; ++a) {
                const double n = lo[a] > 0.0 ? lo[a] : (hi[a] < 0.0 ? -hi[a] : 0.0);
                const double f = std::max(std::fabs(lo[a]), std::fabs(hi[a]));
                near2 += n * n;
                far2 += f * f;
            }
            return {std::sqrt(near2) - settings_.radius_m, std::sqrt(far2) - settings_.radius_m};
        }
    }
    return {0.0, 0.0};
}

double ProgramDensity::max_extent() const {
    const double s = settings_.density_scale;
    const double raise = std::max(-s * bound_.lo, -s * bound_.hi) + margin_;  // how far d < 0 reaches past the shape
    switch (settings_.shape) {
        case BaseShape::none: return std::numeric_limits<double>::infinity();
        case BaseShape::plane: return settings_.height_m + std::max(raise, 0.0);
        case BaseShape::sphere: return settings_.radius_m + std::max(raise, 0.0);
    }
    return 0.0;
}

double ProgramDensity::carve(double d, float cave) const {
    if (cave_index_ < 0) {
        return d;
    }
    // Inside the band [surface - depth, surface] (its distance min(-d, depth + d) positive), a tunnel (cave > 0)
    // is air: d = max(d, min(cave, band)). Above the surface d stays; below the band the result stays solid.
    const double band = std::min(-d, settings_.cave_depth_m + d);
    return std::max(d, std::min(static_cast<double>(cave), band));
}

double ProgramDensity::distance(double x, double y, double z) const {
    const procgen::Lattice at{.spacing_m = 1.0, .origin_m = {x, y, z}};
    const procgen::LatticePoint origin{0, 0, 0};
    std::vector<float> values(program_.outputs.size());
    procgen::evaluate(program_, at, std::span(&origin, 1), values);
    const double d = shape_at(x, y, z) + settings_.density_scale * static_cast<double>(values[density_index_]);
    return carve(d, cave_index_ >= 0 ? values[static_cast<std::size_t>(cave_index_)] : 0.0f);
}

void ProgramDensity::distances(std::span<const std::array<double, 3>> points, std::span<double> out) const {
    thread_local std::vector<float> values;
    const std::size_t n = points.size();
    values.resize(program_.outputs.size() * n);
    procgen::evaluate_local(program_, points, values);
    for (std::size_t i = 0; i < n; ++i) {
        const std::array<double, 3>& p = points[i];
        const double d =
            shape_at(p[0], p[1], p[2]) + settings_.density_scale * static_cast<double>(values[density_index_ * n + i]);
        out[i] = carve(d, cave_index_ >= 0 ? values[static_cast<std::size_t>(cave_index_) * n + i] : 0.0f);
    }
}

void ProgramDensity::sample(const ChunkKey& key, std::uint8_t face_mask, ChunkSamples& out) const {
    VEACH_ZONE("voxel: sample chunk");
    constexpr int n = ChunkSamples::grid_n;
    constexpr int fn = ChunkSamples::face_n;
    thread_local std::vector<float> values;
    out.key = key;
    out.face_mask = face_mask;
    const auto o = chunk_origin(key);
    const std::int64_t s = cell_units(key.level);
    const std::size_t outputs = program_.outputs.size();
    const double scale = settings_.density_scale;
    bool neg = false, pos = false;

    // One sample from planar outputs: index i of `count`, at lattice point p.
    const auto make = [&](std::size_t i, std::size_t count, std::int64_t px, std::int64_t py, std::int64_t pz) {
        const double x = static_cast<double>(px) * lod0_cell_meters;
        const double y = static_cast<double>(py) * lod0_cell_meters;
        const double z = static_cast<double>(pz) * lod0_cell_meters;
        double d = shape_at(x, y, z) + scale * static_cast<double>(values[density_index_ * count + i]);
        if (cave_index_ >= 0) {
            d = carve(d, values[static_cast<std::size_t>(cave_index_) * count + i]);
        }
        const std::uint8_t m = material_index_ >= 0
                                   ? material_of(values[static_cast<std::size_t>(material_index_) * count + i])
                                   : settings_.material;
        return Sample{encode_distance(d, settings_.encoding), m};
    };

    // The program as this chunk's box sees it: every sample (the grid and the faces' points) lies within
    // chunk_cells / 2 + 2 cells of its center on each axis.
    procgen::FieldProgram local;
    if (settings_.specialize) {
        constexpr std::int64_t half = chunk_cells / 2;
        const double reach = static_cast<double>((half + 2) * s) * lod0_cell_meters;
        local = procgen::specialize(program_, lod0_lattice, {o[0] + half * s, o[1] + half * s, o[2] + half * s},
                                    std::sqrt(3.0) * reach);
    }
    const procgen::FieldProgram& program = settings_.specialize ? local : program_;

    const procgen::LatticeBox grid{.first = {o[0] - s, o[1] - s, o[2] - s}, .step = s, .count = {n, n, n}};
    const std::size_t count = grid.size();
    values.resize(outputs * count);
    if (settings_.specialize && settings_.tile > 0) {
        // The chunk's program is specialized already: its parts start from it.
        const std::array<std::uint32_t, 3> half{(n + 1) / 2, (n + 1) / 2, (n + 1) / 2};
        for (std::uint32_t part = 0; part < 8; ++part) {
            std::array<std::uint32_t, 3> at{}, size{};
            for (std::size_t a = 0; a < 3; ++a) {
                const bool upper = ((part >> a) & 1u) != 0;
                at[a] = upper ? half[a] : 0u;
                size[a] = upper ? static_cast<std::uint32_t>(n) - half[a] : half[a];
            }
            evaluate_split(program, lod0_lattice, grid, at, size, settings_.tile, values);
        }
    } else {
        procgen::evaluate(program, lod0_lattice, grid, values);
    }
    out.grid.resize(count);
    std::size_t i = 0;
    for (int z = -1; z <= chunk_cells + 1; ++z) {
        for (int y = -1; y <= chunk_cells + 1; ++y) {
            for (int x = -1; x <= chunk_cells + 1; ++x, ++i) {
                const Sample v = make(i, count, o[0] + x * s, o[1] + y * s, o[2] + z * s);
                out.grid[i] = v;
                (v.distance < 0 ? neg : pos) = true;
            }
        }
    }

    for (int f = 0; f < 6; ++f) {
        auto& face = out.faces[static_cast<std::size_t>(f)];
        if (!(face_mask & (1u << f)) || key.level == 0) {
            face.clear();
            continue;
        }
        const auto a = static_cast<std::size_t>(f / 2);
        const auto b = (a + 1) % 3, c = (a + 2) % 3;
        const std::int64_t h = s / 2;
        const std::int64_t plane = o[a] + ((f & 1) ? chunk_units(key.level) : 0);
        procgen::LatticeBox box{.step = h};
        box.first[a] = plane - h;
        box.count[a] = 3;
        box.first[b] = o[b] - h;
        box.count[b] = fn;
        box.first[c] = o[c] - h;
        box.count[c] = fn;
        const std::size_t face_count = box.size();
        values.resize(outputs * face_count);
        if (settings_.specialize && settings_.tile > 0) {
            evaluate_split(program, lod0_lattice, box, {0, 0, 0}, box.count, settings_.tile, values);
        } else {
            procgen::evaluate(program, lod0_lattice, box, values);
        }
        face.resize(face_count);
        std::size_t j = 0;
        std::array<std::uint32_t, 3> at{};
        for (at[2] = 0; at[2] < box.count[2]; ++at[2]) {
            for (at[1] = 0; at[1] < box.count[1]; ++at[1]) {
                for (at[0] = 0; at[0] < box.count[0]; ++at[0], ++j) {
                    const Sample v = make(j, face_count, box.first[0] + at[0] * h, box.first[1] + at[1] * h,
                                          box.first[2] + at[2] * h);
                    const std::size_t u = at[b], w = at[c], layer = at[a];
                    face[u + static_cast<std::size_t>(fn) * (w + static_cast<std::size_t>(fn) * layer)] = v;
                    if (layer == 1) {
                        (v.distance < 0 ? neg : pos) = true;
                    }
                }
            }
        }
    }
    out.has_surface = neg && pos;
}

namespace {

/// The center of a box in fine units (rounded down) and its radius to the farthest corner.
std::array<std::int64_t, 3> center_of(const std::array<std::int64_t, 3>& lo, const std::array<std::int64_t, 3>& hi) {
    return {floor_half(lo[0] + hi[0]), floor_half(lo[1] + hi[1]), floor_half(lo[2] + hi[2])};
}

}  // namespace

BoxClass ProgramDensity::classify(const LatticeBox& box) const {
    return classify_to(box, settings_.classify_depth);
}

BoxClass ProgramDensity::classify_shallow(const LatticeBox& box) const {
    return classify_to(box, std::min(settings_.classify_depth, 1));
}

namespace {

/// ProgramDensitySettings::classify_budget as a count (0: no limit).
std::int64_t budget_of(int budget) {
    return budget > 0 ? budget : std::numeric_limits<std::int64_t>::max();
}

}  // namespace

BoxClass ProgramDensity::classify_to(const LatticeBox& box, int depth) const {
    std::array<std::int64_t, 3> lo{}, hi{};
    for (std::size_t a = 0; a < 3; ++a) {
        lo[a] = box.lo[a] * fine;
        hi[a] = box.hi[a] * fine;
    }
    procgen::RangeCache cache;  // one global pass and one per box size for the whole recursion
    if (!settings_.specialize || depth == 0) {
        std::int64_t left = budget_of(settings_.classify_budget);
        return classify_fine(lo, hi, depth, program_, cache, left);
    }
    // The program as this box sees it (VCH-168): the recursion evaluates only what can matter inside it.
    const std::array<std::int64_t, 3> c = center_of(lo, hi);
    double r2 = 0.0;
    for (std::size_t a = 0; a < 3; ++a) {
        const double r = static_cast<double>(std::max(c[a] - lo[a], hi[a] - c[a])) * (lod0_cell_meters / fine);
        r2 += r * r;
    }
    const procgen::FieldProgram local = procgen::specialize(program_, fine_lattice, {c[0], c[1], c[2]}, std::sqrt(r2));
    std::int64_t left = budget_of(settings_.classify_budget);
    return classify_fine(lo, hi, depth, local, cache, left);
}

BoxClass ProgramDensity::classify_fine(const std::array<std::int64_t, 3>& lo, const std::array<std::int64_t, 3>& hi,
                                       int depth, const procgen::FieldProgram& program, procgen::RangeCache& cache,
                                       std::int64_t& left) const {
    if (--left < 0) {
        return BoxClass::surface;  // out of budget: only sampling can tell
    }
    constexpr double unit = lod0_cell_meters / static_cast<double>(fine);
    std::array<double, 3> mlo{}, mhi{};
    for (std::size_t a = 0; a < 3; ++a) {
        mlo[a] = static_cast<double>(lo[a]) * unit;
        mhi[a] = static_cast<double>(hi[a]) * unit;
    }
    // The program's exact range within the half diagonal of the box's center (procgen::lattice_range: its values
    // there carried through the op list as intervals, VCH-161), plus the shape's range over the box.
    const std::array<std::int64_t, 3> c = center_of(lo, hi);
    double r2 = 0.0;
    for (std::size_t a = 0; a < 3; ++a) {
        const double r = static_cast<double>(std::max(c[a] - lo[a], hi[a] - c[a])) * unit;
        r2 += r * r;
    }
    const std::vector<procgen::FieldRange> ranges =
        procgen::lattice_range(program, fine_lattice, {c[0], c[1], c[2]}, std::sqrt(r2), cache);
    const procgen::FieldRange& v = ranges[density_index_];
    const Range shape = shape_range(mlo, mhi);
    const double s = settings_.density_scale;
    // The margin from the local rounding bounds: a quantum, twice each output's error, the shape's double rounding.
    // (The cave's error widens the cave's own range below, not d's: a cave reading the depth below the ground carries
    // the height's rounding bound, which on a big box high over the ground kept it from proving empty. VCH-235.)
    const double margin = local_margin_ + 2.0 * std::fabs(s) * v.error;
    double dlo = shape.lo + std::min(s * v.lo, s * v.hi) - margin;
    double dhi = shape.hi + std::max(s * v.lo, s * v.hi) + margin;
    if (cave_index_ >= 0) {
        // The carved range: carve()'s max and mins applied to the ends (each is monotone in d and in the cave value).
        const procgen::FieldRange& k = ranges[static_cast<std::size_t>(cave_index_)];
        const double clo = k.lo - 2.0 * k.error;
        const double chi = k.hi + 2.0 * k.error;
        const double band_lo = std::min(-dhi, settings_.cave_depth_m + dlo);
        const double band_hi = std::min(-dlo, settings_.cave_depth_m + dhi);
        dlo = std::max(dlo, std::min(clo, band_lo));
        dhi = std::max(dhi, std::min(chi, band_hi));
    }
    if (dlo > 0.0) {
        return BoxClass::empty;
    }
    if (dhi < 0.0) {
        return BoxClass::solid;
    }
    if (depth == 0) {
        return BoxClass::surface;
    }
    // Split in eight.
    bool empty = false, solid = false;
    for (std::size_t i = 0; i < 8; ++i) {
        std::array<std::int64_t, 3> clo{}, chi{};
        for (std::size_t a = 0; a < 3; ++a) {
            const bool upper = ((i >> a) & 1) != 0;
            clo[a] = upper ? c[a] : lo[a];
            chi[a] = upper ? hi[a] : c[a];
        }
        const BoxClass cc = classify_fine(clo, chi, depth - 1, program, cache, left);
        if (cc == BoxClass::surface) {
            return cc;
        }
        (cc == BoxClass::empty ? empty : solid) = true;
        if (empty && solid) {
            return BoxClass::surface;
        }
    }
    return empty ? BoxClass::empty : BoxClass::solid;
}

}  // namespace veach::voxel
