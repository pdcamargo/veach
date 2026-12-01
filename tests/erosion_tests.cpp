// Erosion at generation (VCH-175, docs/specs/erosion/spec.md, ADR 0118): the erosion solver, field maps, the
// veach:map@1 node, and a planet type's erosion regions cached on disk. The hashes were committed from macOS arm64;
// Windows x64 CI checks them (canonical code, ADR 0043): a changed hash is a version bump, never a test update.

#include "support/test_support.hpp"

#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>
#include <veach/procgen/erosion.hpp>
#include <veach/procgen/field_graph.hpp>
#include <veach/procgen/field_map.hpp>
#include <veach/runtime/terrain_surface.hpp>
#include <veach/space/biomes.hpp>
#include <veach/space/gen/address.hpp>
#include <veach/space/ocean.hpp>
#include <veach/space/realization.hpp>
#include <veach/space/surface.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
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

/// A plateau 300 m high cut by a V valley that falls toward the grid's west edge, with a little hashed roughness.
std::vector<float> valley_plateau(std::uint32_t n, double cell_m) {
    std::vector<float> h(std::size_t{n} * n);
    for (std::uint32_t j = 0; j < n; ++j) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const double x = i * cell_m;
            const double y = (j - 0.5 * (n - 1)) * cell_m;
            const double valley = std::max(0.0, 250.0 - std::fabs(y) * 1.2) * (0.6 + 0.4 * x / (n * cell_m));
            const double rough = static_cast<double>(hash(7u, std::uint64_t{j} * n + i) >> 40) / 16777216.0;
            h[std::size_t{j} * n + i] = static_cast<float>(300.0 - valley + 2.0 * rough);
        }
    }
    return h;
}

pg::ErosionSettings test_settings(std::uint32_t n) {
    pg::ErosionSettings s;
    s.width = n;
    s.height = n;
    s.cell_m = 20.0;
    s.iterations = 40;
    s.incision = 0.01;
    s.channel_area_m2 = 20.0 * 400.0;
    s.weathering = 1.0;
    s.weathering_slope = 0.2;
    s.sediment_decay = 0.02;
    s.drainage_every = 2;
    s.flood_every = 8;
    s.roughness_m = 0.5;
    s.seed = 42;
    // Soft beds under hard ones, 40 m apart.
    for (int k = 0; k < 12; ++k) {
        s.strata.push_back({.bottom_m = k * 40.0, .erodibility = 1.5, .weathering = 1.0, .talus = 0.7});
        s.strata.push_back({.bottom_m = k * 40.0 + 25.0, .erodibility = 0.3, .weathering = 0.03, .talus = 4.0});
    }
    return s;
}

/// A map around +Z: `nodes` a side, channel "v" a bump of height 10 inside a ring of zeros.
std::shared_ptr<const pg::FieldMap> bump_map(std::uint32_t nodes, double cell) {
    pg::FieldMap::Channel c{.name = "v", .values = std::vector<float>(std::size_t{nodes} * nodes, 0.0f), .outside = 0};
    for (std::uint32_t j = 2; j + 2 < nodes; ++j) {
        for (std::uint32_t i = 2; i + 2 < nodes; ++i) {
            const double x = (i - 0.5 * (nodes - 1)) / (0.5 * (nodes - 4));
            const double y = (j - 0.5 * (nodes - 1)) / (0.5 * (nodes - 4));
            const double r2 = x * x + y * y;
            c.values[std::size_t{j} * nodes + i] = static_cast<float>(r2 < 1.0 ? 10.0 * (1.0 - r2) * (1.0 - r2) : 0.0);
        }
    }
    auto map = pg::FieldMap::make(pg::MapChart::around({0.0, 0.0, 1.0}, cell, nodes, nodes), {std::move(c)});
    REQUIRE_MESSAGE(map.has_value(), (map ? std::string() : map.error().message));
    return *map;
}

std::array<double, 3> unit(double x, double y, double z) {
    const double l = std::sqrt(x * x + y * y + z * z);
    return {x / l, y / l, z / l};
}

}  // namespace

