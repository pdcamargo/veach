// veach: canonical
// Canonical waves (veach/water/waves.hpp). Only + - * /, std::sqrt, std::floor, std::fmod (exact or correctly rounded
// in IEEE) and veach::dmath: the same bits on every platform under ADR 0043's flags.

#include <veach/water/waves.hpp>

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace veach::water {

namespace {

constexpr double ln_2 = 0.69314718055994530941723212145818;
constexpr double ln_pi = 1.1447298858494001741434273513531;
constexpr double ln_two_pi = 1.8378770664093454835606594728112;

Complex cis(double angle) {
    return {dmath::cos(angle), dmath::sin(angle)};
}

/// ln Γ(x) for x >= 1: Stirling's series after shifting up to 7 (the owner's).
double ln_gamma(double x) {
    double shift = 0.0;
    while (x < 7.0) {
        shift -= dmath::log(x);
        x += 1.0;
    }
    const double inv = 1.0 / x;
    const double inv2 = inv * inv;
    const double series = inv * (1.0 / 12.0 - inv2 * (1.0 / 360.0 - inv2 * (1.0 / 1260.0)));
    return (x - 0.5) * dmath::log(x) - x + 0.5 * ln_two_pi + series + shift;
}

/// The wavenumbers cascade c holds, rad/m: [low, high).
void cascade_band(std::uint32_t c, double& low, double& high) {
    low = c == 0 ? 0.0 : two_pi / cascade_sizes_m.at(c) * cascade_overlap;
    high = c + 1 < cascade_sizes_m.size() ? two_pi / cascade_sizes_m.at(c + 1) * cascade_overlap
                                          : std::numeric_limits<double>::infinity();
}

struct Jonswap {
    double g = 9.81;
    double alpha = 0.0;
    double omega_peak = 0.0;
    double wind = 0.0;
    double wind_angle = 0.0;

    Jonswap(const WaveSettings& s, double wind_speed, double angle) : wind_angle(angle) {
        wind = std::max(wind_speed, 0.5);
        const double fetch = std::max(s.fetch_m, 1000.0);
        g = std::max(s.gravity, 0.01);
        alpha = 0.076 * dmath::pow(wind * wind / (fetch * g), 0.22);
        // Fetch-limited peak, never below a fully developed sea's (Pierson-Moskowitz).
        omega_peak = std::max(22.0 * dmath::cbrt(g * g / (wind * fetch)), 0.855 * g / wind);
    }

    /// S(ω), m² s.
    [[nodiscard]] double spectrum(double omega) const {
        const double wp = omega_peak;
        const double sigma = omega <= wp ? 0.07 : 0.09;
        const double d = omega - wp;
        const double r = dmath::exp(-(d * d) / (2.0 * sigma * sigma * wp * wp));
        const double q = wp / omega;
        const double o2 = omega * omega;
        return alpha * g * g / (o2 * o2 * omega) * dmath::exp(-1.25 * (q * q) * (q * q)) * dmath::pow(3.3, r);
    }

    /// D(θ, ω), normalized over (-π, π]: Hasselmann's cos^2s(θ/2) with Horvath's swell term.
    [[nodiscard]] double spreading(double theta, double omega, double swell, double spread) const {
        const double ratio = omega / omega_peak;
        double s = ratio <= 1.0 ? 6.97 * dmath::pow(ratio, 4.06)
                                : 9.77 * dmath::pow(ratio, -2.33 - 1.45 * (wind * omega_peak / g - 1.17));
        s += 16.0 * dmath::tanh(1.0 / ratio) * swell * swell;
        s = std::clamp(s, 0.05, 200.0);
        const double log_q = (2.0 * s - 1.0) * ln_2 + 2.0 * ln_gamma(s + 1.0) - ln_pi - ln_gamma(2.0 * s + 1.0);
        const double d = dmath::exp(log_q) * dmath::pow(std::fabs(dmath::cos(theta * 0.5)), 2.0 * s);
        return (1.0 - spread) * d + spread / two_pi;
    }
};

/// h0(k) of cascade c at wave index (ix, iy): a Gaussian of its own seed (never of the wind) times √S(k) Δk / 2.
Complex amplitude(const Jonswap& j, const WaveSettings& s, std::uint32_t face, std::uint32_t c, std::int32_t ix,
                  std::int32_t iy) {
    if ((ix == 0 && iy == 0) || std::abs(ix) >= cascade_grid / 2 || std::abs(iy) >= cascade_grid / 2) {
        return {};
    }
    const double dk = two_pi / cascade_sizes_m.at(c);
    const double kx = ix * dk;
    const double ky = iy * dk;
    const double k = std::sqrt(kx * kx + ky * ky);
    double low = 0.0, high = 0.0;
    cascade_band(c, low, high);
    if (k < low || k >= high) {
        return {};
    }
    const double omega = std::sqrt(j.g * k);
    const double theta = dmath::atan2(ky, kx) - j.wind_angle;
    const double d_omega_dk = j.g / (2.0 * omega);
    const double directional = j.spreading(theta, omega, s.swell, s.spread);
    // Capillary-scale suppression, and S(k) = S(ω) D dω/dk / k; E|h0|² = S(k) Δk² / 2.
    const double s_k = j.spectrum(omega) * directional * d_omega_dk / k * dmath::exp(-k * k * 1.0e-4);
    const double scale = std::sqrt(std::max(s_k, 0.0)) * dk * 0.5;
    const std::uint64_t index = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(ix)) << 32) |
                                static_cast<std::uint64_t>(static_cast<std::uint32_t>(iy));
    const std::uint64_t domain = hash_id("veach:water.spectrum");
    const double u1 = 1.0 - unit_double(hash(s.seed, domain, std::uint64_t{face} * 8u + c, index, 0u));
    const double u2 = unit_double(hash(s.seed, domain, std::uint64_t{face} * 8u + c, index, 1u));
    const double radius = std::sqrt(-2.0 * dmath::log(u1));
    const Complex g = cis(two_pi * u2);
    return {radius * g.re * scale, radius * g.im * scale};
}

