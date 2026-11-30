// engine/procgen (docs/specs/procgen/spec.md): field graphs and their canonical CPU interpreter. The committed values
// come from spike SP-06 (docs/research/spikes/sp-06-field-graph.md) and must not change: the macOS gate and Windows
// CI both check them (ADR 0043). Stage runtime tests are in procgen_stage_tests.cpp.

#include "support/test_support.hpp"

#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>
#include <veach/platform/fs.hpp>
#include <veach/procgen/field_graph.hpp>
#include <veach/procgen/sandbox.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <string>
#include <vector>

using namespace veach;
namespace pg = veach::procgen;

namespace {

std::string terrain_json() {
    auto text = fs::read_file(test::source_dir() / "tests/procgen/terrain.field.json");
    REQUIRE_MESSAGE(text.has_value(), (text ? std::string() : text.error().message));
    return *text;
}

pg::FieldGraph parse(std::string_view json) {
    auto graph = pg::parse_field_graph(json, "test graph");
    REQUIRE_MESSAGE(graph.has_value(), (graph ? std::string() : graph.error().message));
    return *graph;
}

pg::FieldProgram program_of(std::string_view json, const pg::BodyConstants& body) {
    auto program = pg::compile(parse(json), body);
    REQUIRE_MESSAGE(program.has_value(), (program ? std::string() : program.error().message));
    return std::move(*program);
}

pg::FieldProgram terrain(std::uint64_t seed = 42) {
    return program_of(terrain_json(), {.seed = seed, .radius_planet_m = 6.0e6});
}

/// The ops of a program as (opcode, payload) pairs.
std::vector<std::pair<pg::Op, std::vector<std::uint32_t>>> ops(const pg::FieldProgram& p) {
    std::vector<std::pair<pg::Op, std::vector<std::uint32_t>>> out;
    for (std::size_t pc = 0; pc < p.words.size(); pc += pg::op_header_words + p.words[pc + 5]) {
        const auto* payload = p.words.data() + pc + pg::op_header_words;
        out.emplace_back(static_cast<pg::Op>(p.words[pc]), std::vector(payload, payload + p.words[pc + 5]));
    }
    return out;
}

Error compile_error(std::string_view json) {
    auto graph = pg::parse_field_graph(json);
    if (graph) {
        auto program = pg::compile(*graph, {});
        REQUIRE_FALSE(program.has_value());
        return program.error();
    }
    return graph.error();
}

std::uint64_t hash_floats(std::span<const float> values) {
    std::uint64_t h = 0;
    for (const float v : values) {
        h = mix64(h ^ std::bit_cast<std::uint32_t>(v));
    }
    return h;
}

bool bit_equal(std::span<const float> a, std::span<const float> b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

/// A cave-scale graph on realized meters: what terrain density looks like at collider resolution.
constexpr std::string_view caves_json = R"({
  "veach_graph": 1, "id": "test:caves", "inputs": { "p": "p_local" },
  "nodes": [
    { "id": "tunnels", "type": "veach:fbm@1", "inputs": { "p": "p" },
      "params": { "wavelength": { "m": 24 }, "octaves": 4 } },
    { "id": "rock", "type": "veach:fbm@1", "inputs": { "p": "p" },
      "params": { "wavelength": { "m": 3 }, "octaves": 3, "gain": 0.4 } },
    { "id": "walls", "type": "veach:ridge@1", "inputs": { "x": "tunnels" }, "params": { "offset": 0.6 } },
    { "id": "density", "type": "veach:add@1", "inputs": { "a": "walls", "b": "rock" } }
  ],
  "outputs": { "density": "density" }
})";

/// 6,000 km from the center along +x, in LOD0 units of 0.5 m: a chunk on the surface of an Earth-sized body.
constexpr std::int64_t surface_x = 12'000'000;
const pg::Lattice lod0{.spacing_m = 0.5, .origin_m = {0.0, 0.0, 0.0}};

std::vector<float> eval_box(const pg::FieldProgram& p, const pg::LatticeBox& box, pg::EvalOptions o = {}) {
    std::vector<float> out(p.outputs.size() * box.size());
    pg::evaluate(p, lod0, box, out, o);
    return out;
}

}  // namespace

TEST_CASE("[procgen.AC2] field graph errors name the node and the fix") {
    const std::string head = R"({"veach_graph": 1, "id": "t", "inputs": {"p": "p_planet"}, "outputs": {"h": "n"}, )";
    const Error bare = compile_error(head + R"("nodes": [{"id": "n", "type": "veach:fbm@1", "inputs": {"p": "p"},
                            "params": {"wavelength": 1000, "octaves": 2}}]})");
    CHECK(bare.code == ErrorCode::procgen_graph_invalid);
    CHECK(bare.message.find("'n'") != std::string::npos);
    CHECK(bare.hint.find("planet_m") != std::string::npos);

    const Error version =
        compile_error(head + R"("nodes": [{"id": "n", "type": "veach:fbm@2", "inputs": {"p": "p"}, "params": {}}]})");
    CHECK(version.code == ErrorCode::procgen_graph_invalid);
    CHECK(version.hint.find("veach:fbm@1") != std::string::npos);

    const Error param = compile_error(head + R"("nodes": [{"id": "n", "type": "veach:fbm@1", "inputs": {"p": "p"},
                            "params": {"wavelength": {"planet_m": 1000}, "octaves": 2, "persistence": 0.5}}]})");
    CHECK(param.code == ErrorCode::data_unknown_field);
    CHECK(param.hint.find("gain") != std::string::npos);

    const Error cycle =
        compile_error(head + R"("nodes": [{"id": "n", "type": "veach:add@1", "inputs": {"a": "m", "b": "m"}},
                                          {"id": "m", "type": "veach:mul@1", "inputs": {"a": "n", "b": "n"}}]})");
    CHECK(cycle.code == ErrorCode::procgen_graph_invalid);
    CHECK(cycle.message.find("cycle") != std::string::npos);

    const Error position =
        compile_error(head + R"("nodes": [{"id": "n", "type": "veach:ridge@1", "inputs": {"x": "p"}}]})");
    CHECK(position.code == ErrorCode::procgen_graph_invalid);
    CHECK(position.hint.find("node's output") != std::string::npos);

    // procgen.AC5's unit check: a meter length on a planet position.
    const Error unit = compile_error(head + R"("nodes": [{"id": "n", "type": "veach:fbm@1", "inputs": {"p": "p"},
                            "params": {"wavelength": {"m": 3}, "octaves": 2}}]})");
    CHECK(unit.code == ErrorCode::procgen_graph_invalid);
    CHECK(unit.message.find("p_planet") != std::string::npos);
    CHECK(unit.hint.find("p_local") != std::string::npos);

    CHECK(compile_error("{not json").code == ErrorCode::data_parse_failed);
    CHECK(compile_error(R"({"veach_graph": 2})").hint.find("format 1") != std::string::npos);
}

