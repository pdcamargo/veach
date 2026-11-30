#include "ship_lab.hpp"

#include "ship_lab_shaders.hpp"
#include "ship_lab_shaders_materials.hpp"

#include <veach/render/scene_renderer.hpp>
#include <veach/space/ship_module.hpp>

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

namespace ship_lab {

namespace {

namespace math = veach::math;
namespace space = veach::space;
namespace parts = veach::parts;
namespace stdfs = std::filesystem;

constexpr float deg = 0.017453292f;

struct Specimen {
    veach::Entity entity;
    std::string label;
    space::ShipRecord record;
    std::uint64_t seed = 0;  ///< what space:ship@1 was asked for (0 for a written record)
    math::vec3 position{0.0f};
    math::vec3 lo{0.0f}, hi{0.0f};  ///< bounds in ship space
    std::string pose = "landed";    ///< ShipArticulation's mode: landed, hover (held hover_m up), flight
    float hover_m = 0.0f;
};

/// The entity named `name` when it holds a T (the lab's and the scripts' own), else the first with a T.
template <class T>
veach::Entity first_with(veach::World& world, const char* name) {
    if (veach::Entity named = world.lookup(name); named.is_valid() && named.template has<T>()) {
        return named;
    }
    veach::Entity found;
    world.each([&](veach::Entity e, const T&) {
        if (!found.is_valid() || e.id() < found.id()) {
            found = e;
        }
    });
    return found;
}

std::uint64_t seed_of(const nlohmann::json& j) {
    if (j.is_string()) {
        return std::strtoull(j.get<std::string>().c_str(), nullptr, 10);
    }
    if (j.is_number_unsigned() || j.is_number_integer()) {
        return j.get<std::uint64_t>();
    }
    return 0;
}

/// The bounds of an assembled record (ship space).
bool bounds(veach::World& world, const space::ShipRecord& record, math::vec3& lo, math::vec3& hi, std::string& error) {
    auto& assemblies = veach::services(world).get<veach::Assemblies>();
    const space::ShipCheck check = space::check_ship(record, assemblies.generators(), assemblies.cache());
    if (!check.assembled) {
        error = check.errors.empty() ? "cannot assemble" : check.errors.front().to_string();
        return false;
    }
    if (!check.valid()) {
        error = check.errors.front().to_string();
    }
    lo = math::vec3(1e30f);
    hi = math::vec3(-1e30f);
    for (const parts::PlacedPart& p : check.assembled->parts) {
        const auto& m = p.part->model;
        for (int c = 0; c < 8; ++c) {
            const parts::dvec3 q((c & 1) ? m.bounds_max[0] : m.bounds_min[0],
                                 (c & 2) ? m.bounds_max[1] : m.bounds_min[1],
                                 (c & 4) ? m.bounds_max[2] : m.bounds_min[2]);
            const math::vec3 r(p.to_root(q));
            lo = math::min(lo, r);
            hi = math::max(hi, r);
        }
    }
    return true;
}

/// The slots a lab user can select: the hull, then every slot with a part of its own.
std::vector<space::ShipPart*> editable(space::ShipRecord& r) {
    std::vector<space::ShipPart*> out{&r.hull};
    for (space::ShipPart& p : r.slots) {
        if (p.mirror.empty()) {
            out.push_back(&p);
        }
    }
    return out;
}

struct Lab {
    std::vector<Specimen> specimens;
    veach::Entity ground;
    stdfs::file_time_type stamp{};
    bool loaded = false;
    std::uint32_t reloads = 0;
    std::uint32_t lod = 0;
    std::uint32_t framed = 0;  ///< the focus the camera last framed
    std::string error;
    math::vec3 center{0.0f};
    float extent = 20.0f;
    nlohmann::json ground_spec;

    stdfs::path file_path(veach::World& world, const ShipLab& lab) const {
        return stdfs::path(veach::services(world).get<veach::AssetServer>().root()) / lab.file;
    }