double wrap(double x, double size) {
    double r = std::fmod(x, size);
    return r < 0.0 ? r + size : r;
}

std::array<double, 4> catmull_rom(double t) {
    const double t2 = t * t;
    const double t3 = t2 * t;
    return {0.5 * (-t3 + 2.0 * t2 - t), 0.5 * (3.0 * t3 - 5.0 * t2 + 2.0), 0.5 * (-3.0 * t3 + 4.0 * t2 + t),
            0.5 * (t3 - t2)};
}

}  // namespace

std::span<const Complex> phase_table() {
    static const std::vector<Complex> table = [] {
        std::vector<Complex> t(static_cast<std::size_t>(phase_steps));
        for (std::int64_t j = 0; j < phase_steps; ++j) {
            t[static_cast<std::size_t>(j)] = cis(two_pi * static_cast<double>(j) / static_cast<double>(phase_steps));
        }
        return t;
    }();
    return table;
}

Spectrum draw_spectrum(const WaveSettings& settings, std::uint32_t face, double wind_speed, double wind_angle) {
    Spectrum out;
    out.wind_speed = wind_speed;
    out.wind_angle = wind_angle;
    out.face = face;
    const Jonswap j(settings, wind_speed, wind_angle);
    out.peak_wavelength_m = two_pi * j.g / (j.omega_peak * j.omega_peak);
    double variance = 0.0;
    for (std::size_t b = 0; b < canonical_bands.size(); ++b) {
        const BandLayout layout = canonical_bands.at(b);
        BandSpectrum& band = out.bands.at(b);
        band.layout = layout;
        band.size_m = cascade_sizes_m.at(layout.cascade);
        if (wind_speed <= 0.0) {
            continue;
        }
        const double dk = two_pi / band.size_m;
        for (std::int32_t iy = -layout.radius; iy <= layout.radius; ++iy) {
            for (std::int32_t ix = -layout.radius; ix <= layout.radius; ++ix) {
                const Complex h0 = amplitude(j, settings, face, layout.cascade, ix, iy);
                const Complex minus = amplitude(j, settings, face, layout.cascade, -ix, -iy).conj();
                if (h0 == Complex{} && minus == Complex{}) {
                    continue;
                }
                const double kx = ix * dk;
                const double ky = iy * dk;
                const double k = std::sqrt(kx * kx + ky * ky);
                const auto m = static_cast<std::int32_t>(std::floor(std::sqrt(j.g * k) / omega_quantum));
                band.waves.push_back({ix, iy, m, h0, minus});
                variance += h0.re * h0.re + h0.im * h0.im + minus.re * minus.re + minus.im * minus.im;
            }
        }
    }
    out.significant_height_m = 4.0 * std::sqrt(variance);
    return out;
}

