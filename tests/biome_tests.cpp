// Biomes and terrain features (docs/specs/biomes/spec.md, VCH-158): the catalog, the lowering to field graphs, the
// canonical shape, the query, overrides, errors and hot reload. The hashes were committed from macOS arm64; Windows x64
// CI checks them (canonical code, ADR 0043): a changed hash is a version bump, never a test update.

#include "support/test_support.hpp"

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>
#include <veach/runtime/mcp_tools.hpp>
#include <veach/space/biome_module.hpp>
#include <veach/space/gen/address.hpp>
#include <veach/space/realization.hpp>
#include <veach/space/surface.hpp>
#include <veach/space/universe.hpp>
#include <veach/voxel/edit.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <fstream>
#include <ostream>  // doctest prints string_view and string operands (MSVC needs it declared)
#include <string>
#include <vector>

using namespace veach;
namespace vs = veach::space;
namespace sg = ::space::gen;

namespace {

const std::uint64_t slice_system = sg::parse_system_address("S:1000400100008000")->value;

vs::StarSystem realized(double scale) {
    auto s = vs::realize({.seed = 42, .system = slice_system, .scale = scale});
    REQUIRE_MESSAGE(s.has_value(), (s ? std::string() : s.error().message));
    return std::move(*s);
}

vs::BiomeCatalog builtin() {
    auto c = vs::build_biome_catalog({});
    REQUIRE_MESSAGE(c.has_value(), (c ? std::string() : c.error().message));
    return std::move(*c);
}

std::shared_ptr<const vs::PlanetTerrain> terrain_of(const vs::StarSystem& s, const vs::RealizedBody& b,
                                                    const vs::BiomeCatalog& c, const vs::TerrainOptions& o = {}) {
    auto t = vs::planet_terrain(s, b, c, o);
    REQUIRE_MESSAGE(t.has_value(), (t ? std::string() : t.error().message + " / " + t.error().hint));
    return *t;
}

Result<vs::BiomeCatalog> build_catalog(const std::vector<vs::BiomeFile>& files, const vs::HookReader& hooks = {}) {
    return vs::build_biome_catalog(files, hooks);
}

std::string hex(std::uint64_t v) {
    return std::format("0x{:016x}", v);
}

math::dvec3 direction(double lat_deg, double lon_deg) {
    const double lat = lat_deg * 3.141592653589793 / 180.0;
    const double lon = lon_deg * 3.141592653589793 / 180.0;
    return {dmath::cos(lat) * dmath::cos(lon), dmath::sin(lat), -dmath::cos(lat) * dmath::sin(lon)};
}

/// The density at 2,000 points on and around the surface, hashed by the bits of each value.
std::uint64_t density_hash(const voxel::ProgramDensity& d, double radius, double relief) {
    std::uint64_t h = 0;
    for (int i = 0; i < 2000; ++i) {
        const double lat = -85.0 + 170.0 * static_cast<double>((i * 37) % 2000) / 2000.0;
        const double lon = -180.0 + 360.0 * static_cast<double>(i) / 2000.0;
        const double r = radius + relief * (static_cast<double>(i % 9) / 4.0 - 1.0);
        const math::dvec3 p = direction(lat, lon) * r;
        h = mix64(h ^ std::bit_cast<std::uint64_t>(d.distance(p.x, p.y, p.z)));
    }
    return h;
}

}  // namespace

TEST_CASE("[biomes.AC1] the built-in catalog claims every body of the slice system") {
    const vs::BiomeCatalog c = builtin();
    CHECK(c.planet_types().size() == 4);
    CHECK(c.biomes().size() >= 14);
    const vs::StarSystem s = realized(0.01);
    const vs::RealizedBody& home = *s.home();
    CHECK((*c.select(s, home))->id == "space:temperate");
    int moons = 0;
    for (const vs::RealizedBody& b : s.bodies) {
        if (b.parent == home.index && b.solid) {
            CHECK((*c.select(s, b))->id == "space:airless");
            ++moons;
        }
        if (b.solid) {
            // Every solid body lowers to a terrain whose surface fits in six layers.
            const auto t = terrain_of(s, b, c);
            JobSystem jobs(1);
            auto library = load_terrain_library(vs::surface_layers(), {}, jobs);
            REQUIRE(library);
            auto desc = t->surface(**library, true);
            REQUIRE_MESSAGE(desc.has_value(), (desc ? std::string() : desc.error().message));
            CHECK(desc->slots.size() <= 6);
        }
    }
    CHECK(moons > 0);

    // Each body is judged by its own records (StarSystem::physics and atmospheres start at body 1): the airless type
    // exactly where the realized body has no atmosphere, and the legacy biome sets agree.
    for (const vs::StarSystem& sys : {realized(0.01), realized(1.0)}) {
        for (const vs::RealizedBody& b : sys.bodies) {
            if (!b.solid) {
                continue;
            }
            INFO(b.name);
            CHECK(((*c.select(sys, b))->id == "space:airless") == !b.atmosphere.has_value());
            CHECK((vs::biome_of(sys, b) == vs::Biome::airless) == !b.atmosphere.has_value());
            if (b.index == sys.home()->index) {
                CHECK(sys.physics.at(b.index - 1).potentially_habitable);
                CHECK((*c.select(sys, b))->id == "space:temperate");
            }
        }
    }
}

