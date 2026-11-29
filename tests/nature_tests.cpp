// Procedural nature (docs/specs/procedural-models/spec.md, ADR 0117): canonical models per preset, parameters that
// name the fix, the cache key, LODs that shrink and stay valid meshes, and the ProceduralModel component sharing one
// mesh per key. The committed hashes run on the macOS gate and on Windows CI: the same preset and seed must give the
// same bits on both.

#include "support/test_support.hpp"

#include <veach/nature/model.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/veach.hpp>

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <format>
#include <map>
#include <string>
#include <vector>

using namespace veach;

namespace {

nlohmann::json preset_params(const nature::Preset& p) {
    return nlohmann::json::parse(p.params);
}

}  // namespace

TEST_CASE("[nature.AC1] every preset's model has the same bits on every platform") {
    // Regenerate with VEACH_PRINT_NATURE_HASHES=1 only when a generator's output is meant to change (a new
    // generator version, ADR 0055): these are the determinism contract of saved worlds' caches.
    const std::map<std::string, std::uint64_t> expected{
#include "nature_hashes.inl"
    };
    const bool print = test::env_is_one("VEACH_PRINT_NATURE_HASHES");
    for (const nature::Preset& p : nature::presets()) {
        CAPTURE(p.id);
        auto model = nature::builtin_generators().generate(p.generator, preset_params(p), 7);
        REQUIRE(model.has_value());
        const std::uint64_t h = nature::model_hash(*model);
        if (print) {
            std::printf("    {\"%s\", 0x%016llxULL},\n", p.id.c_str(), static_cast<unsigned long long>(h));
            continue;
        }
        REQUIRE(expected.contains(p.id));
        CHECK(h == expected.at(p.id));
        // Generated twice: the same bits.
        CHECK(nature::model_hash(*nature::builtin_generators().generate(p.generator, preset_params(p), 7)) == h);
    }
}

TEST_CASE("[nature.AC2] parameters are checked and errors name the fix") {
    const nature::Generators& g = nature::builtin_generators();
    auto unknown = g.generate("veach:plnat@1", nlohmann::json::object(), 1);
    REQUIRE_FALSE(unknown);
    CHECK(unknown.error().code == ErrorCode::nature_unknown_generator);
    CHECK(unknown.error().hint.find("veach:plant@1") != std::string::npos);

    auto typo = g.generate("veach:plant@1", nlohmann::json{{"leaves", {{"colour", {0.1, 0.2, 0.3}}}}}, 1);
    REQUIRE_FALSE(typo);
    CHECK(typo.error().code == ErrorCode::nature_invalid_params);
    CHECK(typo.error().message.find("leaves.colour") != std::string::npos);
    CHECK(typo.error().hint.find("color") != std::string::npos);

    auto range = g.generate("veach:rock@1", nlohmann::json{{"facets", 1000}}, 1);
    REQUIRE_FALSE(range);
    CHECK(range.error().message.find("facets") != std::string::npos);

    auto choice = g.generate("veach:plant@1", nlohmann::json{{"crown", "conic"}}, 1);
    REQUIRE_FALSE(choice);
    CHECK(choice.error().hint.find("conical") != std::string::npos);
}

TEST_CASE("[nature.AC3] the cache key follows the resolved parameters and the seed") {
    const nature::Generators& g = nature::builtin_generators();
    const auto a = g.key("veach:rock@1", nlohmann::json::object(), 3);
    const auto b = g.key("veach:rock@1", nlohmann::json{{"facets", 12}, {"noise", 0.08}}, 3);  // the defaults, spelled
    const auto c = g.key("veach:rock@1", nlohmann::json::object(), 4);
    const auto d = g.key("veach:rock@1", nlohmann::json{{"facets", 13}}, 3);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(*a == *b);
    CHECK(*a != *c);
    CHECK(*a != *d);

    // Overrides merge into a preset key by key (RFC 7386).
    const nlohmann::json merged = nature::merge_params(nlohmann::json{{"leaves", {{"count", 3}, {"size_m", 0.2}}}},
                                                       nlohmann::json{{"leaves", {{"count", 9}}}});
    CHECK(merged["leaves"]["count"] == 9);
    CHECK(merged["leaves"]["size_m"] == 0.2);
}

