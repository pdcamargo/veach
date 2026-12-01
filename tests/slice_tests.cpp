// The first slice (docs/specs/first-slice/spec.md, VCH-115 closing VCH-091), end to end through the engine: the real
// slice project and its startup script at s = 0.01 and s = 1, flown from orbit to the ground, landed, left on foot
// and dug into, with every control a gamepad event recorded by --record and replayed by --replay on the null RHI.
// The hashes were committed from macOS arm64; Windows x64 CI checks them.

#include "slice.hpp"
#include "support/test_support.hpp"

#include <veach/platform/platform.hpp>
#include <veach/render/text.hpp>
#include <veach/runtime/loading.hpp>
#include <veach/runtime/replay.hpp>
#include <veach/runtime/scatter.hpp>
#include <veach/runtime/terrain.hpp>
#include <veach/space/flight.hpp>
#include <veach/space/realization.hpp>
#include <veach/space/ship_module.hpp>
#include <veach/space/sun.hpp>
#include <veach/space/universe.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <ostream>  // doctest prints string_view and string operands (MSVC needs it declared)
#include <string>
#include <vector>

using namespace veach;

namespace {

struct Expected {
    double scale;
    const char* script;
    std::uint64_t landing;  ///< [slice.AC5]: 2 s after touchdown
    std::uint64_t dig;      ///< [slice.AC6]: standing in the dug hole
};

// Regenerate only on purpose: a different value means the realization, the flight model, Jolt, the terrain or the
// scene changed. The INFO lines of a failing run print the new values. Changed on purpose: VCH-158 (the slice
// planet's terrain comes from its biomes), VCH-160 (its landforms and caves; the autopilot also lands at rest on
// uneven ground), VCH-154 (the craft feels the canonical wind's drag), VCH-160 phase 3 (canyon systems and
// mountain chains), VCH-176 (home has seas; the site is on land), VCH-175 (erosion regions: the weather and the ocean
// mask read the eroded heights), VCH-185 (the canyon region moved inland: the weather and the ocean mask again),
// VCH-193 (the flight assist's landing limit near the ground changes the autopilot's descent), VCH-199 (rocks and
// trees along the descent get colliders in the surface scene, ADR 0128; with VEACH_SLICE_SCATTER_COLLISION=0 the run
// gives VCH-193's values, so the new controls changed no bits), VCH-218 (the scatter's footing moved and dropped
// trees and rocks, and the rocks collide as their meshes, ADR 0141), VCH-185 (canyon walls in joint blocks and the
// region's cliffs, ADR 0142: the weather and the ocean mask read the new ground), VCH-207 (the craft is the generated
// industrial shuttle: its mass, hull collider, per-axis authority and slope-settling; the autopilot brakes by its
// lift; the state hash includes its record), VCH-155 (the coast kept one line, the river country's region, nothing
// scattered on the banks, ADR 0151), VCH-235 (caves that follow the ground, ADR 0152).
constexpr Expected expected[] = {
    {0.01, "scripts/slice_s0.01.luau", 0x94d615fd042db487ULL, 0xefb2b99058d8fe4dULL},
    {1.0, "scripts/slice_s1.luau", 0xf96ee52ca93362ebULL, 0x478c03c8be3f3a2dULL},
};

std::string hex(std::uint64_t v) {
    return std::format("0x{:016x}", v);
}

std::uint64_t join(std::int64_t hi, std::int64_t lo) {
    return (static_cast<std::uint64_t>(hi) << 32) | static_cast<std::uint64_t>(lo);
}

/// The slice app's own modules on its own project and script, headless on the null RHI. These tests fly the heading
/// assist (Slice::flight = "assist": Q/E yaw, always level) unless `steer` (the player's default, FlightSteer).
struct SliceRun {
    SliceRun(const char* script, const std::vector<std::string>& extra, bool steer = false) {
        std::vector<std::string> args{"--project", std::string(VEACH_SOURCE_DIR) + "/apps/slice", "--headless",
                                      "--script", script};
        args.insert(args.end(), extra.begin(), extra.end());
        const std::vector<std::string_view> views(args.begin(), args.end());
        auto config = resolve_config({.name = "t", .default_project = {}}, views);
        REQUIRE(config.has_value());
        config->log_to_console = false;
        engine = std::make_unique<Engine>(std::move(*config));
        slice::import_modules(*engine);
        REQUIRE(engine->init().has_value());
        REQUIRE(engine->start().has_value());
        World& world = engine->world();
        Entity e = world.lookup("slice");
        if (!e.is_valid()) {
            e = world.entity("slice");
        }
        slice::Slice options = e.has<slice::Slice>() ? e.get<slice::Slice>() : slice::Slice{};
        options.flight = steer ? "steer" : "assist";
        e.set(options);
    }
    [[nodiscard]] const slice::SliceReadout* readout() const {
        return engine->world().lookup("slice").try_get<slice::SliceReadout>();
    }
    /// The controls as the gamepad would send them: sticks and triggers (through the dead zones), buttons on change.
    void inject(const slice::Controls& c) {
        Platform& platform = engine->services().get<Platform>();
        const auto raw = slice::raw_axes(c);
        for (std::size_t i = 0; i < raw.size(); ++i) {
            platform.inject(
                {.type = PlatformEvent::Type::axis_moved, .axis = slice::axis_actions.at(i).axis, .value = raw.at(i)});
        }
        const auto button = [&](bool down, bool& was, Key key) {
            if (down != was) {
                platform.inject(
                    {.type = down ? PlatformEvent::Type::key_down : PlatformEvent::Type::key_up, .key = key});
                was = down;
            }
        };
        button(c.exit, exit_down, slice::exit_action.pad);
        button(c.dig, dig_down, slice::dig_action.pad);
        button(c.boost, boost_down, slice::boost_action.key);
        button(c.orbit, orbit_down, slice::orbit_action.key);
        button(c.warp_up, warp_up_down, slice::warp_up_action.key);
        button(c.warp_down, warp_down_down, slice::warp_down_action.key);
        button(c.jump, jump_down, slice::jump_action.pad);
        button(c.pitch > 0, pitch_up_down, slice::pitch_up_action.key);
        button(c.pitch < 0, pitch_down_down, slice::pitch_down_action.key);
        button(c.travel, travel_down, slice::travel_action.pad);
    }
    test::LogCapture logs;
    std::unique_ptr<Engine> engine;
    bool exit_down = false, dig_down = false, boost_down = false, orbit_down = false, warp_up_down = false,
         warp_down_down = false, jump_down = false, pitch_up_down = false, pitch_down_down = false, travel_down = false;
};

void fly_record_replay(const Expected& e) {
    INFO("s = " << e.scale);
    const test::TempProject out("slice-replay");
    const std::string recording = (out.path() / "slice.vreplay").string();
    std::uint64_t landing = 0, dig = 0;
    std::int64_t frames = 0;
    slice::Autopilot pilot;
    {
        SliceRun run(e.script, {"--record", recording, "--frames", "40000"});
        slice::Controls c;  // the first step runs before there is a readout
        bool landed_shown = false, cruise = false, assisted = false, surface = false;
        double min_depth = 0.0, landed_altitude = 0.0;
        while (pilot.phase() != slice::Autopilot::Phase::done) {
            run.inject(c);
            REQUIRE_MESSAGE(run.engine->frame(), "stopped in "
                                                     << slice::Autopilot::name(pilot.phase()) << " at "
                                                     << (run.readout() ? run.readout()->latitude : 0.0) << ", "
                                                     << (run.readout() ? run.readout()->longitude : 0.0) << " height "
                                                     << (run.readout() ? run.readout()->height : 0.0) << " speed "
                                                     << (run.readout() ? run.readout()->speed : 0.0));
            const slice::SliceReadout* r = run.readout();
            REQUIRE(r != nullptr);
            cruise = cruise || r->mode == "cruise";
            assisted = assisted || (r->mode == "assisted" && r->frame == "body_fixed");
            surface = surface || r->scene == "surface";
            landed_shown = landed_shown || r->landed;
            if (r->landed && landed_altitude == 0.0) {
                landed_altitude = r->altitude;
            }
            min_depth = std::max(min_depth, r->depth);
            c = pilot.next(*r);
            ++frames;
        }
        const slice::SliceReadout& r = *run.readout();
        landing = join(r.landing_hi, r.landing_lo);
        dig = join(r.hash_hi, r.hash_lo);
        // [slice.AC5] Down from orbit through the cruise drive, the atmosphere-top handoff and the surface scene,
        // hovering at 50 m and landing softly near the site, with no loading screen: every frame ran one step.
        CHECK(cruise);
        CHECK(assisted);
        CHECK(surface);
        CHECK(landed_shown);
        CHECK(pilot.hover_min > 45.0);
        CHECK(pilot.hover_max < 55.0);
        CHECK(pilot.touchdown_speed < 1.5);
        CHECK(pilot.landing_offset < 10.0);
        // [seas.AC5] The site is on land: home has seas over about half its surface (ADR 0115).
        const auto& u = run.engine->services().get<veach::space::UniverseWorld>();
        const auto planet = u.planet(u.home().index);
        REQUIRE(planet != nullptr);
        REQUIRE(planet->sea_level_m().has_value());
        CHECK(u.ocean(u.home().index) != nullptr);
        INFO("landed " << landed_altitude << " m above the radius, sea level " << *planet->sea_level_m() << " m");
        CHECK(landed_altitude > *planet->sea_level_m() + 5.0);
        CHECK(r.step == frames);
        // [slice.AC6] Out of the craft, three digs, standing in the hole: the colliders were swapped under the pilot.
        CHECK(r.mode == "on_foot");
        CHECK(r.digs == 3);
        CHECK(min_depth > 2.0);
        CHECK(r.depth > 2.0);
        // [slice.AC3] The readout's local solar time is a real clock time where the pilot stands.
        CHECK(r.local_solar_time >= 0.0);
        CHECK(r.local_solar_time < 24.0);
        run.engine->shutdown();
        CHECK_MESSAGE(run.logs.errors().empty(), run.logs.errors());
    }
    auto log = read_replay(recording);
    REQUIRE(log.has_value());
    CHECK(log->frames.size() == static_cast<std::size_t>(frames));
    {
        SliceRun replay(e.script, {"--replay", recording});
        for (std::int64_t i = 0; i < frames; ++i) {
            static_cast<void>(replay.engine->frame());
        }
        const slice::SliceReadout* r = replay.readout();
        REQUIRE(r != nullptr);
        CHECK(join(r->landing_hi, r->landing_lo) == landing);
        CHECK(join(r->hash_hi, r->hash_lo) == dig);
        replay.engine->shutdown();
        CHECK_FALSE(replay.logs.contains("replay.diverged"));
        CHECK_MESSAGE(replay.logs.errors().empty(), replay.logs.errors());
    }
    INFO("landing hash " << hex(landing) << ", dig hash " << hex(dig));
    CHECK(landing == e.landing);
    CHECK(dig == e.dig);
}

}  // namespace

