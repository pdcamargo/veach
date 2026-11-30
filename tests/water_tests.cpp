// Canonical water (docs/specs/water/spec.md, ADR 0110): the waves' phase, grids and queries, the cube-sphere chart and
// its blend bands, the sea state from the wind, tides and the ocean mask. The committed hashes run on the macOS gate
// and on Windows CI: the same seed, points and ticks must give the same bits on both.

#include "support/gpu_device.hpp"
#include "support/test_support.hpp"
#include "test_shaders.hpp"
#include "test_shaders_materials.hpp"

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>
#include <veach/render/scene_renderer.hpp>
#include <veach/space/gen/address.hpp>
#include <veach/space/ocean.hpp>
#include <veach/space/weather_module.hpp>
#include <veach/veach.hpp>
#include <veach/water/ocean.hpp>
#include <veach/water/waves.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

using namespace veach;
using namespace veach::water;

namespace {

constexpr double pi = 3.141592653589793238462643383279502884;

std::uint64_t fold(std::uint64_t h, double v) {
    return veach::hash(h, std::bit_cast<std::uint64_t>(v));
}

/// A sea at s = 0.01 (R = 63.7 km) under a 10 m/s wind toward the east.
Ocean test_ocean(double radius = 63'710.0, double wind = 10.0) {
    OceanDesc d;
    d.radius_m = radius;
    d.waves.seed = 42;
    d.waves.gravity = 9.81;
    d.wind = std::make_shared<SteadyWind>(wind, pi / 2.0);
    return Ocean(d);
}

math::dvec3 at_latlon(double lat_deg, double lon_deg) {
    const double lat = lat_deg * pi / 180.0, lon = lon_deg * pi / 180.0;
    return {dmath::cos(lat) * dmath::cos(lon), dmath::sin(lat), -dmath::cos(lat) * dmath::sin(lon)};
}

}  // namespace

TEST_CASE("[water.AC1] a wave's phase is an exact integer: the same bits every period, any tick") {
    const std::span<const Complex> table = phase_table();
    REQUIRE(table.size() == static_cast<std::size_t>(phase_steps));
    CHECK(table[0].re == 1.0);
    CHECK(table[0].im == 0.0);
    CHECK(phase_index(7, 0) == 0u);
    CHECK(phase_index(7, 3) == 21u);
    CHECK(phase_index(541, phase_steps + 17) == phase_index(541, 17));
    CHECK(phase_index(541, -17) == phase_index(541, phase_steps - 17));
    CHECK(phase_index(3900, (std::int64_t{1} << 52) + 5) ==
          phase_index(3900, ((std::int64_t{1} << 52) + 5) % phase_steps));

    const Spectrum s = draw_spectrum({.seed = 42}, 0, 10.0, 0.3);
    const WaveGrids a = evolve(s, 0.9, 1234);
    const WaveGrids b = evolve(s, 0.9, 1234 + 5 * phase_steps);
    CHECK(std::memcmp(a.bands[0].cells.data(), b.bands[0].cells.data(), a.bands[0].cells.size() * sizeof(WaveSample)) ==
          0);
}

TEST_CASE("[water.AC1] the spectrum follows the wind and shares its random draws across sea states") {
    const WaveSettings w{.seed = 42};
    const Spectrum calm = draw_spectrum(w, 0, 0.0, 0.0);
    CHECK(calm.bands[0].waves.empty());
    const Spectrum light = draw_spectrum(w, 0, 4.0, 0.0);
    const Spectrum gale = draw_spectrum(w, 0, 20.0, 0.0);
    CHECK(light.significant_height_m > 0.0);
    CHECK(gale.significant_height_m > 4.0 * light.significant_height_m);
    CHECK(gale.peak_wavelength_m > light.peak_wavelength_m);
    // Every wave index of a face draws one Gaussian whatever the wind: two sea states' h0 differ by a real factor.
    const Spectrum other = draw_spectrum(w, 0, 12.0, 0.0);
    const Spectrum near = draw_spectrum(w, 0, 13.0, 0.0);
    REQUIRE(other.bands[0].waves.size() == near.bands[0].waves.size());
    for (std::size_t i = 0; i < other.bands[0].waves.size(); i += 97) {
        const Complex a = other.bands[0].waves[i].h0;
        const Complex b = near.bands[0].waves[i].h0;
        CHECK(std::abs(a.re * b.im - a.im * b.re) <=
              1e-12 * (std::abs(a.re) + std::abs(a.im)) * (std::abs(b.re) + std::abs(b.im)) + 1e-300);
    }
    // Another face draws other phases.
    const Spectrum face1 = draw_spectrum(w, 1, 12.0, 0.0);
    CHECK(face1.bands[0].waves[10].h0 != other.bands[0].waves[10].h0);
    std::printf("water: Hs %.2f m at 4 m/s, %.2f m at 12 m/s, %.2f m at 20 m/s; %zu + %zu canonical waves\n",
                light.significant_height_m, other.significant_height_m, gale.significant_height_m,
                gale.bands[0].waves.size(), gale.bands[1].waves.size());
}

TEST_CASE("[water.AC2] the grids are the waves' exact sum, within the interpolation's error") {
    const Spectrum s = draw_spectrum({.seed = 7}, 2, 10.0, 1.0);
    const std::int64_t tick = 987'654;
    const WaveGrids g = evolve(s, 0.9, tick);
    // At grid points the FFT is the sum itself.
    const double cell = s.bands[0].size_m / s.bands[0].layout.grid;
    double worst_node = 0.0;
    for (const auto& [i, j] : {std::pair{0u, 0u}, std::pair{17u, 3u}, std::pair{100u, 77u}}) {
        WaveSample band0;
        const BandSpectrum& b0 = s.bands[0];
        Spectrum only0 = s;
        only0.bands[1].waves.clear();
        band0 = sum_waves(only0, 0.9, i * cell, j * cell, tick);
        const WaveSample grid = g.bands[0].cells[std::size_t{j} * b0.layout.grid + i];
        worst_node = std::max(
            {worst_node, std::abs(grid.h - band0.h), std::abs(grid.dx - band0.dx), std::abs(grid.vh - band0.vh)});
    }
    CHECK(worst_node < 1e-9);
    // Between nodes, Catmull-Rom within 3 % of the significant height (the owner's test).
    for (const auto& [x, y] : {std::pair{3.0, -7.0}, std::pair{-120.0, 48.0}, std::pair{260.0, 310.0},
                               std::pair{1.0e7 + 0.37, -4.2e6 - 0.11}}) {
        const WaveSample exact = sum_waves(s, 0.9, x, y, tick);
        const WaveSample grid = g.sample(x, y);
        CHECK(std::abs(grid.h - exact.h) < 0.03 * s.significant_height_m);
    }
}

