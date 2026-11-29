// veach: canonical
// The generators' shared pieces (build.hpp).

#include "build.hpp"

#include <veach/core/suggest.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace veach::nature::detail {

Params::Params(const nlohmann::json& source, std::string path, std::string generator)
    : source_(source.is_null() ? nlohmann::json::object() : source),
      path_(std::move(path)),
      generator_(std::move(generator)) {
    if (!source_.is_object()) {
        fail(std::format("{}: parameters at '{}' are {}, not an object", generator_, path_.empty() ? "/" : path_,
                         source_.type_name()),
             "Pass a JSON object (a Luau table): {\"height_m\": 8}.");
        source_ = nlohmann::json::object();
    }
}

void Params::fail(std::string message, std::string hint) {
    if (!error_) {
        error_ = Error{ErrorCode::nature_invalid_params, std::move(message), std::move(hint)};
    }
}

bool Params::has(std::string_view key) const {
    return source_.contains(std::string(key));
}

const nlohmann::json* Params::find(std::string_view key) {
    used_.emplace_back(key);
    const auto it = source_.find(std::string(key));
    return it == source_.end() || it->is_null() ? nullptr : &*it;
}

double Params::number(std::string_view key, double fallback, double lo, double hi) {
    double v = fallback;
    if (const nlohmann::json* j = find(key)) {
        if (!j->is_number()) {
            fail(std::format("{}: '{}{}' is {}, not a number", generator_, path_, key, j->type_name()),
                 std::format("Give a number from {} to {}.", lo, hi));
        } else {
            v = j->get<double>();
            if (!(v >= lo && v <= hi)) {
                fail(std::format("{}: '{}{}' is {}, outside {} to {}", generator_, path_, key, v, lo, hi),
                     std::format("Use a value from {} to {}.", lo, hi));
                v = std::clamp(v, lo, hi);
            }
        }
    }
    resolved_[std::string(key)] = v;
    return v;
}

std::uint32_t Params::integer(std::string_view key, std::uint32_t fallback, std::uint32_t lo, std::uint32_t hi) {
    std::uint32_t v = fallback;
    if (const nlohmann::json* j = find(key)) {
        const double d = j->is_number() ? j->get<double>() : -1.0;
        if (!j->is_number() || d != std::floor(d) || d < lo || d > hi) {
            fail(std::format("{}: '{}{}' is {}, not a whole number from {} to {}", generator_, path_, key, j->dump(),
                             lo, hi),
                 std::format("Use a whole number from {} to {}.", lo, hi));
        } else {
            v = static_cast<std::uint32_t>(d);
        }
    }
    resolved_[std::string(key)] = v;
    return v;
}

bool Params::flag(std::string_view key, bool fallback) {
    bool v = fallback;
    if (const nlohmann::json* j = find(key)) {
        if (!j->is_boolean()) {
            fail(std::format("{}: '{}{}' is {}, not true or false", generator_, path_, key, j->type_name()),
                 "Use true or false.");
        } else {
            v = j->get<bool>();
        }
    }
    resolved_[std::string(key)] = v;
    return v;
}

std::string Params::text(std::string_view key, std::string fallback) {
    std::string v = std::move(fallback);
    if (const nlohmann::json* j = find(key)) {
        if (!j->is_string()) {
            fail(std::format("{}: '{}{}' is {}, not a string", generator_, path_, key, j->type_name()),
                 "Use a string.");
        } else {
            v = j->get<std::string>();
        }
    }
    resolved_[std::string(key)] = v;
    return v;
}

std::string Params::choice(std::string_view key, std::string fallback, std::span<const std::string_view> options) {
    std::string v = text(key, std::move(fallback));
    if (std::ranges::find(options, std::string_view(v)) == options.end()) {
        std::vector<std::string> names(options.begin(), options.end());
        std::string list;
        for (const std::string& n : names) {
            list += (list.empty() ? "" : ", ") + n;
        }
        fail(std::format("{}: '{}{}' is '{}', not one of {}", generator_, path_, key, v, list), did_you_mean(v, names));
        v = names.front();
        resolved_[std::string(key)] = v;
    }
    return v;
}

dvec3 Params::color(std::string_view key, dvec3 fallback) {
    dvec3 v = fallback;
    if (const nlohmann::json* j = find(key)) {
        bool ok = j->is_array() && j->size() == 3;
        for (std::size_t i = 0; ok && i < 3; ++i) {
            ok = (*j)[i].is_number() && (*j)[i].get<double>() >= 0.0 && (*j)[i].get<double>() <= 1.0;
        }
        if (!ok) {
            fail(std::format("{}: '{}{}' is {}, not a linear color", generator_, path_, key, j->dump()),
                 "Give three numbers from 0 to 1, linear rgb: [0.2, 0.35, 0.1].");
        } else {
            v = dvec3((*j)[0].get<double>(), (*j)[1].get<double>(), (*j)[2].get<double>());
        }
    }
    resolved_[std::string(key)] = {v.x, v.y, v.z};
    return v;
}

