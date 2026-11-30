#pragma once

// Assemblies of generated parts in a world (ADR 0134, 0135; docs/specs/parts/spec.md; guide: docs/guides/ships.md).
// The binding between veach::parts (canonical generators, the mesher, the socket tree) and the renderer: an entity
// with an Assembly gets a child entity per part (AssemblyPart, drawing the part's mesh at its socket) and per socket
// (AssemblySocket, where games attach lights, particles, weapons or cameras), and an AssemblyInfo saying what was
// built. Parts are generated once per key and shared by every assembly; paint is the host's, applied through the
// materials (visual tier), so two ships of the same parts share meshes and differ only in paint.
//
//   engine.import<veach::AssemblyModule>();
//   services(world).get<veach::Assemblies>().generators().add(my_generator);
//   e.set(veach::Assembly{.root = R"({"generator": "game:rover.body@1", "seed": "3"})",
//                         .parts = R"([{"slot": "wheel.l", "generator": "game:wheel@1", "seed": "4"},
//                                      {"slot": "wheel.r", "mirror": "wheel.l"}])"});
//
// From Luau:  e:set(c.Assembly, { root = '{"generator": ...}', parts = "[]", paint = "", lod = 0, colliders = true })
//
// Materials are the ShipHull kind: an app registers it with veach_add_part_materials(<target>)
// (cmake/VeachShaders.cmake).

#include <veach/core/error.hpp>
#include <veach/core/ids.hpp>
#include <veach/ecs/flecs.hpp>
#include <veach/parts/parts.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

namespace veach {

namespace render {
class MeshStore;
struct RuntimeMesh;
}  // namespace render

/// Parts at sockets, drawn here. Setting it again rebuilds the children; unchanged parts come from the cache.
/// Scriptable.
struct Assembly {
    std::string root;       ///< the root part, JSON: {"generator": "id@v", "seed": "7", "params": {...}}
    std::string parts;      ///< JSON array: [{"slot", "generator", "seed", "params"} or {"slot", "mirror"}]; "" none
    std::string paint;      ///< JSON paint ({"base": [r, g, b], "accent": ..., "wear": 0.3}); "" the default
    std::uint32_t lod = 0;  ///< which level of detail the parts draw (0 finest .. 3)
    bool colliders = true;  ///< keep the parts' convex hulls (physics shapes come with VCH-207)
};

/// What AssemblyModule made of an entity's Assembly. Scriptable.
struct AssemblyInfo {
    std::string keys;  ///< "slot=key" per part, one per line (the root's slot is "root")
    std::uint32_t parts = 0;
    std::uint32_t generated = 0;   ///< parts made by the last build
    std::uint32_t cache_hits = 0;  ///< parts reused (shared with other assemblies or the previous build)
    std::uint32_t triangles = 0;   ///< at the LOD drawn
    math::vec3 size{0.0f};         ///< the assembly's bounds, m
    float mass_kg = 0.0f;
    float build_ms = 0.0f;
    bool valid = false;
    std::string errors;    ///< one per line, each with its fix; empty when valid
    std::string warnings;  ///< one per line
};

/// A socket of the assembly (on a child entity at the socket's pose). Scriptable.
struct AssemblySocket {
    std::string slot;  ///< its path: "wing.l/tip"
    std::string kind;
    std::uint32_t size = 0;
    bool filled = false;
};

/// A part of the assembly (on a child entity at its socket's pose, drawing its mesh). Scriptable.
struct AssemblyPart {
    std::string slot;  ///< "" for the root
    std::string generator;
    std::string key;  ///< 16 hex digits: the mesh key (generator, resolved parameters, seed); paint excluded
    bool mirrored = false;
};

/// Reads an Assembly's JSON. Errors: data.parse_failed, parts.invalid_params (a seed that is not decimal).
[[nodiscard]] Result<parts::AssemblySpec> parse_assembly(const Assembly& assembly);
/// A part entry ({"generator", "seed", "params"}) as a spec.
[[nodiscard]] Result<parts::PartSpec> parse_part(const nlohmann::json& j, std::string_view where);

/// The part generators, the part cache and the drawn meshes of a world (a service of AssemblyModule).
class Assemblies {
public:
    void bind(render::MeshStore* store) { store_ = store; }
    [[nodiscard]] parts::PartGenerators& generators() { return generators_; }
    [[nodiscard]] const parts::PartGenerators& generators() const { return generators_; }
    [[nodiscard]] parts::PartCache& cache() { return cache_; }

    /// Assembles an Assembly (no drawing).
    [[nodiscard]] Result<parts::Assembled> build(const Assembly& assembly);
    /// The MeshStore mesh of a part at a LOD in a paint (made on first use). Errors: render.mesh_invalid.
    [[nodiscard]] Result<AssetId> mesh(const parts::GeneratedPart& part, bool mirrored, std::uint32_t lod,
                                       const parts::Paint& paint);
    /// Meshes made so far (one per part, mirror, LOD and paint).
    [[nodiscard]] std::size_t mesh_count() const;

private:
    render::MeshStore* store_ = nullptr;
    parts::PartGenerators generators_;
    parts::PartCache cache_;
    mutable std::mutex mutex_;
    std::map<std::tuple<std::uint64_t, bool, std::uint32_t>, std::shared_ptr<const render::RuntimeMesh>> built_;
    std::map<std::uint64_t, std::vector<AssetId>> materials_;  ///< per paint key
    std::map<std::tuple<std::uint64_t, bool, std::uint32_t, std::uint64_t>, AssetId> meshes_;
};

/// Reflects Assembly, AssemblyInfo, AssemblySocket and AssemblyPart, provides Assemblies, and builds every Assembly
/// into its part and socket children.
struct AssemblyModule {
    explicit AssemblyModule(World& world);
};

}  // namespace veach
