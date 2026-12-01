// The scatter's ECS and renderer binding (veach/runtime/scatter.hpp, ADR 0124).

#include <veach/runtime/scatter.hpp>

#include <veach/core/env.hpp>
#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>
#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/frames.hpp>
#include <veach/ecs/interpolation.hpp>
#include <veach/ecs/phases.hpp>
#include <veach/ecs/reflection.hpp>
#include <veach/ecs/services.hpp>
#include <veach/ecs/transform.hpp>
#include <veach/nature/model.hpp>
#include <veach/physics/module.hpp>
#include <veach/platform/platform.hpp>
#include <veach/render/impostors.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/render/png.hpp>
#include <veach/render/renderer.hpp>
#include <veach/render/scene.hpp>
#include <veach/runtime/grass.hpp>
#include <veach/runtime/loading.hpp>
#include <veach/runtime/nature.hpp>
#include <veach/runtime/terrain.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <unordered_map>
#include <unordered_set>

namespace veach {

namespace {

constexpr double cell_m = 64.0;  ///< the scatter grid's cell edge

/// A model an item draws (item x variant), generated once.
struct ScatterModel {
    std::shared_ptr<const NatureEntry> entry;
    float extent = 1.0f;  ///< its largest bound, model units: an instance of size s has scale s / extent
    std::array<float, render::batch_max_lods> lod_end{};
    std::uint32_t lods = 0;
    float trunk_radius = 0.0f;  ///< model units (plants), for a promoted collider
    bool failed = false;
};

/// One drawn group of a cell: the instances of one model.
struct CellBatch {
    float reach = 1.0f;  ///< ground cover: the share of its draw distance this thinning tier reaches
    std::uint32_t layer = 0;
    std::uint32_t item = 0;
    std::uint32_t variant = 0;
    std::shared_ptr<const render::BatchData> data;
    std::uint64_t key = 0;
};

struct Cell {
    std::vector<nature::ScatterInstance> instances;
    std::vector<nature::ScatterInstance> cover;  ///< ground cover (grass), placed only near the viewers
    bool has_cover = false;
    math::dvec3 origin{0.0};  ///< body frame: the batches' origin (the cell's center on the datum)
    std::vector<CellBatch> batches;
    bool built = false;         ///< batches match the instances, removals and promotions
    std::uint64_t version = 0;  ///< bumped when its batches are rebuilt
};

/// The cells' batches are drawn merged per model over 256 m squares (VCH-170): a cell holds a few instances of each
/// of dozens of models, and 20,000 batches of four instances cost the renderer 6 to 9 ms a frame on the CPU. A
/// square's batches are remade when one of its cells changes.
constexpr double merge_m = 256.0;

struct MergedCells {
    math::dvec3 origin{0.0};  ///< body frame: the square's center on the datum
    std::vector<CellBatch> batches;
    std::vector<std::pair<nature::ScatterCell, std::uint64_t>> members;  ///< the cells and versions it was made of
};

/// The far tier (HLOD): a region's trees as one merged mesh of impostors (ADR 0149).
constexpr double region_m = 256.0;

/// Items this tall and up are trees: baked into impostors, drawn by the far tier.
constexpr double tall_m = 5.0;

/// A tree model's impostor (ADR 0149): its bake, then its atlas's material and the one-quad mesh the mid tier hands
/// over to.
struct Impostor {
    std::shared_ptr<render::ImpostorBakeState> state;
    render::ImpostorBake bake;
    math::vec4 sphere{0.0f};  ///< model space: the capture's center and radius
    float extent = 1.0f;      ///< the model's largest bound (ScatterModel::extent)
    std::optional<AssetId> material;
    std::optional<AssetId> quad;
    std::uint32_t attempts = 0;
    bool failed = false;
};

/// What a far region's job needs of a model's impostor.
struct FarModel {
    std::uint32_t slot = 0;
    math::vec4 sphere{0.0f};
    float extent = 1.0f;
};

struct FarRegion {
    math::dvec3 origin{0.0};      ///< body frame: the mesh's origin (the region's center on the datum)
    std::optional<AssetId> mesh;  ///< none: the region has no trees
};

struct FarJob {
    nature::ScatterCell region;
    math::dvec3 origin{0.0};
    std::shared_ptr<const render::RuntimeMesh> mesh;
};

struct Job {
    nature::ScatterCell cell;
    bool place = true;  ///< the canonical layers; false: the ground cover alone, for a placed cell
    bool cover = false;
    std::vector<nature::ScatterInstance> instances;
    std::vector<nature::ScatterInstance> covered;
};

/// Ground cover thins with distance in three tiers, by id: about a third of the clumps reach the full cover distance,
/// another third 60 % of it, the rest 35 %, each dithering out at its edge.
float cover_reach(std::uint64_t id) {
    const float t = unit_float(mix64(id ^ 0x7111u));
    return t < 0.34f ? 1.0f : (t < 0.67f ? 0.6f : 0.35f);
}

std::uint64_t model_key(std::uint32_t layer, std::uint32_t item, std::uint32_t variant) {
    return (std::uint64_t{layer} << 40) | (std::uint64_t{item} << 20) | variant;
}

std::uint64_t cell_key(const nature::ScatterCell& c) {
    return hash(0x5CE11u, c.face, static_cast<std::uint32_t>(c.i), static_cast<std::uint32_t>(c.j));
}

}  // namespace

struct ScatterBodies::Body {
    std::shared_ptr<const ScatterSource> source;
    nature::ScatterGrid grid;
    std::vector<nature::ScatterLayer> layers;
    std::unordered_map<nature::ScatterCell, Cell, nature::ScatterCellHash> cells;
    std::unordered_set<std::uint64_t> removed;
    std::vector<ScatterEdit> journal;
    std::unordered_map<std::uint64_t, ScatterModel> models;
    bool prefetched = false;  ///< every item's models asked of NatureModels::prefetch (VCH-196)
    std::unordered_map<std::uint64_t, Entity> promoted;  ///< instance id -> its collider entity
    /// The probes' static colliders (update_colliders), by instance id.
    struct Collider {
        physics::BodyId body{};
        physics::SceneId scene{};
    };
    std::map<std::uint64_t, Collider> colliders;
    std::unique_ptr<TaskGroup> group;
    std::vector<std::unique_ptr<Job>> in_flight;
    std::unordered_set<nature::ScatterCell, nature::ScatterCellHash> queued;
    ScatterReadout readout;
    float density_used = 1.0f;
    // What the last update still wanted (a loading screen's scatter check).
    std::uint32_t wanted_cells = 0;  ///< cells around the viewers
    std::uint32_t far_left = 0;      ///< far regions not built yet (missing or in flight)
    bool streamed = false;           ///< updated once with viewers
    // The far tier.
    nature::ScatterGrid regions;
    std::unordered_map<nature::ScatterCell, FarRegion, nature::ScatterCellHash> far;
    std::unique_ptr<TaskGroup> far_group;
    std::vector<std::unique_ptr<FarJob>> far_jobs;
    std::map<std::uint64_t, FarModel> far_slots;  ///< model_key(layer, item, variant) -> its impostor's slot
    std::vector<AssetId> far_materials;
    std::map<std::uint64_t, Impostor> impostors;  ///< by model_key: every tall item's variants
    // The drawn batches, merged per square.
    nature::ScatterGrid merges;
    std::unordered_map<nature::ScatterCell, MergedCells, nature::ScatterCellHash> merged;

    void reset(std::shared_ptr<const ScatterSource> s) {
        if (group) {
            group->wait();
        }
        group.reset();
        in_flight.clear();
        queued.clear();
        if (far_group) {
            far_group->wait();
        }
        far_group.reset();
        far_jobs.clear();
        far.clear();  // their meshes stay in the store until the module's next sweep (harmless)
        far_slots.clear();
        far_materials.clear();
        impostors.clear();
        source = std::move(s);
        grid = nature::ScatterGrid(source->radius_m(), cell_m);
        regions = nature::ScatterGrid(source->radius_m(), region_m);
        merges = nature::ScatterGrid(source->radius_m(), merge_m);
        merged.clear();
        layers.clear();
        for (const ScatterLayerSpec& l : source->layers()) {
            layers.push_back(l.placement);
            // Ground cover whose items are blade tiles (veach:blades@1) is laid as abutting tiles (ADR 0140).
            const auto blades = [](const ScatterItemSpec& item) {
                if (!item.generator.empty()) {
                    return item.generator == "veach:blades@1";
                }
                const nature::Preset* preset = nature::find_preset(item.preset);
                return preset != nullptr && preset->generator == "veach:blades@1";
            };
            layers.back().tiles = l.placement.cover && !l.items.empty() && std::ranges::all_of(l.items, blades);
        }
        cells.clear();
        models.clear();
        prefetched = false;
    }

