#include "plant_lab.hpp"

#include "plant_lab_shaders.hpp"
#include "plant_lab_shaders_materials.hpp"

#include <veach/core/hash.hpp>
#include <veach/render/scene_renderer.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <sstream>
#include <vector>

namespace plant_lab {

namespace {

namespace math = veach::math;
namespace stdfs = std::filesystem;

constexpr float deg = 0.017453292f;

struct Specimen {
    veach::Entity entity;
    std::string label;
    veach::ProceduralModel model;
    math::vec3 position{0.0f};
    float height = 1.0f;
    float width = 1.0f;
};

template <class T>
veach::Entity first_with(veach::World& world) {
    veach::Entity found;
    world.each([&](veach::Entity e, const T&) {
        if (!found.is_valid() || e.id() < found.id()) {
            found = e;
        }
    });
    return found;
}

std::string seed_text(const nlohmann::json& j, std::uint64_t offset) {
    std::uint64_t seed = 0;
    if (j.is_string()) {
        seed = std::strtoull(j.get<std::string>().c_str(), nullptr, 10);
    } else if (j.is_number_unsigned() || j.is_number_integer()) {
        seed = j.get<std::uint64_t>();
    }
    return std::to_string(seed + offset);
}

struct Lab {
    std::vector<Specimen> specimens;
    std::vector<veach::Entity> grass;
    veach::Entity ground;
    stdfs::file_time_type stamp{};
    bool loaded = false;
    std::uint32_t reloads = 0;
    std::uint32_t lod = 0;
    bool grass_shown = true;
    std::string error;
    math::vec3 center{0.0f};
    float extent = 20.0f;
    nlohmann::json grass_spec;
    nlohmann::json ground_spec;

    stdfs::path file_path(veach::World& world, const PlantLab& lab) const {
        const stdfs::path root = veach::services(world).get<veach::AssetServer>().root();
        return root / lab.file;
    }

    void clear(veach::World&) {
        for (Specimen& s : specimens) {
            if (s.entity.is_alive()) {
                s.entity.destruct();
            }
        }
        specimens.clear();
        for (veach::Entity& e : grass) {
            if (e.is_alive()) {
                e.destruct();
            }
        }
        grass.clear();
    }

