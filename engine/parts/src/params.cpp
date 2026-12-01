// veach: canonical
// Parameter checking and description (veach/parts/parts.hpp), the generator registry and keys, and paints.

#include <veach/parts/parts.hpp>

#include <veach/core/hash.hpp>
#include <veach/core/suggest.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>

namespace veach::parts {

namespace {

std::string kind_name(ParamSpec::Kind kind) {
    switch (kind) {
        case ParamSpec::Kind::number: return "number";
        case ParamSpec::Kind::integer: return "integer";
        case ParamSpec::Kind::flag: return "flag";
        case ParamSpec::Kind::choice: return "choice";
        case ParamSpec::Kind::color: return "color";
    }
    return "number";
}

std::unexpected<Error> invalid(std::string message, std::string hint) {
    return make_error(ErrorCode::parts_invalid_params, std::move(message), std::move(hint));
}

}  // namespace

std::string_view region_name(Region region) {
    switch (region) {
        case Region::hull: return "hull";
        case Region::trim: return "trim";
        case Region::accent: return "accent";
        case Region::dark: return "dark";
        case Region::glass: return "glass";
        case Region::emissive: return "emissive";
        case Region::nozzle: return "nozzle";
    }
    return "hull";
}

Result<nlohmann::json> resolve_params(const Generator& generator, const nlohmann::json& params) {
    const nlohmann::json source = params.is_null() ? nlohmann::json::object() : params;
    if (!source.is_object()) {
        return invalid(std::format("{}: parameters are {}, not an object", generator.id, source.type_name()),
                       R"(Pass a JSON object (a Luau table): {"span_m": 6}.)");
    }
    std::vector<std::string> keys;
    keys.reserve(generator.params.size());
    for (const ParamSpec& spec : generator.params) {
        keys.push_back(spec.key);
    }
    for (const auto& [key, value] : source.items()) {
        if (std::ranges::find(keys, key) == keys.end()) {
            return invalid(std::format("{}: unknown parameter '{}'", generator.id, key), did_you_mean(key, keys));
        }
    }
    nlohmann::json out = nlohmann::json::object();
    for (const ParamSpec& spec : generator.params) {
        const auto it = source.find(spec.key);
        const bool given = it != source.end() && !it->is_null();
        const nlohmann::json& v = given ? *it : spec.fallback;
        const std::string where = std::format("{}: '{}'", generator.id, spec.key);
        switch (spec.kind) {
            case ParamSpec::Kind::number: {
                if (!v.is_number()) {
                    return invalid(std::format("{} is {}, not a number", where, v.dump()),
                                   std::format("Give a number from {} to {}.", spec.lo, spec.hi));
                }
                const double d = v.get<double>();
                if (!(d >= spec.lo && d <= spec.hi)) {
                    return invalid(std::format("{} is {}, outside {} to {}", where, d, spec.lo, spec.hi),
                                   std::format("Use a value from {} to {}.", spec.lo, spec.hi));
                }
                out[spec.key] = d;
                break;
            }
            case ParamSpec::Kind::integer: {
                const double d = v.is_number() ? v.get<double>() : -1e300;
                if (!v.is_number() || d != std::floor(d) || d < spec.lo || d > spec.hi) {
                    return invalid(
                        std::format("{} is {}, not a whole number from {} to {}", where, v.dump(), spec.lo, spec.hi),
                        std::format("Use a whole number from {} to {}.", spec.lo, spec.hi));
                }
                out[spec.key] = static_cast<std::int64_t>(d);
                break;
            }
            case ParamSpec::Kind::flag: {
                if (!v.is_boolean()) {
                    return invalid(std::format("{} is {}, not true or false", where, v.dump()), "Use true or false.");
                }
                out[spec.key] = v.get<bool>();
                break;
            }
            case ParamSpec::Kind::choice: {
                const std::string s = v.is_string() ? v.get<std::string>() : std::string();
                if (std::ranges::find(spec.options, s) == spec.options.end()) {
                    std::string list;
                    for (const std::string& o : spec.options) {
                        list += (list.empty() ? "" : ", ") + o;
                    }
                    return invalid(std::format("{} is {}, not one of {}", where, v.dump(), list),
                                   did_you_mean(s, spec.options));
                }
                out[spec.key] = s;
                break;
            }
            case ParamSpec::Kind::color: {
                bool ok = v.is_array() && v.size() == 3;
                for (std::size_t i = 0; ok && i < 3; ++i) {
                    ok = v[i].is_number() && v[i].get<double>() >= 0.0 && v[i].get<double>() <= 1.0;
                }
                if (!ok) {
                    return invalid(std::format("{} is {}, not a color", where, v.dump()),
                                   "Give linear [r, g, b], each from 0 to 1.");
                }
                out[spec.key] = nlohmann::json::array({v[0].get<double>(), v[1].get<double>(), v[2].get<double>()});
                break;
            }
        }
    }
    return out;
}

nlohmann::json describe(const Generator& generator) {
    nlohmann::json list = nlohmann::json::array();
    for (const ParamSpec& spec : generator.params) {
        nlohmann::json p{
            {"key", spec.key}, {"kind", kind_name(spec.kind)}, {"default", spec.fallback}, {"doc", spec.doc}};
        if (spec.kind == ParamSpec::Kind::number || spec.kind == ParamSpec::Kind::integer) {
            p["lo"] = spec.lo;
            p["hi"] = spec.hi;
        }
        if (spec.kind == ParamSpec::Kind::choice) {
            p["options"] = spec.options;
        }
        list.push_back(std::move(p));
    }
    nlohmann::json fits = nlohmann::json::array();
    for (const Fit& f : generator.fits) {
        fits.push_back({{"kind", f.kind}, {"min_size", f.min_size}, {"max_size", f.max_size}});
    }
    return {{"id", generator.id}, {"summary", generator.summary}, {"fits", fits}, {"params", list}};
}

std::uint64_t part_key(std::string_view id, const nlohmann::json& resolved, std::uint64_t seed) {
    return hash(hash_id(id), hash_id(resolved.dump()), seed);
}

void PartGenerators::add(Generator generator) {
    std::string id = generator.id;
    generators_.insert_or_assign(std::move(id), std::move(generator));
}

const Generator* PartGenerators::find(std::string_view id) const {
    const auto it = generators_.find(id);
    return it == generators_.end() ? nullptr : &it->second;
}

std::vector<std::string> PartGenerators::ids() const {
    std::vector<std::string> out;
    for (const auto& [id, g] : generators_) {
        out.push_back(id);
    }
    return out;
}

Result<nlohmann::json> PartGenerators::resolve(std::string_view id, const nlohmann::json& params) const {
    const Generator* g = find(id);
    if (g == nullptr) {
        return make_error(ErrorCode::parts_unknown_generator, std::format("No part generator '{}'", id),
                          did_you_mean(id, ids()));
    }
    return resolve_params(*g, params);
}

Result<std::uint64_t> PartGenerators::key(std::string_view id, const nlohmann::json& params, std::uint64_t seed) const {
    auto resolved = resolve(id, params);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    return part_key(id, *resolved, seed);
}

namespace {

std::vector<std::vector<dvec3>> make_hulls(const Part& part) {
    std::vector<std::vector<dvec3>> hulls;
    for (const Section& s : part.sections) {
        if (s.collide) {
            hulls.push_back(section_points(s, 2));
        }
    }
    return hulls;
}

}  // namespace

Result<GeneratedPart> PartGenerators::make(std::string_view id, const nlohmann::json& params,
                                           std::uint64_t seed) const {
    auto resolved = resolve(id, params);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    const Generator& g = *find(id);
    GeneratedPart out;
    out.generator = g.id;
    out.key = part_key(id, *resolved, seed);
    out.seed = seed;
    const auto t0 = std::chrono::steady_clock::now();
    auto part = g.generate(*resolved, seed);
    if (!part) {
        return std::unexpected(part.error());
    }
    out.part = std::move(*part);
    out.resolved = std::move(*resolved);
    const auto t1 = std::chrono::steady_clock::now();
    auto model = mesh_part(out.part, out.generator);
    if (!model) {
        return std::unexpected(model.error());
    }
    out.model = std::move(*model);
    out.hulls = make_hulls(out.part);
    const auto t2 = std::chrono::steady_clock::now();
    out.generate_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    out.mesh_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
    return out;
}

// ---- Paint ------------------------------------------------------------------------------------------------------

Result<Paint> read_paint(const nlohmann::json& j, const Paint& base) {
    Paint p = base;
    if (j.is_null()) {
        return p;
    }
    if (!j.is_object()) {
        return invalid(std::format("paint is {}, not an object", j.type_name()),
                       R"(Write a paint object: {"base": [0.8, 0.8, 0.78], "accent": [0.9, 0.4, 0.1]}.)");
    }
    static const std::vector<std::string> colors{"base", "secondary", "accent", "emissive", "glass"};
    static const std::vector<std::string> numbers{"emissive_nits", "metallic", "roughness", "wear",    "dirt",
                                                  "panel_m",       "pattern",  "decals",    "stripes", "livery"};
    for (const auto& [key, value] : j.items()) {
        if (std::ranges::find(colors, key) != colors.end()) {
            bool ok = value.is_array() && value.size() == 3;
            for (std::size_t i = 0; ok && i < 3; ++i) {
                ok = value[i].is_number() && value[i].get<double>() >= 0.0 && value[i].get<double>() <= 1.0;
            }
            if (!ok) {
                return invalid(std::format("paint.{} is {}, not a color", key, value.dump()),
                               "Give linear [r, g, b], each from 0 to 1.");
            }
            const dvec3 c(value[0].get<double>(), value[1].get<double>(), value[2].get<double>());
            (key == "base"        ? p.base
             : key == "secondary" ? p.secondary
             : key == "accent"    ? p.accent
             : key == "glass"     ? p.glass
                                  : p.emissive) = c;
        } else if (std::ranges::find(numbers, key) != numbers.end()) {
            if (!value.is_number()) {
                return invalid(std::format("paint.{} is {}, not a number", key, value.dump()), "Give a number.");
            }
            const double v = value.get<double>();
            const bool level = key == "pattern" || key == "decals" || key == "stripes";
            const double hi = key == "emissive_nits" ? 100000.0
                              : key == "panel_m"     ? 8.0
                              : key == "livery"      ? 15.0
                              : level                ? 3.0
                                                     : 1.0;
            const double lo = key == "panel_m" ? 0.1 : 0.0;
            if (!(v >= lo && v <= hi)) {
                return invalid(std::format("paint.{} is {}, outside {} to {}", key, v, lo, hi),
                               std::format("Use a value from {} to {}.", lo, hi));
            }
            (key == "emissive_nits" ? p.emissive_nits
             : key == "metallic"    ? p.metallic
             : key == "roughness"   ? p.roughness
             : key == "wear"        ? p.wear
             : key == "dirt"        ? p.dirt
             : key == "panel_m"     ? p.panel_m
             : key == "pattern"     ? p.pattern
             : key == "decals"      ? p.decals
             : key == "stripes"     ? p.stripes
                                    : p.livery) = v;
        } else {
            std::vector<std::string> all = colors;
            all.insert(all.end(), numbers.begin(), numbers.end());
            return invalid(std::format("paint: unknown key '{}'", key), did_you_mean(key, all));
        }
    }
    return p;
}

nlohmann::json paint_json(const Paint& p) {
    const auto c = [](const dvec3& v) {
        return nlohmann::json::array({v.x, v.y, v.z});
    };
    return {{"base", c(p.base)},
            {"secondary", c(p.secondary)},
            {"accent", c(p.accent)},
            {"emissive", c(p.emissive)},
            {"emissive_nits", p.emissive_nits},
            {"metallic", p.metallic},
            {"roughness", p.roughness},
            {"wear", p.wear},
            {"dirt", p.dirt},
            {"panel_m", p.panel_m},
            {"pattern", p.pattern},
            {"glass", c(p.glass)},
            {"decals", p.decals},
            {"stripes", p.stripes},
            {"livery", p.livery}};
}

std::uint64_t paint_key(const Paint& paint) {
    return hash_id(paint_json(paint).dump());
}

namespace {

/// Three values in [0, 1] as one float, 8 bits each (ship_hull.slang's hull_unpack3 reads it).
float pack3(double a, double b, double c) {
    const auto q = [](double v) {
        return static_cast<std::uint32_t>(std::floor(std::clamp(v, 0.0, 1.0) * 255.0 + 0.5));
    };
    return static_cast<float>((q(a) << 16) | (q(b) << 8) | q(c));
}

}  // namespace

std::vector<nature::Material> placeholder_materials() {
    // SP-ship-1's default paint in SP-ship-1's packing, kept bit for bit (never change: part hashes include it).
    const dvec3 base{0.55, 0.56, 0.58}, secondary{0.18, 0.19, 0.21}, accent{0.85, 0.42, 0.08}, emissive{0.4, 0.8, 1.0};
    std::vector<nature::Material> out(region_count);
    for (std::uint32_t r = 0; r < region_count; ++r) {
        nature::Material& m = out[r];
        const Region region = static_cast<Region>(r);
        m.name = std::string(region_name(region));
        m.kind = "ShipHull";
        dvec3 color = base;
        double metallic = 0.15, roughness = 0.45, wear = 0.3, dirt = 0.25;
        switch (region) {
            case Region::hull: break;
            case Region::trim: color = secondary; break;
            case Region::accent: color = accent; break;
            case Region::dark:
                color = dvec3(0.035, 0.037, 0.04);
                metallic = 0.6;
                roughness = 0.55;
                break;
            case Region::glass:
                color = dvec3(0.16, 0.22, 0.25);
                metallic = 0.55;
                roughness = 0.05;
                wear = 0.0;
                dirt = 0.0;
                break;
            case Region::emissive:
                color = emissive * 0.2;
                m.emissive = {static_cast<float>(emissive.x * 40.0), static_cast<float>(emissive.y * 40.0),
                              static_cast<float>(emissive.z * 40.0)};
                wear = 0.0;
                dirt = 0.0;
                break;
            case Region::nozzle:
                color = dvec3(0.09, 0.085, 0.08);
                metallic = 0.9;
                roughness = 0.35;
                break;
        }
        m.base_color = {static_cast<float>(color.x), static_cast<float>(color.y), static_cast<float>(color.z), 1.0f};
        m.metallic = static_cast<float>(metallic);
        m.roughness = static_cast<float>(roughness);
        m.custom = {pack3(wear, dirt, 0.0), pack3(static_cast<double>(r) / 8.0, 0.0, 0.0),
                    pack3(secondary.x, secondary.y, secondary.z), 1.2f};
    }
    return out;
}

std::vector<nature::Material> paint_materials(const Paint& paint) {
    std::vector<nature::Material> out(region_count);
    for (std::uint32_t r = 0; r < region_count; ++r) {
        nature::Material& m = out[r];
        const Region region = static_cast<Region>(r);
        m.name = std::string(region_name(region));
        m.kind = "ShipHull";
        dvec3 color = paint.base;
        double metallic = paint.metallic;
        double roughness = paint.roughness;
        double wear = paint.wear;
        double dirt = paint.dirt;
        switch (region) {
            case Region::hull: break;
            case Region::trim: color = paint.secondary; break;
            case Region::accent: color = paint.accent; break;
            case Region::dark:
                color = dvec3(0.035, 0.037, 0.04);
                metallic = 0.6;
                roughness = 0.55;
                // The grilles' lit strips (ShipHull masks this to a few small ones).
                m.emissive = {static_cast<float>(paint.emissive.x * paint.emissive_nits * 0.6),
                              static_cast<float>(paint.emissive.y * paint.emissive_nits * 0.6),
                              static_cast<float>(paint.emissive.z * paint.emissive_nits * 0.6)};
                break;
            case Region::glass:
                // Glossy dark glass: a near-black tint, smooth, read by its reflections (ShipHull lifts the crown).
                color = paint.glass;
                metallic = 0.0;
                roughness = 0.035;
                wear = 0.0;
                dirt = 0.0;
                break;
            case Region::emissive:
                color = paint.emissive * 0.2;
                m.emissive = {static_cast<float>(paint.emissive.x * paint.emissive_nits),
                              static_cast<float>(paint.emissive.y * paint.emissive_nits),
                              static_cast<float>(paint.emissive.z * paint.emissive_nits)};
                wear = 0.0;
                dirt = 0.0;
                break;
            case Region::nozzle:
                color = dvec3(0.09, 0.085, 0.08);
                metallic = 0.9;
                roughness = 0.35;
                break;
        }
        m.base_color = {static_cast<float>(color.x), static_cast<float>(color.y), static_cast<float>(color.z), 1.0f};
        m.metallic = static_cast<float>(metallic);
        m.roughness = static_cast<float>(roughness);
        // custom (ship_hull.slang): x wear, dirt, pattern / 4; y region / 8, the panel size / 8 m, the livery (decals
        // in bits 0-1, stripes in 2-3, its seed in 4-7); z the secondary color; w the accent color.
        const auto level = [](double v, double hi) {
            return static_cast<std::uint32_t>(std::clamp(std::floor(v + 0.5), 0.0, hi));
        };
        const std::uint32_t livery =
            level(paint.decals, 3.0) | (level(paint.stripes, 3.0) << 2) | (level(paint.livery, 15.0) << 4);
        m.custom = {pack3(wear, dirt, paint.pattern * 0.25),
                    pack3(static_cast<double>(r) / 8.0, paint.panel_m / 8.0, static_cast<double>(livery) / 255.0),
                    pack3(paint.secondary.x, paint.secondary.y, paint.secondary.z),
                    pack3(paint.accent.x, paint.accent.y, paint.accent.z)};
    }
    return out;
}

}  // namespace veach::parts
