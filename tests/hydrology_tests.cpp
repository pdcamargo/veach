// Lakes and rivers from drainage, and a coastline that stays one line (VCH-155, VCH-233,
// docs/specs/lakes-and-rivers/spec.md, ADR 0149). The hashes were committed from macOS arm64; Windows x64 CI checks
// them (canonical code, ADR 0043): a changed hash is a version bump, never a test update.

#include "support/test_support.hpp"

#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>
#include <veach/procgen/field_map.hpp>
#include <veach/procgen/hydrology.hpp>
#include <veach/space/biomes.hpp>
#include <veach/space/gen/address.hpp>
#include <veach/space/ocean.hpp>
#include <veach/space/realization.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <ostream>  // doctest prints string_view and string operands (MSVC needs it declared)
#include <string>
#include <vector>

using namespace veach;
namespace pg = veach::procgen;
namespace vs = veach::space;

namespace {

std::string hex(std::uint64_t v) {
    return std::format("0x{:016x}", v);
}

/// Hills falling toward the grid's west edge (the outlet), a valley down the middle, and a closed hollow 6 m deep in
/// the valley's upper half, with hashed roughness.
std::vector<float> valley_with_hollow(std::uint32_t n, double cell_m) {
    std::vector<float> h(std::size_t{n} * n);
    for (std::uint32_t j = 0; j < n; ++j) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const double x = i * cell_m;
            const double y = (j - 0.5 * (n - 1)) * cell_m;
            const double valley = std::max(0.0, 40.0 - std::fabs(y) * 0.25);
            const double hx = (i - 0.7 * n) * cell_m;
            const double hollow = 6.0 * std::max(0.0, 1.0 - (hx * hx + y * y) / (120.0 * 120.0));
            const double rough = static_cast<double>(hash(3u, std::uint64_t{j} * n + i) >> 40) / 16777216.0;
            h[std::size_t{j} * n + i] = static_cast<float>(20.0 + 0.02 * x + 40.0 - valley - hollow + 0.3 * rough);
        }
    }
    return h;
}

pg::HydrologySettings test_settings(std::uint32_t n, double cell_m) {
    pg::HydrologySettings s;
    s.width = n;
    s.height = n;
    s.cell_m = cell_m;
    s.river_area_m2 = 400.0 * cell_m * cell_m;
    s.full_area_m2 = 3000.0 * cell_m * cell_m;
    s.width_m = {12.0, 30.0};
    s.depth_m = {1.0, 3.0};
    s.lake_min_depth_m = 1.0;
    s.lake_min_area_m2 = 20.0 * cell_m * cell_m;
    s.seed = 5;
    return s;
}

}  // namespace

TEST_CASE("[lakes-rivers.AC1] hydrology: a hollow fills to its spill level, a river runs to the outlet, canonical") {
    constexpr std::uint32_t n = 128;
    constexpr double cell = 10.0;
    const std::vector<float> ground = valley_with_hollow(n, cell);
    const pg::HydrologySettings s = test_settings(n, cell);
    auto r = pg::hydrology(ground, s);
    REQUIRE_MESSAGE(r.has_value(), (r ? std::string() : r.error().message));
    CHECK(r->lake_count >= 1);
    CHECK(r->river_nodes > 50);

    // A lake is flat: its nodes stand at one level per lake, above their ground.
    std::map<float, int> lake_levels;
    for (std::size_t k = 0; k < ground.size(); ++k) {
        if (r->kind[k] == pg::HydrologyResult::lake) {
            CHECK(r->level[k] > r->ground[k]);
            ++lake_levels[r->level[k]];
        }
    }
    CHECK(!lake_levels.empty());
    CHECK(lake_levels.size() <= r->lake_count);
    // Water is where its surface is above the ground, and only there; dry nodes keep it under their ground.
    for (std::size_t k = 0; k < ground.size(); ++k) {
        const bool wet = r->kind[k] == pg::HydrologyResult::river || r->kind[k] == pg::HydrologyResult::lake;
        if (!wet) {
            CHECK(r->level[k] < r->ground[k]);
        }
    }
    // The river reaches the outlet: river nodes next to the west border.
    int at_outlet = 0;
    for (std::uint32_t j = 0; j < n; ++j) {
        at_outlet += r->kind[std::size_t{j} * n + 1] == pg::HydrologyResult::river ? 1 : 0;
    }
    CHECK(at_outlet >= 1);

    auto again = pg::hydrology(ground, s);
    REQUIRE(again.has_value());
    CHECK(pg::hydrology_hash(*again) == pg::hydrology_hash(*r));
    MESSAGE("hydrology " << hex(pg::hydrology_hash(*r)) << ", " << r->lake_count << " lakes, " << r->river_nodes
                         << " river nodes");
    CHECK(hex(pg::hydrology_hash(*r)) == "0xf3891ca23ae6418a");
}