TEST_CASE("[water.AC3] the chart blends faces continuously, keeping the sea's variance") {
    const double band = 1500.0 / 63'710.0;
    // A path across the +X / +Z edge (x = z): the weights move smoothly and their squares sum to 1.
    double previous = -1.0;
    for (int k = -20; k <= 20; ++k) {
        const double a = pi / 4.0 + k * band / 20.0;
        const math::dvec3 d(std::cos(a), 0.1, std::sin(a));
        const ChartBlend b = chart_blend(math::normalize(d), band);
        double sum2 = 0.0;
        double plus_x = 0.0;
        for (std::uint32_t i = 0; i < b.count; ++i) {
            sum2 += b.faces[i].weight * b.faces[i].weight;
            plus_x += b.faces[i].face == 0 ? b.faces[i].weight : 0.0;
        }
        CHECK(sum2 == doctest::Approx(1.0).epsilon(1e-12));
        if (previous >= 0.0) {
            CHECK(plus_x <= previous + 1e-12);  // +X fades out toward +Z
            CHECK(previous - plus_x < 0.2);
        }
        previous = plus_x;
    }
    // At a cube corner three faces meet.
    CHECK(chart_blend(math::normalize(math::dvec3(1.0, 1.0, 1.0)), band).count == 3);
    // Deep inside a face, only that face.
    const ChartBlend inside = chart_blend(math::dvec3(0.0, 0.0, -1.0), band);
    CHECK(inside.count == 1);
    CHECK(inside.faces[0].face == 5);
    CHECK(inside.faces[0].weight == 1.0);
    // face_angles and face_direction are inverses.
    const math::dvec3 d = math::normalize(math::dvec3(0.3, -0.2, 0.9));
    const math::dvec3 back = face_direction(4, face_angles(4, d));
    CHECK(math::length(back - d) < 1e-15);

    // The surface is continuous across the edge: heights 1 m apart differ by far less than the waves.
    const Ocean ocean = test_ocean();
    double worst = 0.0;
    for (int k = -30; k <= 30; ++k) {
        const double a = pi / 4.0 + k * 2.0 / 63'710.0;
        const math::dvec3 p = math::normalize(math::dvec3(std::cos(a), 0.05, std::sin(a))) * 63'710.0;
        const math::dvec3 q =
            math::normalize(math::dvec3(std::cos(a + 1.0 / 63'710.0), 0.05, std::sin(a + 1.0 / 63'710.0))) * 63'710.0;
        worst = std::max(worst, std::abs(*ocean.height_at(p, 600) - *ocean.height_at(q, 600)));
    }
    CHECK(worst < 0.5);
}

TEST_CASE("[water.AC4] the height over a point inverts the waves' horizontal displacement") {
    const Ocean ocean = test_ocean();
    const std::int64_t tick = 54'321;
    for (const math::dvec3& d : {at_latlon(10.0, 20.0), at_latlon(-33.0, 151.0), at_latlon(44.9, 45.0)}) {
        // Displace a chart point forward, then ask for the height over where it landed.
        const Displacement f = ocean.displacement(d, tick);
        const math::dvec3 landed = d * 63'710.0 + f.horizontal;
        const double h = *ocean.height_at(landed, tick);
        CHECK(std::abs(h - f.height_m) < 0.005);
        const WaterSample s = *ocean.sample(landed, tick);
        CHECK(s.height_m == h);
        CHECK(math::dot(s.normal, math::normalize(landed)) > 0.8);
    }
}

