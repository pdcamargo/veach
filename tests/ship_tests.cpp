// Ships from parts (docs/specs/ships/spec.md, ADR 0134, 0135; VCH-206): the mesher's sections, mirrored twins, the
// 24 generated records and every part preset with committed hashes (the macOS gate and Windows CI must agree),
// slot swaps that regenerate one part, errors that name the fix, parts that keep their shape and take the host's
// paint, and the components over the engine.

#include "support/test_support.hpp"

#include <veach/core/hash.hpp>
#include <veach/parts/parts.hpp>
#include <veach/physics/physics.hpp>
#include <veach/runtime/assembly.hpp>
#include <veach/space/flight.hpp>
#include <veach/space/ship_module.hpp>
#include <veach/space/ships.hpp>
#include <veach/space/universe.hpp>
#include <veach/veach.hpp>

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <format>
#include <map>
#include <string>
#include <vector>

using namespace veach;
namespace ships = veach::space;

namespace {

const std::vector<std::string> types{"space:shuttle", "space:fighter", "space:hauler", "space:explorer"};
const std::vector<std::string> styles{"space:style.industrial@1", "space:style.sleek@1"};
const std::vector<std::uint64_t> seeds{1, 2, 3};

std::string label(const std::string& type, const std::string& style, std::uint64_t seed) {
    return std::format("{} {} {}", type, style, seed);
}

}  // namespace

TEST_CASE("[ships.AC1] the 24 generated ships are valid, and their records and parts have the same bits everywhere") {
    // Regenerate with VEACH_PRINT_SHIP_HASHES=1 only when a generator's output is meant to change (a new version).
    const std::map<std::string, std::uint64_t> expected{
#include "ship_hashes.inl"
    };
    const bool print = test::env_is_one("VEACH_PRINT_SHIP_HASHES");
    parts::PartCache cache;
    for (const std::string& type : types) {
        for (const std::string& style : styles) {
            for (const std::uint64_t seed : seeds) {
                const std::string name = label(type, style, seed);
                CAPTURE(name);
                auto record = ships::generate_ship(type, style, seed);
                REQUIRE_MESSAGE(record.has_value(), (record ? "" : record.error().to_string()));
                const ships::ShipCheck check = ships::check_ship(*record, ships::ship_part_generators(), cache);
                for (const Error& e : check.errors) {
                    MESSAGE(e.to_string());
                }
                CHECK(check.valid());
                std::uint64_t parts_hash = 0;
                for (const parts::PlacedPart& p : check.assembled->parts) {
                    parts_hash = hash(parts_hash, parts::part_hash(*p.part), p.mirrored ? 1u : 0u);
                }
                const std::uint64_t record_hash = ships::ship_record_hash(*record);
                if (print) {
                    std::printf("    {\"%s record\", 0x%016llxULL},\n    {\"%s parts\", 0x%016llxULL},\n", name.c_str(),
                                static_cast<unsigned long long>(record_hash), name.c_str(),
                                static_cast<unsigned long long>(parts_hash));
                    continue;
                }
                REQUIRE(expected.contains(name + " record"));
                CHECK(record_hash == expected.at(name + " record"));
                CHECK(parts_hash == expected.at(name + " parts"));
            }
        }
    }
}

namespace {

ships::ShipRecord fighter(std::string_view style = "space:style.sleek@1", std::uint64_t seed = 1) {
    auto r = ships::generate_ship("space:fighter", style, seed);
    REQUIRE(r.has_value());
    return *r;
}

ships::ShipPart* slot(ships::ShipRecord& r, std::string_view name) {
    for (ships::ShipPart& p : r.slots) {
        if (p.slot == name) {
            return &p;
        }
    }
    return nullptr;
}

bool has_code(const ships::ShipCheck& c, ErrorCode code) {
    return std::ranges::any_of(c.errors, [&](const Error& e) { return e.code == code && !e.hint.empty(); });
}

std::string first_message(const ships::ShipCheck& c, ErrorCode code) {
    for (const Error& e : c.errors) {
        if (e.code == code) {
            return e.message + " | " + e.hint;
        }
    }
    return {};
}

}  // namespace