TEST_CASE("[procgen.AC3] the terrain graph compiles to one op list with folded constants and hashed seeds") {
    const pg::FieldProgram p = terrain();
    const auto list = ops(p);
    REQUIRE(list.size() == 8);  // every node is reachable from the output
    CHECK(p.noise_octaves == 11);
    CHECK(p.registers <= 4);
    REQUIRE(p.outputs.size() == 1);
    CHECK(p.outputs[0].name == "height");
    CHECK(list[0].first == pg::Op::fbm);
    // continents: 6 octaves; wavelength 3,000 km on a 6,000 km planet folds to frequency 2 on the unit sphere.
    CHECK(list[0].second[0] == 6);
    CHECK(std::bit_cast<float>(list[0].second[1]) == 2.0f);
    // The seeds tests/sp06/shaders/sp06_field_handwritten.slang bakes in: veach::hash(hash(42, hash_id(node)), octave),
    // folded to 32 bits (SP-06's committed values).
    const std::array<std::uint32_t, 6> continents{0x0D1C6AB3u, 0x2CA4B71Cu, 0x95510E19u,
                                                  0x376320F1u, 0x9BE8AC0Eu, 0x8413A8EDu};
    CHECK(std::equal(continents.begin(), continents.end(), list[0].second.begin() + 5));
    // After the seeds, the lattice frequencies in double: 1 / 3,000 km, doubling per octave.
    std::uint64_t f0 = std::uint64_t{list[0].second[11]} | (std::uint64_t{list[0].second[12]} << 32);
    CHECK(std::bit_cast<double>(f0) == 1.0 / 3.0e6);
    CHECK(list[0].second.size() == 5 + 6 + 2 * 6);
    const auto mountains =
        std::find_if(list.begin() + 1, list.end(), [](const auto& op) { return op.first == pg::Op::fbm; });
    REQUIRE(mountains != list.end());
    CHECK(std::bit_cast<float>(mountains->second[1]) == 10.0f);
    CHECK(mountains->second[5] == 0x561C8B05u);
    CHECK(mountains->second[9] == 0xC3058AD7u);
    // Another body seed gives other octave seeds and nothing else.
    const auto other = ops(terrain(43));
    CHECK(other[0].second[5] != list[0].second[5]);
    CHECK(std::equal(other[0].second.begin(), other[0].second.begin() + 5, list[0].second.begin()));
    CHECK(std::equal(other[0].second.begin() + 11, other[0].second.end(), list[0].second.begin() + 11));
    // The graph hash is the cache key: same text, same hash; the program carries it.
    CHECK(parse(terrain_json()).hash() == p.graph_hash);
    CHECK(parse(caves_json).hash() != p.graph_hash);
}

TEST_CASE("[procgen.AC4] on cube faces, batches equal single samples and the SP-06 hash is unchanged") {
    const pg::FieldProgram p = terrain();
    pg::FaceRegion region;
    region.resolution = 128;
    std::vector<float> batch(region.size());
    std::vector<float> scalar(region.size());
    std::vector<float> odd(region.size());
    pg::evaluate(p, region, batch);
    pg::evaluate(p, region, scalar, {.batch = 1});
    pg::evaluate(p, region, odd, {.batch = 77});  // batches that straddle rows
    CHECK(bit_equal(batch, scalar));
    CHECK(bit_equal(batch, odd));
    const auto [lo, hi] = std::minmax_element(batch.begin(), batch.end());
    CHECK(*lo >= 0.0f);
    CHECK(*hi <= 1.0f);
    CHECK(*hi - *lo > 0.5f);  // not flat
    // ADR 0043: the same bits on macOS arm64 (Apple Clang) and Windows x64 (MSVC), Debug and Release. SP-06's value.
    CHECK(hash_floats(batch) == 0xFB7136EA481F1F8Dull);

    // The same directions as a list give the same values (FaceRegion's projection, written out).
    std::vector<std::array<float, 3>> directions;
    const float step = 2.0f / 128.0f;
    for (std::uint32_t j = 0; j < 128; ++j) {
        for (std::uint32_t i = 0; i < 128; ++i) {
            const float u = (static_cast<float>(i) + 0.5f) * step - 1.0f;
            const float v = 1.0f - (static_cast<float>(j) + 0.5f) * step;
            const std::array<float, 3> c{u, v, 1.0f};  // center (0, 0, 1), right +x, up +y
            const float len = std::sqrt(std::fma(c[0], c[0], std::fma(c[1], c[1], c[2] * c[2])));
            directions.push_back({c[0] / len, c[1] / len, c[2] / len});
        }
    }
    std::vector<float> listed(directions.size());
    pg::evaluate(p, directions, listed, {.batch = 31});
    CHECK(bit_equal(listed, batch));
}

TEST_CASE("[procgen.AC4] without hardware FMA, the double-precision path gives fma's bits") {
    // field_eval.cpp's fused() rounds a * b + c through double when there is no float FMA (MSVC x64). Check that
    // claim here, where both exist, on the operands it gets (SP-06's test).
    HashStream rng = HashStream::make(7, "sp06.fused", 0);
    auto via_double = [](float a, float b, float c) {
        return static_cast<float>(static_cast<double>(a) * static_cast<double>(b) + static_cast<double>(c));
    };
    int mismatches = 0;
    for (int i = 0; i < 200000; ++i) {
        // The lattice fraction: p on the unit sphere, frequencies up to 2^12, cell = floor(p * f).
        const auto p = static_cast<float>(rng.uniform(-1.0, 1.0));
        const auto f = static_cast<float>(rng.uniform(0.5, 4096.0));
        const float cell = std::floor(p * f);
        mismatches += std::fma(p, f, -cell) != via_double(p, f, -cell);
        // The fade polynomial, t in [0, 1).
        const auto t = static_cast<float>(rng.next_double());
        const float inner = std::fma(t, 6.0f, -15.0f);
        mismatches += inner != via_double(t, 6.0f, -15.0f);
        mismatches += std::fma(t, inner, 10.0f) != via_double(t, inner, 10.0f);
    }
    CHECK(mismatches == 0);
}

