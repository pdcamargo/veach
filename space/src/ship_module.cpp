// Ships in a world (veach/space/ship_module.hpp): Ship and ShipGenerate to ShipInfo, ShipStats and an Assembly; the
// ship MCP tools.

#include <veach/space/ship_module.hpp>

#include <veach/core/dmath.hpp>
#include <veach/core/log.hpp>
#include <veach/core/time.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/phases.hpp>
#include <veach/ecs/reflection.hpp>
#include <veach/ecs/services.hpp>
#include <veach/runtime/assembly.hpp>
#include <veach/runtime/mcp_tools.hpp>
#include <veach/space/flight.hpp>

#include <nlohmann/json.hpp>

#include <format>
#include <map>

namespace veach::space {

namespace {

nlohmann::json parse_or(const std::string& text, nlohmann::json fallback) {
    return text.empty() ? std::move(fallback) : nlohmann::json::parse(text, nullptr, false);
}

std::optional<std::uint64_t> decimal(const std::string& text) {
    if (text.empty() || text.size() > 20) {
        return std::nullopt;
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

std::string tiers_text(const ShipRecord& r) {
    std::map<std::string, int> count;
    if (r.hull.mirror.empty()) {
        ++count[r.hull.tier];
    }
    for (const ShipPart& p : r.slots) {
        if (p.mirror.empty()) {
            ++count[p.tier];
        }
    }
    std::string out;
    for (const char* t : {"C", "B", "A", "S", "U"}) {
        if (count.contains(t)) {
            out += std::format("{}{} {}", out.empty() ? "" : ", ", t, count[t]);
        }
    }
    return out;
}

nlohmann::json check_json(const ShipCheck& check) {
    nlohmann::json errors = nlohmann::json::array();
    for (const Error& e : check.errors) {
        errors.push_back({{"code", std::string(slug(e.code))}, {"message", e.message}, {"hint", e.hint}});
    }
    const ShipStatSheet& s = check.stats;
    return {{"valid", check.valid()},
            {"errors", errors},
            {"warnings", check.warnings},
            {"stats",
             {{"mass_kg", s.mass_kg},
              {"thrust_n", s.thrust_n},
              {"acceleration", s.acceleration},
              {"lift_area_m2", s.lift_area_m2},
              {"hover_margin", s.hover_margin},
              {"axis_acceleration", s.axis_acceleration},
              {"center_of_mass", {s.center_of_mass.x, s.center_of_mass.y, s.center_of_mass.z}},
              {"inertia", s.inertia},
              {"angular_acceleration", s.angular_acceleration},
              {"effects", s.effects},
              {"hooks", s.hooks}}}};
}

}  // namespace

Result<ShipRecord> ship_record(const Ship& ship) {
    nlohmann::json j = nlohmann::json::object();
    j["format"] = ship_record_format;
    j["type"] = ship.type;
    const nlohmann::json paint = parse_or(ship.paint, nlohmann::json::object());
    if (paint.is_discarded()) {
        return make_error(ErrorCode::data_parse_failed, std::format("Ship.paint is not JSON: '{}'", ship.paint),
                          R"(Write a paint object: {"accent": [0.9, 0.4, 0.1]}.)");
    }
    j["style"] = {{"family", ship.style}, {"seed", ship.style_seed}, {"paint", paint}};
    const nlohmann::json hull = parse_or(ship.hull, nlohmann::json());
    if (hull.is_discarded() || hull.is_null()) {
        return make_error(ErrorCode::data_parse_failed, std::format("Ship.hull is not a JSON part: '{}'", ship.hull),
                          R"(Write the hull: {"generator": "space:hull.dart@1", "seed": "7", "tier": "C"}.)");
    }
    j["hull"] = hull;
    const nlohmann::json slots = parse_or(ship.slots, nlohmann::json::array());
    if (slots.is_discarded()) {
        return make_error(ErrorCode::data_parse_failed, "Ship.slots is not a JSON array",
                          R"(Write [{"slot": "cockpit", "generator": "space:cockpit.canopy@1", "seed": "2"}].)");
    }
    j["slots"] = slots;
    return parse_ship_record(j);
}

Ship ship_component(const ShipRecord& record) {
    const nlohmann::json j = ship_record_json(record);
    Ship s;
    s.type = record.type;
    s.style = record.style;
    s.style_seed = std::to_string(record.style_seed);
    s.paint = record.paint.empty() ? std::string() : record.paint.dump();
    s.hull = j["hull"].dump();
    s.slots = j["slots"].dump();
    return s;
}

ShipStats ship_stats(const ShipStatSheet& sheet) {
    ShipStats stats;
    stats.mass_kg = sheet.mass_kg;
    stats.thrust_n = sheet.thrust_n;
    stats.acceleration = sheet.acceleration;
    const auto& a = sheet.axis_acceleration;
    stats.accel_right = a[0];
    stats.accel_left = a[1];
    stats.accel_up = a[2];
    stats.accel_down = a[3];
    stats.accel_forward = a[4];
    stats.accel_back = a[5];
    stats.com_x = sheet.center_of_mass.x;
    stats.com_y = sheet.center_of_mass.y;
    stats.com_z = sheet.center_of_mass.z;
    stats.inertia_xx = sheet.inertia[0];
    stats.inertia_yy = sheet.inertia[1];
    stats.inertia_zz = sheet.inertia[2];
    stats.lift_area_m2 = sheet.lift_area_m2;
    stats.hover_margin = sheet.hover_margin;
    for (const std::string& line : sheet.effects) {
        stats.effects += (stats.effects.empty() ? "" : "\n") + line;
    }
    stats.length_m = sheet.length_m;
    const FlightStrength f = flight_strength(sheet);
    stats.max_acceleration = f.max_acceleration;
    stats.boost_acceleration = f.boost_acceleration;
    stats.orbit_thrust = f.orbit_thrust;
    stats.yaw_rate = f.yaw_rate;
    stats.pitch_rate = f.pitch_rate;
    stats.drag_area = f.drag_area;
    return stats;
}

void set_flight_strength(FlightAssist& assist, const FlightStrength& f) {
    assist.max_acceleration = f.max_acceleration;
    assist.boost_acceleration = f.boost_acceleration;
    assist.orbit_thrust = f.orbit_thrust;
    assist.yaw_rate = f.yaw_rate;
    assist.pitch_rate = f.pitch_rate;
    assist.drag_area = f.drag_area;
    const auto& a = f.axis_acceleration;
    assist.accel_right = a[0];
    assist.accel_left = a[1];
    assist.accel_up = a[2];
    assist.accel_down = a[3];
    assist.accel_forward = a[4];
    assist.accel_back = a[5];
}

ShipModule::ShipModule(World& world) {
    world.module<ShipModule>();
    world.import<AssemblyModule>();
    world.component<Ship>()
        .member(&Ship::type, "type")
        .member(&Ship::style, "style")
        .member(&Ship::style_seed, "style_seed")
        .member(&Ship::paint, "paint")
        .member(&Ship::hull, "hull")
        .member(&Ship::slots, "slots")
        .member(&Ship::derive_flight, "derive_flight")
        .add<Scriptable>();
    world.component<ShipGenerate>()
        .member(&ShipGenerate::type, "type")
        .member(&ShipGenerate::style, "style")
        .member(&ShipGenerate::seed, "seed")
        .add<Scriptable>();
    world.component<ShipInfo>()
        .member(&ShipInfo::record_hash, "record_hash")
        .member(&ShipInfo::valid, "valid")
        .member(&ShipInfo::errors, "errors")
        .member(&ShipInfo::warnings, "warnings")
        .member(&ShipInfo::parts, "parts")
        .member(&ShipInfo::generated, "generated")
        .member(&ShipInfo::cache_hits, "cache_hits")
        .member(&ShipInfo::tiers, "tiers")
        .member(&ShipInfo::record, "record")
        .add<Scriptable>();
    world.component<ShipStats>()
        .member(&ShipStats::mass_kg, "mass_kg")
        .member(&ShipStats::thrust_n, "thrust_n")
        .member(&ShipStats::acceleration, "acceleration")
        .member(&ShipStats::accel_right, "accel_right")
        .member(&ShipStats::accel_left, "accel_left")
        .member(&ShipStats::accel_up, "accel_up")
        .member(&ShipStats::accel_down, "accel_down")
        .member(&ShipStats::accel_forward, "accel_forward")
        .member(&ShipStats::accel_back, "accel_back")
        .member(&ShipStats::com_x, "com_x")
        .member(&ShipStats::com_y, "com_y")
        .member(&ShipStats::com_z, "com_z")
        .member(&ShipStats::inertia_xx, "inertia_xx")
        .member(&ShipStats::inertia_yy, "inertia_yy")
        .member(&ShipStats::inertia_zz, "inertia_zz")
        .member(&ShipStats::lift_area_m2, "lift_area_m2")
        .member(&ShipStats::hover_margin, "hover_margin")
        .member(&ShipStats::length_m, "length_m")
        .member(&ShipStats::max_acceleration, "max_acceleration")
        .member(&ShipStats::boost_acceleration, "boost_acceleration")
        .member(&ShipStats::orbit_thrust, "orbit_thrust")
        .member(&ShipStats::yaw_rate, "yaw_rate")
        .member(&ShipStats::pitch_rate, "pitch_rate")
        .member(&ShipStats::drag_area, "drag_area")
        .member(&ShipStats::effects, "effects")
        .add<Scriptable>();

    world.component<ShipArticulation>()
        .member(&ShipArticulation::mode, "mode")
        .member(&ShipArticulation::beat_hz, "beat_hz")
        .member(&ShipArticulation::beat_deg, "beat_deg")
        .member(&ShipArticulation::fold_rate, "fold_rate")
        .add<Scriptable>()
        .add<DisplayOnly>();  // visual only: never in a record or the simulation's state
    // The flap joints of a ship's parts follow its articulation mode, from the simulation's clock (a replay draws the
    // same wings; nothing reads them back).
    world.system<const ShipArticulation>("ShipArticulate")
        .kind(phase_entity(world, PhaseId::simulation))
        .each([](Entity e, const ShipArticulation& a) {
            const double t = e.world().get<Time>().elapsed;
            const float dt = static_cast<float>(fixed_delta_seconds);
            int index = 0;
            e.children([&](Entity c) {
                AssemblyJoint* j = c.try_get_mut<AssemblyJoint>();
                if (j == nullptr || j->role != "flap") {
                    return;
                }
                const float fold = a.mode == "landed" ? j->max2_deg : j->min2_deg;
                const float step = a.fold_rate * dt;
                j->angle2_deg += std::clamp(fold - j->angle2_deg, -step, step);
                float flap = 0.0f;
                if (a.mode == "hover") {
                    // Fore and aft pairs beat in counter phase, as a dragonfly's do; a little lift bias down.
                    const double phase = 2.0 * 3.14159265358979 * (a.beat_hz * t + 0.5 * (index % 2));
                    flap = a.beat_deg * static_cast<float>(dmath::sin(phase)) - 4.0f;
                } else if (a.mode == "flight") {
                    flap = -6.0f + 3.0f * static_cast<float>(dmath::sin(2.0 * 3.14159265358979 * 1.5 * t + index));
                } else {
                    flap = 12.0f;  // folded blades droop onto the hull
                }
                const float settle = std::abs(j->angle2_deg - fold) > 1.0f && a.mode != "landed" ? 0.3f : 1.0f;
                j->angle_deg += (flap - j->angle_deg) * settle;
                ++index;
            });
        });

    Services& registry = services(world);
    Assemblies& assemblies = registry.get<Assemblies>();
    register_ship_parts(assemblies.generators());

    world.observer<const ShipGenerate>("GenerateShip").event(OnSet).each([](Entity e, const ShipGenerate& request) {
        const auto seed = decimal(request.seed);
        Result<ShipRecord> record =
            seed ? generate_ship(request.type, request.style, *seed)
                 : Result<ShipRecord>(std::unexpected(
                       Error{ErrorCode::ship_invalid_record,
                             std::format("ShipGenerate.seed '{}' is not a decimal number", request.seed),
                             "Write the seed in decimal digits: \"42\"."}));
        if (!record) {
            log::error("ship", record.error());
            ShipInfo info;
            info.errors = record.error().to_string();
            e.set(info);
            return;
        }
        e.remove<ShipGenerate>();
        e.set(ship_component(*record));
    });

    world.observer<const Ship>("BuildShip").event(OnSet).each([](Entity e, const Ship& ship) {
        World w = e.world();
        Assemblies& a = services(w).get<Assemblies>();
        ShipInfo info;
        ShipStats stats;
        auto record = ship_record(ship);
        if (!record) {
            info.errors = record.error().to_string();
            log::error("ship", record.error());
            e.set(info);
            e.set(stats);
            return;
        }
        const ShipCheck check = check_ship(*record, a.generators(), a.cache());
        info.record_hash = std::format("{:016x}", ship_record_hash(*record));
        info.valid = check.valid();
        info.record = ship_record_json(*record).dump();
        info.tiers = tiers_text(*record);
        if (check.assembled) {
            info.parts = static_cast<std::uint32_t>(check.assembled->parts.size());
            info.generated = check.assembled->generated;
            info.cache_hits = check.assembled->cache_hits;
        }
        for (const Error& err : check.errors) {
            info.errors += (info.errors.empty() ? "" : "\n") + err.to_string();
            log::error("ship", err);
        }
        for (const std::string& warning : check.warnings) {
            info.warnings += (info.warnings.empty() ? "" : "\n") + warning;
        }
        stats = ship_stats(check.stats);
        e.set(info);
        e.set(stats);
        // FlightAssist's authority follows the parts (ADR 0134 decision 8); its feel stays as authored.
        if (ship.derive_flight && check.valid() && e.has<FlightAssist>()) {
            FlightAssist assist = e.get<FlightAssist>();
            set_flight_strength(assist, flight_strength(check.stats));
            e.set(assist);
        }
        // Draw it: the record's parts as an Assembly, in the style's paint with the record's overrides.
        const auto paint = ship_paint(*record);
        const parts::AssemblySpec spec = ship_assembly_spec(*record);
        nlohmann::json list = nlohmann::json::array();
        for (const parts::SlotSpec& s : spec.slots) {
            if (s.part) {
                list.push_back({{"slot", s.slot},
                                {"generator", s.part->generator},
                                {"seed", std::to_string(s.part->seed)},
                                {"params", s.part->params}});
            } else {
                list.push_back({{"slot", s.slot}, {"mirror", s.mirror}});
            }
        }
        Assembly assembly;
        if (const Assembly* previous = e.try_get<Assembly>()) {
            assembly.lod = previous->lod;
            assembly.colliders = previous->colliders;
        }
        assembly.root = nlohmann::json{{"generator", spec.root.generator},
                                       {"seed", std::to_string(spec.root.seed)},
                                       {"params", spec.root.params}}
                            .dump();
        assembly.parts = list.dump();
        assembly.paint = paint ? parts::paint_json(*paint).dump() : std::string();
        e.set(assembly);
    });

    McpTools* tools = registry.find<McpTools>();
    if (tools == nullptr) {
        return;
    }
    const auto add = [&](McpTool tool) {
        if (auto added = tools->add(std::move(tool)); !added) {
            log::error("ship", added.error());
        }
    };
    add({.name = "parts_list",
         .description = "Every registered part generator with what it fits (socket kinds and sizes) and its parameters "
                        "(kind, range, default, doc); the ship types and style families.",
         .input_schema = {{"type", "object"}},
         .handler = [](World& w, const nlohmann::json&) -> Result<McpToolOutput> {
             const Assemblies& a = services(w).get<Assemblies>();
             nlohmann::json generators = nlohmann::json::array();
             for (const std::string& id : a.generators().ids()) {
                 generators.push_back(parts::describe(*a.generators().find(id)));
             }
             return nlohmann::json{
                 {"generators", generators}, {"ship_types", ship_types()}, {"style_families", style_families()}};
         }});
    add({.name = "ship_generate",
         .description = "A ship record from space:ship@1 for a type, a style family and a seed (decimal string), "
                        "with its check (errors with fixes, warnings, stats). The world is not changed: set "
                        "ShipGenerate or Ship on an entity to build one.",
         .input_schema =
             {{"type", "object"},
              {"properties",
               {{"type", {{"type", "string"}}}, {"style", {{"type", "string"}}}, {"seed", {{"type", "string"}}}}},
              {"required", {"type", "seed"}}},
         .handler = [](World& w, const nlohmann::json& args) -> Result<McpToolOutput> {
             const auto seed = decimal(args.at("seed").get<std::string>());
             if (!seed) {
                 return make_error(ErrorCode::ship_invalid_record, "seed is not a decimal number", "Write \"42\".");
             }
             auto record = generate_ship(args.at("type").get<std::string>(),
                                         args.value("style", std::string("space:style.industrial@1")), *seed);
             if (!record) {
                 return std::unexpected(record.error());
             }
             Assemblies& a = services(w).get<Assemblies>();
             nlohmann::json out = check_json(check_ship(*record, a.generators(), a.cache()));
             out["record"] = ship_record_json(*record);
             out["record_hash"] = std::format("{:016x}", ship_record_hash(*record));
             return out;
         }});
    add({.name = "ship_validate",
         .description = "Checks a ship record (JSON object): errors with their fixes, warnings, and the stat sheet "
                        "with tier, unique and set effects. The world is not changed.",
         .input_schema = {{"type", "object"},
                          {"properties", {{"record", {{"type", "object"}}}}},
                          {"required", {"record"}}},
         .handler = [](World& w, const nlohmann::json& args) -> Result<McpToolOutput> {
             auto record = parse_ship_record(args.at("record"));
             if (!record) {
                 return std::unexpected(record.error());
             }
             Assemblies& a = services(w).get<Assemblies>();
             nlohmann::json out = check_json(check_ship(*record, a.generators(), a.cache()));
             out["record_hash"] = std::format("{:016x}", ship_record_hash(*record));
             return out;
         }});
}

}  // namespace veach::space
