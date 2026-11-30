#pragma once

// Field graphs (docs/adr/0052-procgen-runtime.md, docs/specs/procgen/spec.md; guide: docs/guides/procgen.md).
//
// A field graph is JSON: stable node ids, versioned node types (`veach:fbm@1`), lengths with a unit class. It is
// parsed once into a FieldGraph (body-independent, cached by hash()), compiled per body into a FieldProgram (seeds and
// body constants folded into a flat op list), and evaluated by the canonical CPU interpreter in batches. The op list is
// also what a GPU evaluator uploads: its layout is [opcode, dst, a, b, c, n, payload[n]] per op, 32-bit words, in
// dependency order, floats as their IEEE bits.
//
// Positions. A program is evaluated on positions only, never on a level of detail
// (docs/adr/0074-amendments-from-sp-08.md rule 1): a sample is a pure function of its position, so two chunks of
// different levels read the same bits at the points they share. Two domains:
// - Lattice points: integer coordinates on a body-fixed lattice of spacing `Lattice::spacing_m` (the LOD0 lattice of
//   docs/adr/0053-terrain-density-field.md). Each node computes what it needs from the integer point in double, so
//   the result does not depend on which chunk or batch the point came in. This is the domain of terrain density.
// - Cube-face regions: unit directions on the sphere in float32, with the body's radius folded into the frequencies
//   (SP-06's domain), for coarse maps and previews.
//
// Canonical (docs/adr/0043-determinism-tiers-and-strict-floating-point.md): the same bits on every platform, in
// batches or one sample at a time (docs/adr/0071-field-graph-precision-rules.md rule 3).

#include <veach/core/error.hpp>
#include <veach/procgen/field_map.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace veach {
class JobSystem;
}

namespace veach::procgen {

/// The `"veach_graph"` format this build reads.
inline constexpr std::uint32_t field_graph_format = 1;

/// Opcodes of the op list. Frozen: a GPU evaluator reads the same numbers; a changed node is a new opcode.
enum class Op : std::uint32_t {
    fbm = 1,    ///< veach:fbm@1    payload: octaves, frequency (sphere), lacunarity, gain, amplitude, seed[octaves],
                ///<                lattice frequency[octaves] (doubles, low word first)
    ridge = 2,  ///< veach:ridge@1  payload: offset            (offset - |a|)^2
    remap = 3,  ///< veach:remap@1  payload: mul, add          a * mul + add
    clamp = 4,  ///< veach:clamp@1  payload: lo, hi
    blend = 5,  ///< veach:blend@1  a + c * (b - a)
    add = 6,    ///< veach:add@1    a + b
    mul = 7,    ///< veach:mul@1    a * b
    // Terrain features and masks (docs/specs/biomes/spec.md, VCH-158):
    axis = 8,      ///< veach:axis@1      payload: axis, radius (double)   p[axis] / |p|: a component of the direction
    window = 9,    ///< veach:window@1    payload: lo0, 1/(lo1-lo0), hi0, 1/(hi1-hi0), has_lo, has_hi
                   ///<                   smoothstep(lo0, lo1, a) * (1 - smoothstep(hi0, hi1, a))
    terrace = 10,  ///< veach:terrace@1   payload: steps, 1/steps, sharpness   stepped a (see field_eval.cpp)
    min = 11,      ///< veach:min@1       min(a, b)
    max = 12,      ///< veach:max@1       max(a, b)
    spots = 13,    ///< veach:spots@1     payload: k, R (doubles), seed (2 words), chance, radius lo, radius hi
                   ///<                   scattered cones on a sphere, max over the spots (see field_eval.cpp)
    // Landforms (docs/specs/biomes/spec.md, VCH-160):
    abs = 14,       ///< veach:abs@1       |a|
    strata = 15,    ///< veach:strata@1    payload: T, 1/T, cliff lo, cliff hi, bench, seed (2 words)
                    ///<                   rock layers of thickness T: the offset that turns a cut surface at height
                    ///<                   a into cliffs and benches (see field_eval.cpp), in [lo, hi] of T
    altitude = 16,  ///< veach:altitude@1  payload: R (double), lo, hi   clamp(|p| - R, lo, hi), realized meters
    fold = 17,      ///< veach:fold@1      payload: period, 1/period   |a - period * round(a / period)|
    cells = 18,     ///< veach:cells@1     payload: face frequency, seed (2 words), lattice frequency (double)
                    ///<                   F2 - F1 of a jittered cubic lattice's points: 0 on the Voronoi cell
                    ///<                   walls (joints), in cells (see field_eval.cpp)
    constant = 19,  ///< (no node type) payload: value   a constant: what specialize() folds an op into
    // Generated data (VCH-175):
    map = 20,  ///< veach:map@1      payload: map index, channel, R (double)   a FieldMap channel at p's direction
               ///<                  (field_map.hpp): FieldProgram::maps[index]; R the realized radius (bounds)
    // Rock (VCH-185, ADR 0142):
    blocks = 21,  ///< veach:blocks@1  payload: face frequency, seed (2 words), lattice frequency (double), joint
                  ///<                 a value in [-1, 1] per Voronoi cell of a jittered cubic lattice (a joint block),
                  ///<                 crossing to its neighbors' over `joint` cells at the walls (see field_eval.cpp)
};

inline constexpr std::uint32_t op_header_words = 6;
inline constexpr std::uint32_t max_registers = 16;
inline constexpr std::uint32_t max_octaves = 24;
/// Samples per batch: every op runs over a whole batch before the next op starts.
inline constexpr std::uint32_t max_batch = 256;

/// What a position input of a graph is (docs/research/05-procgen-graph.md §5).
enum class PositionKind : std::uint8_t {
    p_planet,  ///< Unscaled body-fixed position, in planet_m: the same continents at every scale
    p_local,   ///< Realized body-fixed position, in meters (m): the same rocks at every scale
    /// p_planet projected onto the body's sphere (its direction times the radius): a node reading it is the same at
    /// every altitude, a heightfield. Features finer than the relief they raise need it (VCH-160): sampled at p, a
    /// noise of a few kilometers changes with the height it is evaluated at and the ground folds over itself.
    sphere_planet,
    sphere_local,  ///< p_local projected onto the body's sphere, in meters
};

/// The position's unit is planet_m (p_planet, sphere_planet), else m.
[[nodiscard]] constexpr bool in_planet_m(PositionKind k) {
    return k == PositionKind::p_planet || k == PositionKind::sphere_planet;
}
/// Projected onto the body's sphere.
[[nodiscard]] constexpr bool on_sphere(PositionKind k) {
    return k == PositionKind::sphere_planet || k == PositionKind::sphere_local;
}

/// A parsed and validated field graph. Cheap to copy (shared, immutable).
class FieldGraph {
public:
    struct Impl;