    void clear() {
        for (Specimen& s : specimens) {
            if (s.entity.is_alive()) {
                s.entity.destruct();
            }
        }
        specimens.clear();
    }

    /// Places a specimen's entity so its lowest point (its gear) touches the ground.
    void place(veach::World& world, Specimen& s) {
        std::string problem;
        if (!bounds(world, s.record, s.lo, s.hi, problem)) {
            error = problem;
        } else if (!problem.empty()) {
            error = std::format("{}: {}", s.label, problem);
        }
        const math::vec3 at(s.position.x, -s.lo.y + (s.pose == "landed" ? 0.0f : s.hover_m), s.position.z);
        if (!s.entity.is_valid() || !s.entity.is_alive()) {
            s.entity = world.entity();
        }
        s.entity.set(veach::Transform{math::dvec3(at), math::quat(1.0f, 0.0f, 0.0f, 0.0f), math::vec3(1.0f)});
        s.entity.set(space::ship_component(s.record));
        space::ShipArticulation pose = s.entity.has<space::ShipArticulation>() ? s.entity.get<space::ShipArticulation>()
                                                                               : space::ShipArticulation{};
        pose.mode = s.pose;
        s.entity.set(pose);
        if (lod != 0) {
            veach::Assembly assembly = s.entity.get<veach::Assembly>();
            assembly.lod = lod;
            s.entity.set(assembly);
        }
    }

    void load(veach::World& world, const ShipLab& lab) {
        error.clear();
        const stdfs::path path = file_path(world, lab);
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            error = std::format("cannot read {}", path.generic_string());
            veach::log::error("ship-lab", "{}", error);
            return;
        }
        std::stringstream text;
        text << in.rdbuf();
        const nlohmann::json j = nlohmann::json::parse(text.str(), nullptr, false, true);
        if (j.is_discarded() || !j.is_object()) {
            error = std::format("{} is not a JSON object", path.generic_string());
            veach::log::error("ship-lab", "{}", error);
            return;
        }
        std::error_code ec;
        stamp = stdfs::last_write_time(path, ec);
        clear();
        ++reloads;
        const float gap = j.value("gap_m", 5.0f);
        const float row_gap = j.value("row_gap_m", 7.0f);
        float z = 0.0f;
        math::vec3 lo(1e9f), hi(-1e9f);
        for (const nlohmann::json& row : j.value("rows", nlohmann::json::array())) {
            std::vector<Specimen> items;
            for (const nlohmann::json& item : row.value("items", nlohmann::json::array())) {
                const std::uint32_t variants = std::max(1u, item.value("variants", 1u));
                for (std::uint32_t v = 0; v < variants; ++v) {
                    Specimen s;
                    if (item.contains("record")) {
                        auto r = space::parse_ship_record(item["record"]);
                        if (!r) {
                            error = r.error().to_string();
                            veach::log::error("ship-lab", r.error());
                            continue;
                        }
                        s.record = std::move(*r);
                        s.label = item.value("label", s.record.type);
                    } else {
                        const std::string type = item.value("type", "space:fighter");
                        const std::string style = item.value("style", "space:style.industrial@1");
                        s.seed = seed_of(item.value("seed", nlohmann::json(1))) + v;
                        auto r = space::generate_ship(type, style, s.seed);
                        if (!r) {
                            error = r.error().to_string();
                            veach::log::error("ship-lab", r.error());
                            continue;
                        }
                        s.record = std::move(*r);
                        s.label = item.value("label", std::format("{} {} #{}", type, style, s.seed));
                    }
                    s.pose = item.value("pose", std::string("landed"));
                    s.hover_m = item.value("hover_m", 4.0f);
                    std::string problem;
                    bounds(world, s.record, s.lo, s.hi, problem);
                    items.push_back(std::move(s));
                }
            }
            float total = 0.0f, depth = 0.0f;
            for (const Specimen& s : items) {
                total += s.hi.x - s.lo.x;
                depth = std::max(depth, s.hi.z - s.lo.z);
            }
            total += gap * static_cast<float>(items.empty() ? 0 : items.size() - 1);
            float x = -0.5f * total;
            z -= 0.5f * depth;
            for (Specimen& s : items) {
                const float w = s.hi.x - s.lo.x;
                // Laid out to be read from the front (ships face -Z): the first row nearest, items left to right.
                s.position = math::vec3(-x - w - s.lo.x, 0.0f, -z - 0.5f * (s.lo.z + s.hi.z));
                x += w + gap;
                place(world, s);
                lo = math::min(lo, s.position + math::vec3(s.lo.x, 0.0f, s.lo.z));
                hi = math::max(hi, s.position + math::vec3(s.hi.x, s.hi.y - s.lo.y, s.hi.z));
                specimens.push_back(std::move(s));
            }
            z -= 0.5f * depth + row_gap;
        }
        if (!specimens.empty()) {
            center = 0.5f * (lo + hi);
            center.y = 0.0f;
            extent = std::max(math::length(hi - lo) * 0.5f, 4.0f);
        }
        ground_spec = j.value("ground", nlohmann::json::object());
        loaded = true;
        veach::log::info("ship-lab", "{} ships from {} (reload {})", specimens.size(), lab.file, reloads);
    }