TEST_CASE("[procgen.AC5] a lattice sample is a function of its point alone: lists, boxes, steps, batches, threads") {
    const pg::FieldProgram caves = program_of(caves_json, {.seed = 7});
    const pg::FieldProgram hills = program_of(terrain_json(), {.seed = 42, .planet_m_per_m = 1000.0});  // s_p = 0.001
    for (const pg::FieldProgram* p : {&caves, &hills}) {
        // A level-0 chunk's corners on the surface, and the same region at levels 1 and 2.
        const pg::LatticeBox level0{.first = {surface_x, -16, 40}, .step = 1, .count = {33, 33, 33}};
        const pg::LatticeBox level1{.first = {surface_x, -16, 40}, .step = 2, .count = {17, 17, 17}};
        const pg::LatticeBox level2{.first = {surface_x - 8, -24, 32}, .step = 4, .count = {11, 11, 11}};
        const std::vector<float> a = eval_box(*p, level0);
        const std::vector<float> b = eval_box(*p, level1);
        const std::vector<float> c = eval_box(*p, level2);
        int shared = 0;
        int mismatches = 0;
        for (std::size_t i = 0; i < level0.size(); ++i) {
            const pg::LatticePoint q = level0.point(i);
            const std::int64_t x = q[0] - level0.first[0], y = q[1] - level0.first[1], z = q[2] - level0.first[2];
            if (x % 2 == 0 && y % 2 == 0 && z % 2 == 0) {
                const std::size_t j = static_cast<std::size_t>(x / 2 + 17 * (y / 2 + 17 * (z / 2)));
                REQUIRE(level1.point(j) == q);
                mismatches += std::bit_cast<std::uint32_t>(a[i]) != std::bit_cast<std::uint32_t>(b[j]);
                ++shared;
            }
            if (x % 4 == 0 && y % 4 == 0 && z % 4 == 0) {
                const std::size_t j = static_cast<std::size_t>((x + 8) / 4 + 11 * ((y + 8) / 4 + 11 * ((z + 8) / 4)));
                REQUIRE(level2.point(j) == q);
                mismatches += std::bit_cast<std::uint32_t>(a[i]) != std::bit_cast<std::uint32_t>(c[j]);
                ++shared;
            }
        }
        CHECK(shared == 17 * 17 * 17 + 9 * 9 * 9);
        CHECK(mismatches == 0);

        // A shuffled point list, in batches of 256, 1 and 13.
        std::vector<pg::LatticePoint> points;
        HashStream pick = HashStream::make(3, "procgen.points", 0);
        std::vector<std::size_t> index;
        for (int k = 0; k < 1000; ++k) {
            index.push_back(static_cast<std::size_t>(pick.range(0, static_cast<std::int64_t>(level0.size()) - 1)));
            points.push_back(level0.point(index.back()));
        }
        for (const std::uint32_t width : {pg::max_batch, 1u, 13u}) {
            std::vector<float> out(points.size());
            pg::evaluate(*p, lod0, points, out, {.batch = width});
            int wrong = 0;
            for (std::size_t k = 0; k < points.size(); ++k) {
                wrong += std::bit_cast<std::uint32_t>(out[k]) != std::bit_cast<std::uint32_t>(a[index[k]]);
            }
            CHECK(wrong == 0);
        }

        // On the job system, with 1 and 4 threads: the same bits.
        for (const std::uint32_t threads : {1u, 4u}) {
            JobSystem jobs(threads);
            std::vector<float> parallel(level0.size());
            pg::evaluate(jobs, *p, lod0, level0, parallel);
            CHECK(bit_equal(parallel, a));
        }
        if (p == &caves) {
            const auto [lo, hi] = std::minmax_element(a.begin(), a.end());
            CHECK(*hi - *lo > 0.05f);  // not flat
        }
    }

    // Committed: a 32^3 box on the surface (ADR 0043: the macOS gate and Windows CI both check it).
    const std::vector<float> box =
        eval_box(caves, {.first = {surface_x, 1000, -2000}, .step = 1, .count = {32, 32, 32}});
    INFO(std::format("caves 0x{:016X}", hash_floats(box)));
    CHECK(hash_floats(box) == 0xB4F7287BFA292D1Dull);
}

TEST_CASE("[procgen.AC6] a program with two outputs writes them planar, each as its own program would") {
    const std::string two = R"({
      "veach_graph": 1, "id": "test:two", "inputs": { "p": "p_local" },
      "nodes": [
        { "id": "base", "type": "veach:fbm@1", "inputs": { "p": "p" }, "params": { "wavelength": { "m": 40 }, "octaves": 3 } },
        { "id": "mask", "type": "veach:clamp@1", "inputs": { "x": "base" }, "params": { "min": 0, "max": 0.5 } },
        { "id": "detail", "type": "veach:fbm@1", "inputs": { "p": "p" }, "params": { "wavelength": { "m": 5 }, "octaves": 2 } },
        { "id": "height", "type": "veach:blend@1", "inputs": { "a": "base", "b": "detail", "t": "mask" } }
      ],
      "outputs": { "height": "height", "mask": "mask" }
    })";
    const pg::FieldProgram both = program_of(two, {.seed = 5});
    REQUIRE(both.outputs.size() == 2);
    CHECK(both.outputs[0].name == "height");
    CHECK(both.outputs[1].name == "mask");
    CHECK(both.outputs[0].reg != both.outputs[1].reg);  // mask is read by height, and still kept to the end
    auto only = [&](std::string_view name) {
        std::string json = two;
        const std::string outputs = R"("outputs": { "height": "height", "mask": "mask" })";
        json.replace(json.find(outputs), outputs.size(), std::format(R"("outputs": {{ "{0}": "{0}" }})", name));
        return program_of(json, {.seed = 5});
    };
    const pg::LatticeBox box{.first = {surface_x, 0, 0}, .step = 2, .count = {20, 20, 20}};
    const std::vector<float> planar = eval_box(both, box);
    const std::vector<float> height = eval_box(only("height"), box);
    const std::vector<float> mask = eval_box(only("mask"), box);
    CHECK(bit_equal(std::span(planar).first(box.size()), height));
    CHECK(bit_equal(std::span(planar).last(box.size()), mask));
}

TEST_CASE("[procgen.AC10] the Luau builder makes the same program as the JSON file") {
    auto source = fs::read_file(test::source_dir() / "tests/procgen/terrain.graph.luau");
    REQUIRE(source.has_value());
    pg::Sandbox sandbox;
    auto built = sandbox.build_graph(*source, "terrain.graph.luau");
    REQUIRE_MESSAGE(built.has_value(), (built ? std::string() : built.error().message));
    CHECK(built->id() == "sp06:terrain");
    auto program = pg::compile(*built, {.seed = 42, .radius_planet_m = 6.0e6});
    REQUIRE(program.has_value());
    CHECK(program->words == terrain().words);

    // The builder's own errors carry the script's line; the graph's errors name the node, as from JSON.
    const auto twice = sandbox.build_graph(R"(return function(procgen)
        local g = procgen.graph("t:t")
        local p = g:input("p", "p_planet")
        g:node("n", "veach:fbm@1", { p = p, wavelength = procgen.planet_m(10), octaves = 1 })
        g:node("n", "veach:fbm@1", { p = p, wavelength = procgen.planet_m(10), octaves = 1 })
        return g
    end)",
                                           "twice.luau");
    REQUIRE_FALSE(twice.has_value());
    CHECK(twice.error().code == ErrorCode::procgen_graph_invalid);
    CHECK(twice.error().message.find("twice.luau:5:") != std::string::npos);
    const auto bare = sandbox.build_graph(R"(return function(procgen)
        local g = procgen.graph("t:t")
        g:output("h", g:node("n", "veach:fbm@1", { p = g:input("p", "p_planet"), wavelength = 10, octaves = 1 }))
        return g
    end)",
                                          "bare.luau");
    REQUIRE_FALSE(bare.has_value());
    CHECK(bare.error().code == ErrorCode::procgen_graph_invalid);
    CHECK(bare.error().message.find("node 'n'") != std::string::npos);
    CHECK(bare.error().hint.find("planet_m") != std::string::npos);
    // The generator rules hold in builders too (ADR 0070): no ^.
    const auto pow =
        sandbox.build_graph("return function(procgen) local x = 2 ^ 3 return procgen.graph('t:t') end", "pow.luau");
    REQUIRE_FALSE(pow.has_value());
    CHECK(pow.error().code == ErrorCode::script_compile_failed);
}