TEST_CASE("[slice.AC5] [slice.AC6] the slice at s = 0.01: orbit to a dug hole, recorded and replayed" *
          doctest::test_suite("slow")) {
    fly_record_replay(expected[0]);
}

TEST_CASE("[slice.AC5] [slice.AC6] the slice at s = 1: orbit to a dug hole, recorded and replayed" *
          doctest::test_suite("slow")) {
    fly_record_replay(expected[1]);
}

namespace {

// [moons.AC3] [moons.AC4] Regenerate only on purpose, as `expected` above; the INFO lines of a failing run print them.
// Changed on purpose: the slice flies the generated shuttle (VCH-207).
constexpr Expected moon_expected[] = {
    {0.1, "scripts/slice_orbit.luau", 0x69327d80874feb50ULL, 0xbbafb0294c32dca3ULL},
    {1.0, "scripts/slice_s1.luau", 0xb84a880200900376ULL, 0x65454caf6f890c6fULL},
};

/// From home's orbit to the moon's (the travel drive through its sphere of influence, the orbit drive, a coast), down
/// to its site, out of the craft and into a dug hole, recorded and replayed (docs/specs/moons/spec.md).
void moon_record_replay(const Expected& e) {
    INFO("s = " << e.scale);
    const test::TempProject out("slice-moon-replay");
    const std::string recording = (out.path() / "moon.vreplay").string();
    std::uint64_t landing = 0, dig = 0;
    std::int64_t frames = 0;
    slice::Autopilot pilot(slice::Autopilot::Route::moon);
    {
        SliceRun run(e.script, {"--record", recording, "--frames", "60000"});
        const auto& u = run.engine->services().get<veach::space::UniverseWorld>();
        const veach::space::RealizedBody& home = u.home();
        slice::Controls c;
        bool travelled = false, moon_orbit = false;
        double landed_gravity = 0.0;
        while (pilot.phase() != slice::Autopilot::Phase::done) {
            run.inject(c);
            REQUIRE_MESSAGE(run.engine->frame(), "stopped in " << slice::Autopilot::name(pilot.phase()) << " over "
                                                               << (run.readout() ? run.readout()->body : "") << " at "
                                                               << (run.readout() ? run.readout()->altitude : 0.0));
            const slice::SliceReadout* r = run.readout();
            REQUIRE(r != nullptr);
            travelled = travelled || (r->body == home.name && r->mode == "cruise" && r->altitude > 5.0 * r->top);
            moon_orbit = moon_orbit || (r->body != home.name && r->mode == "orbit");
            if (r->landed && landed_gravity == 0.0) {
                landed_gravity = r->gravity;
            }
            c = pilot.next(*r);
            ++frames;
        }
        const slice::SliceReadout& r = *run.readout();
        landing = join(r.landing_hi, r.landing_lo);
        dig = join(r.hash_hi, r.hash_lo);
        // Out of home's orbit on the travel drive, into the moon's sphere of influence and around it in a bound
        // orbit over its ground, coasting.
        CHECK(travelled);
        CHECK(moon_orbit);
        REQUIRE_FALSE(pilot.destination.empty());
        const veach::space::RealizedBody* moon = u.system().find(pilot.destination);
        REQUIRE(moon != nullptr);
        CHECK(moon->parent == home.index);
        CHECK(pilot.moon_periapsis > 0.0);
        CHECK(pilot.moon_apoapsis >= pilot.moon_periapsis);
        // Down on the moon near its site, softly; gravity, the clock and the readout are the moon's.
        CHECK(r.body == moon->name);
        CHECK(pilot.touchdown_speed < 1.5);
        CHECK(pilot.landing_offset < 10.0);
        CHECK(landed_gravity == doctest::Approx(moon->surface_gravity).epsilon(0.02));
        CHECK(r.gravity == doctest::Approx(moon->surface_gravity).epsilon(0.02));
        CHECK(r.target == home.name);  // travel from here goes home
        const veach::math::dvec3 at{r.px, r.py, r.pz};
        const auto sun = u.local_sun(moon->index, at, u.tick());
        CHECK(r.local_solar_time == doctest::Approx(sun.local_solar_time).epsilon(1e-6));
        CHECK(r.weather == "vacuum");
        CHECK(r.air_density == 0.0);
        // Out, three digs, standing in the hole.
        CHECK(r.mode == "on_foot");
        CHECK(r.digs == 3);
        CHECK(r.depth > 2.0);
        CHECK(r.step == frames);
        run.engine->shutdown();
        CHECK_MESSAGE(run.logs.errors().empty(), run.logs.errors());
    }
    {
        SliceRun replay(e.script, {"--replay", recording});
        for (std::int64_t i = 0; i < frames; ++i) {
            static_cast<void>(replay.engine->frame());
        }
        const slice::SliceReadout* r = replay.readout();
        REQUIRE(r != nullptr);
        CHECK(join(r->landing_hi, r->landing_lo) == landing);
        CHECK(join(r->hash_hi, r->hash_lo) == dig);
        replay.engine->shutdown();
        CHECK_FALSE(replay.logs.contains("replay.diverged"));
        CHECK_MESSAGE(replay.logs.errors().empty(), replay.logs.errors());
    }
    INFO("moon landing hash " << hex(landing) << ", dig hash " << hex(dig) << " after " << frames << " frames");
    CHECK(landing == e.landing);
    CHECK(dig == e.dig);
}

}  // namespace