TEST_CASE("[lakes-rivers.AC2] hydrology: basins dug behind dams on valley floors hold lakes, bad settings fail") {
    constexpr std::uint32_t n = 160;
    constexpr double cell = 10.0;
    std::vector<float> ground = valley_with_hollow(n, cell);
    pg::HydrologySettings s = test_settings(n, cell);
    s.lakes = 2;
    s.lake_radius_m = {80.0, 120.0};
    s.lake_depth_m = {4.0, 6.0};
    s.lake_rise_m = {3.0, 5.0};
    s.lake_area_m2 = {100.0 * cell * cell, 1.0e9};
    s.lake_spacing_m = 400.0;
    auto r = pg::hydrology(ground, s);
    REQUIRE_MESSAGE(r.has_value(), (r ? std::string() : r.error().message));
    CHECK(r->dug >= 1);
    CHECK(r->lake_count >= r->dug);
    // The dug lakes are larger than the natural hollow alone.
    auto plain = pg::hydrology(ground, test_settings(n, cell));
    REQUIRE(plain.has_value());
    CHECK(r->lake_nodes > plain->lake_nodes);

    pg::HydrologySettings bad = s;
    bad.width_m = {30.0, 10.0};
    CHECK(!pg::hydrology(ground, bad).has_value());
    bad = s;
    bad.width = 7;
    CHECK(!pg::hydrology(ground, bad).has_value());
}

namespace {

struct Home {
    std::optional<vs::StarSystem> system;
    const vs::RealizedBody* body = nullptr;
};

Home home_system() {
    Home h;
    const std::uint64_t address = ::space::gen::parse_system_address("S:1000400100008000")->value;
    auto system = vs::realize({.seed = 42, .system = address, .scale = 0.1});
    REQUIRE(system.has_value());
    h.system = std::move(*system);
    h.body = h.system->home();
    return h;
}

}  // namespace

TEST_CASE("[lakes-rivers.AC3] a region's rivers and lakes: canonical queries, the map's water, the drawn surface") {
    // A temperate planet whose one small region by the sea erodes and gathers its water: 128 nodes.
    constexpr std::string_view planet = R"({
      "veach_planet": 1, "id": "test:rivers", "extends": "space:temperate", "priority": 100,
      "erosion": { "regions": [ {
        "id": "rivers", "at": "space:grassland/rivers", "size": { "relief": 4 }, "nodes": 128,
        "exclude": ["detail"], "coast": { "relief": 2 }, "seek": "area",
        "erosion": { "iterations": 30, "incision": 0.02, "routing": "mfd", "diffusion": 0.1, "channel": 40 },
        "detail": { "keep": 0.3 },
        "water": {
          "rivers": { "area": 0.01, "full": 0.2, "width_m": [20, 50], "depth_m": [1, 3] },
          "lakes": { "count": 1, "radius_m": [150, 220], "depth_m": [5, 8], "rise_m": [3, 5], "on": [0.01, 0.5],
                     "spacing_m": 800, "border": 0.25 },
          "calm_m": [10, 40], "banks_m": 50, "wetness": 0.5
        }
      } ] }
    })";
    const std::vector<vs::BiomeFile> files{{.path = "biomes/rivers.planet.json", .text = std::string(planet)}};
    auto catalog = vs::build_biome_catalog(files);
    REQUIRE_MESSAGE(catalog.has_value(), (catalog ? std::string() : catalog.error().message));
    Home home = home_system();
    const test::TempProject dir("hydrology-cache");
    JobSystem jobs(0);
    vs::TerrainOptions options{.planet_type = "test:rivers"};
    options.erosion_cache = dir.path();
    options.jobs = &jobs;
    auto terrain = vs::planet_terrain(*home.system, *home.body, *catalog, options);
    REQUIRE_MESSAGE(terrain.has_value(), (terrain ? std::string() : terrain.error().message));
    REQUIRE((*terrain)->erosion_regions().size() == 1);
    CHECK((*terrain)->has_inland_water());
    const auto maps = (*terrain)->water_maps();
    REQUIRE(maps.size() == 1);
    const pg::FieldMap& map = *maps[0].map;
    for (const char* name : {"water", "level", "flow_e", "flow_n", "calm", "bank"}) {
        CHECK(map.find(name) >= 0);
    }

    // The deepest node: the canonical query finds water there, its surface at the map's level, the ground under it.
    const auto& water = map.channel(static_cast<std::size_t>(map.find("water"))).values;
    const auto& weight = map.channel(static_cast<std::size_t>(map.find("weight"))).values;
    std::size_t deepest = 0;
    for (std::size_t k = 0; k < water.size(); ++k) {
        if (weight[k] > 0.999f && water[k] > water[deepest]) {
            deepest = k;
        }
    }
    REQUIRE(water[deepest] > 0.5f);
    const auto d = map.chart().node_direction(static_cast<double>(deepest % 128), static_cast<double>(deepest / 128));
    const math::dvec3 at = math::dvec3{d[0], d[1], d[2]} * home.body->radius;
    const vs::InlandWater w = (*terrain)->inland_water(std::span(&at, 1)).front();
    CHECK(w.water());
    CHECK(w.depth_m > 0.3);
    CHECK(w.bank > 0.9);
    const float ground = (*terrain)->heights(std::span(&at, 1)).front();
    CHECK(w.level_m == doctest::Approx(static_cast<double>(ground) + w.depth_m).epsilon(1e-3));
    // Far away: none.
    const math::dvec3 far{-at.x, at.y, -at.z};
    CHECK(!(*terrain)->inland_water(std::span(&far, 1)).front().water());

    // The drawn surface: a mesh over the water, a little under the banks.
    const vs::InlandWaterPatch patch = vs::inland_water_patch(map, home.body->radius, maps[0].datum_m);
    REQUIRE(patch.mesh != nullptr);
    CHECK(patch.mesh->indices.size() % 3 == 0);
    CHECK(patch.mesh->vertices.size() % 3 == 0);
    CHECK(patch.key == map.hash());

    MESSAGE("map " << hex(map.hash()) << ", terrain " << hex((*terrain)->terrain_hash()));
    CHECK(hex(map.hash()) == "0xb6984f22ebc074b6");
}

