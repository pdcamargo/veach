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

TEST_CASE(
    "[nature.AC8] a model made on a job is the model get() makes, "
    "uploaded the same") {
    // Two worlds on the null RHI: one asks for the models on jobs first
    // (NatureModels::prefetch), one does not.
    const std::vector<ProceduralModel> requests{{.preset = "veach:boulder", .seed = "5"},
                                                {.preset = "veach:oak", .seed = "3"},
                                                {.preset = "veach:meadow", .seed = "1"}};
    std::vector<std::vector<std::shared_ptr<const render::RuntimeMesh>>> meshes[2];
    std::vector<std::uint64_t> hashes[2];
    for (int run = 0; run < 2; ++run) {
        test::TempProject project(run == 0 ? "nature-prefetch" : "nature-direct");
        project.write("veach.project.json", R"({"name": "nature"})");
        Engine engine(test::headless_config(project.path(), {}, 0));
        engine.import<NatureModule>();
        REQUIRE(engine.init().has_value());
        NatureModels& models = services(engine.world()).get<NatureModels>();
        if (run == 0) {
            for (const ProceduralModel& r : requests) {
                models.prefetch(r);
                models.prefetch(r);  // a second ask joins the first
            }
        }
        const render::MeshStore& store = services(engine.world()).get<render::MeshStore>();
        for (const ProceduralModel& r : requests) {
            auto entry = models.get(r);
            REQUIRE(entry.has_value());
            hashes[run].push_back(nature::model_hash(*(*entry)->model));
            auto& lods = meshes[run].emplace_back();
            for (const AssetId& id : (*entry)->meshes) {
                lods.push_back(store.find(id));
                REQUIRE(lods.back() != nullptr);
                CHECK(lods.back()->materials == (*entry)->materials);
            }
        }
        CHECK(models.size() == requests.size());
    }
    CHECK(hashes[0] == hashes[1]);
    for (std::size_t m = 0; m < requests.size(); ++m) {
        REQUIRE(meshes[0][m].size() == meshes[1][m].size());
        for (std::size_t l = 0; l < meshes[0][m].size(); ++l) {
            const MeshAsset& a = meshes[0][m][l]->mesh;
            const MeshAsset& b = meshes[1][m][l]->mesh;
            CHECK(a.indices == b.indices);
            CHECK(a.triangle_slots == b.triangle_slots);
            CHECK(a.meshlet_vertices == b.meshlet_vertices);
            CHECK(a.vertices.size() == b.vertices.size());
            CHECK(std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(MeshVertex)) == 0);
            CHECK(meshes[0][m][l]->deform.size() == meshes[1][m][l]->deform.size());
        }
    }
}

TEST_CASE("[nature.AC9] world variety: fallen logs lie on the ground, rocks vary per seed, mushrooms cluster") {
    const nature::Generators& g = nature::builtin_generators();
    // A fallen log: along +X, centered, resting on y = 0 (branch stubs may poke a little into the ground).
    const nature::Preset* log = nature::find_preset("veach:fallen_log");
    REQUIRE(log != nullptr);
    auto lying = g.generate(log->generator, preset_params(*log), 3);
    REQUIRE(lying);
    const float length = lying->bounds_max[0] - lying->bounds_min[0];
    CHECK(length > 5.0f);
    CHECK(length > 4.0f * (lying->bounds_max[1] - std::max(lying->bounds_min[1], 0.0f)));
    CHECK(std::abs(lying->bounds_max[0] + lying->bounds_min[0]) < 0.25f * length);
    float trunk_bottom = 1e9f;
    for (const nature::Vertex& v : lying->lods[0].vertices) {
        if (std::abs(v.position[0]) < 0.3f * length && std::abs(v.position[2]) < 0.05f) {
            trunk_bottom = std::min(trunk_bottom, v.position[1]);
        }
    }
    CHECK(trunk_bottom > -0.05f);
    CHECK(trunk_bottom < 0.15f);

    // color_v: each seed its own tint; without it no tint, and the parameters (the cache key) as before.
    const nlohmann::json plain = nlohmann::json::parse(nature::find_preset("veach:boulder")->params);
    nlohmann::json varied = plain;
    varied["color_v"] = 0.8;
    std::vector<float> tints;
    for (std::uint64_t seed = 1; seed <= 4; ++seed) {
        auto m = g.generate("veach:rock@1", varied, seed);
        REQUIRE(m);
        tints.push_back(m->materials[0].metallic);
        CHECK(m->materials[0].metallic > 0.0f);
    }
    std::ranges::sort(tints);
    CHECK(std::ranges::adjacent_find(tints) == tints.end());
    auto untinted = g.generate("veach:rock@1", plain, 1);
    REQUIRE(untinted);
    CHECK(untinted->materials[0].metallic == 0.0f);
    CHECK(g.resolve("veach:rock@1", plain)->contains("color_v") == false);

    // Mushrooms: count caps, every stem standing up out of the ground.
    auto cluster = g.generate("veach:mushroom@1", nlohmann::json{{"count", 4}, {"height_m", 0.2}}, 9);
    REQUIRE(cluster);
    CHECK(cluster->materials[0].kind == "NatureMushroom");
    CHECK(cluster->bounds_max[1] > 0.15f);
    CHECK(cluster->bounds_min[1] > -0.05f);
    for (std::size_t l = 1; l < cluster->lods.size(); ++l) {
        CHECK(cluster->lods[l].indices.size() < cluster->lods[l - 1].indices.size());
    }
}
