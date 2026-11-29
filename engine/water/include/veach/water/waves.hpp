#pragma once

// veach: canonical
// Canonical waves (docs/specs/water/spec.md, ADR 0110): the long waves of a sea, the same bits on every machine, so a
// ship floats on the same water on the server and every client without sending it (ADR 0043, 0056).
//
// The technique is the owner's (Zelo Water: docs/research/water-sky-weather-study.md section 4.2), made canonical:
//
//   - A JONSWAP spectrum with Hasselmann spreading, drawn with veach::dmath, its Gaussian draws from veach::hash keyed
//   by
//     (seed, chart face, cascade, wave index): the draws never depend on the wind, so two sea states of one face share
//     their phases and a blend of them is a coherent sea, not two seas cancelling.
//   - Every angular frequency is a whole multiple m of q = 2π / 1000 s, so every wave repeats every 1000 s. At tick n
//     (60 Hz, ADR 0047) a wave's phase is the integer (m n) mod 60,000 and its cis comes from one table built with
//     dmath: no transcendental per step, no drift at any tick, exact for any tick.
//   - The field is two periodic grids (the canonical band: cascade 0's 500 m patch whole, cascade 1's 85 m patch to 16
//     cycles, wavelengths down to about 5.3 m), inverse-transformed by a fixed-order radix-2 FFT whose twiddles come
//     from dmath; queries are Catmull-Rom on the grids. Only + - * / and dmath: canonical under ADR 0043's strict FP.
//
// A grid's coordinates are a chart's meters (veach/water/ocean.hpp puts charts on a sphere); x and y are taken modulo
// each patch in double, so a point 10,000 km from the chart's origin keeps sub-millimeter phase.

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace veach::water {

struct Complex {
    double re = 0.0;
    double im = 0.0;
    friend constexpr Complex operator+(Complex a, Complex b) { return {a.re + b.re, a.im + b.im}; }
    friend constexpr Complex operator-(Complex a, Complex b) { return {a.re - b.re, a.im - b.im}; }
    friend constexpr Complex operator*(Complex a, Complex b) {
        return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re};
    }
    friend constexpr Complex operator*(Complex a, double s) { return {a.re * s, a.im * s}; }
    [[nodiscard]] constexpr Complex conj() const { return {re, -im}; }
    [[nodiscard]] constexpr Complex times_i() const { return {-im, re}; }
    friend constexpr bool operator==(Complex, Complex) = default;
};

inline constexpr double two_pi = 6.283185307179586476925286766559;
/// Every wave repeats on this period (the owner's TIME_PERIOD): seconds, a whole number.
inline constexpr std::int64_t wave_period_s = 1000;
/// Ticks per second of the fixed step (ADR 0047).
inline constexpr std::int64_t wave_ticks_per_second = 60;
/// The phase table's size: one entry per tick of the period.
inline constexpr std::int64_t phase_steps = wave_period_s * wave_ticks_per_second;
/// The quantum of angular frequency, rad/s: every ω is m × this.
inline constexpr double omega_quantum = two_pi / static_cast<double>(wave_period_s);

/// cis(2π j / phase_steps) for j in [0, phase_steps), from dmath, built once.
[[nodiscard]] std::span<const Complex> phase_table();

/// The phase index of a wave of ω = m q at `tick` (any sign): (m × tick) mod phase_steps, exact.
[[nodiscard]] constexpr std::uint32_t phase_index(std::int32_t m, std::int64_t tick) {
    std::int64_t n = tick % phase_steps;
    n = n < 0 ? n + phase_steps : n;
    std::int64_t mm = m % phase_steps;
    mm = mm < 0 ? mm + phase_steps : mm;
    return static_cast<std::uint32_t>((mm * n) % phase_steps);
}

/// The patches of the three cascades (the owner's, incommensurate so their sum never tiles), m. The GPU draws all
/// three (the visual layer, VCH-155 phase 5); the canonical band is cascade 0 and the long end of cascade 1.
inline constexpr std::array<double, 3> cascade_sizes_m{500.0, 85.0, 13.0};
/// Cascade c > 0 holds wavenumbers from 2π / size × overlap (the owner's CASCADE_OVERLAP).
inline constexpr double cascade_overlap = 6.0;
/// The GPU cascades' grids (texels per side): waves with |index| >= half of it are left out everywhere.
inline constexpr std::int32_t cascade_grid = 256;

/// One band of the canonical layer: a cascade, the waves of it with |ix|, |iy| <= radius (cycles per patch), and the
/// grid they are transformed on (a power of two, at least 3.5 samples per shortest wave).
struct BandLayout {
    std::uint32_t cascade = 0;
    std::int32_t radius = 0;
    std::uint32_t grid = 0;
};
/// Cascade 0 whole (its band ends at 35.3 cycles), cascade 1 to 16 cycles (λ >= 5.3 m): the waves that move a hull.
inline constexpr std::array<BandLayout, 2> canonical_bands{{{0, 36, 128}, {1, 16, 64}}};

/// What a sea's spectrum depends on besides the wind (ADR 0110). Canonical inputs.
struct WaveSettings {
    std::uint64_t seed = 0;     ///< the body's water seed
    double gravity = 9.81;      ///< m/s² at sea level
    double choppiness = 0.9;    ///< horizontal displacement λ (crests sharpen); the owner's default
    double fetch_m = 300000.0;  ///< distance the wind has blown over water (later from the mask's openness)
    double swell = 0.0;         ///< 0 a wind sea .. 1 long-crested swell (Horvath's term)
    double spread = 0.2;        ///< share of the energy spread evenly over directions
};