TEST_CASE(
    "[ships.AC2] every part generator's default part has the same bits "
    "everywhere, and LODs shrink") {
    const std::map<std::string, std::uint64_t> expected{
#include "ship_part_hashes.inl"
    };
    const bool print = test::env_is_one("VEACH_PRINT_SHIP_HASHES");
    const parts::PartGenerators& g = ships::ship_part_generators();
    for (const std::string& id : g.ids()) {
        CAPTURE(id);
        auto part = g.make(id, nlohmann::json::object(), 7);
        REQUIRE_MESSAGE(part.has_value(), (part ? "" : part.error().to_string()));
        const std::uint64_t h = parts::part_hash(*part);
        REQUIRE(part->model.lods.size() == 4);
        for (std::size_t l = 1; l < 4; ++l) {
            CHECK(part->model.lods[l].triangle_count() <= part->model.lods[l - 1].triangle_count());
            CHECK(part->model.lods[l].triangle_count() > 0);
        }
        for (const nature::Lod& lod : part->model.lods) {
            for (const std::uint32_t i : lod.indices) {
                REQUIRE(i < lod.vertices.size());
            }
        }
        if (print) {
            std::printf("    {\"%s\", 0x%016llxULL},\n", id.c_str(), static_cast<unsigned long long>(h));
            continue;
        }
        REQUIRE(expected.contains(id));
        CHECK(h == expected.at(id));
        CHECK(parts::part_hash(*g.make(id, nlohmann::json::object(), 7)) == h);
    }
}

TEST_CASE(
    "[ships.AC3] a mirrored twin is the exact mirror, and a swap "
    "regenerates only that part") {
    ships::ShipRecord r = fighter();
    parts::PartCache cache;
    const ships::ShipCheck first = ships::check_ship(r, ships::ship_part_generators(), cache);
    REQUIRE(first.valid());
    const parts::PlacedPart* left = first.assembled->find("wing.l");
    const parts::PlacedPart* right = first.assembled->find("wing.r");
    REQUIRE(left != nullptr);
    REQUIRE(right != nullptr);
    CHECK(left->part == right->part);  // one model, reflected when drawn
    CHECK(right->mirrored);
    for (const nature::Vertex& v : left->part->model.lods[0].vertices) {
        const parts::dvec3 p(v.position[0], v.position[1], v.position[2]);
        const parts::dvec3 a = left->to_root(p);
        const parts::dvec3 b = right->to_root(p);
        REQUIRE(a.x == -b.x);
        REQUIRE(a.y == b.y);
        REQUIRE(a.z == b.z);
    }
    // The mirrored mesh: positions reflected, winding flipped.
    const nature::Model m = parts::mirror_model(left->part->model);
    CHECK(m.lods[0].vertices[5].position[0] == -left->part->model.lods[0].vertices[5].position[0]);
    CHECK(m.lods[0].indices[1] == left->part->model.lods[0].indices[2]);
    // Swap one slot: only that part is made again.
    const auto parts_before = static_cast<std::uint32_t>(first.assembled->parts.size());
    slot(r, "cockpit")->seed += 1;
    const ships::ShipCheck second = ships::check_ship(r, ships::ship_part_generators(), cache);
    REQUIRE(second.valid());
    CHECK(second.assembled->generated == 1);
    CHECK(second.assembled->cache_hits == parts_before - 1);
}