TEST_CASE("[procgen.AC12] lattice bounds and variations hold every evaluated value and every difference") {
    const pg::FieldProgram caves = program_of(caves_json, {.seed = 7});
    const pg::FieldProgram hills = program_of(terrain_json(), {.seed = 42, .planet_m_per_m = 1000.0});
    for (const pg::FieldProgram* p : {&caves, &hills}) {
        const std::vector<pg::FieldBound> bounds = pg::lattice_bounds(*p);
        REQUIRE(bounds.size() == 1);
        const pg::FieldBound& b = bounds[0];
        CHECK(b.lo < b.hi);
        CHECK(b.lipschitz > 0.0);
        CHECK(b.error > 0.0);
        CHECK(b.error < 1.0e-3 * (b.hi - b.lo));
        // Pairs of points 1 to 64 lattice units apart, around the surface of an Earth-sized body.
        HashStream pick = HashStream::make(11, "procgen.bounds", 0);
        std::vector<pg::LatticePoint> points;
        for (int k = 0; k < 4000; ++k) {
            const pg::LatticePoint a{surface_x + pick.range(-5000, 5000), pick.range(-5000, 5000),
                                     pick.range(-5000, 5000)};
            const std::int64_t step = pick.range(1, 64);
            points.push_back(a);
            points.push_back({a[0] + step, a[1] + (k % 3 == 0 ? step : 0), a[2]});
        }
        std::vector<float> out(points.size());
        pg::evaluate(*p, lod0, points, out);
        int outside = 0, steep = 0, varied = 0, loose = 0;
        double steepest = 0.0;
        for (std::size_t i = 0; i < points.size(); i += 2) {
            for (const std::size_t j : {i, i + 1}) {
                outside += out[j] < b.lo - b.error || out[j] > b.hi + b.error;
            }
            double d2 = 0.0;
            for (std::size_t a = 0; a < 3; ++a) {
                const double d = static_cast<double>(points[i + 1][a] - points[i][a]) * lod0.spacing_m;
                d2 += d * d;
            }
            const double slope =
                (std::fabs(static_cast<double>(out[i + 1]) - static_cast<double>(out[i])) - 2.0 * b.error) /
                std::sqrt(d2);
            steepest = std::max(steepest, slope);
            steep += slope > b.lipschitz;
            // The variation within that distance bounds the change too, and never exceeds the slope bound.
            const double variation = pg::lattice_variation(*p, std::sqrt(d2))[0];
            varied +=
                std::fabs(static_cast<double>(out[i + 1]) - static_cast<double>(out[i])) - 2.0 * b.error > variation;
            loose += variation > b.lipschitz * std::sqrt(d2) * (1.0 + 1e-12);
        }
        CHECK(outside == 0);
        CHECK(steep == 0);
        CHECK(varied == 0);
        CHECK(loose == 0);
        // Far beyond every wavelength the variation is the whole range, not the slope times the distance.
        CHECK(pg::lattice_variation(*p, 1.0e9)[0] <= (b.hi - b.lo) * (1.0 + 1e-9));
        // Conservative, but not absurdly so.
        INFO(std::format("steepest {} of bound {}", steepest, b.lipschitz));
        CHECK(steepest > 0.005 * b.lipschitz);
    }
}

namespace {

/// The terrain-feature nodes on one graph (VCH-158): spots in planet meters, a
/// latitude window, terraces and the min and max of two of them. Earth-sized:
/// 6,000 km in planet meters at s = 0.01 (planet_m_per_m 100).
constexpr std::string_view features_json = R"({
  "veach_graph": 1, "id": "test:features", "inputs": { "p": "p_planet" },
  "nodes": [
    { "id": "cones", "type": "veach:spots@1", "inputs": { "p": "p" },
      "params": { "cell": { "planet_m": 200000 }, "chance": 0.7, "radius": [0.2, 0.45] } },
    { "id": "lat", "type": "veach:axis@1", "inputs": { "p": "p" }, "params": { "axis": "y" } },
    { "id": "tropics", "type": "veach:window@1", "inputs": { "x": "lat" },
      "params": { "above": [-0.5, -0.3], "below": [0.3, 0.5] } },
    { "id": "noise", "type": "veach:fbm@1", "inputs": { "p": "p" },
      "params": { "wavelength": { "planet_m": 300000 }, "octaves": 3 } },
    { "id": "steps", "type": "veach:terrace@1", "inputs": { "x": "noise" }, "params": { "steps": 4, "sharpness": 6 } },
    { "id": "low", "type": "veach:min@1", "inputs": { "a": "cones", "b": "steps" } },
    { "id": "high", "type": "veach:max@1", "inputs": { "a": "low", "b": "tropics" } }
  ],
  "outputs": { "cones": "cones", "high": "high", "tropics": "tropics", "steps": "steps" }
})";

}  // namespace

