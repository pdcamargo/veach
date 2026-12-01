// The binding between veach::voxel terrain bodies, reference frames and the renderer (terrain.hpp).

#include <veach/runtime/loading.hpp>
#include <veach/runtime/terrain.hpp>
#include <veach/runtime/terrain_surface.hpp>

#include <veach/core/env.hpp>
#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>
#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/frames.hpp>
#include <veach/ecs/phases.hpp>
#include <veach/ecs/services.hpp>
#include <veach/ecs/transform.hpp>
#include <veach/platform/platform.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/render/renderer.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace veach {

namespace vx = voxel;

struct TerrainBodies::Body {
    std::uint64_t frame = 0;
    std::shared_ptr<vx::TerrainBody> body;
    TerrainLook look;
    std::unordered_map<std::uint64_t, AssetId> meshes;  ///< by ChunkRecord::serial
    std::unordered_set<std::uint64_t> retired;          ///< evicted, removed from the store once no longer shown
    TerrainLodFade fade;
    std::unique_ptr<TerrainFieldBake> bake;  ///< the surface's field map, baking on jobs (terrain_surface.hpp)
    vx::StreamStats stats;
};

TerrainBodies::TerrainBodies() = default;
TerrainBodies::~TerrainBodies() {
    for (auto& [frame, b] : bodies_) {
        b->body->stop();
    }
}

namespace {}  // namespace

std::vector<TerrainVertexInput> terrain_vertex_inputs(const vx::ChunkRecord& record, const vx::TerrainBody* body) {
    const vx::ChunkMesh& m = record.mesh;
    std::vector<TerrainVertexInput> inputs(m.fixed.size());
    constexpr double meters_per_fixed = vx::lod0_cell_meters / static_cast<double>(vx::fixed_one);
    // Depth below the generated surface only where an edit may have uncovered it: elsewhere the mesh is the
    // generated surface.
    bool edited = false;
    if (body != nullptr) {
        const vx::LatticeBox box = vx::sample_box(record.slot.key);
        edited = body->edits().touches(box);
    }
    for (std::size_t v = 0; v < m.fixed.size(); ++v) {
        TerrainVertexInput& in = inputs[v];
        in.position = math::dvec3(static_cast<double>(m.fixed[v][0]) * meters_per_fixed,
                                  static_cast<double>(m.fixed[v][1]) * meters_per_fixed,
                                  static_cast<double>(m.fixed[v][2]) * meters_per_fixed);
        in.normal = math::vec3(m.normal[v][0], m.normal[v][1], m.normal[v][2]);
        if (edited) {
            const std::optional<double> d =
                body->source().generated_distance(in.position.x, in.position.y, in.position.z);
            in.depth = d && *d < 0.0 ? -*d : 0.0;
        }
    }
    return inputs;
}