TEST_CASE("[water.AC5] the sea state changes continuously with the wind: no pops") {
    const math::dvec3 p = at_latlon(5.0, 30.0) * 63'710.0;
    double previous = 0.0;
    double worst = 0.0;
    for (int k = 0; k <= 40; ++k) {
        const double wind = 9.0 + 0.05 * k;  // across the 10 m/s bucket edge
        const double h = *test_ocean(63'710.0, wind).height_at(p, 4000);
        if (k > 0) {
            worst = std::max(worst, std::abs(h - previous));
        }
        previous = h;
    }
    CHECK(worst < 0.05);
    // A calm sea is flat at its level.
    CHECK(*test_ocean(63'710.0, 0.0).height_at(p, 4000) == 0.0);
}

TEST_CASE("[water.AC6] the canonical sea's heights are the same bits on every platform") {
    // Committed: the macOS gate and Windows CI must both reproduce it (ADR 0043).
    const Ocean ocean = test_ocean();
    std::uint64_t h = hash_id("water.AC6");
    for (const std::int64_t tick : {std::int64_t{0}, std::int64_t{1}, std::int64_t{59'999}, std::int64_t{1} << 40}) {
        for (const math::dvec3& d : {at_latlon(0.0, 0.0), at_latlon(12.5, -70.0), at_latlon(-45.0, 135.0),
                                     at_latlon(35.26, 45.0), at_latlon(80.0, 10.0)}) {
            const WaterSample s = *ocean.sample(d * 63'710.0, tick);
            h = fold(h, s.height_m);
            h = fold(h, s.velocity.x);
            h = fold(h, s.normal.y);
        }
    }
    std::printf("water.AC6 hash %016llx\n", static_cast<unsigned long long>(h));
    CHECK(h == 0x04233ec8ca19b4f6ULL);
}

TEST_CASE("[water.AC7] the CPU cost of a tick and of a query") {
    const Ocean ocean = test_ocean();
    const math::dvec3 p = at_latlon(10.0, 20.0) * 63'710.0;
    (void)ocean.height_at(p, 100);  // draws the spectra
    const auto t0 = std::chrono::steady_clock::now();
    (void)ocean.height_at(p, 101);  // evolves the tick's grids
    const auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) {
        (void)ocean.height_at(p + math::dvec3(i * 0.7, 0.0, 0.0), 101);
    }
    const auto t2 = std::chrono::steady_clock::now();
    const SeaKey key = ocean
                           .sea_state(face_of(math::normalize(p)),
                                      face_angles(face_of(math::normalize(p)), math::normalize(p)), 101)[0]
                           .key;
    const auto t3 = std::chrono::steady_clock::now();
    (void)evolve(*ocean.spectrum(key), 0.9, 102);
    const auto t4 = std::chrono::steady_clock::now();
    const auto ms = [](auto a, auto b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    std::printf("water: first query of a tick %.2f ms, 100 queries %.2f ms, one key's grids %.2f ms\n", ms(t0, t1),
                ms(t1, t2), ms(t3, t4));
    CHECK(ms(t1, t2) > 0.0);
}

TEST_CASE("[water.AC8] tides: the equilibrium bulge, toward and away from the raiser") {
    // Earth and Moon, physical: about 0.54 m under the Moon, -0.27 m at 90 degrees.
    const double a = tide_amplitude(7.342e22 / 5.972e24, 6.371e6, 3.844e8);
    CHECK(a == doctest::Approx(0.535).epsilon(0.02));
    const std::vector<TideRaiser> moon{{math::dvec3(1.0, 0.0, 0.0), a}};
    CHECK(equilibrium_tide(moon, math::dvec3(1.0, 0.0, 0.0)) == doctest::Approx(a));
    CHECK(equilibrium_tide(moon, math::dvec3(-1.0, 0.0, 0.0)) == doctest::Approx(a));
    CHECK(equilibrium_tide(moon, math::dvec3(0.0, 1.0, 0.0)) == doctest::Approx(-0.5 * a));
}

TEST_CASE("[water.AC9] the mask: water below sea level that reaches the ocean, cut-off basins stay dry") {
    constexpr std::uint32_t cells = 16;
    const std::vector<math::dvec3> dirs = ocean_mask_directions(cells);
    std::vector<float> ground(dirs.size());
    for (std::size_t i = 0; i < dirs.size(); ++i) {
        const math::dvec3& d = dirs[i];
        // An ocean over the southern hemisphere, a small hollow far inland in the north.
        float g = d.y < 0.0 ? -100.0f : 200.0f;
        if (math::length(d - math::normalize(math::dvec3(0.0, 1.0, 0.0))) < 0.15) {
            g = -50.0f;
        }
        ground[i] = g;
    }
    const OceanMask m = build_ocean_mask(cells, ground, 32);
    CHECK(m.kind[m.cell_of(math::dvec3(0.0, -1.0, 0.0))] == OceanMask::ocean);
    CHECK(m.kind[m.cell_of(math::dvec3(0.0, 1.0, 0.0))] == OceanMask::basin);
    CHECK(m.kind[m.cell_of(math::normalize(math::dvec3(1.0, 0.5, 0.0)))] == OceanMask::land);
    CHECK(m.ocean_cells > 0);
    CHECK(m.basin_cells > 0);
    // Reach covers the coast's land cells too.
    CHECK(m.reach[m.cell_of(math::normalize(math::dvec3(1.0, 0.02, 0.0)))] == 1);
    CHECK(m.reach[m.cell_of(math::dvec3(0.0, 1.0, 0.0))] == 0);

    OceanDesc d;
    d.radius_m = 63'710.0;
    d.mask = std::make_shared<OceanMask>(m);
    const Ocean ocean(d);
    CHECK(ocean.sample(math::dvec3(0.0, -63'710.0, 0.0), 0).has_value());
    CHECK_FALSE(ocean.sample(math::dvec3(0.0, 63'710.0, 0.0), 0).has_value());
    CHECK(ocean.sample(math::dvec3(0.0, -63'710.0, 0.0), 0)->depth_m == doctest::Approx(100.0));
}

namespace {

/// The GPU's displacement at probe directions around a camera, against the CPU's, at one radius.
void check_gpu_agrees(double radius) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    World world;
    world.import<CoreModule>();
    world.component<Camera>();
    render::Renderer renderer(*device);
    auto owned = std::make_unique<render::OceanSurface>();
    render::OceanSurface& surface = *owned;
    renderer.add_feature(std::move(owned));
    const Ocean ocean = test_ocean(radius, 12.0);
    OceanFrames frames;
    const math::dvec3 n = at_latlon(10.0, 20.0);
    OceanView view{.camera_body_fixed = n * (radius + 2.0), .tick = 123'457, .surface = 1};
    // Probes from the footpoint out to 2 km, in every direction.
    math::dvec3 e1, e2;
    chart_axes(face_of(n), n, e1, e2);
    for (int k = 0; k < 24; ++k) {
        const double r = 3.0 + 80.0 * k;
        const double a = 0.7 * k;
        view.probes.push_back(math::normalize(n * radius + (e1 * std::cos(a) + e2 * std::sin(a)) * r));
    }
    renderer.add_extractor("ocean", [&](const World&, render::RenderWorld& out) {
        out.emplace<render::OceanFrame>(frames.build(ocean, view));
    });
    for (std::uint32_t i = 0; i <= device->frames_in_flight(); ++i) {
        renderer.extract(world);
        renderer.render();
    }
    renderer.readbacks().flush();
    REQUIRE(surface.probes().size() == view.probes.size());
    CHECK(surface.probe_tick() == view.tick);
    double hs = 0.0;
    for (const KeyWeight& k : ocean.sea_state(face_of(n), face_angles(face_of(n), n), view.tick)) {
        hs += k.weight * ocean.spectrum(k.key)->significant_height_m;
    }
    REQUIRE(hs > 1.0);
    const double tolerance = 0.01 + 0.01 * hs;
    double worst_height = 0.0, worst_over = 0.0, worst_horizontal = 0.0;
    for (const render::OceanProbe& p : surface.probes()) {
        const Displacement cpu = ocean.displacement(p.direction, view.tick);
        worst_height = std::max(worst_height, std::abs(cpu.height_m - p.height_m));
        worst_horizontal = std::max(worst_horizontal, math::length(cpu.horizontal - p.horizontal));
        // The canonical height over where the GPU put the chart point is the GPU's height there.
        const double over = *ocean.height_at(p.direction * radius + p.horizontal, view.tick);
        worst_over = std::max(worst_over, std::abs(over - p.height_m));
        CHECK(p.water);
    }
    std::printf(
        "water.AC10 R = %.0f m, Hs %.2f m: GPU vs CPU worst height %.2e m, horizontal %.2e m, height over the "
        "displaced point %.2e m (tolerance %.3f m)\n",
        radius, hs, worst_height, worst_horizontal, worst_over, tolerance);
    CHECK(worst_height < tolerance);
    CHECK(worst_horizontal < tolerance);
    CHECK(worst_over < tolerance);
}

}  // namespace

TEST_CASE("[water.AC10] the GPU draws the canonical waves: its displacement matches the CPU's, s = 0.01 and s = 1" *
          doctest::test_suite("gpu")) {
    check_gpu_agrees(63'710.0);
    check_gpu_agrees(6'371'000.0);
}

namespace {

namespace vs = veach::space;

vs::StarSystem slice_system(double scale) {
    auto s = vs::realize(
        {.seed = 42, .system = ::space::gen::parse_system_address("S:1000400100008000")->value, .scale = scale});
    REQUIRE_MESSAGE(s.has_value(), (s ? std::string() : s.error().message));
    return std::move(*s);
}

double physical_mass_of(const vs::StarSystem& s, std::uint32_t index) {
    for (const auto& b : s.record.bodies) {
        if (b.index == index) {
            return b.mass_kg;
        }
    }
    return 1.0;
}

}  // namespace

TEST_CASE("[water.AC8] tides from the rails keep their heights in meters at every scale (ADR 0106)") {
    std::vector<std::vector<TideRaiser>> by_scale;
    for (const double scale : {0.01, 1.0}) {
        auto system = std::make_shared<const vs::StarSystem>(slice_system(scale));
        const vs::RealizedBody& home = *system->home();
        const vs::OrbitalTide tide(system, home.index, 1.0);
        for (const auto& b : system->record.bodies) {
            if (b.parent == home.index && scale == 1.0) {
                std::printf("water.AC8 home's moon b%u: %.4f of home's mass, a = %.0f km, home R = %.0f km\n", b.index,
                            b.mass_kg / physical_mass_of(*system, home.index), b.orbit.semi_major_axis_m * 1e-3,
                            home.radius * 1e-3);
            }
        }
        by_scale.push_back(tide.raisers(0));  // the epoch: the same orbital phase at every scale
        // The creator's multiplier scales them.
        const vs::OrbitalTide doubled(system, home.index, 2.0);
        CHECK(doubled.raisers(0).at(0).amplitude_m == doctest::Approx(2.0 * by_scale.back().at(0).amplitude_m));
        // Directions are unit vectors in the body-fixed frame; the tide's mean over the sphere is 0.
        double sum = 0.0;
        const std::vector<math::dvec3> dirs = ocean_mask_directions(16);
        for (const math::dvec3& d : dirs) {
            sum += equilibrium_tide(by_scale.back(), d);
        }
        CHECK(std::abs(sum / static_cast<double>(dirs.size())) < 0.05 * by_scale.back().at(0).amplitude_m + 1e-6);
    }
    REQUIRE(by_scale[0].size() == by_scale[1].size());
    REQUIRE(by_scale[0].size() >= 2);  // the star and home's moon
    for (std::size_t i = 0; i < by_scale[0].size(); ++i) {
        CHECK(by_scale[0][i].amplitude_m == doctest::Approx(by_scale[1][i].amplitude_m).epsilon(1e-6));
        std::printf("water.AC8 raiser %zu: %.4f m at s = 0.01 and %.4f m at s = 1\n", i, by_scale[0][i].amplitude_m,
                    by_scale[1][i].amplitude_m);
    }
}

TEST_CASE("[water.AC9] sea level and the ocean mask come from the planet type and its terrain") {
    const auto system = std::make_shared<const vs::StarSystem>(slice_system(0.1));
    const vs::RealizedBody& home = *system->home();
    const std::vector<vs::BiomeFile> files{
        {"biomes/seas.planet.json",
         R"({"veach_planet": 1, "id": "test:seas", "extends": "space:temperate", "sea_level": 0.28,
             "when": [{"temperature_k": [0, 1]}]})"}};
    auto catalog = vs::build_biome_catalog(files);
    REQUIRE(catalog.has_value());
    auto terrain = vs::planet_terrain(*system, home, *catalog, {.planet_type = "test:seas"});
    REQUIRE_MESSAGE(terrain.has_value(), (terrain ? std::string() : terrain.error().message));
    CHECK(*vs::sea_level_radius(home, **terrain) == doctest::Approx(home.radius + 0.28 * home.relief));
    const auto ocean = vs::body_ocean(system, home, **terrain, nullptr, {.mask_cells = 48});
    REQUIRE(ocean != nullptr);
    const OceanMask& mask = *ocean->desc().mask;
    const double share = mask.ocean_cells / static_cast<double>(mask.kind.size());
    std::printf("water.AC9 ocean %.1f %% of the surface, %u basin cells, mask %016llx\n", 100.0 * share,
                mask.basin_cells, static_cast<unsigned long long>(mask.hash()));
    CHECK(share > 0.2);
    CHECK(share < 0.6);
    // The ground the mask holds is the terrain's, relative to sea level.
    std::size_t i = 0;
    for (; i < mask.kind.size() && mask.kind[i] != OceanMask::ocean; ++i) {
    }
    REQUIRE(i < mask.kind.size());
    const math::dvec3 d =
        mask.cell_direction(static_cast<std::uint32_t>(i / (48 * 48)), static_cast<std::uint32_t>(i % 48),
                            static_cast<std::uint32_t>((i / 48) % 48));
    CHECK(mask.ground_m[i] < 0.0f);
    CHECK(static_cast<double>(mask.ground_m[i]) ==
          doctest::Approx((*terrain)->query(d * home.radius).height_m - (ocean->desc().radius_m - home.radius))
              .epsilon(1e-5));
    CHECK(ocean->sample(d * home.radius, 0).has_value());
    // A planet type without a sea level has no sea.
    auto dry = vs::planet_terrain(*system, home, *catalog, {.planet_type = "space:airless"});
    REQUIRE(dry.has_value());
    CHECK_FALSE((*dry)->sea_level_m().has_value());
    CHECK(vs::body_ocean(system, home, **dry, nullptr, {.mask_cells = 8}) == nullptr);
}

namespace {

/// The slice's home at s = 0.1 as another body of its kind: the same record, another terrain seed.
vs::RealizedBody home_with_seed(const vs::StarSystem& system, std::uint64_t k) {
    vs::RealizedBody body = *system.home();
    body.terrain_seed = veach::hash(veach::hash_id("seas"), k);
    return body;
}

}  // namespace

TEST_CASE("[seas.AC2] Earth-like worlds' seas cover a third to three quarters of the surface, drawn per body") {
    const auto system = std::make_shared<const vs::StarSystem>(slice_system(0.1));
    auto catalog = vs::build_biome_catalog({});
    REQUIRE(catalog.has_value());
    std::vector<double> shares;
    std::uint64_t h = veach::hash_id("seas.AC2");
    for (std::uint64_t k = 0; k < 8; ++k) {
        const vs::RealizedBody body = home_with_seed(*system, k);
        // The seas only: eroding eight bodies' regions (ADR 0118) would cost minutes and changes no sea level.
        auto terrain = vs::planet_terrain(
            *system, body, *catalog,
            {.disabled_features = {"space:temperate/erosion.canyon", "space:temperate/erosion.range"},
             .planet_type = "space:temperate"});
        REQUIRE(terrain.has_value());
        REQUIRE((*terrain)->sea_cover().has_value());
        const double cover = *(*terrain)->sea_cover();
        CHECK(cover >= 0.35);
        CHECK(cover <= 0.75);
        const auto ocean = vs::body_ocean(system, body, **terrain, nullptr, {.mask_cells = 48});
        REQUIRE(ocean != nullptr);
        const OceanMask& mask = *ocean->desc().mask;
        const double total = static_cast<double>(mask.kind.size());
        const double share = mask.ocean_cells / total, basins = mask.basin_cells / total;
        std::printf(
            "seas.AC2 body %llu: drawn %.1f %%, ocean %.1f %%, dry basins %.1f %%, sea level %.0f m (%.3f of "
            "the relief)\n",
            static_cast<unsigned long long>(k), 100.0 * cover, 100.0 * share, 100.0 * basins,
            *(*terrain)->sea_level_m(), *(*terrain)->sea_level_m() / body.relief);
        // The ocean is what was drawn less the cut-off basins (equal-angle cells, area-weighted draw: a few %).
        CHECK(share + basins == doctest::Approx(cover).epsilon(0.1));
        CHECK(share > cover - 0.12);
        shares.push_back(share);
        h = veach::hash(h, std::bit_cast<std::uint64_t>(*(*terrain)->sea_level_m()), mask.hash());
    }
    std::ranges::sort(shares);
    std::printf("seas.AC2 ocean shares %.2f to %.2f, hash %016llx\n", shares.front(), shares.back(),
                static_cast<unsigned long long>(h));
    CHECK(shares.back() - shares.front() > 0.1);  // it varies by body
    // Regenerate only on purpose: the temperate type, its features, the draw or procgen changed (last: temperate 7,
    // canyons@4's joint blocks, ADR 0142).
    CHECK(h == 0xd0ec0d3d064dba58ULL);
}

TEST_CASE("[seas.AC3] altitude is measured from sea level, coasts are sandy and flattened toward it") {
    const auto system = std::make_shared<const vs::StarSystem>(slice_system(0.1));
    const vs::RealizedBody& home = *system->home();
    auto catalog = vs::build_biome_catalog({});
    REQUIRE(catalog.has_value());
    auto terrain = vs::planet_terrain(*system, home, *catalog);
    REQUIRE(terrain.has_value());
    REQUIRE((*terrain)->type().id == "space:temperate");
    const double sea = *(*terrain)->sea_level_m();
    const double relief = home.relief;
    std::uint32_t shore = 0, coast = 0, deep = 0, seabed = 0;
    for (const math::dvec3& d : ocean_mask_directions(24)) {
        const vs::TerrainPoint p = (*terrain)->query(d * home.radius);
        CHECK(p.altitude == doctest::Approx((p.base_height_m - sea) / relief).epsilon(1e-4).scale(1.0));
        const auto weight = [&](std::string_view id) {
            for (const auto& w : p.biomes) {
                if (w.biome == id) {
                    return w.weight;
                }
            }
            return 0.0;
        };
        if (std::abs(p.altitude) < 0.005 && p.temperature_c > 5.0) {
            ++shore;
            coast += weight("space:coast") > 0.5 ? 1u : 0u;
        }
        if (p.altitude < -0.05) {
            ++deep;
            seabed += weight("space:seabed") > 0.99 ? 1u : 0u;
        }
    }
    std::printf("seas.AC3 %u warm shore points, %u in the coast biome; %u deep, %u seabed\n", shore, coast, deep,
                seabed);
    REQUIRE(shore > 10);
    CHECK(coast > shore * 9 / 10);
    REQUIRE(deep > 100);
    CHECK(seabed == deep);
}

TEST_CASE("[seas.AC4] arid worlds have small seas, cold ones frozen seas of flat ice, airless ones none") {
    const auto system = std::make_shared<const vs::StarSystem>(slice_system(0.1));
    const vs::RealizedBody& home = *system->home();
    auto catalog = vs::build_biome_catalog({});
    REQUIRE(catalog.has_value());

    auto arid = vs::planet_terrain(*system, home, *catalog, {.planet_type = "space:arid"});
    REQUIRE(arid.has_value());
    REQUIRE((*arid)->sea_cover().has_value());
    CHECK(*(*arid)->sea_cover() >= 0.04);
    CHECK(*(*arid)->sea_cover() <= 0.15);
    const auto arid_sea = vs::body_ocean(system, home, **arid, nullptr, {.mask_cells = 48});
    REQUIRE(arid_sea != nullptr);
    const double arid_share = arid_sea->desc().mask->ocean_cells / static_cast<double>(6 * 48 * 48);
    std::printf("seas.AC4 arid: drawn %.1f %%, ocean %.1f %%\n", 100.0 * *(*arid)->sea_cover(), 100.0 * arid_share);
    CHECK(arid_share > 0.01);
    CHECK(arid_share < 0.15);

    auto cold = vs::planet_terrain(*system, home, *catalog, {.planet_type = "space:cold"});
    REQUIRE(cold.has_value());
    REQUIRE((*cold)->sea_level_m().has_value());
    CHECK((*cold)->sea_frozen());
    CHECK(vs::body_ocean(system, home, **cold, nullptr, {.mask_cells = 8}) == nullptr);  // ice, no water
    const double level = *(*cold)->sea_level_m();
    std::uint32_t under = 0, flat = 0;
    for (const math::dvec3& d : ocean_mask_directions(16)) {
        const vs::TerrainPoint p = (*cold)->query(d * home.radius);
        if (p.altitude < -0.01) {
            ++under;
            // The meter band's detail (30 m) rides on the ice.
            flat += std::abs(p.height_m - level) < 40.0 ? 1u : 0u;
        }
    }
    std::printf("seas.AC4 cold: sea level %.0f m, %u points under it, %u on the ice\n", level, under, flat);
    REQUIRE(under > 50);
    CHECK(flat == under);

    auto airless = vs::planet_terrain(*system, home, *catalog, {.planet_type = "space:airless"});
    REQUIRE(airless.has_value());
    CHECK_FALSE((*airless)->sea_level_m().has_value());
}

TEST_CASE("[water.AC11] the camera's medium: water under the canonical surface, a sealed interior stays dry") {
    const Ocean ocean = test_ocean();
    const math::dvec3 n = at_latlon(3.0, 4.0);
    const double surface = 63'710.0 + *ocean.height_at(n * 63'710.0, 50);
    render::RenderView::CameraMedium medium;
    apply_camera_medium(ocean, n * (surface + 3.0), 50, 7, medium);
    CHECK(medium.kind == Medium::air);
    apply_camera_medium(ocean, n * (surface - 2.0), 50, 7, medium);
    CHECK(medium.kind == Medium::water);
    CHECK(medium.body == 7);
    CHECK(medium.depth_m == doctest::Approx(2.0).epsilon(0.05));
    render::RenderView::CameraMedium sealed{.kind = Medium::interior};
    apply_camera_medium(ocean, n * (surface - 20.0), 50, 7, sealed);
    CHECK(sealed.kind == Medium::interior);
}

namespace {

/// Copies the frame's "visibility" target into a readback buffer, and records what the transparent stage gave.
class StageProbe final : public render::RenderFeature {
public:
    [[nodiscard]] std::string_view name() const override { return "test.stage_probe"; }
    [[nodiscard]] Result<> prepare(rhi::Device& device) override {
        device_ = &device;
        return {};
    }
    [[nodiscard]] bool reads_opaque_copy() const override { return true; }
    void record_transparent(render::RenderGraph&, const render::FrameContext&,
                            const render::TransparentStage& stage) override {
        stage_calls_++;
        had_copy_ = stage.opaque_radiance.has_value() && stage.opaque_depth.has_value();
    }
    void record(render::RenderGraph& graph, const render::FrameContext& frame) override {
        const std::optional<render::GraphResource> visibility = frame.blackboard->get("visibility");
        REQUIRE(visibility.has_value());
        width_ = frame.width;
        height_ = frame.height;
        if (!buffer_.is_valid()) {
            buffer_ = *device_->create_buffer({std::uint64_t{width_} * height_ * 8, rhi::BufferUsage::copy_dst,
                                               rhi::MemoryType::readback, "visibility probe"});
        }
        const render::GraphResource target = graph.import(buffer_, "visibility probe", rhi::ResourceState::undefined);
        graph.add_transfer_pass(
            "visibility probe",
            [&](render::PassBuilder& b) {
                b.read(*visibility, rhi::ResourceState::copy_src);
                b.write(target, rhi::ResourceState::copy_dst);
            },
            [source = *visibility, target](render::PassContext& ctx) {
                ctx.cmd.copy_texture_to_buffer(ctx.texture(source), ctx.buffer(target));
            });
    }
    ~StageProbe() override {
        if (buffer_.is_valid()) {
            device_->wait_idle();
            device_->destroy(buffer_);
        }
    }
    StageProbe() = default;
    StageProbe(const StageProbe&) = delete;
    StageProbe& operator=(const StageProbe&) = delete;
    StageProbe(StageProbe&&) = delete;
    StageProbe& operator=(StageProbe&&) = delete;

    std::uint32_t at(std::uint32_t x, std::uint32_t y) {
        device_->wait_idle();
        const auto* words = static_cast<const std::uint32_t*>(device_->map(buffer_));
        REQUIRE(words != nullptr);
        return words[(std::size_t{y} * width_ + x) * 2];
    }
    int stage_calls_ = 0;
    bool had_copy_ = false;
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;

private:
    rhi::Device* device_ = nullptr;
    rhi::BufferHandle buffer_;
};

}  // namespace

TEST_CASE("[water.AC12] the transparent stage: a forward surface is depth-tested and writes its surface id" *
          doctest::test_suite("gpu")) {
    auto device = test::gpu_device();
    if (!device) {
        return;
    }
    test::TempProject project{"water-stage"};
    World world;
    world.import<CoreModule>();
    world.component<Camera>();
    world.component<RuntimeMeshInstance>();
    world.component<DirectionalLight>();
    world.component<Sky>();
    AssetServer assets{world, project.path()};
    render::Renderer renderer(*device);
    renderer.add_feature(std::make_unique<render::SceneRenderer>(
        render::SceneShaders{test_shaders::path_tracer(), test_shaders::realtime_visibility(),
                             test_shaders::realtime_shade_bins()},
        test_shaders::material_kinds, assets));
    renderer.add_feature(std::make_unique<render::OceanSurface>());
    auto owned = std::make_unique<StageProbe>();
    StageProbe& probe = *owned;
    renderer.add_feature(std::move(owned));
    // A wall standing in the sea 20 m ahead; the camera 2 m above the water, looking along -Z.
    render::MeshStore& meshes = renderer.meshes();
    render::MeshData box;
    for (const auto& [x, y] :
         {std::pair{-1.0f, -1.0f}, std::pair{1.0f, -1.0f}, std::pair{1.0f, 1.0f}, std::pair{-1.0f, 1.0f}}) {
        MeshVertex v;
        v.position = {x, y, 0.0f};
        v.normal = {0.0f, 0.0f, 1.0f};
        box.vertices.push_back(v);
    }
    box.indices = {0, 1, 2, 0, 2, 3};
    box.materials = {meshes.add_material({.name = "grey", .base_color = {0.5f, 0.5f, 0.5f, 1.0f}})};
    const AssetId quad = *meshes.add(box);
    world.entity("wall")
        .set(Transform{{0.0, 3.0, -20.0}, math::quat(1.0f, 0.0f, 0.0f, 0.0f), math::vec3(6.0f, 6.0f, 1.0f)})
        .set(RuntimeMeshInstance{quad});
    world.entity("sky").set(Sky{.mode = SkyMode::constant, .color = math::vec3(0.2f, 0.3f, 0.5f)});
    world.entity("camera")
        .set(Transform{{0.0, 2.0, 0.0}, math::quat(1.0f, 0.0f, 0.0f, 0.0f), math::vec3(1.0f)})
        .set(Camera{math::radians(60.0f), 0.1f, true})
        .set(AntiAliasing{.temporal = false});
    // A calm sea of radius R whose center is R below the world's origin: its body-fixed frame is the world's, moved.
    constexpr double radius = 6'371'000.0;
    OceanDesc d;
    d.radius_m = radius;
    const Ocean ocean(d);
    OceanFrames frames;
    renderer.add_extractor("ocean", [&](const World&, render::RenderWorld& out) {
        const math::vec3 camera = out.views.front().position;
        out.emplace<render::OceanFrame>(
            frames.build(ocean, {.camera_body_fixed = math::dvec3(camera) + math::dvec3(0.0, radius, 0.0),
                                 .camera_render = camera,
                                 .surface = 99}));
    });
    for (int i = 0; i < 2; ++i) {
        propagate_transforms(world);
        renderer.extract(world);
        renderer.render();
    }
    CHECK(probe.stage_calls_ == 2);
    CHECK(probe.had_copy_);
    const std::uint32_t water = render::forward_surface_bit | render::forward_surface_id(99);
    const std::uint32_t w = probe.width_;
    const std::uint32_t h = probe.height_;
    CHECK(probe.at(w / 2, h - 4) == water);       // looking down: the sea
    CHECK(probe.at(w / 2, h / 2 - 20) != water);  // the wall, in front of the sea's horizon
    CHECK((probe.at(w / 2, h / 2 - 20) & render::forward_surface_bit) == 0u);
    CHECK(probe.at(4, 4) == 0xFFFFFFFFu);  // the sky
}

// ---- the visual ocean (docs/specs/visual-ocean/spec.md)
// -------------------------------------------------------------

TEST_CASE(
    "[visual_ocean.AC1] the visual band holds the short waves the "
    "canonical band leaves out, from the same draws") {
    const WaveSettings settings{.seed = 11};
    const Spectrum canonical = draw_spectrum(settings, 2, 10.0, 0.4);
    const auto visual = draw_visual_bands(settings, 2, 10.0, 0.4);
    REQUIRE(!visual[0].waves.empty());
    REQUIRE(!visual[1].waves.empty());
    // No wave of the canonical band is drawn twice.
    for (const Wave& w : visual[0].waves) {
        CHECK((std::abs(w.ix) > canonical_bands[1].radius || std::abs(w.iy) > canonical_bands[1].radius));
    }
    CHECK(visual[1].layout.cascade == 2u);
    // Together less steep than Cox and Munk's total: the rest is the roughness.
    double drawn = 0.0;
    for (const auto& b : canonical.bands) {
        drawn += slope_variance(b);
    }
    for (const auto& b : visual) {
        drawn += slope_variance(b);
    }
    std::printf(
        "visual_ocean.AC1 slope variance drawn %.4f of %.4f (Cox and "
        "Munk, 10 m/s)\n",
        drawn, total_slope_variance(10.0));
    CHECK(slope_variance(visual[1]) > 0.0);
    CHECK(drawn < total_slope_variance(10.0));
    // Calm: nothing.
    const auto calm = draw_visual_bands(settings, 2, 0.0, 0.4);
    CHECK(calm[0].waves.empty());
    CHECK(calm[1].waves.empty());
    CHECK(total_slope_variance(0.0) == 0.0);
}

TEST_CASE(
    "[visual_ocean.AC2] the shore map's distance to the shoreline is "
    "signed and within a texel") {
    const std::uint32_t n = render::ocean_shore_size;
    const double texel = 4.0;
    std::vector<float> ground(std::size_t{n} * n);
    // A straight beach (land from column 100 on), and an island around (40, 200),
    // 12 texels across.
    for (std::uint32_t j = 0; j < n; ++j) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const double x = static_cast<double>(i) - 100.0;
            const double island = 6.0 - std::hypot(static_cast<double>(i) - 40.0, static_cast<double>(j) - 200.0);
            ground[std::size_t{j} * n + i] = static_cast<float>(std::max(x * 0.05, island));
        }
    }
    const std::vector<float> d = render::ocean_shore_distance(ground, texel);
    const auto at = [&](std::uint32_t i, std::uint32_t j) {
        return static_cast<double>(d[std::size_t{j} * n + i]);
    };
    CHECK(at(100, 50) > 0.0);  // land
    CHECK(at(99, 50) < 0.0);   // water
    CHECK(at(130, 50) == doctest::Approx(29.5 * texel).epsilon(0.05));
    CHECK(at(70, 120) == doctest::Approx(-29.5 * texel).epsilon(0.05));
    CHECK(at(40, 200) > 4.0 * texel);  // the island's middle
    CHECK(at(40, 150) < -40.0 * texel);
}

TEST_CASE(
    "[visual_ocean.AC3] the shore map's texels are where the GPU looks "
    "for them") {
    const math::dvec3 center = math::normalize(math::dvec3(0.3, 0.8, -0.5));
    const double radius = 640000.0;
    const double extent = 1024.0;
    const auto directions = render::ocean_shore_directions(center, extent, radius);
    REQUIRE(directions.size() == std::size_t{render::ocean_shore_size} * render::ocean_shore_size);
    math::dvec3 e1, e2;
    render::ocean_shore_axes(center, e1, e2);
    const double texel = extent / render::ocean_shore_size;
    // ocean.slang's shore_ground: uv = ((d - center) R . e) / texel + n / 2 -
    // 1/2.
    for (const auto& [i, j] : {std::pair{0u, 0u}, std::pair{17u, 201u}, std::pair{255u, 128u}}) {
        const math::dvec3 d = directions[std::size_t{j} * render::ocean_shore_size + i];
        const math::dvec3 rel = (d - center) * radius;
        const double half = 0.5 * render::ocean_shore_size - 0.5;
        CHECK(math::dot(rel, e1) / texel + half == doctest::Approx(static_cast<double>(i)).epsilon(1e-3));
        CHECK(math::dot(rel, e2) / texel + half == doctest::Approx(static_cast<double>(j)).epsilon(1e-3));
    }
}

TEST_CASE(
    "[visual_ocean.AC4] water's color from where it is: warm seas clear "
    "and blue, cold ones greener") {
    const render::WaterOptics warm = render::water_optics(28.0f);
    const render::WaterOptics cold = render::water_optics(0.0f);
    // What comes back up in blue against green (R = b_b / (a + b_b), Gordon).
    const auto ratio = [](const render::WaterOptics& o) {
        const auto r = [&](int c) {
            return o.backscatter[c] / (o.absorption[c] + o.backscatter[c]);
        };
        return r(2) / r(1);
    };
    CHECK(ratio(warm) > 2.0f * ratio(cold));
    CHECK(warm.absorption.z < cold.absorption.z);
}

TEST_CASE("[visual_ocean.AC10] whitecaps cover as much of the sea as Monahan's coverage at the wind") {
    // None in a light air, about 1 % at 10 m/s, a tenth in a gale (Monahan and O'Muircheartaigh 1980).
    CHECK(render::ocean_whitecap_coverage(0.0f) == 0.0f);
    CHECK(render::ocean_whitecap_coverage(3.0f) < 2e-4f);
    CHECK(render::ocean_whitecap_coverage(10.0f) == doctest::Approx(0.0099).epsilon(0.02));
    CHECK(render::ocean_whitecap_coverage(20.0f) == doctest::Approx(0.105).epsilon(0.02));
    float last = 0.0f;
    for (float u = 1.0f; u <= 40.0f; u += 1.0f) {
        const float w = render::ocean_whitecap_coverage(u);
        CHECK(w >= last);
        CHECK(w <= 0.25f);
        last = w;
    }
    // The compression a crest must pass, in standard deviations, for that share of the sea to break.
    CHECK(render::ocean_upper_quantile(0.5f) == doctest::Approx(0.0).epsilon(1e-3));
    CHECK(render::ocean_upper_quantile(0.158655f) == doctest::Approx(1.0).epsilon(1e-3));
    CHECK(render::ocean_upper_quantile(0.0227501f) == doctest::Approx(2.0).epsilon(1e-3));
    CHECK(render::ocean_upper_quantile(0.0013499f) == doctest::Approx(3.0).epsilon(1e-3));
}

TEST_CASE(
    "[visual_ocean.AC5] the shore map holds the ground around the "
    "camera, the terrain's own surface") {
    const auto system = std::make_shared<const vs::StarSystem>(slice_system(0.1));
    const vs::RealizedBody& home = *system->home();
    const std::vector<vs::BiomeFile> files{
        {"biomes/seas.planet.json",
         R"({"veach_planet": 1, "id": "test:seas", "extends": "space:temperate", "sea_level": 0.28,
             "when": [{"temperature_k": [0, 1]}]})"}};
    auto catalog = vs::build_biome_catalog(files);
    REQUIRE(catalog.has_value());
    auto terrain = vs::planet_terrain(*system, home, *catalog, {.planet_type = "test:seas"});
    REQUIRE(terrain.has_value());
    const double sea = *vs::sea_level_radius(home, **terrain);
    const math::dvec3 n = at_latlon(-24.19, -33.66);
    vs::ShoreMaps maps;
    render::OceanFrame frame;
    maps.update(**terrain, home, sea, n * (sea + 20.0), nullptr, frame);
    const std::size_t half = render::ocean_shore_size / 2;
    const std::size_t middle = half * render::ocean_shore_size + half;
    for (std::uint32_t level = 0; level < render::ocean_shore_levels; ++level) {
        const render::OceanFrame::Shore& s = frame.shore.at(level);
        REQUIRE(s.ground_m != nullptr);
        CHECK(s.extent_m == vs::ShoreMaps::extents_m.at(level));
        // The texel nearest the center against the voxel density's surface there.
        const math::dvec3 d = render::ocean_shore_directions(s.center, s.extent_m, sea)[middle];
        const double surface = vs::surface_radius(*(*terrain)->density(), d) - sea;
        std::printf("visual_ocean.AC5 level %u: map %.2f m, the density's surface %.2f m\n", level,
                    static_cast<double>((*s.ground_m)[middle]), surface);
        CHECK(std::abs(static_cast<double>((*s.ground_m)[middle]) - surface) < 1.0);
    }
    // Too high for the shore to show: nothing is drawn from it.
    render::OceanFrame high;
    maps.update(**terrain, home, sea, n * (sea + 50000.0), nullptr, high);
    CHECK(high.shore[0].ground_m == nullptr);
}

TEST_CASE("[visual_ocean.AC9] the sea reads the weather's wind 10 m up, canonical") {
    const auto system = std::make_shared<const vs::StarSystem>(slice_system(0.1));
    const vs::RealizedBody& home = *system->home();
    const auto model = vs::WeatherModel::make(system, home.index, vs::closed_form_climate(*system, home));
    const vs::WeatherWind wind(model);
    const math::dvec3 p = at_latlon(-34.08, 43.8) * home.radius;
    for (const std::int64_t tick : {std::int64_t{0}, std::int64_t{60}, std::int64_t{0}, std::int64_t{1} << 30}) {
        const math::dvec3 w = wind.wind_at(p, tick);
        const math::dvec3 expected = model->sample(model->at(tick), p, 10.0).wind_10m;
        CHECK(w.x == expected.x);
        CHECK(w.y == expected.y);
        CHECK(w.z == expected.z);
    }
    // Tangent to the surface: the sea's spectra take it in the face's axes.
    const math::dvec3 w = wind.wind_at(p, 600);
    CHECK(std::abs(math::dot(w, math::normalize(p))) < 1e-6 * (math::length(w) + 1.0));
}
