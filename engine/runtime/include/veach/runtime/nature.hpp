#pragma once

// Procedural plants, grass and rocks in a world (docs/specs/procedural-models/spec.md, guide:
// docs/guides/procedural-nature.md, ADR 0117). The binding between veach::nature (canonical generators) and the
// renderer: an entity with a ProceduralModel draws the model its preset, generator, parameters and seed make.
// Models are generated once per key and shared: a thousand entities with the same key draw one mesh.
//
//   engine.import<veach::NatureModule>();
//   tree.set(veach::ProceduralModel{.preset = "veach:oak", .params = R"({"leaves": {"color": [0.3, 0.1, 0.4]}})",
//                                   .seed = "7"});
//
// From Luau:  e:set(c.ProceduralModel, { preset = "veach:alien_spiral", params = "", generator = "", seed = "3", lod =
// 0 })
//
// Materials are the nature kinds (NatureBark, NatureLeaf, NatureGrass, NatureRock): an app registers them with
// veach_add_nature_materials(<target>) (cmake/VeachShaders.cmake). A material naming a scan (a folder under the local
// assets, VEACH_LOCAL_ASSETS) draws its textures, cooked once to BC7 and cached; without it, the procedural look.

#include <veach/asset/texture.hpp>
#include <veach/core/error.hpp>
#include <veach/core/ids.hpp>
#include <veach/ecs/flecs.hpp>
#include <veach/nature/model.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace veach {

class JobSystem;
namespace render {
class MeshStore;
}

/// Draws a procedural model here. Setting it again with other values swaps the model (the old one stays cached).
/// Scriptable.
struct ProceduralModel {
    std::string preset;      ///< "veach:oak" (veach::nature::presets()); empty: `generator` and `params` alone
    std::string generator;   ///< "veach:plant@1"; empty: the preset's
    std::string params;      ///< a JSON object merged over the preset's (RFC 7386); empty: none
    std::string seed = "0";  ///< decimal, 64-bit
    std::uint32_t lod = 0;   ///< which level of detail to draw (0 finest); past the last: the last
};

/// What the module made of an entity's ProceduralModel (set by NatureModule). Scriptable.
struct ProceduralModelInfo {
    std::string key;  ///< the cache key, 16 hex digits (VCH-153)
    std::uint32_t lods = 0;
    std::uint32_t triangles = 0;  ///< of the LOD drawn
    std::uint32_t vertices = 0;
    float height_m = 0.0f;  ///< the model's bounds, m
    float width_m = 0.0f;
    std::string error;  ///< why nothing is drawn, or empty
};

/// A generated model in the renderer: its MeshStore meshes (one per LOD) and materials.
struct NatureEntry {
    std::uint64_t key = 0;
    std::shared_ptr<const nature::Model> model;
    std::vector<AssetId> meshes;
    std::vector<AssetId> materials;
    double generate_ms = 0.0;
};

/// The models of a world, generated once per key (a service of NatureModule). Generators: the engine's, plus a
/// game's own (add them before entities ask for them).
class NatureModels {
public:
    /// The renderer's store the models go to (NatureModule binds it; null on a server: models are generated, not
    /// drawn).
    void bind(render::MeshStore* store, JobSystem* jobs) {
        store_ = store;
        jobs_ = jobs;
    }

    [[nodiscard]] nature::Generators& generators() { return generators_; }
    /// Where scans are looked up (local-assets/). Default: VEACH_LOCAL_ASSETS, else <project>/../../local-assets.
    void set_local_assets(std::filesystem::path root) { local_assets_ = std::move(root); }
    [[nodiscard]] const std::filesystem::path& local_assets() const { return local_assets_; }

    /// The entry for a model, generated and uploaded on first use. Errors: nature.unknown_generator,
    /// nature.invalid_params, data.parse_failed (params that are not JSON).
    [[nodiscard]] Result<std::shared_ptr<const NatureEntry>> get(const ProceduralModel& request);
    /// Starts making a model on a job (VCH-196): its geometry, its LODs' meshes built for the MeshStore and its scans'
    /// cached textures read, so get() only uploads them. get() on a model still in flight waits for it; the model is
    /// the same either way (a generator is a function of its key). Without a JobSystem, or for a request get() would
    /// refuse, nothing happens (get() reports it).
    void prefetch(const ProceduralModel& request);
    /// Forgets every model (their meshes and materials leave the MeshStore); entities regenerate when set again.
    void clear();
    [[nodiscard]] std::size_t size() const;

    /// A scan's textures in the MeshStore (cooked once to BC7, cached under local-assets/cache/nature/): its color
    /// (opacity in alpha; `cutout` keeps coverage through the mips) and normal. Missing scan or maps: none.
    struct ScanTextures {
        std::optional<AssetId> color;
        std::optional<AssetId> normal;
    };
    [[nodiscard]] ScanTextures scan(const std::string& name, bool cutout);

private:
    /// A scan's color and normal read from the cache on a prefetch's job (moved from; empty: read them here).
    using ReadScan = std::pair<std::optional<TextureAsset>, std::optional<TextureAsset>>;
    ScanTextures scan(const std::string& name, bool cutout, ReadScan* read);

    render::MeshStore* store_ = nullptr;
    JobSystem* jobs_ = nullptr;
    nature::Generators generators_ = nature::builtin_generators();
    std::filesystem::path local_assets_;
    mutable std::mutex mutex_;
    std::map<std::uint64_t, std::shared_ptr<const NatureEntry>> entries_;
    struct Pending;  ///< a model being made on a job (nature.cpp)
    std::map<std::uint64_t, std::shared_ptr<Pending>> pending_;
    std::map<std::string, ScanTextures> scans_;
};

/// Reflects ProceduralModel and ProceduralModelInfo, provides NatureModels, and draws every ProceduralModel through
/// a RuntimeMeshInstance.
struct NatureModule {
    explicit NatureModule(World& world);
};

}  // namespace veach