TEST_CASE("[erosion.AC1] erosion is canonical: the same bits on any number of threads, a committed hash") {
    constexpr std::uint32_t n = 96;
    const std::vector<float> input = valley_plateau(n, 20.0);
    const pg::ErosionSettings s = test_settings(n);
    auto alone = pg::erode(input, s);
    REQUIRE(alone.has_value());
    JobSystem four(4);
    JobSystem all(0);
    auto with_four = pg::erode(input, s, &four);
    auto with_all = pg::erode(input, s, &all);
    REQUIRE(with_four.has_value());
    REQUIRE(with_all.has_value());
    const std::uint64_t h = pg::erosion_hash(*alone);
    CHECK(pg::erosion_hash(*with_four) == h);
    CHECK(pg::erosion_hash(*with_all) == h);
    MESSAGE("erosion hash " << hex(h));
    CHECK(hex(h) == "0xeef3101482322a13");
}

TEST_CASE("[erosion.AC2] erosion carves: rivers cut the valley, debris collects as sediment, held nodes stay") {
    constexpr std::uint32_t n = 96;
    const std::vector<float> input = valley_plateau(n, 20.0);
    pg::ErosionSettings s = test_settings(n);
    s.held.assign(input.size(), 0);
    s.held[std::size_t{n / 2} * n + n / 2] = 1;  // a held node in the middle keeps its height
    auto r = pg::erode(input, s);
    REQUIRE(r.has_value());
    double removed = 0.0, sediment = 0.0, most_area = 0.0;
    for (std::size_t k = 0; k < input.size(); ++k) {
        removed += input[k] - r->height[k];
        sediment += r->sediment[k];
        most_area = std::max(most_area, static_cast<double>(r->area[k]));
        CHECK(r->sediment[k] >= 0.0f);
    }
    CHECK(removed > 0.0);
    CHECK(sediment > 0.0);
    CHECK(r->height[std::size_t{n / 2} * n + n / 2] == input[std::size_t{n / 2} * n + n / 2]);
    // The valley drains most of the grid to the west edge.
    CHECK(most_area > 0.1 * n * n * 400.0);

    s.strata = {{.bottom_m = 100.0, .erodibility = 1.0, .weathering = 1.0, .talus = 1.0},
                {.bottom_m = 50.0, .erodibility = 1.0, .weathering = 1.0, .talus = 1.0}};
    auto unsorted = pg::erode(input, s);
    REQUIRE_FALSE(unsorted.has_value());
    CHECK(unsorted.error().code == ErrorCode::procgen_erosion_invalid);
    CHECK_FALSE(pg::erode(std::span(input).first(10), s).has_value());
}

TEST_CASE("[erosion.AC3] a field map is a B-spline: flat stays exact, box ranges hold every sample, outside is 0") {
    constexpr std::uint32_t nodes = 40;
    constexpr double cell = 1.0e-4;  // radians: 4 mrad across
    const auto map = bump_map(nodes, cell);
    CHECK(map->sample(0, {0.0, 0.0, 1.0}) > 9.0);
    // Past the grid, on the far side and at the grid's flat border: exactly the outside value.
    CHECK(map->sample(0, unit(0.01, 0.0, 1.0)) == 0.0);
    CHECK(map->sample(0, {0.0, 0.0, -1.0}) == 0.0);
    CHECK(map->sample(0, unit(0.5 * (nodes - 1) * cell, 0.0, 1.0)) == 0.0);
    // Every sample within a box's angle of its center lies in the box's range.
    for (int t = 0; t < 200; ++t) {
        const double cx = (static_cast<double>(hash(1u, t) >> 40) / 16777216.0 - 0.5) * nodes * cell;
        const double cy = (static_cast<double>(hash(2u, t) >> 40) / 16777216.0 - 0.5) * nodes * cell;
        const double angle = (static_cast<double>(hash(3u, t) >> 40) / 16777216.0) * 6.0 * cell;
        const auto range = map->range(0, unit(cx, cy, 1.0), angle);
        for (int k = 0; k < 16; ++k) {
            const double a = angle * 0.7 * std::cos(k * 0.4);
            const double b = angle * 0.7 * std::sin(k * 0.4);
            const double v = map->sample(0, unit(cx + a, cy + b, 1.0));
            CHECK(v >= range[0] - 1e-9);
            CHECK(v <= range[1] + 1e-9);
        }
    }
    const auto far = map->range(0, unit(0.05, 0.0, 1.0), 1e-3);
    CHECK(far[0] == 0.0);
    CHECK(far[1] == 0.0);

    // A ragged border is refused, with the fix.
    pg::FieldMap::Channel ragged{.name = "v", .values = std::vector<float>(25, 0.0f), .outside = 0.0f};
    ragged.values[1] = 1.0f;
    auto refused = pg::FieldMap::make(pg::MapChart::around({0.0, 1.0, 0.0}, cell, 5, 5), {ragged});
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().code == ErrorCode::procgen_map_invalid);

    // Saved and read back: the same map; a truncated file is refused.
    const test::TempProject dir("field-map");
    const auto path = dir.path() / "bump.vmap";
    REQUIRE(pg::save_field_map(*map, path).has_value());
    auto loaded = pg::load_field_map(path);
    REQUIRE(loaded.has_value());
    CHECK((*loaded)->hash() == map->hash());
    std::filesystem::resize_file(path, std::filesystem::file_size(path) - 9);
    auto truncated = pg::load_field_map(path);
    REQUIRE_FALSE(truncated.has_value());
    CHECK(truncated.error().code == ErrorCode::procgen_map_invalid);
}