    /// Reads the specimens file and lays the rows out: each item at its model's width plus a gap, rows by their
    /// deepest item.
    void load(veach::World& world, const PlantLab& lab) {
        error.clear();
        const stdfs::path path = file_path(world, lab);
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            error = std::format("cannot read {}", path.generic_string());
            veach::log::error("plant-lab", "{}", error);
            return;
        }
        std::stringstream text;
        text << in.rdbuf();
        const nlohmann::json j = nlohmann::json::parse(text.str(), nullptr, false, true);
        if (j.is_discarded() || !j.is_object()) {
            error = std::format("{} is not a JSON object", path.generic_string());
            veach::log::error("plant-lab", "{}", error);
            return;
        }
        std::error_code ec;
        stamp = stdfs::last_write_time(path, ec);
        clear(world);
        ++reloads;
        auto& models = veach::services(world).get<veach::NatureModels>();
        const float gap = j.value("gap_m", 3.0f);
        const float row_gap = j.value("row_gap_m", 5.0f);
        float z = 0.0f;
        math::vec3 lo(1e9f), hi(-1e9f);
        for (const nlohmann::json& row : j.value("rows", nlohmann::json::array())) {
            std::vector<Specimen> items;
            for (const nlohmann::json& item : row.value("items", nlohmann::json::array())) {
                const std::uint32_t variants = item.value("variants", 1u);
                for (std::uint32_t v = 0; v < std::max(1u, variants); ++v) {
                    Specimen s;
                    s.model.preset = item.value("preset", "");
                    s.model.generator = item.value("generator", "");
                    if (item.contains("params")) {
                        s.model.params =
                            item["params"].is_string() ? item["params"].get<std::string>() : item["params"].dump();
                    }
                    s.model.seed = seed_text(item.value("seed", nlohmann::json(0)), v);
                    s.model.lod = item.value("lod", lod);
                    s.label = item.value("label", s.model.preset.empty() ? s.model.generator : s.model.preset);
                    if (variants > 1) {
                        s.label += std::format(" #{}", v + 1);
                    }
                    auto entry = models.get(s.model);
                    if (!entry) {
                        error = entry.error().to_string();
                        veach::log::error("plant-lab", "{}: {}", s.label, entry.error());
                        continue;
                    }
                    const auto& m = *(*entry)->model;
                    s.height = m.bounds_max[1] - m.bounds_min[1];
                    s.width = std::max(m.bounds_max[0] - m.bounds_min[0], m.bounds_max[2] - m.bounds_min[2]);
                    items.push_back(std::move(s));
                }
            }
            float total = 0.0f, depth = 0.0f;
            for (const Specimen& s : items) {
                total += s.width;
                depth = std::max(depth, s.width);
            }
            total += gap * static_cast<float>(items.size() > 0 ? items.size() - 1 : 0);
            float x = -0.5f * total;
            z -= 0.5f * depth;
            for (Specimen& s : items) {
                s.position = math::vec3(x + 0.5f * s.width, 0.0f, z);
                x += s.width + gap;
                lo = math::min(lo, s.position - math::vec3(0.5f * s.width, 0.0f, 0.5f * s.width));
                hi = math::max(hi, s.position + math::vec3(0.5f * s.width, s.height, 0.5f * s.width));
                s.entity = world.entity()
                               .set(veach::Transform{math::dvec3(s.position), math::quat(1.0f, 0.0f, 0.0f, 0.0f),
                                                     math::vec3(1.0f)})
                               .set(s.model);
                specimens.push_back(std::move(s));
            }
            z -= 0.5f * depth + row_gap;
        }
        if (!specimens.empty()) {
            center = 0.5f * (lo + hi);
            center.y = 0.0f;
            extent = std::max(math::length(hi - lo) * 0.5f, 2.0f);
        }
        grass_spec = j.value("grass", nlohmann::json::object());
        ground_spec = j.value("ground", nlohmann::json::object());
        spawn_grass(world);
        loaded = true;
        veach::log::info("plant-lab", "{} specimens from {} (reload {})", specimens.size(), lab.file, reloads);
    }

    /// Ground cover around the rows: hashed positions, a few seeds of one preset, kept off the specimens' trunks.
    void spawn_grass(veach::World& world) {
        for (veach::Entity& e : grass) {
            if (e.is_alive()) {
                e.destruct();
            }
        }
        grass.clear();
        if (!grass_shown || grass_spec.is_null() || grass_spec.empty()) {
            return;
        }
        const std::uint32_t count = grass_spec.value("count", 2000u);
        const float radius = grass_spec.value("radius_m", extent + 10.0f);
        const std::uint32_t variants = std::max(1u, grass_spec.value("variants", 4u));
        veach::ProceduralModel model;
        model.preset = grass_spec.value("preset", "veach:meadow");
        model.generator = grass_spec.value("generator", "");
        if (grass_spec.contains("params")) {
            model.params = grass_spec["params"].dump();
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            const float a = veach::unit_float(veach::hash(7, i, 1)) * 6.2831853f;
            const float r = radius * std::sqrt(veach::unit_float(veach::hash(7, i, 2)));
            const math::vec3 p = center + math::vec3(r * std::cos(a), 0.0f, r * std::sin(a));
            bool blocked = false;
            for (const Specimen& s : specimens) {
                const math::vec3 d = p - s.position;
                blocked = blocked || (d.x * d.x + d.z * d.z) < 0.5f;
            }
            if (blocked) {
                continue;
            }
            model.seed = std::to_string(i % variants);
            const float yaw = veach::unit_float(veach::hash(7, i, 3)) * 6.2831853f;
            const float scale = 0.7f + 0.6f * veach::unit_float(veach::hash(7, i, 4));
            grass.push_back(
                world.entity()
                    .set(veach::Transform{math::dvec3(p), math::angleAxis(yaw, math::vec3(0.0f, 1.0f, 0.0f)),
                                          math::vec3(scale)})
                    .set(model));
        }
    }