    /// The cell's instances without the removed ones.
    void place_cell(const nature::ScatterCell& c, std::vector<nature::ScatterInstance> instances) {
        Cell cell;
        cell.origin = grid.direction(c, 0.5, 0.5) * grid.radius_m();
        std::erase_if(instances, [&](const nature::ScatterInstance& s) { return removed.contains(s.id); });
        cell.instances = std::move(instances);
        cells[c] = std::move(cell);
    }
};

namespace {

/// A region's trees as one mesh of impostor quads (ADR 0149), in the region's frame: each blob the impostor of its
/// item's variant, turned by its yaw, a little larger where it stands for more than one tree. Runs on a job.
std::shared_ptr<const render::RuntimeMesh> far_mesh(std::span<const nature::CanopyBlob> blobs,
                                                    const math::dvec3& origin,
                                                    const std::map<std::uint64_t, FarModel>& models,
                                                    const std::vector<AssetId>& materials) {
    if (blobs.empty()) {
        return nullptr;
    }
    render::MeshData data;
    data.materials = materials;
    for (const nature::CanopyBlob& b : blobs) {
        const auto found = models.find(model_key(b.layer, b.item, b.variant));
        if (found == models.end()) {
            continue;
        }
        const FarModel& m = found->second;
        const math::vec3 up = math::normalize(math::vec3(b.up));
        const math::vec3 e1 =
            math::normalize(math::cross(std::abs(up.y) < 0.9f ? math::vec3(0, 1, 0) : math::vec3(1, 0, 0), up));
        const math::vec3 e2 = math::cross(up, e1);
        const auto yaw = static_cast<float>(b.yaw);
        const math::vec3 x = e1 * std::cos(yaw) + e2 * std::sin(yaw);
        const math::vec3 z = math::cross(x, up);
        // Where one blob stands for more than one tree, its tree grows a little: the forest's cover from afar.
        const float scale =
            static_cast<float>(b.height_m) / m.extent * static_cast<float>(std::pow(std::min(b.widen, 2.0), 0.25));
        const math::vec3 base(b.base - origin);
        const math::vec3 center = base + (x * m.sphere.x + up * m.sphere.y + z * m.sphere.z) * scale;
        render::impostor_quad(data, center, up, x, m.sphere.w * scale, m.slot);
    }
    if (data.indices.empty()) {
        return nullptr;
    }
    Result<render::RuntimeMesh> built = render::build_runtime_mesh(std::move(data));
    if (!built) {
        log::error("scatter", built.error());
        return nullptr;
    }
    return std::make_shared<const render::RuntimeMesh>(std::move(*built));
}

}  // namespace

ScatterBodies::ScatterBodies() = default;
ScatterBodies::~ScatterBodies() {
    for (auto& [frame, b] : bodies_) {
        if (b->group) {
            b->group->wait();
        }
    }
}

void ScatterBodies::add(Entity frame, std::shared_ptr<const ScatterSource> source) {
    auto& b = bodies_[frame.id()];
    if (!b) {
        b = std::make_unique<Body>();
    }
    b->reset(std::move(source));
}

void ScatterBodies::remove(Entity frame) {
    const auto it = bodies_.find(frame.id());
    if (it == bodies_.end()) {
        return;
    }
    if (it->second->group) {
        it->second->group->wait();
    }
    bodies_.erase(it);
}

Result<> ScatterBodies::remove_instance(Entity frame, std::uint64_t id, std::uint64_t tick) {
    const auto it = bodies_.find(frame.id());
    if (it == bodies_.end()) {
        return make_error(ErrorCode::scatter_unknown_body, std::format("frame {} has no scatter", frame.id()),
                          "Add the body's ScatterSource first (ScatterBodies::add); the space toolbox does it for "
                          "every terrain body it builds.");
    }
    Body& b = *it->second;
    if (!b.removed.insert(id).second) {
        return {};
    }
    b.journal.push_back({.version = 1, .instance = id, .tick = tick, .seq = b.journal.size() + 1});
    for (auto& [c, cell] : b.cells) {
        const auto before = cell.instances.size();
        std::erase_if(cell.instances, [id](const nature::ScatterInstance& s) { return s.id == id; });
        if (cell.instances.size() != before) {
            cell.built = false;
        }
    }
    return {};
}

std::span<const ScatterEdit> ScatterBodies::journal(Entity frame) const {
    const auto it = bodies_.find(frame.id());
    return it == bodies_.end() ? std::span<const ScatterEdit>{} : std::span<const ScatterEdit>(it->second->journal);
}

const ScatterSource* ScatterBodies::source(Entity frame) const {
    const auto it = bodies_.find(frame.id());
    return it == bodies_.end() ? nullptr : it->second->source.get();
}

std::uint64_t ScatterBodies::journal_hash(Entity frame) const {
    std::uint64_t h = hash(0x5CA7'ED17u, 1u);
    for (const ScatterEdit& e : journal(frame)) {
        h = hash(h, e.version, e.instance, e.tick, e.seq);
    }
    return h;
}

std::vector<nature::ScatterInstance> ScatterBodies::near(Entity frame, const math::dvec3& point,
                                                         double radius_m) const {
    std::vector<nature::ScatterInstance> out;
    const auto it = bodies_.find(frame.id());
    if (it == bodies_.end()) {
        return out;
    }
    const Body& b = *it->second;
    for (const nature::ScatterCell& c : b.grid.cells_near(point, radius_m)) {
        const auto found = b.cells.find(c);
        if (found == b.cells.end()) {
            continue;
        }
        for (const nature::ScatterInstance& s : found->second.instances) {
            if (math::length(s.position - point) <= radius_m) {
                out.push_back(s);
            }
        }
    }
    return out;
}

void ScatterBodies::place_now(Entity frame, const math::dvec3& point, double radius_m) {
    const auto it = bodies_.find(frame.id());
    if (it == bodies_.end()) {
        return;
    }
    Body& b = *it->second;
    for (const nature::ScatterCell& c : b.grid.cells_near(point, radius_m)) {
        if (!b.cells.contains(c)) {
            b.place_cell(c, nature::place(b.grid, c, b.layers, *b.source, b.source->seed()));
        }
    }
}

namespace {

/// What an item's variant asks NatureModels for.
ProceduralModel model_request(const ScatterItemSpec& spec, std::uint32_t variant) {
    return ProceduralModel{.preset = spec.preset,
                           .generator = spec.generator,
                           .params = spec.params,
                           .seed = std::to_string(spec.seed + variant)};
}

/// Every model the body's items can draw, started on jobs (VCH-196): by the time the first cells are placed they are
/// made, and model_of() only uploads them.
void prefetch_models(ScatterBodies::Body& b, NatureModels& natures) {
    b.prefetched = true;
    for (std::size_t l = 0; l < b.layers.size() && l < b.source->layers().size(); ++l) {
        const auto& items = b.source->layers()[l].items;
        for (std::size_t i = 0; i < items.size() && i < b.layers[l].items.size(); ++i) {
            for (std::uint32_t v = 0; v < std::max(b.layers[l].items[i].variants, 1u); ++v) {
                natures.prefetch(model_request(items[i], v));
            }
        }
    }
}

/// The model of an item's variant, uploaded on first use (main thread: NatureModels uploads to the MeshStore); made
/// on a job since prefetch_models, or here.
ScatterModel& model_of(ScatterBodies::Body& b, NatureModels& natures, std::uint32_t layer, std::uint32_t item,
                       std::uint32_t variant) {
    ScatterModel& m = b.models[model_key(layer, item, variant)];
    if (m.entry || m.failed) {
        return m;
    }
    const ScatterItemSpec& spec = b.source->layers()[layer].items[item];
    auto entry = natures.get(model_request(spec, variant));
    if (!entry) {
        m.failed = true;
        b.readout.error =
            std::format("{} item {}: {}", b.source->layers()[layer].name, item, entry.error().to_string());
        log::error("scatter", entry.error());
        return m;
    }
    m.entry = *entry;
    const nature::Model& model = *m.entry->model;
    m.extent = std::max({model.bounds_max[0] - model.bounds_min[0], model.bounds_max[1] - model.bounds_min[1],
                         model.bounds_max[2] - model.bounds_min[2], 1e-3f});
    m.lods = static_cast<std::uint32_t>(std::min<std::size_t>(m.entry->meshes.size(), render::batch_max_lods));
    // A LOD hands over where the model fills its min_screen of a 60-degree view's height.
    for (std::uint32_t k = 0; k < m.lods; ++k) {
        const float screen = std::max(model.lods[k].min_screen, 1e-3f);
        // Ground cover is seen in the mass, not clump by clump: a clump's coarse LODs (cards dropped) would open
        // holes in the carpet a few meters out, so cover keeps its fine LODs several times farther (three: six cost
        // the visibility pass a few tenths of a millisecond in the meadow for cards a few pixels high, ADR 0133).
        const float cover = b.layers[layer].cover ? 3.0f : 1.0f;
        m.lod_end.at(k) = cover * m.extent / (1.1547f * screen);
    }
    m.trunk_radius = model.branches.empty() ? 0.0f : model.branches.front().radius;
    return m;
}

/// Asks for every tall item's variants' impostors once their models exist, and turns finished bakes into a material
/// and the one-quad mesh (main thread: the MeshStore). Returns whether every one is made (or has failed for good).
bool update_impostors(ScatterBodies::Body& b, NatureModels& natures, render::MeshStore& store) {
    bool all = true;
    for (std::uint32_t l = 0; l < b.layers.size(); ++l) {
        if (b.layers[l].cover) {
            continue;
        }
        for (std::uint32_t i = 0; i < b.layers[l].items.size(); ++i) {
            if (b.layers[l].items[i].size_m[1] < tall_m) {
                continue;
            }
            for (std::uint32_t v = 0; v < std::max(b.layers[l].items[i].variants, 1u); ++v) {
                const std::uint64_t key = model_key(l, i, v);
                Impostor& imp = b.impostors[key];
                if (imp.quad || imp.failed) {
                    continue;
                }
                all = false;
                if (!imp.state) {
                    const ScatterModel& m = model_of(b, natures, l, i, v);
                    if (m.failed) {
                        imp.failed = true;
                        continue;
                    }
                    if (!m.entry || m.entry->meshes.empty()) {
                        continue;
                    }
                    // The capture's sphere: around the bounds' center, out to the farthest vertex (a crown leaves its
                    // box's corners empty: the box's half diagonal wasted a third of every frame's texels).
                    const std::shared_ptr<const render::RuntimeMesh> mesh = store.find(m.entry->meshes.front());
                    if (!mesh || mesh->mesh.vertices.empty()) {
                        continue;
                    }
                    const math::vec3 center = 0.5f * (mesh->mesh.bounds_min + mesh->mesh.bounds_max);
                    float radius = 0.0f;
                    for (const MeshVertex& vertex : mesh->mesh.vertices) {
                        radius = std::max(radius, math::length(math::vec3(vertex.position[0], vertex.position[1],
                                                                          vertex.position[2]) -
                                                               center));
                    }
                    imp.sphere = math::vec4(center, radius * 1.03f);
                    imp.extent = m.extent;
                    imp.state = std::make_shared<render::ImpostorBakeState>();
                    imp.bake = {.mesh = m.entry->meshes.front(),
                                .materials = m.entry->materials,
                                .sphere = imp.sphere,
                                .state = imp.state};
                    continue;
                }
                if (!imp.state->done()) {
                    continue;
                }
                std::optional<Result<render::ImpostorAtlas>> atlas = imp.state->take();
                if (!atlas || !*atlas) {
                    imp.state.reset();  // asked again next frame (a dropped readback), a few times
                    if (++imp.attempts >= 3) {
                        imp.failed = true;
                        if (atlas) {
                            log::error("scatter", atlas->error());
                        }
                    }
                    continue;
                }
                if (const std::optional<std::string> dump = env("VEACH_IMPOSTOR_DUMP")) {
                    // The atlases' finest mips as PNGs, to look at a bake (docs/guides/scatter.md).
                    for (const auto& [texture, what] :
                         {std::pair{&(*atlas)->albedo, "albedo"}, std::pair{&(*atlas)->normal, "normal"}}) {
                        const auto& bytes = texture->mips.front();
                        const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.data());
                        const std::filesystem::path path =
                            std::filesystem::path(*dump) / std::format("impostor_{:016x}_{}.png", key, what);
                        if (Result<> written =
                                render::write_png(path, texture->width, texture->height, std::span(data, bytes.size()));
                            !written) {
                            log::warn("scatter", "{}", written.error().to_string());
                        }
                    }
                }
                Result<AssetId> albedo = store.add_texture(std::move((*atlas)->albedo));
                Result<AssetId> normal = store.add_texture(std::move((*atlas)->normal));
                if (!albedo || !normal) {
                    imp.failed = true;
                    log::error("scatter", !albedo ? albedo.error() : normal.error());
                    continue;
                }
                MaterialAsset asset;
                asset.name = std::format("impostor {}", b.source->layers()[l].name);
                asset.kind = "NatureImpostor";
                asset.base_color = math::vec4(1.0f);
                asset.metallic = 0.0f;
                asset.roughness = 0.8f;
                asset.alpha_mode = AlphaMode::mask;
                asset.alpha_cutoff = 0.5f;
                asset.base_color_texture = *albedo;
                asset.normal_texture = *normal;
                asset.custom = math::vec4(static_cast<float>(render::impostor_frame_texels),
                                          static_cast<float>(render::impostor_mips - 1), 0.0f, 0.0f);
                imp.material = store.add_material(std::move(asset));
                render::MeshData quad;
                quad.materials = {*imp.material};
                render::impostor_quad(quad, math::vec3(imp.sphere), math::vec3(0.0f, 1.0f, 0.0f),
                                      math::vec3(1.0f, 0.0f, 0.0f), imp.sphere.w, 0);
                Result<AssetId> mesh = store.add(std::move(quad));
                if (!mesh) {
                    imp.failed = true;
                    log::error("scatter", mesh.error());
                    continue;
                }
                imp.quad = *mesh;
                imp.state.reset();
            }
        }
    }
    return all;
}

/// The batches of a cell: its instances grouped by model, in batch space (the cell's origin, the body's axes).
void build_cell(ScatterBodies::Body& b, NatureModels& natures, const nature::ScatterCell& c, Cell& cell,
                float density) {
    cell.batches.clear();
    std::map<std::uint64_t, std::shared_ptr<render::BatchData>> groups;
    std::map<std::uint64_t, std::array<std::uint32_t, 3>> what;
    std::map<std::uint64_t, float> reach_of;
    const auto add = [&](const nature::ScatterInstance& s, float tier) {
        // The density knob thins drawn instances by their id: the same ones go at every distance and frame. Grass
        // tiles keep every tile and thin their blades instead (a hole would show the tile's square).
        const bool tile = b.layers[s.layer].tiles;
        if (!tile && density < 1.0f && unit_float(mix64(s.id ^ 0xD15Cu)) >= density) {
            return;
        }
        ScatterModel& m = model_of(b, natures, s.layer, s.item, s.variant);
        if (!m.entry) {
            return;
        }
        const std::uint64_t model = model_key(s.layer, s.item, s.variant);
        const std::uint64_t key = tier >= 1.0f ? model : hash(model, std::bit_cast<std::uint32_t>(tier));
        auto& data = groups[key];
        if (!data) {
            data = std::make_shared<render::BatchData>();
            data->min_scale = 1e30f;
            data->max_scale = 0.0f;
            what[key] = {s.layer, s.item, s.variant};
            reach_of[key] = tier;
        }
        render::BatchInstance inst;
        inst.position = math::vec3(s.position - cell.origin);
        inst.scale = static_cast<float>(s.size_m) / m.extent;
        inst.rotation = math::vec4(static_cast<float>(s.rotation[0]), static_cast<float>(s.rotation[1]),
                                   static_cast<float>(s.rotation[2]), static_cast<float>(s.rotation[3]));
        inst.id = static_cast<std::uint32_t>(s.id & 0xFFFFFFFFu);
        inst.weight = static_cast<float>(s.weight) * (tile ? std::min(density, 1.0f) : 1.0f);
        inst.ground_m = static_cast<float>(s.sink_m);
        data->instances.push_back(inst);
        data->min_scale = std::min(data->min_scale, inst.scale);
        data->max_scale = std::max(data->max_scale, inst.scale);
    };
    // A promoted instance stays drawn by its batch (VCH-223): its entity is the collider only. Drawn by the entity, the
    // swap left frames with neither (the model generated a few frames later, the batch rebuilt) and showed another
    // LOD in another sway: the tree blinked as the player came near.
    for (const nature::ScatterInstance& s : cell.instances) {
        add(s, 1.0f);
    }
    for (const nature::ScatterInstance& s : cell.cover) {
        // Grass tiles reach the whole cover distance: their blades thin, never the tiles (ADR 0140).
        add(s, b.layers[s.layer].tiles ? 1.0f : cover_reach(s.id));
    }
    for (auto& [key, data] : groups) {
        // A sphere around every instance: the cell's extent plus the largest model's reach.
        float reach = 0.0f;
        for (const render::BatchInstance& i : data->instances) {
            reach = std::max(reach, math::length(i.position));
        }
        const auto& [layer, item, variant] = what.at(key);
        const ScatterModel& m = b.models.at(model_key(layer, item, variant));
        data->bounds = math::vec4(0.0f, 0.0f, 0.0f, reach + m.extent * data->max_scale);
        cell.batches.push_back({reach_of.at(key), layer, item, variant, std::move(data), hash(cell_key(c), key)});
    }
    cell.built = true;
    ++cell.version;
}

/// Remakes the merged batches of every square whose cells changed (merged per model and thinning tier, positions
/// moved from each cell's origin to the square's); drops the squares with no cells left.
void merge_cells(ScatterBodies::Body& b) {
    std::unordered_map<nature::ScatterCell, std::vector<std::pair<nature::ScatterCell, const Cell*>>,
                       nature::ScatterCellHash>
        squares;
    for (const auto& [c, cell] : b.cells) {
        if (!cell.batches.empty()) {
            squares[b.merges.cell_of(b.grid.direction(c, 0.5, 0.5))].emplace_back(c, &cell);
        }
    }
    std::erase_if(b.merged, [&](const auto& e) { return !squares.contains(e.first); });
    for (auto& [sc, members] : squares) {
        std::ranges::sort(members, [](const auto& x, const auto& y) { return x.first < y.first; });
        std::vector<std::pair<nature::ScatterCell, std::uint64_t>> made;
        made.reserve(members.size());
        for (const auto& [c, cell] : members) {
            made.emplace_back(c, cell->version);
        }
        MergedCells& m = b.merged[sc];
        if (m.members == made && !m.batches.empty()) {
            continue;
        }
        m.members = std::move(made);
        m.origin = b.merges.direction(sc, 0.5, 0.5) * b.merges.radius_m();
        m.batches.clear();
        std::map<std::uint64_t, std::size_t> slot;  // model and tier -> batch
        std::vector<std::shared_ptr<render::BatchData>> datas;
        for (const auto& [c, cell] : members) {
            const math::vec3 offset(cell->origin - m.origin);
            for (const CellBatch& cb : cell->batches) {
                const std::uint64_t key =
                    hash(model_key(cb.layer, cb.item, cb.variant), std::bit_cast<std::uint32_t>(cb.reach));
                auto [it, added] = slot.try_emplace(key, m.batches.size());
                if (added) {
                    datas.push_back(std::make_shared<render::BatchData>());
                    datas.back()->min_scale = 1e30f;
                    datas.back()->max_scale = 0.0f;
                    m.batches.push_back(
                        {cb.reach, cb.layer, cb.item, cb.variant, nullptr, hash(cell_key(sc), key, 0x3E6u)});
                }
                render::BatchData& data = *datas[it->second];
                for (render::BatchInstance inst : cb.data->instances) {
                    inst.position += offset;
                    data.instances.push_back(inst);
                }
                data.min_scale = std::min(data.min_scale, cb.data->min_scale);
                data.max_scale = std::max(data.max_scale, cb.data->max_scale);
            }
        }
        for (std::size_t n = 0; n < m.batches.size(); ++n) {
            CellBatch& mb = m.batches[n];
            render::BatchData& data = *datas[n];
            math::vec3 lo(1e30f);
            math::vec3 hi(-1e30f);
            for (const render::BatchInstance& i : data.instances) {
                lo = math::min(lo, i.position);
                hi = math::max(hi, i.position);
            }
            const math::vec3 center = 0.5f * (lo + hi);
            float reach = 0.0f;
            for (const render::BatchInstance& i : data.instances) {
                reach = std::max(reach, math::length(i.position - center));
            }
            const ScatterModel& model = b.models.at(model_key(mb.layer, mb.item, mb.variant));
            data.bounds = math::vec4(center, reach + model.extent * data.max_scale);
            mb.data = std::move(datas[n]);
        }
    }
}

/// Promotes the `collides` instances within `promote_m` of a viewer to entities (a static collider with the model as
/// a child) and demotes the ones no viewer is near any more. Returns whether the set changed (cells to rebuild).
void promote(World& w, Entity frame, ScatterBodies::Body& b, NatureModels& natures,
             std::span<const math::dvec3> viewers, float promote_m, bool physics) {
    std::unordered_set<std::uint64_t> wanted;
    std::vector<std::pair<const nature::ScatterInstance*, nature::ScatterCell>> fresh;
    for (const math::dvec3& v : viewers) {
        for (const nature::ScatterCell& c : b.grid.cells_near(v, promote_m)) {
            auto found = b.cells.find(c);
            if (found == b.cells.end()) {
                continue;
            }
            for (const nature::ScatterInstance& s : found->second.instances) {
                const ScatterItemSpec& spec = b.source->layers()[s.layer].items[s.item];
                if (!spec.collides || math::length(s.position - v) > promote_m) {
                    continue;
                }
                if (wanted.insert(s.id).second && !b.promoted.contains(s.id)) {
                    fresh.emplace_back(&s, c);
                }
            }
        }
    }
    // Demote (with a margin, so standing on the edge does not flicker).
    for (auto it = b.promoted.begin(); it != b.promoted.end();) {
        if (wanted.contains(it->first)) {
            ++it;
            continue;
        }
        bool still_near = false;
        if (it->second.is_alive()) {
            if (const Transform* t = it->second.try_get<Transform>()) {
                for (const math::dvec3& v : viewers) {
                    still_near = still_near || math::length(t->translation - v) < promote_m * 1.25f;
                }
            }
        }
        if (still_near && !b.removed.contains(it->first)) {
            ++it;
            continue;
        }
        if (it->second.is_alive()) {
            it->second.destruct();
        }
        it = b.promoted.erase(it);
    }
    for (const auto& [s, c] : fresh) {
        ScatterModel& m = model_of(b, natures, s->layer, s->item, s->variant);
        if (!m.entry) {
            continue;
        }
        const ScatterLayerSpec& layer = b.source->layers()[s->layer];
        const ScatterItemSpec& spec = layer.items[s->item];
        const float scale = static_cast<float>(s->size_m) / m.extent;
        const math::quat rotation(static_cast<float>(s->rotation[3]), static_cast<float>(s->rotation[0]),
                                  static_cast<float>(s->rotation[1]), static_cast<float>(s->rotation[2]));
        // The collider: a trunk's capsule (a plant) or a sphere (a rock), standing on the instance's origin.
        const bool plant = m.trunk_radius > 0.0f;
        const float radius =
            plant ? std::max(m.trunk_radius * scale * 0.9f, 0.08f) : 0.42f * static_cast<float>(s->size_m);
        const float half_height = plant ? std::min(0.25f * static_cast<float>(s->size_m), 2.0f) : 0.0f;
        const math::dvec3 axis = math::dvec3(rotation * math::vec3(0.0f, 1.0f, 0.0f));
        const math::dvec3 center =
            s->position + axis * static_cast<double>(half_height + radius * (plant ? 1.0f : 0.6f));
        Entity collider = w.entity().child_of(frame).set(Transform{.translation = center, .rotation = rotation});
        collider.set(ScatterPromoted{.id = std::format("{:016x}", s->id),
                                     .layer = layer.name,
                                     .item = s->item,
                                     .harvestable = spec.harvestable});
        // Colliders where the frame simulates, unless the game's probes give them (ScatterCollision).
        if (physics && frame.has<PhysicsScene>() && !frame.has<ScatterCollision>()) {
            collider.set(RigidBody{.motion = physics::MotionType::static_body,
                                   .shape = plant ? BodyShape::capsule : BodyShape::sphere,
                                   .radius = radius,
                                   .half_height = half_height,
                                   .friction = 0.6f});
        }
        b.promoted[s->id] = collider;
    }
}

/// The distance from `p` to the segment from `a` to `b` (canonical: + - * / and sqrt).
double segment_distance(const math::dvec3& p, const math::dvec3& a, const math::dvec3& b) {
    const math::dvec3 ab = b - a;
    const double length2 = math::dot(ab, ab);
    const double t = length2 > 0.0 ? std::clamp(math::dot(p - a, ab) / length2, 0.0, 1.0) : 0.0;
    const math::dvec3 d = p - (a + ab * t);
    return std::sqrt(math::dot(d, d));
}

}  // namespace

ScatterColliderStats ScatterBodies::update_colliders(Entity frame, physics::PhysicsWorld& physics,
                                                     physics::SceneId scene, std::span<const ScatterProbe> probes) {
    VEACH_ZONE("scatter: colliders");
    ScatterColliderStats stats;
    const auto it = bodies_.find(frame.id());
    if (it == bodies_.end() || !it->second->source) {
        return stats;
    }
    Body& b = *it->second;
    const ScatterCollision settings =
        frame.try_get<ScatterCollision>() != nullptr ? *frame.try_get<ScatterCollision>() : ScatterCollision{};
    Services* registry = find_services(frame.world());
    NatureModels* natures = registry != nullptr ? registry->find<NatureModels>() : nullptr;

    // The instances near each probe's path: within radius_m get a collider, within radius_m + keep_m keep theirs.
    const double radius = std::max(settings.radius_m, 0.0);
    const double reach = radius + std::max(settings.keep_m, 0.0);
    std::map<std::uint64_t, nature::ScatterInstance> wanted;
    std::unordered_set<std::uint64_t> keep;
    for (const ScatterProbe& probe : settings.enabled ? probes : std::span<const ScatterProbe>{}) {
        const math::dvec3 a = probe.position;
        const math::dvec3 e = probe.position + probe.velocity * std::max(settings.lookahead_s, 0.0);
        const math::dvec3 mid = (a + e) * 0.5;
        const double half = 0.5 * std::sqrt(math::dot(e - a, e - a));
        // Instances stand on the ground: a path higher over it than the reach meets none (no cells to place).
        const double mid_r = std::sqrt(math::dot(mid, mid));
        if (mid_r <= 0.0) {
            continue;
        }
        const std::array<math::dvec3, 1> down{mid / mid_r};
        std::array<double, 1> ground{};
        b.source->radii(down, ground);
        if (mid_r - ground[0] - half > reach) {
            continue;
        }
        for (const nature::ScatterCell& c : b.grid.cells_near(mid, half + reach)) {
            auto found = b.cells.find(c);
            if (found == b.cells.end()) {
                b.place_cell(c, nature::place(b.grid, c, b.layers, *b.source, b.source->seed()));
                ++stats.cells_placed;
                found = b.cells.find(c);
            }
            for (const nature::ScatterInstance& s : found->second.instances) {
                if (!b.source->layers()[s.layer].items[s.item].collides || s.size_m < settings.min_size_m) {
                    continue;
                }
                const double d = segment_distance(s.position, a, e);
                if (d <= radius) {
                    wanted.emplace(s.id, s);
                }
                if (d <= reach) {
                    keep.insert(s.id);
                }
            }
        }
    }
    // Out of reach, removed (harvested) or in another scene: the collider goes.
    for (auto c = b.colliders.begin(); c != b.colliders.end();) {
        if (keep.contains(c->first) && !b.removed.contains(c->first) && c->second.scene == scene) {
            ++c;
            continue;
        }
        if (physics.contains(c->second.body)) {
            physics.remove_body(c->second.body);
        }
        c = b.colliders.erase(c);
        ++stats.removed;
    }
    // New ones in id order. A plant's trunk is a capsule from the instance's origin up `trunk_height` of its size (its
    // radius from the model's first branch); a rock is its model's coarsest mesh at its size (canonical: the rock
    // generator is); without the model, a sphere.
    for (const auto& [id, s] : wanted) {
        if (b.colliders.contains(id) || b.removed.contains(id)) {
            continue;
        }
        double trunk = 0.0;
        const nature::Lod* hull = nullptr;
        double model_scale = 1.0;
        if (natures != nullptr) {
            const ScatterModel& m = model_of(b, *natures, s.layer, s.item, s.variant);
            if (m.entry) {
                model_scale = s.size_m / static_cast<double>(m.extent);
                trunk = static_cast<double>(m.trunk_radius) * model_scale;
                if (trunk <= 0.0 && !m.entry->model->lods.empty() && !m.entry->model->lods.back().indices.empty()) {
                    hull = &m.entry->model->lods.back();
                }
            }
        }
        const math::dquat rotation =
            math::normalize(math::dquat(s.rotation[3], s.rotation[0], s.rotation[1], s.rotation[2]));
        const math::dvec3 axis = rotation * math::dvec3(0.0, 1.0, 0.0);
        physics::BodySettings body{.motion = physics::MotionType::static_body, .rotation = rotation, .friction = 0.6f};
        math::dvec3 center{0.0};
        if (trunk > 0.0) {
            const double r = std::max(trunk * 0.9, 0.08);
            const double half_height = std::max(0.5 * settings.trunk_height * s.size_m - r, 0.0);
            body.shape = half_height > 0.01
                             ? physics::Shape::capsule(static_cast<float>(half_height), static_cast<float>(r))
                             : physics::Shape::sphere(static_cast<float>(r));
            center = s.position + axis * (half_height + r);
        } else if (hull != nullptr) {
            // Static triangles at the instance's size around its origin (a rock's center), turned by the body.
            std::vector<math::vec3> vertices;
            vertices.reserve(hull->vertices.size());
            const auto k = static_cast<float>(model_scale);
            for (const nature::Vertex& v : hull->vertices) {
                vertices.emplace_back(v.position[0] * k, v.position[1] * k, v.position[2] * k);
            }
            std::vector<std::array<std::uint32_t, 3>> triangles(hull->indices.size() / 3);
            for (std::size_t t = 0; t < triangles.size(); ++t) {
                triangles[t] = {hull->indices[3 * t], hull->indices[3 * t + 1], hull->indices[3 * t + 2]};
            }
            auto shape = physics::Shape::mesh(vertices, triangles);
            if (!shape) {
                log::error("scatter", shape.error());
                continue;
            }
            body.shape = *shape;
            center = s.position;
        } else {
            const double r = 0.42 * s.size_m;
            body.shape = physics::Shape::sphere(static_cast<float>(r));
            center = s.position + axis * (0.6 * r);
        }
        body.position = center - physics.origin_at(scene);
        auto made = physics.add_body(scene, body);
        if (!made) {
            log::error("scatter", made.error());
            continue;
        }
        b.colliders[id] = {.body = *made, .scene = scene};
        ++stats.added;
    }
    stats.colliders = static_cast<std::uint32_t>(b.colliders.size());
    b.readout.colliders = stats.colliders;
    return stats;
}

void ScatterBodies::clear_colliders(Entity frame, physics::PhysicsWorld& physics) {
    const auto it = bodies_.find(frame.id());
    if (it == bodies_.end()) {
        return;
    }
    for (const auto& [id, c] : it->second->colliders) {
        if (physics.contains(c.body)) {
            physics.remove_body(c.body);
        }
    }
    it->second->colliders.clear();
    it->second->readout.colliders = 0;
}

std::vector<std::uint64_t> ScatterBodies::collider_ids(Entity frame) const {
    std::vector<std::uint64_t> out;
    if (const auto it = bodies_.find(frame.id()); it != bodies_.end()) {
        for (const auto& [id, c] : it->second->colliders) {
            out.push_back(id);
        }
    }
    return out;
}

ScatterModule::ScatterModule(World& world) {
    world.module<ScatterModule>();
    world.component<Scatter>()
        .member(&Scatter::enabled, "enabled")
        .member(&Scatter::near_m, "near_m")
        .member(&Scatter::mid_m, "mid_m")
        .member(&Scatter::far_m, "far_m")
        .member(&Scatter::impostors, "impostors")
        .member(&Scatter::impostor_screen, "impostor_screen")
        .member(&Scatter::density, "density")
        .member(&Scatter::lod_scale, "lod_scale")
        .member(&Scatter::promote_m, "promote_m")
        .member(&Scatter::cover_m, "cover_m")
        .member(&Scatter::wind, "wind")
        .member(&Scatter::sway, "sway")
        .member(&Scatter::cells_per_frame, "cells_per_frame")
        .member(&Scatter::shadow_lod_m, "shadow_lod_m")
        .add<Scriptable>();
    world.component<ScatterReadout>()
        .member(&ScatterReadout::layers, "layers")
        .member(&ScatterReadout::models, "models")
        .member(&ScatterReadout::cells, "cells")
        .member(&ScatterReadout::pending, "pending")
        .member(&ScatterReadout::instances, "instances")
        .member(&ScatterReadout::batches, "batches")
        .member(&ScatterReadout::promoted, "promoted")
        .member(&ScatterReadout::regions, "regions")
        .member(&ScatterReadout::impostors, "impostors")
        .member(&ScatterReadout::removed, "removed")
        .member(&ScatterReadout::colliders, "colliders")
        .member(&ScatterReadout::error, "error")
        .add<Scriptable>();
    world.component<ScatterCollision>()
        .member(&ScatterCollision::enabled, "enabled")
        .member(&ScatterCollision::radius_m, "radius_m")
        .member(&ScatterCollision::lookahead_s, "lookahead_s")
        .member(&ScatterCollision::keep_m, "keep_m")
        .member(&ScatterCollision::trunk_height, "trunk_height")
        .member(&ScatterCollision::min_size_m, "min_size_m")
        .add<Scriptable>();
    world.component<ScatterPromoted>()
        .member(&ScatterPromoted::id, "id")
        .member(&ScatterPromoted::layer, "layer")
        .member(&ScatterPromoted::item, "item")
        .member(&ScatterPromoted::harvestable, "harvestable")
        .add<Scriptable>();
    world.component<ScatterHarvest>().add<Scriptable>();

    auto bodies = std::make_shared<ScatterBodies>();
    services(world).provide<ScatterBodies>(*bodies);
    auto viewers = world.query_builder<const FrameTransform>().with<TerrainViewer>().build();

    // Harvest: a ScatterHarvest on a promoted entity is a canonical removal, then the entity goes.
    world.system<const ScatterPromoted>("ScatterHarvest")
        .with<ScatterHarvest>()
        .kind<phase::PostSimulation>()
        .each([bodies](Entity e, const ScatterPromoted& p) {
            const Entity frame = e.parent();
            const std::uint64_t id = std::strtoull(p.id.c_str(), nullptr, 16);
            const Time* time = e.world().try_get<Time>();
            if (Result<> r = bodies->remove_instance(frame, id, time != nullptr ? time->fixed_step : 0); !r) {
                log::error("scatter", r.error());
            }
            e.remove<ScatterHarvest>();
        });

    // A windowed run takes placements and far regions when their jobs are done (VCH-170: a frame never waits on them);
    // a headless one waits for the last frame's, so what it places after n frames does not depend on timing.
    const Platform* platform = find_services(world) ? find_services(world)->find<Platform>() : nullptr;
    const bool wait_for_jobs = platform == nullptr || platform->backend() == PlatformBackend::headless;
    world.system("ScatterStream").kind<phase::PreExtract>().immediate().run([bodies, viewers, wait_for_jobs](Iter& it) {
        VEACH_ZONE("scatter: stream");
        World w = it.world();
        Services& registry = services(w);
        auto* natures = registry.find<NatureModels>();
        auto& jobs = registry.get<JobSystem>();
        if (natures == nullptr) {
            return;
        }
        const bool physics = find_physics_world(w) != nullptr;
        // A loading screen: four times the cells a batch (loading.hpp); nothing waits on a frame behind its cover.
        const std::uint32_t boost = loading(w) ? 4 : 1;
        for (auto& [frame_id, bp] : bodies->bodies()) {
            ScatterBodies::Body& b = *bp;
            const Entity frame = w.entity(frame_id);
            const Scatter settings = frame.try_get<Scatter>() ? *frame.try_get<Scatter>() : Scatter{};
            // Last frame's placements first (the jobs ran while the frame was drawn).
            if (b.group && (wait_for_jobs || b.group->done())) {
                b.group->wait();
                b.group.reset();
                for (auto& job : b.in_flight) {
                    b.queued.erase(job->cell);
                    if (job->place) {
                        b.place_cell(job->cell, std::move(job->instances));
                    }
                    if (job->cover) {
                        if (auto found = b.cells.find(job->cell); found != b.cells.end()) {
                            found->second.cover = std::move(job->covered);
                            found->second.has_cover = true;
                            found->second.built = false;
                        }
                    }
                }
                b.in_flight.clear();
            }
            if (!settings.enabled || !b.source) {
                continue;
            }
            if (!b.prefetched) {
                prefetch_models(b, *natures);
            }
            // The viewers in the body's frame.
            std::vector<math::dvec3> at;
            viewers.each([&](Entity, const FrameTransform& pose) {
                const Entity from = pose.frame != 0 ? w.entity(pose.frame) : Entity{};
                if (Result<FramePose> p = frame_pose(w, from, frame)) {
                    at.push_back(p->point(pose.translation));
                }
            });
            if (at.empty()) {
                continue;
            }
            const float reach = std::max({settings.mid_m, settings.near_m, settings.promote_m});
            // How high each viewer is over its ground: a reach is a distance in space, so a viewer 300 m up reaches
            // less ground around it (and one higher than the reach, none).
            std::vector<double> above(at.size());
            {
                std::vector<math::dvec3> down(at.size());
                for (std::size_t i = 0; i < at.size(); ++i) {
                    down[i] = math::normalize(at[i]);
                }
                std::vector<double> ground(at.size());
                b.source->radii(down, ground);
                for (std::size_t i = 0; i < at.size(); ++i) {
                    above[i] = std::max(0.0, math::length(at[i]) - ground[i]);
                }
            }
            const auto ring = [&](std::size_t i, double distance, const nature::ScatterGrid* on = nullptr) {
                if (above[i] >= distance) {
                    return std::vector<nature::ScatterCell>{};
                }
                return (on != nullptr ? *on : b.grid)
                    .cells_near(at[i], std::sqrt(distance * distance - above[i] * above[i]));
            };
            // The cells wanted: around every viewer, nearest first; the ones no viewer wants any more go.
            std::vector<nature::ScatterCell> wanted;
            std::unordered_set<nature::ScatterCell, nature::ScatterCellHash> keep;
            for (std::size_t i = 0; i < at.size(); ++i) {
                for (const nature::ScatterCell& c : ring(i, reach)) {
                    if (keep.insert(c).second) {
                        wanted.push_back(c);
                    }
                }
            }
            std::erase_if(b.cells, [&](const auto& entry) { return !keep.contains(entry.first); });
            // Ground cover near the viewers only: cells inside cover_m get theirs, cells well outside drop it.
            std::unordered_set<nature::ScatterCell, nature::ScatterCellHash> covered;
            const bool any_cover = settings.cover_m > 0.0f &&
                                   std::ranges::any_of(b.layers, [](const nature::ScatterLayer& l) { return l.cover; });
            if (any_cover) {
                for (std::size_t i = 0; i < at.size(); ++i) {
                    for (const nature::ScatterCell& c : ring(i, settings.cover_m)) {
                        covered.insert(c);
                    }
                }
                std::unordered_set<nature::ScatterCell, nature::ScatterCellHash> margin;
                for (std::size_t i = 0; i < at.size(); ++i) {
                    for (const nature::ScatterCell& c : ring(i, settings.cover_m * 1.5 + 64.0)) {
                        margin.insert(c);
                    }
                }
                for (auto& [c, cell] : b.cells) {
                    if (cell.has_cover && !margin.contains(c)) {
                        cell.cover.clear();
                        cell.cover.shrink_to_fit();
                        cell.has_cover = false;
                        cell.built = false;
                    }
                }
            }
            std::uint32_t pending = 0;
            b.wanted_cells = static_cast<std::uint32_t>(wanted.size());
            b.far_left = 0;
            b.streamed = true;
            std::vector<Job> launch;
            for (const nature::ScatterCell& c : wanted) {
                if (b.queued.contains(c)) {
                    continue;
                }
                const auto found = b.cells.find(c);
                const bool place = found == b.cells.end();
                const bool cover = covered.contains(c) && (place || !found->second.has_cover);
                if (!place && !cover) {
                    continue;
                }
                ++pending;
                if (launch.size() < settings.cells_per_frame * boost) {
                    launch.push_back(Job{.cell = c, .place = place, .cover = cover});
                }
            }
            if (!launch.empty() && !b.group) {
                b.group = std::make_unique<TaskGroup>(jobs, JobPriority::streaming);
                for (Job& job : launch) {
                    b.queued.insert(job.cell);
                    b.in_flight.push_back(std::make_unique<Job>(std::move(job)));
                }
                for (auto& job : b.in_flight) {
                    Job* j = job.get();
                    const ScatterBodies::Body* body = &b;
                    b.group->run("scatter: cell", [j, body] {
                        const std::uint64_t seed = body->source->seed();
                        if (j->place) {
                            j->instances = nature::place(body->grid, j->cell, body->layers, *body->source, seed);
                        }
                        if (j->cover) {
                            for (std::uint32_t l = 0; l < body->layers.size(); ++l) {
                                if (body->layers[l].cover) {
                                    std::vector<nature::ScatterInstance> more =
                                        nature::place_cover(body->grid, j->cell, body->layers, l, *body->source, seed);
                                    j->covered.insert(j->covered.end(), more.begin(), more.end());
                                }
                            }
                        }
                    });
                }
            }
            promote(w, frame, b, *natures, at, settings.promote_m, physics);
            // The far tier: meshes of impostors of the regions out to far_m, built on jobs, a few per frame.
            if (auto* store = registry.find<render::MeshStore>(); store != nullptr && settings.far_m > settings.mid_m) {
                if (b.far_group && (wait_for_jobs || b.far_group->done())) {
                    b.far_group->wait();
                    b.far_group.reset();
                    for (auto& job : b.far_jobs) {
                        FarRegion& region = b.far[job->region];
                        region.origin = job->origin;
                        if (job->mesh) {
                            region.mesh = store->add(job->mesh);
                        }
                    }
                    b.far_jobs.clear();
                }
                // Every tall model's impostor first (ADR 0149): the far tier's regions are built once all are made.
                const bool impostors_made = settings.impostors && update_impostors(b, *natures, *store);
                if (b.far_slots.empty() && impostors_made) {
                    for (const auto& [key, imp] : b.impostors) {
                        if (imp.material && imp.quad) {
                            b.far_slots[key] =
                                FarModel{static_cast<std::uint32_t>(b.far_materials.size()), imp.sphere, imp.extent};
                            b.far_materials.push_back(*imp.material);
                        }
                    }
                }
                std::unordered_set<nature::ScatterCell, nature::ScatterCellHash> wanted_regions;
                std::vector<nature::ScatterCell> missing;
                for (std::size_t i = 0; i < at.size(); ++i) {
                    for (const nature::ScatterCell& c : ring(i, settings.far_m, &b.regions)) {
                        if (wanted_regions.insert(c).second && !b.far.contains(c)) {
                            missing.push_back(c);
                        }
                    }
                }
                // Nothing tall to draw far away (an airless moon, a bare desert): no region is ever built, none waits.
                bool tall = false;
                for (const nature::ScatterLayer& layer : b.layers) {
                    tall = tall || (!layer.cover && std::ranges::any_of(layer.items, [](const auto& item) {
                               return item.size_m[1] >= 5.0;
                           }));
                }
                const auto baking = static_cast<std::uint32_t>(std::ranges::count_if(
                    b.impostors, [](const auto& e) { return !e.second.quad && !e.second.failed; }));
                b.far_left = tall && settings.impostors
                                 ? static_cast<std::uint32_t>(missing.size() + b.far_jobs.size()) + baking
                                 : 0u;
                for (auto r = b.far.begin(); r != b.far.end();) {
                    if (wanted_regions.contains(r->first)) {
                        ++r;
                        continue;
                    }
                    if (r->second.mesh) {
                        static_cast<void>(store->remove(*r->second.mesh));
                    }
                    r = b.far.erase(r);
                }
                if (!missing.empty() && !b.far_slots.empty() && !b.far_group) {
                    b.far_group = std::make_unique<TaskGroup>(jobs, JobPriority::streaming);
                    const std::size_t count = std::min<std::size_t>(missing.size(), settings.cells_per_frame * boost);
                    for (std::size_t k = 0; k < count; ++k) {
                        auto job = std::make_unique<FarJob>();
                        job->region = missing[k];
                        job->origin = b.regions.direction(missing[k], 0.5, 0.5) * b.regions.radius_m();
                        b.far[missing[k]] = FarRegion{job->origin, std::nullopt};  // pending: not drawn
                        b.far_jobs.push_back(std::move(job));
                    }
                    for (auto& job : b.far_jobs) {
                        FarJob* j = job.get();
                        const ScatterBodies::Body* body = &b;
                        b.far_group->run("scatter: far region", [j, body] {
                            const std::vector<nature::CanopyBlob> blobs = nature::place_canopy(
                                body->regions, j->region, body->layers, *body->source, body->source->seed());
                            j->mesh = far_mesh(blobs, j->origin, body->far_slots, body->far_materials);
                        });
                    }
                }
            }
            // Batches for placed cells that changed (new, an edit, a promotion, the density knob).
            const bool density_changed = settings.density != b.density_used;
            b.density_used = settings.density;
            std::uint64_t instances = 0;
            for (auto& [c, cell] : b.cells) {
                if (!cell.built || density_changed) {
                    build_cell(b, *natures, c, cell, std::clamp(settings.density, 0.0f, 1.0f));
                }
                instances += cell.instances.size();
            }
            merge_cells(b);
            b.readout.layers = static_cast<std::uint32_t>(b.layers.size());
            b.readout.models = static_cast<std::uint32_t>(b.models.size());
            b.readout.cells = static_cast<std::uint32_t>(b.cells.size());
            b.readout.pending = pending;
            b.readout.instances = instances;
            b.readout.promoted = static_cast<std::uint32_t>(b.promoted.size());
            b.readout.regions = static_cast<std::uint32_t>(
                std::ranges::count_if(b.far, [](const auto& r) { return r.second.mesh.has_value(); }));
            b.readout.removed = static_cast<std::uint32_t>(b.journal.size());
            b.readout.impostors = static_cast<std::uint32_t>(
                std::ranges::count_if(b.impostors, [](const auto& e) { return e.second.quad.has_value(); }));
            frame.set(b.readout);
        }
    });
    // A loading screen waits for the cells around the viewers to be placed and the far regions and the impostors built
    // (ADR 0127).
    if (auto* checks = find_services(world) ? find_services(world)->find<LoadingChecks>() : nullptr) {
        checks->add("scatter", "Trees and rocks", [bodies](World& w) {
            LoadingProgress p;
            std::uint64_t wanted = 0, left = 0;
            for (auto& [frame_id, bp] : bodies->bodies()) {
                const ScatterBodies::Body& b = *bp;
                const Entity frame = w.entity(frame_id);
                const Scatter* settings = frame.try_get<Scatter>();
                if ((settings != nullptr && !settings->enabled) || !b.source || !b.streamed) {
                    continue;
                }
                const std::uint64_t cells = b.readout.pending + b.in_flight.size() + (b.group ? 1 : 0);
                wanted += b.wanted_cells + b.far_left;
                left += std::min<std::uint64_t>(cells, b.wanted_cells) + b.far_left;
                if (cells > 0 || b.far_left > 0 || b.far_group) {
                    p.ready = false;
                }
            }
            p.fraction = wanted > 0 ? 1.0 - static_cast<double>(left) / static_cast<double>(wanted) : 1.0;
            if (!p.ready) {
                p.fraction = std::min(p.fraction, 0.99);
                p.detail = std::format("{} / {} places", wanted - std::min(left, wanted), wanted);
            }
            return p;
        });
    }
    world.system("ScatterShutdown").kind<phase::Shutdown>().run([bodies](Iter& it) {
        for (auto& [frame, b] : bodies->bodies()) {
            if (b->group) {
                b->group->wait();
            }
        }
        services(it.world()).revoke<ScatterBodies>();
    });

    if (auto* renderer = find_services(world) ? find_services(world)->find<render::Renderer>() : nullptr) {
        renderer->add_extractor("scatter", [bodies](const World& w, render::RenderWorld& out) {
            render::RenderSpaceMap space(w, out.space);
            for (auto& [frame_id, bp] : bodies->bodies()) {
                ScatterBodies::Body& b = *bp;
                const Entity frame = w.entity(frame_id);
                const Scatter settings = frame.try_get<Scatter>() ? *frame.try_get<Scatter>() : Scatter{};
                const std::optional<math::dmat3> rotation = space.rotation(frame_id);
                if (!settings.enabled || !rotation || !b.source) {
                    continue;
                }
                const math::mat3 axes(*rotation);
                // The wind near the viewer, into render space; its time from the simulation's clock, at the moment
                // the frame shows (RenderTime: between steps when frames are blended).
                const math::vec3 wind = axes * settings.wind;
                if (w.try_get<Time>() != nullptr) {
                    if (math::length(wind) > 0.0f) {
                        out.wind.velocity = wind;
                    }
                    out.wind.time_s = render_elapsed(w);  // also the grass's trample map's clock
                }
                const Grass grass = frame.try_get<Grass>() ? *frame.try_get<Grass>() : Grass{};
                const math::vec3 dir =
                    math::length(settings.wind) > 1e-4f ? math::normalize(settings.wind) : math::vec3(0.0f);
                std::uint32_t drawn = 0;
                for (auto& [c, square] : b.merged) {
                    const std::optional<math::vec3> at = space.point(frame_id, square.origin);
                    if (!at) {
                        continue;
                    }
                    math::mat4 world(axes);
                    world[3] = math::vec4(*at, 1.0f);
                    // Gusts roll downwind: the square's offset in the sway's phase, wrapped (render::wind_period_s);
                    // the batch expander adds each instance's own along the wind.
                    const double along = math::dot(square.origin, math::dvec3(dir)) / 7.0;
                    const auto phase =
                        static_cast<float>(along - render::wind_period_s * std::floor(along / render::wind_period_s));
                    for (const CellBatch& batch : square.batches) {
                        const ScatterModel& m = b.models.at(model_key(batch.layer, batch.item, batch.variant));
                        const ScatterItemSpec& spec = b.source->layers()[batch.layer].items[batch.item];
                        render::InstanceBatch ib;
                        ib.data = batch.data;
                        ib.lod_count = m.lods;
                        for (std::uint32_t k = 0; k < m.lods; ++k) {
                            ib.lods.at(k) = m.entry->meshes[k];
                            ib.lod_end_m.at(k) = m.lod_end.at(k) * settings.lod_scale;
                        }
                        // A tree's impostor (ADR 0149) takes over where the tree fills impostor_screen of the view's
                        // height, in place of the mesh LODs that would start below it (the coarsest keeps one leaf in
                        // fourteen: thinner and paler than the tree); the far tier draws the same impostors.
                        if (const auto imp = b.impostors.find(model_key(batch.layer, batch.item, batch.variant));
                            settings.impostors && settings.impostor_screen > 0.0f && imp != b.impostors.end() &&
                            imp->second.quad && m.lods >= 1) {
                            const auto& lods = m.entry->model->lods;
                            std::uint32_t meshes = std::min(m.lods, render::batch_max_lods - 1);
                            while (meshes > 1 && lods[meshes - 2].min_screen <= settings.impostor_screen * 1.001f) {
                                --meshes;
                            }
                            const float before = meshes >= 2 ? ib.lod_end_m.at(meshes - 2) : 0.0f;
                            ib.lods.at(meshes) = *imp->second.quad;
                            ib.lod_end_m.at(meshes - 1) = std::max(
                                m.extent / (1.1547f * settings.impostor_screen) * settings.lod_scale, before * 1.1f);
                            ib.lod_count = meshes + 1;
                        }
                        const bool cover = b.layers[batch.layer].cover;
                        const bool tiles = b.layers[batch.layer].tiles;
                        if (tiles && !grass.enabled) {
                            continue;
                        }
                        const float window = cover ? settings.cover_m : settings.mid_m;
                        ib.visible_to_m = (spec.draw_m > 0.0f ? std::min(spec.draw_m, window) : window) * batch.reach;
                        ib.world = world;
                        ib.key = batch.key;
                        ib.wind_response = spec.wind * settings.sway;
                        ib.wind_reach_m = settings.near_m;
                        ib.wind_phase_s = phase;
                        ib.blend_m = spec.blend_m;
                        ib.snap = cover;               // cover sits on the ground as drawn
                        ib.ground = !cover && !tiles;  // trees and rocks follow it (ADR 0141)
                        ib.shadow_lod_m = settings.shadow_lod_m;
                        if (tiles) {
                            // Blade tiles (ADR 0140): LOD k keeps the ranks below 2^-k, handed over where the
                            // blades' thinning has left only those (half at thin_m, then as the square of the
                            // distance); no dither band, the swap shows nothing. Shadows from the LOD seen.
                            constexpr float band = 0.02f;
                            for (std::uint32_t k = 0; k < m.lods; ++k) {
                                ib.lod_end_m.at(k) = grass.thin_m * std::pow(2.0f, 0.5f * static_cast<float>(k)) *
                                                     settings.lod_scale / (1.0f - band);
                            }
                            ib.fade_band = band;
                            ib.shadow_lod_m = 0.0f;
                            ib.wind_response = spec.wind * settings.sway * grass.wind;
                            ib.grass_density = grass.density;
                        }
                        out.batches.push_back(std::move(ib));
                        ++drawn;
                    }
                }
                b.readout.batches = drawn;
                // Impostor bakes not yet recorded (the renderer takes a few a frame).
                for (const auto& [key, imp] : b.impostors) {
                    if (imp.state && !imp.state->submitted()) {
                        out.impostor_bakes.push_back(imp.bake);
                    }
                }
                // The far tier's impostors, dithering in past the mid distance and out toward far_m.
                for (const auto& [c, region] : b.far) {
                    if (!region.mesh) {
                        continue;
                    }
                    const std::optional<math::vec3> at = space.point(frame_id, region.origin);
                    const auto mesh = out.runtime_assets ? out.runtime_assets->meshes.find(*region.mesh)
                                                         : decltype(out.runtime_assets->meshes)::const_iterator{};
                    if (!at || !out.runtime_assets || mesh == out.runtime_assets->meshes.end()) {
                        continue;
                    }
                    // How far the region's ground is: the mesh's origin lies on the datum, under it.
                    const math::vec3 center =
                        math::vec3(axes *
                                   math::vec3(0.5f * (mesh->second->mesh.bounds_min + mesh->second->mesh.bounds_max))) +
                        *at;
                    const float d = math::length(center);
                    const float from = settings.mid_m * 0.92f;
                    const float fade = static_cast<float>(region_m);
                    if (d < from || d > settings.far_m) {
                        continue;
                    }
                    float dissolve = 0.0f;
                    if (d < from + fade) {
                        dissolve = std::max((d - from) / fade, 1e-3f);
                    } else if (d > settings.far_m - 2.0f * fade) {
                        dissolve = -std::max((d - (settings.far_m - 2.0f * fade)) / (2.0f * fade), 1e-3f);
                    }
                    math::mat4 world(axes);
                    world[3] = math::vec4(*at, 1.0f);
                    out.meshes.push_back({.mesh = *region.mesh,
                                          .materials = mesh->second->materials,
                                          .world = world,
                                          .entity = hash(0xFA2u, frame_id, c.face, static_cast<std::uint32_t>(c.i),
                                                         static_cast<std::uint32_t>(c.j)),
                                          .dissolve = dissolve});
                }
            }
        });
    }
}

}  // namespace veach