TEST_CASE("[lakes-rivers.AC4] the coast is one line: no sandbars or islets off home's beaches, no puddles behind") {
    // The slice's home without its eroded regions (they change nothing at the coast).
    Home home = home_system();
    auto catalog = vs::build_biome_catalog({});
    REQUIRE(catalog.has_value());
    vs::TerrainOptions options;
    for (const char* region : {"canyon", "range", "rivers"}) {
        options.disabled_features.insert(std::format("space:temperate/erosion.{}", region));
    }
    auto terrain = vs::planet_terrain(*home.system, *home.body, *catalog, options);
    REQUIRE_MESSAGE(terrain.has_value(), (terrain ? std::string() : terrain.error().message));
    const double sea = *(*terrain)->sea_level_m();
    const double radius = home.body->radius;
    const double deg = 3.141592653589793 / 180.0;
    const auto direction = [&](double lat, double lon) {
        return math::dvec3{std::cos(lat) * std::cos(lon), std::sin(lat), -std::cos(lat) * std::sin(lon)};
    };
    // A 6 km square around the beach (38.613 N, 60.353 W), 30 m apart: its land and its sea, each in pieces connected
    // along the grid. Small pieces (under a hectare and a half: 16 points) are the islets and puddles the meter band
    // made on the flat coast before the fix (hundreds of them here).
    const math::dvec3 center = direction(38.613 * deg, -60.353 * deg);
    const math::dvec3 east = math::normalize(math::cross(math::dvec3{0.0, 1.0, 0.0}, center));
    const math::dvec3 north = math::cross(center, east);
    constexpr int n = 201;
    std::vector<math::dvec3> points;
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            points.push_back(
                math::normalize(center * radius + east * (30.0 * (i - n / 2)) + north * (30.0 * (j - n / 2))) * radius);
        }
    }
    const std::vector<float> h = (*terrain)->heights(points);
    std::vector<int> piece(points.size(), -1);
    std::vector<int> sizes;
    std::vector<bool> land;
    for (std::size_t start = 0; start < points.size(); ++start) {
        if (piece[start] >= 0) {
            continue;
        }
        const bool dry = h[start] > sea;
        const int id = static_cast<int>(sizes.size());
        sizes.push_back(0);
        land.push_back(dry);
        std::vector<std::size_t> open{start};
        piece[start] = id;
        while (!open.empty()) {
            const std::size_t c = open.back();
            open.pop_back();
            ++sizes.back();
            const int ci = static_cast<int>(c % n);
            const int cj = static_cast<int>(c / n);
            for (const auto& [di, dj] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
                const int i = ci + di;
                const int j = cj + dj;
                if (i < 0 || j < 0 || i >= n || j >= n) {
                    continue;
                }
                const auto m = static_cast<std::size_t>(j * n + i);
                if (piece[m] < 0 && (h[m] > sea) == dry) {
                    piece[m] = id;
                    open.push_back(m);
                }
            }
        }
    }
    int islets = 0, puddles = 0, land_pieces = 0, sea_pieces = 0;
    for (std::size_t k = 0; k < sizes.size(); ++k) {
        (land[k] ? land_pieces : sea_pieces) += 1;
        if (sizes[k] < 16) {
            (land[k] ? islets : puddles) += 1;
        }
    }
    MESSAGE(land_pieces << " pieces of land, " << sea_pieces << " of sea; " << islets << " islets, " << puddles
                        << " puddles");
    REQUIRE(land_pieces >= 1);
    REQUIRE(sea_pieces >= 1);
    CHECK(islets <= 3);
    CHECK(puddles <= 3);
}
