#pragma once

// The scatter (VCH-159, ADR 0124; guide: docs/guides/scatter.md): trees, bushes, rocks and flora placed on a body by
// rules, as data, not entities. Placement is canonical (veach/nature/scatter.hpp): a pure function of the seed, the
// layers and the ground, cell by cell. This module places the cells around the viewers on jobs and draws them in tiers:
//
//   near (0 to Scatter::near_m)    the models' fine LODs, swaying in the wind (VCH-181), soft seams (MeshBlend)
//   mid (to Scatter::mid_m)        coarse LODs, still, through the GPU-driven path; LODs and the window dither in and
//                                  out (render::InstanceBatch)
//   promoted (within promote_m)    instances of `collides` items near a viewer become entities with a collider and a
//                                  ScatterPromoted, and go back to data when the viewer leaves
//   colliders (ScatterCollision)   static colliders for the `collides` instances along the paths of the bodies a game
//                                  simulates (its probes), canonical, made in the fixed step: update_colliders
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
#include <veach/physics/physics.hpp>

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
    float near_m = 150.0f;  ///< fine LODs and wind out to here
    float mid_m = 1500.0f;  ///< coarse LODs out to here
    /// Past mid_m, out to here, the far tier: each 256 m region's trees as one merged mesh of impostors (ADR 0149),
    /// built on jobs; past it the terrain's color carries the forest. 0 or below mid_m: none.
    float far_m = 5000.0f;
    /// Tall items (trees: 5 m and up) are baked into impostors (ADR 0149), which the far tier draws and which take
    /// over from the mid tier's coarsest LOD where a tree fills `impostor_screen` of the view's height (at a 60-degree
    /// field of view; render scale and lod_scale included, as every LOD). false: no impostors, the far tier draws
    /// nothing; impostor_screen 0: the mid tier keeps its meshes out to mid_m.
    bool impostors = true;
    float impostor_screen = 0.06f;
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
    /// Beyond this camera distance, instances cast their shadows from their next coarser LOD (ADR 0133): the far
    /// cascades' texels are coarser than the difference, and their caster passes cost the most in a forest. 0: shadows
    /// from the LOD the camera sees.
    float shadow_lod_m = 60.0f;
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
    std::uint32_t regions = 0;    ///< far-tier regions with a mesh of impostors
    std::uint32_t impostors = 0;  ///< models baked into impostors (ADR 0149)
    std::uint32_t removed = 0;    ///< edits in the journal
    std::uint32_t colliders = 0;  ///< static colliders around the probes (ScatterCollision)
    std::string error;            ///< the last model or source error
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

/// On a body's frame entity: the static colliders the scatter gives the bodies a game simulates near its `collides`
/// instances (trees, boulders, large rocks; grass and small plants never collide). The game passes its bodies as
/// probes each fixed step (ScatterBodies::update_colliders); an instance within `radius_m` of a probe's path, from the
/// probe to where its velocity takes it in `lookahead_s`, gets a collider, so a fast craft meets a trunk that was
/// promoted ahead of it. Canonical: what gets a collider, and its shape, depend only on the probes, the placement and
/// the edits, never on the camera or the frame rate. Scriptable.
struct ScatterCollision {
    bool enabled = true;
    double radius_m = 30.0;    ///< around a probe's path
    double lookahead_s = 1.0;  ///< the path's length in time (a craft at 100 m/s: 100 m ahead)
    double keep_m = 10.0;      ///< a collider goes once it is radius_m + keep_m from every path (no flicker)
    /// A tree's trunk collider reaches this share of its height (a capsule from the ground); a rock's is its model's
    /// coarsest mesh at its size and turn (ADR 0141).
    double trunk_height = 0.7;
    /// `collides` instances smaller than this (m) get none: a pebble or a hand-sized stone stops nothing.
    double min_size_m = 0.4;
};

/// A body that collides with the scatter: where it is and how fast it moves, in the body frame (m, m/s).
struct ScatterProbe {
    math::dvec3 position{0.0};
    math::dvec3 velocity{0.0};
};

/// One update_colliders call's numbers.
struct ScatterColliderStats {
    std::uint32_t colliders = 0;     ///< installed after the call
    std::uint32_t added = 0;         ///< by this call
    std::uint32_t removed = 0;       ///< by this call
    std::uint32_t cells_placed = 0;  ///< cells this call placed on the calling thread (the stream had not yet)
};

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

/// A canonical scatter edit: an instance removed (ADR 0124; the edit journal's model is ADR 0054's).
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
    /// The body's source (its layers: which item an instance is), or null.
    [[nodiscard]] const ScatterSource* source(Entity frame) const;
    /// Integer hash of the journal (canonical: what saves and the server compare).
    [[nodiscard]] std::uint64_t journal_hash(Entity frame) const;
    /// The instances within `radius_m` of `point` (body frame) among the cells placed so far, edits applied.
    [[nodiscard]] std::vector<nature::ScatterInstance> near(Entity frame, const math::dvec3& point,
                                                            double radius_m) const;
    /// Places the cells around `point` now, on the calling thread (tests, tools; the module streams them itself).
    void place_now(Entity frame, const math::dvec3& point, double radius_m);

    /// Static colliders in `scene` (a physics scene in `frame`'s axes, such as a body-fixed surface scene) for the
    /// `collides` instances near the probes' paths, by the frame's ScatterCollision (defaults without one); the ones
    /// no path is near any more go. Call it each fixed step before the physics step. Places the cells it needs that
    /// are not placed yet on the calling thread, and installs new colliders in instance-id order: canonical, the
    /// same bodies in the same order on every machine. A frame without scatter does nothing.
    ScatterColliderStats update_colliders(Entity frame, physics::PhysicsWorld& physics, physics::SceneId scene,
                                          std::span<const ScatterProbe> probes);
    /// Removes every collider update_colliders installed for `frame` (its scene is going).
    void clear_colliders(Entity frame, physics::PhysicsWorld& physics);
    /// The instances with a collider now, ascending ids (hashes, tests).
    [[nodiscard]] std::vector<std::uint64_t> collider_ids(Entity frame) const;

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