TEST_CASE("[nature.AC4] LODs shrink, keep their materials and are valid runtime meshes") {
    for (const nature::Preset& p : nature::presets()) {
        CAPTURE(p.id);
        auto model = nature::builtin_generators().generate(p.generator, preset_params(p), 11);
        REQUIRE(model.has_value());
        REQUIRE(model->lods.size() >= 3);
        for (std::size_t i = 0; i < model->lods.size(); ++i) {
            const nature::Lod& lod = model->lods[i];
            CHECK(lod.triangle_count() > 0);
            if (i > 0) {
                CHECK(lod.triangle_count() <= model->lods[i - 1].triangle_count());
            }
            render::MeshData data;
            data.vertices.resize(lod.vertices.size());
            std::memcpy(data.vertices.data(), lod.vertices.data(), lod.vertices.size() * sizeof(MeshVertex));
            data.indices = lod.indices;
            data.triangle_slots = lod.triangle_slots;
            data.materials.resize(model->materials.size());
            CHECK(render::build_runtime_mesh(std::move(data)).has_value());
            if (!lod.vertex_branch.empty()) {
                for (std::uint16_t b : lod.vertex_branch) {
                    REQUIRE(b < model->branches.size());
                }
            }
        }
        CHECK(model->lods.front().triangle_count() > model->lods.back().triangle_count());
    }
}

TEST_CASE("[nature.AC4] generation time and triangles per LOD (printed with VEACH_PRINT_NATURE_STATS=1)") {
    if (!test::env_is_one("VEACH_PRINT_NATURE_STATS")) {
        return;
    }
    std::printf(
        "| preset | generator | LOD 0 | LOD 1 | LOD 2 | LOD 3 | generate, ms (median of 5) "
        "|\n|---|---|---|---|---|---|---|\n");
    for (const nature::Preset& p : nature::presets()) {
        std::vector<double> ms;
        nature::Model model;
        for (int run = 0; run < 5; ++run) {
            const auto start = std::chrono::steady_clock::now();
            model = *nature::builtin_generators().generate(p.generator, preset_params(p), 7);
            ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        std::ranges::sort(ms);
        std::string lods;
        for (std::size_t i = 0; i < 4; ++i) {
            lods += i < model.lods.size() ? std::format("{} | ", model.lods[i].triangle_count()) : std::string("- | ");
        }
        std::printf("| %s | %s | %s%.2f |\n", p.id.c_str(), p.generator.c_str(), lods.c_str(), ms[2]);
    }
}

TEST_CASE("[nature.AC5] a ProceduralModel draws one shared mesh per key and reports what it drew") {
    test::TempProject project("nature-module");
    project.write("veach.project.json", R"({"name": "nature"})");
    test::LogCapture logs;
    Engine engine(test::headless_config(project.path(), {}, 0));  // the null RHI: a MeshStore, no GPU
    engine.import<NatureModule>();
    REQUIRE(engine.init().has_value());
    World& world = engine.world();
    const Entity a = world.entity().set(ProceduralModel{.preset = "veach:boulder", .seed = "5"});
    const Entity b = world.entity().set(ProceduralModel{.preset = "veach:boulder", .seed = "5"});
    const Entity c = world.entity().set(ProceduralModel{.preset = "veach:boulder", .seed = "6", .lod = 2});
    const Entity bad = world.entity().set(ProceduralModel{.preset = "veach:boulder", .params = R"({"facetz": 3})"});
    REQUIRE(a.try_get<RuntimeMeshInstance>() != nullptr);
    CHECK(a.get<RuntimeMeshInstance>().mesh == b.get<RuntimeMeshInstance>().mesh);
    CHECK(a.get<RuntimeMeshInstance>().mesh != c.get<RuntimeMeshInstance>().mesh);
    CHECK(a.get<ProceduralModelInfo>().key == b.get<ProceduralModelInfo>().key);
    CHECK(c.get<ProceduralModelInfo>().triangles < a.get<ProceduralModelInfo>().triangles);
    CHECK(bad.try_get<RuntimeMeshInstance>() == nullptr);
    CHECK(bad.get<ProceduralModelInfo>().error.find("facets") != std::string::npos);
    CHECK(services(world).get<NatureModels>().size() == 2);
}