TEST_CASE("[erosion.AC4] veach:map@1 reads a map in a field program: its values, bounds that hold, flat boxes fold") {
    constexpr std::uint32_t nodes = 40;
    constexpr double cell = 1.0e-4;
    const auto map = bump_map(nodes, cell);
    constexpr std::string_view json = R"({
      "veach_graph": 1, "id": "test:map", "inputs": { "p": "p_local", "ps": "sphere_local" },
      "nodes": [
        { "id": "bump", "type": "veach:map@1", "inputs": { "p": "ps" }, "params": { "map": "test", "channel": "v" } },
        { "id": "rock", "type": "veach:fbm@1", "inputs": { "p": "p" }, "params": { "wavelength": { "m": 30 }, "octaves": 2 } },
        { "id": "h", "type": "veach:add@1", "inputs": { "a": "bump", "b": "rock" } }
      ],
      "outputs": { "h": "h", "bump": "bump" }
    })";
    auto graph = pg::parse_field_graph(json);
    REQUIRE(graph.has_value());
    constexpr double radius = 100000.0;  // 100 km: the map is 400 m across
    auto missing = pg::compile(*graph, {.seed = 1, .radius_planet_m = radius});
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().code == ErrorCode::procgen_graph_invalid);
    auto program = pg::compile(*graph, {.seed = 1, .radius_planet_m = radius, .maps = {{"test", map}}});
    REQUIRE_MESSAGE(program.has_value(), (program ? std::string() : program.error().message));
    REQUIRE(program->maps.size() == 1);

    const pg::Lattice lattice{.spacing_m = 0.5, .origin_m = {0.0, 0.0, 0.0}};
    const auto top = static_cast<std::int64_t>(radius / 0.5);
    // A box over the bump: every evaluated sample within lattice_range's span of each output.
    const pg::LatticeBox box{.first = {-40, -40, top - 8}, .step = 5, .count = {17, 17, 4}};
    std::vector<float> out(2 * box.size());
    pg::evaluate(*program, lattice, box, out);
    const pg::LatticePoint center{0, 0, top};
    const auto ranges = pg::lattice_range(*program, lattice, center, 70.0);
    const auto bump_index = static_cast<std::size_t>(program->outputs[0].name == "bump" ? 0 : 1);
    for (std::size_t i = 0; i < box.size(); ++i) {
        const pg::LatticePoint p = box.point(i);
        const double x = static_cast<double>(p[0]) * 0.5, y = static_cast<double>(p[1]) * 0.5,
                     z = static_cast<double>(p[2]) * 0.5;
        const double l = std::sqrt(x * x + y * y + z * z);
        CHECK(out[bump_index * box.size() + i] == static_cast<float>(map->sample(0, {x / l, y / l, z / l})));
        for (std::size_t o = 0; o < 2; ++o) {
            const double v = out[o * box.size() + i];
            CHECK(v >= ranges[o].lo - ranges[o].error);
            CHECK(v <= ranges[o].hi + ranges[o].error);
        }
    }
    // Far from the map the node is provably its outside value: specialize folds it to a constant.
    const pg::LatticePoint far{20000, 0, top};
    const pg::FieldProgram folded = pg::specialize(*program, lattice, far, 8.0);
    CHECK(folded.words.size() < program->words.size());
    std::vector<float> a(2), b(2);
    pg::evaluate(*program, lattice, std::span(&far, 1), a);
    pg::evaluate(folded, lattice, std::span(&far, 1), b);
    CHECK(a[0] == b[0]);
    CHECK(a[1] == b[1]);
}