TEST_CASE("[ships.AC4] bad records give errors that name the fix") {
    parts::PartCache cache;
    const parts::PartGenerators& g = ships::ship_part_generators();
    SUBCASE("a size-mismatched part") {
        ships::ShipRecord r = fighter();
        const std::int64_t size = slot(r, "wing.l")->params["size"].get<std::int64_t>();
        slot(r, "wing.l")->params["size"] = size + 1;
        const ships::ShipCheck c = ships::check_ship(r, g, cache);
        CHECK(has_code(c, ErrorCode::parts_socket_mismatch));
        CHECK(first_message(c, ErrorCode::parts_socket_mismatch).find("the socket takes size") != std::string::npos);
    }
    SUBCASE("a part in a socket of another kind") {
        ships::ShipRecord r = fighter();
        slot(r, "cockpit")->generator = "space:engine.nozzle@1";
        const ships::ShipCheck c = ships::check_ship(r, g, cache);
        CHECK(has_code(c, ErrorCode::parts_socket_mismatch));
        CHECK(first_message(c, ErrorCode::parts_socket_mismatch).find("space:cockpit.canopy@1") != std::string::npos);
    }
    SUBCASE("a missing cockpit") {
        ships::ShipRecord r = fighter();
        std::erase_if(r.slots, [](const ships::ShipPart& p) { return p.slot == "cockpit"; });
        const ships::ShipCheck c = ships::check_ship(r, g, cache);
        CHECK(has_code(c, ErrorCode::parts_missing_part));
        CHECK(first_message(c, ErrorCode::parts_missing_part).find("space:cockpit.canopy@1") != std::string::npos);
    }
    SUBCASE("two overlapping parts") {
        // The wing pair grown into each other's way: span pulled inward is
        // impossible, so the cockpit is widened over the wing roots' neighbors
        // instead: a cockpit as wide as the ship overlaps both wings.
        ships::ShipRecord r = fighter();
        slot(r, "cockpit")->params["width_m"] = 6.0;
        slot(r, "cockpit")->params["length_m"] = 12.0;
        slot(r, "cockpit")->params["height_m"] = 4.0;
        const ships::ShipCheck c = ships::check_ship(r, g, cache);
        CHECK(has_code(c, ErrorCode::parts_part_overlap));
        CHECK(first_message(c, ErrorCode::parts_part_overlap).find("overlap by") != std::string::npos);
    }
    SUBCASE("an unknown socket, and a mirror of an empty slot") {
        ships::ShipRecord r = fighter();
        slot(r, "wing.l")->slot = "wing.left";
        const ships::ShipCheck c = ships::check_ship(r, g, cache);
        CHECK(has_code(c, ErrorCode::parts_unknown_socket));
        CHECK(has_code(c, ErrorCode::parts_missing_part));
    }
    SUBCASE("an asymmetric pair where the hull asks for a mirror") {
        ships::ShipRecord r = fighter();
        ships::ShipPart* right = slot(r, "wing.r");
        *right = *slot(r, "wing.l");
        right->slot = "wing.r";
        const ships::ShipCheck c = ships::check_ship(r, g, cache);
        CHECK(first_message(c, ErrorCode::parts_socket_mismatch).find(R"("mirror": "wing.l")") != std::string::npos);
    }
    SUBCASE("bad tiers, uniques, sets and types") {
        nlohmann::json j = ships::ship_record_json(fighter());
        const auto error = [&] {
            auto r = ships::parse_ship_record(j);
            REQUIRE(!r.has_value());
            return r.error();
        };
        j["hull"]["tier"] = "X";
        CHECK(error().code == ErrorCode::ship_invalid_record);
        j["hull"]["tier"] = "U";
        CHECK(error().hint.find("unique") != std::string::npos);
        j["hull"]["tier"] = "C";
        j["hull"]["set"] = "space:set.kestral";
        CHECK(error().hint.find("space:set.kestrel") != std::string::npos);
        j["hull"].erase("set");
        j["type"] = "space:figther";
        CHECK(error().hint.find("space:fighter") != std::string::npos);
    }
}

TEST_CASE(
    "[ships.AC5] a part moved to a ship of the other style keeps its "
    "mesh key and takes the host's paint") {
    // A wing (and its tip fin) from an industrial fighter onto a sleek one whose
    // wing socket has the same size.
    for (std::uint64_t a = 1; a <= 6; ++a) {
        ships::ShipRecord from = fighter("space:style.industrial@1", a);
        for (std::uint64_t b = 1; b <= 6; ++b) {
            ships::ShipRecord to = fighter("space:style.sleek@1", b);
            if (slot(from, "wing.l")->params["size"] != slot(to, "wing.l")->params["size"]) {
                continue;
            }
            parts::PartCache cache;
            const parts::PartGenerators& g = ships::ship_part_generators();
            const ships::ShipCheck before = ships::check_ship(from, g, cache);
            *slot(to, "wing.l") = *slot(from, "wing.l");
            if (slot(from, "wing.l/tip") != nullptr && slot(to, "wing.l/tip") != nullptr) {
                *slot(to, "wing.l/tip") = *slot(from, "wing.l/tip");
            }
            const ships::ShipCheck after = ships::check_ship(to, g, cache);
            for (const Error& e : after.errors) {
                MESSAGE(e.to_string());
            }
            CHECK(after.valid());
            const std::uint64_t key = before.assembled->find("wing.l")->part->key;
            CHECK(after.assembled->find("wing.l")->part->key == key);
            CHECK(after.assembled->find("wing.r")->part->key == key);
            const parts::Paint host = *ships::ship_paint(to);
            const parts::Paint origin = *ships::ship_paint(from);
            CHECK(parts::paint_key(host) != parts::paint_key(origin));
            // Drawn with the host's paint: the hull region's color is the host's
            // base.
            CHECK(parts::paint_materials(host)[0].base_color[0] == static_cast<float>(host.base.x));
            return;
        }
    }
    FAIL(
        "no industrial and sleek fighter pair with the same wing size in seeds "
        "1 to 6");
}

