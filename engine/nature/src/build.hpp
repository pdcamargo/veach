#pragma once

// veach: canonical
// Shared by the generators: parameter reading with errors that name the fix, a double-precision mesh builder, the
// generators' noise and rotations. Only + - * /, std::sqrt, std::floor and veach::dmath (ADR 0043).

#include <veach/nature/model.hpp>

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>
#include <veach/core/math.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veach::nature::detail {

using math::dvec2;
using math::dvec3;

inline constexpr double pi = 3.14159265358979323846;

[[nodiscard]] inline double radians(double degrees) {
    return degrees * (pi / 180.0);
}

/// Reads one JSON object of parameters: every value checked for type and range, every key consumed, defaults
/// written back into `resolved` (what the cache key hashes). The first problem is kept; finish() reports it.
class Params {
public:
    Params(const nlohmann::json& source, std::string path, std::string generator);

    double number(std::string_view key, double fallback, double lo, double hi);
    std::uint32_t integer(std::string_view key, std::uint32_t fallback, std::uint32_t lo, std::uint32_t hi);
    bool flag(std::string_view key, bool fallback);
    std::string text(std::string_view key, std::string fallback);
    std::string choice(std::string_view key, std::string fallback, std::span<const std::string_view> options);
    dvec3 color(std::string_view key, dvec3 fallback);
    dvec3 vector(std::string_view key, dvec3 fallback, double lo, double hi);
    std::array<double, 2> pair(std::string_view key, std::array<double, 2> fallback, double lo, double hi);
    /// A nested object (absent: empty, every default). Its errors and keys are reported by this object's finish().
    Params object(std::string_view key);
    /// An array of objects (absent: `fallback_count` empty objects).
    std::vector<Params> objects(std::string_view key, std::size_t fallback_count, std::size_t max_count);
    /// Folds a child's result (keys and error) back in; call after reading a child.
    void adopt(std::string_view key, Params& child);
    void adopt_array(std::string_view key, std::vector<Params>& children);
    /// Unknown keys become errors (with a did-you-mean); returns the resolved object or the first error.
    Result<nlohmann::json> finish();
    [[nodiscard]] bool has(std::string_view key) const;

private:
    const nlohmann::json* find(std::string_view key);
    void fail(std::string message, std::string hint);

    nlohmann::json source_;
    nlohmann::json resolved_ = nlohmann::json::object();
    std::string path_;
    std::string generator_;
    std::vector<std::string> used_;
    std::optional<Error> error_;
};

/// Reads resolved parameters back (no checks: they were checked by Params).
[[nodiscard]] inline double get(const nlohmann::json& j, const char* key) {
    return j.at(key).get<double>();
}
[[nodiscard]] dvec3 get_color(const nlohmann::json& j, const char* key);

/// A counter-based random stream for one purpose: draw i is hash(seed, domain, a, b, i).
class Random {
public:
    Random(std::uint64_t seed, std::uint64_t domain, std::uint64_t a = 0, std::uint64_t b = 0)
        : seed_(seed), domain_(domain), a_(a), b_(b) {}
    [[nodiscard]] double unit() { return unit_double(hash(seed_, domain_, a_, b_, i_++)); }
    [[nodiscard]] double signed_unit() { return unit() * 2.0 - 1.0; }
    [[nodiscard]] double range(double lo, double hi) { return lo + (hi - lo) * unit(); }
    /// v * (1 +- variation)
    [[nodiscard]] double vary(double v, double variation) { return v * (1.0 + variation * signed_unit()); }
    [[nodiscard]] std::uint64_t bits() { return hash(seed_, domain_, a_, b_, i_++); }

private:
    std::uint64_t seed_, domain_, a_, b_;
    std::uint64_t i_ = 0;
};

/// Rotates v about the unit axis by `angle` radians (Rodrigues).
[[nodiscard]] dvec3 rotate(const dvec3& v, const dvec3& axis, double angle);
/// A unit vector perpendicular to the unit `v`.
[[nodiscard]] dvec3 perpendicular(const dvec3& v);
[[nodiscard]] dvec3 safe_normalize(const dvec3& v, const dvec3& fallback);
[[nodiscard]] double clamp01(double x);
[[nodiscard]] double smoothstep(double a, double b, double x);
[[nodiscard]] double lerp(double a, double b, double t);
/// Value noise in [-1, 1] on an integer lattice, smooth (quintic), canonical.
[[nodiscard]] double value_noise(std::uint64_t seed, const dvec3& p);
/// Fractal sum of value noise, about [-1, 1].
[[nodiscard]] double fbm(std::uint64_t seed, const dvec3& p, std::uint32_t octaves, double gain = 0.5);

/// Collects one LOD's triangles in double, writes floats.
class MeshBuilder {
public:
    std::uint32_t vertex(const dvec3& p, const dvec3& n, const dvec3& tangent, double sign, dvec2 uv,
                         std::uint16_t branch);
    void triangle(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t slot);
    [[nodiscard]] std::uint32_t vertex_count() const { return static_cast<std::uint32_t>(lod_.vertices.size()); }
    [[nodiscard]] Lod take(bool with_branches);

private:
    Lod lod_;
};

/// Packs up to three values in [0, 1] into one float exactly (8 bits each): what the nature materials decode.
[[nodiscard]] float pack3(double a, double b = 0.0, double c = 0.0);
[[nodiscard]] float pack_rgb(const dvec3& rgb);

/// A finished model's bounds from all its LODs.
void finish_bounds(Model& model);

}  // namespace veach::nature::detail