TEST_CASE("[erosion.AC5] a planet type's erosion region: eroded once, cached on disk, the terrain reads it") {
    // A temperate planet whose one small region erodes the desert's canyons: 64 nodes, a few iterations.
    constexpr std::string_view planet = R"({
      "veach_planet": 1, "id": "test:eroded", "extends": "space:temperate", "priority": 100,
      "erosion": { "regions": [ {
        "id": "canyon", "at": "space:desert/canyons", "size": { "relief": 6 }, "nodes": 64,
        "input": { "space:desert/canyons": { "kind": "space:canyons@4", "params": { "profile": "valley", "forks": 0 } } },
        "exclude": ["detail"],
        "erosion": { "iterations": 30, "incision": 0.01, "weathering": 0.05 },
        "strata": { "thickness": 0.05, "cliff": [0.3, 0.5] },
        "detail": { "keep": 0.2, "talus": 0.3 }
      } ] }
    })";
    const std::vector<vs::BiomeFile> files{{.path = "biomes/eroded.planet.json", .text = std::string(planet)}};
    auto catalog = vs::build_biome_catalog(files);
    REQUIRE_MESSAGE(catalog.has_value(), (catalog ? std::string() : catalog.error().message));
    const std::uint64_t address = ::space::gen::parse_system_address("S:1000400100008000")->value;
    auto system = vs::realize({.seed = 42, .system = address, .scale = 0.1});
    REQUIRE(system.has_value());
    const vs::RealizedBody& home = *system->home();

    const test::TempProject dir("erosion-cache");
    JobSystem jobs(0);
    vs::TerrainOptions options{.planet_type = "test:eroded"};
    options.erosion_cache = dir.path();
    options.jobs = &jobs;
    auto eroded = vs::planet_terrain(*system, home, *catalog, options);
    REQUIRE_MESSAGE(eroded.has_value(), (eroded ? std::string() : eroded.error().message));
    REQUIRE((*eroded)->erosion_regions().size() == 1);
    const vs::ErosionRegionInfo info = (*eroded)->erosion_regions()[0];
    CHECK(info.name == "test:eroded/erosion.canyon");
    CHECK(info.nodes == 64);
    CHECK(info.file_bytes > 4 * 64 * 64 * 4);
    const auto file = dir.path() / std::format("canyon-{:016x}.vmap", info.key);
    REQUIRE(std::filesystem::exists(file));
    auto loaded = pg::load_field_map(file);
    REQUIRE(loaded.has_value());
    CHECK((*loaded)->hash() == info.map_hash);

    // Built again: the same terrain, from the cache.
    auto again = vs::planet_terrain(*system, home, *catalog, options);
    REQUIRE(again.has_value());
    CHECK((*again)->terrain_hash() == (*eroded)->terrain_hash());
    CHECK((*again)->erosion_regions()[0].source != "generated");

    // Switched off: the noise terrain. The region changes the ground inside and nothing outside.
    vs::TerrainOptions off = options;
    off.disabled_features.insert("test:eroded/erosion.canyon");
    auto plain = vs::planet_terrain(*system, home, *catalog, off);
    REQUIRE(plain.has_value());
    CHECK((*plain)->terrain_hash() != (*eroded)->terrain_hash());
    CHECK((*plain)->erosion_regions().empty());
    const double lat = info.latitude_deg * 3.141592653589793 / 180.0;
    const double lon = info.longitude_deg * 3.141592653589793 / 180.0;
    const math::dvec3 center{std::cos(lat) * std::cos(lon), std::sin(lat), -std::cos(lat) * std::sin(lon)};
    const math::dvec3 away{-center.x, center.y, -center.z};
    std::vector<math::dvec3> inside, outside;
    for (int k = 0; k < 64; ++k) {
        const math::dvec3 jitter{0.002 * std::cos(k * 0.7), 0.002 * std::sin(k * 1.3), 0.002 * std::sin(k * 0.4)};
        inside.push_back(math::normalize(center + jitter) * home.radius);
        outside.push_back(math::normalize(away + jitter * 20.0) * home.radius);
    }
    const auto in_e = (*eroded)->heights(inside);
    const auto in_p = (*plain)->heights(inside);
    const auto out_e = (*eroded)->heights(outside);
    const auto out_p = (*plain)->heights(outside);
    CHECK(in_e != in_p);
    CHECK(out_e == out_p);
    MESSAGE("map " << hex(info.map_hash) << ", terrain " << hex((*eroded)->terrain_hash()));
    CHECK(hex(info.map_hash) == "0xb9a936ccbd3be2c2");
    CHECK(hex((*eroded)->terrain_hash()) == "0x6336b3d120536fea");  // caves that follow the ground (ADR 0152)
}