TEST_CASE(
    "[ships.AC6] tiers, a unique part and a set change the stats through "
    "the effect hook") {
    ships::ShipRecord r = fighter("space:style.sleek@1", 1);
    parts::PartCache cache;
    const parts::PartGenerators& g = ships::ship_part_generators();
    const ships::ShipCheck plain = ships::check_ship(r, g, cache);
    REQUIRE(plain.valid());
    CHECK(plain.stats.mass_kg > 0.0);
    CHECK(plain.stats.thrust_n > 0.0);
    ships::ShipPart* engine = slot(r, "engine.main") != nullptr ? slot(r, "engine.main") : slot(r, "engine.l");
    REQUIRE(engine != nullptr);
    nlohmann::json j = ships::ship_record_json(r);
    for (nlohmann::json& s : j["slots"]) {
        if (s["slot"] == engine->slot) {
            s = {{"slot", engine->slot},
                 {"unique", "space:unique.ember_drive"},
                 {"params",
                  {{"size", engine->params["size"]},
                   {"length_m", 3.0},
                   {"radius_m", 0.55},
                   {"bell", 0.9},
                   {"nozzle", "bell"},
                   {"exponent", 2.2},
                   {"glow", 1.0},
                   {"nacelle", 0.5}}}};
        } else if (s.contains("generator") &&
                   (s["generator"] == "space:wing.swept@1" || s["generator"] == "space:cockpit.canopy@1")) {
            s["set"] = "space:set.kestrel";
        }
    }
    auto special = ships::parse_ship_record(j);
    REQUIRE_MESSAGE(special.has_value(), (special ? "" : special.error().to_string()));
    CHECK(slot(*special, engine->slot)->tier == "U");
    const ships::ShipCheck c = ships::check_ship(*special, g, cache);
    for (const Error& e : c.errors) {
        MESSAGE(e.to_string());
    }
    REQUIRE(c.valid());
    std::string effects;
    for (const std::string& e : c.stats.effects) {
        effects += e + "\n";
    }
    CAPTURE(effects);
    CHECK(effects.find("unique space:unique.ember_drive: thrust x1.15") != std::string::npos);
    CHECK(effects.find("set space:set.kestrel (2 parts): lift_area") != std::string::npos);
    REQUIRE(c.stats.hooks.size() == 1);
    CHECK(c.stats.hooks[0]["hook"] == "trail");
    CHECK(c.stats.lift_area_m2 > plain.stats.lift_area_m2);
}

TEST_CASE(
    "[ships.AC7] ShipGenerate and Ship build the assembly, info and "
    "stats through the engine") {
    test::TempProject project("ship-module");
    project.write("veach.project.json", R"({"name": "ships"})");
    test::LogCapture logs;
    Engine engine(test::headless_config(project.path(), {},
                                        0));  // the null RHI: a MeshStore, no GPU
    engine.import<ships::ShipModule>();
    REQUIRE(engine.init().has_value());
    World& world = engine.world();
    const Entity a =
        world.entity()
            .set(Transform{})
            .set(ships::ShipGenerate{.type = "space:hauler", .style = "space:style.industrial@1", .seed = "2"});
    CHECK(!a.has<ships::ShipGenerate>());
    REQUIRE(a.try_get<ships::Ship>() != nullptr);
    const ships::ShipInfo& info = a.get<ships::ShipInfo>();
    CHECK(info.valid);
    CHECK(info.errors.empty());
    const auto expected = ships::generate_ship("space:hauler", "space:style.industrial@1", 2);
    CHECK(info.record_hash == std::format("{:016x}", ships::ship_record_hash(*expected)));
    REQUIRE(a.try_get<AssemblyInfo>() != nullptr);
    CHECK(a.get<AssemblyInfo>().valid);
    CHECK(a.get<AssemblyInfo>().triangles > 0);
    std::uint32_t drawn = 0, sockets = 0;
    a.children([&](Entity c) {
        drawn += c.has<AssemblyPart>() && c.has<RuntimeMeshInstance>() ? 1u : 0u;
        sockets += c.has<AssemblySocket>() ? 1u : 0u;
    });
    CHECK(drawn == a.get<AssemblyInfo>().parts);
    CHECK(sockets > 0);
    CHECK(a.get<ships::ShipStats>().mass_kg > 0.0);
    // A second ship of the same record shares every part: nothing new is
    // generated.
    const Entity twin = world.entity().set(Transform{}).set(a.get<ships::Ship>());
    CHECK(twin.get<ships::ShipInfo>().generated == 0);
    // A bad record: the info says why and what to do; nothing is drawn.
    ships::Ship bad = a.get<ships::Ship>();
    bad.style = "space:style.sleak@1";
    const Entity b = world.entity().set(Transform{}).set(bad);
    CHECK(!b.get<ships::ShipInfo>().valid);
    CHECK(b.get<ships::ShipInfo>().errors.find("space:style.sleek@1") != std::string::npos);
    CHECK(b.try_get<Assembly>() == nullptr);
    CHECK(logs.has_code("ship.invalid_record"));
}

