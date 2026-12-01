// veach: canonical
// The generator registry, the model hash and the parameter merge (veach/nature/model.hpp).

#include <veach/nature/model.hpp>

#include "generators.hpp"

#include <veach/core/hash.hpp>
#include <veach/core/suggest.hpp>

#include <nlohmann/json.hpp>

#include <bit>
#include <format>
#include <map>

namespace veach::nature {

struct Generators::Impl {
    std::map<std::string, Generator, std::less<>> generators;
};

Generators::Generators() : impl_(std::make_unique<Impl>()) {}
Generators::~Generators() = default;
Generators::Generators(const Generators& other) : impl_(std::make_unique<Impl>(*other.impl_)) {}
Generators& Generators::operator=(const Generators& other) {
    if (this != &other) {
        impl_ = std::make_unique<Impl>(*other.impl_);
    }
    return *this;
}

void Generators::add(Generator generator) {
    std::string id = generator.id;
    impl_->generators.insert_or_assign(std::move(id), std::move(generator));
}

const Generator* Generators::find(std::string_view id) const {
    const auto it = impl_->generators.find(id);
    return it == impl_->generators.end() ? nullptr : &it->second;
}

std::vector<std::string> Generators::ids() const {
    std::vector<std::string> out;
    for (const auto& [id, g] : impl_->generators) {
        out.push_back(id);
    }
    return out;
}

Result<nlohmann::json> Generators::resolve(std::string_view id, const nlohmann::json& params) const {
    const Generator* g = find(id);
    if (g == nullptr) {
        return make_error(ErrorCode::nature_unknown_generator, std::format("No generator '{}'", id),
                          did_you_mean(id, ids()) + " Generators are named <namespace>:<name>@<version>.");
    }
    return g->resolve(params);
}

Result<Model> Generators::generate(std::string_view id, const nlohmann::json& params, std::uint64_t seed) const {
    auto resolved = resolve(id, params);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    auto model = find(id)->generate(*resolved, seed);
    if (model) {
        model->generator = std::string(id);
    }
    return model;
}

Result<std::uint64_t> Generators::key(std::string_view id, const nlohmann::json& params, std::uint64_t seed) const {
    auto resolved = resolve(id, params);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    // nlohmann's objects are sorted maps and its number printing is fixed: the text is canonical.
    return hash(seed, hash_id("veach:nature/key"), hash_id(id), hash_id(resolved->dump()));
}

const Generators& builtin_generators() {
    static const Generators generators = [] {
        Generators g;
        g.add({"veach:plant@1",
               "Trees, bushes, palms, ferns and alien flora: a trunk, up to three branch levels, leaves or fronds",
               detail::resolve_plant, detail::generate_plant});
        g.add({"veach:rock@1", "Boulders, chipped and layered rocks, crystals: a chipped ellipsoid with noise",
               detail::resolve_rock, detail::generate_rock});
        g.add({"veach:grass@1", "Ground cover: a clump of bent cards drawing blades, stalks or fronds",
               detail::resolve_grass, detail::generate_grass});
        g.add({"veach:blades@1",
               "Ground cover: a square tile of geometric grass blades the renderer bends, sets on the ground and thins",
               detail::resolve_blades, detail::generate_blades});
        g.add({"veach:mushroom@1", "Mushrooms: a cluster of stems and caps (flat, domed, bell or cone), spots, glow",
               detail::resolve_mushroom, detail::generate_mushroom});
        return g;
    }();
    return generators;
}

namespace {

struct Hasher {
    std::uint64_t h = hash_id("veach:nature/model");
    void word(std::uint64_t w) { h = hash(h, w); }
    void f(float x) { word(std::bit_cast<std::uint32_t>(x)); }
    void text(std::string_view s) { word(hash_id(s)); }
};

}  // namespace

std::uint64_t model_hash(const Model& model) {
    Hasher k;
    k.text(model.generator);
    if (model.blade_reach > 0.0f) {
        k.f(model.blade_reach);
        k.f(model.blade_patches);
    }
    for (const Material& m : model.materials) {
        k.text(m.name);
        k.text(m.kind);
        k.text(m.scan);
        for (float x : m.base_color) {
            k.f(x);
        }
        for (float x : m.custom) {
            k.f(x);
        }
        for (float x : m.emissive) {
            k.f(x);
        }
        k.f(m.roughness);
        k.f(m.metallic);
        k.word((m.masked ? 1u : 0u) | (m.double_sided ? 2u : 0u));
    }
    for (const Lod& lod : model.lods) {
        k.word(lod.vertices.size());
        for (const Vertex& v : lod.vertices) {
            for (float x : v.position) {
                k.f(x);
            }
            for (float x : v.normal) {
                k.f(x);
            }
            for (float x : v.tangent) {
                k.f(x);
            }
            for (float x : v.uv) {
                k.f(x);
            }
        }
        for (std::uint32_t i : lod.indices) {
            k.word(i);
        }
        for (std::uint32_t s : lod.triangle_slots) {
            k.word(s);
        }
        for (std::uint16_t b : lod.vertex_branch) {
            k.word(b);
        }
        k.f(lod.min_screen);
    }
    for (const Branch& b : model.branches) {
        k.word(static_cast<std::uint32_t>(b.parent));
        k.word(b.level);
        for (float x : b.origin) {
            k.f(x);
        }
        for (float x : b.axis) {
            k.f(x);
        }
        k.f(b.length);
        k.f(b.radius);
    }
    return k.h;
}

nlohmann::json merge_params(const nlohmann::json& base, const nlohmann::json& overrides) {
    if (!overrides.is_object()) {
        return overrides;
    }
    nlohmann::json out = base.is_object() ? base : nlohmann::json::object();
    for (const auto& [key, value] : overrides.items()) {
        if (value.is_null()) {
            out.erase(key);
        } else if (value.is_object() && out.contains(key) && out[key].is_object()) {
            out[key] = merge_params(out[key], value);
        } else {
            out[key] = value;
        }
    }
    return out;
}

}  // namespace veach::nature
