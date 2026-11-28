// Terrain from orbit to the ground (docs/specs/terrain-distance/spec.md, ADR 0104): far terrain's per-pixel layer
// weights (the field map and the far rules in the layer table) and the LOD cross-fade that follows a body's drawn set.
// What the GPU does with them is checked by eye and by the popping measurements in
// docs/research/spikes/terrain-distance/README.md; the golden tests/golden/terrain_materials.png covers the shader.

#include <veach/core/jobs.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/runtime/terrain.hpp>
#include <veach/runtime/terrain_surface.hpp>
#include <veach/space/surface.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

using namespace veach;

namespace {

namespace vx = veach::voxel;

constexpr float big = std::numeric_limits<float>::max();

vx::ChunkRef chunk(std::uint64_t serial, std::int32_t x, std::uint8_t finer = 0) {
    auto r = std::make_shared<vx::ChunkRecord>();
    r->slot = {.key = {.level = 0, .x = x, .y = 0, .z = 0}, .finer = finer};
    r->serial = serial;
    return r;
}

std::vector<std::uint64_t> serials(const std::vector<vx::ChunkRef>& v) {
    std::vector<std::uint64_t> out;
    for (const vx::ChunkRef& r : v) {
        out.push_back(r->serial);
    }
    std::ranges::sort(out);
    return out;
}

math::vec4 texel(const TextureAsset& t, std::uint32_t x, std::uint32_t y) {
    math::vec4 v;
    std::memcpy(&v, t.mips[0].data() + (std::size_t{y} * t.width + x) * sizeof(math::vec4), sizeof(v));
    return v;
}

}  // namespace

TEST_CASE("[terrain_distance.AC1] the field map covers the sphere and the layer table carries the far rules") {
    // Octahedral coordinates round-trip every direction, poles and folds included.
    for (const math::dvec3 d : {math::dvec3(0, 1, 0), math::dvec3(0, -1, 0), math::dvec3(1, 0, 0),
                                math::dvec3(-0.3, -0.8, 0.52), math::dvec3(0.6, 0.1, -0.79), math::dvec3(-1, -1, -1)}) {
        const math::dvec3 n = math::normalize(d);
        const math::dvec3 back = terrain_octahedral_direction(terrain_octahedral_uv(n));
        CHECK(math::length(back - n) < 1e-5);
    }

    JobSystem jobs(2);
    auto library = load_terrain_library(veach::space::surface_layers(), {}, jobs);
    REQUIRE(library);
    TerrainSurfaceDesc desc{.name = "far", .up = TerrainUp::radial, .datum_m = 1000.0};
    const TerrainWindow surface{-big, -big, 0.12f, 0.35f};
    desc.slots = {
        {.layer = 0, .rules = {{.slope = {-big, -big, 0.1f, 0.2f}, .depth = surface}}},
        // The cliff's second rule shows only deep in a dig: far terrain (depth 0) leaves it out.
        {.layer = 2,
         .rules = {{.slope = {0.16f, 0.30f, big, big}, .depth = surface}, {.depth = {1.6f, 2.6f, big, big}}}},
        {.layer = 4, .rules = {{.depth = surface, .field0 = {-big, -big, -1.0f, 1.0f}, .strength = 3.0f}}},
    };
    desc.field_map_size = 64;
    desc.field_map_height_m = 50.0;
    // Field 0 falls with height and toward +Y; field 1 is the direction's x.
    desc.fields = [](std::span<const math::dvec3> p, std::span<std::array<float, 2>> out) {
        for (std::size_t i = 0; i < p.size(); ++i) {
            const double r = math::length(p[i]);
            out[i] = {static_cast<float>(20.0 - (r - 1000.0) * 0.1 - 10.0 * p[i].y / r),
                      static_cast<float>(p[i].x / r)};
        }
    };
    auto made = TerrainSurface::make(*library, desc);
    REQUIRE(made);
    const std::shared_ptr<const TerrainSurface>& s = *made;
    CHECK(s->needs_field_map());

    const TextureAsset table = s->table();
    CHECK(table.width == 25);
    CHECK(table.height == 7);
    CHECK(texel(table, 4, 0).x == 1.0f);
    CHECK(texel(table, 4, 1).x == 1.0f);  // the dig's rule is not a far rule
    CHECK(texel(table, 4, 2).x == 1.0f);
    CHECK(texel(table, 9, 2).x == 3.0f);                                  // strength, times the depth window at 0
    CHECK(texel(table, 6, 1) == math::vec4(0.16f, 0.30f, big, big));      // the cliff's slope window
    CHECK(texel(table, 1, 6) == math::vec4(1000.0f, 50.0f, 1.0f, 1.0f));  // datum, shell, radial, mapped
    CHECK(texel(table, 2, 6).z == 64.0f);

    // The bake: every texel is the fields at its direction, at the datum and 50 m above.
    TerrainFieldBake bake(s, jobs);
    const std::vector<std::array<float, 4>> raw = bake.take();
    REQUIRE(raw.size() == 64u * 64u);
    for (const std::uint32_t i : {0u, 517u, 2080u, 4095u}) {
        const math::vec2 uv((static_cast<float>(i % 64) + 0.5f) / 64.0f, (static_cast<float>(i / 64) + 0.5f) / 64.0f);
        const math::dvec3 d = terrain_octahedral_direction(uv);
        CHECK(raw[i][0] == doctest::Approx(20.0 - 10.0 * d.y).epsilon(1e-4));
        CHECK(raw[i][1] == doctest::Approx(d.x).epsilon(1e-4));
        CHECK(raw[i][2] == doctest::Approx(15.0 - 10.0 * d.y).epsilon(1e-4));
    }

    // Attached: the material points at the map (base color slot) and a table with each field's range.
    render::MeshStore store;
    auto material = s->material(store);
    REQUIRE(material);
    CHECK_FALSE(store.snapshot()->materials.at(*material)->base_color_texture.has_value());
    REQUIRE(s->attach_field_map(store, raw));
    const auto& assets = *store.snapshot();
    const MaterialAsset& m = *assets.materials.at(*material);
    REQUIRE(m.base_color_texture.has_value());
    const TextureAsset& map = *assets.textures.at(*m.base_color_texture);
    CHECK(map.format == TextureFormat::rgba8_unorm);
    CHECK(map.width == 64);
    const TextureAsset& attached = *assets.textures.at(*m.normal_texture);
    const math::vec4 ranges = texel(attached, 3, 6);
    CHECK(ranges.x == doctest::Approx(5.0f).epsilon(0.1));    // field 0: 15 - 10 at the top shell's north pole
    CHECK(ranges.y == doctest::Approx(25.0f).epsilon(0.05));  // ... to 30 at the datum's south pole
    CHECK(ranges.z == doctest::Approx(-1.0f).epsilon(0.05));
    CHECK(ranges.w == doctest::Approx(2.0f).epsilon(0.05));

    // A flat body with fields has no field map: its weights stay the vertices' at every distance.
    TerrainSurfaceDesc flat = desc;
    flat.up = TerrainUp::y;
    auto flat_made = TerrainSurface::make(*library, flat);
    REQUIRE(flat_made);
    CHECK_FALSE((*flat_made)->needs_field_map());
    CHECK(texel((*flat_made)->table(), 1, 6).z == 0.0f);
}