std::array<BandSpectrum, 2> draw_visual_bands(const WaveSettings& settings, std::uint32_t face, double wind_speed,
                                              double wind_angle) {
    std::array<BandSpectrum, 2> out;
    const Jonswap j(settings, wind_speed, wind_angle);
    for (std::size_t b = 0; b < visual_bands.size(); ++b) {
        const BandLayout layout = visual_bands.at(b);
        BandSpectrum& band = out.at(b);
        band.layout = layout;
        band.size_m = cascade_sizes_m.at(layout.cascade);
        if (wind_speed <= 0.0) {
            continue;
        }
        const double dk = two_pi / band.size_m;
        for (std::int32_t iy = -layout.radius; iy <= layout.radius; ++iy) {
            for (std::int32_t ix = -layout.radius; ix <= layout.radius; ++ix) {
                // The canonical band's waves of this cascade stay out: they are drawn already.
                bool canonical = false;
                for (const BandLayout& c : canonical_bands) {
                    canonical = canonical ||
                                (c.cascade == layout.cascade && std::abs(ix) <= c.radius && std::abs(iy) <= c.radius);
                }
                if (canonical) {
                    continue;
                }
                const Complex h0 = amplitude(j, settings, face, layout.cascade, ix, iy);
                const Complex minus = amplitude(j, settings, face, layout.cascade, -ix, -iy).conj();
                if (h0 == Complex{} && minus == Complex{}) {
                    continue;
                }
                const double kx = ix * dk;
                const double ky = iy * dk;
                const double k = std::sqrt(kx * kx + ky * ky);
                const auto m = static_cast<std::int32_t>(std::floor(std::sqrt(j.g * k) / omega_quantum));
                band.waves.push_back({ix, iy, m, h0, minus});
            }
        }
    }
    return out;
}

double slope_variance(const BandSpectrum& band) {
    const double dk = two_pi / band.size_m;
    double sum = 0.0;
    for (const Wave& w : band.waves) {
        const double k2 = (w.ix * w.ix + w.iy * w.iy) * dk * dk;
        sum += k2 *
               (w.h0.re * w.h0.re + w.h0.im * w.h0.im + w.h0_minus.re * w.h0_minus.re + w.h0_minus.im * w.h0_minus.im);
    }
    return sum;
}

Fft::Fft(std::uint32_t n) : n_(n) {
    std::uint32_t bits = 0;
    while ((1u << bits) < n) {
        ++bits;
    }
    twiddles_.resize(n / 2);
    for (std::uint32_t k = 0; k < n / 2; ++k) {
        twiddles_[k] = cis(two_pi * static_cast<double>(k) / static_cast<double>(n));
    }
    reversed_.resize(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        std::uint32_t r = 0;
        for (std::uint32_t b = 0; b < bits; ++b) {
            r |= ((i >> b) & 1u) << (bits - 1 - b);
        }
        reversed_[i] = r;
    }
}

void Fft::inverse(std::span<Complex> data, std::size_t offset, std::size_t stride) const {
    const auto at = [&](std::uint32_t i) -> Complex& {
        return data[offset + i * stride];
    };
    for (std::uint32_t i = 0; i < n_; ++i) {
        const std::uint32_t j = reversed_[i];
        if (j > i) {
            std::swap(at(i), at(j));
        }
    }
    for (std::uint32_t half = 1; half < n_; half *= 2) {
        const std::uint32_t step = n_ / (2 * half);
        for (std::uint32_t start = 0; start < n_; start += 2 * half) {
            for (std::uint32_t k = 0; k < half; ++k) {
                const Complex w = twiddles_[k * step];
                const Complex a = at(start + k);
                const Complex b = at(start + k + half) * w;
                at(start + k) = a + b;
                at(start + k + half) = a - b;
            }
        }
    }
}

WaveSample BandGrid::sample(double x, double y) const {
    const auto nn = static_cast<std::int64_t>(n);
    const double u = wrap(x, size_m) / size_m * static_cast<double>(n);
    const double v = wrap(y, size_m) / size_m * static_cast<double>(n);
    const double u0 = std::floor(u);
    const double v0 = std::floor(v);
    const std::array<double, 4> wu = catmull_rom(u - u0);
    const std::array<double, 4> wv = catmull_rom(v - v0);
    const auto iu = static_cast<std::int64_t>(u0);
    const auto iv = static_cast<std::int64_t>(v0);
    WaveSample out;
    for (std::int64_t j = 0; j < 4; ++j) {
        const std::int64_t row = ((iv + j - 1) % nn + nn) % nn;
        WaveSample line;
        for (std::int64_t i = 0; i < 4; ++i) {
            const std::int64_t col = ((iu + i - 1) % nn + nn) % nn;
            line += cells[static_cast<std::size_t>(row * nn + col)] * wu.at(static_cast<std::size_t>(i));
        }
        out += line * wv.at(static_cast<std::size_t>(j));
    }
    return out;
}