    [[nodiscard]] const std::string& id() const;
    /// Hash of the graph's canonical JSON: the cache key of everything compiled from it.
    [[nodiscard]] std::uint64_t hash() const;
    [[nodiscard]] std::size_t node_count() const;
    /// Output names, sorted: the order of a program's outputs.
    [[nodiscard]] std::span<const std::string> outputs() const;

    [[nodiscard]] const Impl& impl() const { return *impl_; }
    explicit FieldGraph(std::shared_ptr<const Impl> impl) : impl_(std::move(impl)) {}

private:
    std::shared_ptr<const Impl> impl_;
};

/// Parses and validates a graph. Errors name the node and the fix: procgen.graph_invalid, data.unknown_field (with
/// the field), data.parse_failed. `source_name` prefixes messages (a file name).
[[nodiscard]] Result<FieldGraph> parse_field_graph(std::string_view json, std::string_view source_name = {});

/// What a body supplies at compile time (docs/adr/0052-procgen-runtime.md: a node's seed is
/// hash(body_seed, hash_id(node_id))).
struct BodyConstants {
    std::uint64_t seed = 0;
    /// The body's radius in planet_m, for the cube-face domain (p_planet = direction * radius). Unused on lattices.
    double radius_planet_m = 0;
    /// Planet meters per realized meter: p_planet = p_local * planet_m_per_m. The toolbox sets 1 / s_p
    /// (docs/adr/0049-scale-model.md); a game without a scale model leaves 1.
    double planet_m_per_m = 1.0;
    /// The maps veach:map@1 nodes name (field_map.hpp): generated data such as eroded heights, shared, never copied.
    std::vector<NamedMap> maps;
};

struct FieldOutput {
    std::string name;
    std::uint32_t reg = 0;  ///< Register holding it at the end of the op list
};

struct FieldProgram {
    std::vector<std::uint32_t> words;  ///< The op list
    std::uint32_t registers = 0;       ///< Registers used
    std::vector<FieldOutput> outputs;  ///< In FieldGraph::outputs() order
    std::uint32_t noise_octaves = 0;   ///< Gradient-noise evaluations per sample (cost)
    /// The body's realized radius, meters, when a node reads a sphere position (else 0): the lattice domain projects
    /// each sample onto this sphere once per batch. A position port's source word (a) is 1 for a sphere position.
    double sphere_radius_m = 0.0;
    std::uint64_t graph_hash = 0;
    /// The maps veach:map@1 ops read, by the index in their payload. The op list does not hold them: a program's
    /// identity is its graph hash plus each map's FieldMap::hash().
    std::vector<std::shared_ptr<const FieldMap>> maps;
};

/// Compiles a graph for one body: folds constants, derives seeds, allocates registers. Fails with
/// procgen.graph_invalid if the graph needs more than max_registers live values.
[[nodiscard]] Result<FieldProgram> compile(const FieldGraph& graph, const BodyConstants& body);

// ---- Domains --------------------------------------------------------------------------------------------------------

/// A body-fixed lattice: point (i, j, k) is at origin_m + (i, j, k) * spacing_m, realized meters (p_local).
struct Lattice {
    double spacing_m = 0.5;
    std::array<double, 3> origin_m{};
};

using LatticePoint = std::array<std::int64_t, 3>;

/// A box of lattice points: first + step * (x, y, z) for x < count[0], y < count[1], z < count[2], x fastest. The step
/// only picks which points are evaluated; no node ever sees it.
struct LatticeBox {
    LatticePoint first{};
    std::int64_t step = 1;
    std::array<std::uint32_t, 3> count{};