TEST_CASE("[terrain_distance.AC2] a LOD change cross-fades between two complete sets, and edits swap at once") {
    TerrainLodFade f;
    const std::vector<vx::ChunkRef> first{chunk(1, 0), chunk(2, 1), chunk(3, 2)};
    f.follow(first, 0.3, 1.0 / 60.0);
    CHECK_FALSE(f.active());  // nothing was shown: adopted at once
    CHECK(serials(f.kept) == std::vector<std::uint64_t>{1, 2, 3});

    // Chunk 3 splits into 4 and 5; chunk 2 gets a new transition face (another slot): both fade.
    const std::vector<vx::ChunkRef> second{chunk(1, 0), chunk(6, 1, 1), chunk(4, 3), chunk(5, 4)};
    f.follow(second, 0.3, 1.0 / 60.0);
    REQUIRE(f.active());
    CHECK(serials(f.kept) == std::vector<std::uint64_t>{1});
    CHECK(serials(f.incoming) == std::vector<std::uint64_t>{4, 5, 6});
    CHECK(serials(f.outgoing) == std::vector<std::uint64_t>{2, 3});
    CHECK(f.dissolve() > 0.0f);
    CHECK(f.dissolve() < 0.01f);
    CHECK(f.shows(3));

    // A newer selection waits for the fade, which then runs three times faster.
    const std::vector<vx::ChunkRef> third{chunk(1, 0), chunk(6, 1, 1), chunk(4, 3), chunk(7, 5)};
    int frames = 0;
    while (f.active()) {
        f.follow(third, 0.3, 1.0 / 60.0);
        ++frames;
        CHECK(serials(f.incoming).size() <= 3u);
    }
    CHECK(frames >= 6);  // 18 frames at 1x, 6 at 3x
    CHECK(frames <= 7);
    CHECK(serials(f.kept) == std::vector<std::uint64_t>{1, 4, 5, 6});
    CHECK_FALSE(f.shows(3));  // gone from the store after the fade
    f.follow(third, 0.3, 1.0 / 60.0);
    REQUIRE(f.active());
    CHECK(serials(f.incoming) == std::vector<std::uint64_t>{7});
    CHECK(serials(f.outgoing) == std::vector<std::uint64_t>{5});
    while (f.active()) {
        f.follow(third, 0.3, 1.0 / 60.0);
    }

    // An edit remeshes chunk 4 in place (same slot, new serial): swapped at once, no fade.
    const std::vector<vx::ChunkRef> edited{chunk(1, 0), chunk(6, 1, 1), chunk(8, 3), chunk(7, 5)};
    f.follow(edited, 0.3, 1.0 / 60.0);
    CHECK_FALSE(f.active());
    CHECK(serials(f.kept) == std::vector<std::uint64_t>{1, 6, 7, 8});
    CHECK_FALSE(f.shows(4));

    // No fade time: every change at once (the behavior before ADR 0104).
    f.follow(first, 0.0, 1.0 / 60.0);
    CHECK_FALSE(f.active());
    CHECK(serials(f.kept) == std::vector<std::uint64_t>{1, 2, 3});
}