    void make_ground(veach::World& world) {
        auto* store = veach::services(world).find<veach::render::MeshStore>();
        if (store == nullptr || ground.is_valid()) {
            return;
        }
        veach::MaterialAsset m;
        m.name = "ground";
        const auto color = ground_spec.value("color", std::vector<float>{0.16f, 0.155f, 0.15f});
        m.base_color = math::vec4(color.at(0), color.at(1), color.at(2), 1.0f);
        m.metallic = 0.0f;
        m.roughness = 0.9f;
        const veach::AssetId material = store->add_material(m);
        veach::render::MeshData data;
        data.materials = {material};
        const float h = 10000.0f;
        for (int k = 0; k < 4; ++k) {
            const float x = (k & 1) ? h : -h;
            const float zz = (k & 2) ? h : -h;
            veach::MeshVertex v;
            v.position = {x, 0.0f, zz};
            v.normal = {0.0f, 1.0f, 0.0f};
            v.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
            v.uv = {x, zz};
            data.vertices.push_back(v);
        }
        data.indices = {0, 2, 1, 1, 2, 3};
        auto id = store->add(std::move(data));
        if (!id) {
            veach::log::error("ship-lab", id.error());
            return;
        }
        ground = world.entity("ground").set(veach::Transform{}).set(veach::RuntimeMeshInstance{*id});
    }

    /// Applies an edit to the focused ship's record and rebuilds it.
    void edit(veach::World& world, std::size_t index, space::ShipRecord record) {
        Specimen& s = specimens.at(index);
        s.record = std::move(record);
        place(world, s);
    }
};

}  // namespace