TEST_CASE(
    "[procgen.AC13] terrain-feature nodes: spots, axis, window, terrace, "
    "min and max") {
    const pg::BodyConstants body{.seed = 42, .radius_planet_m = 6.0e6, .planet_m_per_m = 100.0};
    const pg::FieldProgram p = program_of(features_json, body);
    REQUIRE(p.outputs.size() == 4);

    // A sample is a function of its point: boxes, batches of 256 and 1, and point
    // lists give the same bits.
    const std::int64_t r = 120'000;  // 60 km in LOD0 units: the realized radius at s = 0.01
    const pg::LatticeBox box{.first = {r - 4000, -2000, -2000}, .step = 64, .count = {24, 24, 24}};
    const std::vector<float> a = eval_box(p, box);
    const std::vector<float> b = eval_box(p, box, {.batch = 1});
    CHECK(bit_equal(a, b));
    std::vector<pg::LatticePoint> points;
    for (std::size_t i = 0; i < box.size(); i += 7) {
        points.push_back(box.point(i));
    }
    std::vector<float> single(points.size() * 4);
    pg::evaluate(p, lod0, points, single);
    int mismatched = 0;
    for (std::size_t k = 0; k < points.size(); ++k) {
        for (std::size_t o = 0; o < 4; ++o) {
            mismatched += single[o * points.size() + k] != a[o * box.size() + k * 7];
        }
    }
    CHECK(mismatched == 0);
    INFO(std::format("features 0x{:016X}", hash_floats(a)));
    CHECK(hash_floats(a) == 0xAB72F0A0FE08D8A0ull);

    // Spots: in [0, 1], some cones and some bare ground, on the cube-face domain
    // too.
    const pg::FaceRegion face{
        .center = {1.0f, 0.0f, 0.0f}, .right = {0.0f, 0.0f, 1.0f}, .up = {0.0f, 1.0f, 0.0f}, .resolution = 128};
    std::vector<float> f(face.size() * 4);
    pg::evaluate(p, face, f);
    int inside = 0;
    float top = 0.0f;
    for (std::size_t i = 0; i < face.size(); ++i) {
        const float cone = f[i];  // outputs sorted: cones, high, steps, tropics
        CHECK(cone >= 0.0f);
        CHECK(cone <= 1.0f);
        inside += cone > 0.0f ? 1 : 0;
        top = std::max(top, cone);
    }
    INFO("covered " << inside << " of " << face.size());
    CHECK(inside > static_cast<int>(face.size() / 20));
    CHECK(inside < static_cast<int>(face.size() * 3 / 4));
    CHECK(top > 0.8f);
    // A heightfield: the same direction half again as far out gives the same cone
    // height.
    const std::array<pg::LatticePoint, 2> along{{{r, 3000, 1000}, {r * 3 / 2, 4500, 1500}}};
    std::vector<float> two(8);
    pg::evaluate(p, lod0, along, two);
    CHECK(two[0] == two[1]);

    // Bounds hold around the surface, and the variation never exceeds the range.
    const std::vector<pg::FieldBound> bounds = pg::lattice_bounds(p);
    HashStream pick = HashStream::make(13, "procgen.features", 0);
    std::vector<pg::LatticePoint> pairs;
    for (int k = 0; k < 4000; ++k) {
        const pg::LatticePoint q{r + pick.range(-2000, 2000), pick.range(-40000, 40000), pick.range(-40000, 40000)};
        const std::int64_t step = pick.range(1, 4096);
        pairs.push_back(q);
        pairs.push_back({q[0], q[1] + step, q[2] + (k % 2 == 0 ? step : 0)});
    }
    std::vector<float> out(pairs.size() * 4);
    pg::evaluate(p, lod0, pairs, out);
    for (std::size_t o = 0; o < 4; ++o) {
        const pg::FieldBound& bound = bounds[o];
        int outside = 0, steep = 0;
        for (std::size_t i = 0; i < pairs.size(); i += 2) {
            const float u = out[o * pairs.size() + i];
            const float v = out[o * pairs.size() + i + 1];
            outside += u < bound.lo - bound.error || u > bound.hi + bound.error ? 1 : 0;
            double d2 = 0.0;
            for (std::size_t ax = 0; ax < 3; ++ax) {
                const double d = static_cast<double>(pairs[i + 1][ax] - pairs[i][ax]) * lod0.spacing_m;
                d2 += d * d;
            }
            const double change = std::fabs(static_cast<double>(v) - static_cast<double>(u)) - 2.0 * bound.error;
            steep += change > bound.lipschitz * std::sqrt(d2) ||
                             change > pg::lattice_variation(p, std::sqrt(d2))[o] * (1.0 + 1e-9)
                         ? 1
                         : 0;
        }
        INFO("output " << p.outputs[o].name);
        CHECK(outside == 0);
        CHECK(steep == 0);
        CHECK(pg::lattice_variation(p, 1.0e9)[o] <= (bound.hi - bound.lo) * (1.0 + 1e-9));
    }

    // Errors name the fix.
    const auto spots_with = [](std::string_view params) {
        return std::format(
            R"({{"veach_graph": 1, "id": "t", "inputs": {{"p": "p_local"}}, "nodes": [
            {{"id": "s", "type": "veach:spots@1", "inputs": {{"p": "p"}}, "params": {{{}}}}}],
            "outputs": {{"s": "s"}}}})",
            params);
    };
    CHECK(compile_error(spots_with(R"("cell": {"m": 100}, "radius": [0.2, 0.7])")).message.find("0.5") !=
          std::string::npos);
    CHECK(compile_error(spots_with(R"("cell": {"planet_m": 100}, "radius": [0.2, 0.3])")).message.find("cell") !=
          std::string::npos);
    const Error no_radius = compile_error(spots_with(R"("cell": {"m": 100}, "radius": [0.2, 0.3])"));
    CHECK(no_radius.hint.find("radius_planet_m") != std::string::npos);
    const Error axis = compile_error(
        R"({"veach_graph": 1, "id": "t", "inputs": {"p": "p_local"}, "nodes": [
        {"id": "a", "type": "veach:axis@1", "inputs": {"p": "p"}, "params": {"axis": "w"}}], "outputs": {"a": "a"}})");
    CHECK(axis.code == ErrorCode::procgen_graph_invalid);
    CHECK(axis.hint.find("latitude") != std::string::npos);
    const Error window = compile_error(
        R"({"veach_graph": 1, "id": "t", "inputs": {"p": "p_local"}, "nodes": [
        {"id": "n", "type": "veach:fbm@1", "inputs": {"p": "p"}, "params": {"wavelength": {"m": 4}, "octaves": 1}},
        {"id": "w", "type": "veach:window@1", "inputs": {"x": "n"}, "params": {"above": [0.5, 0.2]}}],
        "outputs": {"w": "w"}})");
    CHECK(window.message.find("rise") != std::string::npos);
}

namespace {

/// The landform nodes (VCH-160): rock layers over a height, folded levels, the altitude, |x|, and noise on the
/// body's sphere. Earth-sized at s = 0.01 like features_json.
constexpr std::string_view landforms_json = R"({
  "veach_graph": 1, "id": "test:landforms",
  "inputs": { "p": "p_planet", "ps": "sphere_planet", "q": "p_local" },
  "nodes": [
    { "id": "flat", "type": "veach:fbm@1", "inputs": { "p": "ps" },
      "params": { "wavelength": { "planet_m": 40000 }, "octaves": 3, "amplitude": 300 } },
    { "id": "beds", "type": "veach:strata@1", "inputs": { "x": "flat" },
      "params": { "thickness": 60, "cliff": [0.3, 0.6], "bench": 0.3 } },
    { "id": "alt", "type": "veach:altitude@1", "inputs": { "p": "q" }, "params": { "range": [-5000, 5000] } },
    { "id": "levels", "type": "veach:fold@1", "inputs": { "x": "alt" }, "params": { "period": 40 } },
    { "id": "n", "type": "veach:fbm@1", "inputs": { "p": "p" },
      "params": { "wavelength": { "planet_m": 90000 }, "octaves": 2 } },
    { "id": "mag", "type": "veach:abs@1", "inputs": { "x": "n" } }
  ],
  "outputs": { "beds": "beds", "flat": "flat", "levels": "levels", "mag": "mag" }
})";

}  // namespace