TEST_CASE("[biomes.AC2] with its features off, the temperate planet is the legacy terrain bit for bit") {
    // The meter band as the legacy terrain had it: without the calm near the sea the temperate type adds (ADR 0151).
    auto c = build_catalog({{"biomes/temperate.planet.json",
                             R"({"veach_planet": 1, "id": "space:temperate", "extends": "space:temperate",
        "finish": [{"id": "detail", "kind": "space:detail@1"}]})"}});
    REQUIRE_MESSAGE(c, (c ? std::string() : c.error().message));
    const vs::StarSystem s = realized(0.01);
    const vs::RealizedBody& home = *s.home();
    vs::TerrainOptions off;
    off.disabled_features = {"space:temperate/volcanoes", "space:temperate/ranges", "space:temperate/rifts",
                             "space:grassland/rivers",    "space:grassland/caves",  "space:desert/canyons",
                             "space:desert/mesas",        "space:desert/caves",     "space:coast/beaches",
                             "space:coast/shoreline"};
    const auto t = terrain_of(s, home, *c, off);
    auto legacy = vs::terrain_density(s, home);
    REQUIRE(legacy);
    CHECK(density_hash(*t->density(), home.radius, home.relief) == density_hash(**legacy, home.radius, home.relief));
}

TEST_CASE("[biomes.AC3] terrain with features is canonical: committed shape hashes at s = 0.01 and s = 1") {
    const vs::BiomeCatalog c = builtin();
    struct Expected {
        double scale;
        std::uint64_t terrain, density;
    };
    // Regenerate only on purpose (a feature kind, a built-in biome or a node changed: a version bump).
    // Changed on purpose: canyon systems and mountain chains (VCH-160), the temperate seas (ADR 0115), the temperate
    // erosion regions (VCH-175, ADR 0118), the canyon inland with multiple-flow side canyons (VCH-185, ADR 0122), walls
    // broken into joint blocks and the region's cliffs (VCH-185, ADR 0142), the coast kept one line and the river
    // country's region (VCH-155, ADR 0151), caves that follow the ground (VCH-235, ADR 0152).
    constexpr Expected expected[] = {{0.01, 0x0be83c845383deb0ULL, 0xf26e13725156bcc0ULL},
                                     {1.0, 0xe0f77ef1f9ad7618ULL, 0xc8fe1f3a27500632ULL}};
    for (const Expected& e : expected) {
        const vs::StarSystem s = realized(e.scale);
        const vs::RealizedBody& home = *s.home();
        const auto t = terrain_of(s, home, c);
        const std::uint64_t d = density_hash(*t->density(), home.radius, home.relief);
        INFO("s = " << e.scale << ": terrain " << hex(t->terrain_hash()) << ", density " << hex(d));
        CHECK(t->terrain_hash() == e.terrain);
        CHECK(d == e.density);
        // The same terrain from a second lowering.
        CHECK(terrain_of(s, home, c)->terrain_hash() == t->terrain_hash());
    }
}

TEST_CASE("[biomes.AC4] the query finds each feature where it shapes the ground") {
    const vs::BiomeCatalog c = builtin();
    const vs::StarSystem s = realized(0.1);
    const vs::RealizedBody& home = *s.home();
    const auto t = terrain_of(s, home, c);
    std::map<std::string, double> strongest;
    std::map<std::string, double> weights;
    for (int i = 0; i < 90; ++i) {
        for (int j = 0; j < 180; ++j) {
            const vs::TerrainPoint p = t->query(direction(-89.0 + 178.0 * i / 89.0, -180.0 + 2.0 * j) * home.radius);
            double total = 0.0;
            for (const auto& w : p.biomes) {
                total += w.weight;
                weights[w.biome] = std::max(weights[w.biome], w.weight);
            }
            CHECK(total == doctest::Approx(1.0));
            for (const auto& f : p.features) {
                strongest[f.feature] = std::max(strongest[f.feature], std::fabs(f.meters));
            }
        }
    }
    for (const auto& [name, meters] : strongest) {
        MESSAGE(name << ": up to " << meters << " m");
    }
    for (const auto& [name, w] : weights) {
        MESSAGE(name << ": weight up to " << w);
    }
    CHECK(strongest["space:temperate/volcanoes"] > 0.3 * home.relief);
    CHECK(strongest["space:temperate/ranges"] > 0.4 * home.relief);
    CHECK(strongest["space:temperate/rifts"] > 0.15 * home.relief);
    CHECK(strongest["space:desert/canyons"] > 0.25 * home.relief);
    CHECK(strongest["space:grassland/rivers"] > 0.03 * home.relief);
    CHECK(weights["space:desert"] > 0.9);
    CHECK(weights["space:snowfields"] > 0.9);
}

namespace {

Error catalog_error(std::vector<vs::BiomeFile> files) {
    auto c = vs::build_biome_catalog(files);
    REQUIRE_FALSE(c.has_value());
    return c.error();
}

}  // namespace

TEST_CASE("[biomes.AC5] loading errors name the file, the field and the fix") {
    // An unknown field, with a did-you-mean.
    Error e =
        catalog_error({{"biomes/a.biome.json", R"({"veach_biome": 1, "id": "game:a", "envelope": {"prority": 3}})"}});
    CHECK(e.code == ErrorCode::biome_invalid);
    CHECK(e.message.find("biomes/a.biome.json") != std::string::npos);
    CHECK(e.message.find("priority") != std::string::npos);
    // A window that does not rise.
    e = catalog_error({{"biomes/a.biome.json",
                        R"({"veach_biome": 1, "id": "game:a", "envelope": {"moisture": {"above": [0.5, 0.2]}}})"}});
    CHECK(e.message.find("rise") != std::string::npos);
    // An unknown feature kind, with the closest one.
    e = catalog_error({{"biomes/a.biome.json", R"({"veach_biome": 1, "id": "game:a",
        "features": [{"id": "v", "kind": "space:volcanos@1"}]})"}});
    CHECK(e.code == ErrorCode::biome_unknown);
    CHECK(e.message.find("space:volcanoes@1") != std::string::npos);
    // A parameter the kind does not have.
    e = catalog_error({{"biomes/a.biome.json", R"({"veach_biome": 1, "id": "game:a",
        "features": [{"id": "c", "kind": "space:canyons@1", "params": {"widht": 0.1}}]})"}});
    CHECK(e.message.find("width") != std::string::npos);
    CHECK(e.hint.find("profile") != std::string::npos);
    // A planet-wide kind in a biome.
    e = catalog_error({{"biomes/a.biome.json", R"({"veach_biome": 1, "id": "game:a",
        "features": [{"id": "c", "kind": "space:continents@1"}]})"}});
    CHECK(e.hint.find("planet type") != std::string::npos);
    // A planet type that lists a missing biome.
    e = catalog_error(
        {{"biomes/p.planet.json", R"({"veach_planet": 1, "id": "game:p", "biomes": ["space:grasland"]})"}});
    CHECK(e.code == ErrorCode::biome_unknown);
    CHECK(e.message.find("space:grassland") != std::string::npos);
    // extends of nothing; a scatter item that is neither a model nor a generator; a hook without outputs.
    e = catalog_error({{"biomes/a.biome.json", R"({"veach_biome": 1, "id": "game:a", "extends": "game:nothing"})"}});
    CHECK(e.code == ErrorCode::biome_unknown);
    e = catalog_error({{"biomes/a.biome.json", R"({"veach_biome": 1, "id": "game:a",
        "scatter": [{"id": "s", "items": [{"weight": 1}]}]})"}});
    CHECK(e.hint.find("generator") != std::string::npos);
    // A set following the clusters of a set that is not an earlier one of the biome (VCH-227).
    e = catalog_error({{"biomes/a.biome.json", R"({"veach_biome": 1, "id": "game:a",
        "scatter": [{"id": "floor", "cluster": {"with": "forest"}, "items": [{"preset": "veach:fern"}]},
                    {"id": "forest", "cluster": {"wavelength_m": 300}, "items": [{"preset": "veach:oak"}]}]})"}});
    CHECK(e.code == ErrorCode::biome_invalid);
    CHECK(e.hint.find("\"with\": \"forest\"") != std::string::npos);
    e = catalog_error({{"biomes/a.biome.json", R"({"veach_biome": 1, "id": "game:a", "hook": "a.biome.luau"})"}});
    CHECK(e.hint.find("hook_outputs") != std::string::npos);
    // Not JSON at all.
    e = catalog_error({{"biomes/a.biome.json", "{ nope"}});
    CHECK(e.code == ErrorCode::data_parse_failed);

    // More than six surface layers on one planet type is refused when its surface is made, with the follow-up.
    const vs::StarSystem s = realized(0.01);
    auto c = build_catalog({{"biomes/t.biome.json", R"({"veach_biome": 1, "id": "game:extra",
        "envelope": {"priority": 50, "moisture": {"above": [0.9, 0.95]}},
        "surface": [{"role": "lava", "rules": [{"depth": "surface"}]}]})"},
                            {"biomes/p.planet.json", R"({"veach_planet": 1, "id": "space:temperate",
        "extends": "space:temperate", "biomes": ["space:grassland", "space:desert", "space:coast", "space:highlands",
        "space:snowfields", "game:extra"]})"}});
    REQUIRE(c);
    const auto t = terrain_of(s, *s.home(), *c);
    JobSystem jobs(1);
    auto library = load_terrain_library(vs::surface_layers(), {}, jobs);
    REQUIRE(library);
    auto desc = t->surface(**library, false);
    REQUIRE_FALSE(desc);
    CHECK(desc.error().code == ErrorCode::biome_invalid);
    CHECK(desc.error().hint.find("VCH-146") != std::string::npos);
}

TEST_CASE("[biomes.AC6] a project overrides, extends and adds biomes, and the shape follows") {
    const vs::StarSystem s = realized(0.1);
    const vs::RealizedBody& home = *s.home();
    const vs::BiomeCatalog base = builtin();
    const auto before = terrain_of(s, home, base);

    // Extending its own id patches the built-in: deeper canyons, the rest of the desert unchanged.
    auto patched = build_catalog({{"biomes/desert.biome.json", R"({"veach_biome": 1, "id": "space:desert",
        "extends": "space:desert", "version": 2, "features": [{"id": "canyons", "kind": "space:canyons@1",
        "params": {"depth": {"relief": 0.4}}}]})"}});
    REQUIRE_MESSAGE(patched, (patched ? std::string() : patched.error().message));
    const vs::BiomeSpec* desert = patched->biome("space:desert");
    REQUIRE(desert != nullptr);
    CHECK(desert->version == 2);
    CHECK(desert->features.size() == 1);  // arrays replace (RFC 7386)
    CHECK(desert->slots.size() == base.biome("space:desert")->slots.size());
    CHECK(desert->source == "biomes/desert.biome.json");
    const auto after = terrain_of(s, home, *patched);
    CHECK(after->terrain_hash() != before->terrain_hash());

    // A new biome added to the temperate planet type: a volcanic patch, built from scratch with a raw graph feature.
    auto added = build_catalog({{"biomes/ash.biome.json", R"({"veach_biome": 1, "id": "game:ash",
        "envelope": {"priority": 25, "patch": {"wavelength": {"planet_m": 900000}, "above": [0.2, 0.35]}},
        "features": [{"id": "bumps", "kind": "space:graph@1", "params": {"output": "up", "nodes": [
            {"id": "n", "type": "veach:fbm@1", "inputs": {"p": "q"}, "params": {"wavelength": {"m": 400}, "octaves": 2}},
            {"id": "lift", "type": "veach:remap@1", "inputs": {"x": "n"}, "params": {"from": [-1, 1], "to": [0, 60]}},
            {"id": "up", "type": "veach:add@1", "inputs": {"a": "height", "b": "lift"}}]}}],
        "surface": [{"role": "rocky_ground", "rules": [{"depth": "surface"}]}]})"},
                                {"biomes/temperate.planet.json", R"({"veach_planet": 1,
        "id": "space:temperate", "extends": "space:temperate", "biomes": ["space:grassland", "space:desert",
        "space:coast", "space:highlands", "space:snowfields", "game:ash"]})"}});
    REQUIRE_MESSAGE(added, (added ? std::string() : added.error().message));
    const auto with_ash = terrain_of(s, home, *added);
    CHECK(with_ash->biomes().size() == 6);
    bool found = false;
    for (int i = 0; i < 60 && !found; ++i) {
        for (int j = 0; j < 120 && !found; ++j) {
            const vs::TerrainPoint p = with_ash->query(direction(-60.0 + 2.0 * i, -180.0 + 3.0 * j) * home.radius);
            for (const auto& f : p.features) {
                found = found || (f.feature == "game:ash/bumps" && f.meters > 10.0 && p.biome == "game:ash");
            }
        }
    }
    CHECK(found);

    // Switches: a disabled biome or feature leaves the terrain, and the same switches give the same terrain again.
    vs::TerrainOptions off{.disabled_biomes = {"space:desert"}};
    const auto no_desert = terrain_of(s, home, base, off);
    CHECK(no_desert->biomes().size() == 5);
    CHECK(no_desert->terrain_hash() != before->terrain_hash());
    CHECK(terrain_of(s, home, base, off)->terrain_hash() == no_desert->terrain_hash());
    const auto arid = terrain_of(s, home, base, {.planet_type = "space:arid"});
    CHECK(arid->type().id == "space:arid");
    auto unknown = vs::planet_terrain(s, home, base, {.planet_type = "space:ard"});
    REQUIRE_FALSE(unknown);
    CHECK(unknown.error().message.find("space:arid") != std::string::npos);
}

TEST_CASE("[biomes.AC7] hooks run in the generator sandbox, once per body, canonically") {
    const vs::StarSystem s = realized(0.1);
    const vs::RealizedBody& home = *s.home();
    const vs::BiomeCatalog c = builtin();
    REQUIRE(c.hook_source(*c.biome("space:lava_fields")) != nullptr);
    const auto a = terrain_of(s, home, c, {.planet_type = "space:arid"});
    const auto b = terrain_of(s, home, c, {.planet_type = "space:arid"});
    CHECK(a->terrain_hash() == b->terrain_hash());
    // The hook's chance reached the graph: not the declared default.
    CHECK(a->graph_json().find("\"chance\": 0.4") == std::string::npos);
    // A hook that breaks a sandbox rule fails the lowering with its file named.
    auto broken = build_catalog({{"biomes/lava.biome.json",
                                  R"({"veach_biome": 1, "id": "space:lava_fields", "extends": "space:lava_fields",
            "hook": "lava.biome.luau"})"}},
                                [](const std::string&, const std::string&) -> Result<std::string> {
                                    return std::string("return function(ctx, inputs, outputs) local x = 2 ^ 3 end");
                                });
    REQUIRE(broken);
    auto failed = vs::planet_terrain(s, home, *broken, {.planet_type = "space:arid"});
    REQUIRE_FALSE(failed);
    CHECK(failed.error().message.find("lava.biome.luau") != std::string::npos);
}

TEST_CASE("[biomes.AC8] caves carve tunnels in the cave band, never deeper, and deep boxes still prove solid") {
    const vs::StarSystem s = realized(0.01);
    const vs::RealizedBody& home = *s.home();
    auto c = build_catalog({{"biomes/grassland.biome.json",
                             R"({"veach_biome": 1, "id": "space:grassland",
        "extends": "space:grassland", "features": [{"id": "caves", "kind": "space:caves@1",
        "params": {"wavelength": {"m": 60}, "width": 0.15, "size": {"m": 6}}}]})"}});
    REQUIRE_MESSAGE(c, (c ? std::string() : c.error().message));
    const auto t = terrain_of(s, home, *c);
    const voxel::ProgramDensity& d = *t->density();
    CHECK(d.settings().cave_output == "cave");
    CHECK(d.settings().cave_depth_m == 500.0);
    // Along columns: air above the ground, tunnels in the band, and nothing carved below it (rock wherever the
    // terrain without caves is more than the band's depth inside).
    vs::TerrainOptions no_caves;
    no_caves.disabled_features = {"space:grassland/caves", "space:desert/caves"};
    const auto uncarved = terrain_of(s, home, *c, no_caves);
    int tunnels = 0;
    for (int i = 0; i < 400; ++i) {
        const math::dvec3 n = direction(-50.0 + 0.25 * i, 10.0 + 0.1 * i);
        double ground = home.radius;
        for (int k = 0; k < 4; ++k) {
            ground = home.radius + t->query(n * ground).height_m;  // the planetary band is 3D: refine the radius
        }
        CHECK(d.distance(n.x * (ground + 80.0), n.y * (ground + 80.0), n.z * (ground + 80.0)) > 0.0);
        for (double depth = 520.0; depth < 1000.0; depth += 40.0) {
            const math::dvec3 deep = n * (ground - depth);
            if (uncarved->density()->distance(deep.x, deep.y, deep.z) < -500.0) {
                CHECK(d.distance(deep.x, deep.y, deep.z) < 0.0);
            }
        }
        for (double depth = 5.0; depth < 480.0; depth += 7.0) {
            const math::dvec3 q = n * (ground - depth);
            tunnels += d.distance(q.x, q.y, q.z) > 0.0 ? 1 : 0;
        }
    }
    INFO("tunnel samples " << tunnels);
    CHECK(tunnels > 50);
    // Deep boxes still prove solid, with or without caves. With phase 1's caves a box must lie below the band by the
    // terrain's whole (conservative) range, so a few kilometers down (VCH-161).
    const auto box_at = [&](double down) {
        const auto x = static_cast<std::int64_t>((home.radius - down) / 0.5);
        return voxel::LatticeBox{.lo = {x - 2048, -1024, -1024}, .hi = {x, 1024, 1024}};
    };
    CHECK(uncarved->density()->classify(box_at(3000.0)) == voxel::BoxClass::solid);
    CHECK(terrain_of(s, home, builtin())->density()->classify(box_at(3000.0)) == voxel::BoxClass::solid);
    CHECK(d.classify(box_at(8000.0)) == voxel::BoxClass::solid);
}

TEST_CASE("[biomes.AC9] the project's biome files load as assets and hot reload into the catalog") {
    const test::TempProject project("biomes");
    std::filesystem::create_directories(project.path() / "biomes");
    const auto write = [&](const std::string& name, const std::string& text) {
        std::ofstream(project.path() / "biomes" / name, std::ios::binary) << text;
    };
    write("wet.biome.json", R"({"veach_biome": 1, "id": "game:wet", "envelope": {"priority": 5}})");
    test::LogCapture logs;
    World world;
    Services services;
    attach_services(world, &services);
    world.import<AssetModule>();  // AssetMeta reflection: .meta sidecars
    AssetServer assets(world, project.path());
    services.provide<AssetServer>(assets);
    world.import<vs::BiomeModule>();
    auto& biomes = services.get<vs::Biomes>();
    REQUIRE(biomes.catalog() != nullptr);
    CHECK(biomes.catalog()->biome("game:wet") != nullptr);
    const std::uint64_t first = biomes.generation();

    // An edit reloads behind the same asset and moves the catalog's generation.
    write("wet.biome.json", R"({"veach_biome": 1, "id": "game:wet", "version": 2, "envelope": {"priority": 6}})");
    auto reloaded = assets.reload("biomes/wet.biome.json");
    CHECK_MESSAGE(reloaded.reloaded, (reloaded.error ? reloaded.error->message + " / " + reloaded.error->hint : ""));
    CHECK_FALSE(reloaded.error.has_value());
    CHECK(biomes.catalog()->biome("game:wet")->version == 2);
    CHECK(biomes.generation() == first + 1);

    // A broken edit is reported by the reload and keeps the previous catalog.
    write("wet.biome.json", R"({"veach_biome": 1, "id": "game:wet", "envelope": {"prority": 7}})");
    reloaded = assets.reload("biomes/wet.biome.json");
    REQUIRE(reloaded.error.has_value());
    CHECK(reloaded.error->code == ErrorCode::biome_invalid);
    CHECK(biomes.catalog()->biome("game:wet")->version == 2);
    CHECK(biomes.error().has_value());
    CHECK(biomes.generation() == first + 1);
    // New files are found by the next rescan.
    write("dry.biome.json", R"({"veach_biome": 1, "id": "game:dry"})");
    write("wet.biome.json", R"({"veach_biome": 1, "id": "game:wet", "version": 3})");
    REQUIRE(assets.reload("biomes/wet.biome.json").reloaded);
    REQUIRE(biomes.rebuild(assets));
    CHECK(biomes.catalog()->biome("game:dry") != nullptr);
    CHECK_FALSE(biomes.error().has_value());
    CHECK(logs.contains("prority"));
}

namespace {

/// The ground's height above the radius along a direction (the planetary band is 3D: refine the radius).
double ground_at(const vs::PlanetTerrain& t, const math::dvec3& n, double radius) {
    double ground = radius;
    for (int k = 0; k < 4; ++k) {
        ground = radius + t.query(n * ground).height_m;
    }
    return ground;
}

/// The place where a feature changes the ground most on a latitude-longitude grid (planet_find's).
math::dvec3 strongest(const vs::PlanetTerrain& t, double radius, std::string_view feature) {
    double best = -1.0;
    math::dvec3 at{0.0, 1.0, 0.0};
    for (int i = 0; i < 60; ++i) {
        const double lat = -80.0 + 160.0 * i / 59.0;
        for (int j = 0; j < 120; ++j) {
            const math::dvec3 n = direction(lat, -180.0 + 3.0 * j);
            for (const auto& f : t.query(n * radius).features) {
                if (f.feature == feature && std::fabs(f.meters) > best) {
                    best = std::fabs(f.meters);
                    at = n;
                }
            }
        }
    }
    return at;
}

}  // namespace

TEST_CASE(
    "[biomes.AC11] cave systems: passages and chambers on rock-bed levels, open to the surface, the rest of "
    "the band provably solid") {
    const vs::StarSystem s = realized(0.01);
    const vs::RealizedBody& home = *s.home();
    const auto t = terrain_of(s, home, builtin());
    const voxel::ProgramDensity& d = *t->density();
    REQUIRE(d.settings().cave_output == "cave");
    // Columns over a patch of grassland: air above the ground, rock below the band, passages on some columns only
    // (the systems are scattered), and mouths where a passage meets the ground.
    int with_tunnels = 0, columns = 0, mouths = 0, open_samples = 0;
    math::dvec3 closed_dir{0.0};
    bool found_closed = false;
    for (int i = 0; i < 40; ++i) {
        for (int j = 0; j < 40; ++j) {
            const math::dvec3 n = direction(13.2 + 0.025 * i, -170.4 + 0.035 * j);
            const vs::TerrainPoint p = t->query(n * home.radius);
            // Since the temperate seas (ADR 0115) this patch is under the sea: the seabed adds nothing, the
            // grassland's caves run on under it.
            if (p.biome != "space:grassland" && p.biome != "space:seabed") {
                continue;
            }
            ++columns;
            const double ground = ground_at(*t, n, home.radius);
            CHECK(d.distance(n.x * (ground + 60.0), n.y * (ground + 60.0), n.z * (ground + 60.0)) > 0.0);
            CHECK(d.distance(n.x * (ground - 600.0), n.y * (ground - 600.0), n.z * (ground - 600.0)) < 0.0);
            int open = 0;
            for (double depth = 1.0; depth < 300.0; depth += 1.5) {
                const math::dvec3 q = n * (ground - depth);
                const bool air = d.distance(q.x, q.y, q.z) > 0.0;
                open += air ? 1 : 0;
                mouths += air && depth < 6.0 ? 1 : 0;
            }
            open_samples += open;
            with_tunnels += open > 0 ? 1 : 0;
            if (!found_closed && p.cave_m <= -50.0) {
                closed_dir = n;
                found_closed = true;
            }
        }
    }
    INFO("columns " << columns << ", with passages " << with_tunnels << ", mouths " << mouths << ", open samples "
                    << open_samples);
    REQUIRE(columns > 200);
    CHECK(with_tunnels > columns / 50);
    CHECK(with_tunnels < columns / 2);
    CHECK(mouths > 0);
    // A chunk-sized box in the band away from every system proves solid; the phase-1 caves (everywhere in the band)
    // cannot prove it.
    REQUIRE(found_closed);
    const double ground = ground_at(*t, closed_dir, home.radius);
    const math::dvec3 c = closed_dir * (ground - 250.0);
    const auto box_around = [](const math::dvec3& m) {
        const auto lo = [](double v) {
            return static_cast<std::int64_t>(std::floor(v / 0.5)) - 16;
        };
        return voxel::LatticeBox{.lo = {lo(m.x), lo(m.y), lo(m.z)}, .hi = {lo(m.x) + 32, lo(m.y) + 32, lo(m.z) + 32}};
    };
    // The box's local rounding bound (procgen::lattice_range) is a sliver of the global one: the canyon's layers
    // and the rifts' steps far away pass none of their error here.
    {
        const procgen::Lattice fine{.spacing_m = 0.5 / 256.0, .origin_m = {0.0, 0.0, 0.0}};
        const auto b = box_around(c);
        const procgen::LatticePoint mid{(b.lo[0] + b.hi[0]) * 128, (b.lo[1] + b.hi[1]) * 128,
                                        (b.lo[2] + b.hi[2]) * 128};
        const auto local = procgen::lattice_range(d.program(), fine, mid, 14.0);
        const auto global = procgen::lattice_bounds(d.program());
        for (std::size_t o = 0; o < local.size(); ++o) {
            MESSAGE(d.program().outputs[o].name << ": " << local[o].lo << " to " << local[o].hi << ", error "
                                                << local[o].error << " (global " << global[o].error << ")");
            CHECK(local[o].error <= global[o].error);
        }
    }
    CHECK(d.classify(box_around(c)) == voxel::BoxClass::solid);
    auto phase1 = build_catalog({{"biomes/grassland.biome.json",
                                  R"({"veach_biome": 1, "id": "space:grassland", "extends": "space:grassland",
        "features": [{"id": "caves", "kind": "space:caves@1"}]})"}});
    REQUIRE(phase1);
    const auto t1 = terrain_of(s, home, *phase1);
    CHECK(t1->density()->classify(box_around(c)) == voxel::BoxClass::surface);
}

TEST_CASE(
    "[biomes.AC17] caves follow the ground: passages within 40 m of it, opening at mouths, the scatter kept off") {
    // The grassland's space:caves@3 (ADR 0152) over AC11's patch: some columns hold passages, every one of them within
    // 40 m of the ground (`depth` 30 m, a chamber's half height and the walls' roughness), some open at the ground,
    // and there the query's cave_open says so (what the scatter keeps off).
    const vs::StarSystem s = realized(0.01);
    const vs::RealizedBody& home = *s.home();
    const auto t = terrain_of(s, home, builtin());
    const voxel::ProgramDensity& d = *t->density();
    int columns = 0, with_tunnels = 0, mouths = 0, deep = 0, open_marked = 0;
    for (int i = 0; i < 40; ++i) {
        for (int j = 0; j < 40; ++j) {
            const math::dvec3 n = direction(13.2 + 0.025 * i, -170.4 + 0.035 * j);
            const vs::TerrainPoint p = t->query(n * home.radius);
            if (p.biome != "space:grassland" && p.biome != "space:seabed") {
                continue;
            }
            ++columns;
            const double ground = ground_at(*t, n, home.radius);
            int open = 0;
            bool mouth = false;
            for (double depth = 1.0; depth < 120.0; depth += 1.0) {
                const math::dvec3 q = n * (ground - depth);
                if (d.distance(q.x, q.y, q.z) > 0.0) {
                    ++open;
                    mouth = mouth || depth < 4.0;
                    deep += depth > 40.0 ? 1 : 0;
                }
            }
            with_tunnels += open > 0 ? 1 : 0;
            mouths += mouth ? 1 : 0;
            if (mouth) {
                const vs::TerrainPoint g = t->query(n * ground);
                open_marked += g.cave_open_m > -1.5 ? 1 : 0;
            }
        }
    }
    INFO("columns " << columns << ", with passages " << with_tunnels << ", mouths " << mouths << ", marked open "
                    << open_marked << ", air deeper than 40 m " << deep);
    REQUIRE(columns > 200);
    CHECK(with_tunnels > 0);
    CHECK(with_tunnels < columns / 2);
    CHECK(mouths > 0);
    CHECK(deep == 0);
    CHECK(open_marked * 2 >= mouths);
}

TEST_CASE("[biomes.AC12] a canyon system: a deep gorge with layered walls (cliffs over benches) and side canyons") {
    const vs::StarSystem s = realized(0.1);
    const vs::RealizedBody& home = *s.home();
    const auto t = terrain_of(s, home, builtin());
    const math::dvec3 at = strongest(*t, home.radius, "space:desert/canyons");
    // A transect 8 km across the canyon, 10 m apart, both ways (east-west and north-south).
    const math::dvec3 east = math::normalize(math::cross(math::dvec3(0.0, 1.0, 0.0), at));
    const math::dvec3 north = math::cross(at, east);
    int cliffs = 0, benches = 0;
    double deepest = 0.0;
    for (const math::dvec3& axis : {east, north}) {
        std::vector<double> h;
        for (int i = -400; i <= 400; ++i) {
            const math::dvec3 n = math::normalize(at * home.radius + axis * (10.0 * i));
            h.push_back(t->query(n * home.radius).height_m);
        }
        const double rim = std::max(h.front(), h.back());
        deepest = std::max(deepest, rim - *std::min_element(h.begin(), h.end()));
        for (std::size_t i = 1; i < h.size(); ++i) {
            const double slope = std::fabs(h[i] - h[i - 1]) / 10.0;
            const bool inside = std::min(h[i], h[i - 1]) < rim - 50.0;
            cliffs += inside && slope > 1.2 ? 1 : 0;    // steeper than 50 degrees
            benches += inside && slope < 0.15 ? 1 : 0;  // flatter than 9 degrees
        }
    }
    INFO("deepest " << deepest << " m (relief " << home.relief << "), cliff steps " << cliffs << ", bench steps "
                    << benches);
    CHECK(deepest > 0.25 * home.relief);
    CHECK(cliffs >= 6);
    CHECK(benches >= 20);
    // Side canyons: the canyon's carve reaches well beyond its rim somewhere near it.
    double side = 0.0;
    for (int i = -20; i <= 20; ++i) {
        for (int j = -20; j <= 20; ++j) {
            const math::dvec3 n = math::normalize(at * home.radius + east * (500.0 * i) + north * (500.0 * j));
            for (const auto& f : t->query(n * home.radius).features) {
                if (f.feature == "space:desert/canyons" && (std::abs(i) > 8 || std::abs(j) > 8)) {
                    side = std::max(side, -f.meters);
                }
            }
        }
    }
    INFO("deepest cut beyond 4 km of the strongest place: " << side << " m");
    CHECK(side > 0.1 * home.relief);
}

TEST_CASE("[biomes.AC14] a mountain range is a chain of ridges and valleys, steep on its faces, low at its feet") {
    const vs::StarSystem s = realized(0.1);
    const vs::RealizedBody& home = *s.home();
    const auto t = terrain_of(s, home, builtin());
    const math::dvec3 at = strongest(*t, home.radius, "space:temperate/ranges");
    const math::dvec3 east = math::normalize(math::cross(math::dvec3(0.0, 1.0, 0.0), at));
    const math::dvec3 north = math::cross(at, east);
    // Two transects 40 km long, 50 m apart: crests (the highest point within 1.5 km, standing 100 m over the
    // lowest on both sides) and steep faces.
    int crests = 0, steep = 0;
    double highest = -1e9, lowest = 1e9;
    for (const math::dvec3& axis : {east, north}) {
        std::vector<double> h;
        for (int i = -400; i <= 400; ++i) {
            const math::dvec3 n = math::normalize(at * home.radius + axis * (50.0 * i));
            double meters = 0.0;
            for (const auto& f : t->query(n * home.radius).features) {
                meters += f.feature == "space:temperate/ranges" ? f.meters : 0.0;
            }
            h.push_back(meters);
        }
        for (std::size_t i = 30; i + 30 < h.size(); ++i) {
            const auto [lo_l, hi_l] = std::minmax_element(h.begin() + static_cast<std::ptrdiff_t>(i) - 30,
                                                          h.begin() + static_cast<std::ptrdiff_t>(i));
            const auto [lo_r, hi_r] = std::minmax_element(h.begin() + static_cast<std::ptrdiff_t>(i) + 1,
                                                          h.begin() + static_cast<std::ptrdiff_t>(i) + 31);
            crests += h[i] >= *hi_l && h[i] >= *hi_r && h[i] - *lo_l > 100.0 && h[i] - *lo_r > 100.0 ? 1 : 0;
        }
        for (std::size_t i = 1; i < h.size(); ++i) {
            steep += std::fabs(h[i] - h[i - 1]) / 50.0 > 0.6 ? 1 : 0;
        }
        highest = std::max(highest, *std::max_element(h.begin(), h.end()));
        lowest = std::min(lowest, *std::min_element(h.begin(), h.end()));
    }
    INFO("crests " << crests << ", steep steps " << steep << ", the range adds " << lowest << " to " << highest
                   << " m (relief " << home.relief << ")");
    CHECK(crests >= 6);
    CHECK(steep >= 20);
    CHECK(highest > 0.7 * home.relief);
    CHECK(highest - lowest > 0.5 * home.relief);
}

TEST_CASE("[biomes.AC15] chunks sample the same with their box's specialized program, and evaluate less") {
    const vs::StarSystem s = realized(0.1);
    const vs::RealizedBody& home = *s.home();
    const auto t = terrain_of(s, home, builtin());
    const voxel::ProgramDensity& d = *t->density();
    REQUIRE(d.settings().specialize);
    voxel::ProgramDensitySettings off = d.settings();
    off.specialize = false;
    auto whole = voxel::ProgramDensity::make(d.program(), off);
    REQUIRE(whole);
    // Chunks at the ground of a canyon, a range and plain grassland, at a few levels.
    const procgen::Lattice lod0{.spacing_m = voxel::lod0_cell_meters, .origin_m = {0.0, 0.0, 0.0}};
    int compared = 0, lighter = 0;
    for (const math::dvec3& n : {strongest(*t, home.radius, "space:desert/canyons"),
                                 strongest(*t, home.radius, "space:temperate/ranges"), direction(20.0, 0.0)}) {
        const double ground = ground_at(*t, n, home.radius);
        for (int level = 0; level < 5; level += 2) {
            const double size = voxel::lod0_cell_meters * static_cast<double>(voxel::chunk_units(level));
            const math::dvec3 p = n * ground;
            const voxel::ChunkKey key{.level = static_cast<std::uint8_t>(level),
                                      .x = static_cast<std::int32_t>(std::floor(p.x / size)),
                                      .y = static_cast<std::int32_t>(std::floor(p.y / size)),
                                      .z = static_cast<std::int32_t>(std::floor(p.z / size))};
            voxel::ChunkSamples a, b;
            d.sample(key, 0x3F, a);
            (*whole)->sample(key, 0x3F, b);
            bool same = a.grid.size() == b.grid.size() && a.has_surface == b.has_surface;
            for (std::size_t i = 0; same && i < a.grid.size(); ++i) {
                same = a.grid[i].distance == b.grid[i].distance && a.grid[i].material == b.grid[i].material;
            }
            for (std::size_t f = 0; same && f < 6; ++f) {
                same = a.faces[f].size() == b.faces[f].size() &&
                       std::equal(a.faces[f].begin(), a.faces[f].end(), b.faces[f].begin(),
                                  [](const voxel::Sample& x, const voxel::Sample& y) {
                                      return x.distance == y.distance && x.material == y.material;
                                  });
            }
            CHECK(same);
            ++compared;
            const auto o = voxel::chunk_origin(key);
            const std::int64_t step = voxel::cell_units(level);
            const std::int64_t half = voxel::chunk_cells / 2;
            const procgen::FieldProgram local =
                procgen::specialize(d.program(), lod0, {o[0] + half * step, o[1] + half * step, o[2] + half * step},
                                    std::sqrt(3.0) * static_cast<double>((half + 2) * step) * voxel::lod0_cell_meters);
            lighter += local.noise_octaves < d.program().noise_octaves ? 1 : 0;
        }
    }
    CHECK(compared == 9);
    CHECK(lighter == 9);  // every box is far from some biome or feature
}

TEST_CASE(
    "[biomes.AC16] coarse chunks sample the same in specialized parts, "
    "batched distances equal one at a time") {
    const vs::StarSystem s = realized(0.1);
    const vs::RealizedBody& home = *s.home();
    const auto t = terrain_of(s, home, builtin());
    const voxel::ProgramDensity& d = *t->density();
    REQUIRE(d.settings().tile > 0);
    voxel::ProgramDensitySettings one_program = d.settings();
    one_program.tile = 0;  // the chunk's program over the whole grid (VCH-168's sampling)
    auto plain = voxel::ProgramDensity::make(d.program(), one_program);
    REQUIRE(plain);
    // Chunks from the ground's own level to coarse ones that span biomes and
    // features, at a canyon and grassland.
    int compared = 0;
    for (const math::dvec3& n : {strongest(*t, home.radius, "space:desert/canyons"), direction(20.0, 0.0)}) {
        const double ground = ground_at(*t, n, home.radius);
        for (const int level : {0, 5, 8, 11}) {
            const double size = voxel::lod0_cell_meters * static_cast<double>(voxel::chunk_units(level));
            const math::dvec3 p = n * ground;
            const voxel::ChunkKey key{.level = static_cast<std::uint8_t>(level),
                                      .x = static_cast<std::int32_t>(std::floor(p.x / size)),
                                      .y = static_cast<std::int32_t>(std::floor(p.y / size)),
                                      .z = static_cast<std::int32_t>(std::floor(p.z / size))};
            voxel::ChunkSamples a, b;
            d.sample(key, 0x3F, a);
            (*plain)->sample(key, 0x3F, b);
            CHECK(a.has_surface == b.has_surface);
            CHECK(voxel::samples_hash(a) == voxel::samples_hash(b));
            for (std::size_t f = 0; f < 6; ++f) {
                CHECK(std::equal(a.faces[f].begin(), a.faces[f].end(), b.faces[f].begin(), b.faces[f].end(),
                                 [](const voxel::Sample& x, const voxel::Sample& y) {
                                     return x.distance == y.distance && x.material == y.material;
                                 }));
            }
            ++compared;
        }
        // A scatter cell's ground queries: distances() in one specialized batch,
        // distance() one at a time.
        HashStream pick = HashStream::make(16, "biomes.distances", static_cast<std::uint64_t>(compared));
        const math::dvec3 e1 = math::normalize(math::cross(n, math::dvec3(0.0, 1.0, 0.0)));
        const math::dvec3 e2 = math::cross(n, e1);
        std::vector<std::array<double, 3>> points;
        for (int i = 0; i < 400; ++i) {
            const math::dvec3 q = n * (ground + static_cast<double>(pick.range(-4000, 4000)) * 1.0e-3) +
                                  e1 * (static_cast<double>(pick.range(-40000, 40000)) * 1.0e-3) +
                                  e2 * (static_cast<double>(pick.range(-40000, 40000)) * 1.0e-3);
            points.push_back({q.x, q.y, q.z});
        }
        std::vector<double> batch(points.size());
        d.distances(points, batch);
        int differ = 0;
        for (std::size_t i = 0; i < points.size(); ++i) {
            differ += batch[i] == d.distance(points[i][0], points[i][1], points[i][2]) ? 0 : 1;
        }
        CHECK(differ == 0);
    }
    CHECK(compared == 8);
}