dvec3 Params::vector(std::string_view key, dvec3 fallback, double lo, double hi) {
    dvec3 v = fallback;
    if (const nlohmann::json* j = find(key)) {
        bool ok = j->is_array() && j->size() == 3;
        for (std::size_t i = 0; ok && i < 3; ++i) {
            ok = (*j)[i].is_number() && (*j)[i].get<double>() >= lo && (*j)[i].get<double>() <= hi;
        }
        if (!ok) {
            fail(std::format("{}: '{}{}' is {}, not three numbers from {} to {}", generator_, path_, key, j->dump(), lo,
                             hi),
                 std::format("Give three numbers from {} to {}: [1, 0.7, 0.85].", lo, hi));
        } else {
            v = dvec3((*j)[0].get<double>(), (*j)[1].get<double>(), (*j)[2].get<double>());
        }
    }
    resolved_[std::string(key)] = {v.x, v.y, v.z};
    return v;
}

std::array<double, 2> Params::pair(std::string_view key, std::array<double, 2> fallback, double lo, double hi) {
    std::array<double, 2> v = fallback;
    if (const nlohmann::json* j = find(key)) {
        const bool ok = j->is_array() && j->size() == 2 && (*j)[0].is_number() && (*j)[1].is_number() &&
                        (*j)[0].get<double>() >= lo && (*j)[1].get<double>() <= hi;
        if (!ok) {
            fail(std::format("{}: '{}{}' is {}, not a pair from {} to {}", generator_, path_, key, j->dump(), lo, hi),
                 std::format("Give two numbers from {} to {}: [{}, {}].", lo, hi, fallback[0], fallback[1]));
        } else {
            v = {(*j)[0].get<double>(), (*j)[1].get<double>()};
        }
    }
    resolved_[std::string(key)] = {v[0], v[1]};
    return v;
}

Params Params::object(std::string_view key) {
    const nlohmann::json* j = find(key);
    return Params(j ? *j : nlohmann::json::object(), path_ + std::string(key) + ".", generator_);
}

std::vector<Params> Params::objects(std::string_view key, std::size_t fallback_count, std::size_t max_count) {
    std::vector<Params> out;
    const nlohmann::json* j = find(key);
    if (j == nullptr) {
        for (std::size_t i = 0; i < fallback_count; ++i) {
            out.emplace_back(nlohmann::json::object(), std::format("{}{}[{}].", path_, key, i), generator_);
        }
        return out;
    }
    if (!j->is_array() || j->size() > max_count) {
        fail(std::format("{}: '{}{}' is not an array of at most {} objects", generator_, path_, key, max_count),
             std::format("Give an array of 0 to {} objects.", max_count));
        return out;
    }
    for (std::size_t i = 0; i < j->size(); ++i) {
        out.emplace_back((*j)[i], std::format("{}{}[{}].", path_, key, i), generator_);
    }
    return out;
}

void Params::adopt(std::string_view key, Params& child) {
    auto r = child.finish();
    if (!r) {
        if (!error_) {
            error_ = r.error();
        }
        return;
    }
    resolved_[std::string(key)] = std::move(*r);
}

void Params::adopt_array(std::string_view key, std::vector<Params>& children) {
    nlohmann::json array = nlohmann::json::array();
    for (Params& child : children) {
        auto r = child.finish();
        if (!r) {
            if (!error_) {
                error_ = r.error();
            }
            return;
        }
        array.push_back(std::move(*r));
    }
    resolved_[std::string(key)] = std::move(array);
}

Result<nlohmann::json> Params::finish() {
    for (const auto& [key, value] : source_.items()) {
        if (std::ranges::find(used_, key) == used_.end()) {
            fail(std::format("{}: unknown parameter '{}{}'", generator_, path_, key), did_you_mean(key, used_));
        }
    }
    if (error_) {
        return std::unexpected(*error_);
    }
    return resolved_;
}

dvec3 get_color(const nlohmann::json& j, const char* key) {
    const nlohmann::json& c = j.at(key);
    return {c[0].get<double>(), c[1].get<double>(), c[2].get<double>()};
}

dvec3 rotate(const dvec3& v, const dvec3& axis, double angle) {
    const double c = dmath::cos(angle);
    const double s = dmath::sin(angle);
    return v * c + math::cross(axis, v) * s + axis * (math::dot(axis, v) * (1.0 - c));
}

