// veach: canonical
// The CPU batch interpreter of field programs (promoted from spike SP-06). Canonical code (ADR 0043): only + - * /
// sqrt, floor, fma, float/int conversions and integer hashing, evaluated in a fixed order, so a batch gives the same
// bits as one sample at a time and the same bits on every platform (ADR 0071 rule 3). Each op runs over a whole batch
// before the next op starts; the noise is force-inlined into the batch loops so they vectorize (SP-06: 8.7 M samples/s
// without, 20 M with).

#include <veach/procgen/field_graph.hpp>

#include <veach/core/assert.hpp>
#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>

#if defined(_MSC_VER) && !defined(__clang__)
#define VEACH_PROCGEN_INLINE __forceinline
#else
#define VEACH_PROCGEN_INLINE [[gnu::always_inline]] inline
#endif

namespace veach::procgen {

namespace {

// ---- veach:fbm@1's gradient noise (mirrored by tests/sp06/shaders/sp06_field_noise.slang) ---------------------------

// Lattice hash (ADR 0071 rule 2, frozen with veach:fbm@1): per-axis odd multipliers, xor-combined with the octave's
// seed, then Wellons' lowbias32 finalizer. 32-bit integer only: bit-exact on every CPU and GPU.
constexpr std::uint32_t prime_x = 0x8DA6B343u;
constexpr std::uint32_t prime_y = 0xD8163841u;
constexpr std::uint32_t prime_z = 0xCB1AB31Fu;

VEACH_PROCGEN_INLINE std::uint32_t finalize(std::uint32_t h) {
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

/// Perlin's improved-noise gradients (the 12 cube edges, 4 repeated), chosen by the hash's low 4 bits. Selects and
/// one add: exact on every evaluator.
VEACH_PROCGEN_INLINE float grad(std::uint32_t h, float x, float y, float z) {
    const std::uint32_t k = h & 15u;
    const float u = k < 8u ? x : y;
    const float v = k < 4u ? y : (k == 12u || k == 14u ? x : z);
    return ((k & 1u) != 0u ? -u : u) + ((k & 2u) != 0u ? -v : v);
}

VEACH_PROCGEN_INLINE float lerp(float a, float b, float t) {
    return a + t * (b - a);
}

/// a * b + c rounded once (ADR 0071 rule 1): the two places where a GPU's fast math fuses anyway and the unfused
/// rounding is large, the lattice fraction p * f - floor and the fade polynomial, which cancels from 10 to 1 near
/// t = 1. With hardware FMA this is std::fma; without (x64 SSE2, MSVC's default) the product is exact in double
/// (24 + 24 bits) and so is the sum for these operands (at most 48 significant bits), so rounding the double to float
/// gives the same bits.
VEACH_PROCGEN_INLINE float fused(float a, float b, float c) {
#if defined(__ARM_FEATURE_FMA) || defined(__FMA__)
    return std::fma(a, b, c);
#else
    return static_cast<float>(static_cast<double>(a) * static_cast<double>(b) + static_cast<double>(c));
#endif
}

VEACH_PROCGEN_INLINE float fade(float t) {
    return t * t * t * fused(t, fused(t, 6.0f, -15.0f), 10.0f);
}

/// The noise inside one lattice cell: integer cell coordinates and the fraction within it.
VEACH_PROCGEN_INLINE float cell_noise(std::uint32_t ix, std::uint32_t iy, std::uint32_t iz, float dx, float dy,
                                      float dz, std::uint32_t seed) {
    const std::uint32_t x0 = ix * prime_x;
    const std::uint32_t x1 = (ix + 1u) * prime_x;
    const std::uint32_t y0 = iy * prime_y;
    const std::uint32_t y1 = (iy + 1u) * prime_y;
    const std::uint32_t z0 = (iz * prime_z) ^ seed;
    const std::uint32_t z1 = ((iz + 1u) * prime_z) ^ seed;
    const float n000 = grad(finalize(x0 ^ y0 ^ z0), dx, dy, dz);
    const float n100 = grad(finalize(x1 ^ y0 ^ z0), dx - 1.0f, dy, dz);
    const float n010 = grad(finalize(x0 ^ y1 ^ z0), dx, dy - 1.0f, dz);
    const float n110 = grad(finalize(x1 ^ y1 ^ z0), dx - 1.0f, dy - 1.0f, dz);
    const float n001 = grad(finalize(x0 ^ y0 ^ z1), dx, dy, dz - 1.0f);
    const float n101 = grad(finalize(x1 ^ y0 ^ z1), dx - 1.0f, dy, dz - 1.0f);
    const float n011 = grad(finalize(x0 ^ y1 ^ z1), dx, dy - 1.0f, dz - 1.0f);
    const float n111 = grad(finalize(x1 ^ y1 ^ z1), dx - 1.0f, dy - 1.0f, dz - 1.0f);
    const float ux = fade(dx);
    const float uy = fade(dy);
    const float uz = fade(dz);
    const float nx00 = lerp(n000, n100, ux);
    const float nx10 = lerp(n010, n110, ux);
    const float nx01 = lerp(n001, n101, ux);
    const float nx11 = lerp(n011, n111, ux);
    return lerp(lerp(nx00, nx10, uy), lerp(nx01, nx11, uy), uz);
}

/// One octave at a float position times f (the cube-face domain, SP-06's arithmetic): the cell is floor(p * f) and
/// the fraction p * f - cell, fused.
VEACH_PROCGEN_INLINE float noise(float px, float py, float pz, float f, std::uint32_t seed) {
    const float fx = std::floor(px * f);
    const float fy = std::floor(py * f);
    const float fz = std::floor(pz * f);
    const float dx = fused(px, f, -fx);
    const float dy = fused(py, f, -fy);
    const float dz = fused(pz, f, -fz);
    return cell_noise(static_cast<std::uint32_t>(static_cast<std::int32_t>(fx)),
                      static_cast<std::uint32_t>(static_cast<std::int32_t>(fy)),
                      static_cast<std::uint32_t>(static_cast<std::int32_t>(fz)), dx, dy, dz, seed);
}

/// One octave at a double position times f (the lattice domain): q = p * f in double, the cell floor(q) wrapped to 32
/// bits, the fraction q - cell (exact in double) rounded to float. Every input is a function of the position alone.
VEACH_PROCGEN_INLINE float noise(double px, double py, double pz, double f, std::uint32_t seed) {
    const double qx = px * f;
    const double qy = py * f;
    const double qz = pz * f;
    const double cx = std::floor(qx);
    const double cy = std::floor(qy);
    const double cz = std::floor(qz);
    return cell_noise(static_cast<std::uint32_t>(static_cast<std::int64_t>(cx)),
                      static_cast<std::uint32_t>(static_cast<std::int64_t>(cy)),
                      static_cast<std::uint32_t>(static_cast<std::int64_t>(cz)), static_cast<float>(qx - cx),
                      static_cast<float>(qy - cy), static_cast<float>(qz - cz), seed);
}

inline float as_float(std::uint32_t bits) {
    return std::bit_cast<float>(bits);
}

inline double as_double(const std::uint32_t* words) {
    return std::bit_cast<double>(std::uint64_t{words[0]} | (std::uint64_t{words[1]} << 32));
}

// ---- batches and kernels
// ---------------------------------------------------------------------------------------------

/// One batch of samples. A domain fills either the float directions (cube faces) or the double positions (lattice).
/// Nothing else reaches a node: no level, no step, no chunk.
struct Batch {
    alignas(64) float x[max_batch];
    alignas(64) float y[max_batch];
    alignas(64) float z[max_batch];
    alignas(64) double px[max_batch];
    alignas(64) double py[max_batch];
    alignas(64) double pz[max_batch];
    /// The lattice positions projected onto the body's sphere (FieldProgram::sphere_radius_m), for sphere inputs.
    alignas(64) double sx[max_batch];
    alignas(64) double sy[max_batch];
    alignas(64) double sz[max_batch];
    alignas(64) float reg[max_registers][max_batch];
};

struct FaceDomain {
    /// The unit direction of sample i, in double.
    static bool direction(const Batch& b, std::size_t i, double& x, double& y, double& z) {
        x = b.x[i];
        y = b.y[i];
        z = b.z[i];
        return true;
    }
    /// The cube-face domain is the sphere itself: altitude 0.
    static double altitude(const Batch& /*b*/, std::size_t /*i*/, double /*radius*/) { return 0.0; }
    /// Directions are on the sphere already: a sphere input reads the same positions.
    static void octave(const Batch& b, bool /*sphere*/, float* __restrict out, std::size_t n, float f,
                       double /*lattice_f*/, float a, std::uint32_t seed) {
        const float* __restrict px = b.x;
        const float* __restrict py = b.y;
        const float* __restrict pz = b.z;
        for (std::size_t i = 0; i < n; ++i) {
            out[i] = out[i] + a * noise(px[i], py[i], pz[i], f, seed);
        }
    }
};

struct LatticeDomain {
    /// The unit direction of sample i from the lattice origin, in double; false at the origin itself.
    static bool direction(const Batch& b, std::size_t i, double& x, double& y, double& z) {
        const double len = std::sqrt(b.px[i] * b.px[i] + b.py[i] * b.py[i] + b.pz[i] * b.pz[i]);
        if (!(len > 0.0)) {
            x = y = z = 0.0;
            return false;
        }
        x = b.px[i] / len;
        y = b.py[i] / len;
        z = b.pz[i] / len;
        return true;
    }
    /// |p| - radius in realized meters, in double.
    static double altitude(const Batch& b, std::size_t i, double radius) {
        return std::sqrt(b.px[i] * b.px[i] + b.py[i] * b.py[i] + b.pz[i] * b.pz[i]) - radius;
    }
    static void octave(const Batch& b, bool sphere, float* __restrict out, std::size_t n, float /*face_f*/, double f,
                       float a, std::uint32_t seed) {
        const double* __restrict px = sphere ? b.sx : b.px;
        const double* __restrict py = sphere ? b.sy : b.py;
        const double* __restrict pz = sphere ? b.sz : b.pz;
        for (std::size_t i = 0; i < n; ++i) {
            out[i] = out[i] + a * noise(px[i], py[i], pz[i], f, seed);
        }
    }
};

template <class Domain>
void fbm_kernel(const Batch& b, bool sphere, float* __restrict out, std::size_t n, const std::uint32_t* payload) {
    const std::uint32_t octaves = payload[0];
    float frequency = as_float(payload[1]);
    const float lacunarity = as_float(payload[2]);
    const float gain = as_float(payload[3]);
    float amplitude = as_float(payload[4]);
    const std::uint32_t* lattice_f = payload + 5 + octaves;
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = 0.0f;
    }
    for (std::uint32_t o = 0; o < octaves; ++o) {
        Domain::octave(b, sphere, out, n, frequency, as_double(lattice_f + 2 * o), amplitude, payload[5 + o]);
        frequency = frequency * lacunarity;
        amplitude = amplitude * gain;
    }
}

/// smoothstep from 0 at e0 to 1 at e0 + 1 / inv: plain float arithmetic, the same on every evaluator.
inline float smooth_ramp(float x, float e0, float inv) {
    const float t = std::min(std::max((x - e0) * inv, 0.0f), 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/// veach:spots@1 at one point s on the sphere of radius R, in cells: the largest 1 - d / r over the spots near it.
/// Every cell c of the cubic lattice draws one candidate point (its corner plus a jitter from hash(seed, c)), kept
/// with probability `chance` and only if its projection onto the sphere stays in c; a kept spot has radius r (a
/// fraction of the cell, from a second hash) around that projection. r <= 0.5, so only the cells within r of s can
/// hold a spot that reaches it: at most the 27 around s. Double, + - * / sqrt floor and integer hashing (ADR 0043).
/// Its evaluation: the spots of the 27 cells around one base cell, each hashed the first time a sample is within reach
/// of its box and kept while consecutive samples share the base cell (nearly all of a chunk's where the cells are
/// larger than its spacing). Every sample makes the same box tests as without it, so no cell is hashed more often.
struct SpotCells {
    enum State : std::uint8_t { unknown, none, spot };
    double bx = 0.0, by = 0.0, bz = 0.0;
    bool valid = false;
    std::array<State, 27> state{};
    std::array<double, 27> tx{}, ty{}, tz{}, r{};
    double radius_cells = 0.0, chance = 0.0, r_lo = 0.0, r_hi = 0.0;
    std::uint64_t seed = 0;
    /// hash(seed, x, y, z) of the window's cells in steps (core/hash.hpp), each part made the first time a cell
    /// needs it: the x prefixes, the x-y prefixes and the z words. 0 is "not yet" (a part that hashes to 0 is only
    /// made again).
    std::array<std::uint64_t, 3> hx{}, wz{};
    std::array<std::uint64_t, 9> hxy{};

    void cell(std::size_t k, int dx, int dy, int dz) {
        const double cx = bx + dx;
        const double cy = by + dy;
        const double cz = bz + dz;
        state[k] = none;
        const auto ix = static_cast<std::int64_t>(cx);
        const auto iy = static_cast<std::int64_t>(cy);
        const auto iz = static_cast<std::int64_t>(cz);
        const auto x = static_cast<std::size_t>(dx + 1);
        const auto xy = static_cast<std::size_t>((dy + 1) * 3 + dx + 1);
        const auto z = static_cast<std::size_t>(dz + 1);
        if (hx[x] == 0) {
            hx[x] = hash_step(hash_start(seed), hash_word(static_cast<std::uint64_t>(ix)));
        }
        if (hxy[xy] == 0) {
            hxy[xy] = hash_step(hx[x], hash_word(static_cast<std::uint64_t>(iy)));
        }
        if (wz[z] == 0) {
            wz[z] = hash_word(static_cast<std::uint64_t>(iz));
        }
        const std::uint64_t h = hash_step(hxy[xy], wz[z]);  // hash(seed, ix, iy, iz)
        if (static_cast<double>(h >> 48) * (1.0 / 65536.0) >= chance) {
            return;
        }
        const double px = cx + (static_cast<double>(h & 0xFFFFu) + 0.5) * (1.0 / 65536.0);
        const double py = cy + (static_cast<double>((h >> 16) & 0xFFFFu) + 0.5) * (1.0 / 65536.0);
        const double pz = cz + (static_cast<double>((h >> 32) & 0xFFFFu) + 0.5) * (1.0 / 65536.0);
        const double len = std::sqrt(px * px + py * py + pz * pz);
        const double x1 = px * (radius_cells / len);
        const double y1 = py * (radius_cells / len);
        const double z1 = pz * (radius_cells / len);
        if (std::floor(x1) != cx || std::floor(y1) != cy || std::floor(z1) != cz) {
            return;  // the sphere does not pass through this cell where its candidate is
        }
        const std::uint64_t h2 = mix64(h ^ 0xD1B54A32D192ED03ULL);
        state[k] = spot;
        tx[k] = x1;
        ty[k] = y1;
        tz[k] = z1;
        r[k] = r_lo + (r_hi - r_lo) * (static_cast<double>(h2 >> 11) * (1.0 / 9007199254740992.0));
    }

    /// The largest 1 - d / r over the spots that reach s. A slab of neighbors that one axis's distance alone keeps out
    /// of reach is skipped whole: a cell's squared box distance is a sum of non-negative terms, which never rounds
    /// below one of them, so its cells fail the test anyway; the max takes the rest in any order.
    [[nodiscard]] double value(double sx, double sy, double sz) {
        const double x0 = std::floor(sx);
        const double y0 = std::floor(sy);
        const double z0 = std::floor(sz);
        if (!valid || x0 != bx || y0 != by || z0 != bz) {
            valid = true;
            bx = x0;
            by = y0;
            bz = z0;
            state.fill(unknown);
            hx.fill(0);
            hxy.fill(0);
            wz.fill(0);
        }
        const double reach2 = r_hi * r_hi;
        // Distance from s to the slab of cells at each offset along each axis (a spot in a cell lies inside its box).
        std::array<double, 3> ex{}, ey{}, ez{};
        for (std::size_t o = 0; o < 3; ++o) {
            const double d = static_cast<double>(o) - 1.0;
            ex[o] = std::max(std::max((bx + d) - sx, 0.0), sx - ((bx + d) + 1.0));
            ey[o] = std::max(std::max((by + d) - sy, 0.0), sy - ((by + d) + 1.0));
            ez[o] = std::max(std::max((bz + d) - sz, 0.0), sz - ((bz + d) + 1.0));
        }
        double best = 0.0;
        for (int dz = -1; dz <= 1; ++dz) {
            const double ez1 = ez[static_cast<std::size_t>(dz + 1)];
            if (ez1 * ez1 >= reach2) {
                continue;
            }
            for (int dy = -1; dy <= 1; ++dy) {
                const double ey1 = ey[static_cast<std::size_t>(dy + 1)];
                if (ey1 * ey1 >= reach2) {
                    continue;
                }
                for (int dx = -1; dx <= 1; ++dx) {
                    const double ex1 = ex[static_cast<std::size_t>(dx + 1)];
                    if (ex1 * ex1 + ey1 * ey1 + ez1 * ez1 >= reach2) {
                        continue;
                    }
                    const auto k = static_cast<std::size_t>(((dz + 1) * 3 + (dy + 1)) * 3 + (dx + 1));
                    if (state[k] == unknown) {
                        cell(k, dx, dy, dz);
                    }
                    if (state[k] != spot) {
                        continue;
                    }
                    const double qx = sx - tx[k];
                    const double qy = sy - ty[k];
                    const double qz = sz - tz[k];
                    const double d = std::sqrt(qx * qx + qy * qy + qz * qz);
                    best = std::max(best, 1.0 - d / r[k]);
                }
            }
        }
        return best;
    }
};

template <class Domain>
void spots_kernel(const Batch& b, float* __restrict out, std::size_t n, const std::uint32_t* payload) {
    const double radius_cells = as_double(payload + 2);
    const std::uint64_t seed = std::uint64_t{payload[4]} | (std::uint64_t{payload[5]} << 32);
    const double chance = as_float(payload[6]);
    const double r_lo = as_float(payload[7]);
    const double r_hi = as_float(payload[8]);
    SpotCells cells{.radius_cells = radius_cells, .chance = chance, .r_lo = r_lo, .r_hi = r_hi, .seed = seed};
    for (std::size_t i = 0; i < n; ++i) {
        double x = 0.0, y = 0.0, z = 0.0;
        out[i] = Domain::direction(b, i, x, y, z)
                     ? static_cast<float>(cells.value(x * radius_cells, y * radius_cells, z * radius_cells))
                     : 0.0f;
    }
}

/// veach:cells@1 at s (in cells): F2 - F1, the second-nearest point's distance minus the nearest's, over one point per
/// cell of the cubic lattice (anywhere in it, from hash(seed, cell)). 0 on the walls between Voronoi cells (joints),
/// below 1.9. Exact: the 27 cells around s first; a point outside them is at least 1 + the distance from s to its
/// cell's nearest face away, and where the second nearest found is farther than that, the 125 cells around s (the
/// second nearest is within 1 + sqrt(3) / 2 < 2 of s, a point outside those at least 2). So F1 and F2 are the true
/// distances: continuous and 1-Lipschitz. Double, + - * / sqrt floor and integer hashing (ADR 0043).
/// Its evaluation: the points of the 5 x 5 x 5 cells around one base cell (z then y then x), for the samples of a
/// batch that share it (nearly all of a chunk's), hashed once; the inner 27 at once, the rest when a sample needs
/// them.
struct CellPoints {
    bool valid = false;
    bool outer = false;  ///< the 98 outside the inner 27 are filled too
    double bx = 0.0, by = 0.0, bz = 0.0;
    std::array<double, 125> px{}, py{}, pz{};
    std::array<double, 125> pv{};  ///< each point's block value in [-1, 1] (veach:blocks@1)

    /// The point of the cell at (dx, dy, dz) from the base, given its hash(seed, x, y, z).
    void point(std::uint64_t h, int dx, int dy, int dz) {
        const std::size_t k = static_cast<std::size_t>(((dz + 2) * 5 + (dy + 2)) * 5 + (dx + 2));
        px[k] = (bx + dx) + (static_cast<double>(h & 0xFFFFu) + 0.5) * (1.0 / 65536.0);
        py[k] = (by + dy) + (static_cast<double>((h >> 16) & 0xFFFFu) + 0.5) * (1.0 / 65536.0);
        pz[k] = (bz + dz) + (static_cast<double>((h >> 32) & 0xFFFFu) + 0.5) * (1.0 / 65536.0);
        pv[k] = (static_cast<double>(h >> 48) + 0.5) * (2.0 / 65536.0) - 1.0;
    }
    /// The hashes of the cells within `reach` of the base in steps (core/hash.hpp): each axis's words and each x and
    /// x-y prefix once, then one step per cell, instead of seven mixes per cell. `ring` only: the cells with an offset
    /// of exactly `reach` on some axis.
    void hash_cells(std::uint64_t seed, int reach, bool ring) {
        const std::uint64_t h0 = hash_start(seed);
        std::array<std::uint64_t, 5> hx{}, wy{}, wz{};
        for (int d = -reach; d <= reach; ++d) {
            const auto i = static_cast<std::size_t>(d + 2);
            hx[i] = hash_step(h0, hash_word(static_cast<std::uint64_t>(static_cast<std::int64_t>(bx + d))));
            wy[i] = hash_word(static_cast<std::uint64_t>(static_cast<std::int64_t>(by + d)));
            wz[i] = hash_word(static_cast<std::uint64_t>(static_cast<std::int64_t>(bz + d)));
        }
        for (int dx = -reach; dx <= reach; ++dx) {
            for (int dy = -reach; dy <= reach; ++dy) {
                const std::uint64_t hxy =
                    hash_step(hx[static_cast<std::size_t>(dx + 2)], wy[static_cast<std::size_t>(dy + 2)]);
                for (int dz = -reach; dz <= reach; ++dz) {
                    if (ring && std::abs(dx) != reach && std::abs(dy) != reach && std::abs(dz) != reach) {
                        continue;
                    }
                    point(hash_step(hxy, wz[static_cast<std::size_t>(dz + 2)]), dx, dy, dz);
                }
            }
        }
    }
    void fill(double x, double y, double z, std::uint64_t seed) {
        valid = true;
        outer = false;
        bx = x;
        by = y;
        bz = z;
        hash_cells(seed, 1, false);
    }
    void fill_outer(std::uint64_t seed) {
        outer = true;
        hash_cells(seed, 2, true);
    }
    /// The nearest two squared distances from s to the points of the cells within `reach` (1 or 2) of the base cell.
    void scan(double sx, double sy, double sz, int reach, double& d1, double& d2) const {
        d1 = 1.0e30;
        d2 = 1.0e30;
        for (int dz = -reach; dz <= reach; ++dz) {
            for (int dy = -reach; dy <= reach; ++dy) {
                for (int dx = -reach; dx <= reach; ++dx) {
                    const std::size_t k = static_cast<std::size_t>(((dz + 2) * 5 + (dy + 2)) * 5 + (dx + 2));
                    const double qx = px[k] - sx;
                    const double qy = py[k] - sy;
                    const double qz = pz[k] - sz;
                    const double d = qx * qx + qy * qy + qz * qz;
                    // The two smallest, without branches: the same pair as keeping them in order by tests.
                    d2 = std::min(d2, std::max(d1, d));
                    d1 = std::min(d1, d);
                }
            }
        }
    }
    /// F2 - F1 at s (its base cell this one).
    [[nodiscard]] double value(double sx, double sy, double sz, std::uint64_t seed) {
        double d1 = 0.0, d2 = 0.0;
        scan(sx, sy, sz, 1, d1, d2);
        const double fx = sx - std::floor(sx);
        const double fy = sy - std::floor(sy);
        const double fz = sz - std::floor(sz);
        const double edge = std::min(std::min(std::min(fx, 1.0 - fx), std::min(fy, 1.0 - fy)), std::min(fz, 1.0 - fz));
        const double out = 1.0 + edge;
        if (d2 > out * out) {
            if (!outer) {
                fill_outer(seed);
            }
            scan(sx, sy, sz, 2, d1, d2);
        }
        return std::sqrt(d2) - std::sqrt(d1);
    }
};

/// veach:blocks@1 at s (its base cell this one): the blocks' values weighted by 1 - smoothstep(0, j, d_k - d1)
/// (d_k each point's distance, d1 the nearest's): the nearest block's value inside it, the mean of two at the wall
/// between them, continuous everywhere (a point enters the sum with weight 0). Every point within d1 + j is summed:
/// the inner 27 cells hold them unless d1 + j passes 1 + the distance to the base cell's nearest face, then the 125
/// (d1 <= sqrt(3) and j <= 0.25 keep d1 + j under 2, where the points outside them start). Double, + - * / sqrt floor
/// and integer hashing (ADR 0043).
[[nodiscard]] double blocks_value(CellPoints& c, double sx, double sy, double sz, double j, std::uint64_t seed) {
    double d1 = 0.0, d2 = 0.0;
    c.scan(sx, sy, sz, 1, d1, d2);
    const double fx = sx - std::floor(sx);
    const double fy = sy - std::floor(sy);
    const double fz = sz - std::floor(sz);
    const double edge = std::min(std::min(std::min(fx, 1.0 - fx), std::min(fy, 1.0 - fy)), std::min(fz, 1.0 - fz));
    const double nearest = std::sqrt(d1);
    int reach = 1;
    if (nearest + j > 1.0 + edge) {
        if (!c.outer) {
            c.fill_outer(seed);
        }
        reach = 2;
        c.scan(sx, sy, sz, 2, d1, d2);
    }
    const double first = std::sqrt(d1);
    // Past (first + j)^2, with a margin far above the rounding of the test below, a point's t is at least 1.
    const double far = first + j;
    const double far2 = far * far * (1.0 + 1.0e-9) + 1.0e-12;
    double sum = 0.0, weight = 0.0;
    for (int dz = -reach; dz <= reach; ++dz) {
        for (int dy = -reach; dy <= reach; ++dy) {
            for (int dx = -reach; dx <= reach; ++dx) {
                const std::size_t k = static_cast<std::size_t>(((dz + 2) * 5 + (dy + 2)) * 5 + (dx + 2));
                const double qx = c.px[k] - sx;
                const double qy = c.py[k] - sy;
                const double qz = c.pz[k] - sz;
                const double q2 = qx * qx + qy * qy + qz * qz;
                if (q2 > far2) {
                    continue;  // t >= 1 below for certain: no weight, no square root
                }
                const double t = (std::sqrt(q2) - first) / j;
                if (t >= 1.0) {
                    continue;
                }
                const double w = 1.0 - t * t * (3.0 - 2.0 * t);
                sum += w * c.pv[k];
                weight += w;
            }
        }
    }
    return sum / weight;
}

/// veach:cells@1 over many samples, reusing each base cell's points while consecutive samples share it.
struct CellsBatch {
    CellPoints points;
    std::uint64_t seed = 0;
    [[nodiscard]] double value(double sx, double sy, double sz) {
        const double bx = std::floor(sx);
        const double by = std::floor(sy);
        const double bz = std::floor(sz);
        if (!points.valid || bx != points.bx || by != points.by || bz != points.bz) {
            points.fill(bx, by, bz, seed);
        }
        return points.value(sx, sy, sz, seed);
    }
};

template <class Domain>
void cells_kernel(const Batch& b, bool sphere, float* __restrict out, std::size_t n, const std::uint32_t* payload);

/// veach:blocks@1 over many samples, the points of each base cell reused as veach:cells@1 does.
template <class Domain>
void blocks_kernel(const Batch& b, bool sphere, float* __restrict out, std::size_t n, const std::uint32_t* payload) {
    const std::uint64_t seed = std::uint64_t{payload[1]} | (std::uint64_t{payload[2]} << 32);
    const double j = as_float(payload[5]);
    CellPoints points;
    const auto at = [&](double sx, double sy, double sz) {
        const double bx = std::floor(sx);
        const double by = std::floor(sy);
        const double bz = std::floor(sz);
        if (!points.valid || bx != points.bx || by != points.by || bz != points.bz) {
            points.fill(bx, by, bz, seed);
        }
        return static_cast<float>(blocks_value(points, sx, sy, sz, j, seed));
    };
    if constexpr (std::is_same_v<Domain, FaceDomain>) {
        const double f = as_float(payload[0]);
        for (std::size_t i = 0; i < n; ++i) {
            out[i] = at(b.x[i] * f, b.y[i] * f, b.z[i] * f);
        }
    } else {
        const double f = as_double(payload + 3);
        const double* px = sphere ? b.sx : b.px;
        const double* py = sphere ? b.sy : b.py;
        const double* pz = sphere ? b.sz : b.pz;
        for (std::size_t i = 0; i < n; ++i) {
            out[i] = at(px[i] * f, py[i] * f, pz[i] * f);
        }
    }
}

template <>
void cells_kernel<FaceDomain>(const Batch& b, bool /*sphere*/, float* __restrict out, std::size_t n,
                              const std::uint32_t* payload) {
    const double f = as_float(payload[0]);
    const std::uint64_t seed = std::uint64_t{payload[1]} | (std::uint64_t{payload[2]} << 32);
    CellsBatch cells{.seed = seed};
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = static_cast<float>(cells.value(b.x[i] * f, b.y[i] * f, b.z[i] * f));
    }
}

template <>
void cells_kernel<LatticeDomain>(const Batch& b, bool sphere, float* __restrict out, std::size_t n,
                                 const std::uint32_t* payload) {
    const std::uint64_t seed = std::uint64_t{payload[1]} | (std::uint64_t{payload[2]} << 32);
    const double f = as_double(payload + 3);
    const double* px = sphere ? b.sx : b.px;
    const double* py = sphere ? b.sy : b.py;
    const double* pz = sphere ? b.sz : b.pz;
    CellsBatch cells{.seed = seed};
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = static_cast<float>(cells.value(px[i] * f, py[i] * f, pz[i] * f));
    }
}

/// veach:strata@1 at one value x: rock layers of thickness T (layer k spans [kT, (k+1)T)), each with its own cliff
/// share c (from hash(seed, k)) in [c_lo, c_hi]. With f the position in the layer, the soft part f < a = 1 - c
/// rises at `bench` times the cut's slope, the hard part f >= a climbs the rest to the next layer's base along a
/// smoothstep (the cliff). The result is T (v(f) - f): what the layering adds to a cut surface at height x. Continuous
/// (v(0) = 0, v(1) = 1), so the layers meet without steps. Float + - * / floor and integer hashing (ADR 0043).
inline float strata_value(float x, float thickness, float inv_thickness, float c_lo, float c_hi, float bench,
                          std::uint64_t seed) {
    const float u = x * inv_thickness;
    const float k = std::floor(u);
    const float f = u - k;
    const std::uint64_t h = veach::hash(seed, static_cast<std::uint64_t>(static_cast<std::int64_t>(k)));
    const float c = c_lo + (c_hi - c_lo) * (static_cast<float>(h >> 40) * (1.0f / 16777216.0f));
    const float a = 1.0f - c;
    float v = 0.0f;
    if (f < a) {
        v = bench * f;
    } else {
        const float t = std::min((f - a) / c, 1.0f);
        const float s = t * t * (3.0f - 2.0f * t);
        const float base = bench * a;
        v = base + (1.0f - base) * s;
    }
    return thickness * (v - f);
}

/// Runs the op list over the batch. `trace` (one sample) receives each op's result in op order.
template <class Domain>
void run(const FieldProgram& program, Batch& b, std::size_t n, float* trace = nullptr) {
    const std::uint32_t* w = program.words.data();
    const std::size_t end = program.words.size();
    std::size_t pc = 0;
    while (pc < end) {
        const auto op = static_cast<Op>(w[pc]);
        float* __restrict d = b.reg[w[pc + 1]];
        const float* __restrict ra = b.reg[w[pc + 2]];
        const float* __restrict rb = b.reg[w[pc + 3]];
        const float* __restrict rc = b.reg[w[pc + 4]];
        const std::uint32_t* payload = w + pc + op_header_words;
        switch (op) {
            case Op::fbm: fbm_kernel<Domain>(b, w[pc + 2] == 1, d, n, payload); break;
            case Op::ridge: {
                const float offset = as_float(payload[0]);
                for (std::size_t i = 0; i < n; ++i) {
                    const float r = offset - std::fabs(ra[i]);
                    d[i] = r * r;
                }
                break;
            }
            case Op::remap: {
                const float m = as_float(payload[0]);
                const float k = as_float(payload[1]);
                for (std::size_t i = 0; i < n; ++i) {
                    d[i] = ra[i] * m + k;
                }
                break;
            }
            case Op::clamp: {
                const float lo = as_float(payload[0]);
                const float hi = as_float(payload[1]);
                for (std::size_t i = 0; i < n; ++i) {
                    d[i] = std::min(std::max(ra[i], lo), hi);
                }
                break;
            }
            case Op::blend:
                for (std::size_t i = 0; i < n; ++i) {
                    d[i] = ra[i] + rc[i] * (rb[i] - ra[i]);
                }
                break;
            case Op::add:
                for (std::size_t i = 0; i < n; ++i) {
                    d[i] = ra[i] + rb[i];
                }
                break;
            case Op::mul:
                for (std::size_t i = 0; i < n; ++i) {
                    d[i] = ra[i] * rb[i];
                }
                break;
            case Op::axis: {
                const std::uint32_t axis = payload[0];
                for (std::size_t i = 0; i < n; ++i) {
                    double x = 0.0, y = 0.0, z = 0.0;
                    static_cast<void>(Domain::direction(b, i, x, y, z));
                    d[i] = static_cast<float>(axis == 0 ? x : (axis == 1 ? y : z));
                }
                break;
            }
            case Op::window: {
                const float lo0 = as_float(payload[0]);
                const float lo_inv = as_float(payload[1]);
                const float hi0 = as_float(payload[2]);
                const float hi_inv = as_float(payload[3]);
                const bool has_lo = payload[4] != 0;
                const bool has_hi = payload[5] != 0;
                for (std::size_t i = 0; i < n; ++i) {
                    const float up = has_lo ? smooth_ramp(ra[i], lo0, lo_inv) : 1.0f;
                    const float down = has_hi ? 1.0f - smooth_ramp(ra[i], hi0, hi_inv) : 1.0f;
                    d[i] = up * down;
                }
                break;
            }
            case Op::terrace: {
                // y = a * steps; each step k is flat, then rises to k + 1 over its last 1 / sharpness (a smoothstep).
                const float steps = as_float(payload[0]);
                const float inv_steps = as_float(payload[1]);
                const float sharpness = as_float(payload[2]);
                for (std::size_t i = 0; i < n; ++i) {
                    const float y = ra[i] * steps;
                    const float k = std::floor(y);
                    const float f = y - k;
                    float g = std::min(std::max((f - 1.0f) * sharpness + 1.0f, 0.0f), 1.0f);
                    g = g * g * (3.0f - 2.0f * g);
                    d[i] = (k + g) * inv_steps;
                }
                break;
            }
            case Op::min:
                for (std::size_t i = 0; i < n; ++i) {
                    d[i] = std::min(ra[i], rb[i]);
                }
                break;
            case Op::max:
                for (std::size_t i = 0; i < n; ++i) {
                    d[i] = std::max(ra[i], rb[i]);
                }
                break;
            case Op::spots: spots_kernel<Domain>(b, d, n, payload); break;
            case Op::abs:
                for (std::size_t i = 0; i < n; ++i) {
                    d[i] = std::fabs(ra[i]);
                }
                break;
            case Op::strata: {
                const float thickness = as_float(payload[0]);
                const float inv = as_float(payload[1]);
                const float c_lo = as_float(payload[2]);
                const float c_hi = as_float(payload[3]);
                const float bench = as_float(payload[4]);
                const std::uint64_t seed = std::uint64_t{payload[5]} | (std::uint64_t{payload[6]} << 32);
                for (std::size_t i = 0; i < n; ++i) {
                    d[i] = strata_value(ra[i], thickness, inv, c_lo, c_hi, bench, seed);
                }
                break;
            }
            case Op::altitude: {
                const double radius = as_double(payload);
                const float lo = as_float(payload[2]);
                const float hi = as_float(payload[3]);
                for (std::size_t i = 0; i < n; ++i) {
                    d[i] = std::min(std::max(static_cast<float>(Domain::altitude(b, i, radius)), lo), hi);
                }
                break;
            }
            case Op::fold: {
                const float period = as_float(payload[0]);
                const float inv = as_float(payload[1]);
                for (std::size_t i = 0; i < n; ++i) {
                    const float k = std::floor(ra[i] * inv + 0.5f);
                    d[i] = std::fabs(ra[i] - k * period);
                }
                break;
            }
            case Op::cells: cells_kernel<Domain>(b, w[pc + 2] == 1, d, n, payload); break;
            case Op::blocks: blocks_kernel<Domain>(b, w[pc + 2] == 1, d, n, payload); break;
            case Op::map: {
                // A FieldMap channel at the sample's direction (field_map.hpp): a double B-spline, rounded once.
                const FieldMap& map = *program.maps[payload[0]];
                const std::size_t channel = payload[1];
                const auto outside = static_cast<double>(map.channel(channel).outside);
                for (std::size_t i = 0; i < n; ++i) {
                    std::array<double, 3> dir{};
                    d[i] = static_cast<float>(Domain::direction(b, i, dir[0], dir[1], dir[2]) ? map.sample(channel, dir)
                                                                                              : outside);
                }
                break;
            }
            case Op::constant: {
                const float v = as_float(payload[0]);
                for (std::size_t i = 0; i < n; ++i) {
                    d[i] = v;
                }
                break;
            }
        }
        if (trace != nullptr) {
            *trace++ = d[0];
        }
        pc += op_header_words + w[pc + 5];
    }
}

/// The batch's lattice positions onto the sphere of radius r, in double: p * (r / |p|) (the origin stays).
void project(Batch& b, std::size_t n, double r) {
    for (std::size_t i = 0; i < n; ++i) {
        const double len = std::sqrt(b.px[i] * b.px[i] + b.py[i] * b.py[i] + b.pz[i] * b.pz[i]);
        const double k = len > 0.0 ? r / len : 0.0;
        b.sx[i] = b.px[i] * k;
        b.sy[i] = b.py[i] * k;
        b.sz[i] = b.pz[i] * k;
    }
}

/// Evaluates samples [begin, end) of `samples`: fill(batch, first, n) writes the positions of samples
/// [first, first + n) into the batch, and each output lands at out[o * samples + i].
template <class Domain, class Fill>
void drive(const FieldProgram& program, std::size_t samples, std::size_t begin, std::size_t end, std::span<float> out,
           std::uint32_t width, Fill&& fill) {
    VEACH_ASSERT(width >= 1 && width <= max_batch, "field graph: EvalOptions::batch must be 1 to 256");
    // One batch per thread, reused: small evaluations (a box bound's few points) would otherwise spend more time
    // allocating it than evaluating. drive() never runs nested on one thread.
    thread_local const std::unique_ptr<Batch> batch = std::make_unique_for_overwrite<Batch>();
    for (std::size_t s = begin; s < end; s += width) {
        const std::size_t n = std::min<std::size_t>(width, end - s);
        fill(*batch, s, n);
        if (program.sphere_radius_m > 0.0) {
            project(*batch, n, program.sphere_radius_m);
        }
        run<Domain>(program, *batch, n);
        for (std::size_t o = 0; o < program.outputs.size(); ++o) {
            std::memcpy(out.data() + o * samples + s, batch->reg[program.outputs[o].reg], n * sizeof(float));
        }
    }
}

void check_out(const FieldProgram& program, std::size_t samples, std::span<float> out) {
    VEACH_ASSERT(out.size() == program.outputs.size() * samples,
                 "field graph: `out` must hold program.outputs.size() * samples floats (planar)");
}

/// Lattice point to body-fixed meters: origin + i * spacing, in double.
void lattice_position(const Lattice& lattice, const LatticePoint& p, Batch& b, std::size_t k) {
    b.px[k] = lattice.origin_m[0] + static_cast<double>(p[0]) * lattice.spacing_m;
    b.py[k] = lattice.origin_m[1] + static_cast<double>(p[1]) * lattice.spacing_m;
    b.pz[k] = lattice.origin_m[2] + static_cast<double>(p[2]) * lattice.spacing_m;
}

void evaluate_box(const FieldProgram& program, const Lattice& lattice, const LatticeBox& box, std::size_t begin,
                  std::size_t end, std::span<float> out, std::uint32_t width) {
    drive<LatticeDomain>(program, box.size(), begin, end, out, width, [&](Batch& b, std::size_t first, std::size_t n) {
        for (std::size_t k = 0; k < n; ++k) {
            lattice_position(lattice, box.point(first + k), b, k);
        }
    });
}

}  // namespace

LatticePoint LatticeBox::point(std::size_t index) const {
    const std::size_t x = index % count[0];
    const std::size_t y = (index / count[0]) % count[1];
    const std::size_t z = index / (std::size_t{count[0]} * count[1]);
    return {first[0] + step * static_cast<std::int64_t>(x), first[1] + step * static_cast<std::int64_t>(y),
            first[2] + step * static_cast<std::int64_t>(z)};
}

void evaluate(const FieldProgram& program, const Lattice& lattice, std::span<const LatticePoint> points,
              std::span<float> out, EvalOptions options) {
    check_out(program, points.size(), out);
    drive<LatticeDomain>(program, points.size(), 0, points.size(), out, options.batch,
                         [&](Batch& b, std::size_t first, std::size_t n) {
                             for (std::size_t k = 0; k < n; ++k) {
                                 lattice_position(lattice, points[first + k], b, k);
                             }
                         });
}

void evaluate(const FieldProgram& program, const Lattice& lattice, const LatticeBox& box, std::span<float> out,
              EvalOptions options) {
    check_out(program, box.size(), out);
    evaluate_box(program, lattice, box, 0, box.size(), out, options.batch);
}

void evaluate(JobSystem& jobs, const FieldProgram& program, const Lattice& lattice, const LatticeBox& box,
              std::span<float> out) {
    check_out(program, box.size(), out);
    jobs.parallel_for("procgen: field", box.size(), parallel_grain, [&](std::size_t begin, std::size_t end) {
        evaluate_box(program, lattice, box, begin, end, out, max_batch);
    });
}

void evaluate(const FieldProgram& program, const FaceRegion& r, std::span<float> out, EvalOptions options) {
    check_out(program, r.size(), out);
    const std::uint32_t res = r.resolution;
    const float step = 2.0f / static_cast<float>(res);
    drive<FaceDomain>(program, r.size(), 0, r.size(), out, options.batch,
                      [&](Batch& b, std::size_t first, std::size_t n) {
                          for (std::size_t k = 0; k < n; ++k) {
                              const auto i = static_cast<std::uint32_t>((first + k) % res);
                              const auto j = static_cast<std::uint32_t>((first + k) / res);
                              const float u = (static_cast<float>(i) + 0.5f) * step - 1.0f;
                              const float v = 1.0f - (static_cast<float>(j) + 0.5f) * step;
                              const float cx = r.center[0] + u * r.right[0] + v * r.up[0];
                              const float cy = r.center[1] + u * r.right[1] + v * r.up[1];
                              const float cz = r.center[2] + u * r.right[2] + v * r.up[2];
                              const float len = std::sqrt(std::fma(cx, cx, std::fma(cy, cy, cz * cz)));
                              b.x[k] = cx / len;
                              b.y[k] = cy / len;
                              b.z[k] = cz / len;
                          }
                      });
}

void evaluate(const FieldProgram& program, std::span<const std::array<double, 3>> positions, std::span<float> out,
              EvalOptions options) {
    check_out(program, positions.size(), out);
    drive<LatticeDomain>(program, positions.size(), 0, positions.size(), out, options.batch,
                         [&](Batch& b, std::size_t first, std::size_t n) {
                             for (std::size_t k = 0; k < n; ++k) {
                                 // lattice_position's arithmetic for the origin at the position and point 0.
                                 const std::array<double, 3>& p = positions[first + k];
                                 b.px[k] = p[0] + 0.0 * 1.0;
                                 b.py[k] = p[1] + 0.0 * 1.0;
                                 b.pz[k] = p[2] + 0.0 * 1.0;
                             }
                         });
}

namespace {

/// A radius that holds a distance computed in double: a part in 10^12 and a nanometer more.
double holding(double r2) {
    return std::sqrt(r2) * (1.0 + 1.0e-12) + 1.0e-9;
}

}  // namespace

void evaluate_local(const FieldProgram& program, const Lattice& lattice, std::span<const LatticePoint> points,
                    std::span<float> out) {
    if (points.size() < local_min_points) {
        evaluate(program, lattice, points, out);
        return;
    }
    LatticePoint lo = points.front(), hi = points.front();
    for (const LatticePoint& p : points) {
        for (std::size_t a = 0; a < 3; ++a) {
            lo[a] = std::min(lo[a], p[a]);
            hi[a] = std::max(hi[a], p[a]);
        }
    }
    LatticePoint center{};
    for (std::size_t a = 0; a < 3; ++a) {
        center[a] = lo[a] + (hi[a] - lo[a]) / 2;
    }
    double r2 = 0.0;
    for (const LatticePoint& p : points) {
        double d2 = 0.0;
        for (std::size_t a = 0; a < 3; ++a) {
            const double d = static_cast<double>(p[a] - center[a]) * lattice.spacing_m;
            d2 += d * d;
        }
        r2 = std::max(r2, d2);
    }
    const double radius = holding(r2);
    if (radius > local_max_radius_m) {
        evaluate(program, lattice, points, out);
        return;
    }
    evaluate(specialize(program, lattice, center, radius), lattice, points, out);
}

void evaluate_local(const FieldProgram& program, std::span<const std::array<double, 3>> positions,
                    std::span<float> out) {
    if (positions.size() < local_min_points) {
        evaluate(program, positions, out);
        return;
    }
    std::array<double, 3> lo = positions.front(), hi = positions.front();
    for (const std::array<double, 3>& p : positions) {
        for (std::size_t a = 0; a < 3; ++a) {
            lo[a] = std::min(lo[a], p[a]);
            hi[a] = std::max(hi[a], p[a]);
        }
    }
    const std::array<double, 3> c{0.5 * (lo[0] + hi[0]), 0.5 * (lo[1] + hi[1]), 0.5 * (lo[2] + hi[2])};
    double r2 = 0.0;
    for (const std::array<double, 3>& p : positions) {
        const double dx = p[0] - c[0];
        const double dy = p[1] - c[1];
        const double dz = p[2] - c[2];
        r2 = std::max(r2, dx * dx + dy * dy + dz * dz);
    }
    // The ball around c: specialize() takes a lattice point, so the lattice is placed with its origin there.
    const double radius = holding(r2);
    if (radius > local_max_radius_m) {
        evaluate(program, positions, out);
        return;
    }
    const Lattice at{.spacing_m = 1.0, .origin_m = c};
    evaluate(specialize(program, at, {0, 0, 0}, radius), positions, out);
}

void evaluate(const FieldProgram& program, std::span<const std::array<float, 3>> unit_directions, std::span<float> out,
              EvalOptions options) {
    check_out(program, unit_directions.size(), out);
    drive<FaceDomain>(program, unit_directions.size(), 0, unit_directions.size(), out, options.batch,
                      [&](Batch& b, std::size_t first, std::size_t n) {
                          for (std::size_t k = 0; k < n; ++k) {
                              b.x[k] = unit_directions[first + k][0];
                              b.y[k] = unit_directions[first + k][1];
                              b.z[k] = unit_directions[first + k][2];
                          }
                      });
}

void trace_point(const FieldProgram& program, const Lattice& lattice, const LatticePoint& point,
                 std::span<float> per_op) {
    thread_local const std::unique_ptr<Batch> batch = std::make_unique_for_overwrite<Batch>();
    lattice_position(lattice, point, *batch, 0);
    if (program.sphere_radius_m > 0.0) {
        project(*batch, 1, program.sphere_radius_m);
    }
    run<LatticeDomain>(program, *batch, 1, per_op.data());
}

float gradient_noise(float x, float y, float z, float frequency, std::uint32_t seed) {
    return noise(x, y, z, frequency, seed);
}

}  // namespace veach::procgen
