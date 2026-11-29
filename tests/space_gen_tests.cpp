// Spike SP-05 (VCH-081), throwaway: veach::hash test vectors (ADR 0044), system addresses (ADR 0050), and S1/B1
// stage hashes (ADR 0051): committed values the macOS gate and Windows CI both check, equal across thread counts and
// generation order, and equal at every scale. docs/research/spikes/sp-05-system-statistics.md. Since VCH-112 the
// stages run on engine/procgen's stage runtime, which must give the same hashes (procgen.AC9).

#include <doctest/doctest.h>
#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>
#include <veach/procgen/stage.hpp>
#include <veach/space/gen/address.hpp>
#include <veach/space/gen/realize.hpp>
#include <veach/space/gen/stages.hpp>
#include <veach/space/gen/system.hpp>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sg = space::gen;

// Reference vectors that pin the building blocks to published algorithms.
static_assert(veach::hash_id("") == 0xCBF29CE484222325ULL);   // FNV-1a 64 offset basis
static_assert(veach::hash_id("a") == 0xAF63DC4C8601EC8CULL);  // FNV-1a 64 of "a"
// SplitMix64's first output for seed 1234567 (Vigna's splitmix64.c): mix64(state + golden).
static_assert(veach::mix64(1234567ULL + veach::hash_golden) == 6457827717110365317ULL);
static_assert(veach::mul_high64(1ULL << 63, 4) == 2);
static_assert(veach::mul_high64(~0ULL, ~0ULL) == 0xFFFFFFFFFFFFFFFEULL);
static_assert(veach::unit_double(~0ULL) == 1.0 - 0x1p-53);
static_assert(veach::unit_double(0) == 0.0);
static_assert(veach::range(0, 0, 9) == 0 && veach::range(~0ULL, 0, 9) == 9 && veach::range(12345, 5, 5) == 5);

TEST_CASE("[sp05] veach::hash gives the committed test vectors") {
    // Regenerate only on purpose: a different value is a determinism contract change (ADR 0044, 0055).
    CHECK(veach::hash(0, 0) == 0x294cf66702b428c5ULL);
    CHECK(veach::hash(1, 2, 3, 4) == 0xd881bf874e1977b6ULL);
    CHECK(veach::hash(42, veach::hash_id("orbits"), 0x3f2a91c07e5b0000ULL, 7) == 0x16aa83b1f5698304ULL);
    CHECK(veach::hash(1, 2, 3, 4, 5, 6, 7) == 0xc4ab8f2e7941360dULL);
    CHECK(veach::hash_id("space:system") == 0x4fb6d5a2eba0be84ULL);
    CHECK(veach::hash(1, 2) != veach::hash(2, 1));
    CHECK(veach::hash(1, 2, 3) != veach::hash(1, 3, 2));
    veach::HashStream s = veach::HashStream::make(42, "orbits", 7);
    CHECK(s.key == veach::hash(42, veach::hash_id("orbits"), 7));
    CHECK(s.next() == veach::hash(s.key, 0));
    CHECK(s.next() == veach::hash(s.key, 1));
    CHECK(s.counter == 2);
}

TEST_CASE("[sp05] system addresses encode, decode and print at every layer") {
    for (std::uint32_t layer = 0; layer < sg::address_layers; ++layer) {
        CAPTURE(layer);
        CHECK(3 + 2 * sg::cell_bits_xz(layer) + sg::cell_bits_y(layer) + sg::system_bits(layer) + sg::body_bits == 64);
        const sg::SystemCoords max{layer, (1u << sg::cell_bits_xz(layer)) - 1u, (1u << sg::cell_bits_y(layer)) - 1u,
                                   (1u << sg::cell_bits_xz(layer)) - 1u,
                                   (std::uint64_t{1} << sg::system_bits(layer)) - 1u};
        const auto a = sg::SystemAddress::encode(max);
        REQUIRE(a.has_value());
        CHECK(a->decode() == max);
        CHECK(sg::parse_system_address(sg::to_string(*a)) == a);
        const sg::BodyAddress b = a->body(255);
        CHECK(b.index() == 255);
        CHECK(b.system() == *a);
        sg::SystemCoords over = max;
        ++over.system;
        CHECK_FALSE(sg::SystemAddress::encode(over).has_value());
        over = max;
        ++over.y;
        CHECK_FALSE(sg::SystemAddress::encode(over).has_value());
    }
    // The layout, high to low: layer | x | z | y | system | body.
    CHECK(sg::SystemAddress::encode({0, 1, 0, 0, 0})->value == 1ULL << (9 + 13 + 11 + 14));
    CHECK(sg::SystemAddress::encode({7, 0, 0, 0, 0})->value == 7ULL << 61);
    CHECK(sg::SystemAddress::encode({0, 0, 0, 0, 1})->value == 1ULL << 9);
    CHECK(sg::to_string(sg::SystemAddress{0x3f2a91c07e5b0000ULL}.body(4)) == "S:3f2a91c07e5b0000/B:4");
    CHECK_FALSE(sg::parse_system_address("S:3f2a91c07e5b0004").has_value());  // body bits set
    CHECK_FALSE(sg::SystemAddress::encode({8, 0, 0, 0, 0}).has_value());
}