TEST_CASE("[moons.AC5] the moon bookmark starts landed on the largest moon, in daylight with home in its sky") {
    SliceRun run("scripts/slice_moon.luau", {"--frames", "2000"});
    const auto& u = run.engine->services().get<veach::space::UniverseWorld>();
    const veach::space::StarSystem& sys = u.system();
    const veach::space::RealizedBody& home = u.home();
    const veach::space::RealizedBody* moon = nullptr;
    for (const veach::space::RealizedBody& b : sys.bodies) {
        if (b.parent == home.index && b.index != home.index && u.terrain(b.index) != nullptr &&
            (moon == nullptr || b.radius > moon->radius)) {
            moon = &b;
        }
    }
    REQUIRE(moon != nullptr);
    const slice::SliceReadout* r = nullptr;
    for (int i = 0; i < 400 && (r == nullptr || !r->landed); ++i) {
        REQUIRE(run.engine->frame());
        r = run.readout();
    }
    REQUIRE(r != nullptr);
    CHECK(r->landed);
    CHECK(r->body == moon->name);
    CHECK(r->gravity == doctest::Approx(moon->surface_gravity).epsilon(0.02));
    CHECK(r->sun_elevation > 10.0);
    CHECK(r->weather == "vacuum");
    CHECK(r->target == home.name);
    // Home is up in the moon's sky over the site.
    const veach::math::dvec3 at{r->px, r->py, r->pz};
    const veach::math::dvec3 to_home =
        sys.orbits.evaluate(home.node, u.tick()).position - sys.orbits.evaluate(moon->node, u.tick()).position;
    const veach::math::dvec3 up = at / std::sqrt(veach::math::dot(at, at));
    const veach::math::dvec3 home_dir =
        u.orientation(moon->index, u.tick()).to_body(to_home / std::sqrt(veach::math::dot(to_home, to_home)));
    CHECK(veach::math::dot(up, home_dir) > std::sin(15.0 * 3.141592653589793 / 180.0));
    // The scatter's loading check settles on the moon: its biomes scatter nothing tall, so no far canopy is waited for
    // (a window's loading screen held until its timeout before). The camera views as on a GPU (the null RHI adds no
    // TerrainViewer), and the headless scatter waits for its jobs each frame.
    std::vector<veach::Entity> cameras;
    run.engine->world().each([&](veach::Entity e, const veach::Camera&) { cameras.push_back(e); });
    REQUIRE(cameras.size() == 1);
    cameras.front().add<veach::TerrainViewer>();
    const veach::LoadingChecks& checks = run.engine->services().get<veach::LoadingChecks>();
    const auto scatter = std::ranges::find_if(checks.entries(), [](const auto& c) { return c.name == "scatter"; });
    REQUIRE(scatter != checks.entries().end());
    veach::LoadingProgress p;
    for (int i = 0; i < 600; ++i) {
        REQUIRE(run.engine->frame());
        p = scatter->check(run.engine->world());
        if (p.ready) {
            break;
        }
    }
    INFO("scatter: " << p.detail);
    CHECK(p.ready);
    run.engine->shutdown();
    CHECK_MESSAGE(run.logs.errors().empty(), run.logs.errors());
}

TEST_CASE("[moons.AC3] the slice at s = 0.1: home orbit to the moon's, landed and dug, recorded and replayed" *
          doctest::test_suite("slow")) {
    moon_record_replay(moon_expected[0]);
}

TEST_CASE("[moons.AC4] the slice at s = 1: home orbit to the moon's, landed and dug, recorded and replayed" *
          doctest::test_suite("slow")) {
    moon_record_replay(moon_expected[1]);
}