TEST_CASE("[procgen.AC14] landform nodes: strata, fold, altitude, abs, and positions on the body's sphere") {
    const pg::BodyConstants body{.seed = 42, .radius_planet_m = 6.0e6, .planet_m_per_m = 100.0};
    const pg::FieldProgram p = program_of(landforms_json, body);
    REQUIRE(p.outputs.size() == 4);  // sorted: beds, flat, levels, mag
    CHECK(p.sphere_radius_m == doctest::Approx(60000.0));

    // A sample is a function of its point: boxes, batches of 256 and 1, and point lists give the same bits.
    const std::int64_t r = 120'000;
    const pg::LatticeBox box{.first = {r - 4000, -2000, -2000}, .step = 64, .count = {24, 24, 24}};
    const std::vector<float> a = eval_box(p, box);
    CHECK(bit_equal(a, eval_box(p, box, {.batch = 1})));
    std::vector<pg::LatticePoint> points;
    for (std::size_t i = 0; i < box.size(); i += 7) {
        points.push_back(box.point(i));
    }
    std::vector<float> single(points.size() * 4);
    pg::evaluate(p, lod0, points, single);
    int mismatched = 0;
    for (std::size_t k = 0; k < points.size(); ++k) {
        for (std::size_t o = 0; o < 4; ++o) {
            mismatched += single[o * points.size() + k] != a[o * box.size() + k * 7];
        }
    }
    CHECK(mismatched == 0);
    INFO(std::format("landforms 0x{:016X}", hash_floats(a)));
    CHECK(hash_floats(a) == 0x36A6E1B0B62ADB4Cull);

    // On the sphere a node is a heightfield: the same at two radii along a direction; on p it is not.
    const std::array<pg::LatticePoint, 2> along{{{r, 3000, 1000}, {r * 101 / 100, 3030, 1010}}};
    std::vector<float> two(8);
    pg::evaluate(p, lod0, along, two);
    CHECK(two[2] == two[3]);  // flat
    CHECK(two[6] != two[7]);  // mag, from p
    CHECK(two[4] >= 0.0f);    // the altitude folded onto [0, 20]
    CHECK(two[4] <= 20.0f);

    // Strata: continuous across layer boundaries (no steps in the ground), bounded, cliffs steeper than the cut and
    // benches flatter.
    const std::string_view strata_json = R"({"veach_graph": 1, "id": "t", "inputs": {"q": "p_local"}, "nodes": [
        {"id": "alt", "type": "veach:altitude@1", "inputs": {"p": "q"}},
        {"id": "beds", "type": "veach:strata@1", "inputs": {"x": "alt"}, "params": {"thickness": 50}}],
        "outputs": {"beds": "beds"}})";
    const pg::FieldProgram sp = program_of(strata_json, body);
    std::vector<pg::LatticePoint> column;
    for (std::int64_t k = 0; k < 2000; ++k) {
        column.push_back({r - 1000 + k, 0, 0});  // 0.5 m apart, through 20 layers
    }
    std::vector<float> beds(column.size());
    pg::evaluate(sp, lod0, column, beds);
    const pg::FieldBound sb = pg::lattice_bounds(sp)[0];
    double steepest = 0.0, flattest = 1e9, jump = 0.0;
    int outside = 0;
    for (std::size_t i = 1; i < beds.size(); ++i) {
        const double change = static_cast<double>(beds[i]) - static_cast<double>(beds[i - 1]);
        const double slope = 1.0 + change / 0.5;  // of the layered surface over the cut
        steepest = std::max(steepest, slope);
        flattest = std::min(flattest, slope);
        jump = std::max(jump, std::fabs(change));
        outside += beds[i] < sb.lo - sb.error || beds[i] > sb.hi + sb.error ? 1 : 0;
    }
    CHECK(outside == 0);
    CHECK(steepest > 2.0);
    CHECK(flattest < 0.5);
    CHECK(jump <= 0.5 * sb.lipschitz + 2.0 * sb.error);

    // Bounds hold, and the variation never exceeds the range.
    const std::vector<pg::FieldBound> bounds = pg::lattice_bounds(p);
    HashStream pick = HashStream::make(14, "procgen.landforms", 0);
    std::vector<pg::LatticePoint> pairs;
    for (int k = 0; k < 4000; ++k) {
        const pg::LatticePoint q{r + pick.range(-2000, 2000), pick.range(-40000, 40000), pick.range(-40000, 40000)};
        const std::int64_t step = pick.range(1, 4096);
        pairs.push_back(q);
        pairs.push_back({q[0] + (k % 3 == 0 ? step : 0), q[1] + step, q[2] + (k % 2 == 0 ? step : 0)});
    }
    std::vector<float> out(pairs.size() * 4);
    pg::evaluate(p, lod0, pairs, out);
    for (std::size_t o = 0; o < 4; ++o) {
        const pg::FieldBound& bound = bounds[o];
        int beyond = 0, steep = 0;
        for (std::size_t i = 0; i < pairs.size(); i += 2) {
            const float u = out[o * pairs.size() + i];
            const float v = out[o * pairs.size() + i + 1];
            beyond += u < bound.lo - bound.error || u > bound.hi + bound.error ? 1 : 0;
            double d2 = 0.0;
            for (std::size_t ax = 0; ax < 3; ++ax) {
                const double d = static_cast<double>(pairs[i + 1][ax] - pairs[i][ax]) * lod0.spacing_m;
                d2 += d * d;
            }
            const double change = std::fabs(static_cast<double>(v) - static_cast<double>(u)) - 2.0 * bound.error;
            steep += change > bound.lipschitz * std::sqrt(d2) ||
                             change > pg::lattice_variation(p, std::sqrt(d2))[o] * (1.0 + 1e-9)
                         ? 1
                         : 0;
        }
        INFO("output " << p.outputs[o].name);
        CHECK(beyond == 0);
        CHECK(steep == 0);
        CHECK(pg::lattice_variation(p, 1.0e9)[o] <= (bound.hi - bound.lo) * (1.0 + 1e-9));
    }

    // Errors name the fix.
    const auto node_with = [](std::string_view type, std::string_view params) {
        return std::format(
            R"({{"veach_graph": 1, "id": "t", "inputs": {{"q": "p_local"}}, "nodes": [
            {{"id": "a", "type": "veach:altitude@1", "inputs": {{"p": "q"}}}},
            {{"id": "s", "type": "{}", "inputs": {{"x": "a"}}, "params": {{{}}}}}],
            "outputs": {{"s": "s"}}}})",
            type, params);
    };
    CHECK(compile_error(node_with("veach:strata@1", R"("thickness": 10, "cliff": [0.5, 0.99])")).hint.find("cliff") !=
          std::string::npos);
    CHECK(compile_error(node_with("veach:strata@1", R"("cliff": [0.3, 0.5])")).message.find("thickness") !=
          std::string::npos);
    CHECK(compile_error(node_with("veach:fold@1", R"("period": 0)")).message.find("period") != std::string::npos);
    const Error unknown_kind = compile_error(
        R"({"veach_graph": 1, "id": "t", "inputs": {"p": "p_sphere"}, "nodes": [
        {"id": "n", "type": "veach:fbm@1", "inputs": {"p": "p"}, "params": {"wavelength": {"m": 4}, "octaves": 1}}],
        "outputs": {"n": "n"}})");
    CHECK(unknown_kind.hint.find("sphere_planet") != std::string::npos);
    // A sphere position needs the body's radius (compile_error compiles with no body).
    const Error no_radius = compile_error(
        R"({"veach_graph": 1, "id": "t", "inputs": {"p": "sphere_local"}, "nodes": [
        {"id": "n", "type": "veach:fbm@1", "inputs": {"p": "p"}, "params": {"wavelength": {"m": 4}, "octaves": 1}}],
        "outputs": {"n": "n"}})");
    CHECK(no_radius.hint.find("radius_planet_m") != std::string::npos);
}