namespace {

/// A plane falling 3 % toward the grid's west edge, with hashed roughness: sheetwash runs straight down it.
std::vector<float> tilted_plane(std::uint32_t n, double cell_m) {
    std::vector<float> h(std::size_t{n} * n);
    for (std::uint32_t j = 0; j < n; ++j) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const double rough = static_cast<double>(hash(11u, std::uint64_t{j} * n + i) >> 40) / 16777216.0;
            h[std::size_t{j} * n + i] = static_cast<float>(100.0 + 0.03 * i * cell_m + 0.5 * rough);
        }
    }
    return h;
}

/// Channels across the middle column: nodes lower than both their north and south neighbors by a meter or more.
int channels_across(const pg::ErosionResult& r, std::uint32_t n) {
    int count = 0;
    const std::uint32_t i = n / 2;
    for (std::uint32_t j = 2; j + 2 < n; ++j) {
        const float here = r.height[std::size_t{j} * n + i];
        const float north = r.height[std::size_t{j - 1} * n + i];
        const float south = r.height[std::size_t{j + 1} * n + i];
        if (here + 1.0f <= north && here + 1.0f <= south) {
            ++count;
        }
    }
    return count;
}

}  // namespace

TEST_CASE("[erosion.AC6] multiple flow and creep: the same bits on any thread count, a few channels, not a comb") {
    constexpr std::uint32_t n = 96;
    const std::vector<float> input = tilted_plane(n, 20.0);
    pg::ErosionSettings s;
    s.width = n;
    s.height = n;
    s.cell_m = 20.0;
    s.iterations = 80;
    s.incision = 0.02;
    s.channel_area_m2 = 10.0 * 400.0;
    s.roughness_m = 0.5;
    s.seed = 42;
    auto d8 = pg::erode(input, s);
    REQUIRE(d8.has_value());

    s.multiple_flow = true;
    s.diffusion = 0.08;
    s.diffusion_slope = 0.3;
    auto alone = pg::erode(input, s);
    REQUIRE(alone.has_value());
    JobSystem four(4);
    JobSystem all(0);
    auto with_four = pg::erode(input, s, &four);
    auto with_all = pg::erode(input, s, &all);
    REQUIRE(with_four.has_value());
    REQUIRE(with_all.has_value());
    const std::uint64_t h = pg::erosion_hash(*alone);
    CHECK(pg::erosion_hash(*with_four) == h);
    CHECK(pg::erosion_hash(*with_all) == h);

    // Water spreads and creep fills the small rills: fewer channels cross the slope than D8's parallel comb.
    const int comb = channels_across(*d8, n);
    const int few = channels_across(*alone, n);
    MESSAGE("channels across the middle: d8 " << comb << ", multiple flow and creep " << few << "; hash " << hex(h));
    CHECK(few * 2 <= comb);
    CHECK(few >= 1);
    CHECK(hex(h) == "0xdbefc713b3889a76");

    // Creep past its stable limit is refused.
    s.diffusion = 0.2;
    auto unstable = pg::erode(input, s);
    REQUIRE_FALSE(unstable.has_value());
    CHECK(unstable.error().code == ErrorCode::procgen_erosion_invalid);
}