namespace {

/// The bench's address spread (tests/bench/sp05_system_stats.cpp): all 8 layers, 64 systems per cell.
sg::SystemAddress sample_address(std::uint64_t i) {
    sg::SystemCoords c;
    c.layer = static_cast<std::uint32_t>(i % 8u);
    const std::uint64_t j = i / 8u;
    c.system = j % 64u;
    const std::uint64_t cell = j / 64u;
    c.x = (1u << (sg::cell_bits_xz(c.layer) - 1u)) + static_cast<std::uint32_t>(cell % 16u);
    c.z = (1u << (sg::cell_bits_xz(c.layer) - 1u)) + static_cast<std::uint32_t>((cell / 16u) % 16u);
    c.y = (1u << (sg::cell_bits_y(c.layer) - 1u)) + static_cast<std::uint32_t>((cell / 256u) % 8u);
    return *sg::SystemAddress::encode(c);
}

constexpr std::uint64_t sample_size = 2000;
const sg::UniverseRecord sample_universe{42, 0.5, {}};

struct StageHashes {
    std::uint64_t s1 = 0, b1 = 0;
};

StageHashes generate(std::uint64_t i, const sg::ScaleFactors* realize_at = nullptr,
                     std::uint32_t version = sg::system_stage_version) {
    const sg::StageContext ctx{&sample_universe, sample_address(i)};
    const sg::SystemRecord r = sg::generate_system(ctx, version);
    const std::vector<sg::BodyPhysics> p = sg::derive_all_body_physics(ctx, r);
    if (realize_at != nullptr) {
        (void)sg::realize(r, p, *realize_at);
    }
    return {sg::stage_hash(r), sg::stage_hash(p)};
}

StageHashes combine(const std::vector<StageHashes>& h) {  // in index order
    StageHashes out{veach::hash_id("s1"), veach::hash_id("b1")};
    for (const StageHashes& x : h) {
        out.s1 = veach::hash(out.s1, x.s1);
        out.b1 = veach::hash(out.b1, x.b1);
    }
    return out;
}

/// SP-05's stages on the engine's stage runtime (VCH-112), for the sample universe.
struct Runtime {
    veach::procgen::StageRegistry registry;
    sg::Stages stages{};
    std::unique_ptr<veach::procgen::StageRuntime> runtime;

    explicit Runtime(std::size_t capacity = 0) {
        auto s = sg::register_stages(registry, sample_universe);
        REQUIRE_MESSAGE(s.has_value(), (s ? std::string() : s.error().message));
        stages = *s;
        runtime = std::make_unique<veach::procgen::StageRuntime>(
            registry,
            veach::procgen::RuntimeOptions{.universe_seed = sample_universe.seed, .cache_capacity = capacity});
    }

    StageHashes hashes(std::uint64_t i) const {
        const std::uint64_t a = sample_address(i).value;
        return {*runtime->hash(stages.system, a), *runtime->hash(stages.body_physics, a)};
    }
    std::uint64_t hash_v1(std::uint64_t i) const { return *runtime->hash(stages.system_v1, sample_address(i).value); }
};

}  // namespace