    [[nodiscard]] std::size_t size() const {
        return std::size_t{count[0]} * std::size_t{count[1]} * std::size_t{count[2]};
    }
    [[nodiscard]] LatticePoint point(std::size_t index) const;
};

/// A square region of a cube face: sample (i, j) of `resolution`^2 lies at center + u * right + v * up with
/// u = (i + 0.5) * 2 / resolution - 1 and v = 1 - (j + 0.5) * 2 / resolution, projected onto the unit sphere. Rows top
/// to bottom.
struct FaceRegion {
    std::array<float, 3> center{0.0f, 0.0f, 1.0f};
    std::array<float, 3> right{1.0f, 0.0f, 0.0f};
    std::array<float, 3> up{0.0f, 1.0f, 0.0f};
    std::uint32_t resolution = 256;

    [[nodiscard]] std::size_t size() const { return std::size_t{resolution} * resolution; }
};

struct EvalOptions {
    /// Samples per batch, 1 to max_batch. Never changes a result: batches are bit-equal to single samples.
    std::uint32_t batch = max_batch;
};

/// Samples per job of the parallel evaluation: fixed, so the cut never depends on the thread count.
inline constexpr std::size_t parallel_grain = 4096;

// Every evaluate() writes `out` planar: output o of sample i at out[o * samples + i]; out.size() must be
// program.outputs.size() * samples.

void evaluate(const FieldProgram& program, const Lattice& lattice, std::span<const LatticePoint> points,
              std::span<float> out, EvalOptions options = {});
void evaluate(const FieldProgram& program, const Lattice& lattice, const LatticeBox& box, std::span<float> out,
              EvalOptions options = {});
/// The box on veach::JobSystem in chunks of parallel_grain samples; the same bits as on one thread.
void evaluate(JobSystem& jobs, const FieldProgram& program, const Lattice& lattice, const LatticeBox& box,
              std::span<float> out);
void evaluate(const FieldProgram& program, const FaceRegion& region, std::span<float> out, EvalOptions options = {});
/// Arbitrary body-fixed positions in meters (the lattice domain without a lattice): position k gives exactly what
/// evaluate(program, Lattice{.spacing_m = 1, .origin_m = positions[k]}, {{0, 0, 0}}) gives, the way one-point
/// queries ask (voxel::ProgramDensity::distance), so a batch of them is bit-equal to asking one at a time.
void evaluate(const FieldProgram& program, std::span<const std::array<double, 3>> positions, std::span<float> out,
              EvalOptions options = {});

/// evaluate() with `program` first specialized to the ball holding all the points (specialize(), VCH-198): the same
/// values (specialize's guarantee: at most a zero's sign), with only the ops that can matter there when the points
/// lie close together (a scatter cell's ground queries). Below `local_min_points` points, or with points spread over
/// more than `local_max_radius_m` (a whole planet's mask, where nothing folds), the program runs as it is:
/// specializing costs about as much as a hundred samples of a planet's program.
inline constexpr std::size_t local_min_points = 48;
inline constexpr double local_max_radius_m = 4000.0;
void evaluate_local(const FieldProgram& program, const Lattice& lattice, std::span<const LatticePoint> points,
                    std::span<float> out);
void evaluate_local(const FieldProgram& program, std::span<const std::array<double, 3>> positions,
                    std::span<float> out);
/// The cube-face domain on any unit directions (the same values as a FaceRegion sample at the same direction).
void evaluate(const FieldProgram& program, std::span<const std::array<float, 3>> unit_directions, std::span<float> out,
              EvalOptions options = {});

/// One octave of veach:fbm@1's gradient noise at (x, y, z) * frequency, roughly in [-1, 1] (cube-face domain).
[[nodiscard]] float gradient_noise(float x, float y, float z, float frequency, std::uint32_t seed);

// ---- Bounds ---------------------------------------------------------------------------------------------------------

/// What one output can do anywhere on the lattice domain, proven from the op list (interval arithmetic and each
/// op's Lipschitz constant), never sampled. Terrain uses it to skip chunks that cannot hold a surface
/// (docs/adr/0053-terrain-density-field.md): with c the center of a box of radius r,
/// value(p) >= value(c) - lipschitz * r - 2 * error for every p in the box, and the same above.
struct FieldBound {
    double lo = 0.0;  ///< every exact value is in [lo, hi]
    double hi = 0.0;
    /// |f(p) - f(q)| <= lipschitz * |p - q| for the exact function, p and q in realized meters.
    double lipschitz = 0.0;
    /// |evaluate() - f| <= error at every point: the interpreter's float rounding.
    double error = 0.0;
};

/// One bound per output, in FieldProgram::outputs order. Conservative: veach:fbm@1's noise is bounded by 2 per unit
/// amplitude and its gradient by 8.5 * sqrt(3) per cycle (Perlin's gradients, quintic fade), not by its typical range.
[[nodiscard]] std::vector<FieldBound> lattice_bounds(const FieldProgram& program);

/// The most each output can change within `radius_m` of any point (the exact function; evaluated values add twice
/// the error): each veach:fbm@1 octave contributes the smaller of its slope times the radius and its whole range,
/// so fine octaves stop counting once a box is many of their wavelengths across. Never more than
/// lipschitz * radius_m. One pass over the op list: cheap enough per box.
[[nodiscard]] std::vector<double> lattice_variation(const FieldProgram& program, double radius_m);

/// Where an output's exact values lie, near a point.
struct FieldRange {
    double lo = 0.0;
    double hi = 0.0;
    /// |evaluate() - f| <= error there: like FieldBound::error, but from the local ranges (a mask near 0, a window
    /// outside its ramps pass on no error), never more than it.
    double error = 0.0;
};

/// The range of each output (exact values; evaluated ones add the error) within `radius_m` of a lattice point,
/// tighter than the value there plus lattice_variation (VCH-161): the program runs once at the point and keeps
/// every intermediate value, then interval arithmetic carries each one's local range through the op list. A noise
/// is its value at the point plus its variation; a mask near 0 there scales what it multiplies down to near 0; a
/// window, a terrace or a clamp maps the range it gets. Never wider than lattice_bounds. Canonical (+ - * / floor
/// and integer hashing in double), so every machine proves the same boxes.
[[nodiscard]] std::vector<FieldRange> lattice_range(const FieldProgram& program, const Lattice& lattice,
                                                    const LatticePoint& center, double radius_m);

/// What lattice_range computes once per program and once per radius (the op list's global bounds and its variation
/// within a radius), kept for many calls on one program: a box classification's recursion asks hundreds of boxes of a
/// handful of sizes. The results are the same as without it. One per thread; it follows the last program given.
class RangeCache {
public:
    RangeCache();
    ~RangeCache();
    RangeCache(const RangeCache&) = delete;
    RangeCache& operator=(const RangeCache&) = delete;
    RangeCache(RangeCache&&) noexcept;
    RangeCache& operator=(RangeCache&&) noexcept;