namespace {

/// A chunk's render mesh, built on its job: positions relative to the chunk origin (exact from the lattice
/// coordinates), unit normals, a tangent, and one material slot per triangle (its vertices' highest material id).
/// With a TerrainSurface, the tangent and uv carry the vertex's six slot weights instead, and every triangle is in
/// slot 0.
vx::ChunkPayload render_payload(std::vector<AssetId> materials, std::shared_ptr<const TerrainSurface> surface,
                                const vx::TerrainBody* body) {
    return [materials = std::move(materials), surface = std::move(surface),
            body](const vx::ChunkRecord& record) -> std::shared_ptr<const void> {
        const vx::ChunkMesh& m = record.mesh;
        render::MeshData data;
        data.vertices.resize(m.fixed.size());
        std::vector<std::array<float, 6>> weights;
        if (surface) {
            weights.resize(m.fixed.size());
            surface->weights(terrain_vertex_inputs(record, body), weights);
        }
        for (std::size_t v = 0; v < m.fixed.size(); ++v) {
            MeshVertex& out = data.vertices[v];
            out.position = m.position[v];
            math::vec3 n(m.normal[v][0], m.normal[v][1], m.normal[v][2]);
            const float length = math::length(n);
            n = length > 0.0f ? n / length : math::vec3(0.0f, 1.0f, 0.0f);
            out.normal = {n.x, n.y, n.z};
            if (surface) {
                const std::array<float, 6>& w = weights[v];
                out.tangent = {w[0], w[1], w[2], w[3]};
                out.uv = {w[4], w[5]};
                continue;
            }
            const math::vec3 t = math::normalize(
                math::cross(std::abs(n.y) < 0.9f ? math::vec3(0.0f, 1.0f, 0.0f) : math::vec3(1.0f, 0.0f, 0.0f), n));
            out.tangent = {t.x, t.y, t.z, 1.0f};
        }
        // Sealed cavities (VCH-240): closed surfaces facing in, air no path reaches. Neither drawn nor shadow-cast;
        // the colliders and the canonical mesh keep them. A dig that opens one remeshes the chunk.
        const std::vector<bool> sealed = vx::sealed_cavity_triangles(m);
        if (sealed.empty()) {
            data.indices = m.indices;
        } else {
            for (std::size_t t = 0; t < sealed.size(); ++t) {
                if (!sealed[t]) {
                    data.indices.insert(data.indices.end(), m.indices.begin() + static_cast<std::ptrdiff_t>(3 * t),
                                        m.indices.begin() + static_cast<std::ptrdiff_t>(3 * t + 3));
                }
            }
            if (data.indices.empty()) {
                return nullptr;  // nothing but cavities: nothing to draw
            }
        }
        if (surface) {
            data.materials = {materials.empty() ? AssetId{} : materials.front()};
            Result<render::RuntimeMesh> built = render::build_runtime_mesh(std::move(data));
            if (!built) {
                log::error("terrain", built.error());
                return nullptr;
            }
            return std::make_shared<const render::RuntimeMesh>(std::move(*built));
        }
        const std::vector<std::uint32_t>& ix = data.indices;
        const std::size_t triangles = ix.size() / 3;
        const std::uint32_t last = materials.empty() ? 0 : static_cast<std::uint32_t>(materials.size() - 1);
        data.triangle_slots.resize(triangles);
        for (std::size_t t = 0; t < triangles; ++t) {
            const std::uint32_t slot =
                std::max({m.material[ix[3 * t]], m.material[ix[3 * t + 1]], m.material[ix[3 * t + 2]]});
            data.triangle_slots[t] = std::min(slot, last);
        }
        data.materials = materials;
        Result<render::RuntimeMesh> built = render::build_runtime_mesh(std::move(data));
        if (!built) {
            log::error("terrain", built.error());
            return nullptr;
        }
        return std::make_shared<const render::RuntimeMesh>(std::move(*built));
    };
}

/// A draw id per body and chunk, stable while the chunk is drawn.
std::uint64_t draw_id(std::uint64_t frame, const vx::ChunkKey& key) {
    std::uint64_t h = mix64(frame ^ 0x7E44'0000'0000'0000ULL);
    h = mix64(h ^ key.level);
    h = mix64(h ^ static_cast<std::uint32_t>(key.x));
    h = mix64(h ^ (std::uint64_t{static_cast<std::uint32_t>(key.y)} << 32));
    return mix64(h ^ static_cast<std::uint32_t>(key.z));
}

}  // namespace

void TerrainLodFade::follow(std::span<const vx::ChunkRef> drawn, double seconds, double dt) {
    TerrainLodFade& f = *this;
    // Most frames the drawn set is the one followed: a fold of its serials says so without building sets.
    std::uint64_t fold = drawn.size();
    for (const vx::ChunkRef& r : drawn) {
        fold += mix64(r->serial);
    }
    if (fold == f.followed) {
        if (f.active()) {
            f.progress = std::min(1.0, f.progress + dt / seconds);
            if (!f.active()) {
                f.kept.insert(f.kept.end(), f.incoming.begin(), f.incoming.end());
                f.incoming.clear();
                f.outgoing.clear();
            }
        }
        return;
    }
    std::unordered_map<vx::ChunkSlot, const vx::ChunkRef*, vx::ChunkSlotHash> by_slot;
    for (const vx::ChunkRef& r : drawn) {
        by_slot.emplace(r->slot, &r);
    }
    const auto remeshed = [&](vx::ChunkRef& r) {
        const auto it = by_slot.find(r->slot);
        if (it != by_slot.end() && (*it->second)->serial != r->serial) {
            f.target.erase(r->serial);
            r = *it->second;
            f.target.insert(r->serial);
        }
    };
    std::ranges::for_each(f.kept, remeshed);
    std::ranges::for_each(f.incoming, remeshed);
    const bool same = f.target.size() == drawn.size() &&
                      std::ranges::all_of(drawn, [&](const vx::ChunkRef& r) { return f.target.contains(r->serial); });
    if (same) {
        f.followed = fold;
    }
    if (f.active()) {
        f.progress = std::min(1.0, f.progress + (same ? 1.0 : 3.0) * dt / seconds);
        if (!f.active()) {
            f.kept.insert(f.kept.end(), f.incoming.begin(), f.incoming.end());
            f.incoming.clear();
            f.outgoing.clear();
        }
        return;
    }
    if (same) {
        return;
    }
    std::vector<vx::ChunkRef> shown = std::move(f.kept);
    f.kept.clear();
    f.incoming.clear();
    f.outgoing.clear();
    std::unordered_set<std::uint64_t> next;
    for (const vx::ChunkRef& r : drawn) {
        next.insert(r->serial);
    }
    std::unordered_set<std::uint64_t> was;
    for (const vx::ChunkRef& r : shown) {
        was.insert(r->serial);
        (next.contains(r->serial) ? f.kept : f.outgoing).push_back(r);
    }
    for (const vx::ChunkRef& r : drawn) {
        if (!was.contains(r->serial)) {
            f.incoming.push_back(r);
        }
    }
    f.target = std::move(next);
    f.followed = fold;
    if (seconds <= 0.0 || shown.empty()) {
        f.kept.assign(drawn.begin(), drawn.end());
        f.incoming.clear();
        f.outgoing.clear();
        f.progress = 1.0;
        return;
    }
    f.progress = 0.0;
}

bool TerrainLodFade::shows(std::uint64_t serial) const {
    return target.contains(serial) ||
           std::ranges::any_of(outgoing, [serial](const vx::ChunkRef& r) { return r->serial == serial; });
}

float TerrainLodFade::dissolve() const {
    // A smoothstep of the progress; the appearing set never starts at 0 (that is "drawn whole").
    const double t = progress * progress * (3.0 - 2.0 * progress);
    return static_cast<float>(std::max(t, 1e-3));
}

vx::TerrainBody& TerrainBodies::add(Entity frame, std::shared_ptr<vx::TerrainBody> body, TerrainLook look) {
    const std::uint64_t id = frame.is_valid() ? frame.id() : 0;
    body->set_payload(render_payload(look.materials, look.surface, body.get()));
    auto b = std::make_unique<Body>();
    b->frame = id;
    b->body = std::move(body);
    b->look = std::move(look);
    vx::TerrainBody& out = *b->body;
    bodies_[id] = std::move(b);
    return out;
}

void TerrainBodies::remove(Entity frame) {
    bodies_.erase(frame.is_valid() ? frame.id() : 0);
}

vx::TerrainBody* TerrainBodies::find(Entity frame) const {
    const auto it = bodies_.find(frame.is_valid() ? frame.id() : 0);
    return it == bodies_.end() ? nullptr : it->second->body.get();
}

const vx::StreamStats* TerrainBodies::stats(Entity frame) const {
    const auto it = bodies_.find(frame.is_valid() ? frame.id() : 0);
    return it == bodies_.end() ? nullptr : &it->second->stats;
}

std::vector<std::uint64_t> TerrainBodies::frames() const {
    std::vector<std::uint64_t> out;
    for (const auto& [frame, b] : bodies_) {
        out.push_back(frame);
    }
    return out;
}

TerrainModule::TerrainModule(World& world) {
    world.module<TerrainModule>();
    world.component<TerrainViewer>().add<Scriptable>();

    auto bodies = std::make_shared<TerrainBodies>();
    services(world).provide<TerrainBodies>(*bodies);
    auto viewers = world.query_builder<const FrameTransform>().with<TerrainViewer>().build();

    // After the last propagation of the frame: viewers in, meshes to the MeshStore.
    // A/B switches for measurements (docs/research/spikes/terrain-distance/README.md): the swap of ADR 0086, and far
    // terrain without its field map (the vertices' weights at every distance).
    const bool no_fade = env_is_one("VEACH_TERRAIN_NO_FADE");
    const bool no_far_weights = env_is_one("VEACH_TERRAIN_NO_FAR_WEIGHTS");
    // VEACH_TERRAIN_TRACE=1: each body's streaming numbers twice a second (how long a selection takes to settle).
    const bool trace = env_is_one("VEACH_TERRAIN_TRACE");
    // A windowed run never waits on chunk jobs (they land when done: VCH-170); a headless one waits for the last
    // update's, so what it draws after n frames does not depend on timing (goldens, recordings).
    const Platform* platform = find_services(world) ? find_services(world)->find<Platform>() : nullptr;
    const bool wait_for_jobs = platform == nullptr || platform->backend() == PlatformBackend::headless;
    world.system("TerrainStream")
        .kind<phase::PreExtract>()
        .run([bodies, viewers, no_fade, no_far_weights, wait_for_jobs, trace](Iter& it) {
            VEACH_ZONE("terrain: stream");
            World w = it.world();
            Services& registry = services(w);
            auto& jobs = registry.get<JobSystem>();
            auto* store = registry.find<render::MeshStore>();
            const bool is_loading = loading(w);  // a loading screen: full detail, more jobs (loading.hpp)
            for (auto& [frame_id, b] : bodies->bodies()) {
                const Entity frame = frame_id != 0 ? w.entity(frame_id) : Entity{};
                std::vector<std::array<double, 3>> positions;
                std::unordered_map<std::uint64_t, std::optional<FramePose>> poses;
                viewers.each([&](Entity, const FrameTransform& pose) {
                    auto found = poses.find(pose.frame);
                    if (found == poses.end()) {
                        const Entity from = pose.frame != 0 ? w.entity(pose.frame) : Entity{};
                        Result<FramePose> p = frame_pose(w, from, frame);
                        found = poses.emplace(pose.frame, p ? std::optional<FramePose>(*p) : std::nullopt).first;
                    }
                    if (found->second) {
                        const math::dvec3 p = found->second->point(pose.translation);
                        positions.push_back({p.x, p.y, p.z});
                    }
                });
                b->body->set_viewers(positions);
                b->body->set_wait_for_jobs(wait_for_jobs);
                b->body->set_loading(is_loading);
                b->stats = b->body->update(jobs);
                if (trace && (b->stats.update % 30 == 0 || b->stats.update < 4)) {
                    const vx::StreamStats& s = b->stats;
                    log::info("terrain",
                              "stream {}: update {}, target {}, drawn {}, missing {}, deferred {}, sampled {:.0f} + "
                              "meshed {:.0f} ms, prefetch {} (last "
                              "{:.0f} ms, {} boxes), stale {}, lambda {:.2f}, launched {}, completed {}, select {:.1f} "
                              "ms ({} boxes)",
                              frame_id, s.update, s.target, s.drawn, s.missing, s.deferred, s.sample_ms, s.mesh_ms,
                              s.prefetching ? "running" : "idle", s.prefetch_ms, s.prefetched, s.stale, s.lambda,
                              s.launched, s.completed, s.select_ms, s.classified);
                }
                if (store == nullptr) {
                    continue;  // no renderer (a server): nothing to upload
                }
                if (b->look.surface && b->look.surface->needs_field_map() && !no_far_weights) {
                    // Far terrain's climate fields (ADR 0104): baked once on jobs, then attached to the material.
                    if (!b->bake) {
                        b->bake = std::make_unique<TerrainFieldBake>(b->look.surface, jobs);
                    } else if (b->bake->done() && !b->bake->attached) {
                        const double seconds = b->bake->seconds();
                        if (Result<> r = b->look.surface->attach_field_map(*store, b->bake->take()); !r) {
                            log::error("terrain", r.error());
                        } else {
                            log::info("terrain", "{}: far terrain's field map ({}x{}) baked in {:.2f} s",
                                      b->look.surface->desc().name, b->look.surface->desc().field_map_size,
                                      b->look.surface->desc().field_map_size, seconds);
                        }
                        b->bake->attached = true;
                    }
                }
                for (const vx::ChunkRef& r : b->body->ready()) {
                    if (r->payload) {
                        b->meshes[r->serial] =
                            store->add(std::static_pointer_cast<const render::RuntimeMesh>(r->payload));
                    }
                }
                for (const vx::ChunkRef& r : b->body->evicted()) {
                    b->retired.insert(r->serial);
                }
                b->fade.follow(b->body->drawn(), no_fade ? 0.0 : b->look.lod_fade_s, it.delta_time());
                // Evicted chunks leave the store once no cross-fade shows them.
                for (auto r = b->retired.begin(); r != b->retired.end();) {
                    if (b->fade.shows(*r)) {
                        ++r;
                        continue;
                    }
                    if (const auto m = b->meshes.find(*r); m != b->meshes.end()) {
                        static_cast<void>(store->remove(m->second));
                        b->meshes.erase(m);
                    }
                    r = b->retired.erase(r);
                }
            }
        });
    // A loading screen waits for every body's selection to be final and drawn (no hole, full detail) and for its far
    // field map (ADR 0127).
    if (auto* checks = find_services(world) ? find_services(world)->find<LoadingChecks>() : nullptr) {
        checks->add("terrain", "Ground", [bodies](World&) {
            LoadingProgress p;
            std::uint64_t target = 0, meshed = 0;
            bool classifying = false, baking = false;
            for (auto& [frame_id, b] : bodies->bodies()) {
                const vx::StreamStats& s = b->stats;
                if (s.update == 0) {
                    p.ready = false;  // not streamed once yet
                    classifying = true;
                    continue;
                }
                target += s.target;
                meshed += s.target - std::min(s.missing, s.target);
                if (!s.settled()) {
                    p.ready = false;
                    classifying = classifying || s.deferred > 0 || s.prefetching;
                }
                if (b->look.surface && b->look.surface->needs_field_map() && (!b->bake || !b->bake->attached)) {
                    p.ready = false;
                    baking = true;
                }
            }
            // Classifying first (the selection grows as it learns where the ground is), then meshing.
            const double meshing = target > 0 ? static_cast<double>(meshed) / static_cast<double>(target) : 0.0;
            p.fraction = p.ready ? 1.0 : (classifying ? 0.25 * meshing : 0.25 + 0.75 * meshing);
            if (!p.ready) {
                p.detail = classifying ? std::format("finding the surface, {} / {} pieces", meshed, target)
                                       : std::format("{} / {} pieces", meshed, target);
                if (baking) {
                    p.detail += ", far colors";
                }
            }
            return p;
        });
    }
    world.system("TerrainShutdown").kind<phase::Shutdown>().run([bodies](Iter& it) {
        services(it.world()).revoke<TerrainBodies>();
        for (auto& [frame, b] : bodies->bodies()) {
            b->body->stop();
        }
    });

    if (auto* renderer = find_services(world) ? find_services(world)->find<render::Renderer>() : nullptr) {
        renderer->add_extractor("terrain", [bodies](const World& w, render::RenderWorld& out) {
            if (!out.runtime_assets) {
                return;
            }
            render::RenderSpaceMap space(w, out.space);
            for (auto& [frame_id, b] : bodies->bodies()) {
                const std::optional<math::dmat3> rotation = space.rotation(frame_id);
                if (!rotation) {
                    continue;  // the frame is gone
                }
                const math::mat3 axes(*rotation);
                const TerrainLodFade& fade = b->fade;
                const float dissolve = fade.dissolve();
                const auto draw = [&](const vx::ChunkRef& r, float d) {
                    const auto id = b->meshes.find(r->serial);
                    if (id == b->meshes.end()) {
                        return;  // no triangles
                    }
                    const auto mesh = out.runtime_assets->meshes.find(id->second);
                    if (mesh == out.runtime_assets->meshes.end()) {
                        return;
                    }
                    // The chunk origin: lattice integers to the frame's meters in double, then render space.
                    const auto o = vx::chunk_origin(r->slot.key);
                    const math::dvec3 origin(static_cast<double>(o[0]) * vx::lod0_cell_meters,
                                             static_cast<double>(o[1]) * vx::lod0_cell_meters,
                                             static_cast<double>(o[2]) * vx::lod0_cell_meters);
                    const std::optional<math::vec3> at = space.point(frame_id, origin);
                    if (!at) {
                        return;
                    }
                    math::mat4 matrix(axes);
                    matrix[3] = math::vec4(*at, 1.0f);
                    // Where the chunk is in the body frame, wrapped: terrain materials' macro variation continues
                    // across chunks (origins are whole multiples of 16 m, so the wrap is exact).
                    const math::dvec3 wraps = math::floor(origin / terrain_material_period_m);
                    const math::dvec3 wrapped = origin - wraps * terrain_material_period_m;
                    out.meshes.push_back(
                        {.mesh = id->second,
                         .materials = mesh->second->materials,
                         .world = matrix,
                         .entity = draw_id(frame_id, r->slot.key),
                         .material_origin = math::vec3(wrapped),
                         .material_wraps = {static_cast<std::int16_t>(wraps.x), static_cast<std::int16_t>(wraps.y),
                                            static_cast<std::int16_t>(wraps.z)},
                         .dissolve = d,
                         .blend_m = 1.5f,  // the ground blends with whatever stands in it (narrower wins)
                         .ground = true});
                };
                for (const vx::ChunkRef& r : fade.kept) {
                    draw(r, 0.0f);
                }
                for (const vx::ChunkRef& r : fade.incoming) {
                    draw(r, dissolve);
                }
                for (const vx::ChunkRef& r : fade.outgoing) {
                    draw(r, -dissolve);
                }
            }
        });
    }
}

}  // namespace veach