TEST_CASE("[procgen.AC15] veach:cells@1: Voronoi cell walls, exact (continuous and 2-Lipschitz), canonical") {
    const pg::BodyConstants body{.seed = 42, .radius_planet_m = 6.0e6, .planet_m_per_m = 100.0};
    const std::string_view json = R"({"veach_graph": 1, "id": "t", "inputs": {"q": "p_local", "qs": "sphere_local"},
        "nodes": [
        {"id": "joints", "type": "veach:cells@1", "inputs": {"p": "q"}, "params": {"cell": {"m": 40}}},
        {"id": "flat", "type": "veach:cells@1", "inputs": {"p": "qs"}, "params": {"cell": {"m": 25}}}],
        "outputs": {"flat": "flat", "joints": "joints"}})";
    const pg::FieldProgram p = program_of(json, body);
    const std::int64_t r = 120'000;
    const pg::LatticeBox box{.first = {r - 400, -3000, -3000}, .step = 16, .count = {16, 48, 48}};
    const std::vector<float> a = eval_box(p, box);
    CHECK(bit_equal(a, eval_box(p, box, {.batch = 1})));
    INFO(std::format("cells 0x{:016X}", hash_floats(a)));
    CHECK(hash_floats(a) == 0x4640256F00602E19ull);

    // Walls (near 0) and cell middles (near 1) both occur, nothing outside the bound.
    const std::vector<pg::FieldBound> bounds = pg::lattice_bounds(p);
    float lo = 1e9f, hi = -1e9f;
    for (const float v : std::span(a).subspan(box.size())) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    CHECK(lo < 0.05f);
    CHECK(hi > 0.8f);
    CHECK(hi <= bounds[1].hi);

    // Every pair of nearby points differs by at most the Lipschitz bound times their distance: no jumps where the
    // nearest points change, nor where the search widens to 125 cells.
    HashStream pick = HashStream::make(15, "procgen.cells", 0);
    std::vector<pg::LatticePoint> pairs;
    for (int k = 0; k < 20000; ++k) {
        const pg::LatticePoint q{r + pick.range(-400, 400), pick.range(-20000, 20000), pick.range(-20000, 20000)};
        const std::int64_t step = pick.range(1, 40);
        pairs.push_back(q);
        pairs.push_back({q[0] + (k % 3 == 0 ? step : 0), q[1] + step, q[2] + (k % 2 == 0 ? step : 0)});
    }
    std::vector<float> out(pairs.size() * 2);
    pg::evaluate(p, lod0, pairs, out);
    for (std::size_t o = 0; o < 2; ++o) {
        int steep = 0;
        for (std::size_t i = 0; i < pairs.size(); i += 2) {
            double d2 = 0.0;
            for (std::size_t ax = 0; ax < 3; ++ax) {
                const double d = static_cast<double>(pairs[i + 1][ax] - pairs[i][ax]) * lod0.spacing_m;
                d2 += d * d;
            }
            const double change = std::fabs(static_cast<double>(out[o * pairs.size() + i + 1]) -
                                            static_cast<double>(out[o * pairs.size() + i])) -
                                  2.0 * bounds[o].error;
            steep += change > bounds[o].lipschitz * std::sqrt(d2) ? 1 : 0;
        }
        INFO("output " << p.outputs[o].name);
        CHECK(steep == 0);
    }
    CHECK(compile_error(R"({"veach_graph": 1, "id": "t", "inputs": {"q": "p_local"}, "nodes": [
        {"id": "c", "type": "veach:cells@1", "inputs": {"p": "q"}, "params": {"cell": 4}}], "outputs": {"c": "c"}})")
              .message.find("unit class") != std::string::npos);
}

TEST_CASE("[procgen.AC16] a program specialized to a box gives the same outputs there, with less to evaluate") {
    // A ground of two "biomes": a mountain mask that is exactly 0 far from its belt, and features under it.
    const pg::BodyConstants body{.seed = 7, .radius_planet_m = 6.0e6, .planet_m_per_m = 100.0};
    const std::string_view json = R"({"veach_graph": 1, "id": "t", "inputs": {"p": "p_planet", "q": "p_local"},
        "nodes": [
        {"id": "base", "type": "veach:fbm@1", "inputs": {"p": "p"}, "params": {"wavelength": {"planet_m": 900000}, "octaves": 3}},
        {"id": "belt", "type": "veach:fbm@1", "inputs": {"p": "p"}, "params": {"wavelength": {"planet_m": 2000000}, "octaves": 1}},
        {"id": "mask", "type": "veach:window@1", "inputs": {"x": "belt"}, "params": {"above": [0.2, 0.3]}},
        {"id": "peaks", "type": "veach:fbm@1", "inputs": {"p": "q"}, "params": {"wavelength": {"m": 300}, "octaves": 6}},
        {"id": "ridges", "type": "veach:ridge@1", "inputs": {"x": "peaks"}},
        {"id": "lifted", "type": "veach:mul@1", "inputs": {"a": "ridges", "b": "mask"}},
        {"id": "high", "type": "veach:remap@1", "inputs": {"x": "lifted"}, "params": {"from": [0, 1], "to": [0, 800]}},
        {"id": "height", "type": "veach:add@1", "inputs": {"a": "base", "b": "high"}},
        {"id": "capped", "type": "veach:clamp@1", "inputs": {"x": "belt"}, "params": {"min": 0.9, "max": 2}},
        {"id": "low", "type": "veach:min@1", "inputs": {"a": "base", "b": "capped"}}],
        "outputs": {"height": "height", "low": "low"}})";
    const pg::FieldProgram p = program_of(json, body);
    int folded = 0, kept = 0;
    HashStream pick = HashStream::make(16, "procgen.specialize", 0);
    for (int k = 0; k < 60; ++k) {
        const pg::LatticePoint c{pick.range(-120'000, 120'000), pick.range(-120'000, 120'000), 120'000};
        const std::int64_t step = std::int64_t{1} << pick.range(0, 6);
        const pg::LatticeBox box{
            .first = {c[0] - 16 * step, c[1] - 16 * step, c[2] - 16 * step}, .step = step, .count = {33, 33, 33}};
        const double radius = std::sqrt(3.0) * 16.0 * static_cast<double>(step) * lod0.spacing_m;
        const pg::FieldProgram s = pg::specialize(p, lod0, c, radius);
        const std::vector<float> whole = eval_box(p, box);
        const std::vector<float> local = eval_box(s, box);
        int differ = 0;
        for (std::size_t i = 0; i < whole.size(); ++i) {
            differ += whole[i] == local[i] ? 0 : 1;  // equal as floats (a zero may lose its sign)
        }
        CHECK(differ == 0);
        (s.noise_octaves < p.noise_octaves ? folded : kept) += 1;
    }
    INFO("folded " << folded << ", kept " << kept);
    CHECK(folded > 10);  // far from the belt: the peaks' six octaves are gone
    CHECK(kept > 0);
}