dvec3 safe_normalize(const dvec3& v, const dvec3& fallback) {
    const double l = std::sqrt(math::dot(v, v));
    return l > 1e-12 ? v / l : fallback;
}

dvec3 perpendicular(const dvec3& v) {
    const dvec3 a = (v.y > 0.9 || v.y < -0.9) ? dvec3(1.0, 0.0, 0.0) : dvec3(0.0, 1.0, 0.0);
    return safe_normalize(math::cross(a, v), dvec3(0.0, 0.0, 1.0));
}

double clamp01(double x) {
    return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
}

double smoothstep(double a, double b, double x) {
    const double t = clamp01((x - a) / (b - a));
    return t * t * (3.0 - 2.0 * t);
}

double lerp(double a, double b, double t) {
    return a + (b - a) * t;
}

namespace {

double lattice(std::uint64_t seed, std::int64_t x, std::int64_t y, std::int64_t z) {
    return unit_double(hash(seed, static_cast<std::uint64_t>(x), static_cast<std::uint64_t>(y),
                            static_cast<std::uint64_t>(z))) *
               2.0 -
           1.0;
}

double quintic(double t) {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

}  // namespace

double value_noise(std::uint64_t seed, const dvec3& p) {
    const double fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const auto ix = static_cast<std::int64_t>(fx), iy = static_cast<std::int64_t>(fy),
               iz = static_cast<std::int64_t>(fz);
    const double tx = quintic(p.x - fx), ty = quintic(p.y - fy), tz = quintic(p.z - fz);
    double c[2][2][2];
    for (int k = 0; k < 2; ++k) {
        for (int j = 0; j < 2; ++j) {
            for (int i = 0; i < 2; ++i) {
                c[k][j][i] = lattice(seed, ix + i, iy + j, iz + k);
            }
        }
    }
    const double x00 = lerp(c[0][0][0], c[0][0][1], tx), x10 = lerp(c[0][1][0], c[0][1][1], tx);
    const double x01 = lerp(c[1][0][0], c[1][0][1], tx), x11 = lerp(c[1][1][0], c[1][1][1], tx);
    return lerp(lerp(x00, x10, ty), lerp(x01, x11, ty), tz);
}

double fbm(std::uint64_t seed, const dvec3& p, std::uint32_t octaves, double gain) {
    double sum = 0.0, amplitude = 1.0, norm = 0.0;
    dvec3 q = p;
    for (std::uint32_t o = 0; o < octaves; ++o) {
        sum += amplitude * value_noise(seed + o, q);
        norm += amplitude;
        amplitude *= gain;
        q = q * 2.03 + dvec3(17.1, 5.3, 11.7);
    }
    return norm > 0.0 ? sum / norm : 0.0;
}

std::uint32_t MeshBuilder::vertex(const dvec3& p, const dvec3& n, const dvec3& tangent, double sign, dvec2 uv,
                                  std::uint16_t branch) {
    Vertex v;
    v.position = {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
    v.normal = {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
    v.tangent = {static_cast<float>(tangent.x), static_cast<float>(tangent.y), static_cast<float>(tangent.z),
                 sign < 0.0 ? -1.0f : 1.0f};
    v.uv = {static_cast<float>(uv.x), static_cast<float>(uv.y)};
    lod_.vertices.push_back(v);
    lod_.vertex_branch.push_back(branch);
    return static_cast<std::uint32_t>(lod_.vertices.size() - 1);
}

void MeshBuilder::triangle(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t slot) {
    lod_.indices.insert(lod_.indices.end(), {a, b, c});
    lod_.triangle_slots.push_back(slot);
}

Lod MeshBuilder::take(bool with_branches) {
    Lod out = std::move(lod_);
    if (!with_branches) {
        out.vertex_branch.clear();
    }
    lod_ = {};
    return out;
}

float pack3(double a, double b, double c) {
    const auto q = [](double x) {
        return static_cast<std::uint32_t>(std::floor(clamp01(x) * 255.0 + 0.5));
    };
    return static_cast<float>(q(a) * 65536u + q(b) * 256u + q(c));
}

float pack_rgb(const dvec3& rgb) {
    return pack3(rgb.x, rgb.y, rgb.z);
}

void finish_bounds(Model& model) {
    std::array<float, 3> lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (const Lod& lod : model.lods) {
        for (const Vertex& v : lod.vertices) {
            for (std::size_t i = 0; i < 3; ++i) {
                lo[i] = std::min(lo[i], v.position[i]);
                hi[i] = std::max(hi[i], v.position[i]);
            }
        }
    }
    model.bounds_min = lo;
    model.bounds_max = hi;
}

}  // namespace veach::nature::detail