TEST_CASE(
    "[ships.AC8] generation time per part and per ship, and triangles "
    "per LOD (VEACH_PRINT_SHIP_STATS=1)") {
    const bool print = test::env_is_one("VEACH_PRINT_SHIP_STATS");
    const parts::PartGenerators& g = ships::ship_part_generators();
    for (const std::string& id : g.ids()) {
        auto part = g.make(id, nlohmann::json::object(), 7);
        REQUIRE(part.has_value());
        if (print) {
            std::printf(
                "%-26s generate %6.3f ms  mesh %6.3f ms  triangles %zu / %zu "
                "/ %zu / %zu\n",
                id.c_str(), part->generate_ms, part->mesh_ms, part->model.lods[0].triangle_count(),
                part->model.lods[1].triangle_count(), part->model.lods[2].triangle_count(),
                part->model.lods[3].triangle_count());
        }
    }
    for (const std::string& type : types) {
        for (const std::string& style : styles) {
            const auto t0 = std::chrono::steady_clock::now();
            auto record = ships::generate_ship(type, style, 1);
            const auto t1 = std::chrono::steady_clock::now();
            REQUIRE(record.has_value());
            parts::PartCache cache;
            const ships::ShipCheck c = ships::check_ship(*record, g, cache);
            const auto t2 = std::chrono::steady_clock::now();
            REQUIRE(c.valid());
            std::array<std::size_t, 4> tris{};
            for (const parts::PlacedPart& p : c.assembled->parts) {
                for (std::size_t l = 0; l < 4; ++l) {
                    tris.at(l) += p.part->model.lods[l].triangle_count();
                }
            }
            if (print) {
                std::printf(
                    "%-15s %-25s record %7.2f ms  parts %7.2f ms (%u made)  "
                    "triangles %zu / %zu / %zu / %zu\n",
                    type.c_str(), style.c_str(), std::chrono::duration<double, std::milli>(t1 - t0).count(),
                    std::chrono::duration<double, std::milli>(t2 - t1).count(), c.assembled->generated, tris[0],
                    tris[1], tris[2], tris[3]);
            }
            CHECK(tris[3] < tris[0]);
        }
    }
}

TEST_CASE(
    "[ships.AC10] FlightAssist's authority comes from the parts: a "
    "hauler is slower than a fighter") {
    std::map<std::string, ships::FlightStrength> strength;
    const bool print = test::env_is_one("VEACH_PRINT_SHIP_STATS");
    for (const std::string& type : types) {
        for (const std::string& style : styles) {
            auto record = ships::generate_ship(type, style, 1);
            REQUIRE(record.has_value());
            parts::PartCache cache;
            const ships::ShipCheck c = ships::check_ship(*record, ships::ship_part_generators(), cache);
            REQUIRE(c.valid());
            const ships::FlightStrength f = ships::flight_strength(c.stats);
            CHECK(c.stats.hover_margin > 1.5);  // every generated ship hovers at 1 g with room to brake
            CHECK(f.max_acceleration < f.boost_acceleration);
            CHECK(f.drag_area > 0.0);
            strength[type + " " + style] = f;
            if (print) {
                const auto& a = f.axis_acceleration;
                std::printf(
                    "%-15s %-25s mass %8.0f kg  main %5.1f  right %5.1f left %5.1f up %5.1f down %5.1f fwd %5.1f "
                    "back %5.1f m/s2  hover %4.2f  orbit %5.2f  yaw %4.2f pitch %4.2f rad/s  drag %5.1f m2  "
                    "length %5.1f m\n",
                    type.c_str(), style.c_str(), c.stats.mass_kg, c.stats.acceleration, a[0], a[1], a[2], a[3], a[4],
                    a[5], c.stats.hover_margin, f.orbit_thrust, f.yaw_rate, f.pitch_rate, f.drag_area,
                    c.stats.length_m);
                for (const std::string& w : c.warnings) {
                    std::printf("    %s\n", w.c_str());
                }
            }
        }
    }
    for (const std::string& style : styles) {
        CHECK(strength.at("space:hauler " + style).boost_acceleration <
              strength.at("space:fighter " + style).boost_acceleration);
        CHECK(strength.at("space:hauler " + style).yaw_rate < strength.at("space:fighter " + style).yaw_rate);
    }
    // Through the module: the derived fields land in FlightAssist, the feel
    // stays; derive_flight off leaves it.
    test::TempProject project("ship-flight");
    project.write("veach.project.json", R"({"name": "ships"})");
    Engine engine(test::headless_config(project.path(), {}, 0));
    engine.import<ships::UniverseModule>();
    engine.import<ships::ShipModule>();
    REQUIRE(engine.init().has_value());
    World& world = engine.world();
    const ships::Ship ship = ships::ship_component(*ships::generate_ship("space:fighter", "space:style.sleek@1", 1));
    const Entity a = world.entity().set(ships::FlightAssist{.assist_tau = 0.7}).set(ship);
    const ships::ShipStats& stats = a.get<ships::ShipStats>();
    CHECK(a.get<ships::FlightAssist>().boost_acceleration == stats.boost_acceleration);
    CHECK(a.get<ships::FlightAssist>().max_acceleration == stats.max_acceleration);
    CHECK(a.get<ships::FlightAssist>().assist_tau == 0.7);
    ships::Ship manual = ship;
    manual.derive_flight = false;
    const Entity b = world.entity().set(ships::FlightAssist{}).set(manual);
    CHECK(b.get<ships::FlightAssist>().boost_acceleration == ships::FlightAssist{}.boost_acceleration);
}