ShipLabModule::ShipLabModule(veach::World& world) {
    world.module<ShipLabModule>();
    world.import<space::ShipModule>();
    world.component<ShipLab>()
        .member(&ShipLab::file, "file")
        .member(&ShipLab::live, "live")
        .member(&ShipLab::hour, "hour")
        .member(&ShipLab::focus, "focus")
        .member(&ShipLab::lod, "lod")
        .member(&ShipLab::slot, "slot")
        .member(&ShipLab::param, "param")
        .add<veach::Scriptable>();
    world.component<ShipLabCamera>()
        .member(&ShipLabCamera::yaw, "yaw")
        .member(&ShipLabCamera::pitch, "pitch")
        .member(&ShipLabCamera::distance, "distance")
        .add<veach::Scriptable>();
    world.component<ShipLabReadout>()
        .member(&ShipLabReadout::ships, "ships")
        .member(&ShipLabReadout::focus, "focus")
        .member(&ShipLabReadout::slot, "slot")
        .member(&ShipLabReadout::param, "param")
        .member(&ShipLabReadout::triangles, "triangles")
        .member(&ShipLabReadout::reloads, "reloads")
        .member(&ShipLabReadout::error, "error")
        .add<veach::Scriptable>();

    using K = veach::Key;
    for (const auto& [name, key] : std::initializer_list<std::pair<std::string_view, K>>{
             {"lab_left", K::left},   {"lab_right", K::right}, {"lab_up", K::up},
             {"lab_down", K::down},   {"lab_in", K::e},        {"lab_out", K::q},
             {"lab_next", K::n},      {"lab_previous", K::b},  {"lab_overview", K::digit0},
             {"lab_lod", K::l},       {"lab_reload", K::r},    {"lab_drag", K::mouse_left},
             {"lab_type", K::t},      {"lab_style", K::y},     {"lab_seed_up", K::s},
             {"lab_seed_down", K::a}, {"lab_slot", K::tab},    {"lab_swap", K::x},
             {"lab_param", K::p},     {"lab_tune_up", K::k},   {"lab_tune_down", K::j}}) {
        veach::bind_action(world, name, key);
    }
    veach::bind_axis(world, "lab_mouse_x", {.source = veach::Axis::mouse_x, .sensitivity = 1.0f});
    veach::bind_axis(world, "lab_mouse_y", {.source = veach::Axis::mouse_y, .sensitivity = 1.0f});
    veach::bind_axis(world, "lab_wheel", {.source = veach::Axis::mouse_wheel_y, .sensitivity = 1.0f});

    if (auto* renderer = veach::services(world).find<veach::render::Renderer>()) {
        renderer->add_feature(std::make_unique<veach::render::SceneRenderer>(
            veach::render::SceneShaders{ship_lab_shaders::path_tracer(), ship_lab_shaders::realtime_visibility(),
                                        ship_lab_shaders::realtime_shade_bins()},
            ship_lab_shaders::material_kinds, veach::services(world).get<veach::AssetServer>()));
    }

    auto lab = std::make_shared<Lab>();
    world.system("ShipLabStep").kind<veach::phase::Simulation>().immediate().run([lab](veach::Iter& it) {
        veach::World w = it.world();
        veach::Entity lab_entity = first_with<ShipLab>(w, "lab");
        if (!lab_entity.is_valid()) {
            lab_entity = w.entity("lab").set(ShipLab{});
        }
        veach::Entity cam_entity = first_with<ShipLabCamera>(w, "camera");
        if (!cam_entity.is_valid()) {
            cam_entity = w.entity("camera").set(ShipLabCamera{});
        }
        ShipLab settings = lab_entity.get<ShipLab>();
        ShipLabCamera cam = cam_entity.get<ShipLabCamera>();
        const ShipLab before = settings;
        const ShipLabCamera cam_before = cam;

        const auto down = [&](std::string_view a) {
            return veach::action_down(w, a) ? 1.0f : 0.0f;
        };
        const auto pressed = [&](std::string_view a) {
            return veach::action_pressed(w, a);
        };
        cam.yaw += (down("lab_right") - down("lab_left")) * 1.5f;
        cam.pitch = std::clamp(cam.pitch + (down("lab_up") - down("lab_down")) * 1.0f, -89.0f, 30.0f);
        if (veach::action_down(w, "lab_drag")) {
            cam.yaw += veach::axis_value(w, "lab_mouse_x") * 0.25f;
            cam.pitch = std::clamp(cam.pitch - veach::axis_value(w, "lab_mouse_y") * 0.25f, -89.0f, 30.0f);
        }
        std::size_t n = lab->specimens.size();
        const float zoom = down("lab_in") - down("lab_out") + veach::axis_value(w, "lab_wheel") * 3.0f;
        if (cam.distance > 0.0f) {
            cam.distance = std::clamp(cam.distance * (1.0f - 0.02f * zoom), 0.5f, 3000.0f);
        }
        if (pressed("lab_next") && n > 0) {
            settings.focus = settings.focus % static_cast<std::uint32_t>(n) + 1;
            settings.slot = settings.param = 0;
            cam.distance = 0.0f;
        }
        if (pressed("lab_previous") && n > 0) {
            settings.focus = settings.focus <= 1 ? static_cast<std::uint32_t>(n) : settings.focus - 1;
            settings.slot = settings.param = 0;
            cam.distance = 0.0f;
        }
        if (pressed("lab_overview")) {
            settings.focus = 0;
            cam.distance = 0.0f;
        }
        if (pressed("lab_lod")) {
            settings.lod = (settings.lod + 1) % 4;
        }
        const bool reload = pressed("lab_reload");

        bool changed = !lab->loaded || reload;
        const auto frame = w.get<veach::Time>().frame;
        if (!changed && settings.live && frame % 30 == 0) {
            std::error_code ec;
            const auto stamp = stdfs::last_write_time(lab->file_path(w, settings), ec);
            changed = !ec && stamp != lab->stamp;
        }
        if (changed || settings.file != before.file) {
            lab->lod = settings.lod;
            lab->load(w, settings);
            lab->make_ground(w);
        } else if (settings.lod != lab->lod) {
            lab->lod = settings.lod;
            for (Specimen& s : lab->specimens) {
                veach::Assembly a = s.entity.get<veach::Assembly>();
                a.lod = settings.lod;
                s.entity.set(a);
            }
        }

        n = lab->specimens.size();

        // Edits on the focused ship.
        std::string slot_text, param_text;
        if (settings.focus > 0 && settings.focus <= lab->specimens.size()) {
            const std::size_t index = settings.focus - 1;
            Specimen& s = lab->specimens[index];
            const auto regenerate = [&](const std::string& type, const std::string& style, std::uint64_t seed) {
                auto r = space::generate_ship(type, style, seed);
                if (!r) {
                    lab->error = r.error().to_string();
                    return;
                }
                s.seed = seed;
                s.label = std::format("{} {} #{}", type, style, seed);
                lab->edit(w, index, std::move(*r));
            };
            if (pressed("lab_type")) {
                const auto all = space::ship_types();
                const auto at = std::ranges::find(all, s.record.type);
                const std::size_t next =
                    at == all.end() ? 0 : (static_cast<std::size_t>(at - all.begin()) + 1) % all.size();
                regenerate(all[next], s.record.style, std::max<std::uint64_t>(s.seed, 1));
            }
            if (pressed("lab_style")) {
                const auto all = space::style_families();
                const auto at = std::ranges::find(all, s.record.style);
                const std::size_t next =
                    at == all.end() ? 0 : (static_cast<std::size_t>(at - all.begin()) + 1) % all.size();
                regenerate(s.record.type, all[next], std::max<std::uint64_t>(s.seed, 1));
            }
            if (pressed("lab_seed_up")) {
                regenerate(s.record.type, s.record.style, s.seed + 1);
            }
            if (pressed("lab_seed_down") && s.seed > 0) {
                regenerate(s.record.type, s.record.style, s.seed - 1);
            }
            space::ShipRecord record = s.record;
            std::vector<space::ShipPart*> slots = editable(record);
            if (pressed("lab_slot")) {
                settings.slot = (settings.slot + 1) % static_cast<std::uint32_t>(slots.size());
                settings.param = 0;
            }
            settings.slot = std::min(settings.slot, static_cast<std::uint32_t>(slots.size() - 1));
            space::ShipPart& part = *slots[settings.slot];
            const auto& assemblies = veach::services(w).get<veach::Assemblies>();
            const parts::Generator* g = assemblies.generators().find(part.generator);
            std::vector<const parts::ParamSpec*> numbers;
            if (g != nullptr) {
                for (const parts::ParamSpec& p : g->params) {
                    if (p.kind == parts::ParamSpec::Kind::number) {
                        numbers.push_back(&p);
                    }
                }
            }
            bool dirty = false;
            if (pressed("lab_swap")) {
                part.seed += 1;
                dirty = true;
            }
            if (pressed("lab_param") && !numbers.empty()) {
                settings.param = (settings.param + 1) % static_cast<std::uint32_t>(numbers.size());
            }
            if (!numbers.empty()) {
                settings.param = std::min(settings.param, static_cast<std::uint32_t>(numbers.size() - 1));
                const parts::ParamSpec& p = *numbers[settings.param];
                const double step = (p.hi - p.lo) * 0.1;
                double value =
                    part.params.contains(p.key) ? part.params[p.key].get<double>() : p.fallback.get<double>();
                const double tune = (pressed("lab_tune_up") ? 1.0 : 0.0) - (pressed("lab_tune_down") ? 1.0 : 0.0);
                if (tune != 0.0) {
                    value = std::clamp(value + tune * step, p.lo, p.hi);
                    part.params[p.key] = value;
                    dirty = true;
                }
                param_text = std::format("{} = {:.3g} ({} .. {})", p.key, value, p.lo, p.hi);
            }
            slot_text = std::format("{} ({} seed {}, tier {})", part.slot.empty() ? "hull" : part.slot, part.generator,
                                    part.seed, part.tier);
            if (dirty) {
                lab->edit(w, index, std::move(record));
            }
        }

        if (settings.focus != lab->framed) {
            cam.distance = 0.0f;  // a new focus (from a key, a script or an agent) is framed afresh
        }
        if (cam.distance <= 0.0f && lab->loaded) {
            lab->framed = settings.focus;
            if (settings.focus == 0 || settings.focus > n) {
                cam.distance = lab->extent * 1.9f;
            } else {
                const Specimen& s = lab->specimens[settings.focus - 1];
                cam.distance = math::length(s.hi - s.lo) * 1.05f + 2.0f;
            }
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
        math::vec3 target = lab->center + math::vec3(0.0f, 2.0f, 0.0f);
        std::string focus_label = "overview";
        if (settings.focus > 0 && settings.focus <= n) {
            const Specimen& s = lab->specimens[settings.focus - 1];
            target =
                s.position + math::vec3(0.5f * (s.lo.x + s.hi.x), 0.5f * (s.hi.y - s.lo.y), 0.5f * (s.lo.z + s.hi.z));
            focus_label = s.label;
        }
        const math::quat rotation = math::angleAxis(-cam.yaw * deg, math::vec3(0.0f, 1.0f, 0.0f)) *
                                    math::angleAxis(cam.pitch * deg, math::vec3(1.0f, 0.0f, 0.0f));
        const math::vec3 forward = rotation * math::vec3(0.0f, 0.0f, -1.0f);
        math::vec3 eye = target - forward * cam.distance;
        eye.y = std::max(eye.y, 0.3f);
        veach::Entity view = w.lookup("view");
        if (!view.is_valid()) {
            view = w.entity("view").set(
                veach::Camera{.fov_y = 45.0f * deg, .near_plane = 0.1f, .active = true, .ev100 = 14.0f});
        }
        view.set(veach::Transform{math::dvec3(eye), rotation, math::vec3(1.0f)});

        if (std::memcmp(&cam, &cam_before, sizeof(ShipLabCamera)) != 0) {
            cam_entity.set(cam);
        }
        if (settings.focus != before.focus || settings.lod != before.lod || settings.slot != before.slot ||
            settings.param != before.param) {
            lab_entity.set(settings);
        }
        ShipLabReadout readout;
        readout.ships = static_cast<std::uint32_t>(n);
        readout.focus = focus_label;
        readout.slot = slot_text;
        readout.param = param_text;
        for (const Specimen& s : lab->specimens) {
            if (const auto* info = s.entity.try_get<veach::AssemblyInfo>()) {
                readout.triangles += info->triangles;
            }
        }
        readout.reloads = lab->reloads;
        readout.error = lab->error;
        lab_entity.set(readout);
    });
}

void import_modules(veach::Engine& engine) {
    engine.import<ShipLabModule>();
}

}  // namespace ship_lab
