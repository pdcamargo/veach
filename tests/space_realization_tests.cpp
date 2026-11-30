// The realization layer (docs/specs/first-slice/spec.md, ADR 0049, 0088): stages never see the scale, geometry does.
// The hashes below were committed from macOS arm64; Windows x64 CI checks them (canonical code, ADR 0043).

#include <veach/space/clock.hpp>
#include <veach/space/flight.hpp>
#include <veach/space/gen/address.hpp>
#include <veach/space/realization.hpp>
#include <veach/space/sun.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <format>
#include <ostream>  // doctest prints string_view and string operands (MSVC needs it declared)
#include <string>

namespace vs = veach::space;
namespace sg = ::space::gen;

namespace {

/// The slice's system: seed 42, an F star with eight planets; b1 is an Earth-sized temperate world with a moon.
constexpr std::uint64_t slice_seed = 42;
const std::uint64_t slice_system = sg::parse_system_address("S:1000400100008000")->value;

vs::StarSystem realized(double scale) {
    auto s = vs::realize({.seed = slice_seed, .system = slice_system, .scale = scale});
    REQUIRE_MESSAGE(s.has_value(), (s ? std::string() : s.error().message));
    return std::move(*s);
}

std::string hex(std::uint64_t v) {
    return std::format("0x{:016x}", v);
}

// Regenerate only on purpose: a stage, dmath or the hash changed. INFO lines print the new values. Changed on purpose:
// S1 v2 (its moons) and G0's moon settings (ADR 0115).
constexpr vs::StageHashes expected_stages{.universe = 0x056e6b9402dabe32ULL,
                                          .system = 0xdade998e2e5627a1ULL,
                                          .body_physics = 0x9404ec64b610e50cULL,
                                          .atmosphere = 0x1e6aa9d7627b5e3fULL};

}  // namespace

TEST_CASE("[slice.AC1] the generation stages hash the same at s = 1, 0.1 and 0.01, only the realization changes") {
    const vs::StarSystem s1 = realized(1.0);
    const vs::StarSystem s01 = realized(0.1);
    const vs::StarSystem s001 = realized(0.01);
    INFO("universe " << hex(s1.hashes.universe) << " system " << hex(s1.hashes.system) << " body physics "
                     << hex(s1.hashes.body_physics) << " atmosphere " << hex(s1.hashes.atmosphere));
    CHECK(s1.hashes == expected_stages);
    CHECK(s01.hashes == s1.hashes);
    CHECK(s001.hashes == s1.hashes);
    // The geometry differs by scale, and by exactly the scale rules. Its hashes are canonical too.
    INFO("realized " << hex(s1.realized_hash()) << " " << hex(s01.realized_hash()) << " " << hex(s001.realized_hash()));
    CHECK(s1.realized_hash() == 0x731c0d10c0f2cd10ULL);
    CHECK(s01.realized_hash() == 0x2c26639dd84caf81ULL);
    CHECK(s001.realized_hash() == 0x8228deda973ecd3eULL);
    for (const vs::StarSystem* s : {&s01, &s001}) {
        const double k = s->scale.s_p;
        INFO("s = " << k);
        REQUIRE(s->bodies.size() == s1.bodies.size());
        for (std::size_t i = 0; i < s->bodies.size(); ++i) {
            const vs::RealizedBody& a = s1.bodies[i];
            const vs::RealizedBody& b = s->bodies[i];
            CHECK(b.radius == doctest::Approx(a.radius * k).epsilon(1e-12));
            CHECK(b.surface_gravity == doctest::Approx(a.surface_gravity).epsilon(1e-12));  // physical
            CHECK(b.gm == doctest::Approx(a.gm * k * k).epsilon(1e-12));
            CHECK(b.relief == doctest::Approx(a.relief * std::sqrt(k)).epsilon(1e-12));
            CHECK(b.atmosphere_top == doctest::Approx(a.atmosphere_top * std::sqrt(k)).epsilon(1e-9));
            // Days don't scale; a tidally locked body's day is its orbit, which follows √s.
            const bool locked = b.index != 0 && s->record.bodies.at(b.index - 1).tidally_locked;
            CHECK(s->orbits.node(b.node).spin.period_q ==
                  (locked ? s->orbits.node(b.node).period_q : s1.orbits.node(a.node).spin.period_q));
        }
        // Orbital periods follow √s (to the period_q rounding).
        for (std::size_t n = 1; n < s->orbits.nodes().size(); ++n) {
            const double p = vs::seconds_from_period_q(s->orbits.nodes()[n].period_q);
            const double p1 = vs::seconds_from_period_q(s1.orbits.nodes()[n].period_q);
            CHECK(p == doctest::Approx(p1 * std::sqrt(k)).epsilon(1e-9));
        }
    }
}