TEST_CASE("[sp05][procgen.AC9] S1 and B1 stage hashes of a fixed sample match the committed ones, on the runtime") {
    Runtime rt;
    std::vector<StageHashes> direct(sample_size), on_runtime(sample_size), v1(sample_size), v1_runtime(sample_size);
    sg::Violations v;
    for (std::uint64_t i = 0; i < sample_size; ++i) {
        direct[i] = generate(i);
        on_runtime[i] = rt.hashes(i);
        v1[i] = generate(i, nullptr, 1);
        v1_runtime[i] = {rt.hash_v1(i), v1[i].b1};
        const auto system = rt.runtime->get(rt.stages.system, sample_address(i).value);
        const auto physics = rt.runtime->get(rt.stages.body_physics, sample_address(i).value);
        REQUIRE(system.has_value());
        REQUIRE(physics.has_value());
        v += sg::validate(**system, **physics);
    }
    const StageHashes c = combine(direct);
    const StageHashes r = combine(on_runtime);
    const StageHashes c1 = combine(v1);
    INFO(std::format("S1 0x{:016x}, B1 0x{:016x}; S1 v1 0x{:016x}, B1 on it 0x{:016x}", c.s1, c.b1, c1.s1, c1.b1));
    // Regenerate only on purpose: a different value is a stage version bump (system_stage_version,
    // body_physics_stage_version), or a dmath or veach::hash change. A released version's values never change: S1 v1
    // stays runnable beside v2 (ADR 0055, 0115).
    CHECK(c1.s1 == 0xc28a0456eedc0301ULL);
    CHECK(c1.b1 == 0xf2f6a4c18dbe873dULL);
    CHECK(combine(v1_runtime).s1 == c1.s1);
    CHECK(c.s1 == 0x86221a1208fcb915ULL);
    CHECK(c.b1 == 0x8532a7bc8da42bb5ULL);
    CHECK(r.s1 == c.s1);
    CHECK(r.b1 == c.b1);
    CHECK(v.total() == 0);
    // The runtime's seed is the one the stages always used (ADR 0050).
    const sg::StageContext ctx{&sample_universe, sample_address(5)};
    CHECK(veach::procgen::StageContext{sample_universe.seed, sample_address(5).value, sg::system_stage_id,
                                       sg::system_stage_version}
              .seed() == sg::stage_seed(ctx, sg::system_stage_id, sg::system_stage_version));
}

TEST_CASE("[sp05][procgen.AC9] stage hashes don't depend on thread count or generation order") {
    std::vector<StageHashes> one(sample_size);
    for (std::uint64_t i = 0; i < sample_size; ++i) {
        one[i] = generate(i);
    }
    for (const std::uint32_t threads : {1u, 4u}) {
        Runtime rt(256);  // a small cache: evictions mid-run must not change anything
        veach::JobSystem jobs(threads);
        std::vector<StageHashes> got(sample_size);
        jobs.parallel_for("sp05 stages", sample_size, 25, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = end; i-- > begin;) {  // backward within each chunk
                got[i] = rt.hashes(i);
            }
        });
        const StageHashes a = combine(one), b = combine(got);
        CHECK(a.s1 == b.s1);
        CHECK(a.b1 == b.b1);
        CHECK(rt.runtime->stats().evictions > 0);
    }
}

TEST_CASE("[sp05] records are equal at s = 1, 0.1 and 0.01, only realized geometry scales") {
    // The stage API has no scale input (StageContext has none); s reaches realize() only.
    const sg::ScaleFactors scales[] = {{1.0, 1.0}, {0.1, 0.1}, {0.01, 0.01}};
    std::vector<StageHashes> at[3];
    for (int k = 0; k < 3; ++k) {
        for (std::uint64_t i = 0; i < 200; ++i) {
            at[k].push_back(generate(i, &scales[k]));
        }
    }
    CHECK(combine(at[0]).s1 == combine(at[1]).s1);
    CHECK(combine(at[1]).s1 == combine(at[2]).s1);
    CHECK(combine(at[0]).b1 == combine(at[2]).b1);

    const sg::StageContext ctx{&sample_universe, sample_address(3)};
    const sg::SystemRecord r = sg::generate_system(ctx);
    REQUIRE(!r.bodies.empty());
    const std::vector<sg::BodyPhysics> p = sg::derive_all_body_physics(ctx, r);
    const sg::RealizedSystem big = sg::realize(r, p, scales[0]), small = sg::realize(r, p, scales[2]);
    CHECK(sg::realized_hash(big) != sg::realized_hash(small));
    CHECK(small.bodies[0].radius_m == doctest::Approx(0.01 * big.bodies[0].radius_m));
    // Surface gravity stays physical: GM / R² is the same at both scales.
    const double g_big = big.bodies[0].gm_m3_s2 / (big.bodies[0].radius_m * big.bodies[0].radius_m);
    const double g_small = small.bodies[0].gm_m3_s2 / (small.bodies[0].radius_m * small.bodies[0].radius_m);
    CHECK(g_small == doctest::Approx(g_big));
    const sg::RealizedViolations rv = sg::validate_realized(r, small);
    CHECK(rv.moon_hill + rv.moon_roche == 0);
}

