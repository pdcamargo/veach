#pragma once

// veach::nature (docs/specs/procedural-models/spec.md, ADR 0117): procedural plants, grass and rocks generated from
// a generator id, parameters and a seed. Canonical code (ADR 0043): a model's bits are the same on every platform,
// so a model can be cached on disk per galaxy and regenerated identically (VCH-153), and a collider built from it is
// the same for every player. It never links ecs, rhi or render: veach::runtime's NatureModule turns a Model into
// MeshStore meshes and materials (veach/runtime/nature.hpp).
//
//   const veach::nature::Generators& generators = veach::nature::builtin_generators();
//   veach::Result<veach::nature::Model> tree = generators.generate("veach:plant@1", params, 42);
//   std::uint64_t key = generators.key("veach:plant@1", params, 42).value();  // the cache key
//
// A generator turns parameters into a skeleton-free mesh chain itself; plants share a skeleton mesher
// (veach/nature/plant.hpp), so other growth models (space colonization, L-systems, a Luau hook) emit stems and leaves
// and get meshing, LODs and wind data for free.

#include <veach/core/error.hpp>

#include <nlohmann/json_fwd.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace veach::nature {

/// The renderer's 48-byte vertex (veach::MeshVertex), kept here so this area needs no asset or render headers.
struct Vertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{0.0f, 1.0f, 0.0f};
    std::array<float, 4> tangent{1.0f, 0.0f, 0.0f, 1.0f};  ///< xyz, w = bitangent sign
    std::array<float, 2> uv{};
};
static_assert(sizeof(Vertex) == 48);

/// A material a model asks for: a kind (an IMaterial registered with veach_add_nature_materials(), or
/// StandardMaterial) and its record values. The nature kinds read `custom` (packed parameters,
/// engine/nature/shaders/nature_materials.slang).
struct Material {
    std::string name;
    std::string kind = "StandardMaterial";
    std::array<float, 4> base_color{1.0f, 1.0f, 1.0f, 1.0f};  ///< linear rgb, a
    float roughness = 0.8f;
    /// StandardMaterial: metallic. Nature kinds are never metallic and carry one more packed value here.
    float metallic = 0.0f;
    std::array<float, 4> custom{};
    std::array<float, 3> emissive{};  ///< nits
    /// A scanned texture set (a folder under local-assets/, VEACH_LOCAL_ASSETS overrides where that is): its color
    /// (with opacity in alpha), normal and roughness maps. Empty or missing: the kind draws its procedural look.
    std::string scan;
    bool masked = false;  ///< alpha tested (cards)
    bool double_sided = false;
};

/// One level of detail: triangles in material slots (indices into Model::materials).
struct Lod {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;         ///< 3 per triangle
    std::vector<std::uint32_t> triangle_slots;  ///< 1 per triangle
    /// Per vertex: the index of the Model::branches entry it moves with (wind, ADR 0117 decision 5); empty for
    /// models without a hierarchy (rocks).
    std::vector<std::uint16_t> vertex_branch;
    /// Below this height on screen (a fraction of the view's height) the next LOD takes over; the last LOD's value
    /// is where an impostor would (VCH-180).
    float min_screen = 0.0f;
    [[nodiscard]] std::size_t triangle_count() const { return indices.size() / 3; }
};

/// A rigid piece that bends in the wind about its origin (Pivot Painter-style data, ADR 0117 decision 5): the trunk
/// is branch 0, every stem and leaf card points at its parent. Not consumed by the renderer yet (VCH-181).
struct Branch {
    std::int32_t parent = -1;
    std::uint32_t level = 0;                      ///< 0 trunk, 1 branches, ...; leaves are their stem's level + 1
    std::array<float, 3> origin{};                ///< model space, m
    std::array<float, 3> axis{0.0f, 1.0f, 0.0f};  ///< unit, from origin toward the tip
    float length = 0.0f;                          ///< m
    float radius = 0.0f;                          ///< m at the origin (0 for leaves)
};

struct Model {
    std::string generator;  ///< "veach:plant@1"
    std::vector<Material> materials;
    std::vector<Lod> lods;  ///< finest first
    std::vector<Branch> branches;
    std::array<float, 3> bounds_min{};
    std::array<float, 3> bounds_max{};
    /// A tile of grass blades (veach:blades@1): its vertices carry blade data in the renderer's grass layout, not
    /// positions, and this is how far a blade reaches from its root (m, model space). 0: an ordinary model.
    float blade_reach = 0.0f;
    /// A blade tile's patch fields (veach:blades@1's `bare`, `wild` and `flowers`, 0..1, eight bits each, packed as
    /// the renderer reads them: shaders/veach/grass.slang's grass_patches). 0: one even carpet.
    float blade_patches = 0.0f;
};

/// Integer-only hash of a model (every float's bits, every index, slot, branch and material field). Canonical: the
/// tests commit it per preset, so Mac and Windows agree (ADR 0043).
[[nodiscard]] std::uint64_t model_hash(const Model& model);

/// A generator: validates parameters (filling defaults; unknown keys and out-of-range values are errors with the
/// fix) and generates from validated parameters and a seed. `resolve` output is what the cache key hashes, so two
/// spellings of the same parameters share a model.
struct Generator {
    std::string id;  ///< "<namespace>:<name>@<version>": "veach:plant@1"
    std::string summary;
    std::function<Result<nlohmann::json>(const nlohmann::json& params)> resolve;
    std::function<Result<Model>(const nlohmann::json& resolved, std::uint64_t seed)> generate;
};

/// The generators a world knows. Games add their own (NatureModule's service is one of these).
class Generators {
public:
    Generators();
    ~Generators();
    Generators(const Generators&);
    Generators& operator=(const Generators&);

    /// Adds or replaces a generator by id.
    void add(Generator generator);
    [[nodiscard]] const Generator* find(std::string_view id) const;
    [[nodiscard]] std::vector<std::string> ids() const;

    /// Validated parameters with defaults; errors are nature.unknown_generator and nature.invalid_params.
    [[nodiscard]] Result<nlohmann::json> resolve(std::string_view id, const nlohmann::json& params) const;
    [[nodiscard]] Result<Model> generate(std::string_view id, const nlohmann::json& params, std::uint64_t seed) const;
    /// The cache key (VCH-153): hash of the generator id (its version is in the id), the resolved parameters'
    /// canonical text and the seed. Canonical.
    [[nodiscard]] Result<std::uint64_t> key(std::string_view id, const nlohmann::json& params,
                                            std::uint64_t seed) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// veach:plant@1, veach:rock@1 and veach:grass@1.
[[nodiscard]] const Generators& builtin_generators();

/// A named starting point: a generator and parameters a creator overrides key by key (merge_params).
struct Preset {
    std::string id;  ///< "veach:broadleaf"
    std::string generator;
    std::string summary;
    std::string params;  ///< JSON object text
};

/// The built-in presets: Earth-like and alien plants, rocks and grass (engine/nature/src/presets.cpp).
[[nodiscard]] std::span<const Preset> presets();
[[nodiscard]] const Preset* find_preset(std::string_view id);

/// RFC 7386 merge: `overrides`' keys replace `base`'s, objects merge recursively, null removes a key.
[[nodiscard]] nlohmann::json merge_params(const nlohmann::json& base, const nlohmann::json& overrides);

}  // namespace veach::nature
