// Assemblies in a world (veach/runtime/assembly.hpp): parsing the component's JSON, the part and socket children,
// the meshes per part, mirror, LOD and paint, and the Assembly component.

#include <veach/runtime/assembly.hpp>

#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/reflection.hpp>
#include <veach/ecs/services.hpp>
#include <veach/ecs/transform.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/render/scene.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>

namespace veach {

namespace {

std::optional<std::uint64_t> parse_seed(const nlohmann::json& j) {
    if (j.is_null()) {
        return 0;
    }
    if (j.is_number_unsigned()) {
        return j.get<std::uint64_t>();
    }
    if (j.is_number_integer() && j.get<std::int64_t>() >= 0) {
        return static_cast<std::uint64_t>(j.get<std::int64_t>());
    }
    if (!j.is_string() || j.get<std::string>().empty()) {
        return std::nullopt;
    }
    std::uint64_t v = 0;
    for (const char c : j.get<std::string>()) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        v = v * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return v;
}

nlohmann::json parse_json(const std::string& text, const nlohmann::json& fallback) {
    if (text.empty()) {
        return fallback;
    }
    return nlohmann::json::parse(text, nullptr, false);
}

math::quat to_quat(const parts::dmat3& basis) {
    const math::mat3 m{math::vec3(basis[0]), math::vec3(basis[1]), math::vec3(basis[2])};
    return math::normalize(math::quat_cast(m));
}

}  // namespace

Result<parts::PartSpec> parse_part(const nlohmann::json& j, std::string_view where) {
    if (!j.is_object()) {
        return make_error(ErrorCode::data_parse_failed, std::format("{} is {}, not an object", where, j.dump()),
                          R"(Write a part: {"generator": "space:wing.swept@1", "seed": "4", "params": {}}.)");
    }
    parts::PartSpec spec;
    if (!j.contains("generator") || !j["generator"].is_string()) {
        return make_error(ErrorCode::data_parse_failed, std::format("{} names no generator", where),
                          R"(Add "generator": "<namespace>:<name>@<version>".)");
    }
    spec.generator = j["generator"].get<std::string>();
    const auto seed = parse_seed(j.value("seed", nlohmann::json()));
    if (!seed) {
        return make_error(ErrorCode::parts_invalid_params,
                          std::format("{}: seed {} is not a decimal number", where, j["seed"].dump()),
                          R"(Write the seed in decimal digits: "42".)");
    }
    spec.seed = *seed;
    spec.params = j.value("params", nlohmann::json::object());
    if (!spec.params.is_object()) {
        return make_error(ErrorCode::data_parse_failed, std::format("{}: params is not an object", where),
                          R"(Write params as an object: {"span_m": 6}.)");
    }
    return spec;
}

Result<parts::AssemblySpec> parse_assembly(const Assembly& assembly) {
    parts::AssemblySpec spec;
    const nlohmann::json root = parse_json(assembly.root, nlohmann::json());
    if (root.is_discarded() || root.is_null()) {
        return make_error(ErrorCode::data_parse_failed,
                          std::format("Assembly.root is not a JSON part: '{}'", assembly.root),
                          R"(Write the root part: {"generator": "space:hull.dart@1", "seed": "7"}.)");
    }
    auto r = parse_part(root, "Assembly.root");
    if (!r) {
        return std::unexpected(r.error());
    }
    spec.root = std::move(*r);
    const nlohmann::json list = parse_json(assembly.parts, nlohmann::json::array());
    if (list.is_discarded() || !list.is_array()) {
        return make_error(
            ErrorCode::data_parse_failed, "Assembly.parts is not a JSON array",
            R"(Write [{"slot": "wing.l", "generator": "...", "seed": "4"}, {"slot": "wing.r", "mirror": "wing.l"}].)");
    }
    for (std::size_t i = 0; i < list.size(); ++i) {
        const nlohmann::json& item = list[i];
        const std::string where = std::format("Assembly.parts[{}]", i);
        if (!item.is_object() || !item.contains("slot") || !item["slot"].is_string()) {
            return make_error(ErrorCode::data_parse_failed, std::format("{} has no slot", where),
                              R"(Every entry names its socket path: "slot": "wing.l".)");
        }
        parts::SlotSpec s;
        s.slot = item["slot"].get<std::string>();
        if (item.contains("mirror")) {
            if (!item["mirror"].is_string()) {
                return make_error(ErrorCode::data_parse_failed, std::format("{}: mirror is not a slot name", where),
                                  R"(Write "mirror": "wing.l".)");
            }
            s.mirror = item["mirror"].get<std::string>();
        } else {
            auto p = parse_part(item, where);
            if (!p) {
                return std::unexpected(p.error());
            }
            s.part = std::move(*p);
        }
        spec.slots.push_back(std::move(s));
    }
    return spec;
}

Result<parts::Assembled> Assemblies::build(const Assembly& assembly) {
    auto spec = parse_assembly(assembly);
    if (!spec) {
        return std::unexpected(spec.error());
    }
    return parts::assemble(generators_, cache_, *spec);
}

Result<AssetId> Assemblies::mesh(const parts::GeneratedPart& part, bool mirrored, std::uint32_t lod,
                                 const parts::Paint& paint) {
    if (store_ == nullptr) {
        return make_error(ErrorCode::render_mesh_invalid, "no MeshStore to draw assemblies with",
                          "Assemblies are drawn only in an app with a renderer (not --rhi null servers).");
    }
    const std::scoped_lock lock(mutex_);
    lod = std::min<std::uint32_t>(lod, static_cast<std::uint32_t>(part.model.lods.size() - 1));
    const std::uint64_t paint_id = parts::paint_key(paint);
    const auto variant = std::make_tuple(part.key, mirrored, lod, paint_id);
    if (const auto it = meshes_.find(variant); it != meshes_.end()) {
        return it->second;
    }
    auto materials = materials_.find(paint_id);
    if (materials == materials_.end()) {
        std::vector<AssetId> ids;
        for (const nature::Material& m : parts::paint_materials(paint)) {
            MaterialAsset asset;
            asset.name = m.name;
            asset.kind = m.kind;
            asset.base_color = math::vec4(m.base_color[0], m.base_color[1], m.base_color[2], m.base_color[3]);
            asset.metallic = m.metallic;
            asset.roughness = m.roughness;
            asset.emissive = math::vec3(m.emissive[0], m.emissive[1], m.emissive[2]);
            asset.custom = math::vec4(m.custom[0], m.custom[1], m.custom[2], m.custom[3]);
            ids.push_back(store_->add_material(std::move(asset)));
        }
        materials = materials_.emplace(paint_id, std::move(ids)).first;
    }
    const auto shape = std::make_tuple(part.key, mirrored, lod);
    auto built = built_.find(shape);
    if (built == built_.end()) {
        const nature::Model model = mirrored ? parts::mirror_model(part.model) : part.model;
        const nature::Lod& l = model.lods[lod];
        render::MeshData data;
        data.vertices.resize(l.vertices.size());
        static_assert(sizeof(MeshVertex) == sizeof(nature::Vertex));
        std::memcpy(data.vertices.data(), l.vertices.data(), l.vertices.size() * sizeof(MeshVertex));
        data.indices = l.indices;
        data.triangle_slots = l.triangle_slots;
        auto mesh = render::build_runtime_mesh(std::move(data));
        if (!mesh) {
            return std::unexpected(mesh.error());
        }
        built = built_.emplace(shape, std::make_shared<const render::RuntimeMesh>(std::move(*mesh))).first;
    }
    auto drawn = std::make_shared<render::RuntimeMesh>(*built->second);
    drawn->materials = materials->second;
    const AssetId id = store_->add(std::shared_ptr<const render::RuntimeMesh>(std::move(drawn)));
    meshes_[variant] = id;
    return id;
}

std::size_t Assemblies::mesh_count() const {
    const std::scoped_lock lock(mutex_);
    return meshes_.size();
}

AssemblyModule::AssemblyModule(World& world) {
    world.module<AssemblyModule>();
    world.component<Assembly>()
        .member(&Assembly::root, "root")
        .member(&Assembly::parts, "parts")
        .member(&Assembly::paint, "paint")
        .member(&Assembly::lod, "lod")
        .member(&Assembly::colliders, "colliders")
        .add<Scriptable>();
    world.component<AssemblyInfo>()
        .member(&AssemblyInfo::keys, "keys")
        .member(&AssemblyInfo::parts, "parts")
        .member(&AssemblyInfo::generated, "generated")
        .member(&AssemblyInfo::cache_hits, "cache_hits")
        .member(&AssemblyInfo::triangles, "triangles")
        .member(&AssemblyInfo::size, "size")
        .member(&AssemblyInfo::mass_kg, "mass_kg")
        .member(&AssemblyInfo::build_ms, "build_ms")
        .member(&AssemblyInfo::valid, "valid")
        .member(&AssemblyInfo::errors, "errors")
        .member(&AssemblyInfo::warnings, "warnings")
        .add<Scriptable>();
    world.component<AssemblySocket>()
        .member(&AssemblySocket::slot, "slot")
        .member(&AssemblySocket::kind, "kind")
        .member(&AssemblySocket::size, "size")
        .member(&AssemblySocket::filled, "filled")
        .add<Scriptable>();
    world.component<AssemblyPart>()
        .member(&AssemblyPart::slot, "slot")
        .member(&AssemblyPart::generator, "generator")
        .member(&AssemblyPart::key, "key")
        .member(&AssemblyPart::mirrored, "mirrored")
        .add<Scriptable>();

    auto assemblies = std::make_shared<Assemblies>();
    Services& registry = services(world);
    registry.provide<Assemblies>(*assemblies);
    assemblies->bind(registry.find<render::MeshStore>());

    world.observer<const Assembly>("BuildAssembly").event(OnSet).each([assemblies](Entity e, const Assembly& request) {
        VEACH_ZONE("assembly: build");
        const auto start = std::chrono::steady_clock::now();
        World w = e.world();
        assemblies->bind(services(w).find<render::MeshStore>());
        // The previous build's children go; unchanged parts come back from the cache.
        std::vector<Entity> old;
        e.children([&](Entity c) {
            if (c.has<AssemblyPart>() || c.has<AssemblySocket>()) {
                old.push_back(c);
            }
        });
        for (Entity& c : old) {
            c.destruct();
        }
        AssemblyInfo info;
        auto built = assemblies->build(request);
        auto paint =
            parts::read_paint(request.paint.empty() ? nlohmann::json() : parse_json(request.paint, nlohmann::json()));
        if (!request.paint.empty() && parse_json(request.paint, nlohmann::json()).is_discarded()) {
            paint = std::unexpected(Error{ErrorCode::data_parse_failed,
                                          std::format("Assembly.paint is not JSON: '{}'", request.paint),
                                          R"(Write a paint object: {"base": [0.8, 0.8, 0.78]}.)"});
        }
        if (!built || !paint) {
            const Error& err = !built ? built.error() : paint.error();
            info.errors = err.to_string();
            log::error("assembly", err);
            e.set(info);
            return;
        }
        const parts::Assembled& a = *built;
        info.valid = a.valid();
        info.parts = static_cast<std::uint32_t>(a.parts.size());
        info.generated = a.generated;
        info.cache_hits = a.cache_hits;
        for (const Error& err : a.errors) {
            info.errors += (info.errors.empty() ? "" : "\n") + err.to_string();
            log::error("assembly", err);
        }
        for (const std::string& warning : a.warnings) {
            info.warnings += (info.warnings.empty() ? "" : "\n") + warning;
        }
        math::vec3 lo(1e30f), hi(-1e30f);
        for (const parts::PlacedPart& p : a.parts) {
            const std::string slot = p.slot.empty() ? "root" : p.slot;
            info.keys += std::format("{}{}={:016x}{}", info.keys.empty() ? "" : "\n", slot, p.part->key,
                                     p.mirrored ? " (mirrored)" : "");
            const nature::Model& m = p.part->model;
            const std::uint32_t lod =
                std::min<std::uint32_t>(request.lod, static_cast<std::uint32_t>(m.lods.size() - 1));
            info.triangles += static_cast<std::uint32_t>(m.lods[lod].triangle_count());
            for (int corner = 0; corner < 8; ++corner) {
                const parts::dvec3 q((corner & 1) ? m.bounds_max[0] : m.bounds_min[0],
                                     (corner & 2) ? m.bounds_max[1] : m.bounds_min[1],
                                     (corner & 4) ? m.bounds_max[2] : m.bounds_min[2]);
                const math::vec3 r(p.to_root(q));
                lo = math::min(lo, r);
                hi = math::max(hi, r);
            }
            Entity child = w.entity().child_of(e);
            child.set(Transform{.translation = p.origin, .rotation = to_quat(p.basis)});
            child.set(AssemblyPart{.slot = p.slot,
                                   .generator = p.part->generator,
                                   .key = std::format("{:016x}", p.part->key),
                                   .mirrored = p.mirrored});
            if (services(w).find<render::MeshStore>() != nullptr) {
                auto mesh = assemblies->mesh(*p.part, p.mirrored, request.lod, *paint);
                if (!mesh) {
                    log::error("assembly", mesh.error());
                } else {
                    child.set(RuntimeMeshInstance{*mesh});
                }
            }
        }
        for (const parts::PlacedSocket& s : a.sockets) {
            w.entity()
                .child_of(e)
                .set(Transform{.translation = s.origin, .rotation = to_quat(s.basis)})
                .set(AssemblySocket{.slot = s.slot, .kind = s.kind, .size = s.size, .filled = s.filled});
        }
        if (!a.parts.empty()) {
            info.size = hi - lo;
        }
        info.mass_kg = static_cast<float>(parts::aggregate(a).mass_kg);
        info.build_ms = static_cast<float>(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        e.set(info);
    });
}

}  // namespace veach
