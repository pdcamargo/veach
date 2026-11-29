// The first slice (docs/specs/first-slice/spec.md, VCH-115 closing VCH-091), end to end through the engine: the real
// slice project and its startup script at s = 0.01 and s = 1, flown from orbit to the ground, landed, left on foot
// and dug into, with every control a gamepad event recorded by --record and replayed by --replay on the null RHI.
// The hashes were committed from macOS arm64; Windows x64 CI checks them.

#include "slice.hpp"
#include "support/test_support.hpp"

#include <veach/platform/platform.hpp>
#include <veach/render/text.hpp>
#include <veach/runtime/replay.hpp>
#include <veach/space/universe.hpp>

#include <doctest/doctest.h>

#include <format>
#include <memory>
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
// VCH-193 (the flight assist's landing limit near the ground changes the autopilot's descent).
constexpr Expected expected[] = {
    {0.01, "scripts/slice_s0.01.luau", 0x262eaaa4c8baff65ULL, 0x5e597697f82eef16ULL},
    {1.0, "scripts/slice_s1.luau", 0xe9657849042a1a9cULL, 0x3ea4db5edd099991ULL},
};

std::string hex(std::uint64_t v) {
    return std::format("0x{:016x}", v);
}

std::uint64_t join(std::int64_t hi, std::int64_t lo) {
    return (static_cast<std::uint64_t>(hi) << 32) | static_cast<std::uint64_t>(lo);
}

/// The slice app's own modules on its own project and script, headless on the null RHI.
struct SliceRun {
    SliceRun(const char* script, const std::vector<std::string>& extra) {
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
    }
    test::LogCapture logs;
    std::unique_ptr<Engine> engine;
    bool exit_down = false, dig_down = false, boost_down = false, orbit_down = false, warp_up_down = false,
         warp_down_down = false;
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

TEST_CASE("[slice.AC5] [slice.AC6] the slice at s = 0.01: orbit to a dug hole, recorded and replayed") {
    fly_record_replay(expected[0]);
}

TEST_CASE("[slice.AC5] [slice.AC6] the slice at s = 1: orbit to a dug hole, recorded and replayed") {
    fly_record_replay(expected[1]);
}

namespace {

/// A player at the keyboard (whole-key controls only): from the ground to orbit and back, then out of the craft and
/// back in, and up again (docs/guides/playing-the-slice.md).
void ground_orbit_ground(const char* script) {
    SliceRun run(script, {"--frames", "400000"});
    slice::Slice options;
    options.start = "ground";
    run.engine->world().entity("slice").set(options);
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
        FAIL(what << " not reached in " << max << " frames: mode " << r.mode << ", altitude " << r.altitude
                  << " m, height " << r.height << " m, speed " << r.speed << " m/s");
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
    MESSAGE("s = " << r.scale << ": the atmosphere top (" << top << " m) and 2.5 times it in "
                   << static_cast<double>(frames - climb_start) / 60.0 << " s");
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
    double fastest_low = 0.0;
    until(
        descend,
        [&](const slice::SliceReadout& s) {
            if (s.height < 5.0) {
                fastest_low = std::max(fastest_low, -s.v_up);
            }
            return s.scene == "surface" && s.height < 1.0;
        },
        60 * 900, "the descent");
    const double touchdown = -r.v_up;
    MESSAGE("s = " << r.scale << ": down from orbit in " << static_cast<double>(frames - descent_start) / 60.0
                   << " s, at most " << fastest_low << " m/s down in the last 5 m, " << touchdown
                   << " m/s at the ground");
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
}

}  // namespace

TEST_CASE(
    "[slice.AC8] [slice.AC9] [slice.AC10] [slice.AC11] the slice at s = 0.1 at the keyboard: ground to orbit and "
    "back") {
    ground_orbit_ground("scripts/slice.luau");
}

TEST_CASE(
    "[slice.AC8] [slice.AC9] [slice.AC10] [slice.AC11] the slice at s = 1 at the keyboard: ground to orbit and back") {
    ground_orbit_ground("scripts/slice_s1.luau");
}