TEST_CASE("[ships.AC12] mass, center and inertia are the parts' sums, and the stats sum every nozzle per axis") {
    for (const std::string& type : types) {
        auto record = ships::generate_ship(type, "space:style.industrial@1", 2);
        REQUIRE(record.has_value());
        parts::PartCache cache;
        const ships::ShipCheck c = ships::check_ship(*record, ships::ship_part_generators(), cache);
        REQUIRE(c.valid());
        // An independent sum: each part's mass at its tier, the center by moments, the inertia by parallel axes.
        std::map<std::string, std::string> tier{{"", record->hull.tier}};
        for (const ships::ShipPart& p : record->slots) {
            tier[p.slot] = p.tier;
        }
        for (const ships::ShipPart& p : record->slots) {
            if (!p.mirror.empty()) {
                tier[p.slot] = tier[p.mirror];
            }
        }
        double mass = 0.0;
        parts::dvec3 moment(0.0);
        for (const parts::PlacedPart& p : c.assembled->parts) {
            const double m = p.part->part.physical.mass_kg * ships::ship_rules().tier_mass.at(tier.at(p.slot));
            mass += m;
            moment += p.to_root(p.part->part.physical.center_of_mass) * m;
        }
        const parts::dvec3 com = moment / mass;
        double iyy = 0.0;
        for (const parts::PlacedPart& p : c.assembled->parts) {
            const parts::Physical& ph = p.part->part.physical;
            const double k = ships::ship_rules().tier_mass.at(tier.at(p.slot));
            // About the root's Y: the part's own tensor along that axis (seen from the part, reflected for a twin)
            // plus m d² in the XZ plane.
            const parts::dvec3 d = p.to_root(ph.center_of_mass) - com;
            const parts::dvec3 y_local = math::transpose(p.basis) * parts::dvec3(0.0, 1.0, 0.0);
            const auto& t = ph.inertia;
            const parts::dvec3 y = p.mirrored ? parts::dvec3(-y_local.x, y_local.y, y_local.z) : y_local;
            const double own = y.x * (t[0] * y.x + t[3] * y.y + t[4] * y.z) +
                               y.y * (t[3] * y.x + t[1] * y.y + t[5] * y.z) +
                               y.z * (t[4] * y.x + t[5] * y.y + t[2] * y.z);
            iyy += k * own + ph.mass_kg * k * (d.x * d.x + d.z * d.z);
        }
        CAPTURE(type);
        CHECK(std::abs(c.stats.mass_kg - mass) <= 1e-9 * mass);
        CHECK(math::length(c.stats.center_of_mass - com) <= 1e-9 * std::max(math::length(com), 1.0));
        CHECK(std::abs(c.stats.inertia[1] - iyy) <= 1e-9 * iyy);
        // Thrust per axis is every nozzle's force along it; up is the lift jets', and hover_margin its weight share.
        double up = 0.0;
        for (const parts::PlacedPart& p : c.assembled->parts) {
            for (const parts::Nozzle& n : p.part->part.physical.nozzles) {
                const parts::dvec3 push = p.basis * (p.mirrored ? parts::dvec3(-n.push.x, n.push.y, n.push.z) : n.push);
                up += std::max(push.y, 0.0) * n.area_m2 * ships::ship_rules().thrust_per_m2 *
                      ships::ship_rules().tier_thrust.at(tier.at(p.slot));
            }
        }
        CHECK(std::abs(c.stats.axis_thrust_n[2] - up) <= 1e-9 * up);
        CHECK(c.stats.hover_margin == doctest::Approx(up / (c.stats.mass_kg * 9.81)).epsilon(1e-12));
        CHECK(c.stats.angular_acceleration[1] > 0.0);
    }
}