namespace {

/// The equilibrium tide's amplitude a raiser of `mass_ratio` (its mass over the body's) at `distance` raises:
/// 1.5 (m/M) R⁴ / d³, water::tide_amplitude's closed form (Earth's Moon: 0.54 m). Canonical: + - * / only.
double tide_m(double mass_ratio, double radius, double distance) {
    const double r2 = radius * radius;
    return 1.5 * mass_ratio * r2 * r2 / (distance * distance * distance);
}

double percentile(const std::vector<double>& sorted, double p) {
    return sorted.empty() ? 0.0 : sorted[static_cast<std::size_t>(p * static_cast<double>(sorted.size() - 1))];
}

}  // namespace

TEST_CASE("[seas.AC1] habitable worlds' moons raise tides of 0.1 to a few meters, rare outliers allowed") {
    // Every potentially habitable planet of 20,000 systems (the sample universe's spread): the tide that rises and
    // falls, the moons' (the sum of their amplitudes: spring tides) and the star's unless the star has locked the
    // planet's spin (its bulge then stands still: most habitable planets of M dwarfs). S1 v1 put giant-impact moons at
    // 4-13 radii (tens of meters).
    constexpr std::uint64_t systems = 20000;
    std::vector<double> moon_tides, star_tides, totals, locked_tides, v1_moon_tides;
    std::uint64_t habitable = 0, locked = 0, with_impact_moon = 0, h = veach::hash_id("seas.AC1");
    sg::Violations v;
    for (std::uint64_t i = 0; i < systems; ++i) {
        const sg::StageContext ctx{&sample_universe, sample_address(i)};
        for (const std::uint32_t version : {2u, 1u}) {
            const sg::SystemRecord r = sg::generate_system(ctx, version);
            const std::vector<sg::BodyPhysics> p = sg::derive_all_body_physics(ctx, r);
            if (version == 2) {
                v += sg::validate(r, p);
            }
            for (std::uint32_t k = 0; k < r.planet_count; ++k) {
                const sg::BodyRecord& b = r.bodies[k];
                if (!p[k].potentially_habitable) {
                    continue;
                }
                double moons = 0.0;
                bool impact = false;
                for (const sg::BodyRecord& m : r.bodies) {
                    if (m.parent == b.index) {
                        moons += tide_m(m.mass_kg / b.mass_kg, b.radius_m, m.orbit.semi_major_axis_m);
                        impact = impact || m.mass_kg > 1e-4 * b.mass_kg;
                    }
                }
                if (version == 1) {
                    v1_moon_tides.push_back(moons);
                    continue;
                }
                const double star =
                    b.tidally_locked ? 0.0 : tide_m(r.star.mass_kg / b.mass_kg, b.radius_m, b.orbit.semi_major_axis_m);
                ++habitable;
                locked += b.tidally_locked ? 1u : 0u;
                with_impact_moon += impact ? 1u : 0u;
                moon_tides.push_back(moons);
                if (b.tidally_locked) {
                    locked_tides.push_back(moons);
                } else {
                    star_tides.push_back(star);
                    totals.push_back(moons + star);
                }
                h = veach::hash(h, std::bit_cast<std::uint64_t>(moons), std::bit_cast<std::uint64_t>(star));
            }
        }
    }
    std::ranges::sort(moon_tides);
    std::ranges::sort(star_tides);
    std::ranges::sort(totals);
    std::ranges::sort(locked_tides);
    std::ranges::sort(v1_moon_tides);
    std::vector<double> impact_tides;
    for (const double t : moon_tides) {
        if (t > 0.01) {
            impact_tides.push_back(t);
        }
    }
    const auto row = [](const char* what, const std::vector<double>& t) {
        return std::format("{}: 10 % {:.3f} m, 50 % {:.3f} m, 90 % {:.3f} m, 99 % {:.2f} m, max {:.1f} m", what,
                           percentile(t, 0.1), percentile(t, 0.5), percentile(t, 0.9), percentile(t, 0.99),
                           t.empty() ? 0.0 : t.back());
    };
    MESSAGE(
        std::format("{} habitable planets, {} locked to their star, {} with a giant-impact moon ({:.1f} % of the "
                    "others), hash 0x{:016x}",
                    habitable, locked, with_impact_moon,
                    100.0 * static_cast<double>(with_impact_moon) / static_cast<double>(habitable - locked), h));
    MESSAGE(row("planets that turn: moons and star (spring tides)", totals));
    MESSAGE(row("planets locked to their star: moons", locked_tides));
    MESSAGE(row("star (not locked)", star_tides));
    MESSAGE(row("moons, where a moon raises over 1 cm", impact_tides));
    MESSAGE(row("S1 v1's moons, same planets", v1_moon_tides));
    CHECK(v.total() == 0);
    REQUIRE(habitable > 1000);
    // The committed distribution (regenerate only on purpose: S1's moon model changed, or dmath or the hash).
    CHECK(h == 0x1c718739582f49a3ULL);
    // Typical tides 0.1 m to a few meters on planets that turn; outliers rare. Locked planets keep only small moons.
    CHECK(percentile(totals, 0.1) > 0.05);
    CHECK(percentile(totals, 0.5) > 0.1);
    CHECK(percentile(totals, 0.5) < 1.0);
    CHECK(percentile(totals, 0.9) < 4.0);
    CHECK(percentile(totals, 0.99) < 20.0);
    CHECK(percentile(impact_tides, 0.5) > 0.2);
    CHECK(percentile(impact_tides, 0.5) < 2.0);
    CHECK(percentile(locked_tides, 0.99) < 0.01);
}

