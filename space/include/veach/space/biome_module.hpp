#pragma once

// Biome files in a world (docs/specs/biomes/spec.md): the project's `biomes/` folder loaded through the asset system,
// hot reloaded like any asset, merged over the built-ins into the `Biomes` service's catalog; and the planet MCP tools
// that query a body's ground. UniverseModule imports it; a game may import it alone for the catalog.
//
//   biomes/jungle.biome.json      a biome            (loader "biome-data")
//   biomes/lush.planet.json       a planet type      (loader "biome-data")
//   biomes/jungle.biome.luau      a biome's hook     (loader "biome-hook")
//
// A reload (windowed runs every 250 ms, headless runs on MCP `reload`) rebuilds the catalog; a catalog that fails
// (biome.invalid, biome.unknown, data.parse_failed) is reported by the reload and the previous one stays. The
// realized universe never changes its terrain by itself (its shape is canonical and pinned, ADR 0055): the planet lab
// rebuilds the home planet when the catalog's generation moves.
//
// MCP tools (read-only, AI and humans see the same data):
//   planet_biomes {}                               the catalog, the feature kinds and the home planet's lowering
//   planet_point {latitude, longitude, body?}      a point's ground: height, climate, biome weights, features
//   planet_find {biome? | feature?, count?, body?} where on the body a biome or a feature is strongest

#include <veach/space/biomes.hpp>

#include <veach/veach.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace veach::space {

/// A biome, planet type or hook file's text, as the asset system holds it.
struct BiomeFileAsset {
    std::string text;
};

/// The world's biome catalog: a service of BiomeModule.
class Biomes {
public:
    [[nodiscard]] const std::shared_ptr<const BiomeCatalog>& catalog() const { return catalog_; }
    /// The last rebuild's error (the catalog kept is the one before it).
    [[nodiscard]] const std::optional<Error>& error() const { return error_; }
    /// Moves on every successful rebuild that changed the catalog.
    [[nodiscard]] std::uint64_t generation() const { return generation_; }
    /// The project files, project-relative.
    [[nodiscard]] std::span<const std::string> files() const { return files_; }
    /// Rescans the project's biomes/ folder, loads new files, and rebuilds the catalog from every loaded one.
    Result<> rebuild(AssetServer& assets);
    /// Rebuilds the catalog from the files already loaded (what a reload listener may do: it never loads).
    Result<> rebuild_loaded(const AssetServer& assets);

    std::shared_ptr<const BiomeCatalog> catalog_;
    std::optional<Error> error_;
    std::uint64_t generation_ = 0;
    std::vector<std::string> files_;
    std::vector<Handle<BiomeFileAsset>> handles_;
};

/// Registers the loaders, provides Biomes (built-ins only until a project has files), registers the MCP tools.
struct BiomeModule {
    explicit BiomeModule(World& world);
};

}  // namespace veach::space