TEST_CASE("[ships.AC13] a landed ship rests on its gear on a 10 degree slope, whatever way the slope faces") {
    for (const std::string& type : types) {
        for (const std::string& style : styles) {
            auto record = ships::generate_ship(type, style, 1);
            REQUIRE(record.has_value());
            parts::PartCache cache;
            const ships::ShipCheck c = ships::check_ship(*record, ships::ship_part_generators(), cache);
            REQUIRE(c.valid());
            auto collider = assembly_collider(*c.assembled);
            REQUIRE(collider.has_value());
            for (int facing = 0; facing < 4; ++facing) {
                CAPTURE(type);
                CAPTURE(style);
                CAPTURE(facing);
                physics::PhysicsWorld world;
                const physics::SceneId scene = *world.create_scene({.name = "slope"});
                world.set_gravity([](const physics::GravityQuery&) { return math::dvec3(0.0, -9.81, 0.0); });
                // The slope: a slab turned 10° about X (falling toward +Z), then turned by 90° steps about Y.
                const math::dquat tilt = math::angleAxis(10.0 * 3.141592653589793 / 180.0, math::dvec3(1.0, 0.0, 0.0));
                const math::dquat turn = math::angleAxis(facing * 3.141592653589793 / 2.0, math::dvec3(0.0, 1.0, 0.0));
                REQUIRE(world.add_body(scene, {.shape = physics::Shape::box(math::vec3(60.0f, 1.0f, 60.0f)),
                                               .motion = physics::MotionType::static_body,
                                               .position = {0.0, -1.0, 0.0},
                                               .rotation = turn * tilt,
                                               .friction = 0.8f}));
                // The ship settles parallel to the ground it lands on (the slice tilts it); here it is left 4° short
                // of the slope, for what the settling filter and bumps leave.
                const math::dquat settled =
                    turn * math::angleAxis(6.0 * 3.141592653589793 / 180.0, math::dvec3(1.0, 0.0, 0.0));
                const double lift = collider->half.y + 0.25 * std::max(collider->half.x, collider->half.z) + 2.0;
                const physics::BodyId ship = *world.add_body(scene, {.shape = collider->shape,
                                                                     .position = {0.0, lift, 0.0},
                                                                     .rotation = settled,
                                                                     .friction = 0.8f,
                                                                     .mass = c.stats.mass_kg,
                                                                     .allow_sleeping = false,
                                                                     .lock_rotation = true});
                std::vector<std::string> touched;
                for (int i = 0; i < 240; ++i) {
                    world.step();
                    for (const physics::Contact& k : world.contacts()) {
                        if (k.kind != physics::Contact::Kind::added || (k.a != ship && k.b != ship)) {
                            continue;
                        }
                        const auto child = collider->shape.compound_child(k.a == ship ? k.sub_shape_a : k.sub_shape_b);
                        REQUIRE(child.has_value());
                        touched.push_back(c.assembled->parts.at(collider->part_of_child.at(*child)).slot);
                    }
                }
                REQUIRE_FALSE(touched.empty());
                for (const std::string& slot : touched) {
                    CHECK_MESSAGE(slot.starts_with("gear"), "the " << slot << " touched the slope");
                }
                CHECK(math::length(world.motion(ship).velocity) < 0.05);  // at rest on its feet, not sliding
            }
        }
    }
}