/// One wave of a band: wave index (ix, iy) (k = 2π (ix, iy) / size), ω = m q, h0(k) and conj(h0(-k)).
struct Wave {
    std::int32_t ix = 0;
    std::int32_t iy = 0;
    std::int32_t m = 0;
    Complex h0;
    Complex h0_minus;
};

struct BandSpectrum {
    BandLayout layout;
    double size_m = 0.0;
    std::vector<Wave> waves;  ///< in (iy, ix) order, the non-zero ones only
};

/// A sea state's canonical spectrum on one chart face.
struct Spectrum {
    std::array<BandSpectrum, 2> bands;
    double wind_speed = 0.0;            ///< m/s, 10 m above the surface
    double wind_angle = 0.0;            ///< radians in the chart's axes, from +x toward +y: where the wind blows to
    std::uint32_t face = 0;             ///< the chart face its draws belong to
    double significant_height_m = 0.0;  ///< 4σ of the canonical band
    double peak_wavelength_m = 0.0;
};

/// The canonical band's spectrum for a wind on a chart face. Calm (speed <= 0) has no waves. Deterministic: the same
/// inputs give the same bits on every platform.
[[nodiscard]] Spectrum draw_spectrum(const WaveSettings& settings, std::uint32_t face, double wind_speed,
                                     double wind_angle);

/// The visual band (VCH-155 phase 5, visual tier: only the renderer reads it): the short waves the canonical band
/// leaves out, from the same spectrum and the same Gaussian draws. Band 0 is cascade 1 past the canonical square
/// (|ix| or |iy| > 16) out to its band's end (λ >= 2.2 m), band 1 cascade 2 (13 m patch) to 32 cycles (λ >= 0.4 m);
/// shorter waves are only roughness (visual_tail_slope_variance).
inline constexpr std::array<BandLayout, 2> visual_bands{{{1, 40, 128}, {2, 32, 128}}};

/// The visual band's spectrum for a wind on a chart face (the waves of canonical_bands are left out). Deterministic,
/// but not part of the canonical contract.
[[nodiscard]] std::array<BandSpectrum, 2> draw_visual_bands(const WaveSettings& settings, std::uint32_t face,
                                                            double wind_speed, double wind_angle);

/// The mean square slope of a band's waves (both directions summed): Σ k² (|h0|² + |h0(-k)|²).
[[nodiscard]] double slope_variance(const BandSpectrum& band);

/// The mean square slope of a wind sea in total (Cox and Munk 1954, clean surface: 0.003 + 5.12e-3 U), what the
/// sun's glint from far away spreads by. The part no band draws is roughness.
[[nodiscard]] constexpr double total_slope_variance(double wind_speed) {
    return wind_speed <= 0.0 ? 0.0 : 0.003 + 5.12e-3 * wind_speed;
}

/// The surface at one point of a chart: displacement (horizontal along the chart's x and y, height h) and velocity.
struct WaveSample {
    double dx = 0.0, dy = 0.0, h = 0.0;
    double vx = 0.0, vy = 0.0, vh = 0.0;
    WaveSample& operator+=(const WaveSample& o) {
        dx += o.dx, dy += o.dy, h += o.h, vx += o.vx, vy += o.vy, vh += o.vh;
        return *this;
    }
    friend WaveSample operator*(WaveSample s, double w) {
        return {s.dx * w, s.dy * w, s.h * w, s.vx * w, s.vy * w, s.vh * w};
    }
};

/// One band evolved to a tick: the six fields on its periodic n × n grid (row y, column x).
struct BandGrid {
    std::uint32_t n = 0;
    double size_m = 0.0;
    std::vector<WaveSample> cells;
    /// Catmull-Rom at chart meters (x, y): any magnitude, wrapped to the patch in double.
    [[nodiscard]] WaveSample sample(double x, double y) const;
};

/// Both bands of a spectrum at a tick.
struct WaveGrids {
    std::array<BandGrid, 2> bands;
    std::int64_t tick = 0;
    [[nodiscard]] WaveSample sample(double x, double y) const;
};

/// Evolves a spectrum to `tick` (an exact phase per wave from the table) and transforms both bands.
[[nodiscard]] WaveGrids evolve(const Spectrum& spectrum, double choppiness, std::int64_t tick);

/// The reference: the band summed wave by wave at a chart point and tick (dmath cis per wave; slow). Tests compare the
/// grids with it.
[[nodiscard]] WaveSample sum_waves(const Spectrum& spectrum, double choppiness, double x, double y, std::int64_t tick);

/// A fixed-order radix-2 inverse FFT (e^{+i...}, unnormalized) of one power-of-two size, twiddles from dmath.
class Fft {
public:
    explicit Fft(std::uint32_t n);
    [[nodiscard]] std::uint32_t size() const { return n_; }
    /// In place on data[offset + i stride], i in [0, n).
    void inverse(std::span<Complex> data, std::size_t offset, std::size_t stride) const;

private:
    std::uint32_t n_ = 0;
    std::vector<Complex> twiddles_;
    std::vector<std::uint32_t> reversed_;
};

}  // namespace veach::water
