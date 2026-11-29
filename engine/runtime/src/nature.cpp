// Procedural models in a world (veach/runtime/nature.hpp): generation once per key, the MeshStore upload, the scans'
// texture cook and its cache, and the ProceduralModel component.

#include <veach/runtime/nature.hpp>

#include <veach/asset/asset_server.hpp>
#include <veach/asset/scene.hpp>
#include <veach/asset/texture.hpp>
#include <veach/core/env.hpp>
#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>
#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/core/suggest.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/reflection.hpp>
#include <veach/ecs/services.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/render/scene.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <sstream>

namespace veach {

namespace {

/// The wind data of a LOD's vertices (VCH-181, render::MeshData::deform): each vertex's branch chain from the first
/// level down (at most three: the first level, the second, and the vertex's own), so a child bends with every
/// ancestor it is evaluated against and stays attached. The trunk (level 0) is the whole plant's lean. Leaves
/// (branches without a radius) flutter. Empty for models without a hierarchy (rocks).
std::vector<math::vec4> wind_data(const nature::Model& model, const nature::Lod& lod) {
    if (lod.vertex_branch.size() != lod.vertices.size() || model.branches.empty()) {
        return {};
    }
    std::vector<math::vec4> out(lod.vertices.size() * render::deform_per_vertex, math::vec4(0.0f));
    const auto entry = [&](std::size_t b) {
        const nature::Branch& br = model.branches[b];
        const bool leaf = br.radius <= 0.0f && br.level > 0;
        const float phase = static_cast<float>(mix64(b * 0x9E37u + 17u) & 0xFFFFu) / 65536.0f;
        return render::deform_branch(math::vec3(br.origin[0], br.origin[1], br.origin[2]), br.length, phase,
                                     leaf ? 4u : std::min<std::uint32_t>(br.level, 3u));
    };
    for (std::size_t v = 0; v < lod.vertices.size(); ++v) {
        // The chain from the vertex's own branch up to (not including) the trunk.
        std::array<std::size_t, 8> chain{};
        std::size_t depth = 0;
        std::int64_t b = lod.vertex_branch[v];
        while (b >= 0 && static_cast<std::size_t>(b) < model.branches.size() && depth < chain.size()) {
            const nature::Branch& br = model.branches[static_cast<std::size_t>(b)];
            if (br.level == 0) {
                break;
            }
            chain.at(depth++) = static_cast<std::size_t>(b);
            b = br.parent;
        }
        // Keep the first level, the second, and the vertex's own.
        std::array<std::size_t, render::deform_per_vertex> picked{};
        std::size_t count = 0;
        if (depth > 0) {
            picked.at(count++) = chain.at(depth - 1);
        }
        if (depth > 2) {
            picked.at(count++) = chain.at(depth - 2);
        }
        if (depth > 1) {
            picked.at(count++) = chain.at(0);
        }
        for (std::size_t k = 0; k < count; ++k) {
            out[v * render::deform_per_vertex + k] = entry(picked.at(k));
        }
    }
    return out;
}

namespace stdfs = std::filesystem;

/// Bump when the cooked bytes change for the same sources.
constexpr std::uint64_t scan_cook_version = 1;
constexpr std::uint32_t scan_size = 2048;

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::optional<std::string> read_file(const stdfs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream s;
    s << in.rdbuf();
    return std::move(s).str();
}

std::optional<ImageRgba8> load_image(const stdfs::path& path, std::uint32_t size, bool srgb) {
    if (path.empty()) {
        return std::nullopt;
    }
    const auto bytes = read_file(path);
    if (!bytes) {
        return std::nullopt;
    }
    auto image = decode_image(std::as_bytes(std::span(bytes->data(), bytes->size())), path.generic_string());
    if (!image) {
        log::warn("nature", "{}", image.error().message);
        return std::nullopt;
    }
    if (image->width != size || image->height != size) {
        *image = resample_image(*image, size, size, srgb);
    }
    return std::move(*image);
}

struct ScanFiles {
    stdfs::path color, opacity, normal;
};

ScanFiles find_scan(const stdfs::path& folder) {
    ScanFiles f;
    std::error_code ec;
    std::vector<stdfs::path> files;
    for (const auto& entry : stdfs::directory_iterator(folder, ec)) {
        if (entry.is_regular_file()) {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);
    for (const stdfs::path& p : files) {
        const std::string ext = lower(p.extension().string());
        const std::string stem = lower(p.stem().string());
        if (ext != ".jpg" && ext != ".jpeg" && ext != ".png") {
            continue;
        }
        if (stem.ends_with("_albedo") || stem.ends_with("_basecolor") || stem.ends_with("_color")) {
            f.color = p;
        } else if (stem.ends_with("_opacity")) {
            f.opacity = p;
        } else if (stem.ends_with("_normal")) {
            f.normal = p;
        }
    }
    return f;
}

double coverage(const ImageRgba8& image, double scale) {
    std::size_t covered = 0;
    const std::size_t n = std::size_t{image.width} * image.height;
    for (std::size_t i = 0; i < n; ++i) {
        covered += image.pixels[i * 4 + 3] * scale >= 127.5 ? 1 : 0;
    }
    return n == 0 ? 0.0 : static_cast<double>(covered) / static_cast<double>(n);
}

/// Scales a mip's alpha so as much of it passes the 0.5 cutoff as of level 0 (leaves don't thin out with distance).
void keep_coverage(ImageRgba8& image, double target) {
    double lo = 0.5, hi = 8.0;
    for (int i = 0; i < 12; ++i) {
        const double mid = 0.5 * (lo + hi);
        (coverage(image, mid) < target ? lo : hi) = mid;
    }
    const double scale = 0.5 * (lo + hi);
    const std::size_t n = std::size_t{image.width} * image.height;
    for (std::size_t i = 0; i < n; ++i) {
        image.pixels[i * 4 + 3] =
            static_cast<std::uint8_t>(std::min(255.0, std::floor(image.pixels[i * 4 + 3] * scale + 0.5)));
    }
}

TextureAsset cook(ImageRgba8 image, bool srgb, bool cutout, JobSystem* jobs) {
    TextureAsset out;
    out.format = srgb ? TextureFormat::bc7_srgb : TextureFormat::bc7_unorm;
    out.width = image.width;
    out.height = image.height;
    const double target = cutout ? coverage(image, 1.0) : 0.0;
    while (true) {
        out.mips.push_back(encode_bc7(image, srgb, jobs));
        if (image.width == 1 && image.height == 1) {
            break;
        }
        image = halve_image(image, srgb);
        if (cutout) {
            keep_coverage(image, target);
        }
    }
    return out;
}

bool write_file(const stdfs::path& path, const std::string& bytes) {
    std::error_code ec;
    stdfs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

std::uint64_t file_word(const stdfs::path& p) {
    if (p.empty()) {
        return 0;
    }
    std::error_code ec;
    const auto bytes = stdfs::file_size(p, ec);
    const auto time = stdfs::last_write_time(p, ec).time_since_epoch().count();
    return hash(hash_id(p.filename().generic_string()), static_cast<std::uint64_t>(bytes),
                static_cast<std::uint64_t>(time));
}

std::optional<std::uint64_t> parse_seed(const std::string& text) {
    if (text.empty()) {
        return 0;
    }
    std::uint64_t v = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        v = v * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return v;
}

}  // namespace

NatureModels::ScanTextures NatureModels::scan(const std::string& name, bool cutout) {
    if (name.empty()) {
        return {};
    }
    if (const auto it = scans_.find(name); it != scans_.end()) {
        return it->second;
    }
    ScanTextures out;
    const stdfs::path folder = local_assets_ / name;
    std::error_code ec;
    if (!stdfs::is_directory(folder, ec)) {
        log::info("nature", "scan '{}' not found under {}: its procedural look", name, local_assets_.generic_string());
        scans_[name] = out;
        return out;
    }
    VEACH_ZONE("nature: cook scan");
    const ScanFiles files = find_scan(folder);
    const std::uint64_t key = hash(scan_cook_version, hash_id(name), scan_size, cutout ? 1u : 0u,
                                   file_word(files.color), file_word(files.opacity), file_word(files.normal));
    const stdfs::path base = local_assets_ / "cache" / "nature" / std::format("{:016x}", key);
    const auto load = [&](const char* suffix, bool srgb, auto make) -> std::optional<AssetId> {
        const stdfs::path path = base.string() + suffix;
        std::optional<TextureAsset> texture;
        if (const auto bytes = read_file(path)) {
            if (auto t = read_ktx2(*bytes, path.generic_string())) {
                texture = std::move(*t);
            }
        }
        if (!texture) {
            std::optional<ImageRgba8> image = make();
            if (!image) {
                return std::nullopt;
            }
            texture = cook(std::move(*image), srgb, cutout && srgb, jobs_);
            if (!write_file(path, write_ktx2(*texture))) {
                log::warn("nature", "cannot write the scan cache at {}", path.generic_string());
            }
        }
        auto id = store_->add_texture(std::move(*texture));
        if (!id) {
            log::error("nature", id.error());
            return std::nullopt;
        }
        return *id;
    };
    const auto start = std::chrono::steady_clock::now();
    out.color = load("-color.ktx2", true, [&]() -> std::optional<ImageRgba8> {
        auto color = load_image(files.color, scan_size, true);
        if (!color) {
            return std::nullopt;
        }
        const auto opacity = load_image(files.opacity, scan_size, false);
        const std::size_t n = std::size_t{scan_size} * scan_size;
        for (std::size_t i = 0; i < n; ++i) {
            color->pixels[i * 4 + 3] = opacity ? opacity->pixels[i * 4] : std::uint8_t{255};
        }
        return color;
    });
    out.normal = load("-normal.ktx2", false, [&] { return load_image(files.normal, scan_size, false); });
    log::info("nature", "scan '{}': color {}, normal {} ({:.0f} ms)", name, out.color ? "yes" : "no",
              out.normal ? "yes" : "no",
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    scans_[name] = out;
    return out;
}

Result<std::shared_ptr<const NatureEntry>> NatureModels::get(const ProceduralModel& request) {
    std::string generator = request.generator;
    nlohmann::json params = nlohmann::json::object();
    if (!request.preset.empty()) {
        const nature::Preset* preset = nature::find_preset(request.preset);
        if (preset == nullptr) {
            std::vector<std::string> ids;
            for (const nature::Preset& p : nature::presets()) {
                ids.push_back(p.id);
            }
            return make_error(ErrorCode::nature_unknown_generator, std::format("No preset '{}'", request.preset),
                              did_you_mean(request.preset, ids));
        }
        if (generator.empty()) {
            generator = preset->generator;
        }
        params = nlohmann::json::parse(preset->params);
    }
    if (!request.params.empty()) {
        const nlohmann::json overrides = nlohmann::json::parse(request.params, nullptr, false);
        if (overrides.is_discarded() || !overrides.is_object()) {
            return make_error(ErrorCode::data_parse_failed,
                              std::format("ProceduralModel.params is not a JSON object: {}", request.params),
                              R"(Write a JSON object, e.g. {"height_m": 6, "leaves": {"color": [0.3, 0.1, 0.4]}}.)");
        }
        params = nature::merge_params(params, overrides);
    }
    if (generator.empty()) {
        return make_error(ErrorCode::nature_unknown_generator, "ProceduralModel names neither a preset nor a generator",
                          "Set preset (\"veach:oak\") or generator (\"veach:plant@1\").");
    }
    const std::optional<std::uint64_t> seed = parse_seed(request.seed);
    if (!seed) {
        return make_error(ErrorCode::nature_invalid_params,
                          std::format("ProceduralModel.seed '{}' is not a decimal number", request.seed),
                          "Write the seed in decimal digits: \"42\".");
    }
    auto key = generators_.key(generator, params, *seed);
    if (!key) {
        return std::unexpected(key.error());
    }
    const std::scoped_lock lock(mutex_);
    if (const auto it = entries_.find(*key); it != entries_.end()) {
        return it->second;
    }
    VEACH_ZONE("nature: generate");
    const auto start = std::chrono::steady_clock::now();
    auto model = generators_.generate(generator, params, *seed);
    if (!model) {
        return std::unexpected(model.error());
    }
    auto entry = std::make_shared<NatureEntry>();
    entry->key = *key;
    entry->generate_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    entry->model = std::make_shared<const nature::Model>(std::move(*model));
    if (store_ != nullptr) {
        for (const nature::Material& m : entry->model->materials) {
            MaterialAsset asset;
            asset.name = m.name;
            asset.kind = m.kind;
            asset.base_color = math::vec4(m.base_color[0], m.base_color[1], m.base_color[2], m.base_color[3]);
            asset.metallic = m.metallic;
            asset.roughness = m.roughness;
            asset.emissive = math::vec3(m.emissive[0], m.emissive[1], m.emissive[2]);
            asset.custom = math::vec4(m.custom[0], m.custom[1], m.custom[2], m.custom[3]);
            asset.alpha_mode = m.masked ? AlphaMode::mask : AlphaMode::opaque;
            asset.alpha_cutoff = 0.5f;
            asset.double_sided = m.double_sided;
            const ScanTextures textures = scan(m.scan, m.masked);
            asset.base_color_texture = textures.color;
            asset.normal_texture = textures.normal;
            asset.max_anisotropy = textures.color ? 8 : 1;
            entry->materials.push_back(store_->add_material(std::move(asset)));
        }
        for (const nature::Lod& lod : entry->model->lods) {
            render::MeshData data;
            data.vertices.resize(lod.vertices.size());
            static_assert(sizeof(MeshVertex) == sizeof(nature::Vertex));
            std::memcpy(data.vertices.data(), lod.vertices.data(), lod.vertices.size() * sizeof(MeshVertex));
            data.indices = lod.indices;
            data.triangle_slots = lod.triangle_slots;
            data.materials = entry->materials;
            data.deform = wind_data(*entry->model, lod);
            auto id = store_->add(std::move(data));
            if (!id) {
                return std::unexpected(id.error());
            }
            entry->meshes.push_back(*id);
        }
    }
    log::info("nature", "{} seed {}: {} LODs, {} triangles at LOD 0, generated in {:.1f} ms", generator, *seed,
              entry->model->lods.size(), entry->model->lods.empty() ? 0 : entry->model->lods[0].triangle_count(),
              entry->generate_ms);
    entries_[*key] = entry;
    return std::shared_ptr<const NatureEntry>(entry);
}

void NatureModels::clear() {
    const std::scoped_lock lock(mutex_);
    if (store_ != nullptr) {
        for (const auto& [key, entry] : entries_) {
            for (const AssetId& mesh : entry->meshes) {
                (void)store_->remove(mesh);
            }
            for (const AssetId& material : entry->materials) {
                (void)store_->remove_material(material);
            }
        }
    }
    entries_.clear();
}

std::size_t NatureModels::size() const {
    const std::scoped_lock lock(mutex_);
    return entries_.size();
}

NatureModule::NatureModule(World& world) {
    world.module<NatureModule>();
    world.component<ProceduralModel>()
        .member(&ProceduralModel::preset, "preset")
        .member(&ProceduralModel::generator, "generator")
        .member(&ProceduralModel::params, "params")
        .member(&ProceduralModel::seed, "seed")
        .member(&ProceduralModel::lod, "lod")
        .add<Scriptable>();
    world.component<ProceduralModelInfo>()
        .member(&ProceduralModelInfo::key, "key")
        .member(&ProceduralModelInfo::lods, "lods")
        .member(&ProceduralModelInfo::triangles, "triangles")
        .member(&ProceduralModelInfo::vertices, "vertices")
        .member(&ProceduralModelInfo::height_m, "height_m")
        .member(&ProceduralModelInfo::width_m, "width_m")
        .member(&ProceduralModelInfo::error, "error")
        .add<Scriptable>();

    auto models = std::make_shared<NatureModels>();
    Services& registry = services(world);
    if (const auto local = env("VEACH_LOCAL_ASSETS")) {
        models->set_local_assets(*local);
    } else if (const AssetServer* assets = registry.find<AssetServer>()) {
        models->set_local_assets(stdfs::path(assets->root()) / ".." / ".." / "local-assets");
    }
    registry.provide<NatureModels>(*models);
    models->bind(registry.find<render::MeshStore>(), registry.find<JobSystem>());

    world.observer<const ProceduralModel>("DrawProceduralModel")
        .event(OnSet)
        .each([models](Entity e, const ProceduralModel& request) {
            Services& reg = services(e.world());
            models->bind(reg.find<render::MeshStore>(), reg.find<JobSystem>());
            auto entry = models->get(request);
            ProceduralModelInfo info;
            if (!entry) {
                info.error = entry.error().to_string();
                log::error("nature", entry.error());
                e.remove<RuntimeMeshInstance>();
                e.set(info);
                return;
            }
            const NatureEntry& n = **entry;
            const std::size_t lod = std::min<std::size_t>(request.lod, n.model->lods.size() - 1);
            info.key = std::format("{:016x}", n.key);
            info.lods = static_cast<std::uint32_t>(n.model->lods.size());
            info.triangles = static_cast<std::uint32_t>(n.model->lods[lod].triangle_count());
            info.vertices = static_cast<std::uint32_t>(n.model->lods[lod].vertices.size());
            info.height_m = n.model->bounds_max[1] - n.model->bounds_min[1];
            info.width_m = std::max(n.model->bounds_max[0] - n.model->bounds_min[0],
                                    n.model->bounds_max[2] - n.model->bounds_min[2]);
            if (lod < n.meshes.size()) {
                e.set(RuntimeMeshInstance{n.meshes[lod]});
            }
            e.set(info);
        });
}

}  // namespace veach