namespace {

/// What a route measured (VCH-207): each axis's acceleration against the ship's stats, the climb and the landing.
struct Route {
    std::array<double, 6> measured{};  ///< right, left, up, down, forward, back (m/s²), the assist saturated
    std::array<double, 6> stats{};     ///< ShipStats' thrust over mass on the same axes
    double climb_s = 0.0;              ///< from a hover at 30 m to 2.5 times the atmosphere top
    double touchdown = 0.0;            ///< m/s down at the ground
};

/// A player at the keyboard (whole-key controls only): from the ground to orbit and back, then out of the craft and
/// back in, and up again (docs/guides/playing-the-slice.md). With a ship, the hover first pushes along each axis.
Route ground_orbit_ground(const char* script, slice::Slice options = {}) {
    SliceRun run(script, {"--frames", "400000"});
    options.start = "ground";
    options.flight = "assist";
    run.engine->world().entity("slice").set(options);
    Route route;
    constexpr std::int32_t one = veach::axis_one;
    std::int64_t frames = 0;
    slice::SliceReadout r;
    const auto step = [&](const slice::Controls& c) {
        run.inject(c);
        REQUIRE(run.engine->frame());
        ++frames;
        REQUIRE(run.readout() != nullptr);
        r = *run.readout();
    };
    const auto until = [&](const slice::Controls& c, const auto& done, int max, const char* what) {
        for (int i = 0; i < max; ++i) {
            step(c);
            if (done(r)) {
                return;
            }
        }
        FAIL(std::string(what) << " not reached in " << max << " frames: mode " << r.mode << ", altitude " << r.altitude
                               << " m, height " << r.height << " m, speed " << r.speed << " m/s at " << r.latitude
                               << ", " << r.longitude << "; errors: " << run.logs.errors());
    };
    const auto press = [&](slice::Controls c, bool slice::Controls::* button) {
        c.*button = true;
        step(c);
        c.*button = false;
        step(c);
    };
    const slice::Controls idle;

    // On the ground at the start: landed, engine off (it drops half a meter and settles first).
    for (int i = 0; i < 120; ++i) {
        step(idle);
    }
    until(idle, [](const slice::SliceReadout& s) { return s.landed; }, 600, "landed at the start");
    CHECK(r.mode == "landed");
    const double top = r.top;

    // [slice.AC11] The readout and the hints are ScreenText blocks; F1 swaps the hint for the full controls list.
    const auto text = [&](const char* name) {
        return run.engine->world().lookup(name).get<veach::ScreenText>();
    };
    CHECK(text("hud").visible);
    CHECK(text("hud").text.find("landed") != std::string::npos);
    CHECK(text("hud_hint").visible);
    CHECK_FALSE(text("hud_help").visible);
    const auto key = [&](veach::Key k) {
        Platform& platform = run.engine->services().get<Platform>();
        platform.inject({.type = PlatformEvent::Type::key_down, .key = k});
        step(idle);
        platform.inject({.type = PlatformEvent::Type::key_up, .key = k});
        step(idle);
    };
    key(slice::help_action.key);
    CHECK(text("hud_help").visible);
    CHECK(text("hud_help").text.find("Orbit drive") != std::string::npos);
    CHECK_FALSE(text("hud_hint").visible);
    key(slice::help_action.key);
    CHECK_FALSE(text("hud_help").visible);

    // [slice.AC10] Time warp on the ground: four rungs up is 10,000 ticks a step; the engine holds it at 1.
    for (int i = 0; i < 4; ++i) {
        press(idle, &slice::Controls::warp_up);
    }
    std::int64_t tick = r.tick;
    step(idle);
    INFO("warp " << r.warp << " of " << r.warp_requested << " held by '" << r.warp_limited_by << "', mode " << r.mode
                 << " in " << r.scene << ", speed " << r.speed << " m/s, height " << r.height << " m");
    CHECK(r.warp == 10'000);
    CHECK(r.tick - tick == 10'000);
    slice::Controls hover;
    hover.engine = one;
    step(hover);
    step(hover);
    CHECK(r.warp == 1);
    CHECK(r.warp_requested == 10'000);
    CHECK(r.warp_limited_by == "flying");
    for (int i = 0; i < 4; ++i) {
        press(hover, &slice::Controls::warp_down);
    }
    CHECK(r.warp_requested == 1);

    // [ships.AC11] Up to a hover at 30 m, then full stick along each axis in turn: once the assist saturates, the
    // craft accelerates at its thrusters' thrust over its mass on that axis (gravity added back on the vertical).
    World& world = run.engine->world();
    Entity craft, ship;
    world.each([&](Entity e, const veach::space::FlightAssist&) { craft = e; });
    world.each([&](Entity e, const veach::space::ShipStats&) { ship = e; });
    REQUIRE(craft.is_valid());
    if (ship.is_valid()) {
        const veach::space::ShipStats& st = ship.get<veach::space::ShipStats>();
        route.stats = {st.accel_right, st.accel_left, st.accel_up, st.accel_down, st.accel_forward, st.accel_back};
        const veach::space::FlightAssist& fa = craft.get<veach::space::FlightAssist>();
        CHECK(fa.accel_up == st.accel_up);  // FlightAssist's authority is the stats'
        CHECK(fa.max_acceleration == st.max_acceleration);
        slice::Controls rise = hover;
        rise.lift = one;
        until(rise, [](const slice::SliceReadout& s) { return s.height > 30.0; }, 60 * 30, "the rise to 30 m");
        const auto settle = [&] {
            until(hover, [](const slice::SliceReadout& s) { return s.speed < 0.2; }, 60 * 40, "a still hover");
        };
        const auto& home = run.engine->services().get<veach::space::UniverseWorld>().home();
        const auto g_up = [&] {
            const math::dvec3 p{r.px, r.py, r.pz};
            return -math::dot(veach::space::gravity(home, p), math::normalize(p));
        };
        const auto push = [&](std::size_t axis, double slice::SliceReadout::* along, double sign,
                              std::int32_t slice::Controls::* stick) {
            settle();
            slice::Controls c = hover;
            c.*stick = static_cast<std::int32_t>(sign) * one;
            for (int i = 0; i < 4; ++i) {
                step(c);
            }
            const double v0 = r.*along;
            for (int i = 0; i < 30; ++i) {
                step(c);
            }
            double a = sign * (r.*along - v0) / 0.5;
            if (along == &slice::SliceReadout::v_up) {
                a += sign * g_up();  // gravity pulls down: the thrust up is that much more, down that much less
            }
            route.measured[axis] = a;
            MESSAGE("axis " << axis << ": " << a << " m/s2 measured, " << route.stats[axis] << " in ShipStats");
            CHECK(std::abs(a - route.stats[axis]) < 0.01 * route.stats[axis]);
            settle();
        };
        push(0, &slice::SliceReadout::v_right, 1.0, &slice::Controls::right);
        push(1, &slice::SliceReadout::v_right, -1.0, &slice::Controls::right);
        push(2, &slice::SliceReadout::v_up, 1.0, &slice::Controls::lift);
        push(3, &slice::SliceReadout::v_up, -1.0, &slice::Controls::lift);
        push(4, &slice::SliceReadout::v_forward, 1.0, &slice::Controls::forward);
        push(5, &slice::SliceReadout::v_forward, -1.0, &slice::Controls::forward);
        until(rise, [](const slice::SliceReadout& s) { return s.height > 30.0; }, 60 * 30, "back to 30 m");
        settle();
    }

    // [slice.AC8] Up with the boost, out of the atmosphere, into a circular orbit.
    slice::Controls climb;
    climb.engine = one;
    climb.lift = one;
    climb.boost = true;
    const std::int64_t climb_start = frames;
    bool cruise = false;
    until(
        climb,
        [&](const slice::SliceReadout& s) {
            cruise = cruise || s.mode == "cruise";
            return s.altitude > 2.5 * top;
        },
        60 * 600, "the climb out of the atmosphere");
    route.climb_s = static_cast<double>(frames - climb_start) / 60.0;
    MESSAGE("s = " << r.scale << ": the atmosphere top (" << top << " m) and 2.5 times it in " << route.climb_s
                   << " s");
    CHECK(cruise);
    CHECK(r.frame == "inertial");
    slice::Controls orbit;
    orbit.orbit = true;
    until(orbit, [](const slice::SliceReadout& s) { return s.mode == "orbit"; }, 30, "the orbit drive");
    step(orbit);
    for (int i = 0; i < 120; ++i) {
        step(idle);
    }
    CHECK(r.mode == "coasting");
    CHECK(r.apoapsis > 0.0);
    CHECK(r.periapsis > 1.1 * top);
    CHECK(std::abs(r.orbital_speed - r.circular_speed) < 0.02 * r.circular_speed);

    // [slice.AC10] Warp in orbit: the craft rides its ellipse at 100 ticks a step and stays in orbit.
    press(idle, &slice::Controls::warp_up);
    press(idle, &slice::Controls::warp_up);
    tick = r.tick;
    const double periapsis = r.periapsis;
    for (int i = 0; i < 300; ++i) {
        step(idle);
        REQUIRE(r.altitude > 1.1 * top);
    }
    CHECK(r.warp == 100);
    CHECK(r.tick - tick > 290 * 100);
    CHECK(std::abs(r.periapsis - periapsis) < 0.01 * periapsis);
    press(idle, &slice::Controls::warp_down);
    press(idle, &slice::Controls::warp_down);
    CHECK(r.warp == 1);

    // [slice.AC8] Down: full stick down with the engine (the landing limit brakes near the ground), engine off on it.
    slice::Controls descend;
    descend.engine = one;
    descend.lift = -one;
    const std::int64_t descent_start = frames;
    double fastest_low = 0.0, touchdown = 0.0;
    until(
        descend,
        [&](const slice::SliceReadout& s) {
            if (s.height < 5.0) {
                fastest_low = std::max(fastest_low, -s.v_up);
            }
            if (s.height < 1.5) {
                touchdown = std::max(touchdown, -s.v_up);
            }
            // Down: within a meter of the ground under its center, or at rest on a slope (the level craft's uphill
            // edge on the ground holds its center higher: 1.04 m on s = 0.1's 20-degree landing since VCH-235).
            return s.scene == "surface" &&
                   (s.height < 1.0 || (s.height < 2.5 && std::abs(s.v_up) < 0.01 && s.speed < 0.01));
        },
        60 * 900, "the descent");
    MESSAGE("s = " << r.scale << ": down from orbit in " << static_cast<double>(frames - descent_start) / 60.0
                   << " s, at most " << fastest_low << " m/s down in the last 5 m, " << touchdown
                   << " m/s at the ground");
    route.touchdown = touchdown;
    CHECK(fastest_low < 10.0);
    CHECK(touchdown < 6.0);
    until(idle, [](const slice::SliceReadout& s) { return s.landed; }, 600, "landed again");

    // [slice.AC9] Out, back in by the same button, out, too far to get in, back to the craft, in, and up again.
    press(idle, &slice::Controls::exit);
    until(idle, [](const slice::SliceReadout& s) { return s.mode == "on_foot"; }, 30, "on foot");
    for (int i = 0; i < 30; ++i) {
        step(idle);
    }
    press(idle, &slice::Controls::exit);
    CHECK(r.mode != "on_foot");
    press(idle, &slice::Controls::exit);
    until(idle, [](const slice::SliceReadout& s) { return s.mode == "on_foot"; }, 30, "on foot again");
    slice::Controls walk;
    walk.forward = one;
    until(walk, [](const slice::SliceReadout& s) { return s.walked > 14.0; }, 600, "the walk away");
    step(idle);
    press(idle, &slice::Controls::exit);
    CHECK(r.mode == "on_foot");
    slice::Controls back;
    back.forward = -one;
    until(back, [](const slice::SliceReadout& s) { return s.walked < 1.0; }, 600, "the walk back");
    step(idle);
    press(idle, &slice::Controls::exit);
    CHECK(r.mode != "on_foot");
    slice::Controls lift;
    lift.engine = one;
    lift.lift = one;
    for (int i = 0; i < 180; ++i) {
        step(lift);
    }
    CHECK(r.height > 20.0);
    CHECK(r.mode == "assisted");
    run.engine->shutdown();
    CHECK_MESSAGE(run.logs.errors().empty(), run.logs.errors());
    return route;
}

}  // namespace

TEST_CASE(
    "[slice.AC8] [slice.AC9] [slice.AC10] [slice.AC11] [ships.AC11] the slice at s = 0.1 at the keyboard: ground to "
    "orbit and back in the default shuttle and in a hauler" *
    doctest::test_suite("slow")) {
    const Route shuttle = ground_orbit_ground("scripts/slice.luau");
    slice::Slice hauler;
    hauler.ship_type = "space:hauler";
    const Route heavy = ground_orbit_ground("scripts/slice.luau", hauler);
    MESSAGE("to orbit: shuttle " << shuttle.climb_s << " s, hauler " << heavy.climb_s << " s; touchdown "
                                 << shuttle.touchdown << " and " << heavy.touchdown << " m/s");
    CHECK(heavy.climb_s > 1.15 * shuttle.climb_s);  // measurably slower to orbit
    CHECK(heavy.stats[2] < shuttle.stats[2]);
}

TEST_CASE(
    "[slice.AC8] [slice.AC9] [slice.AC10] [slice.AC11] the slice at s = 1 at the keyboard: ground to orbit and back" *
    doctest::test_suite("slow")) {
    ground_orbit_ground("scripts/slice_s1.luau");
}

namespace {

constexpr std::int32_t one = veach::axis_one;
constexpr double degree = 3.141592653589793 / 180.0;

/// A player at the keyboard or pad, one fixed step a frame, reading the readout after each.
struct Player {
    explicit Player(const char* script, const char* start) : run(script, {"--frames", "400000"}) {
        slice::Slice options;
        options.start = start;
        options.flight = "assist";
        run.engine->world().entity("slice").set(options);
    }
    void step(const slice::Controls& c) {
        run.inject(c);
        REQUIRE(run.engine->frame());
        REQUIRE(run.readout() != nullptr);
        r = *run.readout();
    }
    void hold(const slice::Controls& c, int steps) {
        for (int i = 0; i < steps; ++i) {
            step(c);
        }
    }
    template <class Done>
    void until(const slice::Controls& c, const Done& done, int max, const char* what) {
        for (int i = 0; i < max; ++i) {
            step(c);
            if (done(r)) {
                return;
            }
        }
        FAIL(what << " not reached in " << max << " frames: mode " << r.mode << ", height " << r.height);
    }
    void press(slice::Controls c, bool slice::Controls::* button) {
        c.*button = true;
        step(c);
        c.*button = false;
        step(c);
    }
    void key(veach::Key k) {
        Platform& platform = run.engine->services().get<Platform>();
        platform.inject({.type = PlatformEvent::Type::key_down, .key = k});
        step({});
        platform.inject({.type = PlatformEvent::Type::key_up, .key = k});
        step({});
    }
    [[nodiscard]] std::string text(const char* name) const {
        return run.engine->world().lookup(name).get<veach::ScreenText>().text;
    }
    /// Out of the landed craft at the start.
    void get_out() {
        hold({}, 120);
        until({}, [](const slice::SliceReadout& s) { return s.landed; }, 600, "landed at the start");
        press({}, &slice::Controls::exit);
        until({}, [](const slice::SliceReadout& s) { return s.mode == "on_foot"; }, 30, "on foot");
        hold({}, 30);
    }
    [[nodiscard]] math::dvec3 position() const { return {r.px, r.py, r.pz}; }
    SliceRun run;
    slice::SliceReadout r;
};

/// The angle from heading `a` to heading `b`, degrees in (-180, 180] (positive: clockwise, to the right).
double turn(double a, double b) {
    return std::remainder(b - a, 360.0);
}

/// The compass bearing (degrees clockwise from north) from `from` to `to`, on the ground at `from`.
double bearing(const math::dvec3& from, const math::dvec3& to) {
    const math::dvec3 up = math::normalize(from);
    const veach::space::LocalFrame f =
        veach::space::local_frame(std::asin(std::clamp(up.y, -1.0, 1.0)), std::atan2(-up.z, up.x));
    const math::dvec3 d = to - from;
    const double b = std::atan2(math::dot(d, f.east), math::dot(d, f.north)) / degree;
    return b < 0.0 ? b + 360.0 : b;
}

/// The distance from `p` to the line through `base` along `axis` (a trunk's).
double from_axis(const math::dvec3& p, const math::dvec3& base, const math::dvec3& axis) {
    const math::dvec3 d = p - base;
    return math::length(d - axis * math::dot(d, axis));
}

}  // namespace

TEST_CASE("[slice.AC12] on foot, third person: W/S/A/D along the view, the pilot faces the walk, Q/E turn, run, jump") {
    Player p("scripts/slice.luau", "ground");
    p.get_out();
    CHECK(p.text("hud_hint").find("W/S/A/D walk") != std::string::npos);
    p.key(slice::help_action.key);
    CHECK(p.text("hud_help").find("ON FOOT") != std::string::npos);
    p.key(slice::help_action.key);
    const double view = p.r.view_heading;
    CHECK(std::abs(turn(p.r.heading, view)) < 1.0);

    // D: a step right of the view, the pilot turned to face it; the view stays.
    slice::Controls right;
    right.right = one;
    p.hold(right, 90);
    MESSAGE("D: " << p.r.view_right << " m/s right of the view, facing " << turn(view, p.r.heading) << " deg");
    CHECK(p.r.view_right > 4.5);
    CHECK(std::abs(p.r.view_forward) < 0.5);
    CHECK(std::abs(turn(view, p.r.heading) - 90.0) < 5.0);
    CHECK(std::abs(turn(view, p.r.view_heading)) < 2.0);
    // A, then S: left of it, and back toward the camera.
    slice::Controls left;
    left.right = -one;
    p.hold(left, 90);
    CHECK(p.r.view_right < -4.5);
    CHECK(std::abs(turn(view, p.r.heading) + 90.0) < 5.0);
    slice::Controls back;
    back.forward = -one;
    p.hold(back, 90);
    CHECK(p.r.view_forward < -4.5);
    CHECK(std::abs(std::abs(turn(view, p.r.heading)) - 180.0) < 5.0);

    // E for one second turns the view right by the turn rate (1.5 rad/s); W then walks along the turned view.
    slice::Controls turn_right;
    turn_right.yaw = -one;
    p.hold(turn_right, 60);
    const double turned = turn(view, p.r.view_heading);
    MESSAGE("E for 1 s: the view turned " << turned << " deg");
    CHECK(std::abs(turned - 1.5 / degree) < 3.0);
    slice::Controls walk;
    walk.forward = one;
    p.hold(walk, 90);
    CHECK(p.r.view_forward > 4.5);
    CHECK(std::abs(turn(p.r.view_heading, p.r.heading)) < 5.0);
    // Shift runs at twice the walk.
    slice::Controls run = walk;
    run.boost = true;
    p.hold(run, 60);
    CHECK(p.r.view_forward > 9.0);

    // Space (east on the pad) jumps: off the ground and back.
    p.hold({}, 60);
    double highest = 0.0;
    p.press({}, &slice::Controls::jump);
    for (int i = 0; i < 90; ++i) {
        p.step({});
        highest = std::max(highest, p.r.height);
    }
    MESSAGE("jump: " << highest << " m up");
    CHECK(p.r.jumps == 1);
    CHECK(highest > 0.5);
    CHECK(p.r.height < 0.3);
    p.run.engine->shutdown();
    CHECK_MESSAGE(p.run.logs.errors().empty(), p.run.logs.errors());
}

TEST_CASE("[slice.AC13] coasting in orbit, every flight control works and the camera looks around the craft") {
    Player p("scripts/slice_orbit.luau", "orbit");
    p.hold({}, 120);
    REQUIRE(p.r.mode == "coasting");
    CHECK(p.text("hud_hint").find("prograde") != std::string::npos);
    p.key(slice::help_action.key);
    CHECK(p.text("hud_help").find("IN ORBIT") != std::string::npos);
    p.key(slice::help_action.key);

    // The camera is around the craft, 35 m from it (further for a craft longer than 10 m: 2.6 lengths and 8 m); V
    // swaps in the wide view of the planet and back.
    World& world = p.run.engine->world();
    const double frame = std::max(35.0, 2.6 * std::max(p.r.craft_length, p.r.craft_width) + 8.0);
    veach::space::FlightAssist assist;
    world.each([&](Entity, const veach::space::FlightAssist& a) { assist = a; });
    const auto camera_to_craft = [&] {
        math::dvec3 eye{0.0}, craft{0.0};
        world.each([&](Entity, const Camera&, const Transform& t) { eye = t.translation; });
        world.each([&](Entity, const veach::space::FlightAssist&, const Transform& t) { craft = t.translation; });
        return math::length(eye - craft);
    };
    CHECK(std::abs(camera_to_craft() - frame) < 1.0);
    p.key(slice::view_action.key);
    CHECK(camera_to_craft() > 100'000.0);
    p.key(slice::view_action.key);
    CHECK(std::abs(camera_to_craft() - frame) < 1.0);

    // W: a prograde burn at the craft's orbit thrust (the warp held at 1 while it burns), S retrograde, with Shift
    // boost_acceleration / max_acceleration times it (the ship's thrusters: its maneuvering nozzles along the nose).
    const double burn = assist.orbit_thrust;
    const double boost = assist.boost_acceleration / assist.max_acceleration;
    const double v0 = p.r.orbital_speed;
    const double apoapsis = p.r.apoapsis;
    slice::Controls prograde;
    prograde.forward = one;
    p.hold(prograde, 60);
    CHECK(p.r.mode == "thrust");
    MESSAGE("W for 1 s: +" << p.r.orbital_speed - v0 << " m/s, apoapsis +" << p.r.apoapsis - apoapsis << " m");
    CHECK(std::abs(p.r.orbital_speed - v0 - burn) < 0.15 * burn);
    CHECK(p.r.apoapsis > apoapsis + 1000.0);
    slice::Controls retrograde;
    retrograde.forward = -one;
    p.hold(retrograde, 60);
    CHECK(std::abs(p.r.orbital_speed - v0) < 0.15 * burn);
    const double v1 = p.r.orbital_speed;
    slice::Controls boosted = prograde;
    boosted.boost = true;
    p.hold(boosted, 30);
    CHECK(p.r.boost);
    CHECK(std::abs(p.r.orbital_speed - v1 - 0.5 * burn * boost) < 0.15 * burn * boost);
    p.hold(retrograde, 120);

    // R: a radial burn out; Q turns the craft left; T pitches the nose up, and W then burns along it.
    const double up0 = p.r.v_up;
    slice::Controls radial;
    radial.lift = one;
    p.hold(radial, 60);
    CHECK(p.r.v_up - up0 > 0.8 * burn);
    const double heading = p.r.heading;
    slice::Controls yaw_left;
    yaw_left.yaw = one;
    p.hold(yaw_left, 60);
    CHECK(std::abs(turn(heading, p.r.heading) + assist.yaw_rate / degree) < 3.0);
    slice::Controls nose_up;
    nose_up.pitch = one;
    p.hold(nose_up, 60);
    MESSAGE("T for 1 s: pitch " << p.r.pitch << " deg");
    CHECK(std::abs(p.r.pitch - (assist.pitch_rate > 0.0 ? assist.pitch_rate : assist.yaw_rate) / degree) < 2.0);
    const double up1 = p.r.v_up;
    p.hold(prograde, 60);
    CHECK(p.r.v_up - up1 > 0.4 * burn);

    // Space and F: the engine stops the craft and takes it down; the assist levels the nose.
    slice::Controls descend;
    descend.engine = one;
    descend.lift = -one;
    const double altitude = p.r.altitude;
    p.hold(descend, 600);
    CHECK(p.r.mode == "cruise");
    CHECK(p.r.v_up < -50.0);
    CHECK(p.r.altitude < altitude - 1000.0);
    CHECK(std::abs(p.r.pitch) < 0.5);
    p.run.engine->shutdown();
    CHECK_MESSAGE(p.run.logs.errors().empty(), p.run.logs.errors());
}

TEST_CASE("[slice.AC14] [scatter.AC8] the pilot and the craft collide with trees, a fast craft too") {
    Player p("scripts/slice.luau", "ground");
    p.get_out();
    auto& u = p.run.engine->services().get<veach::space::UniverseWorld>();
    const Entity frame = u.fixed_frame(u.home().index);
    auto& bodies = p.run.engine->services().get<ScatterBodies>();
    REQUIRE(frame.has<ScatterCollision>());

    // The nearest tree with a collider around the pilot whose way does not pass the craft (a ship is wide).
    math::dvec3 parked{0.0};
    p.run.engine->world().each(
        [&](Entity, const veach::space::FlightAssist&, const Transform& t) { parked = t.translation; });
    const double craft_reach = 0.5 * p.r.craft_width + 0.5;  // the pilot got out beside its widest point
    const auto clear_of_craft = [&](const math::dvec3& from, const math::dvec3& to) {
        const math::dvec3 ab = to - from;
        const double k = std::clamp(math::dot(parked - from, ab) / math::dot(ab, ab), 0.0, 1.0);
        return math::length(parked - (from + ab * k)) > craft_reach;
    };
    const auto tree_near = [&](const math::dvec3& at, double lo, double hi) {
        std::optional<nature::ScatterInstance> best;
        bodies.place_now(frame, at, hi);
        for (const nature::ScatterInstance& s : bodies.near(frame, at, hi)) {
            const double d = math::length(s.position - at);
            if (s.size_m > 6.0 && d > lo && clear_of_craft(at, s.position) &&
                (!best || d < math::length(best->position - at))) {
                best = s;
            }
        }
        return best;
    };
    const auto tree = tree_near(p.position(), 3.0, 60.0);
    REQUIRE_MESSAGE(tree.has_value(), "no tree within 60 m of the start");
    CHECK(p.r.scatter_colliders > 0);

    // Walk at it, steering for its trunk: the pilot stops at the bark.
    const auto steer = [&](const nature::ScatterInstance& t, double speed) {
        slice::Controls c;
        const double error = turn(p.r.view_heading, bearing(p.position(), t.position));
        // Aim at the trunk until within 0.3 m of its axis, then keep pushing along the view.
        const bool close = from_axis(p.position(), t.position, t.up) < 0.3;
        c.yaw = close ? 0 : static_cast<std::int32_t>(std::clamp(-error / 20.0, -1.0, 1.0) * one);
        c.forward = static_cast<std::int32_t>((std::abs(error) < 30.0 ? speed : 0.2) * one);
        return c;
    };
    double closest = 1e9;
    for (int i = 0; i < 60 * 15; ++i) {
        p.step(steer(*tree, 1.0));
        closest = std::min(closest, from_axis(p.position(), tree->position, tree->up));
    }
    MESSAGE("the pilot came within " << closest << " m of the trunk's axis (" << p.r.scatter_colliders
                                     << " trees and rocks with colliders)");
    CHECK(closest > 0.3);
    CHECK(closest < 1.5);
    // The colliders off (the frame's ScatterCollision): the same walk goes through the trunk.
    frame.set(ScatterCollision{.enabled = false});
    double through = 1e9;
    for (int i = 0; i < 60 * 4; ++i) {
        p.step(steer(*tree, 1.0));
        through = std::min(through, from_axis(p.position(), tree->position, tree->up));
    }
    CHECK(through < 0.25);
    frame.set(ScatterCollision{});

    // Back in the craft, up 7 m, and at a tall tree 150 to 300 m away at full speed (100 m/s): it hits the trunk and
    // never passes through it (colliders promoted a second ahead of it).
    math::dvec3 craft{0.0};
    p.run.engine->world().each(
        [&](Entity, const veach::space::FlightAssist&, const Transform& t) { craft = t.translation; });
    for (int i = 0; i < 60 * 60 && p.r.mode == "on_foot"; ++i) {
        const double error = turn(p.r.view_heading, bearing(p.position(), craft));
        slice::Controls c;
        c.yaw = static_cast<std::int32_t>(std::clamp(-error / 20.0, -1.0, 1.0) * one);
        c.forward = math::length(p.position() - craft) > 5.0 ? (std::abs(error) < 30.0 ? one : one / 5) : 0;
        c.exit = math::length(p.position() - craft) < 6.0 && i % 30 == 0;
        p.step(c);
    }
    REQUIRE(p.r.mode != "on_foot");
    // A tall tree 150 to 300 m away with a clear way to it (nothing that collides within 6 m of the line).
    const math::dvec3 start = p.position();
    bodies.place_now(frame, start, 320.0);
    const std::vector<nature::ScatterInstance> around = bodies.near(frame, start, 320.0);
    std::optional<nature::ScatterInstance> target;
    for (const nature::ScatterInstance& t : around) {
        const double d = math::length(t.position - start);
        if (t.size_m < 16.0 || d < 150.0 || d > 300.0 || (target && d > math::length(target->position - start))) {
            continue;
        }
        const bool clear = std::ranges::none_of(around, [&](const nature::ScatterInstance& o) {
            if (o.id == t.id || o.size_m < 1.5) {
                return false;
            }
            const math::dvec3 ab = t.position - start;
            const double k = std::clamp(math::dot(o.position - start, ab) / math::dot(ab, ab), 0.0, 1.0);
            return math::length(o.position - (start + ab * k)) < 6.0;
        });
        if (clear) {
            target = t;
        }
    }
    REQUIRE_MESSAGE(target.has_value(), "no tree 150 to 300 m from the craft with a clear way to it");
    double nearest = 1e9, fastest = 0.0, impact = 0.0, last_speed = 0.0, promoted_at = 0.0;
    for (int i = 0; i < 60 * 12; ++i) {
        slice::Controls c;
        c.engine = one;
        const double error = turn(p.r.heading, bearing(p.position(), target->position));
        c.yaw = static_cast<std::int32_t>(std::clamp(-error / 10.0, -1.0, 1.0) * one);
        c.lift =
            static_cast<std::int32_t>(std::clamp((7.0 - p.r.height) * 3.0 / std::max(p.r.cap, 1.0), -1.0, 1.0) * one);
        c.forward = p.r.height > 4.0 && std::abs(error) < 20.0 ? one : 0;
        p.step(c);
        fastest = std::max(fastest, p.r.speed);
        const double off = from_axis(p.position(), target->position, target->up);
        if (off < 0.5 * std::max(p.r.craft_length, p.r.craft_width) + 2.5 && impact == 0.0) {
            impact = last_speed;  // the speed the step before it met the trunk
        }
        last_speed = p.r.speed;
        nearest = std::min(nearest, off);
        if (promoted_at == 0.0 && std::ranges::binary_search(bodies.collider_ids(frame), target->id)) {
            promoted_at = math::length(p.position() - target->position);
        }
        if (i % 120 == 0) {
            MESSAGE("t " << i / 60 << " s: " << p.r.mode << ", height " << p.r.height << " m, speed " << p.r.speed
                         << " m/s, heading off " << error << " deg, " << math::length(p.position() - target->position)
                         << " m to go, " << p.r.scatter_colliders << " colliders");
        }
    }
    MESSAGE("the craft flew at up to " << fastest << " m/s, its collider came " << promoted_at
                                       << " m ahead of it, it met the trunk at " << impact << " m/s and came within "
                                       << nearest << " m of its axis");
    CHECK(fastest > 60.0);
    CHECK(promoted_at > 60.0);  // a second ahead of it at speed, more than the 30 m around it
    CHECK(impact > 5.0);
    // Its collider met the bark: the center stayed out by more than a third of its width (the box: 4 m wide).
    MESSAGE("the craft is " << p.r.craft_length << " m long and " << p.r.craft_width << " m wide");
    CHECK(nearest > 0.45 * std::min(p.r.craft_width, p.r.craft_length));
    CHECK(nearest < 0.5 * std::max(p.r.craft_length, p.r.craft_width) + 2.0);
    p.run.engine->shutdown();
    CHECK_MESSAGE(p.run.logs.errors().empty(), p.run.logs.errors());
}

TEST_CASE(
    "[slice.AC15] [scatter.AC12] the pilot stops at a boulder at the start, and walks into it with the colliders off") {
    Player p("scripts/slice.luau", "ground");
    p.get_out();
    auto& u = p.run.engine->services().get<veach::space::UniverseWorld>();
    const Entity frame = u.fixed_frame(u.home().index);
    auto& bodies = p.run.engine->services().get<ScatterBodies>();
    const ScatterSource* source = bodies.source(frame);
    REQUIRE(source != nullptr);
    const auto is_rock = [&](const nature::ScatterInstance& s) {
        const ScatterItemSpec& item = source->layers()[s.layer].items[s.item];
        return item.collides && (item.preset == "veach:boulder" || item.preset == "veach:chipped");
    };
    // The nearest rock of 2 m or more, 6 to 80 m from the pilot, whose way does not pass the craft (a ship is wide).
    const math::dvec3 start = p.position();
    math::dvec3 parked{0.0};
    p.run.engine->world().each(
        [&](Entity, const veach::space::FlightAssist&, const Transform& t) { parked = t.translation; });
    const double craft_reach = 0.5 * p.r.craft_width + 0.5;  // the pilot got out beside its widest point
    const auto clear_of_craft = [&](const math::dvec3& to) {
        const math::dvec3 ab = to - start;
        const double k = std::clamp(math::dot(parked - start, ab) / math::dot(ab, ab), 0.0, 1.0);
        return math::length(parked - (start + ab * k)) > craft_reach;
    };
    bodies.place_now(frame, start, 80.0);
    std::optional<nature::ScatterInstance> rock;
    for (const nature::ScatterInstance& s : bodies.near(frame, start, 80.0)) {
        const double d = math::length(s.position - start);
        if (is_rock(s) && s.size_m >= 2.0 && d > 6.0 && clear_of_craft(s.position) &&
            (!rock || d < math::length(rock->position - start))) {
            rock = s;
        }
    }
    REQUIRE_MESSAGE(rock.has_value(), "no boulder of 2 m within 80 m of the start");

    // Walk at its center: the pilot stops at the rock (or climbs onto it), never inside it.
    const auto steer = [&](double speed) {
        slice::Controls c;
        const double error = turn(p.r.view_heading, bearing(p.position(), rock->position));
        const bool close = from_axis(p.position(), rock->position, rock->up) < 0.3;
        c.yaw = close ? 0 : static_cast<std::int32_t>(std::clamp(-error / 20.0, -1.0, 1.0) * one);
        c.forward = static_cast<std::int32_t>((std::abs(error) < 30.0 ? speed : 0.2) * one);
        return c;
    };
    double closest = 1e9;
    for (int i = 0; i < 60 * 25; ++i) {
        p.step(steer(1.0));
        closest = std::min(closest, math::length(p.position() - rock->position));
    }
    MESSAGE("the pilot came within " << closest << " m of the " << rock->size_m << " m rock's center ("
                                     << p.r.scatter_colliders << " colliders around)");
    CHECK(closest > 0.3 * rock->size_m);
    CHECK(closest < 0.5 * rock->size_m + 1.5);
    const double over = math::dot(p.position() - rock->position, rock->up);
    MESSAGE("the pilot ended " << over << " m over the rock's center");
    // The colliders off: the same walk goes into the rock.
    frame.set(ScatterCollision{.enabled = false});
    double through = 1e9;
    for (int i = 0; i < 60 * 6; ++i) {
        p.step(steer(1.0));
        through = std::min(through, from_axis(p.position(), rock->position, rock->up));
    }
    CHECK(through < 0.3);
    p.run.engine->shutdown();
    CHECK_MESSAGE(p.run.logs.errors().empty(), p.run.logs.errors());
}

TEST_CASE("[ships.AC14] an engine swapped while landed changes the stats on the next step and replays exactly") {
    const test::TempProject out("slice-swap");
    const std::string recording = (out.path() / "swap.vreplay").string();
    std::vector<std::uint64_t> hashes;
    double forward_before = 0.0, forward_after = 0.0;
    {
        SliceRun run("scripts/slice_ship.luau", {"--record", recording, "--frames", "400000"});
        World& world = run.engine->world();
        Entity craft, ship;
        const auto step = [&](const slice::Controls& c) {
            run.inject(c);
            REQUIRE(run.engine->frame());
            const slice::SliceReadout* r = run.readout();
            REQUIRE(r != nullptr);
            hashes.push_back(join(r->hash_hi, r->hash_lo));
            return *r;
        };
        slice::SliceReadout r;
        for (int i = 0; i < 600 && !r.landed; ++i) {
            r = step({});
        }
        REQUIRE(r.landed);
        world.each([&](Entity e, const veach::space::FlightAssist&) { craft = e; });
        world.each([&](Entity e, const veach::space::ShipStats&) { ship = e; });
        REQUIRE(ship.is_valid());
        const veach::space::ShipStats before = ship.get<veach::space::ShipStats>();
        forward_before = craft.get<veach::space::FlightAssist>().accel_forward;
        CHECK(forward_before == before.accel_forward);
        Platform& platform = run.engine->services().get<Platform>();
        platform.inject({.type = PlatformEvent::Type::key_down, .key = slice::swap_action.key});
        r = step({});
        platform.inject({.type = PlatformEvent::Type::key_up, .key = slice::swap_action.key});
        // The next step flies on the new engines: the stats, the assist's authority and the mass changed.
        CHECK(r.engine_swaps == 1);
        const veach::space::ShipStats after = ship.get<veach::space::ShipStats>();
        forward_after = craft.get<veach::space::FlightAssist>().accel_forward;
        MESSAGE("forward " << forward_before << " -> " << forward_after << " m/s2, mass " << before.mass_kg << " -> "
                           << after.mass_kg << " kg");
        CHECK(after.thrust_n != before.thrust_n);
        CHECK(after.mass_kg != before.mass_kg);
        CHECK(forward_after == after.accel_forward);
        CHECK(forward_after != forward_before);
        // Up and forward on them.
        slice::Controls go;
        go.engine = veach::axis_one;
        go.lift = veach::axis_one;
        for (int i = 0; i < 90; ++i) {
            r = step(go);
        }
        go.lift = 0;
        go.forward = veach::axis_one;
        for (int i = 0; i < 90; ++i) {
            r = step(go);
        }
        CHECK(r.height > 10.0);
        run.engine->shutdown();
        CHECK_MESSAGE(run.logs.errors().empty(), run.logs.errors());
    }
    {
        SliceRun replay("scripts/slice_ship.luau", {"--replay", recording});
        std::size_t diverged = hashes.size();
        for (std::size_t i = 0; i < hashes.size(); ++i) {
            const bool more = replay.engine->frame();
            const slice::SliceReadout* r = replay.readout();
            REQUIRE(r != nullptr);
            if (join(r->hash_hi, r->hash_lo) != hashes[i] && diverged == hashes.size()) {
                diverged = i;
            }
            if (!more) {
                break;  // the last recorded frame, or the engine's own divergence check stopped it
            }
        }
        CHECK_MESSAGE(diverged == hashes.size(),
                      "the replay left the recording at frame " << diverged << ": " << replay.logs.errors());
        CHECK(replay.readout()->engine_swaps == 1);
        replay.engine->shutdown();
        CHECK_FALSE(replay.logs.contains("replay.diverged"));
        CHECK_MESSAGE(replay.logs.errors().empty(), replay.logs.errors());
    }
}

namespace {

/// A pilot steering with the mouse and the keyboard (FlightSteer, VCH-229): the mouse moves the reticle, W/S (the left
/// stick's y) the throttle lever, Q/E roll, R/F up and down, Left Ctrl drift, Space the engine.
struct SteerPilot {
    double mouse_x = 0.0, mouse_y = 0.0;  ///< window points this frame
    int roll = 0, rise = 0;               ///< -1, 0, 1
    bool drift = false, space = false;
    std::int32_t throttle = 0;
};

struct SteerRun {
    explicit SteerRun(const std::vector<std::string>& extra) : run("scripts/slice_ship.luau", extra, true) {}
    void key(Key k, bool down, bool& was) {
        if (down != was) {
            run.engine->services().get<Platform>().inject(
                {.type = down ? PlatformEvent::Type::key_down : PlatformEvent::Type::key_up, .key = k});
            was = down;
        }
    }
    slice::SliceReadout step(const SteerPilot& p) {
        slice::Controls c;
        c.forward = p.throttle;
        run.inject(c);
        Platform& platform = run.engine->services().get<Platform>();
        if (p.mouse_x != 0.0) {
            platform.inject(
                {.type = PlatformEvent::Type::axis_moved, .axis = Axis::mouse_x, .value = quantize_axis(p.mouse_x)});
        }
        if (p.mouse_y != 0.0) {
            platform.inject(
                {.type = PlatformEvent::Type::axis_moved, .axis = Axis::mouse_y, .value = quantize_axis(p.mouse_y)});
        }
        key(Key::e, p.roll > 0, roll_right);
        key(Key::q, p.roll < 0, roll_left);
        key(Key::r, p.rise > 0, rise_up);
        key(Key::f, p.rise < 0, rise_down);
        key(Key::left_ctrl, p.drift, drift);
        key(Key::space, p.space, space);
        REQUIRE(run.engine->frame());
        const slice::SliceReadout* r = run.readout();
        REQUIRE(r != nullptr);
        hashes.push_back(join(r->hash_hi, r->hash_lo));
        return *r;
    }
    SliceRun run;
    std::vector<std::uint64_t> hashes;
    bool roll_right = false, roll_left = false, rise_up = false, rise_down = false, drift = false, space = false;
};

math::dvec3 where(const slice::SliceReadout& r) {
    return {r.px, r.py, r.pz};
}

}  // namespace

TEST_CASE("[ships.AC17] steered flight: lift off, a loop, a drifting turn and a landing, recorded and replayed" *
          doctest::test_suite("slow")) {
    const test::TempProject out("slice-steer");
    const std::string recording = (out.path() / "steer.vreplay").string();
    std::vector<std::uint64_t> hashes;
    {
        SteerRun s({"--record", recording, "--frames", "400000"});
        slice::SliceReadout r;
        for (int i = 0; i < 600 && !r.landed; ++i) {
            r = s.step({});
        }
        REQUIRE(r.landed);
        CHECK(r.flight == "steer");
        // R lifts off (the engine starts with it); the assist holds the ship level near the ground.
        SteerPilot p;
        p.rise = 1;
        for (int i = 0; i < 150; ++i) {
            r = s.step(p);
        }
        MESSAGE("lift-off: height " << r.height << " m, pitch " << r.pitch << ", roll " << r.roll);
        CHECK(r.engine);
        CHECK(r.height > 10.0);
        CHECK(std::abs(r.pitch) < 3.0);
        CHECK(std::abs(r.roll) < 3.0);
        // W: the throttle lever up; the reticle a little up: a climb along the nose to 300 m.
        p = {};
        p.throttle = veach::axis_one;
        for (int i = 0; i < 80; ++i) {
            r = s.step(p);
        }
        CHECK(r.throttle > 0.95);
        p.throttle = 0;
        p.mouse_y = 110.0;
        r = s.step(p);
        p.mouse_y = 0.0;
        int climb = 0;
        while (r.height < 300.0 && climb++ < 3000) {
            r = s.step(p);
        }
        MESSAGE("climb: " << climb << " steps to " << r.height << " m at " << r.speed << " m/s, pitch " << r.pitch);
        REQUIRE(r.height >= 300.0);
        CHECK(r.pitch > 15.0);
        // The loop: the mouse held up drags the reticle round; the nose goes up, over on its back and down again.
        bool up = false, inverted = false, down = false;
        double lowest = r.height;
        int steps = 0;
        p.mouse_y = 30.0;
        for (; steps < 1200; ++steps) {
            r = s.step(p);
            up = up || r.pitch > 75.0;
            inverted = inverted || (up && std::abs(r.roll) > 150.0);
            down = down || (inverted && r.pitch < -60.0);
            lowest = std::min(lowest, r.height);
            if (down && r.pitch > 10.0) {
                break;
            }
        }
        MESSAGE("loop: " << steps << " steps, lowest " << lowest << " m, at " << r.speed << " m/s, roll " << r.roll);
        CHECK(up);
        CHECK(inverted);
        CHECK(down);
        CHECK(steps < 1200);
        CHECK(std::abs(r.roll) < 30.0);  // upright again after the loop
        // Level off, then drift: the nose swings right while the course holds.
        p.mouse_y = -110.0;
        r = s.step(p);
        p.mouse_y = 0.0;
        for (int i = 0; i < 240; ++i) {
            r = s.step(p);
        }
        math::dvec3 last = where(r);
        r = s.step(p);
        const math::dvec3 course = math::normalize(where(r) - last);
        const double heading = r.heading;
        p.drift = true;
        double drifted = 0.0;
        last = where(r);
        for (int i = 0; i < 150; ++i) {
            p.mouse_x = i < 60 ? 25.0 : 0.0;
            r = s.step(p);
            const math::dvec3 d = math::normalize(where(r) - last);
            drifted = std::max(drifted, std::acos(std::clamp(math::dot(d, course), -1.0, 1.0)) / degree);
            last = where(r);
        }
        const double swung = turn(heading, r.heading);
        MESSAGE("drift: the nose swung " << swung << " deg, the course moved at most " << drifted << " deg");
        CHECK(r.drift);
        CHECK(std::abs(swung) > 60.0);
        CHECK(drifted < 5.0);
        // Released: coupled again, the course swings to the nose.
        p = {};
        for (int i = 0; i < 300; ++i) {
            r = s.step(p);
        }
        last = where(r);
        r = s.step(p);
        const double off = turn(r.heading, bearing(last, where(r)));
        MESSAGE("after the drift: the course " << off << " deg from the nose");
        CHECK_FALSE(r.drift);
        CHECK(std::abs(off) < 20.0);  // the side thrusters swing the course: a shuttle's are weak
        // S to stop, F down: the assist levels and lands, and the engine stops on the ground.
        p.throttle = -veach::axis_one;
        for (int i = 0; i < 90; ++i) {
            r = s.step(p);
        }
        p.throttle = 0;
        p.rise = -1;
        int landing = 0;
        while (!r.landed && landing++ < 6000) {
            r = s.step(p);
        }
        MESSAGE("landing: " << landing << " steps");
        CHECK(r.landed);
        CHECK_FALSE(r.engine);
        hashes = s.hashes;
        s.run.engine->shutdown();
        CHECK_MESSAGE(s.run.logs.errors().empty(), s.run.logs.errors());
    }
    {
        SliceRun replay("scripts/slice_ship.luau", {"--replay", recording}, true);
        std::size_t diverged = hashes.size();
        for (std::size_t i = 0; i < hashes.size(); ++i) {
            const bool more = replay.engine->frame();
            const slice::SliceReadout* r = replay.readout();
            REQUIRE(r != nullptr);
            if (join(r->hash_hi, r->hash_lo) != hashes[i] && diverged == hashes.size()) {
                diverged = i;
            }
            if (!more) {
                break;
            }
        }
        CHECK_MESSAGE(diverged == hashes.size(),
                      "the replay left the recording at frame " << diverged << ": " << replay.logs.errors());
        replay.engine->shutdown();
        CHECK_FALSE(replay.logs.contains("replay.diverged"));
    }
}