TEST_CASE("[ships.AC15] a ship whose lift is below its weight gets the warning, and the assist says why it falls") {
    ships::ShipRecord r = *ships::generate_ship("space:hauler", "space:style.industrial@1", 1);
    for (ships::ShipPart& p : r.slots) {
        if (p.generator == "space:thruster.rcs@1" && p.mirror.empty()) {
            p.params["lift_m2"] = p.params["lift_m2"].get<double>() * 0.3;
        }
    }
    parts::PartCache cache;
    const ships::ShipCheck c = ships::check_ship(r, ships::ship_part_generators(), cache);
    REQUIRE(c.valid());
    CHECK(c.stats.hover_margin < 1.0);
    REQUIRE(c.warnings.size() == 1);
    CHECK(c.warnings.front().starts_with("cannot hover"));
    // Its FlightAssist: full stick down near the ground with the engine on. The assist holds full lift (it cannot do
    // more) and the command says it is underpowered; the ship as generated is not.
    const auto command = [](const ships::ShipStatSheet& st) {
        ships::FlightAssist fa;
        ships::set_flight_strength(fa, ships::flight_strength(st));
        const ships::FlightState state{.position = {0.0, 6.4e6 + 40.0, 0.0},
                                       .velocity = {0.0, -8.0, 0.0},
                                       .altitude = 40.0,
                                       .height = 40.0,
                                       .gravity = {0.0, -9.81, 0.0}};
        const ships::FlightControls stick{.lift = -1.0, .engine = 1.0};
        return ships::fly(fa.governor(), fa.params(), stick, state, 1e5);
    };
    const ships::FlightCommand weak = command(c.stats);
    CHECK(weak.underpowered);
    CHECK(weak.acceleration.y == doctest::Approx(c.stats.axis_acceleration[2]));
    const ships::ShipCheck fine = ships::check_ship(
        *ships::generate_ship("space:hauler", "space:style.industrial@1", 1), ships::ship_part_generators(), cache);
    CHECK_FALSE(command(fine.stats).underpowered);
}

TEST_CASE("[ships.AC16] an ornithopter's dragonfly blades beat in a hover and fold landed, visual only") {
    // The record: valid, every part of the ornithopter set, its bonuses applied, its blades jointed.
    const ships::ShipRecord record = *ships::generate_ship("space:ornithopter", "space:style.sleek@1", 1);
    parts::PartCache cache;
    const ships::ShipCheck check = ships::check_ship(record, ships::ship_part_generators(), cache);
    REQUIRE(check.valid());
    std::uint32_t blades = 0;
    for (const parts::PlacedPart& p : check.assembled->parts) {
        if (p.part->generator == "space:blade.dragonfly@1") {
            ++blades;
            REQUIRE(p.joint.has_value());
            CHECK(p.joint->role == "flap");
        }
    }
    CHECK(blades == 4);  // two pairs: two blades a side
    CHECK(std::ranges::any_of(check.stats.effects,
                              [](const std::string& e) { return e.starts_with("set space:set.ornithopter"); }));
    CHECK(check.stats.hover_margin > 1.4);

    // Through the engine: hovering, the joints swing; landed, they fold to their limit; the record never changes.
    test::TempProject project("ship-joints");
    project.write("veach.project.json", R"({"name": "ships"})");
    Engine engine(test::headless_config(project.path(), {}, 0));
    engine.import<ships::ShipModule>();
    REQUIRE(engine.init().has_value());
    REQUIRE(engine.start().has_value());
    World& world = engine.world();
    const Entity ship = world.entity()
                            .set(Transform{})
                            .set(ships::ship_component(record))
                            .set(ships::ShipArticulation{.mode = "hover"});
    const std::string hash = ship.get<ships::ShipInfo>().record_hash;
    const auto joints = [&] {
        std::vector<AssemblyJoint> out;
        ship.children([&](Entity c) {
            if (const AssemblyJoint* j = c.try_get<AssemblyJoint>()) {
                out.push_back(*j);
            }
        });
        return out;
    };
    REQUIRE(joints().size() == 4);
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < 90; ++i) {
        REQUIRE(engine.frame());
        const AssemblyJoint j = joints().front();
        lo = std::min(lo, j.angle_deg);
        hi = std::max(hi, j.angle_deg);
        CHECK(j.angle2_deg == doctest::Approx(j.min2_deg));  // spread
    }
    MESSAGE("hovering, the first blade beat between " << lo << " and " << hi << " degrees");
    CHECK(hi - lo > 30.0f);
    // The drawn blade turns with its joint: its rotation is no longer its rest.
    ship.set(ships::ShipArticulation{.mode = "landed"});
    for (int i = 0; i < 90; ++i) {
        REQUIRE(engine.frame());
    }
    for (const AssemblyJoint& j : joints()) {
        CHECK(j.angle2_deg == doctest::Approx(j.max2_deg));  // folded back along the hull
    }
    std::uint32_t turned = 0;
    ship.children([&](Entity c) {
        if (const AssemblyJoint* j = c.try_get<AssemblyJoint>()) {
            const math::quat q = c.get<Transform>().rotation;
            turned += std::abs(math::dot(q, j->rest)) < 0.99f ? 1u : 0u;
        }
    });
    CHECK(turned == 4);
    CHECK(ship.get<ships::ShipInfo>().record_hash == hash);
    engine.shutdown();
}