TEST_CASE("[procgen.AC17] veach:blocks@1: a value per joint block, flat inside, continuous across joints, canonical") {
    const pg::BodyConstants body{.seed = 42, .radius_planet_m = 6.0e6, .planet_m_per_m = 100.0};
    const std::string_view json = R"({"veach_graph": 1, "id": "t", "inputs": {"q": "p_local", "qs": "sphere_local"},
        "nodes": [
        {"id": "blocks", "type": "veach:blocks@1", "inputs": {"p": "q"}, "params": {"cell": {"m": 40}, "joint": 0.1}},
        {"id": "columns", "type": "veach:blocks@1", "inputs": {"p": "qs"}, "params": {"cell": {"m": 14}, "joint": 0.25}}],
        "outputs": {"blocks": "blocks", "columns": "columns"}})";
    const pg::FieldProgram p = program_of(json, body);
    const std::int64_t r = 120'000;
    const pg::LatticeBox box{.first = {r - 400, -3000, -3000}, .step = 16, .count = {16, 48, 48}};
    const std::vector<float> a = eval_box(p, box);
    CHECK(bit_equal(a, eval_box(p, box, {.batch = 1})));
    INFO(std::format("blocks 0x{:016X}", hash_floats(a)));
    CHECK(hash_floats(a) == 0x2D8A1B2EDC93F280ull);

    // Values across [-1, 1], within the bound; most samples sit inside a block (the same value as a step away).
    const std::vector<pg::FieldBound> bounds = pg::lattice_bounds(p);
    float lo = 1e9f, hi = -1e9f;
    for (const float v : std::span(a).first(box.size())) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    CHECK(lo < -0.8f);
    CHECK(hi > 0.8f);
    CHECK(lo >= bounds[0].lo);
    CHECK(hi <= bounds[0].hi);

    // Continuous: nearby points never differ by more than the Lipschitz bound times their distance, where the nearest
    // block changes nor where the search widens; flat: pairs inside one block are equal.
    HashStream pick = HashStream::make(17, "procgen.blocks", 0);
    std::vector<pg::LatticePoint> pairs;
    for (int k = 0; k < 20000; ++k) {
        const pg::LatticePoint q{r + pick.range(-400, 400), pick.range(-20000, 20000), pick.range(-20000, 20000)};
        const std::int64_t step = pick.range(1, 40);
        pairs.push_back(q);
        pairs.push_back({q[0] + (k % 3 == 0 ? step : 0), q[1] + step, q[2] + (k % 2 == 0 ? step : 0)});
    }
    std::vector<float> out(pairs.size() * 2);
    pg::evaluate(p, lod0, pairs, out);
    for (std::size_t o = 0; o < 2; ++o) {
        int steep = 0;
        int same = 0;
        for (std::size_t i = 0; i < pairs.size(); i += 2) {
            double d2 = 0.0;
            for (std::size_t ax = 0; ax < 3; ++ax) {
                const double d = static_cast<double>(pairs[i + 1][ax] - pairs[i][ax]) * lod0.spacing_m;
                d2 += d * d;
            }
            const float x = out[o * pairs.size() + i];
            const float y = out[o * pairs.size() + i + 1];
            const double change = std::fabs(static_cast<double>(y) - static_cast<double>(x)) - 2.0 * bounds[o].error;
            steep += change > bounds[o].lipschitz * std::sqrt(d2) ? 1 : 0;
            same += x == y ? 1 : 0;
        }
        INFO("output " << p.outputs[o].name);
        CHECK(steep == 0);
        CHECK(same > 500);  // pairs within one block (up to 20 m apart, blocks of 14 and 40 m)
    }
    CHECK(compile_error(R"({"veach_graph": 1, "id": "t", "inputs": {"q": "p_local"}, "nodes": [
        {"id": "c", "type": "veach:blocks@1", "inputs": {"p": "q"}, "params": {"cell": {"m": 4}, "joint": 0.6}}],
        "outputs": {"c": "c"}})")
              .message.find("joint") != std::string::npos);
}

TEST_CASE(
    "[procgen.AC18] points evaluate as one-point lattices, a cluster's "
    "specialized program gives the same values") {
    // Cells, blocks and spots (their hashes now made in steps, their neighbor
    // searches pruned) under a biome-like mask.
    const pg::BodyConstants body{.seed = 9, .radius_planet_m = 6.0e6, .planet_m_per_m = 100.0};
    const std::string_view json = R"({"veach_graph": 1, "id": "t",
        "inputs": {"p": "p_planet", "q": "p_local", "qs": "sphere_local"},
        "nodes": [
        {"id": "base", "type": "veach:fbm@1", "inputs": {"p": "p"}, "params": {"wavelength": {"planet_m": 900000}, "octaves": 3}},
        {"id": "belt", "type": "veach:fbm@1", "inputs": {"p": "p"}, "params": {"wavelength": {"planet_m": 2000000}, "octaves": 1}},
        {"id": "mask", "type": "veach:window@1", "inputs": {"x": "belt"}, "params": {"above": [0.2, 0.3]}},
        {"id": "joints", "type": "veach:cells@1", "inputs": {"p": "q"}, "params": {"cell": {"m": 3}}},
        {"id": "blocks", "type": "veach:blocks@1", "inputs": {"p": "qs"}, "params": {"cell": {"m": 2}, "joint": 0.2}},
        {"id": "spots", "type": "veach:spots@1", "inputs": {"p": "qs"}, "params": {"cell": {"m": 5}, "radius": [0.2, 0.45], "chance": 0.7}},
        {"id": "rock", "type": "veach:add@1", "inputs": {"a": "joints", "b": "blocks"}},
        {"id": "rough", "type": "veach:add@1", "inputs": {"a": "rock", "b": "spots"}},
        {"id": "masked", "type": "veach:mul@1", "inputs": {"a": "rough", "b": "mask"}},
        {"id": "height", "type": "veach:add@1", "inputs": {"a": "base", "b": "masked"}}],
        "outputs": {"height": "height", "rough": "rough"}})";
    const pg::FieldProgram p = program_of(json, body);
    // The factored hash is the hash.
    CHECK(hash_step(hash_step(hash_step(hash_start(77), hash_word(5)), hash_word(~std::uint64_t{0})), hash_word(9)) ==
          hash(77, 5, ~std::uint64_t{0}, 9));

    HashStream pick = HashStream::make(18, "procgen.local", 0);
    int lighter = 0;
    for (int k = 0; k < 40; ++k) {
        // A cluster (a scatter cell's ground queries): lattice points, and
        // positions between lattice points.
        const pg::LatticePoint c{pick.range(-120'000, 120'000), pick.range(-120'000, 120'000), 120'000};
        const std::int64_t spread = std::int64_t{1} << pick.range(2, 9);
        std::vector<pg::LatticePoint> points;
        std::vector<std::array<double, 3>> positions;
        for (int i = 0; i < 300; ++i) {
            const pg::LatticePoint q{c[0] + pick.range(-spread, spread), c[1] + pick.range(-spread, spread),
                                     c[2] + pick.range(-spread, spread)};
            points.push_back(q);
            positions.push_back({static_cast<double>(q[0]) * 0.5 + static_cast<double>(pick.range(0, 999)) * 1.0e-3,
                                 static_cast<double>(q[1]) * 0.5 - static_cast<double>(pick.range(0, 999)) * 1.0e-3,
                                 static_cast<double>(q[2]) * 0.5 + 0.25});
        }
        // Positions: as one-point lattices (what voxel's distance() asks), in a
        // batch, bit for bit.
        const std::size_t n = positions.size();
        std::vector<float> one(p.outputs.size() * n);
        for (std::size_t i = 0; i < n; ++i) {
            const pg::Lattice at{.spacing_m = 1.0, .origin_m = positions[i]};
            const pg::LatticePoint zero{0, 0, 0};
            std::array<float, 2> v{};
            pg::evaluate(p, at, std::span(&zero, 1), v);
            for (std::size_t o = 0; o < p.outputs.size(); ++o) {
                one[o * n + i] = v[o];
            }
        }
        std::vector<float> batch(one.size()), local(one.size());
        pg::evaluate(p, positions, batch);
        CHECK(bit_equal(one, batch));
        pg::evaluate_local(p, positions, local);
        int differ = 0;
        for (std::size_t i = 0; i < one.size(); ++i) {
            differ += one[i] == local[i] ? 0 : 1;  // equal as floats (a zero may lose its sign)
        }
        CHECK(differ == 0);
        // Lattice points.
        std::vector<float> whole(p.outputs.size() * points.size()), near(whole.size());
        pg::evaluate(p, lod0, points, whole);
        pg::evaluate_local(p, lod0, points, near);
        differ = 0;
        for (std::size_t i = 0; i < whole.size(); ++i) {
            differ += whole[i] == near[i] ? 0 : 1;
        }
        CHECK(differ == 0);
        const double radius = std::sqrt(3.0) * static_cast<double>(spread) * lod0.spacing_m;
        lighter += pg::specialize(p, lod0, c, radius).noise_octaves < p.noise_octaves ? 1 : 0;
    }
    INFO("lighter " << lighter);
    CHECK(lighter > 5);  // far from the belt the cells, blocks and spots are gone
}