TEST_CASE("[slice.AC2] the home planet: rotating, tilted, with an atmosphere from its composition") {
    const vs::StarSystem s = realized(0.01);
    const vs::RealizedBody* home = s.home();
    REQUIRE(home != nullptr);
    CHECK(home->name == "b1");
    CHECK(home->solid);
    CHECK(home->radius == doctest::Approx(63'710.0).epsilon(0.01));
    CHECK(home->surface_gravity == doctest::Approx(9.82).epsilon(0.01));
    const vs::OrbitNode& node = s.orbits.node(home->node);
    CHECK(node.spin.period_q > 0);
    CHECK(node.spin.obliquity * 180.0 / 3.141592653589793 == doctest::Approx(38.6).epsilon(0.01));
    CHECK(home->day == vs::DayCheck::ok);
    // N2/O2 air from the atmosphere stage; 100 km × √s of it at s = 0.01, Earth-like optical depth.
    const sg::AtmosphereComposition& air = s.atmospheres.at(home->index - 1);
    CHECK(air.kind == sg::atmosphere_temperate);
    CHECK(air.gases.at(0).gas == sg::gas_n2);
    REQUIRE(home->atmosphere.has_value());
    CHECK(home->atmosphere_top == doctest::Approx(9'915.0).epsilon(0.01));
    const veach::math::dvec3 tau = vs::vertical_optical_depth(*home->atmosphere);
    CHECK(tau.z > tau.x);  // bluer: Rayleigh scattering from the composition
    // Its moon has no air and a surface.
    bool moon = false;
    for (const vs::RealizedBody& b : s.bodies) {
        if (b.parent == home->index) {
            moon = true;
            CHECK(b.solid);
        }
    }
    CHECK(moon);
}

TEST_CASE("[slice.AC3] local solar time is noon under the sun and moves with the planet's spin") {
    const vs::StarSystem s = realized(0.01);
    const vs::RealizedBody& home = *s.home();
    const std::int32_t star = s.bodies.front().node;
    const std::int64_t tick = 123'456;
    const vs::SubsolarPoint sub = vs::subsolar_point(s.orbits, home.node, star, tick);
    const vs::SunSample noon = vs::sun_local(s.orbits, home.node, star, sub.latitude, sub.longitude, tick);
    CHECK(noon.local_solar_time == doctest::Approx(12.0).epsilon(1e-6));
    CHECK(noon.elevation * 180.0 / 3.141592653589793 == doctest::Approx(90.0).epsilon(1e-3));
    // A quarter of a sidereal day later the same place is a quarter of a sidereal day further on the 24-hour solar
    // clock: a little under six hours, since the solar day 1 / (1/P_sid - 1/P_orbit) is the longer one.
    const double sidereal = vs::seconds_from_period_q(s.orbits.node(home.node).spin.period_q);
    const double year = vs::seconds_from_period_q(s.orbits.node(home.node).period_q);
    const double solar = 1.0 / (1.0 / sidereal - 1.0 / year);
    const auto later = tick + static_cast<std::int64_t>(sidereal * 60.0 / 4.0);
    const vs::SunSample evening = vs::sun_local(s.orbits, home.node, star, sub.latitude, sub.longitude, later);
    // (to 0.5 %: the orbit is eccentric, so the sun's motion differs from the mean)
    CHECK(evening.local_solar_time == doctest::Approx(12.0 + 6.0 * sidereal / solar).epsilon(5e-3));
    CHECK(evening.local_solar_time < 18.0);
}

TEST_CASE("[slice.AC4] the governor and the handoff bands are the same in meters at every scale") {
    const vs::Governor g;
    CHECK(g.cap(10.0) == 100.0);
    CHECK(g.cap(10'000.0) == 2'000.0);
    for (const double k : {0.01, 1.0}) {
        const vs::StarSystem s = realized(k);
        const vs::HandoffBands b = vs::HandoffBands::of(*s.home(), s.scale.s_a);
        CHECK(b.body_fixed_below == s.home()->atmosphere_top);
        CHECK(b.inertial_above == doctest::Approx(1.1 * b.body_fixed_below));
        CHECK(b.surface_below == 500.0);
        CHECK(b.surface_above == 750.0);
        using vs::FlightFrame, vs::FlightScene, vs::Handoff;
        CHECK(vs::decide_handoff(b, FlightFrame::inertial, FlightScene::free_flight, b.body_fixed_below * 0.99, 1e5) ==
              Handoff::to_body_fixed);
        CHECK(vs::decide_handoff(b, FlightFrame::body_fixed, FlightScene::free_flight, b.body_fixed_below * 1.05,
                                 1e5) == Handoff::none);  // hysteresis
        CHECK(vs::decide_handoff(b, FlightFrame::body_fixed, FlightScene::free_flight, 900.0, 499.0) ==
              Handoff::to_surface);
        CHECK(vs::decide_handoff(b, FlightFrame::body_fixed, FlightScene::surface, 900.0, 600.0) == Handoff::none);
        CHECK(vs::decide_handoff(b, FlightFrame::body_fixed, FlightScene::surface, 1200.0, 751.0) ==
              Handoff::to_free_flight);
    }
    // The heading is transported, never derived from north: over the pole it stays continuous.
    const double a0 = 3.141592653589793 * 0.25;
    vs::Heading h{.up = {0.0, std::sin(a0), std::cos(a0)}, .forward = {0.0, std::cos(a0), -std::sin(a0)}};
    for (int i = 0; i <= 200; ++i) {
        const double a = 3.141592653589793 * (0.25 + 0.5 * i / 200.0);  // across +Y, the pole
        const veach::math::dvec3 up{0.0, std::sin(a), std::cos(a)};
        const vs::Heading next = vs::transport(h, up, 1.0, 0.0);
        CHECK(veach::math::dot(next.forward, h.forward) > 0.999);
        h = next;
    }
    // Settings out of range are refused with the fix.
    auto bad = vs::realize({.seed = 1, .system = slice_system, .scale = 2.0});
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().code == veach::ErrorCode::universe_settings_invalid);
    auto low = vs::realize({.seed = 1, .system = slice_system, .scale = 0.1, .orbit_scale = 0.05});
    REQUIRE_FALSE(low.has_value());
    CHECK(low.error().code == veach::ErrorCode::universe_settings_invalid);
}

TEST_CASE("[moons.AC1] patched conics: the moon's sphere of influence takes the craft, past it the planet does") {
    for (const double scale : {0.1, 1.0}) {
        INFO("s = " << scale);
        const vs::StarSystem s = realized(scale);
        const vs::RealizedBody& home = *s.home();
        const vs::RealizedBody* moon = nullptr;
        for (const vs::RealizedBody& b : s.bodies) {
            if (b.parent == home.index && b.index != home.index && b.solid &&
                (moon == nullptr || b.radius > moon->radius)) {
                moon = &b;
            }
        }
        REQUIRE(moon != nullptr);
        CHECK(moon->sphere_of_influence > 4.0 * moon->radius);
        const std::uint32_t reachable[] = {home.index, moon->index};
        const std::int64_t tick = 123'456;
        const veach::math::dvec3 home_at = s.orbits.evaluate(home.node, tick).position;
        const veach::math::dvec3 moon_at = s.orbits.evaluate(moon->node, tick).position - home_at;  // from home
        const veach::math::dvec3 out = moon_at / std::sqrt(veach::math::dot(moon_at, moon_at));
        // Near home: home. Inside the moon's sphere: the moon. Without the moon among the reachable bodies: home.
        CHECK(vs::sphere_of_influence_body(s, home.index, out * (2.0 * home.radius), tick, reachable) == home.index);
        const veach::math::dvec3 inside = moon_at - out * (0.9 * moon->sphere_of_influence);
        CHECK(vs::sphere_of_influence_body(s, home.index, inside, tick, reachable) == moon->index);
        const std::uint32_t only_home[] = {home.index};
        CHECK(vs::sphere_of_influence_body(s, home.index, inside, tick, only_home) == home.index);
        // From the moon (offsets from its center): inside its sphere, and within the 5 % margin past it, the moon
        // keeps the craft; beyond that home takes it.
        const double soi = moon->sphere_of_influence;
        CHECK(vs::sphere_of_influence_body(s, moon->index, -out * (0.9 * soi), tick, reachable) == moon->index);
        CHECK(vs::sphere_of_influence_body(s, moon->index, -out * (1.04 * soi), tick, reachable) == moon->index);
        CHECK(vs::sphere_of_influence_body(s, moon->index, -out * (1.06 * soi), tick, reachable) == home.index);
    }
}

TEST_CASE("[moons.AC2] the travel drive: an exponential approach within the cap and the braking, around a body") {
    using veach::math::dvec3;
    const auto length = [](const dvec3& v) {
        return std::sqrt(veach::math::dot(v, v));
    };
    const double radius = 1.0e6;
    const double clear = 10'000.0;
    // Straight at a clear aim: distance / tau, at most the cap.
    const dvec3 from{0.0, 2.0e6, 0.0};
    const dvec3 aim{0.0, 3.0e6, 0.0};
    CHECK(length(vs::travel_velocity(from, aim, 1e9, 2.5, radius, clear)) == doctest::Approx(1.0e6 / 2.5));
    CHECK(length(vs::travel_velocity(from, aim, 1000.0, 2.5, radius, clear)) == doctest::Approx(1000.0));
    // With thrusters that brake at 20 m/s² behind a 0.5 s lag: no faster than they can stop.
    const dvec3 v = vs::travel_velocity(from, from + dvec3(0.0, 0.0, 5000.0), 1e9, 2.5, radius, clear, 20.0, 0.5);
    CHECK(length(v) == doctest::Approx(std::sqrt(2.0 * 20.0 * 5000.0) - 10.0));
    CHECK(v.z > 0.0);
    // An aim on the far side: around, never through the body, climbing to 1.5 x the clearance.
    const dvec3 low{0.0, 1.1 * radius, 0.0};
    const dvec3 far{1.0, -1.2 * radius, 0.0};
    const dvec3 around = vs::travel_velocity(low, far, 1e9, 2.5, radius, clear);
    CHECK(around.y > 0.0);                             // climbing
    CHECK(std::abs(around.x) > 0.1 * length(around));  // and along the great circle
    // High above the clearance it never sinks while going around.
    CHECK(vs::travel_velocity(dvec3(0.0, 4.0 * radius, 0.0), far, 1e9, 2.5, radius, clear).y >= 0.0);
    // A site's aim 2 km up, under the clearance: straight down onto it from above, around from its far side.
    const dvec3 site{0.0, radius + 2000.0, 0.0};
    const dvec3 down = vs::travel_velocity(dvec3(500.0, radius + 30'000.0, 0.0), site, 1e9, 2.5, radius, clear);
    CHECK(down.y < 0.0);
    const dvec3 behind{0.0, -1.5 * radius, 0.0};
    const dvec3 way = vs::travel_velocity(behind, site, 1e9, 2.5, radius, clear);
    CHECK(veach::math::dot(way, behind) >= 0.0);  // never toward the center
    CHECK(std::abs(way.x) > 0.5 * length(way));   // but around
    // At the aim: nothing.
    CHECK(length(vs::travel_velocity(aim, aim, 1e9, 2.5, radius, clear)) == 0.0);
}