    void make_ground(veach::World& world, const nlohmann::json& spec) {
        auto* store = veach::services(world).find<veach::render::MeshStore>();
        if (store == nullptr || ground.is_valid()) {
            return;
        }
        auto& models = veach::services(world).get<veach::NatureModels>();
        const float size = 20000.0f;
        const float tile = spec.value("tile_m", 3.0f);
        veach::MaterialAsset m;
        m.name = "ground";
        const auto color = spec.value("color", std::vector<float>{0.09f, 0.075f, 0.05f});
        m.base_color = math::vec4(color.at(0), color.at(1), color.at(2), 1.0f);
        m.metallic = 0.0f;
        m.roughness = 0.95f;
        const auto textures = models.scan(spec.value("scan", ""), false);
        if (textures.color) {
            m.base_color = math::vec4(1.0f);
            m.base_color_texture = textures.color;
            m.normal_texture = textures.normal;
            m.max_anisotropy = 8;
        }
        const veach::AssetId material = store->add_material(m);
        veach::render::MeshData data;
        data.materials = {material};
        const float h = 0.5f * size;
        for (int k = 0; k < 4; ++k) {
            const float x = (k & 1) ? h : -h;
            const float z = (k & 2) ? h : -h;
            veach::MeshVertex v;
            v.position = {x, 0.0f, z};
            v.normal = {0.0f, 1.0f, 0.0f};
            v.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
            v.uv = {x / tile, z / tile};
            data.vertices.push_back(v);
        }
        data.indices = {0, 2, 1, 1, 2, 3};
        auto id = store->add(std::move(data));
        if (!id) {
            veach::log::error("plant-lab", id.error());
            return;
        }
        ground = world.entity("ground").set(veach::Transform{}).set(veach::RuntimeMeshInstance{*id});
    }
};

}  // namespace