TEST_CASE("[seas.AC6] the moon model's settings are creator data: chances, masses and tidal Q move the moons") {
    // Every habitable planet's giant-impact moons over 4,000 systems, by setting (C++ here; Luau and MCP set the
    // Universe component's moon_* fields and generate_system's moons argument).
    const auto impact_moons = [](const sg::MoonSettings& moons) {
        const sg::UniverseRecord u{.seed = 42, .habitability_bias = 0.5, .moons = moons};
        std::uint64_t count = 0;
        double tide = 0.0;
        sg::Violations v;
        for (std::uint64_t i = 0; i < 4000; ++i) {
            const sg::StageContext ctx{&u, sample_address(i)};
            const sg::SystemRecord r = sg::generate_system(ctx);
            v += sg::validate(r, sg::derive_all_body_physics(ctx, r));
            for (const sg::BodyRecord& m : r.bodies) {
                const sg::BodyRecord& p = r.bodies[m.parent == 0 ? m.index - 1 : m.parent - 1];
                if (m.parent != 0 && p.composition == std::string_view("space:composition.rocky") &&
                    m.mass_kg > 1e-4 * p.mass_kg) {
                    ++count;
                    tide += tide_m(m.mass_kg / p.mass_kg, p.radius_m, m.orbit.semi_major_axis_m);
                }
            }
        }
        CHECK(v.total() == 0);
        return std::pair{count, count > 0 ? tide / static_cast<double>(count) : 0.0};
    };
    const auto base = impact_moons({});
    const auto none = impact_moons({.impact_chance = 0.0, .small_impact_chance = 0.0});
    const auto all = impact_moons({.impact_chance = 1.0, .small_impact_chance = 1.0});
    const auto slow = impact_moons({.tidal_q_min = 500.0, .tidal_q_max = 1000.0});  // moons pushed out less
    MESSAGE(
        std::format("impact moons of rocky planets: {} by default, {} at chance 0, {} at chance 1; mean tide {:.2f} "
                    "m, {:.2f} m with Q 500-1000",
                    base.first, none.first, all.first, base.second, slow.second));
    CHECK(none.first == 0);
    CHECK(all.first > 2 * base.first);
    CHECK(slow.second > 1.5 * base.second);
    CHECK_FALSE(sg::check_moon_settings({.impact_chance = 1.5}).has_value());
    CHECK_FALSE(sg::check_moon_settings({.tidal_q_min = 90.0}).has_value());
    CHECK(sg::check_moon_settings({}).has_value());
}