    struct Data;
    std::unique_ptr<Data> data;
};
[[nodiscard]] std::vector<FieldRange> lattice_range(const FieldProgram& program, const Lattice& lattice,
                                                    const LatticePoint& center, double radius_m, RangeCache& cache);

/// The program specialized to the lattice points within `radius_m` of `center` (VCH-168): an op whose evaluated value
/// is provably the same everywhere there folds to that constant (a biome's mask exactly 0 past its window's ramps, a
/// clamp past a limit, a product with a zero factor), one that provably passes an input through unchanged (a sum with
/// a zero, a product with a one, a blend by 0, a min or max of disjoint ranges) becomes that input, and every op no
/// output needs any more is dropped: a biome far away costs nothing. At each of those points every output equals the
/// program's (as a float: a zero may lose its sign, which no comparison or quantization sees). Registers are allocated
/// anew; if they would not fit, the program comes back unchanged. Canonical: every machine folds the same ops.
[[nodiscard]] FieldProgram specialize(const FieldProgram& program, const Lattice& lattice, const LatticePoint& center,
                                      double radius_m);

/// Each op's result at one lattice point, in op order (lattice_range's first step; one float per op).
void trace_point(const FieldProgram& program, const Lattice& lattice, const LatticePoint& point,
                 std::span<float> per_op);

}  // namespace veach::procgen