WaveSample WaveGrids::sample(double x, double y) const {
    WaveSample out = bands[0].sample(x, y);
    out += bands[1].sample(x, y);
    return out;
}

WaveGrids evolve(const Spectrum& spectrum, double choppiness, std::int64_t tick) {
    const std::span<const Complex> table = phase_table();
    WaveGrids out;
    out.tick = tick;
    for (std::size_t b = 0; b < spectrum.bands.size(); ++b) {
        const BandSpectrum& band = spectrum.bands.at(b);
        const std::uint32_t n = band.layout.grid;
        BandGrid& grid = out.bands.at(b);
        grid.n = n;
        grid.size_m = band.size_m;
        grid.cells.assign(static_cast<std::size_t>(n) * n, WaveSample{});
        // Three packed fields: A = Dx + i Dy, B = h + i vh, C = vx + i vy (each inverse transform is real, the
        // spectrum being Hermitian).
        std::array<std::vector<Complex>, 3> scratch;
        for (auto& s : scratch) {
            s.assign(static_cast<std::size_t>(n) * n, Complex{});
        }
        const double dk = two_pi / band.size_m;
        const auto nn = static_cast<std::int32_t>(n);
        for (const Wave& w : band.waves) {
            const Complex c = table[phase_index(w.m, tick)];
            const Complex forward = w.h0 * c.conj();  // h0 e^{-iωt}
            const Complex backward = w.h0_minus * c;  // conj(h0(-k)) e^{iωt}
            const Complex h = forward + backward;
            const double omega = static_cast<double>(w.m) * omega_quantum;
            const Complex ht = (backward - forward).times_i() * omega;  // ∂h/∂t
            const double kx = w.ix * dk;
            const double ky = w.iy * dk;
            const double k = std::sqrt(kx * kx + ky * ky);
            const double cx = kx / k * choppiness;
            const double cy = ky / k * choppiness;
            const Complex dx = h.times_i() * cx;  // D = i k̂ λ h
            const Complex dy = h.times_i() * cy;
            const Complex vx = ht.times_i() * cx;
            const Complex vy = ht.times_i() * cy;
            const std::size_t at = static_cast<std::size_t>(((w.iy % nn) + nn) % nn) * n +
                                   static_cast<std::size_t>(((w.ix % nn) + nn) % nn);
            scratch[0][at] = scratch[0][at] + dx + dy.times_i();
            scratch[1][at] = scratch[1][at] + h + ht.times_i();
            scratch[2][at] = scratch[2][at] + vx + vy.times_i();
        }
        const Fft fft(n);
        const std::int32_t r = band.layout.radius;
        for (auto& s : scratch) {
            // Rows that hold waves (|iy| <= radius), then every column.
            for (std::int32_t iy = -r; iy <= r; ++iy) {
                fft.inverse(s, static_cast<std::size_t>(((iy % nn) + nn) % nn) * n, 1);
            }
            for (std::uint32_t col = 0; col < n; ++col) {
                fft.inverse(s, col, n);
            }
        }
        for (std::size_t i = 0; i < grid.cells.size(); ++i) {
            grid.cells[i] = {scratch[0][i].re, scratch[0][i].im, scratch[1][i].re,
                             scratch[2][i].re, scratch[2][i].im, scratch[1][i].im};
        }
    }
    return out;
}

WaveSample sum_waves(const Spectrum& spectrum, double choppiness, double x, double y, std::int64_t tick) {
    const std::span<const Complex> table = phase_table();
    WaveSample out;
    for (const BandSpectrum& band : spectrum.bands) {
        const double dk = two_pi / band.size_m;
        const double px = wrap(x, band.size_m);
        const double py = wrap(y, band.size_m);
        for (const Wave& w : band.waves) {
            const Complex c = table[phase_index(w.m, tick)];
            const Complex forward = w.h0 * c.conj();
            const Complex backward = w.h0_minus * c;
            const Complex h = forward + backward;
            const double omega = static_cast<double>(w.m) * omega_quantum;
            const Complex ht = (backward - forward).times_i() * omega;
            const double kx = w.ix * dk;
            const double ky = w.iy * dk;
            const double k = std::sqrt(kx * kx + ky * ky);
            const Complex phase = cis(kx * px + ky * py);
            const Complex field = h * phase;
            const Complex rate = ht * phase;
            out.h += field.re;
            out.vh += rate.re;
            const double chop = field.times_i().re / k * choppiness;
            const double chop_rate = rate.times_i().re / k * choppiness;
            out.dx += kx * chop;
            out.dy += ky * chop;
            out.vx += kx * chop_rate;
            out.vy += ky * chop_rate;
        }
    }
    return out;
}

}  // namespace veach::water