TEST_CASE("[erosion.AC7] canyon country inland: placed away from the sea, its colored beds paint the surface") {
    // A small region of the desert's canyons, inland and under 45 degrees, its beds in three formations.
    constexpr std::string_view planet = R"({
      "veach_planet": 1, "id": "test:inland", "extends": "space:temperate", "priority": 100,
      "erosion": { "regions": [ {
        "id": "canyon", "at": "space:desert/canyons", "size": { "relief": 6 }, "nodes": 64,
        "inland": { "relief": 6 }, "max_latitude": 45, "seek": "area",
        "input": { "space:desert/canyons": { "kind": "space:canyons@4", "params": { "profile": "valley", "forks": 0 } } },
        "exclude": ["detail"],
        "erosion": { "iterations": 20, "incision": 0.02, "routing": "mfd", "diffusion": 0.1 },
        "strata": { "thickness": 0.05, "cliff": [0.3, 0.5], "colors": { "formations": [
          { "color": [0.9, 0.85, 0.75], "beds": [1, 1] },
          { "color": [0.7, 0.3, 0.2], "beds": [2, 3] },
          { "color": [0.5, 0.5, 0.45], "beds": [1, 2] } ], "vary": 0 } }
      } ] }
    })";
    const std::vector<vs::BiomeFile> files{{.path = "biomes/inland.planet.json", .text = std::string(planet)}};
    auto catalog = vs::build_biome_catalog(files);
    REQUIRE_MESSAGE(catalog.has_value(), (catalog ? std::string() : catalog.error().message));
    const std::uint64_t address = ::space::gen::parse_system_address("S:1000400100008000")->value;
    auto system = vs::realize({.seed = 42, .system = address, .scale = 0.1});
    REQUIRE(system.has_value());
    const vs::RealizedBody& home = *system->home();
    const test::TempProject dir("erosion-inland");
    JobSystem jobs(0);
    vs::TerrainOptions options{.planet_type = "test:inland"};
    options.erosion_cache = dir.path();
    options.jobs = &jobs;
    auto terrain = vs::planet_terrain(*system, home, *catalog, options);
    REQUIRE_MESSAGE(terrain.has_value(), (terrain ? std::string() : terrain.error().message));
    REQUIRE((*terrain)->erosion_regions().size() == 1);
    const vs::ErosionRegionInfo info = (*terrain)->erosion_regions()[0];
    CHECK(std::fabs(info.latitude_deg) <= 45.0);

    // No open sea within the inland distance (a dry basin below sea level is land): the ocean mask on rings around.
    const double relief = std::max(home.relief, 1.0);
    const double lat = info.latitude_deg * 3.141592653589793 / 180.0;
    const double lon = info.longitude_deg * 3.141592653589793 / 180.0;
    const math::dvec3 up{std::cos(lat) * std::cos(lon), std::sin(lat), -std::cos(lat) * std::sin(lon)};
    const math::dvec3 east{-std::sin(lon), 0.0, -std::cos(lon)};
    const math::dvec3 north = math::cross(up, east);
    std::vector<math::dvec3> ring;
    for (int k = 0; k < 36; ++k) {
        const double t = k * 3.141592653589793 / 18.0;
        const double d = 6.0 * relief * (0.5 + 0.5 * (k % 2));
        ring.push_back(math::normalize(up * home.radius + east * (d * std::cos(t)) + north * (d * std::sin(t))) *
                       home.radius);
    }
    const auto sea = (*terrain)->sea_level_m();
    REQUIRE(sea.has_value());
    const water::OceanMask mask = vs::ocean_mask(**terrain, home, home.radius + *sea, {}, &jobs);
    for (const math::dvec3& p : ring) {
        CHECK(mask.kind[mask.cell_of(p)] != water::OceanMask::ocean);
    }

    // The surface's beds: the region's, colored from the plateau down; the desert's walls take them.
    auto library = load_terrain_library(vs::surface_layers(), {}, jobs);
    REQUIRE(library.has_value());
    auto surface = (*terrain)->surface(**library, false);
    REQUIRE_MESSAGE(surface.has_value(), (surface ? std::string() : surface.error().message));
    const TerrainStrata& strata = surface->strata;
    CHECK(strata.thickness_m == doctest::Approx(0.05 * relief));
    REQUIRE(strata.beds.size() > 20);
    int white = 0, red = 0;
    for (const TerrainBed& bed : strata.beds) {
        CHECK(bed.hard_from >= 0.0f);
        CHECK(bed.hard_from < 0.5f);
        white += bed.hard.x > 0.6f && bed.hard.z > 0.4f ? 1 : 0;
        red += bed.hard.x > 0.3f && bed.hard.z < 0.1f ? 1 : 0;
    }
    CHECK(white > 0);
    CHECK(red > white);
    bool painted = false;
    for (const TerrainSlot& slot : surface->slots) {
        painted = painted || (slot.strata == 1.0f && slot.rock == 1.0f);
    }
    CHECK(painted);

    // Bad colors are refused with the region named.
    std::string bad(planet);
    bad.replace(bad.find("[0.9, 0.85, 0.75]"), 17, "[2, 0.85, 0.75]");
    const std::vector<vs::BiomeFile> bad_files{{.path = "biomes/inland.planet.json", .text = bad}};
    auto refused_catalog = vs::build_biome_catalog(bad_files);
    REQUIRE(refused_catalog.has_value());
    auto refused = vs::planet_terrain(*system, home, *refused_catalog, options);
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().code == ErrorCode::biome_invalid);
    CHECK(refused.error().message.find("canyon") != std::string::npos);
}
