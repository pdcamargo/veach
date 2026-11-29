#pragma once

// The scatter (VCH-159, ADR 0119; guide: docs/guides/scatter.md): trees, bushes, rocks and flora placed on a body by
// rules, as data, not entities. Placement is canonical (veach/nature/scatter.hpp): a pure function of the seed, the
// layers and the ground, cell by cell. This module places the cells around the viewers on jobs and draws them in tiers:
//
//   near (0 to Scatter::near_m)    the models' fine LODs, swaying in the wind (VCH-181), soft seams (MeshBlend)
//   mid (to Scatter::mid_m)        coarse LODs, still, through the GPU-driven path; LODs and the window dither in and
//                                  out (render::InstanceBatch)
//   promoted (within promote_m)    instances of `collides` items near a viewer become entities with a collider and a
//                                  ScatterPromoted, and go back to data when the viewer leaves
//
// A removed instance (a chopped tree: ScatterBodies::remove_instance, or a ScatterHarvest tag on a promoted entity) is
// a canonical edit in the body's journal, like a dig: every tier drops it, on every machine.
//
//   engine.import<veach::ScatterModule>();
//   veach::services(world).get<veach::ScatterBodies>().add(planet_frame, source);  // a ScatterSource (the toolbox's)
//   planet_frame.set(veach::Scatter{.near_m = 150, .mid_m = 1500});

#include <veach/core/error.hpp>
#include <veach/ecs/flecs.hpp>
#include <veach/nature/scatter.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace veach {

/// On a body's frame entity: how its scatter is drawn. Distances are meters from the viewer. Visual settings except
/// promote_m (what gets a collider). Scriptable.
struct Scatter {
    bool enabled = true;
    float near_m = 150.0f;    ///< fine LODs and wind out to here
    float mid_m = 1500.0f;    ///< coarse LODs out to here
    /// Past mid_m, out to here, the far tier: each 256 m region's canopy as one merged mesh of crowns (HLOD), built on
    /// jobs; past it the terrain's color carries the forest. 0 or below mid_m: none.
    float far_m = 5000.0f;
    float density = 1.0f;     ///< scales every layer's density (drawn instances only: a look or budget knob)
    float lod_scale = 1.0f;   ///< scales the LOD distances
    float promote_m = 30.0f;  ///< `collides` instances this close to a viewer become entities with colliders
    /// Ground cover (grass carpets, VCH-184) is placed and drawn out to here, thinning toward it; past it the
    /// terrain's own color carries the field. 0: none.
    float cover_m = 110.0f;
    /// The wind at the viewer, body frame, m/s (the toolbox's weather writes it each frame; a game without weather
    /// sets it).
    math::vec3 wind{0.0f};
    float sway = 1.0f;                   ///< scales every item's wind response
    std::uint32_t cells_per_frame = 32;  ///< placement jobs launched per frame
};

/// What the module did for a body, each frame. Written by the module. Scriptable.
struct ScatterReadout {
    std::uint32_t layers = 0;
    std::uint32_t models = 0;     ///< distinct models (item x variant) generated
    std::uint32_t cells = 0;      ///< placed and drawn
    std::uint32_t pending = 0;    ///< wanted, not placed yet
    std::uint64_t instances = 0;  ///< in the placed cells
    std::uint32_t batches = 0;    ///< drawn this frame
    std::uint32_t promoted = 0;
    std::uint32_t regions = 0;  ///< far-tier regions with a canopy mesh
    std::uint32_t removed = 0;  ///< edits in the journal
    std::string error;          ///< the last model or source error
};

/// On an entity the scatter promoted (a tree near the player): which instance it stands for. Written by the module.
/// Scriptable.
struct ScatterPromoted {
    std::string id;     ///< the instance id, 16 hex digits
    std::string layer;  ///< "<biome>/<set>"
    std::uint32_t item = 0;
    bool harvestable = false;
};

/// Add to a promoted entity to remove its instance for good (chopped, mined, harvested): a canonical edit, then the
/// entity goes. Scriptable.
struct ScatterHarvest {};

/// What an item draws (a model and its looks); the placement half is nature::ScatterChoice.
struct ScatterItemSpec {
    std::string preset;      ///< a nature preset ("veach:oak"), or empty for `generator` alone
    std::string generator;   ///< "veach:plant@1"; empty: the preset's
    std::string params;      ///< JSON merged over the preset's
    std::uint64_t seed = 0;  ///< the species' seed; variant k draws seed + k
    bool collides = false;   ///< promoted near viewers, with a collider
    bool harvestable = false;
    float wind = 1.0f;     ///< sway response (render::MeshDraw::wind_response)
    float blend_m = 0.0f;  ///< MeshBlend width at its base
    float draw_m = 0.0f;   ///< drawn out to here (pebbles: tens of meters); 0: the body's mid_m
};

struct ScatterLayerSpec {
    std::string name;                ///< "<biome>/<set>"
    nature::ScatterLayer placement;  ///< its items' placement in item order
    std::vector<ScatterItemSpec> items;
};

/// A body's scatter: its layers and its canonical ground (the toolbox's planets implement it from biomes).
class ScatterSource : public nature::ScatterSampler {
public:
    [[nodiscard]] virtual double radius_m() const = 0;  ///< the datum the grid lies on
    [[nodiscard]] virtual std::uint64_t seed() const = 0;
    [[nodiscard]] virtual std::span<const ScatterLayerSpec> layers() const = 0;
};

/// A canonical scatter edit: an instance removed (ADR 0119; the edit journal's model is ADR 0054's).
struct ScatterEdit {
    std::uint32_t version = 1;
    std::uint64_t instance = 0;
    std::uint64_t tick = 0;  ///< the simulation tick it happened at
    std::uint64_t seq = 0;   ///< its order in the body's journal, from 1
};

/// The scattered bodies of a world. A service of ScatterModule.
class ScatterBodies {
public:
    ScatterBodies();
    ~ScatterBodies();
    ScatterBodies(const ScatterBodies&) = delete;
    ScatterBodies& operator=(const ScatterBodies&) = delete;

    /// Scatters `source` on the body in `frame` (replacing what was there; edits are kept).
    void add(Entity frame, std::shared_ptr<const ScatterSource> source);
    void remove(Entity frame);
    /// Removes instance `id` for good (scatter.unknown_body when the frame has none). Idempotent.
    Result<> remove_instance(Entity frame, std::uint64_t id, std::uint64_t tick);
    [[nodiscard]] std::span<const ScatterEdit> journal(Entity frame) const;
    /// Integer hash of the journal (canonical: what saves and the server compare).
    [[nodiscard]] std::uint64_t journal_hash(Entity frame) const;
    /// The instances within `radius_m` of `point` (body frame) among the cells placed so far, edits applied.
    [[nodiscard]] std::vector<nature::ScatterInstance> near(Entity frame, const math::dvec3& point,
                                                            double radius_m) const;
    /// Places the cells around `point` now, on the calling thread (tests, tools; the module streams them itself).
    void place_now(Entity frame, const math::dvec3& point, double radius_m);

    struct Body;
    [[nodiscard]] std::map<std::uint64_t, std::unique_ptr<Body>>& bodies() { return bodies_; }

private:
    std::map<std::uint64_t, std::unique_ptr<Body>> bodies_;
};

/// Registers the components, provides ScatterBodies, places and draws every body each frame. Needs NatureModule.
struct ScatterModule {
    explicit ScatterModule(World& world);
};

}  // namespace veach