PlantLabModule::PlantLabModule(veach::World& world) {
    world.module<PlantLabModule>();
    world.component<PlantLab>()
        .member(&PlantLab::file, "file")
        .member(&PlantLab::live, "live")
        .member(&PlantLab::hour, "hour")
        .member(&PlantLab::focus, "focus")
        .member(&PlantLab::lod, "lod")
        .member(&PlantLab::grass, "grass")
        .add<veach::Scriptable>();
    world.component<PlantLabCamera>()
        .member(&PlantLabCamera::yaw, "yaw")
        .member(&PlantLabCamera::pitch, "pitch")
        .member(&PlantLabCamera::distance, "distance")
        .add<veach::Scriptable>();
    world.component<PlantLabReadout>()
        .member(&PlantLabReadout::specimens, "specimens")
        .member(&PlantLabReadout::focus, "focus")
        .member(&PlantLabReadout::triangles, "triangles")
        .member(&PlantLabReadout::reloads, "reloads")
        .member(&PlantLabReadout::error, "error")
        .add<veach::Scriptable>();

    using K = veach::Key;
    for (const auto& [name, key] : std::initializer_list<std::pair<std::string_view, K>>{{"lab_left", K::left},
                                                                                         {"lab_right", K::right},
                                                                                         {"lab_up", K::up},
                                                                                         {"lab_down", K::down},
                                                                                         {"lab_in", K::e},
                                                                                         {"lab_out", K::q},
                                                                                         {"lab_next", K::n},
                                                                                         {"lab_previous", K::b},
                                                                                         {"lab_overview", K::digit0},
                                                                                         {"lab_lod", K::l},
                                                                                         {"lab_grass", K::g},
                                                                                         {"lab_reload", K::r},
                                                                                         {"lab_drag", K::mouse_left}}) {
        veach::bind_action(world, name, key);
    }
    veach::bind_axis(world, "lab_mouse_x", {.source = veach::Axis::mouse_x, .sensitivity = 1.0f});
    veach::bind_axis(world, "lab_mouse_y", {.source = veach::Axis::mouse_y, .sensitivity = 1.0f});
    veach::bind_axis(world, "lab_wheel", {.source = veach::Axis::mouse_wheel_y, .sensitivity = 1.0f});

    if (auto* renderer = veach::services(world).find<veach::render::Renderer>()) {
        renderer->add_feature(std::make_unique<veach::render::SceneRenderer>(
            veach::render::SceneShaders{plant_lab_shaders::path_tracer(), plant_lab_shaders::realtime_visibility(),
                                        plant_lab_shaders::realtime_shade_bins()},
            plant_lab_shaders::material_kinds, veach::services(world).get<veach::AssetServer>()));
    }

    auto lab = std::make_shared<Lab>();
    world.system("PlantLabStep").kind<veach::phase::Simulation>().immediate().run([lab](veach::Iter& it) {
        veach::World w = it.world();
        veach::Entity lab_entity = first_with<PlantLab>(w);
        if (!lab_entity.is_valid()) {
            lab_entity = w.entity("lab").set(PlantLab{});
        }
        veach::Entity cam_entity = first_with<PlantLabCamera>(w);
        if (!cam_entity.is_valid()) {
            cam_entity = w.entity("camera").set(PlantLabCamera{});
        }
        PlantLab settings = lab_entity.get<PlantLab>();
        PlantLabCamera cam = cam_entity.get<PlantLabCamera>();
        const PlantLab before = settings;
        const PlantLabCamera cam_before = cam;

        // Keys and the mouse.
        const auto down = [&](std::string_view a) {
            return veach::action_down(w, a) ? 1.0f : 0.0f;
        };
        cam.yaw += (down("lab_right") - down("lab_left")) * 1.5f;
        cam.pitch = std::clamp(cam.pitch + (down("lab_up") - down("lab_down")) * 1.0f, -89.0f, 20.0f);
        if (veach::action_down(w, "lab_drag")) {
            cam.yaw += veach::axis_value(w, "lab_mouse_x") * 0.25f;
            cam.pitch = std::clamp(cam.pitch - veach::axis_value(w, "lab_mouse_y") * 0.25f, -89.0f, 20.0f);
        }
        const std::size_t n = lab->specimens.size();
        const auto focus_size = [&]() {
            if (settings.focus == 0 || settings.focus > n) {
                return lab->extent;
            }
            const Specimen& s = lab->specimens[settings.focus - 1];
            return std::max(s.height, s.width) * 0.6f + 0.3f;
        };
        const float zoom = down("lab_in") - down("lab_out") + veach::axis_value(w, "lab_wheel") * 3.0f;
        if (cam.distance > 0.0f) {
            cam.distance = std::clamp(cam.distance * (1.0f - 0.02f * zoom), 0.3f, 2000.0f);
        }
        if (veach::action_pressed(w, "lab_next") && n > 0) {
            settings.focus = settings.focus % static_cast<std::uint32_t>(n) + 1;
            cam.distance = 0.0f;
        }
        if (veach::action_pressed(w, "lab_previous") && n > 0) {
            settings.focus = settings.focus <= 1 ? static_cast<std::uint32_t>(n) : settings.focus - 1;
            cam.distance = 0.0f;
        }
        if (veach::action_pressed(w, "lab_overview")) {
            settings.focus = 0;
            cam.distance = 0.0f;
        }
        if (veach::action_pressed(w, "lab_lod")) {
            settings.lod = (settings.lod + 1) % 4;
        }
        if (veach::action_pressed(w, "lab_grass")) {
            settings.grass = !settings.grass;
        }
        const bool reload = veach::action_pressed(w, "lab_reload");

        // The file: on start, on R, and when it changes (checked every half second of frames).
        bool changed = !lab->loaded || reload;
        const auto frame = w.get<veach::Time>().frame;
        if (!changed && settings.live && frame % 30 == 0) {
            std::error_code ec;
            const auto stamp = stdfs::last_write_time(lab->file_path(w, settings), ec);
            changed = !ec && stamp != lab->stamp;
        }
        if (settings.lod != lab->lod) {
            lab->lod = settings.lod;
            for (Specimen& s : lab->specimens) {
                s.model.lod = settings.lod;  // L overrides the file's per-item LODs
                s.entity.set(s.model);
            }
        }
        if (changed || settings.file != before.file) {
            lab->lod = settings.lod;
            lab->grass_shown = settings.grass;
            lab->load(w, settings);
            lab->make_ground(w, lab->ground_spec);
        } else if (settings.grass != lab->grass_shown) {
            lab->grass_shown = settings.grass;
            lab->spawn_grass(w);
        }

        // The sun and the camera (a distance of 0 frames the focus, once the specimens are known).
        if (cam.distance <= 0.0f && lab->loaded) {
            cam.distance = focus_size() * (settings.focus == 0 ? 1.35f : 2.2f);
        }
        veach::Entity sky = w.lookup("sky");
        if (!sky.is_valid()) {
            sky =
                w.entity("sky").set(veach::Sky{.time_of_day = settings.hour, .latitude = 40.0f, .day_of_year = 200.0f});
        } else if (sky.get<veach::Sky>().time_of_day != settings.hour) {
            veach::Sky s = sky.get<veach::Sky>();
            s.time_of_day = settings.hour;
            sky.set(s);
        }
        math::vec3 target = lab->center + math::vec3(0.0f, 1.5f, 0.0f);
        std::string focus_label = "overview";
        if (settings.focus > 0 && settings.focus <= n) {
            const Specimen& s = lab->specimens[settings.focus - 1];
            target = s.position + math::vec3(0.0f, s.height * 0.45f, 0.0f);
            focus_label = s.label;
        }
        const math::quat rotation = math::angleAxis(-cam.yaw * deg, math::vec3(0.0f, 1.0f, 0.0f)) *
                                    math::angleAxis(cam.pitch * deg, math::vec3(1.0f, 0.0f, 0.0f));
        const math::vec3 forward = rotation * math::vec3(0.0f, 0.0f, -1.0f);
        math::vec3 eye = target - forward * cam.distance;
        eye.y = std::max(eye.y, 0.15f);
        veach::Entity view = w.lookup("view");
        if (!view.is_valid()) {
            view = w.entity("view").set(
                veach::Camera{.fov_y = 50.0f * deg, .near_plane = 0.05f, .active = true, .ev100 = 14.0f});
        }
        view.set(veach::Transform{math::dvec3(eye), rotation, math::vec3(1.0f)});

        if (std::memcmp(&cam, &cam_before, sizeof(PlantLabCamera)) != 0) {
            cam_entity.set(cam);
        }
        if (settings.focus != before.focus || settings.lod != before.lod || settings.grass != before.grass) {
            lab_entity.set(settings);
        }
        PlantLabReadout readout;
        readout.specimens = static_cast<std::uint32_t>(n);
        readout.focus = focus_label;
        for (const Specimen& s : lab->specimens) {
            if (const auto* info = s.entity.try_get<veach::ProceduralModelInfo>()) {
                readout.triangles += info->triangles;
            }
        }
        readout.reloads = lab->reloads;
        readout.error = lab->error;
        lab_entity.set(readout);
    });
}

void import_modules(veach::Engine& engine) {
    engine.import<veach::NatureModule>();
    engine.import<PlantLabModule>();
}

}  // namespace plant_lab
