// The first slice (slice.hpp). Everything that feeds the simulation is + − × ÷ √, floor, nearbyint and
// veach::dmath, so the state hash is the same bits on every platform (ADR 0043); Jolt, the voxel terrain and the
// orbit tree are canonical or cross-platform deterministic on their own.

#include "slice.hpp"

#include <veach/space/ship_module.hpp>

#include "slice_shaders.hpp"
#include "slice_shaders_materials.hpp"

#include <veach/core/dmath.hpp>
#include <veach/core/env.hpp>
#include <veach/core/hash.hpp>
#include <veach/physics/module.hpp>
#include <veach/platform/clock.hpp>
#include <veach/render/scene_renderer.hpp>
#include <veach/render/text.hpp>
#include <veach/rhi/rhi.hpp>
#include <veach/runtime/grass.hpp>
#include <veach/runtime/scatter.hpp>
#include <veach/runtime/terrain_colliders.hpp>
#include <veach/runtime/terrain_surface.hpp>
#include <veach/space/clock.hpp>
#include <veach/space/clouds.hpp>
#include <veach/space/flight.hpp>
#include <veach/space/mcp_tools.hpp>
#include <veach/space/ocean.hpp>
#include <veach/space/orbit.hpp>
#include <veach/space/sun.hpp>
#include <veach/space/surface.hpp>
#include <veach/space/universe.hpp>
#include <veach/space/walk.hpp>
#include <veach/space/weather_module.hpp>
#include <veach/space/weather_override.hpp>
#include <veach/space/weather_particles.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace slice {

namespace {

namespace math = veach::math;
namespace ph = veach::physics;
namespace vs = veach::space;
namespace vx = veach::voxel;
namespace dmath = veach::dmath;
using math::dquat;
using math::dvec3;

constexpr double pi = 3.141592653589793238462643383279502884;
constexpr double deg = pi / 180.0;
constexpr double dt = 1.0 / 60.0;

// The craft and the character never scale (ADR 0049).
// The box craft's size and mass; a generated ship's come from its parts (Slice::craft).
constexpr dvec3 box_half{2.0, 1.0, 2.0};
constexpr double box_mass = 20'000.0;
constexpr double up_tau = 0.15;    ///< s (ADR 0059)
constexpr double level_tau = 1.0;  ///< s: out of the coast, the assist levels a pitched nose
constexpr double flight_recenter_distance = 256.0;
constexpr double flight_recenter_speed = 4.0;
constexpr double probe_height = 100.0;  ///< the craft asks for terrain colliders below this height
constexpr double exit_offset = 4.5;     ///< m to the craft's right, where the character gets out
constexpr double dig_ahead = 2.5;       ///< m ahead of the feet
constexpr std::int32_t dig_radius_mm = 1600;
constexpr std::uint32_t dig_count = 3;
constexpr std::int64_t warp_top = 10'000;  ///< the time warp ladder's top: 1, 10, 100, 1000, 10000
constexpr double hole_reach = 3.0;         ///< m: a dig this far from the last hole starts a new one
constexpr double travel_arrival = 2000.0;  ///< m: travel stops this high over the target's site (half its band at most)

double fixed(std::int32_t v) {
    return static_cast<double>(v) / veach::axis_one;
}

double length(const dvec3& v) {
    return std::sqrt(math::dot(v, v));
}

dvec3 unit(const dvec3& v) {
    return v / length(v);
}

dquat quat_of(const vs::Orientation& o) {
    return math::normalize(math::quat_cast(math::dmat3(o.x, o.y, o.z)));
}

struct Kin {
    dvec3 r{0.0}, v{0.0};
};

/// A box or capsule-like mesh for the MeshStore (12 triangles), centered, in the entity's space.
veach::render::MeshData box_mesh(const math::vec3& half, veach::AssetId material, float lift) {
    veach::render::MeshData d;
    d.materials = {material};
    const std::array<math::vec3, 6> normals{math::vec3(1, 0, 0),  math::vec3(-1, 0, 0), math::vec3(0, 1, 0),
                                            math::vec3(0, -1, 0), math::vec3(0, 0, 1),  math::vec3(0, 0, -1)};
    for (const math::vec3& n : normals) {
        const math::vec3 a = std::abs(n.y) > 0.5f ? math::vec3(1, 0, 0) : math::vec3(0, 1, 0);
        const math::vec3 t = math::cross(a, n);  // u axis
        const math::vec3 b = math::cross(n, t);  // v axis
        const auto base = static_cast<std::uint32_t>(d.vertices.size());
        for (const auto& [su, sv] :
             {std::pair{-1.0f, -1.0f}, std::pair{1.0f, -1.0f}, std::pair{1.0f, 1.0f}, std::pair{-1.0f, 1.0f}}) {
            const math::vec3 p = (n + t * su + b * sv) * half + math::vec3(0.0f, lift, 0.0f);
            veach::MeshVertex v;
            v.position = {p.x, p.y, p.z};
            v.normal = {n.x, n.y, n.z};
            v.tangent = {t.x, t.y, t.z, 1.0f};
            v.uv = {su * 0.5f + 0.5f, sv * 0.5f + 0.5f};
            d.vertices.push_back(v);
        }
        for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) {
            d.indices.push_back(base + i);
        }
    }
    return d;
}

struct Hasher {
    std::uint64_t value = veach::hash_id("slice:state");
    void add(std::uint64_t bits) { value = veach::hash(value, bits); }
    void add(double v) { add(std::bit_cast<std::uint64_t>(v)); }
    void add(float v) { add(static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(v))); }
    void add(const dvec3& v) {
        add(v.x);
        add(v.y);
        add(v.z);
    }
    void add(const math::vec3& v) {
        add(v.x);
        add(v.y);
        add(v.z);
    }
    void add(const math::quat& q) {
        add(q.x);
        add(q.y);
        add(q.z);
        add(q.w);
    }
};

/// The slice's state: one per world.
/// A stand-in pilot for steered flight (VEACH_SLICE_DEMO=loop; FlightSteer, VCH-229): from the ground start it lifts
/// off, opens the throttle, climbs, flies a loop with the reticle held up, levels off, rolls, swings the nose round in
/// a drift and flies on coupled. With VEACH_SLICE_SHOTS it takes a screenshot at each phase and through the loop.
/// Reads the readout only, like the autopilot.
class SteerDemo {
public:
    enum class Phase : std::uint8_t { settle, lift, throttle, climb, loop, level, roll, drift, coupled, foot, done };
    explicit SteerDemo(bool foot = false) : foot_(foot) {}
    [[nodiscard]] Controls next(const SliceReadout& r) {
        Controls c;
        ++timer_;
        shoot_ = false;
        switch (phase_) {
            case Phase::settle:
                if ((r.landed || timer_ > 240) && foot_) {
                    enter(Phase::foot);
                } else if (r.landed || timer_ > 240) {
                    enter(Phase::lift);
                }
                break;
            case Phase::foot:
                // Out of the craft, a few steps back toward the camera, then stand: the view as Slice::camera_pitch
                // set it (the third-person camera looking up, VCH-231).
                c.exit = r.mode != "on_foot" && timer_ % 20 < 10;
                c.forward = r.mode == "on_foot" && timer_ > 150 && timer_ < 190 ? -veach::axis_one : 0;
                if (timer_ > 260) {
                    enter(Phase::done);
                }
                break;
            case Phase::lift:
                c.rise = veach::axis_one;
                if (timer_ > 150) {
                    enter(Phase::throttle);
                }
                break;
            case Phase::throttle:
                c.forward = veach::axis_one;
                if (timer_ > 80) {
                    enter(Phase::climb);
                    c.aim_pitch = veach::quantize_axis(0.45);
                }
                break;
            case Phase::climb:
                if (r.height > 350.0 || timer_ > 3000) {
                    enter(Phase::loop);
                }
                break;
            case Phase::loop:
                c.aim_pitch = veach::quantize_axis(0.12);
                up_ = up_ || r.pitch > 75.0;
                inverted_ = inverted_ || (up_ && std::abs(r.roll) > 150.0);
                down_ = down_ || (inverted_ && r.pitch < -60.0);
                shoot_ = timer_ % 40 == 0;
                if ((down_ && r.pitch > 5.0) || timer_ > 1200) {
                    enter(Phase::level);
                    c.aim_pitch = veach::quantize_axis(-0.4);
                }
                break;
            case Phase::level:
                if (timer_ > 150) {
                    enter(Phase::roll);
                }
                break;
            case Phase::roll:
                c.roll = veach::axis_one;
                shoot_ = timer_ == 60;
                if (timer_ > 110) {
                    enter(Phase::drift);
                }
                break;
            case Phase::drift:
                c.drift = true;
                c.aim_yaw = timer_ < 70 ? veach::quantize_axis(-0.1) : 0;
                shoot_ = timer_ == 70;
                if (timer_ > 150) {
                    enter(Phase::coupled);
                }
                break;
            case Phase::coupled:
                if (timer_ > 240) {
                    enter(Phase::done);
                }
                break;
            case Phase::done: break;
        }
        return c;
    }
    [[nodiscard]] Phase phase() const { return phase_; }
    [[nodiscard]] bool shoot() const { return shoot_; }
    [[nodiscard]] static std::string_view name(Phase p) {
        static constexpr std::array<std::string_view, 11> names{"settle", "lift",  "throttle", "climb", "loop", "level",
                                                                "roll",   "drift", "coupled",  "foot",  "done"};
        return names.at(static_cast<std::size_t>(p));
    }

private:
    void enter(Phase p) {
        phase_ = p;
        timer_ = 0;
    }
    Phase phase_ = Phase::settle;
    int timer_ = 0;
    bool up_ = false, inverted_ = false, down_ = false, shoot_ = false, foot_ = false;
};

class Game {
public:
    [[nodiscard]] bool started() const { return started_; }

    /// A loading check: the LoadingScreen waits until the colliders the last step asked for (under the craft and the
    /// pilot) are meshed. None asked (in orbit, in flight): ready.
    [[nodiscard]] veach::LoadingProgress collider_progress() const {
        veach::LoadingProgress p;
        if (!started_ || terrain_ == nullptr || last_probes_.empty()) {
            return p;
        }
        const auto [needed, ready] = terrain_->colliders_ready(last_probes_);
        p.ready = ready >= needed;
        p.fraction = needed > 0 ? static_cast<double>(ready) / static_cast<double>(needed) : 1.0;
        if (!p.ready) {
            p.detail = std::format("{} / {} pieces", ready, needed);
        }
        return p;
    }

    /// A generated ship for Slice::craft == "ship": its record, its stats, and its collider, a compound of its parts'
    /// convex hulls (the gear's feet are what it stands on). Anything else, or a ship that fails: the box craft.
    void make_ship(veach::World& world, const Slice& options) {
        craft_half_ = box_half;
        craft_mass_ = box_mass;
        craft_shape_ = ph::Shape::box(math::vec3(box_half));
        ship_.reset();
        if (options.craft != "ship") {
            return;
        }
        const std::uint64_t seed = std::strtoull(options.ship_seed.c_str(), nullptr, 10);
        auto record = vs::generate_ship(options.ship_type, options.ship_style, seed);
        if (!record) {
            veach::log::error("slice", record.error());
            return;
        }
        auto& assemblies = veach::services(world).get<veach::Assemblies>();
        const vs::ShipCheck check = vs::check_ship(*record, assemblies.generators(), assemblies.cache());
        if (!check.valid() || !check.assembled) {
            veach::log::error("slice", check.errors.empty() ? veach::Error{} : check.errors.front());
            return;
        }
        // The collider: the parts' hulls, centered on the body (the drawn ship is offset to match).
        auto collider = veach::assembly_collider(*check.assembled);
        if (!collider) {
            veach::log::error("slice", collider.error());
            return;
        }
        craft_half_ = collider->half;
        ship_offset_ = -collider->center;
        craft_shape_ = collider->shape;
        craft_mass_ = check.stats.mass_kg;
        ship_stats_ = check.stats;
        ship_ = std::move(*record);
        veach::log::info("slice",
                         "craft: {} {} seed {}, {:.0f} kg, {:.1f} x {:.1f} x {:.1f} m, {:.0f} m/s2 with the boost",
                         options.ship_type, options.ship_style, seed, craft_mass_, 2.0 * craft_half_.x,
                         2.0 * craft_half_.y, 2.0 * craft_half_.z, check.stats.acceleration);
    }

    /// F4, landed: the main engines swapped for the next in the hangar's list (the same nozzle a tier up, its bell
    /// flipped; after S, back to C). A record edit in the fixed step: the stats, FlightAssist, the collider and the
    /// mass change for the next step, and a recording replays it.
    void swap_engine(veach::World world) {
        if (!ship_ || !landed_) {
            return;
        }
        vs::ShipRecord edited = *ship_;
        vs::ShipPart* engine = nullptr;
        for (vs::ShipPart& p : edited.slots) {
            if (p.mirror.empty() && p.generator == "space:engine.nozzle@1" && p.unique.empty()) {
                if (engine == nullptr) {
                    engine = &p;
                }
            }
        }
        if (engine == nullptr) {
            return;
        }
        static constexpr std::array<std::string_view, 4> tiers{"C", "B", "A", "S"};
        const auto at = std::ranges::find(tiers, std::string_view(engine->tier));
        const std::string tier(at == tiers.end() || at + 1 == tiers.end() ? tiers.front() : *(at + 1));
        for (vs::ShipPart& p : edited.slots) {
            if (p.mirror.empty() && p.generator == engine->generator && p.params == engine->params &&
                p.unique.empty()) {
                p.tier = tier;
                const double bell = p.params.value("bell", 0.5);
                p.params["bell"] = bell < 0.5 ? bell + 0.3 : bell - 0.3;
            }
        }
        auto& assemblies = veach::services(world).get<veach::Assemblies>();
        const vs::ShipCheck check = vs::check_ship(edited, assemblies.generators(), assemblies.cache());
        if (!check.valid() || !check.assembled) {
            veach::log::warn("slice", "engine swap refused: {}",
                             check.errors.empty() ? std::string("no assembly") : check.errors.front().to_string());
            return;
        }
        // The new collider in the same body space as the old one (the body and the drawn ship stay put).
        auto collider = veach::assembly_collider(*check.assembled);
        if (!collider) {
            veach::log::warn("slice", "engine swap refused: {}", collider.error().to_string());
            return;
        }
        const ph::ShapeChild moved{.shape = collider->shape, .position = math::vec3(collider->center + ship_offset_)};
        auto shape = ph::Shape::compound(std::span(&moved, 1));
        if (!shape) {
            veach::log::warn("slice", "engine swap refused: {}", shape.error().to_string());
            return;
        }
        if (auto changed = physics_->reshape(craft_, *shape, check.stats.mass_kg); !changed) {
            veach::log::error("slice", changed.error());
            return;
        }
        craft_shape_ = *shape;
        craft_mass_ = check.stats.mass_kg;
        ship_stats_ = check.stats;
        ship_ = std::move(edited);
        ship_entity_.set(vs::ship_component(*ship_));
        vs::FlightAssist assist = craft_entity_.get<vs::FlightAssist>();
        vs::set_flight_strength(assist, vs::flight_strength(ship_stats_));
        craft_entity_.set(assist);
        ++engine_swaps_;
        veach::log::info("slice", "engines swapped to tier {}: {:.0f} kg, {:.1f} m/s2 forward, {:.1f} up", tier,
                         craft_mass_, assist.accel_forward, assist.accel_up);
    }

    void start(veach::World world, const Slice& options) {
        auto& u = veach::services(world).get<vs::UniverseWorld>();
        physics_ = veach::find_physics_world(world);
        if (!u.ready() || physics_ == nullptr) {
            return;
        }
        started_ = true;
        universe_ = &u;
        home_ = &u.home();
        weather_ = &veach::services(world).get<vs::Weather>();
        for (const vs::RealizedBody& b : u.system().bodies) {
            if (b.index != 0 && u.density(b.index) != nullptr && u.terrain(b.index) != nullptr) {
                reachable_.push_back(b.index);  // the bodies with terrain: home and its moons (UniverseModule)
            }
        }
        body_ = start_body(options.body);
        if (body_ == nullptr) {
            veach::log::error(
                "slice", veach::Error{veach::ErrorCode::universe_settings_invalid,
                                      std::format("Slice.body '{}' names no body with terrain", options.body),
                                      "Leave it empty for home, 'moon' for home's largest moon, or name one of home's "
                                      "solid moons (b9...)"});
            started_ = false;
            return;
        }
        if (!bind_body()) {
            veach::log::error("slice", "{} has no terrain: the slice needs a solid planet", body_->name);
            started_ = false;
            return;
        }
        up_alpha_ = vs::filter_alpha(dt, up_tau);
        level_alpha_ = vs::filter_alpha(dt, level_tau);
        autopilot_ = options.autopilot || veach::env_is_one("VEACH_SLICE_AUTOPILOT");
        if (veach::env("VEACH_SLICE_AUTOPILOT") == "moon") {
            autopilot_ = true;  // the demo to the moon: out of home orbit, around the moon, down on it
            pilot_ = Autopilot(Autopilot::Route::moon);
        }
        if (const auto route = veach::env("VEACH_SLICE_BENCH");
            route && (*route == "flight" || *route == "low" || *route == "warp")) {
            bench_ = BenchPilot(*route == "low"    ? BenchPilot::Route::low
                                : *route == "warp" ? BenchPilot::Route::warp
                                                   : BenchPilot::Route::flight);
            autopilot_ = false;
            veach::log::info("slice", "benchmark flight '{}'", *route);
        }
        if (const auto demo = veach::env("VEACH_SLICE_DEMO");
            (demo == "loop" || demo == "foot") && !autopilot_ && !bench_) {
            demo_.emplace(demo == "foot");
            veach::log::info("slice", "steer demo: lift off, climb, loop, roll, drift");
        }
        shots_ = veach::env("VEACH_SLICE_SHOTS").value_or("");
        read_measurement_options(world);
        // VEACH_SLICE_TOUR=n: straight to tour view n (2 or more: they need no landing), for the lighting views.
        if (const auto first = veach::env("VEACH_SLICE_TOUR")) {
            const long n = std::strtol(first->c_str(), nullptr, 10);
            tour_ = n >= 2 && n <= static_cast<long>(tour_views) ? static_cast<std::uint32_t>(n) : 0;
        }
        for (const vs::RealizedBody& b : u.system().bodies) {
            if (moon_ == 0 && b.index != 0 && b.parent == home_->index && u.density(b.index) != nullptr) {
                moon_ = b.index;  // the first moon with terrain: the moonlight and planetshine views
            }
        }

        options_ = options;
        universe_entity_ = find_universe(world);
        if (universe_entity_.is_valid() && !universe_entity_.has<vs::TimeWarp>()) {
            universe_entity_.set(vs::TimeWarp{});
        }
        choose_site();
        place_site(world, options);
        sites_[body_->index] = Site{.up = site_up_, .east = site_east_, .point = site_};
        for (const std::uint32_t b : reachable_) {
            if (!sites_.contains(b)) {
                double slope = 0.0;  // where travel goes on each other body: its site at the start
                sites_[b] = pick_site(universe_->system().bodies.at(b), slope);
            }
        }
        // The surface scene: in the body-fixed frame, on the LOD0 lattice point at the site (ADR 0077 decision 6).
        const std::array<std::int64_t, 3> lattice{
            static_cast<std::int64_t>(std::floor(site_.x / vx::lod0_cell_meters)),
            static_cast<std::int64_t>(std::floor(site_.y / vx::lod0_cell_meters)),
            static_cast<std::int64_t>(std::floor(site_.z / vx::lod0_cell_meters))};
        surface_ = *physics_->create_scene({.name = "slice.surface",
                                            .kind = ph::SceneKind::surface,
                                            .frame = scene_frame(vs::FlightFrame::body_fixed),
                                            .lattice_origin = lattice,
                                            .max_bodies = 4096,
                                            .max_body_pairs = 8192,
                                            .max_contact_constraints = 8192});
        flight_ = *physics_->create_scene({.name = "slice.flight",
                                           .kind = ph::SceneKind::free_flight,
                                           .frame = scene_frame(vs::FlightFrame::inertial),
                                           .max_bodies = 64,
                                           .max_body_pairs = 128,
                                           .max_contact_constraints = 128});
        colliders_ = std::make_unique<veach::TerrainColliders>(*physics_, surface_);
        terrain_->set_collider_sink(colliders_.get());

        // The craft, in a circular orbit over the site, in the planet's inertial frame; or landed at the site, in the
        // surface scene (the bookmarks' start).
        const bool on_ground = options.start == "ground";
        const double altitude = on_ground ? 0.0 : options.orbit_altitude > 0.0 ? options.orbit_altitude : body_->radius;
        const vs::Orientation o = orientation();
        heading_ = {.up = site_up_, .forward = site_east_};
        make_ship(world, options);
        ph::BodySettings craft{.shape = craft_shape_,
                               .position = dvec3(0.0),
                               .rotation = quat_of(o) * heading_.rotation(),
                               .friction = 0.8f,
                               .linear_damping = 0.0f,
                               .angular_damping = 0.0f,
                               .max_linear_velocity = 30000.0f,
                               .mass = craft_mass_,
                               .allow_sleeping = false,
                               .lock_rotation = true};
        dvec3 v_i{0.0};
        if (on_ground) {
            // Half a meter over the ground: the colliders under it are installed two ticks after the first request.
            craft.position = site_ + site_up_ * (craft_half_.y + 0.5) - physics_->origin_at(surface_);
            craft.rotation = heading_.rotation();
            craft_ = *physics_->add_body(surface_, craft);
            craft_frame_ = vs::FlightFrame::body_fixed;
            craft_scene_ = vs::FlightScene::surface;
        } else {
            const dvec3 r_b = site_up_ * (body_->radius + altitude);
            const dvec3 r_i = o.to_system(r_b);
            v_i = o.to_system(site_east_) * std::sqrt(body_->gm / length(r_b));
            physics_->set_frame(flight_, scene_frame(vs::FlightFrame::inertial));
            physics_->set_origin(flight_, r_i, v_i);
            craft_ = *physics_->add_body(flight_, craft);
            craft_frame_ = vs::FlightFrame::inertial;
            craft_scene_ = vs::FlightScene::free_flight;
        }
        start_tick_ = u.tick();

        // What the renderer draws: the craft, the character and the camera (TerrainViewer on a GPU only: a server or
        // a test on the null RHI streams nothing it would not draw, and colliders don't depend on it).
        craft_entity_ = world.entity("craft").child_of(frame_entity(craft_frame_));
        if (!craft_entity_.has<vs::FlightAssist>()) {
            craft_entity_.set(vs::FlightAssist{});
        }
        if (!craft_entity_.has<vs::FlightSteer>()) {
            // The player steers with the mouse (VCH-229); the autopilot and the benchmark fly the heading assist.
            craft_entity_.set(vs::FlightSteer{.enabled = options.flight != "assist" && !autopilot_ && !bench_});
        }
        exit_offset_ = std::max(exit_offset, craft_half_.x + 1.5);
        craft_entity_.set(
            vs::Boardable{.reach = std::max(vs::Boardable{}.reach, exit_offset_ + 3.0), .occupied = true});
        if (ship_) {
            // The generated ship: drawn by a child (its parts centered on the collider), flown by its parts' authority.
            ship_entity_ = world.entity("ship").child_of(craft_entity_);
            ship_entity_.set(veach::Transform{.translation = ship_offset_});
            ship_entity_.set(vs::ship_component(*ship_));
            vs::FlightAssist assist = craft_entity_.get<vs::FlightAssist>();
            vs::set_flight_strength(assist, vs::flight_strength(ship_stats_));
            craft_entity_.set(assist);
        }
        pilot_entity_ = world.entity("pilot");
        if (!pilot_entity_.has<vs::CharacterControl>()) {
            pilot_entity_.set(vs::CharacterControl{});
        }
        // The trees and rocks the craft and the pilot run into: the scatter's colliders around them, in the surface
        // scene (ScatterCollision on the body's frame: its settings; update_colliders each step).
        scatter_ = veach::services(world).find<veach::ScatterBodies>();
        if (!fixed_.has<veach::ScatterCollision>()) {
            // VEACH_SLICE_SCATTER_COLLISION=0: none (the benchmark's A/B, docs/research/spikes/perf/README.md).
            fixed_.set(veach::ScatterCollision{.enabled = veach::env("VEACH_SLICE_SCATTER_COLLISION") != "0"});
        }
        camera_ = world.entity("camera").child_of(inertial_).set(veach::Camera{.near_plane = 0.3f, .active = true});
        // Dynamic resolution (ADR 0130): hold 60 fps of GPU time with a tenth to spare (frames are paced to whole
        // refreshes, ADR 0139: a GPU at 16.6 ms missed some), from 75% of the output, between 50% and 100% (75% at
        // most on a 2x Retina window: RenderScale::max_pixels_per_point).
        if (!camera_.has<veach::RenderScale>()) {
            camera_.set(veach::RenderScale{.mode = veach::RenderScaleMode::dynamic,
                                           .scale = 0.75f,
                                           .min_scale = 0.5f,
                                           .max_scale = 1.0f,
                                           .target_ms = 15.0f});
        }
        auto* device = veach::services(world).find<veach::rhi::Device>();
        if (device != nullptr && device->backend() != veach::rhi::Backend::null) {
            camera_.add<veach::TerrainViewer>();
        }
        if (auto* store = veach::services(world).find<veach::render::MeshStore>()) {
            const veach::AssetId hull = store->add_material(
                {.name = "hull", .base_color = {0.80f, 0.78f, 0.72f, 1.0f}, .metallic = 0.1f, .roughness = 0.5f});
            const veach::AssetId suit = store->add_material(
                {.name = "suit", .base_color = {0.85f, 0.45f, 0.10f, 1.0f}, .metallic = 0.0f, .roughness = 0.6f});
            if (!ship_) {
                if (auto m = store->add(box_mesh(math::vec3(craft_half_), hull, 0.0f))) {
                    craft_entity_.set(veach::RuntimeMeshInstance{*m});
                }
            }
            if (auto m = store->add(box_mesh(math::vec3(0.3f, 0.9f, 0.3f), suit, 0.9f))) {
                pilot_mesh_ = *m;
            }
        }
        write_entities(world);
        // A window shows the loading screen until the ground around the site is in (ADR 0127): the craft is held on
        // the spot meanwhile. Headless runs stream synchronously and never show it (their hashes are unchanged).
        const veach::Platform* platform = veach::services(world).find<veach::Platform>();
        if (platform != nullptr && platform->backend() != veach::PlatformBackend::headless) {
            const vs::UniverseWorld::LocalSun here = u.local_sun(body_->index, site_, u.tick());
            veach::begin_loading(world, std::format("VEACH  -  the first slice\n\n{}{} {:.1f}°{} {:.1f}°{}",
                                                    on_ground ? "Landing at" : "Into orbit over",
                                                    body_ == home_ ? "" : std::format(" the moon {},", body_->name),
                                                    std::abs(here.latitude / deg), here.latitude >= 0.0 ? "N" : "S",
                                                    std::abs(here.longitude / deg), here.longitude >= 0.0 ? "E" : "W"));
        }
        if (body_->parent != 0 && body_ != home_) {
            // Where its planet stands in a moon's sky over the site (display: the log says where to look).
            const vs::StarSystem& sys = u.system();
            const dvec3 d = sys.orbits.evaluate(sys.bodies.at(body_->parent).node, u.tick()).position -
                            sys.orbits.evaluate(body_->node, u.tick()).position;
            const dvec3 p = orientation().to_body(unit(d));
            const vs::LocalFrame f = frame_at(site_up_);
            veach::log::info("slice", "{} stands {:.1f}° up at azimuth {:.1f}° over the site",
                             sys.bodies.at(body_->parent).name,
                             dmath::asin(std::clamp(math::dot(p, f.up), -1.0, 1.0)) / deg, compass(site_, p));
        }
        const vs::UniverseWorld::LocalSun sun = u.local_sun(body_->index, site_, u.tick());
        veach::log::info("slice",
                         "landing site on {} at {:.3f}°{} {:.3f}°{}, ground {:.1f} m above the radius, local solar "
                         "time {}, sun {:.1f}° up; craft {} {:.0f} m up at {:.1f} m/s (inertial); bands: "
                         "body-fixed below {:.0f} m, inertial above {:.0f} m, surface scene {:.0f}/{:.0f} m",
                         body_->name, std::abs(sun.latitude / deg), sun.latitude >= 0.0 ? "N" : "S",
                         std::abs(sun.longitude / deg), sun.longitude >= 0.0 ? "E" : "W", length(site_) - body_->radius,
                         clock_text(sun.local_solar_time), sun.elevation / deg, on_ground ? "landed" : "in orbit",
                         altitude, length(v_i), bands_.body_fixed_below, bands_.inertial_above, bands_.surface_below,
                         bands_.surface_above);
    }

    /// One fixed step, Simulation phase: controls, handoffs at the tick boundary, colliders, forces.
    void simulate(veach::World world) {
        Controls c = autopilot_ ? autopilot_controls_
                     : bench_   ? bench_controls_
                     : demo_    ? demo_controls_
                                : read_controls(world);
        const bool exit_edge = c.exit && !last_exit_;
        const bool dig_edge = c.dig && !last_dig_;
        jump_edge_ = c.jump && !last_jump_;
        last_exit_ = c.exit;
        last_dig_ = c.dig;
        last_jump_ = c.jump;
        if (c.travel && !last_travel_) {
            travel_target_ = travel_target();  // latched while travel is held: arriving changes no destination
        } else if (!c.travel) {
            travel_target_ = nullptr;
        }
        last_travel_ = c.travel;
        engine_toggle_edge_ = c.engine_toggle && !last_engine_toggle_;
        last_engine_toggle_ = c.engine_toggle;
        controls_ = c;

        // The ground under the craft at the start of the step: one bisection, shared by the handoffs, the colliders
        // and the flight model (a transfer keeps the position). First the body: a sphere of influence crossed.
        sphere_of_influence(world);
        craft_ground_ = flight_ground(craft_body().r);
        boundary();
        if (exit_edge && on_foot_ && within_reach()) {
            get_in();
        } else if (exit_edge && !on_foot_ && landed_) {
            get_out(world);
        }
        time_warp(c);
        force_weather(world);
        {
            const bool swap = veach::action_down(world, swap_action.name);
            if (swap && !last_swap_ && !on_foot_) {
                swap_engine(world);
            }
            last_swap_ = swap;
        }
        if (dig_edge && on_foot_ && digs_ < 16) {
            dig(world);
        }
        update_colliders(world);
        scatter_colliders();
        if (on_foot_) {
            walk();
        }
        fly();
        ++steps_;
    }

    /// PostSimulation, after the physics step and the universe's poses (the end of the step).
    void publish(veach::World world, veach::Entity e) {
        look(world);
        write_entities(world);
        effects(world);
        if (steps_ % 15 == 1 || conditions_.weather.empty() || conditions_.forecast_tick < 0) {
            sample_weather(world);
        }
        SliceReadout r = readout();
        if (landed_ && landed_since_ >= 0 && steps_ - landed_since_ == 120 && landing_hash_ == 0) {
            landing_hash_ = hash();
            veach::log::info("slice", "landing hash {:016x} at step {}", landing_hash_, steps_);
        }
        r.landing_hi = static_cast<std::int64_t>(landing_hash_ >> 32);
        r.landing_lo = static_cast<std::int64_t>(landing_hash_ & 0xFFFFFFFFULL);
        const std::uint64_t h = hash();
        r.hash_hi = static_cast<std::int64_t>(h >> 32);
        r.hash_lo = static_cast<std::int64_t>(h & 0xFFFFFFFFULL);
        e.set<SliceReadout>(r);
        if (options_.hud) {
            hud(world, r);
        }
        if (steps_ % 300 == 0 || r.mode != last_mode_) {
            log_readout(r);
            last_mode_ = r.mode;
        }
        if (bench_) {
            bench_controls_ = bench_->next(r);
            if (auto* stats = veach::services(world).find<veach::FrameStats>()) {
                stats->label = std::string(BenchPilot::name(bench_->phase()));
            }
            if (bench_->phase() != last_bench_phase_) {
                veach::log::info("slice", "benchmark: {} at step {}", BenchPilot::name(bench_->phase()), steps_);
                log_scatter_cost();
                last_bench_phase_ = bench_->phase();
            }
            if (bench_->phase() == BenchPilot::Phase::done) {
                world.quit();
            }
        }
        if (demo_) {
            demo_controls_ = demo_->next(r);
            if (demo_->phase() != last_demo_phase_) {
                veach::log::info("slice",
                                 "steer demo: {} at step {}: height {:.0f} m, {:.0f} m/s, pitch {:.0f}, roll "
                                 "{:.0f}, throttle {:.2f}",
                                 SteerDemo::name(demo_->phase()), steps_, r.height, r.speed, r.pitch, r.roll,
                                 r.throttle);
                last_demo_phase_ = demo_->phase();
                shot(world, SteerDemo::name(last_demo_phase_));
            } else if (demo_->shoot()) {
                shot(world, std::format("{}_{}", SteerDemo::name(demo_->phase()), steps_));
            }
            if (demo_->phase() == SteerDemo::Phase::done && ++done_frames_ == 30) {
                world.quit();
            }
        }
        if (autopilot_) {
            autopilot_controls_ = pilot_.next(r);
            if (pilot_.phase() != last_phase_) {
                veach::log::info("slice", "autopilot: {}", Autopilot::name(pilot_.phase()));
                last_phase_ = pilot_.phase();
                shot(world, Autopilot::name(last_phase_));
            }
            altitude_shots(world, r);
            measurement_shots(world, r);
            if (pilot_.phase() == Autopilot::Phase::done && ++done_frames_ == 90) {
                veach::log::info("slice", "done: dig hash {:016x}, landing hash {:016x}", h, landing_hash_);
                if (shots_.empty()) {
                    world.quit();
                } else {
                    tour_ = 1;  // the demo's extra views (tour_view)
                }
            }
        }
        if (tour_ > 0 && ++tour_frames_ == tour_hold(tour_)) {
            shot(world, tour_name(tour_));
            tour_frames_ = 0;
            if (++tour_ > tour_views) {
                world.quit();
            }
        }
    }

    /// Frame timing for the log (wall clock: statistics only, never fed back).
    void time_frame(veach::World world) {
        const double now = veach::clock::now_seconds();
        if (last_frame_ > 0.0) {
            frame_ms_ = 0.9 * frame_ms_ + 0.1 * (now - last_frame_) * 1e3;
        }
        last_frame_ = now;
        if (auto* device = veach::services(world).find<veach::rhi::Device>()) {
            gpu_ms_ = 0.9 * gpu_ms_ + 0.1 * static_cast<double>(device->last_frame_gpu_ms());
        }
        if (auto* renderer = veach::services(world).find<veach::render::Renderer>()) {
            render_scale_ = renderer->render_scale_status().scale;
        }
    }

private:
    // ---- Bodies: home and its moons (ADR 0146) ---------------------------------------------------------------

    /// A landing site: its up, the way a craft there faces (east; on a moon, toward its planet) and its ground point,
    /// body-fixed.
    struct Site {
        dvec3 up{0.0, 1.0, 0.0}, east{1.0, 0.0, 0.0}, point{0.0};
    };

    [[nodiscard]] bool reaches(std::uint32_t body) const {
        return std::ranges::find(reachable_, body) != reachable_.end();
    }

    /// The largest of `planet`'s moons with terrain, or null.
    [[nodiscard]] const vs::RealizedBody* largest_moon(const vs::RealizedBody& planet) const {
        const vs::RealizedBody* best = nullptr;
        for (const std::uint32_t i : reachable_) {
            const vs::RealizedBody& b = universe_->system().bodies.at(i);
            if (b.index != planet.index && b.parent == planet.index && (best == nullptr || b.radius > best->radius)) {
                best = &b;
            }
        }
        return best;
    }

    /// A body named the way Slice::body and TravelTarget::body name one: "" or "home", "moon" (home's largest moon
    /// with terrain) or a body's name. Null if that body has no terrain.
    [[nodiscard]] const vs::RealizedBody* named_body(const std::string& name) const {
        const vs::RealizedBody* b = name.empty() || name == "home" ? home_
                                    : name == "moon"               ? largest_moon(*home_)
                                                                   : universe_->system().find(name);
        return b != nullptr && reaches(b->index) ? b : nullptr;
    }
    [[nodiscard]] const vs::RealizedBody* start_body(const std::string& name) const { return named_body(name); }

    /// Where the travel drive goes (TravelTarget on the craft): a body it names, else from a planet its largest moon
    /// and from a moon its planet. Null: nowhere to go.
    [[nodiscard]] const vs::RealizedBody* travel_target() const {
        const vs::TravelTarget* t = craft_entity_.is_valid() ? craft_entity_.try_get<vs::TravelTarget>() : nullptr;
        if (t != nullptr && !t->body.empty()) {
            const vs::RealizedBody* b = named_body(t->body);
            return b != body_ ? b : nullptr;
        }
        if (body_->parent != 0 && reaches(body_->parent)) {
            return &universe_->system().bodies.at(body_->parent);
        }
        return largest_moon(*body_);
    }

    /// The body's terrain, frames, spin, bands and sea become the ones the craft flies over (body_).
    bool bind_body() {
        density_ = universe_->density(body_->index);
        terrain_ = universe_->terrain(body_->index);
        if (density_ == nullptr || terrain_ == nullptr) {
            return false;
        }
        inertial_ = universe_->orbit_frame(body_->index);
        fixed_ = universe_->fixed_frame(body_->index);
        omega_ = universe_->spin_rate(body_->index);
        bands_ = vs::HandoffBands::of(*body_, universe_->system().scale.s_a);
        top_ = bands_.body_fixed_below;
        sea_radius_.reset();
        if (const auto planet = universe_->planet(body_->index)) {
            sea_radius_ = vs::sea_level_radius(*body_, *planet);
        }
        ocean_ = universe_->ocean(body_->index);
        return true;
    }

    /// The landing site on `b`: chosen at the start for every body with terrain (start()), else pick_site's now.
    [[nodiscard]] Site site_on(const vs::RealizedBody& b) const {
        if (const auto it = sites_.find(b.index); it != sites_.end()) {
            return it->second;
        }
        double slope = 0.0;
        return pick_site(b, slope);
    }

    /// The readout's body, gravity and travel target (where travel would go now, and how far its site is).
    void travel_readout(SliceReadout& r, const Kin& k) const {
        r.body = body_->name;
        r.gravity = length(vs::gravity(*body_, k.r));
        if (const vs::RealizedBody* t = travel_target_ != nullptr ? travel_target_ : travel_target()) {
            r.target = t->name;
            r.target_distance = length(travel_aim(*t, 0.0) - k.r);
        }
    }

    /// The LOD0 lattice point at `r` (body-fixed).
    [[nodiscard]] static ph::LatticePoint lattice_at(const dvec3& r) {
        return {static_cast<std::int64_t>(std::floor(r.x / vx::lod0_cell_meters)),
                static_cast<std::int64_t>(std::floor(r.y / vx::lod0_cell_meters)),
                static_cast<std::int64_t>(std::floor(r.z / vx::lod0_cell_meters))};
    }

    /// Re-anchors the surface scene on the lattice point at `r` when it holds nothing (no body, character or collider)
    /// and is more than 4 km from it (or `always`): a landing far from where it was anchored keeps Jolt's coordinates
    /// small. Nothing changes for a landing near the anchor.
    void anchor_surface(const dvec3& r, bool always) {
        const ph::SceneInfo s = physics_->scene_info(surface_);
        if (s.bodies > 0 || s.characters > 0 || s.colliders > 0 || s.pending_colliders > 0) {
            return;
        }
        if (!always && length(r - physics_->origin_at(surface_)) < 4000.0) {
            return;
        }
        physics_->set_origin(surface_, lattice_at(r));
        ++anchors_;
    }

    /// Patched conics (ADR 0146): coasting or cruising in an inertial frame, the craft belongs to the body whose
    /// sphere of influence holds it. Crossing one, it changes body once the surface scene is empty (the colliders
    /// leave two ticks after the last probe).
    void sphere_of_influence(veach::World world) {
        if (on_foot_ || reachable_.size() < 2 || craft_scene_ != vs::FlightScene::free_flight ||
            craft_frame_ != vs::FlightFrame::inertial) {
            return;
        }
        const std::uint32_t next = vs::sphere_of_influence_body(universe_->system(), body_->index, craft_kin().r,
                                                                universe_->tick(), reachable_);
        if (next == body_->index) {
            return;
        }
        const ph::SceneInfo s = physics_->scene_info(surface_);
        if (s.bodies > 0 || s.characters > 0 || s.colliders > 0 || s.pending_colliders > 0 ||
            !terrain_->installed_colliders().empty()) {
            return;
        }
        switch_body(world, universe_->system().bodies.at(next));
    }

    /// Moves the craft into `to`'s inertial frame at this tick boundary (its state converted in double through the two
    /// bodies' poses on the rails), and makes `to` the body flown over: its frames, terrain and colliders, bands, sea,
    /// site, the surface scene's frame and anchor, the scatter's colliders and the effects' frame.
    void switch_body(veach::World world, const vs::RealizedBody& to) {
        const vs::StarSystem& sys = universe_->system();
        const std::int64_t tick = universe_->tick();
        const vs::Pose from_pose = sys.orbits.evaluate(body_->node, tick);
        const vs::Pose to_pose = sys.orbits.evaluate(to.node, tick);
        const vs::Orientation o_from = orientation();
        const dvec3 up_s = o_from.to_system(heading_.up);
        const dvec3 forward_s = o_from.to_system(heading_.forward);
        const Kin before = craft_kin();
        const vs::RealizedBody& from = *body_;
        terrain_->set_collider_sink(nullptr);
        body_ = &to;
        bind_body();
        terrain_->set_collider_sink(colliders_.get());
        const vs::Orientation o = orientation();
        heading_ = vs::transport({.up = unit(o.to_body(up_s)), .forward = unit(o.to_body(forward_s))},
                                 unit(o.to_body(up_s)), 0.0, 0.0);
        const Kin after{before.r + (from_pose.position - to_pose.position),
                        before.v + (from_pose.velocity - to_pose.velocity)};
        if (auto moved = physics_->transfer(
                craft_, flight_, {.position = after.r, .velocity = after.v, .rotation = quat_of(o) * craft_rotation()},
                {.frame = scene_frame(vs::FlightFrame::inertial), .recenter = true});
            !moved) {
            veach::log::error("slice", moved.error());
        }
        const Site site = site_on(to);
        site_up_ = site.up;
        site_east_ = site.east;
        site_ = site.point;
        physics_->set_frame(surface_, scene_frame(vs::FlightFrame::body_fixed));
        anchor_surface(site_, true);
        if (!fixed_.has<veach::ScatterCollision>()) {
            fixed_.set(veach::ScatterCollision{.enabled = veach::env("VEACH_SLICE_SCATTER_COLLISION") != "0"});
        }
        for (veach::Entity e : {touchdown_, dig_dust_, dig_debris_, dig_sparks_}) {
            if (e.is_valid()) {
                e.child_of(fixed_);
            }
        }
        conditions_.forecast_tick = -1;
        arm_valid_ = false;
        touched_down_ = false;  // the next landing throws its dust here
        ++body_changes_;
        const Kin kb = craft_body();
        veach::log::info("slice",
                         "sphere of influence: {} -> {} at {} from its center ({:.0f} km over its ground), {} "
                         "inertial; g {:.3g} m/s²",
                         from.name, to.name, distance_text(length(after.r)), (length(after.r) - to.radius) * 1e-3,
                         speed_text(length(after.v)), length(vs::gravity(to, kb.r)));
        static_cast<void>(world);
    }

    /// The travel target's site, `height` over its ground, in the body-fixed frame of the body flown over now.
    [[nodiscard]] dvec3 travel_aim(const vs::RealizedBody& target, double height) const {
        const Site s = site_on(target);
        const dvec3 at = s.up * (length(s.point) + height);
        if (&target == body_) {
            return at;
        }
        const vs::StarSystem& sys = universe_->system();
        const std::int64_t tick = universe_->tick();
        const dvec3 offset = sys.orbits.evaluate(target.node, tick).position -
                             sys.orbits.evaluate(body_->node, tick).position +
                             universe_->orientation(target.index, tick).to_system(at);
        return orientation().to_body(offset);
    }
    /// Travel (held): to the target's site through the cruise drive, around a body in the way, arriving `arrival`
    /// meters over the site (through the target's sphere of influence on the way); below the air it climbs out at the
    /// cap first. Within the target's band the sticks become the travel's velocity, so it settles over the site.
    void travel(const vs::FlightState& state, const vs::FlightControls& fc) {
        const vs::RealizedBody* target = travel_target_;  // latched when travel was pressed
        if (target == nullptr) {
            return;
        }
        const double arrival = std::min(travel_arrival, 0.5 * top_);
        const dvec3 aim = travel_aim(*target, arrival);
        const double clear = std::max(2.0 * top_, 4.0 * body_->relief);  // well above the air
        if (command_.cruise) {
            command_.engine = true;
            command_.orbit = false;
            command_.thrust = false;
            command_.cap = vs::travel_limit(governor_, params_, state.altitude, state.height, top_);
            command_.velocity =
                vs::travel_velocity(state.position, aim, command_.cap, governor_.tau_travel, body_->radius, clear);
            return;
        }
        // Under the band: climb out toward another body; over the target, fly to the aim within the cap.
        vs::FlightControls c = fc;
        c.engine = 1.0;
        if (target != body_) {
            c.lift = 1.0;
            c.right = c.forward = 0.0;
        } else {
            const double cap = std::max(governor_.cap(state.height), 1.0);
            const dvec3 v = vs::travel_velocity(state.position, aim, cap, governor_.tau_near, body_->radius, clear,
                                                params_.entry_braking, params_.assist_tau);
            const vs::Heading& h = state.heading;
            c.lift = std::clamp(math::dot(v, h.up) / cap, -1.0, 1.0);
            c.right = std::clamp(math::dot(v, h.right()) / cap, -1.0, 1.0);
            c.forward = std::clamp(math::dot(v, h.forward) / cap, -1.0, 1.0);
        }
        command_ = vs::fly(governor_, params_, c, state, top_);
    }

    // ---- Frames ----------------------------------------------------------------------------------------------

    [[nodiscard]] ph::SceneFrame scene_frame(vs::FlightFrame f) const {
        return f == vs::FlightFrame::body_fixed
                   ? ph::SceneFrame{.frame = fixed_.id(), .angular_velocity = dvec3(0.0, omega_, 0.0)}
                   : ph::SceneFrame{.frame = inertial_.id()};
    }
    [[nodiscard]] veach::Entity frame_entity(vs::FlightFrame f) const {
        return f == vs::FlightFrame::body_fixed ? fixed_ : inertial_;
    }
    [[nodiscard]] vs::Orientation orientation() const {
        return universe_->orientation(body_->index, universe_->tick());
    }
    [[nodiscard]] dvec3 omega_b() const { return {0.0, omega_, 0.0}; }
    [[nodiscard]] Kin to_body(vs::FlightFrame f, const Kin& k, const vs::Orientation& o) const {
        if (f == vs::FlightFrame::body_fixed) {
            return k;
        }
        const dvec3 r = o.to_body(k.r);
        return {r, o.to_body(k.v) - math::cross(omega_b(), r)};
    }
    [[nodiscard]] Kin from_body(vs::FlightFrame f, const Kin& k, const vs::Orientation& o) const {
        if (f == vs::FlightFrame::body_fixed) {
            return k;
        }
        return {o.to_system(k.r), o.to_system(k.v + math::cross(omega_b(), k.r))};
    }
    [[nodiscard]] Kin craft_kin() const {
        const ph::BodyMotion m = physics_->motion(craft_);
        return {m.position, m.velocity};
    }
    [[nodiscard]] Kin craft_body() const { return to_body(craft_frame_, craft_kin(), orientation()); }
    [[nodiscard]] double ground_radius(const dvec3& r) const { return vs::surface_radius(*density_, unit(r)); }
    /// The ground under a craft, for its height: the field's (ground_radius) up to 1.5 radii over the radius; farther
    /// out (between bodies: home's own slice runs never go there) the radius plus the relief, which changes a height by
    /// less than the relief and saves a 40-step search of the field a step.
    [[nodiscard]] double flight_ground(const dvec3& r) const {
        return length(r) > 2.5 * body_->radius ? body_->radius + body_->relief : ground_radius(r);
    }

    /// The ground's normal under the craft: the plane through the ground at its nose and its two rear corners.
    [[nodiscard]] dvec3 ground_normal(const dvec3& r) const {
        const dvec3 f = heading_.forward * craft_half_.z;
        const dvec3 s = heading_.right() * craft_half_.x;
        const auto ground = [&](const dvec3& p) {
            return unit(p) * ground_radius(p);
        };
        const dvec3 a = ground(r + f), b = ground(r - f - s), c = ground(r - f + s);
        dvec3 n = math::cross(c - a, b - a);
        const double l = length(n);
        if (l < 1e-9) {
            return unit(r);
        }
        n /= l;
        return math::dot(n, r) < 0.0 ? -n : n;
    }

    // ---- The landing site ------------------------------------------------------------------------------------

    /// The landing site on the body flown over: pick_site's.
    void choose_site() {
        const Site s = pick_site(*body_, site_slope_);
        site_up_ = s.up;
        site_east_ = s.east;
        site_ = s.point;
    }

    /// The flattest of 60 candidate points at 20° to 40° north on `b` (the field's slope over ±30 m), on land.
    Site pick_site(const vs::RealizedBody& b, double& slope_out) const {
        // On land (the ground at least 10 m over the sea's still level, ADR 0115), in daylight (the sun at least 20
        // degrees up at the start) if any candidate is; the flattest of those. On a moon, with its planet at least
        // 20 degrees up too, if any candidate has both (ADR 0146: the planet in the moon's sky).
        const auto density = universe_->density(b.index);
        const auto ground = [&](const dvec3& p) {
            return vs::surface_radius(*density, unit(p));
        };
        const auto planet = universe_->planet(b.index);
        const std::optional<double> sea = planet ? vs::sea_level_radius(b, *planet) : std::nullopt;
        const std::int64_t tick = universe_->tick();
        std::optional<dvec3> parent_up;  // the planet's direction in the moon's body-fixed axes
        if (b.parent != 0 && b.index != home_->index) {
            const vs::StarSystem& sys = universe_->system();
            const dvec3 d = sys.orbits.evaluate(sys.bodies.at(b.parent).node, tick).position -
                            sys.orbits.evaluate(b.node, tick).position;
            parent_up = universe_->orientation(b.index, tick).to_body(unit(d));
        }
        Site out;
        double best = 1e300;
        int best_tier = -1;
        int dry = 0;
        for (int i = 0; i < 5; ++i) {
            const double lat = (20.0 + 5.0 * i) * deg;
            for (int j = 0; j < 12; ++j) {
                const double lon = 30.0 * j * deg;
                const vs::LocalFrame f = vs::local_frame(lat, lon);
                const double h0 = ground(f.up);
                if (sea && h0 < *sea + 10.0) {
                    continue;
                }
                ++dry;
                const bool lit = universe_->local_sun(b.index, f.up, tick).elevation > 20.0 * deg;
                const bool planet_up = parent_up && math::dot(*parent_up, f.up) > dmath::sin(20.0 * deg);
                const int tier = (lit ? 2 : 0) + (planet_up ? 1 : 0);
                if (tier < best_tier) {
                    continue;
                }
                double slope = 0.0;
                for (const dvec3& d : {f.east, -f.east, f.north, -f.north}) {
                    const dvec3 p = f.up * h0 + d * 30.0;
                    slope = std::max(slope, std::abs(ground(p) - h0) / 30.0);
                }
                if (tier > best_tier) {
                    best_tier = tier;
                    best = 1e300;
                }
                if (slope < best) {
                    best = slope;
                    out = {.up = f.up, .east = f.east, .point = f.up * h0};
                    if (parent_up) {
                        // On a moon the craft faces its planet: home ahead and up in the view.
                        const dvec3 toward = *parent_up - f.up * math::dot(*parent_up, f.up);
                        out.east = length(toward) > 1e-6 ? unit(toward) : f.east;
                    }
                }
            }
        }
        slope_out = best;
        if (dry == 0) {
            veach::log::error("slice", "{}: every landing candidate at 20° to 40° north is under the sea", b.name);
        }
        return out;
    }

    // ---- The bookmarks' sites (Slice::site) -------------------------------------------------------------------

    [[nodiscard]] static veach::Entity find_universe(veach::World world) {
        veach::Entity found;
        world.each([&](veach::Entity e, const vs::Universe&) {
            if (!found.is_valid()) {
                found = e;
            }
        });
        return found;
    }

    /// Land: not the ocean (its mask: a basin below sea level inland is dry), or at least 2 m over the sea.
    [[nodiscard]] bool dry(const dvec3& up) const {
        return !sea_radius_ || ground_radius(up) >= *sea_radius_ + 2.0 || (ocean_ && !ocean_->has_water(up));
    }

    /// The steepest rise over 15 m around the ground under `f.up`.
    [[nodiscard]] double slope_at(const vs::LocalFrame& f) const {
        const double h0 = ground_radius(f.up);
        double slope = 0.0;
        for (const dvec3& d : {f.east, -f.east, f.north, -f.north}) {
            slope = std::max(slope, std::abs(ground_radius(unit(f.up * h0 + d * 15.0)) - h0) / 15.0);
        }
        return slope;
    }

    /// The local frame at `up`, as vs::local_frame gives it for its latitude and longitude.
    [[nodiscard]] static vs::LocalFrame frame_at(const dvec3& up) {
        const double lat = dmath::asin(std::clamp(up.y, -1.0, 1.0));
        const double lon = dmath::atan2(-up.z, up.x);
        return vs::local_frame(lat, lon);
    }

    /// The flattest dry ground in a 9 x 9 grid `step` meters apart around `center`, nearer preferred.
    [[nodiscard]] dvec3 flattest_near(const dvec3& center, double step) const {
        const vs::LocalFrame f = frame_at(unit(center));
        double best = 1e300;
        dvec3 out = unit(center);
        for (int j = -4; j <= 4; ++j) {
            for (int i = -4; i <= 4; ++i) {
                const dvec3 up = unit(f.up * body_->radius + f.east * (i * step) + f.north * (j * step));
                if (!dry(up)) {
                    continue;
                }
                const double score = slope_at(frame_at(up)) + 0.02 * std::sqrt(static_cast<double>(i * i + j * j));
                if (score < best) {
                    best = score;
                    out = up;
                }
            }
        }
        return out;
    }

    /// The best rim in a square of side `size` around `center`: flat ground (15 x 15 candidates) with the deepest drop
    /// 250 m away in one of 8 directions; that direction is the one to face.
    [[nodiscard]] std::pair<dvec3, dvec3> rim_near(const dvec3& center, double size) const {
        const vs::LocalFrame f = frame_at(unit(center));
        const double step = std::max(size, 2000.0) / 14.0;
        double best = -1e300;
        std::pair<dvec3, dvec3> out{unit(center), unit(center) + f.east * 1e-3};
        for (int j = -7; j <= 7; ++j) {
            for (int i = -7; i <= 7; ++i) {
                const dvec3 up = unit(f.up * body_->radius + f.east * (i * step) + f.north * (j * step));
                if (!dry(up)) {
                    continue;
                }
                const vs::LocalFrame g = frame_at(up);
                const double h0 = ground_radius(up);
                double drop = 0.0;
                dvec3 toward = g.east;
                for (int k = 0; k < 8; ++k) {
                    const double a = 2.0 * pi * k / 8.0;
                    const dvec3 d = g.east * dmath::cos(a) + g.north * dmath::sin(a);
                    const double fall = h0 - ground_radius(unit(up * h0 + d * 250.0));
                    if (fall > drop) {
                        drop = fall;
                        toward = d;
                    }
                }
                const double score = drop - 400.0 * slope_at(g);
                if (score > best) {
                    best = score;
                    out = {up, unit(up * h0 + toward * 250.0)};
                }
            }
        }
        return out;
    }

    /// Land next to the sea nearest `center`: march out along 32 directions ring by ring until one crosses the
    /// shore, find the shore on that segment, and stand 50 m inland facing it. Nullopt without a shore within 20°.
    [[nodiscard]] std::optional<std::pair<dvec3, dvec3>> coast_near(const dvec3& center) const {
        if (!sea_radius_) {
            return std::nullopt;
        }
        const vs::LocalFrame f = frame_at(unit(center));
        const bool start_dry = dry(f.up);
        for (int ring = 1; ring <= 80; ++ring) {
            const double angle = 0.25 * deg * ring;
            for (int k = 0; k < 32; ++k) {
                const double a = 2.0 * pi * k / 32.0;
                const dvec3 dir = f.east * dmath::cos(a) + f.north * dmath::sin(a);
                const auto at = [&](double t) {
                    return unit(f.up * dmath::cos(t) + dir * dmath::sin(t));
                };
                if (dry(at(angle)) == start_dry) {
                    continue;
                }
                double lo = angle - 0.25 * deg;  // dry(at(lo)) == start_dry: the shore is between lo and hi
                double hi = angle;
                for (int b = 0; b < 24; ++b) {
                    const double mid = 0.5 * (lo + hi);
                    (dry(at(mid)) == start_dry ? lo : hi) = mid;
                }
                const double inland = 50.0 / body_->radius;
                const double shore = 0.5 * (lo + hi);
                const dvec3 land = at(start_dry ? shore - inland : shore + inland);
                const dvec3 sea = at(start_dry ? shore + inland : shore - inland);
                return std::pair{land, sea};
            }
        }
        return std::nullopt;
    }

    /// On the bank of a river or the shore of a lake (ADR 0149), facing the water: the widest reach of the body's
    /// rivers that runs at a walking pace or more (`lake` false), or the deepest lake, then the dry ground nearest it a
    /// few meters past the water's edge. Nullopt when the body has no inland water.
    [[nodiscard]] std::optional<std::pair<dvec3, dvec3>> water_site(bool lake, std::optional<dvec3> near = {}) const {
        const auto planet = universe_->planet(body_->index);
        if (!planet) {
            return std::nullopt;
        }
        for (const vs::PlanetTerrain::WaterMap& m : planet->water_maps()) {
            const veach::procgen::FieldMap& map = *m.map;
            const auto& chart = map.chart();
            const auto channel = [&](std::string_view name) -> const std::vector<float>& {
                return map.channel(static_cast<std::size_t>(map.find(name))).values;
            };
            const std::vector<float>& water = channel("water");
            const std::vector<float>& weight = channel("weight");
            const std::vector<float>& fe = channel("flow_e");
            const std::vector<float>& fn = channel("flow_n");
            const std::vector<float>& level = channel("level");
            const std::uint32_t w = chart.width;
            // The water nodes, deepest first (a river's shallower than 6 m: deeper is a pool under a dam; the widest
            // first), where the region is whole, away from the sea.
            std::vector<std::pair<float, std::size_t>> candidates;
            for (std::size_t k = 0; k < water.size(); ++k) {
                const double t = weight[k];
                if (t < 0.999 || water[k] <= 0.0f || level[k] < (lake ? 12.0f : 25.0f) || (!lake && water[k] > 6.0f)) {
                    continue;
                }
                const double speed = std::hypot(fe[k], fn[k]);
                if (lake ? speed > 0.0 : speed < 0.4) {
                    continue;
                }
                // A river wide enough to see from the bank: the water nodes around it count most.
                float wide = 0.0f;
                if (!lake) {
                    const auto ki = static_cast<std::int64_t>(k % w);
                    const auto kj = static_cast<std::int64_t>(k / w);
                    for (std::int64_t y = -3; y <= 3; ++y) {
                        for (std::int64_t x = -3; x <= 3; ++x) {
                            const std::int64_t ii = ki + x;
                            const std::int64_t jj = kj + y;
                            if (ii >= 0 && jj >= 0 && ii < static_cast<std::int64_t>(w) &&
                                jj < static_cast<std::int64_t>(chart.height) &&
                                water[static_cast<std::size_t>(jj) * w + static_cast<std::size_t>(ii)] > 0.0f) {
                                const auto kk = static_cast<std::size_t>(jj) * w + static_cast<std::size_t>(ii);
                                // River water only: by a lake's inlet the lake would count.
                                wide += std::hypot(fe[kk], fn[kk]) > 0.3 ? 1.0f : -2.0f;
                            }
                        }
                    }
                }
                candidates.emplace_back(-(water[k] + wide), k);
            }
            if (near) {
                // Near a place asked for: the nearest water first.
                for (auto& [score, k] : candidates) {
                    const auto d = chart.node_direction(static_cast<double>(k % w), static_cast<double>(k / w));
                    score = static_cast<float>(-math::dot(dvec3{d[0], d[1], d[2]}, *near));
                }
            }
            std::sort(candidates.begin(), candidates.end());
            const auto node = [&](double i, double j) {
                const auto d = chart.node_direction(i, j);
                return dvec3{d[0], d[1], d[2]};
            };
            const auto sample = [&](double i, double j) {
                const auto d = node(i, j);
                return map.sample(static_cast<std::size_t>(map.find("water")), {d.x, d.y, d.z});
            };
            const double cell_m = chart.cell * body_->radius;
            std::vector<std::size_t> tried;
            for (const auto& [negative, at] : candidates) {
                const double i0 = static_cast<double>(at % w);
                const double j0 = static_cast<double>(at / w);
                if (tried.size() >= 120) {
                    break;
                }
                if (std::any_of(tried.begin(), tried.end(), [&](std::size_t o) {
                        return std::hypot(static_cast<double>(o % w) - i0, static_cast<double>(o / w) - j0) * cell_m <
                               250.0;
                    })) {
                    continue;
                }
                tried.push_back(at);
                const double surface = m.datum_m + static_cast<double>(level[at]);
                // A lake's middle: the mean of its nodes within 500 m (the shore faces it).
                double ci = i0;
                double cj = j0;
                if (lake) {
                    const auto reach = static_cast<std::int64_t>(500.0 / cell_m);
                    double si = 0.0, sj = 0.0, n = 0.0;
                    for (std::int64_t y = -reach; y <= reach; ++y) {
                        for (std::int64_t x = -reach; x <= reach; ++x) {
                            const std::int64_t ii = static_cast<std::int64_t>(i0) + x;
                            const std::int64_t jj = static_cast<std::int64_t>(j0) + y;
                            if (ii < 0 || jj < 0 || ii >= static_cast<std::int64_t>(w) ||
                                jj >= static_cast<std::int64_t>(chart.height)) {
                                continue;
                            }
                            const auto kk = static_cast<std::size_t>(jj) * w + static_cast<std::size_t>(ii);
                            if (water[kk] > 0.0f && fe[kk] == 0.0f && fn[kk] == 0.0f) {
                                si += static_cast<double>(ii);
                                sj += static_cast<double>(jj);
                                n += 1.0;
                            }
                        }
                    }
                    if (n > 0.0) {
                        ci = si / n;
                        cj = sj / n;
                    }
                }
                // Out across the flow (a river) or every way (a lake), to the water's edge; the nearest edge with
                // gentle dry ground a few meters past it, no lower than the water, wins.
                std::vector<std::pair<double, double>> ways;
                if (lake) {
                    for (int k = 0; k < 16; ++k) {
                        ways.emplace_back(dmath::cos(2.0 * pi * k / 16.0), dmath::sin(2.0 * pi * k / 16.0));
                    }
                } else {
                    const double s = std::hypot(fe[at], fn[at]);
                    ways.emplace_back(-fn[at] / s, fe[at] / s);
                    ways.emplace_back(fn[at] / s, -fe[at] / s);
                }
                double nearest = 1e30;
                std::optional<std::pair<dvec3, dvec3>> out;
                for (const auto& [di, dj] : ways) {
                    for (double r = 0.5; r < 200.0; r += 0.25) {
                        if (sample(i0 + di * r, j0 + dj * r) >= -0.4) {
                            continue;
                        }
                        const double past = r + 6.0 / cell_m;
                        const dvec3 bank = node(i0 + di * past, j0 + dj * past);
                        const double ground = ground_radius(bank) - body_->radius;
                        if (r < nearest && ground > surface - 1.0 && ground < surface + 5.0 &&
                            slope_at(frame_at(bank)) < 0.3) {
                            nearest = r;
                            // A river: facing downstream along it (the camera behind stays on the open bank); a
                            // lake: facing its deepest water.
                            const double ahead = lake ? 0.0 : 150.0 / cell_m;
                            const double s = std::hypot(fe[at], fn[at]);
                            const dvec3 look = lake ? node(ci, cj)
                                                    : node(i0 + fe[at] / s * ahead + di * (past - r) * 0.5,
                                                           j0 + fn[at] / s * ahead + dj * (past - r) * 0.5);
                            out = std::pair{bank, look};
                        }
                        break;
                    }
                }
                if (out) {
                    return out;
                }
            }
        }
        return std::nullopt;
    }

    /// Dry ground with `kind` ("rain" or "snow") falling now under the clouds drawn (what the particles show), the
    /// heaviest, in daylight if any is. Nullopt when none falls on land anywhere on the grid.
    [[nodiscard]] std::optional<dvec3> weather_site(veach::World world, std::string_view kind, std::int64_t tick,
                                                    bool lit_only) const {
        const double s_a = universe_->system().scale.s_a;
        double best = 0.0;
        std::optional<dvec3> out;
        for (int i = -21; i <= 21; ++i) {
            for (int j = 0; j < 72; ++j) {
                const dvec3 up = vs::local_frame(4.0 * i * deg, 5.0 * j * deg).up;
                const vs::WeatherSample w = weather_->sample(body_->index, up * body_->radius, 2.0, tick);
                const bool snow =
                    w.precipitation_kind == vs::Precipitation::snow || w.precipitation_kind == vs::Precipitation::sleet;
                const bool rain = w.precipitation_kind == vs::Precipitation::rain ||
                                  w.precipitation_kind == vs::Precipitation::acid_rain;
                const double least = kind == "snow" ? 0.1 : 0.5;
                if (w.precipitation < least || (kind == "snow" ? !snow : !rain) || !dry(up)) {
                    continue;
                }
                const dvec3 ground = up * ground_radius(up);
                const vs::WeatherSample drawn =
                    vs::weather_under_clouds(world, *weather_, body_->index, ground, 2.0, tick, s_a);
                if (drawn.precipitation < least) {
                    continue;
                }
                const bool lit = universe_->local_sun(body_->index, up, tick).elevation > 5.0 * deg;
                if (lit_only && !lit) {
                    continue;
                }
                const double score = drawn.precipitation * (lit ? 4.0 : 1.0);
                if (score > best) {
                    best = score;
                    out = up;
                }
            }
        }
        return out;
    }

    /// The longitude on `lat` where the sun stands at `elevation` now, in the afternoon (setting) or, with `evening`
    /// false, in the night's first half: the nearest of 720 meridians.
    [[nodiscard]] double longitude_for_sun(double lat, double elevation, bool evening) const {
        const std::int64_t tick = universe_->tick();
        double best = 1e300;
        double out = 0.0;
        for (int i = 0; i < 720; ++i) {
            const double lon = 0.5 * i * deg;
            const vs::UniverseWorld::LocalSun sun =
                universe_->local_sun(body_->index, vs::local_frame(lat, lon).up, tick);
            const bool side = evening ? sun.local_solar_time > 12.0 : sun.local_solar_time > 18.0;
            const double miss = std::abs(sun.elevation - elevation) + (side ? 0.0 : 1.0);
            if (miss < best) {
                best = miss;
                out = lon;
            }
        }
        return out;
    }

    /// Moves the universe clock forward until the solar time at `up` is `hours` (ADR 0047's skip, before the first
    /// step: every rail, the weather and the sky are functions of the tick).
    void skip_to_local_time(const dvec3& up, double hours) {
        auto* clock = universe_entity_.is_valid() ? universe_entity_.try_get_mut<vs::UniverseClock>() : nullptr;
        if (clock == nullptr) {
            return;
        }
        const std::int64_t tick = universe_->tick();
        constexpr std::int64_t hour = 3600 * vs::ticks_per_second;
        const double now = universe_->local_sun(body_->index, up, tick).local_solar_time;
        double rate = universe_->local_sun(body_->index, up, tick + hour).local_solar_time - now;
        rate = rate <= 0.0 ? rate + 24.0 : rate;  // local hours per hour
        double ahead = hours - now;
        ahead = ahead < 0.0 ? ahead + 24.0 : ahead;
        const auto skip = static_cast<std::int64_t>(std::nearbyint(ahead / rate * static_cast<double>(hour)));
        clock->tick += skip;
        universe_entity_.modified<vs::UniverseClock>();
        veach::log::info("slice", "the clock skips {:.1f} h ahead to {:.1f} h local time", ahead / rate, hours);
    }

    /// Moves the site for the bookmarks (Slice::site, latitude, longitude, local_time); "auto" keeps choose_site's.
    void place_site(veach::World world, const Slice& o) {
        const std::string& what = o.site;
        const bool timed = o.local_time >= 0.0 && o.local_time <= 24.0;
        if (what == "auto" && !timed && !(o.sun_elevation >= -90.0 && o.sun_elevation <= 90.0)) {
            return;
        }
        const std::int64_t tick = universe_->tick();
        double lat = o.latitude * deg;
        double lon = o.longitude * deg;
        double canyon_size = 0.0;
        // "river" and "lake" near `latitude`, `longitude` when given (else the widest river, the deepest lake).
        const std::optional<dvec3> asked =
            o.latitude != 0.0 || o.longitude != 0.0 ? std::optional<dvec3>(vs::local_frame(lat, lon).up) : std::nullopt;
        if (what == "auto" || (what == "coast" && o.latitude == 0.0 && o.longitude == 0.0)) {
            lat = dmath::asin(std::clamp(site_up_.y, -1.0, 1.0));
            lon = dmath::atan2(-site_up_.z, site_up_.x);
        } else if (what == "canyon") {
            const auto planet = universe_->planet(body_->index);
            const auto regions = planet ? planet->erosion_regions() : std::span<const vs::ErosionRegionInfo>{};
            if (regions.empty()) {
                veach::log::warn("slice", "site 'canyon': {} has no eroded region; the default site", body_->name);
                return;
            }
            const auto canyon = std::ranges::find_if(
                regions, [](const vs::ErosionRegionInfo& r) { return r.name.find("canyon") != std::string::npos; });
            const vs::ErosionRegionInfo& r = canyon != regions.end() ? *canyon : regions.front();
            lat = r.latitude_deg * deg;
            lon = r.longitude_deg * deg;
            canyon_size = r.size_m;
        } else if (what == "river" || what == "lake") {
            if (const auto bank = water_site(what == "lake", asked)) {
                lat = dmath::asin(std::clamp(bank->first.y, -1.0, 1.0));
                lon = dmath::atan2(-bank->first.z, bank->first.x);
            }
        } else if (what == "aurora") {
            // The pole in night: the one whose 70° circle has the lower sun at local midnight.
            lat = 70.0 * deg;
            const auto midnight = [&](double latitude) {
                const double l0 =
                    universe_->local_sun(body_->index, vs::local_frame(latitude, 0.0).up, tick).local_solar_time;
                return universe_->local_sun(body_->index, vs::local_frame(latitude, -l0 * 15.0 * deg).up, tick)
                    .elevation;
            };
            if (midnight(-lat) < midnight(lat)) {
                lat = -lat;
            }
        }
        const double local_time = timed ? o.local_time : (what == "aurora" ? 0.0 : -1.0);
        if (what == "canyon" || what == "place" || what == "river" || what == "lake") {
            // A fixed place: the clock skips ahead to the local time asked (10:00 by default) instead.
            skip_to_local_time(vs::local_frame(lat, lon).up, timed ? o.local_time : 10.0);
        } else if (o.sun_elevation >= -90.0 && o.sun_elevation <= 90.0) {
            lon = longitude_for_sun(lat, o.sun_elevation * deg, o.sun_elevation >= -6.0);
        } else if (local_time >= 0.0) {
            const double now = universe_->local_sun(body_->index, vs::local_frame(lat, lon).up, tick).local_solar_time;
            lon += (local_time - now) * 15.0 * deg;
        }
        dvec3 up = vs::local_frame(lat, lon).up;
        std::optional<dvec3> facing;
        if (what == "rain" || what == "snow") {
            // Now, or the first of the next 60 days (every 36 hours) when it does: the clock skips there.
            constexpr std::int64_t later = 36 * 3600 * vs::ticks_per_second;
            // In daylight if it falls in daylight on any of those days.
            std::optional<dvec3> found;
            int k = 0;
            for (const bool lit_only : {true, false}) {
                for (k = 0; k < 40 && !found; ++k) {
                    found = weather_site(world, what, tick + k * later, lit_only);
                }
                if (found) {
                    break;
                }
            }
            if (!found) {
                veach::log::warn("slice", "site '{}': none falls on land in the next 60 days; the default site", what);
                return;
            }
            if (k > 1) {
                if (auto* clock = universe_entity_.try_get_mut<vs::UniverseClock>()) {
                    clock->tick += (k - 1) * later;
                    universe_entity_.modified<vs::UniverseClock>();
                    veach::log::info("slice", "the clock skips {} hours ahead, to where {} falls", (k - 1) * 36, what);
                }
            }
            up = *found;
        } else if (what == "canyon") {
            const auto rim = rim_near(up, canyon_size);
            up = rim.first;
            facing = rim.second;
        } else if (what == "river" || what == "lake") {
            const auto bank = water_site(what == "lake", asked);
            if (!bank) {
                veach::log::warn("slice", "site '{}': {} has no inland water; the default site", what, body_->name);
                return;
            }
            up = bank->first;
            facing = bank->second;
        } else if (what == "coast") {
            const auto shore = coast_near(up);
            if (!shore) {
                veach::log::warn("slice", "site 'coast': no shore within 20 degrees; the default site");
                return;
            }
            up = shore->first;
            facing = shore->second;
        }
        if (!facing) {
            up = flattest_near(up * body_->radius, what == "canyon" ? 60.0 : 40.0);
        }
        if (!dry(up)) {
            // At sea: the nearest land instead, 50 m inland.
            if (const auto land = coast_near(up)) {
                up = land->first;
            }
        }
        const vs::LocalFrame f = frame_at(up);
        site_up_ = up;
        site_east_ = f.east;
        if (facing) {
            const dvec3 toward = *facing - up * math::dot(*facing, up);
            if (length(toward) > 1e-9) {
                site_east_ = unit(toward);  // the craft faces the sea
            }
        }
        site_ = up * ground_radius(up);
        site_slope_ = slope_at(f);
        const vs::UniverseWorld::LocalSun sun = universe_->local_sun(body_->index, up, tick);
        veach::log::info("slice", "site '{}': {:.3f}° {:.3f}°, local solar time {}, sun {:.1f}° up", what,
                         sun.latitude / deg, sun.longitude / deg, clock_text(sun.local_solar_time),
                         sun.elevation / deg);
    }

    // ---- Time warp (ADR 0047, ADR 0125) -----------------------------------------------------------------------

    /// The warp keys move the request a rung; the limit follows what the player is doing (at rest, on foot or in a
    /// bound orbit above the air the world may warp; flying keeps real time); a craft coasting in orbit rides its
    /// two-body ellipse for the extra ticks, so it keeps pace with the rails.
    void time_warp(const Controls& c) {
        const bool up = c.warp_up && !last_warp_up_;
        const bool down = c.warp_down && !last_warp_down_;
        last_warp_up_ = c.warp_up;
        last_warp_down_ = c.warp_down;
        const vs::TimeWarp* now = universe_entity_.is_valid() ? universe_entity_.try_get<vs::TimeWarp>() : nullptr;
        if (now == nullptr) {
            return;
        }
        vs::TimeWarp warp = *now;
        if (up) {
            warp.requested = vs::warp_step(warp.requested, 1, warp_top);
        }
        if (down) {
            warp.requested = vs::warp_step(warp.requested, -1, warp_top);
        }
        const bool thrusting = !on_foot_ && (c.lift != 0 || c.right != 0 || c.forward != 0 || c.travel);
        const bool coasting = !on_foot_ && craft_scene_ == vs::FlightScene::free_flight &&
                              craft_frame_ == vs::FlightFrame::inertial && fixed(c.engine) <= 0.5 && !c.orbit &&
                              !thrusting;
        std::int64_t limit = warp_top;
        std::string why;
        const bool resting = craft_scene_ == vs::FlightScene::surface && fixed(c.engine) <= 0.5 &&
                             length(craft_body().v) < 2.0 &&
                             length(craft_body().r) - craft_ground_ - craft_half_.y < 2.0;
        if (on_foot_ || landed_ || resting) {
            // At rest: the pilot walks in real time while the world runs fast (a gusty wind may rock the craft).
        } else if (coasting) {
            const Kin k = craft_kin();
            const vs::Conic orbit = vs::conic_of({.position = k.r, .velocity = k.v}, body_->gm);
            if (!orbit.bound()) {
                limit = 1;
                why = "escaping";
            } else if (orbit.periapsis - body_->radius < bands_.inertial_above) {
                limit = 1;
                why = "orbit dips into the air";
            }
        } else {
            limit = 1;
            why = fixed(c.engine) > 0.5 || c.orbit || thrusting ? "flying" : "not at rest";
        }
        warp.limit = limit;
        warp.limited_by = warp.requested > limit ? why : "";
        if (now->requested != warp.requested || now->limit != warp.limit || now->limited_by != warp.limited_by) {
            universe_entity_.set(warp);
        }
        const std::int64_t rate = vs::warp_rate(warp);
        if (rate > 1 && coasting) {
            rails(static_cast<double>(rate - 1) * dt);
        }
    }

    /// Moves the coasting craft `seconds` along its two-body ellipse about home (the physics step adds the last
    /// 1/60 s).
    void rails(double seconds) {
        const ph::BodyMotion m = physics_->motion(craft_);
        const auto next = vs::propagate_two_body({.position = m.position, .velocity = m.velocity}, body_->gm, seconds);
        if (!next) {
            return;
        }
        if (auto moved = physics_->transfer(
                craft_, flight_, {.position = next->position, .velocity = next->velocity, .rotation = m.rotation},
                {.recenter = true});
            !moved) {
            veach::log::error("slice", moved.error());
        }
    }

    // ---- Tick-boundary moves ---------------------------------------------------------------------------------

    void boundary() {
        if (on_foot_) {
            return;
        }
        const vs::Orientation o = orientation();
        const Kin kb = craft_body();
        const double altitude = length(kb.r) - body_->radius;
        const double height = length(kb.r) - craft_ground_ - craft_half_.y;
        switch (vs::decide_handoff(bands_, craft_frame_, craft_scene_, altitude, height)) {
            case vs::Handoff::to_body_fixed:
                move_craft(vs::FlightScene::free_flight, vs::FlightFrame::body_fixed, "inertial -> body-fixed", o);
                break;
            case vs::Handoff::to_inertial:
                move_craft(vs::FlightScene::free_flight, vs::FlightFrame::inertial, "body-fixed -> inertial", o);
                break;
            case vs::Handoff::to_surface:
                move_craft(vs::FlightScene::surface, vs::FlightFrame::body_fixed, "free flight -> surface scene", o);
                break;
            case vs::Handoff::to_free_flight:
                move_craft(vs::FlightScene::free_flight, vs::FlightFrame::body_fixed, "surface scene -> free flight",
                           o);
                break;
            case vs::Handoff::none: break;
        }
        if (craft_scene_ == vs::FlightScene::free_flight) {
            const ph::BodyState s = physics_->state(craft_);
            if (length(s.position) > flight_recenter_distance ||
                length(dvec3(s.linear_velocity)) > flight_recenter_speed) {
                physics_->recenter(flight_, craft_);
                ++recenters_;
            }
        }
    }

    /// Moves the craft into `scene` with its frame becoming `frame`, converting pose and velocity in double through
    /// the body's orientation at this tick (ADR 0045's handoff, as SP-13 measured it).
    void move_craft(vs::FlightScene scene, vs::FlightFrame frame, std::string_view what, const vs::Orientation& o) {
        const ph::BodyMotion m = physics_->motion(craft_);
        const Kin before{m.position, m.velocity};
        Kin kb = to_body(craft_frame_, before, o);
        double speed = length(kb.v);
        if (scene == vs::FlightScene::surface && speed > bands_.surface_entry_speed) {
            // No continuous collision detection yet: nothing enters the surface scene faster than this (ADR 0080).
            veach::log::warn("slice", "the craft reached the surface scene at {:.1f} m/s; slowed to {:.0f} m/s", speed,
                             bands_.surface_entry_speed);
            kb.v *= bands_.surface_entry_speed / speed;
            speed = bands_.surface_entry_speed;
        }
        const Kin target = from_body(frame, kb, o);
        const dquat local = steering_ ? steer_.attitude : heading_.rotation();
        const dquat rotation = frame == vs::FlightFrame::inertial ? quat_of(o) * local : local;
        ph::TransferOptions options;
        if (scene == vs::FlightScene::free_flight) {
            options.frame = scene_frame(frame);
            options.recenter = true;
        }
        if (scene == vs::FlightScene::surface) {
            anchor_surface(target.r, false);  // landing far from the anchor (a moon, a long flight): re-anchored
        }
        const ph::SceneId dest = scene == vs::FlightScene::surface ? surface_ : flight_;
        if (auto moved = physics_->transfer(
                craft_, dest, {.position = target.r, .velocity = target.v, .rotation = rotation}, options);
            !moved) {
            veach::log::error("slice", moved.error());
            return;
        }
        craft_scene_ = scene;
        craft_frame_ = frame;
        const Kin after = to_body(frame, craft_kin(), o);
        veach::log::info("slice",
                         "handoff {} at {:.1f} m altitude, {:.2f} m/s surface-relative: |dv| {:.3g} m/s, |dx| "
                         "{:.3g} m",
                         what, length(kb.r) - body_->radius, speed, length(after.v - kb.v), length(after.r - kb.r));
        ++handoffs_;
    }

    // ---- The character and the dig ---------------------------------------------------------------------------

    void get_out(veach::World world) {
        const Kin kb = craft_body();
        const dvec3 up = unit(kb.r);
        const dvec3 side = kb.r + heading_.right() * exit_offset_;
        const dvec3 feet = unit(side) * ground_radius(side);
        walker_heading_ = vs::transport({.up = up, .forward = heading_.forward}, unit(feet), 1.0, 0.0);
        const dvec3 origin = physics_->origin_at(surface_);
        auto shape = ph::Shape::offset(ph::Shape::capsule(0.6f, 0.3f), math::vec3(0.0f, 0.9f, 0.0f));
        auto id = shape ? physics_->add_character(surface_, {.shape = *shape,
                                                             .max_slope = static_cast<float>(50.0 * deg),
                                                             .position = feet + walker_heading_.up * 0.3 - origin,
                                                             .rotation = walker_heading_.rotation(),
                                                             .up = walker_heading_.up})
                        : veach::Result<ph::CharacterId>(std::unexpected(shape.error()));
        if (!id) {
            veach::log::error("slice", id.error());
            return;
        }
        walker_ = *id;
        on_foot_ = true;
        exit_point_ = feet;
        view_heading_ = walker_heading_;  // the camera behind the pilot, looking where the craft looked
        look_yaw_ = 0.0;
        if (const vs::Boardable* b = craft_entity_.try_get<vs::Boardable>()) {
            craft_entity_.set(vs::Boardable{.reach = b->reach, .occupied = false});
        }
        pilot_entity_.child_of(fixed_);
        if (pilot_mesh_.is_valid()) {
            pilot_entity_.set(veach::RuntimeMeshInstance{pilot_mesh_});
        }
        pilot_hidden_ = false;
        pilot_entity_.set(veach::GrassInteractor{.radius_m = 0.55f, .strength = 0.95f, .reach_m = 1.4f});
        veach::log::info("slice", "the pilot gets out {:.1f} m right of the craft", exit_offset_);
        static_cast<void>(world);
    }

    /// The pilot stands within the craft's Boardable reach.
    [[nodiscard]] bool within_reach() const {
        if (!on_foot_ || craft_scene_ != vs::FlightScene::surface) {
            return false;
        }
        const vs::Boardable* b = craft_entity_.try_get<vs::Boardable>();
        const double reach = b != nullptr ? b->reach : vs::Boardable{}.reach;
        return length(walker_body().r - craft_body().r) <= reach;
    }

    /// Back into the craft: the character goes, the controls and the camera return to the craft.
    void get_in() {
        physics_->remove_character(walker_);
        walker_ = {};
        on_foot_ = false;
        look_yaw_ = 0.0;
        pilot_entity_.remove<veach::RuntimeMeshInstance>();
        pilot_entity_.remove<veach::GrassInteractor>();
        craft_entity_.set(vs::Boardable{.reach = craft_entity_.get<vs::Boardable>().reach, .occupied = true});
        veach::log::info("slice", "the pilot gets back into the craft");
    }

    [[nodiscard]] Kin walker_body() const {
        const ph::CharacterState s = physics_->character(walker_);
        return {physics_->origin_at(surface_) + s.position, dvec3(s.linear_velocity)};
    }

    void dig(veach::World world) {
        const Kin k = walker_body();
        if (digs_ > 0 && length(k.r + walker_heading_.forward * dig_ahead - dig_center_) > hole_reach) {
            hole_digs_ = 0;  // walked away from the last hole: a new one here
        }
        const double depth = 0.5 + 0.8 * static_cast<double>(hole_digs_ % dig_count);
        if (hole_digs_ == 0) {
            dig_center_ = k.r + walker_heading_.forward * dig_ahead;
            dig_ground_ = ground_radius(dig_center_);
        }
        const dvec3 n = unit(dig_center_);
        const dvec3 c = n * (dig_ground_ - depth);
        vx::BrushOp op{.kind = vx::BrushKind::subtract,
                       .center_mm = {static_cast<std::int64_t>(std::nearbyint(c.x * 1000.0)),
                                     static_cast<std::int64_t>(std::nearbyint(c.y * 1000.0)),
                                     static_cast<std::int64_t>(std::nearbyint(c.z * 1000.0))},
                       .radius_mm = dig_radius_mm,
                       .tick = static_cast<std::uint64_t>(universe_->tick())};
        auto& jobs = veach::services(world).get<veach::JobSystem>();
        auto r = terrain_->apply(op, jobs);
        if (!r) {
            veach::log::error("slice", r.error());
            return;
        }
        ++digs_;
        ++hole_digs_;
        veach::log::info("slice",
                         "dig {}: {:.1f} m sphere {:.1f} m under the ground, {} LOD0 chunks changed, edits hash "
                         "{:016x}",
                         digs_, dig_radius_mm * 1e-3, depth, r->changed.size(), terrain_->edits().hash());
    }

    /// The pilot's CharacterControl (its defaults without one).
    [[nodiscard]] vs::CharacterControl character_control() const {
        const vs::CharacterControl* c = pilot_entity_.try_get<vs::CharacterControl>();
        return c != nullptr ? *c : vs::CharacterControl{};
    }

    /// Third person (space::walk): W/S/A/D or the left stick along the view, the pilot turning to face the walk; Q/E,
    /// the right stick and the mouse turn the view; Shift runs, Space jumps.
    void walk() {
        const Kin k = walker_body();
        const ph::CharacterState state = physics_->character(walker_);
        const vs::WalkStep step = vs::walk(character_control(), view_heading_, walker_heading_, unit(k.r), up_alpha_,
                                           {.forward = fixed(controls_.forward),
                                            .right = fixed(controls_.right),
                                            .turn = fixed(controls_.yaw),
                                            .look = fixed(controls_.look),
                                            .run = controls_.boost,
                                            .jump = jump_edge_},
                                           state.ground == ph::GroundState::on_ground, dt);
        view_heading_ = step.view;
        walker_heading_ = step.facing;
        if (step.jumped) {
            ++jumps_;
        }
        physics_->set_input(walker_,
                            {.up = walker_heading_.up, .rotation = walker_heading_.rotation(), .move = step.move});
    }

    // ---- Flight ----------------------------------------------------------------------------------------------

    void fly() {
        if (const vs::FlightAssist* assist = craft_entity_.try_get<vs::FlightAssist>()) {
            params_ = assist->params();
            governor_ = assist->governor();
            pitch_rate_ = assist->pitch_rate > 0.0 ? assist->pitch_rate : assist->yaw_rate;
        }
        const vs::Orientation o = orientation();
        const Kin kb = craft_body();
        const double altitude = length(kb.r) - body_->radius;
        const double height = length(kb.r) - craft_ground_ - craft_half_.y;
        const double yaw = on_foot_ ? 0.0 : fixed(controls_.yaw) * params_.yaw_rate * dt;
        // Up follows gravity, and the ground's slope when the craft settles onto it (low and slow): a landed ship
        // stands on all its feet on a hillside instead of on its downhill hull, and stays so while the pilot is out.
        dvec3 target_up = unit(kb.r);
        if (craft_scene_ == vs::FlightScene::surface) {
            const double settle =
                std::clamp((6.0 - height) / 4.0, 0.0, 1.0) * std::clamp((5.0 - length(kb.v)) / 3.0, 0.0, 1.0);
            if (settle > 0.0) {
                target_up = unit(target_up * (1.0 - settle) + ground_normal(kb.r) * settle);
            }
        }
        sync_steer();
        vs::FlightControls fc;
        vs::FlightState state;
        if (steering_) {
            steer_step(kb, altitude, height, target_up, fc, state);
        } else {
            heading_ = vs::transport(heading_, target_up, up_alpha_, yaw);
            // The nose: pitched by T/G coasting above the air (the direct thrust's axes), levelled by the assist
            // anywhere else. Exactly 0 unless pitched, so the craft's rotation is the heading's.
            const bool coast = !on_foot_ && altitude > top_ && fixed(controls_.engine) <= 0.5 && !controls_.orbit;
            if (coast) {
                pitch_ = std::clamp(pitch_ + fixed(controls_.pitch) * pitch_rate_ * dt, -0.5 * pi, 0.5 * pi);
            } else if (pitch_ != 0.0) {
                pitch_ -= pitch_ * level_alpha_;
                pitch_ = std::abs(pitch_) < 1e-4 ? 0.0 : pitch_;
            }
            fc = {.lift = on_foot_ ? 0.0 : fixed(controls_.lift),
                  .right = on_foot_ ? 0.0 : fixed(controls_.right),
                  .forward = on_foot_ ? 0.0 : fixed(controls_.forward),
                  .yaw = 0.0,
                  .engine = on_foot_ ? 0.0 : fixed(controls_.engine),
                  .boost = !on_foot_ && controls_.boost ? 1.0 : 0.0,
                  .orbit = !on_foot_ && controls_.orbit ? 1.0 : 0.0};
            state = {.position = kb.r,
                     .velocity = kb.v,
                     .heading = heading_,
                     .altitude = altitude,
                     .height = height,
                     .gravity = vs::gravity(*body_, kb.r),
                     .spin = omega_b(),
                     .pitch = pitch_};
        }
        command_ = vs::fly(governor_, params_, fc, state, top_);
        if (!on_foot_ && controls_.travel) {
            travel(state, fc);
        }
        // The air's drag against the canonical wind (ADR 0059; VCH-154): a force on the craft, not part of the
        // assist's command, so gusts buffet it and a steady wind drifts it by what the assist leaves.
        air_ = weather_->air(body_->index, kb.r, height, universe_->tick());
        const dvec3 drag = vs::drag_force(params_, air_.density, kb.v, air_.wind);
        if (command_.engine && command_.cruise && craft_scene_ == vs::FlightScene::free_flight) {
            // The cruise drive is kinematic: the scene moves with the commanded velocity, the craft rests in it.
            const Kin target = from_body(craft_frame_, {kb.r, command_.velocity}, o);
            physics_->set_origin(flight_, craft_kin().r, target.v);
            physics_->set_linear_velocity(craft_, dvec3(0.0));
        } else {
            const dvec3 force =
                (command_.engine || command_.thrust ? command_.acceleration * craft_mass_ : dvec3(0.0)) + drag;
            if (force != dvec3(0.0)) {
                physics_->add_force(craft_, craft_frame_ == vs::FlightFrame::inertial ? o.to_system(force) : force);
            }
        }
        physics_->set_rotation(
            craft_, craft_frame_ == vs::FlightFrame::inertial ? quat_of(o) * craft_rotation() : craft_rotation());
        // Landed: in the surface scene, engine off, at rest on the ground, or a second at rest on anything (a boulder's
        // collider holds it over the terrain).
        const bool was = landed_;
        const bool still = craft_scene_ == vs::FlightScene::surface && !command_.engine && length(kb.v) < 0.3;
        rest_steps_ = still ? rest_steps_ + 1 : 0;
        landed_ = still && (height < 1.0 || (rest_steps_ >= 60 && height < 8.0));
        if (landed_ && !was && landed_since_ < 0) {
            landed_since_ = steps_;
        }
    }

    /// FlightSteer on the craft turns steering on or off (Luau, MCP, Slice::flight): the attitude carries over.
    void sync_steer() {
        const vs::FlightSteer* fs = craft_entity_.is_valid() ? craft_entity_.try_get<vs::FlightSteer>() : nullptr;
        const bool want = fs != nullptr && fs->enabled;
        if (want && !steering_) {
            steer_ = {};
            steer_.attitude = craft_rotation();
            steer_.aim = vs::attitude_axes(steer_.attitude).forward;
            engine_on_ = command_.engine;
            touch_steps_ = 0;
            pitch_ = 0.0;
        } else if (!want && steering_) {
            pitch_ = 0.0;  // the heading assist levels the craft from here (heading_ followed the nose)
        }
        steering_ = want;
    }

    /// One step of steered flight (FlightSteer, VCH-229): the engine latch, the throttle lever and the reticle, the
    /// attitude, and the assist's controls along the craft's own axes. Coupled flight: the assist flies the nose's
    /// way at the throttle's share of the cap; drift holds the velocity instead, W/S/R/F/A/D burning on it.
    void steer_step(const Kin& kb, double altitude, double height, const dvec3& target_up, vs::FlightControls& fc,
                    vs::FlightState& state) {
        const vs::FlightSteer fs = craft_entity_.get<vs::FlightSteer>();
        const vs::FlightAssist assist =
            craft_entity_.has<vs::FlightAssist>() ? craft_entity_.get<vs::FlightAssist>() : vs::FlightAssist{};
        const bool above = altitude > top_;
        const double throttle_in = on_foot_ ? 0.0 : fixed(controls_.forward);
        double rise = on_foot_ ? 0.0 : fixed(controls_.rise);
        const double strafe = on_foot_ ? 0.0 : fixed(controls_.strafe);
        if (!on_foot_ && engine_toggle_edge_) {
            engine_on_ = !engine_on_;
        }
        if (!on_foot_ && !engine_on_ && !above && (rise > 0.0 || throttle_in > 0.0)) {
            engine_on_ = true;  // R or W starts it under the air (above, they burn: coasting's direct thrust)
        }
        if (on_foot_) {
            engine_on_ = false;
        }
        // Touchdown: on the ground, slow, nothing asked for half a second: the engine stops and the craft lands.
        const double speed = length(kb.v);
        if (engine_on_ && craft_scene_ == vs::FlightScene::surface && height < 1.0 && speed < 0.5 && rise <= 0.0 &&
            throttle_in <= 0.0 && steer_.throttle <= 0.02) {
            if (++touch_steps_ >= 30) {
                engine_on_ = false;
                steer_.throttle = 0.0;
            }
        } else {
            touch_steps_ = 0;
        }
        // Pushed forward on the ground, it lifts clear first.
        if (engine_on_ && height < 3.0 && steer_.throttle > 0.05 && rise == 0.0) {
            rise = 0.5;
        }
        const bool grounded = landed_ || (!engine_on_ && craft_scene_ == vs::FlightScene::surface && height < 2.0);
        steer_level_ = grounded ? 1.0 : vs::steer_level(fs, height);
        steer_turn_ = !grounded && !on_foot_;
        const vs::Heading before = vs::attitude_axes(steer_.attitude);
        // Drift: the velocity latched when it is pressed, then changed only by burns along the craft's axes.
        const bool drift = !on_foot_ && engine_on_ && controls_.drift;
        if (drift && !steer_.drift) {
            steer_.drift_velocity = kb.v;
        }
        steer_.drift = drift;
        if (drift) {
            const auto& m = params_.axis_acceleration;
            const bool axes = params_.per_axis();
            const auto push = [&](double in, std::size_t plus, std::size_t minus) {
                const double a = axes ? (in >= 0.0 ? m.at(plus) : m.at(minus)) : params_.max_acceleration;
                return in * a * dt;
            };
            steer_.drift_velocity += before.forward * push(throttle_in, 4, 5) + before.up * push(rise, 2, 3) +
                                     before.right() * push(fs.roll_on_strafe ? 0.0 : strafe, 0, 1);
        }
        vs::SteerInput in;
        in.aim_yaw = fixed(controls_.aim_yaw) * fs.mouse_scale + fixed(controls_.stick_yaw) * fs.aim_rate * dt;
        in.aim_pitch = fixed(controls_.aim_pitch) * fs.mouse_scale + fixed(controls_.stick_pitch) * fs.aim_rate * dt;
        in.roll = std::clamp(fixed(controls_.roll) + (fs.roll_on_strafe ? strafe : 0.0), -1.0, 1.0);
        in.throttle = drift || (above && !engine_on_) ? 0.0 : throttle_in;
        in.turn = steer_turn_;
        if (on_foot_) {
            in = {.turn = false};
        }
        steer_ = vs::steer(fs, vs::steer_rates(fs, assist), steer_, in, target_up, steer_level_, dt);
        const vs::Heading axes = vs::attitude_axes(steer_.attitude);
        // The level heading follows the nose's bearing (the readout, the camera's hold, getting out).
        heading_ = vs::transport(heading_, target_up, up_alpha_, 0.0);
        const dvec3 flat = axes.forward - heading_.up * math::dot(axes.forward, heading_.up);
        if (math::dot(flat, flat) > 1e-6) {
            heading_.forward = unit(flat);
        }
        pitch_ = 0.0;
        const bool coast = above && !engine_on_;
        // The lever at its stop, S held backs up.
        const double forward = steer_.throttle <= 0.0 && throttle_in < 0.0 ? throttle_in * fs.reverse : steer_.throttle;
        fc = {.lift = rise,
              .right = fs.roll_on_strafe ? 0.0 : strafe,
              .forward = coast ? throttle_in : forward,
              .yaw = 0.0,
              .engine = engine_on_ ? 1.0 : 0.0,
              .boost = !on_foot_ && controls_.boost ? 1.0 : 0.0,
              .orbit = !on_foot_ && controls_.orbit ? 1.0 : 0.0,
              .hold = drift,
              .hold_velocity = steer_.drift_velocity};
        state = {.position = kb.r,
                 .velocity = kb.v,
                 .heading = axes,
                 .altitude = altitude,
                 .height = height,
                 .gravity = vs::gravity(*body_, kb.r),
                 .spin = omega_b(),
                 .pitch = 0.0,
                 .vertical = unit(kb.r)};
    }

    /// The craft's attitude: the steered one, or the heading's pitched about its right by pitch_ (nose up).
    [[nodiscard]] dquat craft_rotation() const {
        if (steering_) {
            return steer_.attitude;
        }
        if (pitch_ == 0.0) {
            return heading_.rotation();
        }
        const dquat p(dmath::cos(0.5 * pitch_), dmath::sin(0.5 * pitch_), 0.0, 0.0);
        return math::normalize(heading_.rotation() * p);
    }

    /// The scatter's colliders (trees, boulders, large rocks) along the craft's and the pilot's paths in the surface
    /// scene, by the frame's ScatterCollision: canonical, before the physics step.
    void scatter_colliders() {
        if (scatter_ == nullptr) {
            return;
        }
        std::vector<veach::ScatterProbe> probes;
        if (craft_scene_ == vs::FlightScene::surface) {
            const Kin kb = craft_body();
            probes.push_back({.position = kb.r, .velocity = kb.v});
        }
        if (on_foot_) {
            const Kin k = walker_body();
            probes.push_back({.position = k.r, .velocity = k.v});
        }
        if (probes.empty() && scatter_colliders_ == 0) {
            return;
        }
        const double begin = veach::clock::now_seconds();  // statistics only, never fed back
        const veach::ScatterColliderStats s = scatter_->update_colliders(fixed_, *physics_, surface_, probes);
        const double ms = (veach::clock::now_seconds() - begin) * 1e3;
        scatter_colliders_ = s.colliders;
        scatter_most_ = std::max(scatter_most_, s.colliders);
        scatter_cells_placed_ += s.cells_placed;
        scatter_ms_ += ms;
        scatter_ms_max_ = std::max(scatter_ms_max_, ms);
        ++scatter_steps_;
    }

    /// The scatter colliders' cost so far, for the log (wall clock: statistics only).
    void log_scatter_cost() const {
        veach::log::info("slice",
                         "scatter colliders: {} steps, {:.3f} ms a step on average, {:.2f} ms at most, {} cells placed "
                         "for them, up to {} colliders",
                         scatter_steps_, scatter_steps_ > 0 ? scatter_ms_ / static_cast<double>(scatter_steps_) : 0.0,
                         scatter_ms_max_, scatter_cells_placed_, scatter_most_);
    }

    void update_colliders(veach::World world) {
        std::vector<vx::ColliderProbe> probes;
        const auto probe = [&](const Kin& k) {
            probes.push_back({.position_m = {k.r.x, k.r.y, k.r.z}, .velocity_m_s = {k.v.x, k.v.y, k.v.z}});
        };
        const Kin kb = craft_body();
        const double height = length(kb.r) - craft_ground_ - craft_half_.y;
        auto& jobs = veach::services(world).get<veach::JobSystem>();
        if (craft_frame_ == vs::FlightFrame::body_fixed && height < probe_height) {
            probe(kb);
        } else if (craft_frame_ == vs::FlightFrame::body_fixed && height < 3.0 * probe_height && !on_foot_) {
            // Not probing yet but about to: its first colliders meshed ahead (a cache: no result changes).
            const std::array<vx::ColliderProbe, 1> ahead{
                {{.position_m = {kb.r.x, kb.r.y, kb.r.z}, .velocity_m_s = {kb.v.x, kb.v.y, kb.v.z}}}};
            terrain_->prefetch_colliders(ahead, jobs);
        }
        if (on_foot_) {
            probe(walker_body());
        }
        const vx::ColliderStats s =
            terrain_->update_colliders(probes, static_cast<std::uint64_t>(physics_->tick()), jobs);
        collider_installs_ += s.installed;
        last_probes_ = std::move(probes);
    }

    // ---- Input -----------------------------------------------------------------------------------------------

    [[nodiscard]] static Controls read_controls(const veach::World& world) {
        const auto axis = [&](std::size_t i) {
            return veach::quantize_axis(static_cast<double>(veach::axis_value(world, axis_actions.at(i).name)));
        };
        const auto down = [&](const ButtonAction& a) {
            return veach::action_down(world, a.name) ? 1.0 : 0.0;
        };
        const auto steer = [&](std::size_t i) {
            return static_cast<double>(veach::axis_value(world, steer_axes.at(i).name));
        };
        // The mouse and J/L, as the view's turn on foot (radians; positive turns left).
        const double look = static_cast<double>(veach::axis_value(world, "slice_look_x")) +
                            (down(look_right_action) - down(look_left_action)) * 1.5 * dt;
        return {.lift = axis(0),
                .right = axis(1),
                .forward = axis(2),
                .yaw = axis(3),
                .engine = axis(4),
                .look = veach::quantize_axis(-look),
                .pitch = veach::quantize_axis(down(pitch_up_action) - down(pitch_down_action)),
                .exit = veach::action_down(world, exit_action.name),
                .dig = veach::action_down(world, dig_action.name),
                .boost = veach::action_down(world, boost_action.name),
                .orbit = veach::action_down(world, orbit_action.name),
                .warp_up = veach::action_down(world, warp_up_action.name),
                .warp_down = veach::action_down(world, warp_down_action.name),
                .jump = veach::action_down(world, jump_action.name),
                .travel = veach::action_down(world, travel_action.name),
                .aim_yaw = veach::quantize_axis(-static_cast<double>(veach::axis_value(world, "slice_look_x"))),
                .aim_pitch = veach::quantize_axis(static_cast<double>(veach::axis_value(world, "slice_look_y"))),
                .stick_yaw = veach::quantize_axis(-steer(4)),
                .stick_pitch = veach::quantize_axis(steer(5)),
                .roll = veach::quantize_axis(steer(0)),
                .strafe = veach::quantize_axis(steer(1)),
                .rise = veach::quantize_axis(std::clamp(steer(2) - steer(3), -1.0, 1.0)),
                .drift = veach::action_down(world, drift_action.name),
                .engine_toggle = veach::action_down(world, engine_toggle_action.name)};
    }

    // ---- Output ----------------------------------------------------------------------------------------------

    void write_entities(veach::World world) {
        const vs::Orientation o = universe_->orientation(body_->index, universe_->tick());
        const veach::Entity frame = frame_entity(craft_frame_);
        if (craft_entity_.parent() != frame) {
            craft_entity_.child_of(frame);
        }
        const ph::BodyMotion m = physics_->motion(craft_);
        craft_entity_.set(veach::Transform{.translation = m.position, .rotation = math::quat(m.rotation)});
        Kin subject = craft_body();
        vs::Heading h = heading_;
        if (on_foot_) {
            const Kin k = walker_body();
            pilot_entity_.set(veach::Transform{.translation = k.r, .rotation = math::quat(walker_heading_.rotation())});
            subject = k;
            h = walker_heading_;
        }
        // The camera: around the craft while coasting in orbit (the mouse looks around it; V or the demo: a wide view
        // of the planet), a chase view in flight, third person on foot (the view the walk follows; looking down into
        // the hole once there is one).
        dvec3 eye{0.0}, look{0.0}, up_hint{0.0};
        veach::Entity camera_frame = fixed_;
        // Steering, the chase camera stays behind the craft in orbit too (the mouse turns the craft); V still swaps
        // in the wide view.
        const bool coast_view = !on_foot_ && !command_.engine && craft_scene_ == vs::FlightScene::free_flight &&
                                craft_frame_ == vs::FlightFrame::inertial && (!steering_ || wide_view_ || autopilot_);
        bool steer_view = false;
        bool foot_view = false;  ///< third person on foot: the arm keeps its distance from the character
        if (coast_view && (wide_view_ || autopilot_)) {
            camera_frame = inertial_;
            const dvec3 star = sun_direction_inertial();
            const dvec3 y{0.0, 1.0, 0.0};
            dvec3 side = math::cross(y, star);
            side = length(side) > 1e-6 ? unit(side) : dvec3(1.0, 0.0, 0.0);
            const dvec3 d = unit(side * dmath::cos(35.0 * deg) + star * dmath::sin(35.0 * deg) + y * 0.35);
            eye = d * (body_->radius * 3.4);
            look = dvec3(0.0);
            up_hint = y;
        } else {
            const dvec3 up = unit(subject.r);
            // The player turns the camera around the subject (look_yaw_, look_pitch_; display only). On foot the
            // view's heading is the simulation's (the walk follows it), turned by the mouse in the fixed step.
            if (on_foot_) {
                h = view_heading_;
            } else if (look_yaw_ != 0.0) {
                h.forward = unit(h.forward * dmath::cos(look_yaw_) + h.right() * dmath::sin(look_yaw_));
            }
            bool pitched = false;  // look_pitch_ already in the orbit around the subject
            /// Around `pivot`, `distance` back along the heading, `elevation` rad above it, looking along that line.
            const auto orbit_around = [&](const dvec3& pivot, double distance, double elevation) {
                const dvec3 back = h.forward * dmath::cos(elevation) - up * dmath::sin(elevation);
                eye = pivot - back * distance;
                look = pivot + back * 4.0;
                pitched = true;
            };
            // The chase view and the orbit view stand back by the craft's size (the 4 m box: 28 m and 35 m).
            const double size = 2.0 * std::max(craft_half_.x, craft_half_.z);
            const double chase = std::max(28.0, 2.2 * size + 6.0);
            eye = subject.r - h.forward * (on_foot_ ? 5.0 : chase) + up * (on_foot_ ? 3.0 : chase * (8.0 / 28.0));
            if (on_foot_ && digs_ > 0 && length(subject.r - dig_center_) < hole_reach + dig_ahead) {
                // Over the hole, from where the pilot dug it: anchored at the undug ground, so the camera never
                // follows the pilot underground.
                const dvec3 n = unit(dig_center_);
                eye = n * (dig_ground_ + 5.0) - h.forward * 6.0;
                look = n * (dig_ground_ - 2.0);
            } else if (on_foot_) {
                // Third person (VCH-231): around a pivot over the right shoulder, the mouse raising and lowering the
                // camera. It never sinks under half a meter over the feet: looking further up tilts the view
                // instead, so the sky comes into view from behind the character, never from inside it.
                const vs::CharacterControl cc = character_control();
                const double distance = std::max(cc.camera_distance, cc.camera_min_distance);
                foot_pivot_ = subject.r + up * cc.camera_pivot + h.right() * cc.camera_shoulder;
                const double base = dmath::asin(std::clamp((cc.camera_height - cc.camera_pivot) / distance, -0.9, 0.9));
                const double want = base - look_pitch_;
                // Looking up, the arm shortens (to the least distance) so the camera can drop under the shoulder
                // and keep the head in the bottom of the view; past that, the view tilts.
                const double drop = std::max(cc.camera_pivot - 0.9, 0.1);  // m down to the lowest eye (0.9 m up)
                const double fit = want < 0.0 ? drop / std::max(dmath::sin(-want), 1e-3) : distance;
                const double shortest = std::min(std::max(cc.camera_min_distance, 0.5 * distance), distance);
                const double arm = std::clamp(fit, shortest, distance);
                const double lowest = -dmath::asin(std::clamp(drop / arm, 0.0, 0.95));
                const double elevation = std::clamp(want, lowest, 1.3);
                orbit_around(foot_pivot_, arm, elevation);
                if (const double tilt = elevation - want; tilt > 0.0) {
                    const dvec3 v = look - eye;
                    const dvec3 k = unit(math::cross(v, up));
                    const double c = dmath::cos(tilt), sn = dmath::sin(tilt);
                    look = eye + v * c + math::cross(k, v) * sn + k * (math::dot(k, v) * (1.0 - c));
                }
                foot_view = true;
            } else if (steering_) {
                steer_chase(subject, up, size, chase, eye, look);
                steer_view = true;
                pitched = true;
            } else if (coast_view) {
                // Coasting in orbit: around the craft, behind and above it (the planet below), the mouse looking
                // all around it.
                orbit_around(subject.r, std::max(35.0, 2.6 * size + 8.0), std::clamp(0.95 - look_pitch_, -1.45, 1.45));
                look = subject.r;
            } else {
                const double altitude = std::max(length(subject.r) - body_->radius, 1.0);
                const double r = body_->radius;
                const double dip = dmath::acos(std::clamp(r / (r + altitude), 0.0, 1.0));
                const double pitch = dip + 0.3 * (0.5 * pi - dip);
                look = subject.r + (h.forward * dmath::cos(pitch) - up * dmath::sin(pitch)) * 100.0;
            }
            up_hint = steer_view ? cam_up_ : up;
            if (look_pitch_ != 0.0 && !pitched) {
                // Raise the view about the camera's right: a positive pitch looks up.
                const dvec3 v = look - eye;
                const dvec3 k = unit(math::cross(v, up));
                const double c = dmath::cos(look_pitch_), sn = dmath::sin(look_pitch_);
                look = eye + v * c + math::cross(k, v) * sn + k * (math::dot(k, v) * (1.0 - c));
            }
            // Never inside the ground: a hill behind the subject pulls the camera in along its line to the subject (a
            // spring arm), then lifts it to 1.5 m over the ground if it is still under it.
            // The same arm as the step before (at rest) gives the same eye: nine density searches saved a step.
            const dvec3 from = foot_view ? foot_pivot_ : subject.r + up * 1.5;
            const double clearance = foot_view ? 0.4 : 1.5;  // m over the ground
            if (coast_view || (!on_foot_ && length(subject.r) - craft_ground_ > 300.0)) {
                // In orbit or high up: nothing to hit (nine density searches a frame saved; the craft is 300 m up).
            } else if (arm_valid_ && from == arm_from_ && eye == arm_to_ && digs_ == arm_digs_) {
                eye = arm_eye_;
            } else {
                arm_from_ = from;
                arm_to_ = eye;
                arm_digs_ = digs_;
                const dvec3 to = eye;
                for (int i = 1; i <= 8; ++i) {
                    const dvec3 p = from + (to - from) * (i / 8.0);
                    if (length(p) < ground_radius(p) + clearance) {
                        eye = from + (to - from) * ((i - 1) / 8.0);
                        break;
                    }
                }
                if (foot_view) {
                    // A slope behind the character pulls the camera in, but never closer than the least distance:
                    // there it climbs over the shoulders instead of entering them.
                    const double least = character_control().camera_min_distance;
                    const dvec3 d = eye - from;
                    if (length(d) < least) {
                        const dvec3 away = math::dot(d, d) > 1e-6 ? unit(d) : unit(to - from);
                        eye = from + unit(away + up * 0.8) * least;
                    }
                }
                if (const double g = ground_radius(eye); length(eye) < g + clearance) {
                    eye = unit(eye) * (g + clearance);
                }
                arm_eye_ = eye;
                arm_valid_ = true;
            }
            if (holding_) {
                // A popping hold (VEACH_SLICE_HOLD): the camera stays where the hold began, in the body-fixed frame;
                // terrain streams around where the chase camera would be, so its LOD keeps changing in view.
                if (!held_) {
                    held_eye_ = eye;
                    held_look_ = look;
                    held_up_ = up_hint;
                    held_ = true;
                    camera_.remove<veach::TerrainViewer>();
                    lod_viewer_ = world.entity("lod_viewer").child_of(fixed_).add<veach::TerrainViewer>();
                }
                lod_viewer_.set(veach::Transform{.translation = eye});
                eye = held_eye_;
                look = held_look_;
                up_hint = held_up_;
            } else if (craft_frame_ == vs::FlightFrame::inertial && !on_foot_) {
                camera_frame = inertial_;
                eye = o.to_system(eye);
                look = o.to_system(look);
                up_hint = o.to_system(up_hint);
            }
        }
        if (tour_ > 0) {
            camera_frame = fixed_;
            tour_view(eye, look, up_hint, camera_frame);
        }
        // VEACH_SLICE_PIVOT=1 (measurements): landed, the look keys turn the camera about its own eye instead of
        // orbiting the craft, so frames differ by a pure rotation (what turning alone does to the image).
        static const bool pivot = veach::env_is_one("VEACH_SLICE_PIVOT");
        if (pivot && !on_foot_ && camera_frame == fixed_ && tour_ == 0) {
            if (!pivot_set_) {
                pivot_eye_ = eye;
                pivot_dir_ = look - eye;
                pivot_up_ = unit(up_hint);
                pivot_yaw_ = look_yaw_;
                pivot_set_ = true;
            }
            const double a = -(look_yaw_ - pivot_yaw_);
            const dvec3 k = pivot_up_;
            const dvec3 v = pivot_dir_;
            const dvec3 turned =
                v * std::cos(a) + math::cross(k, v) * std::sin(a) + k * (math::dot(k, v) * (1.0 - std::cos(a)));
            eye = pivot_eye_;
            look = eye + turned;
            up_hint = pivot_up_;
        }
        if (camera_.parent() != camera_frame) {
            camera_.child_of(camera_frame);
        }
        camera_.set(sky_visibility(camera_frame == fixed_, eye));
        const dvec3 z = unit(eye - look);
        const dvec3 x = unit(math::cross(up_hint, z));
        const dvec3 y = math::cross(z, x);
        camera_.set(veach::Transform{.translation = eye,
                                     .rotation = math::quat(math::normalize(math::quat_cast(math::dmat3(x, y, z))))});
        markers(world, x, y, z, camera_frame == inertial_, o, subject);
        if (on_foot_ && pilot_mesh_.is_valid()) {
            // Too close to the character to see past it (a wall of rock behind it): it fades out of the way.
            const Kin k = walker_body();
            const double near = length(eye - (k.r + unit(k.r) * 0.9));
            const bool hide = camera_frame == fixed_ && tour_ == 0 && near < character_control().camera_fade_distance;
            if (hide != pilot_hidden_) {
                if (hide) {
                    pilot_entity_.remove<veach::RuntimeMeshInstance>();
                } else {
                    pilot_entity_.set(veach::RuntimeMeshInstance{pilot_mesh_});
                }
                pilot_hidden_ = hide;
            }
        }
        static_cast<void>(world);
    }

    /// The steered chase camera (display only): behind the craft, looking between its nose and the reticle, its up
    /// eased toward the craft's roof (level near the ground), so a loop or a roll reads from behind. It lags the craft
    /// a little and stands further back the faster it goes.
    void steer_chase(const Kin& subject, const dvec3& up, double size, double chase, dvec3& eye, dvec3& look) {
        const vs::Heading a = vs::attitude_axes(steer_.attitude);
        dvec3 want_fwd = steer_turn_ ? a.forward * 0.45 + steer_.aim * 0.55 : steer_.aim;
        want_fwd = math::dot(want_fwd, want_fwd) > 1e-9 ? unit(want_fwd) : a.forward;
        dvec3 want_up = a.up * (1.0 - steer_level_) + up * steer_level_;
        want_up = math::dot(want_up, want_up) > 1e-9 ? unit(want_up) : up;
        if (!cam_valid_) {
            cam_fwd_ = want_fwd;
            cam_up_ = want_up;
            cam_valid_ = true;
        }
        const double follow = 1.0 - std::exp(-dt / 0.12);
        const double roll = 1.0 - std::exp(-dt / 0.25);
        cam_fwd_ = unit(cam_fwd_ + (want_fwd - cam_fwd_) * follow);
        dvec3 u = cam_up_ + (want_up - cam_up_) * roll;
        u -= cam_fwd_ * math::dot(u, cam_fwd_);
        cam_up_ = math::dot(u, u) > 1e-9 ? unit(u) : up;
        const double speed = std::clamp(length(subject.v) / 250.0, 0.0, 1.0);
        const double distance = std::max(0.62 * chase, 1.8 * size + 6.0) * (1.0 + 0.45 * speed);
        eye = subject.r - cam_fwd_ * distance + cam_up_ * (distance * 0.2);
        look = subject.r + cam_fwd_ * (distance * 2.5) + cam_up_ * (distance * 0.1);
    }

    /// Where the reticle, the nose and the velocity fall on the screen (pixels from its center, y down), for the
    /// HUD; empty when behind the camera or not steering. `x`, `y`, `z` are the camera's axes in its frame.
    void markers(veach::World world, const dvec3& x, const dvec3& y, const dvec3& z, bool inertial,
                 const vs::Orientation& o, const Kin& subject) {
        reticle_px_.reset();
        nose_px_.reset();
        velocity_px_.reset();
        if (!steering_ || on_foot_ || tour_ > 0) {
            return;
        }
        const auto* renderer = veach::services(world).find<veach::render::Renderer>();
        const veach::Camera* camera = camera_.try_get<veach::Camera>();
        if (renderer == nullptr || camera == nullptr) {
            return;
        }
        const veach::render::RenderScaleStatus& status = renderer->render_scale_status();
        if (status.output_height == 0) {
            return;
        }
        const double half = 0.5 * static_cast<double>(status.output_height);
        const double k = half / std::tan(0.5 * static_cast<double>(camera->fov_y));
        const auto project = [&](dvec3 d) -> std::optional<math::vec2> {
            if (inertial) {
                d = o.to_system(d);
            }
            const double ahead = -math::dot(d, z);
            if (ahead < 0.05 * length(d)) {
                return std::nullopt;
            }
            return math::vec2(static_cast<float>(k * math::dot(d, x) / ahead),
                              static_cast<float>(-k * math::dot(d, y) / ahead));
        };
        const vs::Heading a = vs::attitude_axes(steer_.attitude);
        reticle_px_ = project(steer_.aim * 1000.0);
        nose_px_ = project(a.forward * 1000.0);
        if (length(subject.v) > 2.0) {
            velocity_px_ = project(subject.v);
        }
    }

    /// The camera keys and the mouse (display only: read outside the simulation, never hashed).
    void look(veach::World world) {
        if (!look_started_) {
            look_pitch_ = options_.camera_pitch * deg;
            look_yaw_ = options_.camera_yaw * deg;
            look_started_ = true;
        }
        const double rate = 1.5 * dt;  // rad per step with a key held
        const auto down = [&](const ButtonAction& a) {
            return veach::action_down(world, a.name) ? 1.0 : 0.0;
        };
        capture_mouse(world);
        if (on_foot_) {
            // On foot the mouse's x and J/L turn the view in the fixed step (Controls::look): the walk follows it.
            // The right stick's y (and R/F) raise and lower the camera.
            look_yaw_ = 0.0;
            look_pitch_ += static_cast<double>(veach::axis_value(world, axis_actions[0].name)) * rate;
        } else {
            look_yaw_ += (down(look_right_action) - down(look_left_action)) * rate + options_.camera_turn * deg * dt;
            if (!steering_) {
                look_yaw_ += static_cast<double>(veach::axis_value(world, "slice_look_x"));
            }
        }
        look_pitch_ += (down(look_up_action) - down(look_down_action)) * rate;
        if (!steering_ || on_foot_) {
            look_pitch_ += static_cast<double>(veach::axis_value(world, "slice_look_y"));
        }
        const bool view = veach::action_down(world, view_action.name);
        if (view && !last_view_) {
            wide_view_ = !wide_view_;
        }
        last_view_ = view;
        if (veach::action_down(world, look_reset_action.name)) {
            look_yaw_ = 0.0;
            look_pitch_ = 0.0;
        }
        look_yaw_ = std::remainder(look_yaw_, 2.0 * pi);
        look_pitch_ = std::clamp(look_pitch_, -60.0 * deg, 75.0 * deg);
    }

    /// In a window, the cursor is captured for mouse look (relative mouse mode), once.
    void capture_mouse(veach::World world) {
        if (mouse_captured_) {
            return;
        }
        mouse_captured_ = true;
        const auto* platform = veach::services(world).find<veach::Platform>();
        if (platform == nullptr || platform->backend() == veach::PlatformBackend::headless) {
            return;
        }
        set_cursor_free(world, false);
    }

    /// The cursor free (shown, the mouse no longer looks) or captured for mouse look.
    void set_cursor_free(veach::World world, bool free) {
        cursor_free_ = free;
        world.each([free](veach::Entity e, const veach::Window&) {
            if (e.has<veach::PrimaryWindow>()) {
                e.set(veach::RelativeMouse{.enabled = !free});
            }
        });
        const float sensitivity = free ? 0.0f : 0.004f;
        veach::bind_axis(world, "slice_look_x", {.source = veach::Axis::mouse_x, .sensitivity = sensitivity});
        veach::bind_axis(world, "slice_look_y", {.source = veach::Axis::mouse_y, .sensitivity = sensitivity});
    }

public:
    /// Esc frees the cursor (to take a screenshot, or reach another window); a click in the window or Esc again
    /// captures it. Shift+Esc quits, as do Cmd+Q and closing the window. Display only: read once per frame.
    void cursor(veach::World world) {
        if (veach::action_pressed(world, quit_action.name)) {
            if (veach::action_down(world, boost_action.name)) {
                world.quit();
                return;
            }
            if (mouse_captured_) {
                set_cursor_free(world, !cursor_free_);
            }
        } else if (cursor_free_ && veach::action_pressed(world, click_action.name)) {
            set_cursor_free(world, false);
        }
    }

private:
    double look_yaw_ = 0.0, look_pitch_ = 0.0;
    bool pivot_set_ = false;  ///< VEACH_SLICE_PIVOT
    dvec3 pivot_eye_{0.0}, pivot_dir_{0.0}, pivot_up_{0.0};
    double pivot_yaw_ = 0.0;
    bool look_started_ = false, mouse_captured_ = false, cursor_free_ = false, wide_view_ = false, last_view_ = false;

    /// How open the camera's surroundings are to the sky, for the renderer's occluded aerial perspective (ADR 0082
    /// rule 5): hemisphere rays against the surface scene's static colliders (terrain with the dug hole), smoothed
    /// over a few frames. Display only: never hashed.
    veach::SkyVisibility sky_visibility(bool body_fixed, const dvec3& eye) {
        ph::SkyOpenness open;
        if (body_fixed && physics_->scene_info(surface_).colliders > 0) {
            open = ph::sky_visibility(*physics_, surface_, eye - physics_->origin_at(surface_), math::vec3(unit(eye)));
        }
        constexpr float alpha = 0.25f;
        sky_.visibility += (open.visibility - sky_.visibility) * alpha;
        sky_.reach += (open.reach - sky_.reach) * alpha;
        return sky_;
    }

    // ---- The on-screen readout (ScreenText; display only) -----------------------------------------------------

    [[nodiscard]] static std::string distance_text(double m) {
        const double a = std::abs(m);
        return a >= 100'000.0  ? std::format("{:.0f} km", m / 1000.0)
               : a >= 10'000.0 ? std::format("{:.1f} km", m / 1000.0)
               : a >= 1000.0   ? std::format("{:.2f} km", m / 1000.0)
                               : std::format("{:.0f} m", m);
    }
    [[nodiscard]] static std::string speed_text(double v) {
        return std::abs(v) >= 1000.0 ? std::format("{:.2f} km/s", v / 1000.0) : std::format("{:.0f} m/s", v);
    }

    /// The readout's lines: where and how fast, the orbit, the clock and the warp, the weather, the scale and the
    /// frame time.
    [[nodiscard]] std::string hud_text(const SliceReadout& r) const {
        std::string t;
        t += std::format("BODY  {}   gravity {:.2f} m/s2{}\n", body_text(*body_), r.gravity,
                         r.target.empty()
                             ? std::string()
                             : std::format("   N travels to {} ({})", r.target, distance_text(r.target_distance)));
        t += sea_radius_ ? std::format("ALT   {} above sea   {} above ground\n", distance_text(r.sea_altitude),
                                       distance_text(std::max(r.height, 0.0)))
                         : std::format("ALT   {} above the radius   {} above ground\n", distance_text(r.altitude),
                                       distance_text(std::max(r.height, 0.0)));
        const bool high = r.altitude > 0.5 * r.top || r.frame == "inertial";
        t += high ? std::format("SPEED {} over the ground   {} orbital (circular {})\n", speed_text(r.speed),
                                speed_text(r.orbital_speed), speed_text(r.circular_speed))
                  : std::format("SPEED {} over the ground   {} up\n", speed_text(r.speed),
                                speed_text(std::abs(r.v_up) < 0.5 ? 0.0 : r.v_up));
        if (high) {
            const std::string periapsis = r.periapsis < 0.0     ? std::string("under the ground")
                                          : r.periapsis < r.top ? distance_text(r.periapsis) + " (in the air)"
                                                                : distance_text(r.periapsis);
            t += r.apoapsis >= 0.0
                     ? std::format("ORBIT apoapsis {}   periapsis {}\n", distance_text(r.apoapsis), periapsis)
                     : std::string("ORBIT escaping\n");
        }
        std::string mode = r.mode;
        std::ranges::replace(mode, '_', ' ');
        t += std::format("MODE  {}{}{}\n", mode, r.boost ? "   BOOST" : "",
                         r.limited_by.empty() ? std::string() : "   " + r.limited_by);
        if (r.flight == "steer" && !on_foot_) {
            t += std::format("SHIP  throttle {:.0f}%   pitch {:.0f}°   roll {:.0f}°{}\n", 100.0 * r.throttle, r.pitch,
                             r.roll, r.drift ? "   DRIFT" : "");
        }
        t += std::format("TIME  {} local   sun {:.0f}°   {}\n", clock_text(r.local_solar_time), r.sun_elevation,
                         warp_text(r));
        if (r.weather == "vacuum") {
            t += "WEATHER none: no air\n";
        } else if (r.altitude > r.top) {
            t += "WEATHER none: above the air\n";
        } else {
            std::string weather = r.weather;
            std::ranges::replace(weather, '_', ' ');
            t += std::format("WEATHER {}{}   {:.0f} °C   wind {:.0f} m/s from {:.0f}°{}\n", weather,
                             r.weather_forced.empty() ? "" : " (forced, F3)", r.temperature, r.wind, r.wind_heading,
                             r.precipitation >= 0.05 ? std::format("   {:.1f} mm/h", r.precipitation) : "");
            if (!r.forecast.empty()) {
                t += std::format("NEXT  {}\n", r.forecast);
            }
        }
        t += std::format("SCALE s = {}   {:.0f} fps   {:.1f} ms (gpu {:.1f} ms, render {:.0f}%)", r.scale,
                         frame_ms_ > 0.0 ? 1000.0 / frame_ms_ : 0.0, frame_ms_, gpu_ms_, 100.0f * render_scale_);
        return t;
    }

    /// "b1, home" or "b9, moon of b1".
    [[nodiscard]] std::string body_text(const vs::RealizedBody& b) const {
        if (&b == home_) {
            return b.name + ", home";
        }
        return b.parent != 0 ? std::format("{}, moon of {}", b.name, universe_->system().bodies.at(b.parent).name)
                             : b.name;
    }

    [[nodiscard]] static std::string warp_text(const SliceReadout& r) {
        if (r.warp_requested <= 1) {
            return "time x1";
        }
        if (r.warp >= r.warp_requested) {
            return std::format("time x{}", r.warp);
        }
        return std::format("time x{} (x{} held: {})", r.warp, r.warp_requested, r.warp_limited_by);
    }

    /// What the controls do now: on foot, coasting above the air (direct thrust), or flying the craft.
    enum class ControlMode : std::uint8_t { on_foot, orbit, craft };
    [[nodiscard]] ControlMode control_mode(const SliceReadout& r) const {
        if (on_foot_) {
            return ControlMode::on_foot;
        }
        return r.altitude > r.top && !r.engine ? ControlMode::orbit : ControlMode::craft;
    }

    /// What to do next, from the state: one line under the controls hint.
    [[nodiscard]] std::string hud_hint(const SliceReadout& r) const {
        if (on_foot_) {
            return within_reach() ? "Next to the craft: X to get in."
                                  : "On foot: walk around, G digs, X by the craft gets in.";
        }
        if (steering_) {
            if (r.landed) {
                return "Landed: R to lift off (or W to fly off), X to get out, mouse looks around.";
            }
            if (r.altitude > r.top && !r.engine) {
                return "Above the air, engine off: the mouse turns the ship, W/S/R/F burn. Space: engine on.";
            }
            if (!r.engine) {
                return "Engine off: Space (or R) starts it.";
            }
            return r.height < 60.0
                       ? "Low: the assist levels the ship. S to stop, F to land; the engine stops on the ground."
                       : "Aim with the mouse. Hold Ctrl to drift (the ship turns, the course holds).";
        }
        if (r.landed) {
            return "Landed: hold Space and R to take off, X to get out, Up arrow to speed up time.";
        }
        if (r.mode == "orbit") {
            return "Orbit drive: release O and Space to coast in this orbit.";
        }
        if (r.altitude > r.top && r.frame == "inertial" && !r.engine) {
            return r.apoapsis >= 0.0 && r.periapsis > bands_.inertial_above
                       ? "In orbit: W/S burn prograde/retrograde, Up arrow speeds up time. To land: hold Space and F."
                       : "Above the air: hold O for a circular orbit, or burn with W/S and R/F. Space and F: down.";
        }
        if (r.altitude > r.top) {
            return "Above the air: hold O to fly a circular orbit, or keep climbing. Space and F: down.";
        }
        if (!r.engine) {
            return "Engine off: hold Space to fly.";
        }
        return r.height < 300.0 ? "Hold F to land (the assist brakes), release Space on the ground."
                                : "Hold R and Left Shift to climb to orbit; F to go down.";
    }

    [[nodiscard]] const char* controls_hint(ControlMode m) const {
        if (steering_ && m == ControlMode::craft) {
            return "F1 all controls   mouse aim   W/S throttle   Q/E roll   A/D slide   R/F up/down   Ctrl drift   "
                   "Shift boost\n"
                   "Space engine   O orbit   N travel   Up/Down time   X out/in   Esc quit";
        }
        switch (m) {
            case ControlMode::on_foot:
                return "F1 all controls   W/S/A/D walk   mouse look   Q/E turn   Shift run   Space jump   G dig\n"
                       "X get in (by the craft)   Up/Down time   Esc free the mouse   Shift+Esc quit";
            case ControlMode::orbit:
                return "F1 all controls   W/S prograde/retro   R/F radial   A/D sideways   Q/E turn   T/G pitch   "
                       "Shift boost\n"
                       "Space+F descend   O circular orbit   N travel   Up/Down time   V planet view\n"
                       "Esc free the mouse   Shift+Esc quit";
            case ControlMode::craft: break;
        }
        return "F1 all controls   Space engine   R/F up/down   W/S/A/D move   Q/E turn   Shift boost\n"
               "O orbit   N travel   Up/Down time   X out/in   I/J/K/L look   Esc free the mouse   Shift+Esc quit";
    }

    [[nodiscard]] const char* controls_list(ControlMode m) const {
        if (steering_ && m == ControlMode::craft) {
            return "FLYING (steer)                 KEYBOARD        GAMEPAD\n"
                   "Aim (the nose follows)         mouse           right stick\n"
                   "Throttle up / down             W / S           left stick up / down\n"
                   "Roll left / right              Q / E           left stick left / right\n"
                   "Slide left / right             A / D\n"
                   "Up / down                      R / F           right / left trigger\n"
                   "Drift: turn, keep course       Left Ctrl       east button (B / circle)\n"
                   "Boost (hold)                   Left Shift      left shoulder\n"
                   "Engine on / off                Space           right stick click\n"
                   "Orbit drive (hold, above air)  O               north button (Y / triangle)\n"
                   "Travel to the moon / home      N (hold)        right shoulder\n"
                   "Get out / back in              X               south button (A / cross)\n"
                   "Swap the engines (landed)      F4\n"
                   "Time faster / slower           Up / Down       d-pad up / down\n"
                   "Wide view of the planet        V (in orbit)    left stick click\n"
                   "This list                      F1              view (back)\n"
                   "Readout on / off               F2\n"
                   "Force the weather (cycle)      F3\n"
                   "Quit                           Esc";
        }
        switch (m) {
            case ControlMode::on_foot:
                return "ON FOOT                        KEYBOARD        GAMEPAD\n"
                       "Walk forward / back            W / S           left stick up / down\n"
                       "Step left / right              A / D           left stick left / right\n"
                       "Look around                    mouse           right stick\n"
                       "Turn left / right              Q / E           right stick left / right\n"
                       "Run (hold)                     Left Shift      left shoulder\n"
                       "Jump                           Space           east button (B / circle)\n"
                       "Dig                            G               west button (X / square)\n"
                       "Get in (by the craft)          X               south button (A / cross)\n"
                       "Time faster / slower           Up / Down       d-pad up / down\n"
                       "This list                      F1              view (back)\n"
                       "Readout on / off               F2\n"
                       "Force the weather (cycle)      F3\n"
                       "Free the mouse (click: back)   Esc\n"
                       "Quit                           Shift+Esc, Cmd+Q";
            case ControlMode::orbit:
                return "IN ORBIT (engine off)          KEYBOARD        GAMEPAD\n"
                       "Burn prograde / retrograde     W / S           left stick up / down\n"
                       "Burn radial out / in           R / F           right stick up / down\n"
                       "Burn sideways                  A / D           left stick left / right\n"
                       "Turn left / right              Q / E           right stick left / right\n"
                       "Pitch nose up / down           T / G           d-pad right / left\n"
                       "Boost the burn (hold)          Left Shift      left shoulder\n"
                       "Circular orbit drive (hold)    O               north button (Y / triangle)\n"
                       "Travel to the moon / home      N (hold)        right shoulder\n"
                       "Engine: stop, then descend     Space + F       right trigger + right stick down\n"
                       "Time faster / slower           Up / Down       d-pad up / down\n"
                       "Look around (C: reset)         mouse, I/J/K/L  right stick click resets\n"
                       "Wide view of the planet        V               left stick click\n"
                       "This list                      F1              view (back)\n"
                       "Readout on / off               F2\n"
                       "Force the weather (cycle)      F3\n"
                       "Free the mouse (click: back)   Esc\n"
                       "Quit                           Shift+Esc, Cmd+Q";
            case ControlMode::craft: break;
        }
        return "FLYING                         KEYBOARD        GAMEPAD\n"
               "Engine on (hold)               Space           right trigger\n"
               "Up / down                      R / F           right stick up / down\n"
               "Forward / back                 W / S           left stick up / down\n"
               "Slide left / right             A / D           left stick left / right\n"
               "Turn left / right              Q / E           right stick left / right\n"
               "Boost (hold)                   Left Shift      left shoulder\n"
               "Orbit drive (hold, above air)  O               north button (Y / triangle)\n"
               "Travel to the moon / home      N (hold)        right shoulder\n"
               "Get out / back in              X               south button (A / cross)\n"
               "Swap the engines (landed)      F4\n"
               "Time faster / slower           Up / Down       d-pad up / down\n"
               "Look around (C: reset)         mouse, I/J/K/L  right stick click resets\n"
               "This list                      F1              view (back)\n"
               "Readout on / off               F2\n"
               "Force the weather (cycle)      F3\n"
               "Free the mouse (click: back)   Esc\n"
               "Quit                           Shift+Esc, Cmd+Q";
    }

    /// The readout, the hint and (F1) the controls list as ScreenText entities. The keys are read here, outside the
    /// fixed step: what is shown never feeds the simulation.
    void hud(veach::World world, const SliceReadout& r) {
        const bool help = veach::action_down(world, help_action.name);
        const bool toggle = veach::action_down(world, hud_action.name);
        if (help && !last_help_) {
            show_help_ = !show_help_;
        }
        if (toggle && !last_hud_) {
            show_hud_ = !show_hud_;
        }
        last_help_ = help;
        last_hud_ = toggle;
        if (!hud_.is_valid()) {
            hud_ = world.entity("hud");
            hud_hint_ = world.entity("hud_hint");
            hud_help_ = world.entity("hud_help");
        }
        hud_.set(veach::ScreenText{.text = hud_text(r), .anchor = veach::TextAnchor::top_left, .visible = show_hud_});
        const ControlMode m = control_mode(r);
        hud_hint_.set(veach::ScreenText{.text = std::string(controls_hint(m)) + "\n" + hud_hint(r),
                                        .anchor = veach::TextAnchor::bottom_left,
                                        .visible = show_hud_ && !show_help_});
        hud_help_.set(veach::ScreenText{.text = controls_list(m),
                                        .anchor = veach::TextAnchor::center,
                                        .offset = {0.0f, 0.0f},
                                        .background = 0.75f,
                                        .visible = show_help_});
        // Steering: the reticle (where the nose is going), the nose and the velocity marker, over the view.
        if (!hud_reticle_.is_valid()) {
            hud_reticle_ = world.entity("hud_reticle");
            hud_nose_ = world.entity("hud_nose");
            hud_velocity_ = world.entity("hud_velocity");
        }
        const auto marker = [&](veach::Entity e, const std::optional<math::vec2>& at, const char* glyphs,
                                const math::vec3& color, float opacity) {
            e.set(veach::ScreenText{.text = glyphs,
                                    .anchor = veach::TextAnchor::center,
                                    .offset = at.value_or(math::vec2(0.0f)),
                                    .color = color,
                                    .opacity = opacity,
                                    .background = 0.0f,
                                    .visible = at.has_value() && show_hud_ && !show_help_,
                                    .layer = 1});
        };
        marker(hud_reticle_, reticle_px_, "(   )", {1.0f, 1.0f, 1.0f}, 0.9f);
        marker(hud_nose_, nose_px_, "+", {1.0f, 0.85f, 0.4f}, 0.9f);
        marker(hud_velocity_, velocity_px_, "-o-", {0.45f, 1.0f, 0.55f}, 0.85f);
    }

    veach::Entity hud_, hud_hint_, hud_help_;
    bool show_hud_ = true, show_help_ = false, last_help_ = false, last_hud_ = false;

    // ---- Effects: the engine's particle components, composed (ADR 0113, 0119) ----------------------------------
    // The exhaust follows the thrust, the streaks of speed grow with the dynamic pressure, the weather falls around
    // the camera, the touchdown blows dust, every dig throws debris, dust and sparks. Visual only: never hashed.

    /// Dust that hangs in the air and swirls where there is air; in vacuum (an airless moon) it flies on ballistic arcs
    /// and falls back at the body's gravity.
    [[nodiscard]] veach::ParticleForces dust_forces(const veach::ParticleForces& in_air) const {
        if (body_->atmosphere_top > 0.0) {
            return in_air;
        }
        return {.gravity = 1.0f, .drag = 0.0f, .turbulence = 0.0f};
    }
    /// In vacuum the dust is grains, not a cloud: small, opaque and hard-edged.
    [[nodiscard]] veach::ParticleLook grain_look(veach::ParticleLook in_air) const {
        if (body_->atmosphere_top > 0.0) {
            return in_air;
        }
        in_air.size_start = 0.06f;
        in_air.size_mid = 0.08f;
        in_air.size_end = 0.08f;
        in_air.alpha_start = 0.9f;
        in_air.alpha_mid = 0.9f;
        in_air.softness = 0.1f;
        return in_air;
    }

    void effects(veach::World world) {
        if (!exhaust_) {
            make_effects(world);
        }
        // A ship's articulated parts (dragonfly blades) follow the flight: folded landed, beating in a slow, low
        // hover, spread in flight.
        if (ship_entity_.is_valid()) {
            const Kin kb = craft_body();
            const double height = length(kb.r) - craft_ground_ - craft_half_.y;
            const char* mode = landed_ || on_foot_                                        ? "landed"
                               : command_.engine && length(kb.v) < 25.0 && height < 300.0 ? "hover"
                                                                                          : "flight";
            const vs::ShipArticulation* now = ship_entity_.try_get<vs::ShipArticulation>();
            if (now == nullptr || now->mode != mode) {
                vs::ShipArticulation a = now != nullptr ? *now : vs::ShipArticulation{};
                a.mode = mode;
                ship_entity_.set(a);
            }
        }
        const vs::Orientation o = orientation();
        // The exhaust: opposite the commanded acceleration, in the craft's frame, as strong as the thrust.
        auto exhaust = exhaust_.get<veach::ParticleEmitter>();
        const bool firing = (command_.engine || command_.thrust) && !on_foot_ && length(command_.acceleration) > 0.01;
        exhaust.enabled = firing;
        if (firing) {
            dvec3 away = -unit(command_.acceleration);
            if (craft_frame_ == vs::FlightFrame::inertial) {
                away = o.to_system(away);
            }
            const double g = length(vs::gravity(*body_, craft_body().r));
            exhaust.velocity = math::vec3(away * 45.0);
            exhaust.rate =
                static_cast<float>(600.0 + 1400.0 * std::min(length(command_.acceleration) / std::max(g, 1.0), 2.0));
            if (steering_) {
                // Steered, the chase camera sits in the plume's way above the hover: a thinner plume keeps the ship
                // in sight (the exhaust from the nozzles that fire is VCH-220).
                exhaust.rate *= static_cast<float>(0.3 + 0.7 * steer_level_);
            }
        }
        exhaust_.set(exhaust);
        // The grass (ADR 0140): the engine's downwash blows it flat in a wide ring while it fires near the ground; a
        // craft at rest presses only what is under it.
        craft_entity_.set(
            firing ? veach::GrassInteractor{.radius_m = 9.0f, .strength = 0.95f, .reach_m = 14.0f, .downwash = true}
                   : veach::GrassInteractor{.radius_m = 2.6f, .strength = 0.9f, .reach_m = 2.5f});

        // The streaks of speed: air rushing past at entry, by the dynamic pressure on the craft.
        const Kin kb = craft_body();
        const double airspeed = length(kb.v - air_.wind);
        const double q = 0.5 * air_.density * airspeed * airspeed;
        auto streaks = streaks_.get<veach::ParticleEmitter>();
        streaks.rate = on_foot_ ? 0.0f : static_cast<float>(std::clamp((q - 200.0) / 4000.0, 0.0, 1.0) * 6000.0);
        streaks.enabled = streaks.rate > 0.0f;
        streaks_.set(streaks);

        // The touchdown: a ring of dust where the craft sat down.
        if (landed_ && !touched_down_) {
            touched_down_ = true;
            const dvec3 n = unit(kb.r);
            touchdown_.set(veach::Transform{.translation = n * craft_ground_});
            touchdown_.set(dust_forces({.gravity = 0.1f, .drag = 0.8f, .turbulence = 0.6f, .turbulence_scale = 4.0f}));
            touchdown_.set(grain_look(touchdown_look_));
            touchdown_.set(veach::ParticleBurst{.count = 900});
        }
        // The dig: each new brush op throws debris, dust and sparks from the hole.
        if (digs_ != effect_digs_) {
            effect_digs_ = digs_;
            const dvec3 at = unit(dig_center_) * dig_ground_;
            for (veach::Entity e : {dig_debris_, dig_dust_, dig_sparks_}) {
                e.set(veach::Transform{.translation = at});
            }
            dig_debris_.set(veach::ParticleBurst{.count = 260});
            dig_dust_.set(dust_forces({.gravity = 0.1f, .drag = 1.0f, .turbulence = 0.5f, .turbulence_scale = 3.0f}));
            dig_dust_.set(grain_look(dig_dust_look_));
            dig_dust_.set(veach::ParticleBurst{.count = 160});
            dig_sparks_.set(veach::ParticleBurst{.count = 90});
        }
    }

    void make_effects(veach::World world) {
        exhaust_ = world.entity("exhaust").child_of(craft_entity_);
        exhaust_.set(veach::Transform{.translation = {0.0, -craft_half_.y, 0.0}});
        exhaust_.set(veach::ParticleEmitter{.enabled = false,
                                            .capacity = 4000,
                                            .rate = 0.0f,
                                            .shape = veach::ParticleShape::disc,
                                            .axes = veach::ParticleAxes::frame,
                                            .extent = math::vec3(0.6f),
                                            .velocity = {0.0f, -45.0f, 0.0f},
                                            .spread = 0.12f,
                                            .speed_jitter = 0.25f,
                                            .inherit_velocity = 1.0f,
                                            .lifetime = 0.45f,
                                            .lifetime_jitter = 0.3f,
                                            .seed = 11});
        exhaust_.set(
            veach::ParticleForces{.gravity = 0.0f, .drag = 2.0f, .turbulence = 6.0f, .turbulence_scale = 1.5f});
        exhaust_.set(
            veach::ParticleCollision{.mode = veach::ParticleCollide::bounce, .restitution = 0.2f, .friction = 0.1f});
        exhaust_.set(veach::ParticleLook{.blend = veach::ParticleBlend::additive,
                                         .size_start = 0.5f,
                                         .size_mid = 0.9f,
                                         .size_end = 1.6f,
                                         .color_start = {0.75f, 0.85f, 1.0f},
                                         .color_mid = {1.0f, 0.65f, 0.35f},
                                         .color_end = {0.4f, 0.25f, 0.2f},
                                         .alpha_start = 0.9f,
                                         .alpha_mid = 0.35f,
                                         .alpha_end = 0.0f,
                                         .mid = 0.25f,
                                         .emissive = 30000.0f,
                                         .lit = 0.0f,
                                         .shadows = false,
                                         .softness = 0.5f});

        // Around the camera: the streaks of speed and the weather.
        streaks_ = world.entity("speed_streaks").child_of(camera_);
        streaks_.set(veach::Transform{});
        streaks_.set(veach::ParticleEmitter{.enabled = false,
                                            .capacity = 16000,
                                            .rate = 0.0f,
                                            .shape = veach::ParticleShape::box,
                                            .axes = veach::ParticleAxes::frame,
                                            .extent = math::vec3(40.0f),
                                            .lifetime = 1.5f,
                                            .lifetime_jitter = 0.3f,
                                            .wrap = true,
                                            .seed = 12});
        // They hang in the air (all drag, no weight), so the craft's motion through it draws them out.
        streaks_.set(veach::ParticleForces{.gravity = 0.0f, .drag = 30.0f});
        streaks_.set(veach::ParticleLook{.blend = veach::ParticleBlend::additive,
                                         .facing = veach::ParticleFacing::velocity,
                                         .size_start = 0.05f,
                                         .size_mid = 0.05f,
                                         .size_end = 0.05f,
                                         .color_start = {0.85f, 0.9f, 1.0f},
                                         .color_mid = {0.85f, 0.9f, 1.0f},
                                         .color_end = {0.85f, 0.9f, 1.0f},
                                         .alpha_start = 0.0f,
                                         .alpha_mid = 0.5f,
                                         .alpha_end = 0.0f,
                                         .mid = 0.3f,
                                         .emissive = 0.0f,
                                         .lit = 1.0f,
                                         .shadows = false,
                                         .softness = 0.0f,
                                         .stretch = 0.012f,
                                         .sort = false});
        weather_effect_ = world.entity("weather").child_of(camera_);
        weather_effect_.set(veach::Transform{});
        weather_effect_.set(veach::ParticleEmitter{.capacity = 60000,
                                                   .shape = veach::ParticleShape::box,
                                                   .extent = {14.0f, 9.0f, 14.0f},
                                                   .wrap = true,
                                                   .seed = 13});
        weather_effect_.set(veach::ParticleCollision{.mode = veach::ParticleCollide::die});
        vs::WeatherParticles weather;
        // VEACH_SLICE_WEATHER=kind:amount (rain:4, snow:2, dust:0.6, ash:0.5) replaces the weather at the camera.
        if (const auto forced = veach::env("VEACH_SLICE_WEATHER")) {
            const std::size_t colon = forced->find(':');
            weather.override_kind = forced->substr(0, colon);
            weather.override_mm_h =
                colon == std::string::npos ? 2.0 : std::strtod(forced->c_str() + colon + 1, nullptr);
        }
        weather_effect_.set(weather);
        // Where the rain lands: droplets leaping from the ground, rocks and the craft around the camera (VCH-189).
        splashes_ = world.entity("splashes").child_of(camera_);
        splashes_.set(veach::Transform{});
        splashes_.set(veach::ParticleEmitter{.capacity = 12000, .seed = 17});
        vs::WeatherSplashes splashes;
        if (weather.override_mm_h >= 0.0 && weather.override_kind == "rain") {
            splashes.override_mm_h = weather.override_mm_h;
        }
        splashes_.set(splashes);

        // The touchdown's dust, and the dig's debris, dust and sparks, in the body-fixed frame.
        const veach::ParticleLook dust_look{.size_start = 0.6f,
                                            .size_mid = 1.6f,
                                            .size_end = 2.6f,
                                            .size_jitter = 0.4f,
                                            .color_start = {0.55f, 0.47f, 0.38f},
                                            .color_mid = {0.55f, 0.47f, 0.38f},
                                            .color_end = {0.5f, 0.45f, 0.4f},
                                            .alpha_start = 0.0f,
                                            .alpha_mid = 0.35f,
                                            .alpha_end = 0.0f,
                                            .mid = 0.15f,
                                            .softness = 1.0f};
        touchdown_ = world.entity("touchdown_dust").child_of(fixed_);
        touchdown_.set(veach::Transform{});
        touchdown_.set(veach::ParticleEmitter{.enabled = false,
                                              .capacity = 2000,
                                              .shape = veach::ParticleShape::disc,
                                              .axes = veach::ParticleAxes::up,
                                              .extent = math::vec3(3.0f),
                                              .velocity = {0.0f, 4.0f, 0.0f},
                                              .spread = 1.4f,
                                              .speed_jitter = 0.6f,
                                              .lifetime = 4.0f,
                                              .lifetime_jitter = 0.4f,
                                              .seed = 14});
        touchdown_.set(
            veach::ParticleForces{.gravity = 0.1f, .drag = 0.8f, .turbulence = 0.6f, .turbulence_scale = 4.0f});
        auto touchdown_look = dust_look;
        touchdown_look.alpha_mid = 0.5f;
        touchdown_.set(touchdown_look);
        touchdown_look_ = touchdown_look;
        dig_dust_ = world.entity("dig_dust").child_of(fixed_);
        dig_dust_.set(veach::Transform{});
        dig_dust_.set(veach::ParticleEmitter{.enabled = false,
                                             .capacity = 1000,
                                             .shape = veach::ParticleShape::sphere,
                                             .axes = veach::ParticleAxes::up,
                                             .extent = math::vec3(1.2f),
                                             .velocity = {0.0f, 1.5f, 0.0f},
                                             .spread = 0.8f,
                                             .speed_jitter = 0.5f,
                                             .lifetime = 3.5f,
                                             .lifetime_jitter = 0.3f,
                                             .seed = 15});
        dig_dust_.set(
            veach::ParticleForces{.gravity = 0.1f, .drag = 1.0f, .turbulence = 0.5f, .turbulence_scale = 3.0f});
        auto dig_dust_look = dust_look;
        dig_dust_look.size_start = 0.3f;
        dig_dust_look.size_mid = 0.8f;
        dig_dust_look.size_end = 1.4f;
        dig_dust_.set(dig_dust_look);
        dig_dust_look_ = dig_dust_look;
        dig_debris_ = world.entity("dig_debris").child_of(fixed_);
        dig_debris_.set(veach::Transform{});
        dig_debris_.set(veach::ParticleEmitter{.enabled = false,
                                               .capacity = 2000,
                                               .shape = veach::ParticleShape::sphere,
                                               .axes = veach::ParticleAxes::up,
                                               .extent = math::vec3(0.8f),
                                               .velocity = {0.0f, 5.0f, 0.0f},
                                               .spread = 0.7f,
                                               .speed_jitter = 0.5f,
                                               .lifetime = 3.0f,
                                               .lifetime_jitter = 0.3f,
                                               .seed = 16});
        dig_debris_.set(veach::ParticleCollision{
            .mode = veach::ParticleCollide::bounce, .restitution = 0.25f, .friction = 0.5f, .thickness = 0.4f});
        dig_debris_.set(veach::ParticleLook{.size_start = 0.09f,
                                            .size_mid = 0.09f,
                                            .size_end = 0.09f,
                                            .size_jitter = 0.6f,
                                            .color_start = {0.32f, 0.24f, 0.17f},
                                            .color_mid = {0.32f, 0.24f, 0.17f},
                                            .color_end = {0.32f, 0.24f, 0.17f},
                                            .alpha_start = 1.0f,
                                            .alpha_mid = 1.0f,
                                            .alpha_end = 0.0f,
                                            .mid = 0.85f,
                                            .softness = 0.05f,
                                            .hardness = 0.8f});
        dig_sparks_ = world.entity("dig_sparks").child_of(fixed_);
        dig_sparks_.set(veach::Transform{});
        dig_sparks_.set(veach::ParticleEmitter{.enabled = false,
                                               .capacity = 1000,
                                               .shape = veach::ParticleShape::sphere,
                                               .axes = veach::ParticleAxes::up,
                                               .extent = math::vec3(0.4f),
                                               .velocity = {0.0f, 7.0f, 0.0f},
                                               .spread = 0.9f,
                                               .speed_jitter = 0.5f,
                                               .lifetime = 1.2f,
                                               .lifetime_jitter = 0.4f,
                                               .seed = 17});
        dig_sparks_.set(veach::ParticleCollision{
            .mode = veach::ParticleCollide::bounce, .restitution = 0.4f, .friction = 0.3f, .thickness = 0.4f});
        dig_sparks_.set(veach::ParticleLook{.blend = veach::ParticleBlend::additive,
                                            .facing = veach::ParticleFacing::velocity,
                                            .size_start = 0.03f,
                                            .size_mid = 0.025f,
                                            .size_end = 0.02f,
                                            .color_start = {1.0f, 0.75f, 0.4f},
                                            .color_mid = {1.0f, 0.5f, 0.2f},
                                            .color_end = {0.8f, 0.25f, 0.08f},
                                            .alpha_start = 1.0f,
                                            .alpha_mid = 1.0f,
                                            .alpha_end = 0.0f,
                                            .mid = 0.5f,
                                            .emissive = 40000.0f,
                                            .lit = 0.0f,
                                            .shadows = false,
                                            .softness = 0.0f,
                                            .stretch = 0.03f,
                                            .hardness = 0.9f,
                                            .sort = false});
    }

    veach::Entity exhaust_, streaks_, weather_effect_, splashes_, touchdown_, dig_dust_, dig_debris_, dig_sparks_;
    bool touched_down_ = false;
    veach::ParticleLook touchdown_look_, dig_dust_look_;  ///< the dusts' looks in air (grain_look)
    std::uint32_t effect_digs_ = 0;

    // ---- The demo's extra views, after the landing and the dig (VEACH_SLICE_SHOTS only) ------------------------

    static constexpr std::uint32_t tour_views = 13;

    static const char* tour_name(std::uint32_t view) {
        switch (view) {
            case 1: return "hole_eye";
            case 2: return "haze_200m";
            case 3: return "sunset_300m";
            case 4: return "dusk_sun_-3";
            case 5: return "twilight_sun_-6";
            case 6: return "twilight_sun_-10";
            case 7: return "night_sun_-18";
            case 8: return "night_side_from_the_air";
            case 9: return "cliff_close_up";
            case 10: return "moonlight";
            case 11: return "planetshine_from_orbit";
            case 12: return "planetshine_on_the_moon";
            default: return "home_from_the_moon";
        }
    }

    /// Frames each view waits before its screenshot: terrain streams around the new camera, exposure adapts.
    static std::uint32_t tour_hold(std::uint32_t view) { return view == 1 ? 60 : 900; }

    /// The steepest ground within 400 m of the site (10 m grid, slope from the neighbors' heights): where the
    /// cliff close-up looks. Found once.
    [[nodiscard]] dvec3 steepest_near_site() {
        if (cliff_found_) {
            return cliff_;
        }
        const dvec3 up = unit(site_);
        const dvec3 east = unit(site_east_ - up * math::dot(site_east_, up));
        const dvec3 north = math::cross(up, east);
        constexpr int half = 40;
        constexpr double step = 10.0;
        std::vector<double> h(static_cast<std::size_t>((2 * half + 1) * (2 * half + 1)));
        const auto at = [&](int i, int j) -> double& {
            return h[static_cast<std::size_t>((j + half) * (2 * half + 1) + (i + half))];
        };
        for (int j = -half; j <= half; ++j) {
            for (int i = -half; i <= half; ++i) {
                at(i, j) = ground_radius(site_ + east * (i * step) + north * (j * step));
            }
        }
        double best = -1.0;
        cliff_ = site_;
        for (int j = -half + 1; j < half; ++j) {
            for (int i = -half + 1; i < half; ++i) {
                const double gx = (at(i + 1, j) - at(i - 1, j)) / (2.0 * step);
                const double gy = (at(i, j + 1) - at(i, j - 1)) / (2.0 * step);
                const double slope = gx * gx + gy * gy;
                if (slope > best) {
                    best = slope;
                    const dvec3 p = site_ + east * (i * step) + north * (j * step);
                    cliff_ = unit(p) * at(i, j);
                    cliff_downhill_ = unit(-(east * gx + north * gy));
                }
            }
        }
        cliff_found_ = true;
        veach::log::info("slice", "cliff close-up: the steepest ground near the site rises {:.0f} degrees",
                         dmath::atan(std::sqrt(best)) / deg);
        return cliff_;
    }

    /// The point of a sphere's surface (its up) where `light` (a unit direction from the center) stands `elevation` up,
    /// on the great circle through it and `sun`, on the side away from the sun: night under a moon, or under the planet
    /// on its moon.
    [[nodiscard]] static dvec3 up_under(const dvec3& light, const dvec3& sun, double elevation) {
        dvec3 away = -(sun - light * math::dot(sun, light));
        away = length(away) > 1e-6 ? unit(away) : dvec3(0.0, 1.0, 0.0);
        const double tilt = 0.5 * pi - elevation;  // from the light toward the side away from the sun
        return unit(light * dmath::cos(tilt) + away * dmath::sin(tilt));
    }

    /// The camera for tour view `tour_`, body-fixed (the moon's frame for the planetshine views).
    void tour_view(dvec3& eye, dvec3& look, dvec3& up_hint, veach::Entity& camera_frame) {
        if (tour_ >= 10) {
            moon_view(eye, look, up_hint, camera_frame);
            return;
        }
        if (tour_ == 9) {
            // Down the slope from the steepest ground near the site, 7 m out and 1.7 m up, looking at it.
            const dvec3 cliff = steepest_near_site();
            const dvec3 up = unit(cliff);
            const dvec3 out = unit(cliff_downhill_ - up * math::dot(cliff_downhill_, up));
            dvec3 base = cliff + out * 7.0;
            base = unit(base) * ground_radius(base);
            eye = base + up * 1.7;
            look = cliff + up * 1.0;
            up_hint = up;
            return;
        }
        const vs::Orientation o = orientation();
        const dvec3 sun = o.to_body(sun_direction_inertial());
        if (tour_ == 1) {
            // From the pilot's eyes at the bottom of the hole, across it to its wall and the sky above the rim.
            const Kin k = walker_body();
            const dvec3 up = unit(k.r);
            eye = k.r + up * 0.7 + walker_heading_.forward * 0.45;  // in front of the pilot's box
            look = eye + walker_heading_.forward * 1.2 + up * 3.0;  // up the far wall to the rim and the sky
            up_hint = up;
            return;
        }
        if (tour_ == 2) {
            // 200 m over the landing site, looking along the ground away from the sun: haze on far terrain.
            const dvec3 up = unit(site_);
            dvec3 away = -(sun - up * math::dot(sun, up));
            away = length(away) > 1e-6 ? unit(away) : site_east_;
            eye = up * (ground_radius(up) + 200.0);
            look = eye + away * 1000.0 - up * 60.0;
            up_hint = up;
            return;
        }
        if (tour_ == 8) {
            // 2 km up on the day side, the sun up by 0.4 of the angle to the horizon, looking away from it just below
            // the horizon: the terminator and the night side beyond it, under a lit sky (ADR 0096). At s = 1 the
            // horizon is 1.4 degrees of the planet away; at s = 0.01, 14.
            const double altitude = 2000.0;
            const double r_site = ground_radius(unit(site_));
            const double horizon = dmath::acos(std::clamp(r_site / (r_site + altitude), 0.0, 1.0));
            const double elevation = 0.4 * horizon;
            const dvec3 site_up = unit(site_);
            dvec3 axis = math::cross(sun, site_up);
            axis = length(axis) > 1e-6 ? unit(axis) : site_east_;
            const dvec3 toward = unit(math::cross(axis, sun));
            const dvec3 up = unit(toward * dmath::cos(elevation) + sun * dmath::sin(elevation));
            const dvec3 away = -unit(sun - up * math::dot(sun, up));
            const double r = ground_radius(up);
            const double dip = dmath::acos(std::clamp(r / (r + altitude), 0.0, 1.0)) + 0.5 * deg;
            eye = up * (r + altitude);
            look = eye + (away * dmath::cos(dip) - up * dmath::sin(dip)) * 1000.0;
            up_hint = up;
            return;
        }
        // A point on the planet where the sun is 2 degrees up (sunset), or 3, 6, 10 and 18 degrees down (dusk,
        // twilight and the end of astronomical twilight), on the great circle through the site and the sun. At sunset,
        // looking toward the sun along the horizon; in twilight, away from it 30 degrees up, where the stars come out.
        constexpr std::array<double, 5> elevations{2.0, -3.0, -6.0, -10.0, -18.0};  // views 3 to 7
        const double elevation = elevations.at(tour_ - 3) * deg;
        const dvec3 site_up = unit(site_);
        dvec3 axis = math::cross(sun, site_up);
        axis = length(axis) > 1e-6 ? unit(axis) : site_east_;
        const dvec3 toward = unit(math::cross(axis, sun));  // perpendicular to the sun, on the site's side
        const dvec3 up = unit(toward * dmath::cos(elevation) + sun * dmath::sin(elevation));
        const dvec3 horizontal = unit(sun - up * math::dot(sun, up));
        eye = up * (ground_radius(up) + 300.0);
        look = tour_ == 3 ? eye + horizontal * 1000.0 + up * 10.0 : eye - horizontal * 1000.0 + up * 577.0;
        up_hint = up;
    }

    /// Views 10 to 12 (docs/specs/reflected-light/spec.md): moonlight on the planet's night side, the moon's dark side
    /// lit by the planet from orbit and on its ground. Logged with the phase angles.
    void moon_view(dvec3& eye, dvec3& look, dvec3& up_hint, veach::Entity& camera_frame) {
        if (moon_ == 0) {
            return;
        }
        const vs::StarSystem& sys = universe_->system();
        const std::int64_t tick = universe_->tick();
        const dvec3 star = sys.orbits.evaluate(sys.bodies.front().node, tick).position;
        const dvec3 planet = sys.orbits.evaluate(home_->node, tick).position;
        const vs::RealizedBody& moon = sys.bodies.at(moon_);
        const dvec3 moon_at = sys.orbits.evaluate(moon.node, tick).position;
        const double phase =
            dmath::acos(std::clamp(math::dot(unit(star - moon_at), unit(planet - moon_at)), -1.0, 1.0));
        if (tour_frames_ == 0) {
            veach::log::info("slice", "{}: the moon's phase angle {:.1f} degrees ({:.0f} % lit) seen from {}",
                             tour_name(tour_), phase / deg, 50.0 * (1.0 + dmath::cos(phase)), body_->name);
        }
        if (tour_ == 10) {
            // On the night side, the moon up 40 degrees (less when it is near the sun, so the sun stays 25 degrees
            // down), 100 m over the ground, looking toward the moon 15 degrees up: the moon and the moonlit ground.
            const vs::Orientation o = orientation();
            const dvec3 m = o.to_body(unit(moon_at - planet));
            const dvec3 sun = o.to_body(unit(star - planet));
            const double between = dmath::acos(std::clamp(math::dot(m, sun), -1.0, 1.0));
            const double elevation = std::clamp(between - 25.0 * deg, 5.0 * deg, 40.0 * deg);
            const dvec3 up = up_under(m, sun, elevation);
            const dvec3 toward = unit(m - up * math::dot(m, up));
            eye = up * (ground_radius(up) + 100.0);
            look = eye + (toward * dmath::cos(15.0 * deg) + up * dmath::sin(15.0 * deg)) * 1000.0;
            up_hint = up;
            return;
        }
        camera_frame = universe_->fixed_frame(moon_);
        const vs::Orientation o = universe_->orientation(moon_, tick);
        const dvec3 p = o.to_body(unit(planet - moon_at));
        const dvec3 sun = o.to_body(unit(star - moon_at));
        if (tour_ == 11) {
            // From 4 moon radii, between the planet and the moon's night side: the dark side under the planet's light
            // and whatever crescent the sun lights.
            dvec3 dark = -(sun - p * math::dot(sun, p));
            dark = length(dark) > 1e-6 ? unit(dark) : dvec3(0.0, 1.0, 0.0);
            const dvec3 from = unit(p * 0.8 + dark * 0.6);
            eye = from * (moon.radius * 4.0);
            look = dvec3(0.0);
            up_hint = unit(math::cross(from, math::cross(dvec3(0.0, 1.0, 0.0), from)) + dvec3(0.0, 1e-3, 0.0));
            return;
        }
        if (tour_ == 13) {
            // At the moon's landing site (daylight, the planet up: ADR 0146), 2 m over the ground, looking at the
            // planet: home in the moon's black sky.
            const Site s = site_on(moon);
            eye = s.up * (length(s.point) + 2.0);
            look = eye + p * 1000.0;
            up_hint = s.up;
            return;
        }
        // On the moon's night side, the planet up 25 degrees (less near the sun) behind the camera, 3 m over the
        // ground, looking away from it 5 degrees down: the ground lit by the planet alone, exposed for it.
        const double between = dmath::acos(std::clamp(math::dot(p, sun), -1.0, 1.0));
        const double elevation = std::clamp(between - 20.0 * deg, 5.0 * deg, 25.0 * deg);
        const dvec3 up = up_under(p, sun, elevation);
        const dvec3 toward = unit(p - up * math::dot(p, up));
        const auto density = universe_->density(moon_);
        const double ground = density != nullptr ? vs::surface_radius(*density, up) : moon.radius;
        eye = up * (ground + 3.0);
        look = eye + (-toward * dmath::cos(5.0 * deg) - up * dmath::sin(5.0 * deg)) * 1000.0;
        up_hint = up;
    }

    [[nodiscard]] dvec3 sun_direction_inertial() const {
        const vs::StarSystem& s = universe_->system();
        const vs::Pose star = s.orbits.evaluate(s.bodies.front().node, universe_->tick());
        const vs::Pose planet = s.orbits.evaluate(body_->node, universe_->tick());
        return unit(star.position - planet.position);
    }

    /// The weather at the subject for the readout (display only: never hashed).
    struct WeatherReadout {
        std::string weather, forecast, forced;
        double temperature = 0.0, precipitation = 0.0, wind_heading = 0.0;
        std::int64_t forecast_tick = -1;
        std::string forecast_key;  ///< the forced weather the forecast was made under (it follows a change)
    } conditions_;

    /// F3: the next condition forced over the planet (a WeatherOverride on the "weather_override" entity, faded in and
    /// out over a few seconds), after the last one the natural weather again.
    void force_weather(veach::World world) {
        const bool down = veach::action_down(world, weather_action.name);
        const bool edge = down && !last_weather_;
        last_weather_ = down;
        if (!edge) {
            return;
        }
        static constexpr std::array<std::string_view, 6> cycle{"clear", "partly_cloudy", "overcast",
                                                               "rain",  "thunderstorm",  "snow"};
        veach::Entity e = world.lookup("weather_override");
        if (!e.is_valid()) {
            e = world.entity("weather_override");
        }
        vs::WeatherOverride o = e.has<vs::WeatherOverride>() ? e.get<vs::WeatherOverride>() : vs::WeatherOverride{};
        const auto at = std::ranges::find(cycle, std::string_view(o.condition));
        const bool natural = !o.enabled || at == cycle.end();
        if (natural) {
            o.condition = std::string(cycle.front());
            o.enabled = true;
        } else if (at + 1 == cycle.end()) {
            o.enabled = false;  // the natural weather comes back over the fade
        } else {
            o.condition = std::string(*(at + 1));
        }
        e.set(o);
        conditions_.forecast_tick = -1;  // the forecast follows
        veach::log::info("slice", "weather: {}", o.enabled ? o.condition : std::string("natural"));
    }

    [[nodiscard]] static std::string forced_condition(veach::World world) {
        const veach::Entity e = world.lookup("weather_override");
        const vs::WeatherOverride* o = e.is_valid() ? e.try_get<vs::WeatherOverride>() : nullptr;
        return o != nullptr && o->enabled ? o->condition : std::string();
    }

    void sample_weather(veach::World world) {
        const Kin k = on_foot_ ? walker_body() : craft_body();
        const double height = std::max(length(k.r) - flight_ground(k.r), 0.0);
        const std::int64_t tick = universe_->tick();
        const vs::WeatherSample w =
            vs::weather_effective(world, *weather_, body_->index, k.r, std::max(height, 2.0), tick);
        conditions_.weather = w.atmosphere ? std::string(vs::condition(w)) : "vacuum";
        conditions_.forced = forced_condition(world);
        conditions_.temperature = w.temperature_c;
        conditions_.precipitation = w.precipitation;
        // The next nine hours, every 3 h of the clock: refreshed each 10 minutes of it, and as forced weather fades
        // in or out (it holds in the forecast).
        constexpr std::int64_t hour = std::int64_t{3600} * 60;
        const std::vector<vs::ActiveWeatherOverride> overrides = vs::weather_overrides(world, *universe_, body_->index);
        std::string key;
        for (const vs::ActiveWeatherOverride& o : overrides) {
            key += std::format("{:.1f}/{:.1f}/{:.1f};", o.weight, o.weather.cover, o.weather.precipitation);
        }
        if (w.atmosphere && (conditions_.forecast_tick < 0 || tick - conditions_.forecast_tick >= hour / 6 ||
                             tick < conditions_.forecast_tick || key != conditions_.forecast_key)) {
            conditions_.forecast_tick = tick;
            conditions_.forecast_key = key;
            const auto model = weather_->model(body_->index);
            const dvec3 ground = unit(k.r) * ground_radius(k.r);
            std::string text;
            for (int i = 1; i <= 3; ++i) {
                vs::WeatherSample f = model->sample(model->at(tick + 3 * i * hour), ground, 2.0);
                vs::apply_weather_overrides(overrides, ground, body_->radius, universe_->system().scale.s_a, f);
                std::string c(vs::condition(f));
                std::ranges::replace(c, '_', ' ');
                text += std::format("{}{} h {}", i > 1 ? "   " : "", 3 * i, c);
            }
            conditions_.forecast = text;
        }
        // Where the wind comes from, clockwise from north.
        const vs::LocalFrame f = frame_at(unit(k.r));
        const dvec3 from = -w.wind_mean;
        const double heading = dmath::atan2(math::dot(from, f.east), math::dot(from, f.north)) / deg;
        conditions_.wind_heading = heading < 0.0 ? heading + 360.0 : heading;
    }

    [[nodiscard]] std::string mode() const {
        if (on_foot_) {
            return "on_foot";
        }
        if (landed_) {
            return "landed";
        }
        if (command_.thrust) {
            return "thrust";
        }
        if (!command_.engine) {
            return "coasting";
        }
        if (command_.orbit) {
            return "orbit";
        }
        return command_.cruise ? "cruise" : "assisted";
    }

    [[nodiscard]] SliceReadout readout() const {
        SliceReadout r;
        r.tick = universe_->tick();
        r.step = steps_;
        r.mode = mode();
        r.scale = universe_->system().scale.s_p;
        r.top = top_;
        r.engine = command_.engine;
        r.landed = landed_;
        r.digs = digs_;
        r.colliders = static_cast<std::uint32_t>(physics_->scene_info(surface_).colliders);
        r.scatter_colliders = scatter_colliders_;
        r.pitch = pitch_ / deg;
        r.jumps = jumps_;
        Kin k = on_foot_ ? walker_body() : craft_body();
        const vs::Heading& h = on_foot_ ? walker_heading_ : heading_;
        const double lift = on_foot_ ? 0.0 : craft_half_.y;
        r.frame = on_foot_ || craft_frame_ == vs::FlightFrame::body_fixed ? "body_fixed" : "inertial";
        r.scene = on_foot_ || craft_scene_ == vs::FlightScene::surface ? "surface" : "free_flight";
        r.altitude = length(k.r) - body_->radius - lift;
        const double ground = on_foot_ ? ground_radius(k.r) : flight_ground(k.r);
        r.height = length(k.r) - ground - lift;
        r.speed = length(k.v);
        r.cap = command_.cruise ? vs::cruise_limit(governor_, params_, r.altitude, r.height, top_)
                                : governor_.cap(r.height);
        const dvec3 up = unit(k.r);
        r.v_up = math::dot(k.v, up);
        r.v_right = math::dot(k.v, h.right());
        r.v_forward = math::dot(k.v, h.forward);
        const dvec3 to_site = site_ - k.r;
        const dvec3 flat = to_site - up * math::dot(to_site, up);
        r.to_right = math::dot(flat, h.right());
        r.to_forward = math::dot(flat, h.forward);
        const vs::UniverseWorld::LocalSun sun = universe_->local_sun(body_->index, k.r, universe_->tick());
        r.latitude = sun.latitude / deg;
        r.longitude = sun.longitude / deg;
        r.local_solar_time = sun.local_solar_time;
        r.sun_elevation = sun.elevation / deg;
        r.wind = length(air_.wind);
        r.air_density = air_.density;
        r.sea_altitude = length(k.r) - (sea_radius_ ? *sea_radius_ : body_->radius) - lift;
        // The orbit: inertial velocity in the body's axes (the planet's non-rotating frame at this tick).
        const dvec3 v_inertial = k.v + math::cross(omega_b(), k.r);
        r.orbital_speed = length(v_inertial);
        r.circular_speed = std::sqrt(body_->gm / length(k.r));
        const vs::Conic orbit = vs::conic_of({.position = k.r, .velocity = v_inertial}, body_->gm);
        r.periapsis = orbit.periapsis - body_->radius;
        r.apoapsis = orbit.bound() ? orbit.apoapsis - body_->radius : -1.0;
        r.boost = command_.boost;
        r.limited_by = command_.engine && command_.underpowered ? "underpowered: the lift is below the weight" : "";
        // What the assist brakes a descent with here (a ship: 0.8 of its lift over gravity, at most the authored).
        r.braking = params_.landing_braking;
        if (params_.per_axis() && !on_foot_) {
            const double g = length(vs::gravity(*home_, craft_body().r));
            r.braking = std::min(r.braking, 0.8 * std::max(params_.axis_acceleration[2] - g, 0.0));
        }
        r.craft_length = 2.0 * craft_half_.z;
        r.craft_width = 2.0 * craft_half_.x;
        r.craft_height = 2.0 * craft_half_.y;
        r.engine_swaps = engine_swaps_;
        if (const vs::TimeWarp* w = universe_entity_.is_valid() ? universe_entity_.try_get<vs::TimeWarp>() : nullptr) {
            r.warp = w->rate;
            r.warp_requested = w->requested;
            r.warp_limited_by = w->limited_by;
        }
        r.weather = conditions_.weather;
        r.weather_forced = conditions_.forced;
        r.forecast = conditions_.forecast;
        r.temperature = conditions_.temperature;
        r.precipitation = conditions_.precipitation;
        r.wind_heading = conditions_.wind_heading;
        if (on_foot_) {
            r.walked = length(k.r - exit_point_);
            r.depth = digs_ > 0 ? dig_ground_ - length(k.r) : ground - length(k.r);
            r.view_forward = math::dot(k.v, view_heading_.forward);
            r.view_right = math::dot(k.v, view_heading_.right());
        }
        r.px = k.r.x;
        r.py = k.r.y;
        r.pz = k.r.z;
        r.heading = compass(k.r, h.forward);
        r.view_heading = compass(k.r, on_foot_ ? view_heading_.forward : h.forward);
        r.flight = steering_ ? "steer" : "assist";
        if (steering_ && !on_foot_) {
            const vs::Heading a = vs::attitude_axes(steer_.attitude);
            const dvec3 side = math::cross(a.forward, up);
            r.pitch = dmath::asin(std::clamp(math::dot(a.forward, up), -1.0, 1.0)) / deg;
            if (math::dot(side, side) > 1e-9) {
                const dvec3 right = unit(side);
                const dvec3 roof = math::cross(right, a.forward);
                r.roll = dmath::atan2(math::dot(a.up, right), math::dot(a.up, roof)) / deg;
            }
            r.aim_offset = dmath::acos(std::clamp(math::dot(a.forward, steer_.aim), -1.0, 1.0)) / deg;
            r.throttle = steer_.throttle;
            r.drift = steer_.drift;
        }
        travel_readout(r, k);
        return r;
    }

    /// Degrees clockwise from north of `forward` at `at` (0 north, 90 east): the readout's, never simulated.
    [[nodiscard]] static double compass(const dvec3& at, const dvec3& forward) {
        const vs::LocalFrame f = frame_at(unit(at));
        const double d = dmath::atan2(math::dot(forward, f.east), math::dot(forward, f.north)) / deg;
        return d < 0.0 ? d + 360.0 : d;
    }

    [[nodiscard]] static std::string clock_text(double hours) {
        const auto minutes = static_cast<int>(std::floor(hours * 60.0));
        return std::format("{:02}:{:02}", (minutes / 60) % 24, minutes % 60);
    }

    void log_readout(const SliceReadout& r) const {
        veach::log::info("slice",
                         "{:7.1f} s {:9} {:10} {:11} altitude {:11.1f} m, height {:10.1f} m, speed {:8.1f} m/s (cap "
                         "{:.0f}), local solar time {} at {:.2f}° {:.2f}° (sun {:.1f}° up), s = {}, {:.1f} ms/frame",
                         static_cast<double>(r.step) * dt, r.mode, r.frame, r.scene, r.altitude, r.height, r.speed,
                         r.cap, clock_text(r.local_solar_time), r.latitude, r.longitude, r.sun_elevation, r.scale,
                         frame_ms_);
    }

    /// The canonical state: the tick, the craft's scene, frame, origin and Jolt state, the character, the headings,
    /// the edits and the installed colliders.
    [[nodiscard]] std::uint64_t hash() const {
        Hasher h;
        h.add(static_cast<std::uint64_t>(universe_->tick()));
        h.add(static_cast<std::uint64_t>(physics_->tick()));
        const ph::SceneInfo s = physics_->scene_info(physics_->scene_of(craft_));
        const ph::BodyState b = physics_->state(craft_);
        h.add(static_cast<std::uint64_t>(craft_scene_) | (static_cast<std::uint64_t>(craft_frame_) << 8));
        h.add(s.origin);
        h.add(s.velocity);
        h.add(static_cast<std::uint64_t>(s.origin_tick));
        h.add(b.position);
        h.add(b.rotation);
        h.add(b.linear_velocity);
        h.add(heading_.up);
        h.add(heading_.forward);
        if (steering_) {
            // Steered flight's state (none while the heading assist flies: its hashes as before).
            h.add(dvec3(steer_.attitude.x, steer_.attitude.y, steer_.attitude.z));
            h.add(dvec3(steer_.attitude.w, steer_.throttle, steer_.drift ? 1.0 : 0.0));
            h.add(steer_.rate);
            h.add(steer_.aim);
            h.add(steer_.drift_velocity);
            h.add(static_cast<std::uint64_t>(engine_on_) | (static_cast<std::uint64_t>(touch_steps_) << 8));
        }
        if (on_foot_) {
            const ph::CharacterState c = physics_->character(walker_);
            h.add(c.position);
            h.add(c.linear_velocity);
            h.add(static_cast<std::uint64_t>(c.ground));
            h.add(walker_heading_.up);
            h.add(walker_heading_.forward);
        }
        h.add(static_cast<std::uint64_t>(digs_));
        if (ship_) {
            h.add(vs::ship_record_hash(*ship_));  // a part swapped mid-run is in the state
        }
        h.add(terrain_->edits().hash());
        for (const ph::ColliderInfo& c : physics_->colliders(surface_)) {
            h.add(static_cast<std::uint64_t>(c.key.level));
            h.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.key.x)) |
                  (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.key.y)) << 32));
            h.add(static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.key.z)));
            h.add(c.shape_hash);
        }
        if (scatter_ != nullptr) {
            for (const std::uint64_t id : scatter_->collider_ids(fixed_)) {
                h.add(id);  // the trees and rocks with a collider (none: the hash as before them)
            }
        }
        return h.value;
    }

    // ---- Demo: screenshots and frame times -------------------------------------------------------------------

    void shot(veach::World world, std::string_view name) {
        if (shots_.empty()) {
            return;
        }
        auto* renderer = veach::services(world).find<veach::render::Renderer>();
        if (renderer == nullptr) {
            return;
        }
        std::filesystem::create_directories(shots_);
        const double s = universe_->system().scale.s_p;
        renderer->request_screenshot(std::filesystem::path(shots_) /
                                     std::format("slice_s{}_{:03}_{}.png", s, shot_++, name));
        auto* device = veach::services(world).find<veach::rhi::Device>();
        std::string passes;
        if (device != nullptr) {
            const veach::rhi::FrameTimings t = device->last_frame_timings();
            for (const veach::rhi::PassTiming& p : t.passes) {
                passes += std::format(" {} {:.3f}", p.name, p.gpu_ms);
            }
            veach::log::info("slice",
                             "frame times at '{}': cpu {:.2f} ms/frame, gpu {:.3f} ms (both smoothed over about 10 "
                             "frames); last frame's passes:{}; sky visibility {:.2f} within {:.1f} m",
                             name, frame_ms_, gpu_ms_, passes, sky_.visibility, sky_.reach);
        }
    }

    void altitude_shots(veach::World world, const SliceReadout& r) {
        struct Mark {
            double altitude;
            const char* name;
        };
        const std::array<Mark, 6> marks{{{body_->radius * 0.5, "high"},
                                         {top_ * 1.05, "atmosphere_top"},
                                         {top_ * 0.3, "in_atmosphere"},
                                         {10000.0, "10km"},
                                         {2000.0, "2km"},
                                         {200.0, "200m"}}};
        for (std::size_t i = 0; i < marks.size(); ++i) {
            if ((altitude_marks_ & (1u << i)) == 0 && r.height < marks[i].altitude && r.step > 200) {
                altitude_marks_ |= 1u << i;
                shot(world, marks[i].name);
            }
        }
    }

    // ---- Popping measurements (docs/research/spikes/terrain-lod/README.md) ---------------------------------------
    //   VEACH_SLICE_STRIP=n     a screenshot every n steps of the descent
    //   VEACH_SLICE_HOLD=m      once the craft is m meters above the ground, the camera stops there (the craft
    //                           hidden) while terrain streams around it: a screenshot every step for
    //                           VEACH_SLICE_HOLD_FRAMES (300) steps, then the app quits
    //   VEACH_SLICE_SIZE=WxH    the window's size (smaller screenshots)

    void read_measurement_options(veach::World world) {
        const auto number = [](const char* name) {
            const std::string text = veach::env(name).value_or("");
            return text.empty() ? 0.0 : std::strtod(text.c_str(), nullptr);
        };
        strip_every_ = static_cast<std::int64_t>(number("VEACH_SLICE_STRIP"));
        hold_altitude_ = number("VEACH_SLICE_HOLD");
        const double frames = number("VEACH_SLICE_HOLD_FRAMES");
        hold_left_ = frames > 0.0 ? static_cast<std::int64_t>(frames) : 300;
        const std::string size = veach::env("VEACH_SLICE_SIZE").value_or("");
        if (const std::size_t x = size.find('x'); x != std::string::npos) {
            const auto w = static_cast<std::uint32_t>(std::strtod(size.substr(0, x).c_str(), nullptr));
            const auto h = static_cast<std::uint32_t>(std::strtod(size.substr(x + 1).c_str(), nullptr));
            world.each([&](veach::Entity e, veach::Window& window) {
                if (e.has<veach::PrimaryWindow>() && w > 0 && h > 0) {
                    window.width = w;
                    window.height = h;
                    e.modified<veach::Window>();
                }
            });
        }
    }

    void measurement_shots(veach::World world, const SliceReadout& r) {
        const bool descending = pilot_.phase() == Autopilot::Phase::descend;
        if (strip_every_ > 0 && descending && steps_ % strip_every_ == 0) {
            shot(world, std::format("strip_{:.0f}m", r.height));
        }
        if (hold_altitude_ > 0.0 && !holding_ && descending && r.height < hold_altitude_ && r.step > 200) {
            holding_ = true;
            craft_entity_.remove<veach::RuntimeMeshInstance>();
            veach::log::info("slice", "hold at {:.0f} m above the ground for {} steps", r.height, hold_left_);
        }
        if (holding_) {
            shot(world, "hold");
            if (--hold_left_ <= 0) {
                world.quit();
            }
        }
    }

    std::int64_t strip_every_ = 0, hold_left_ = 0;
    double hold_altitude_ = 0.0;
    bool holding_ = false, held_ = false;
    dvec3 held_eye_{0.0}, held_look_{0.0}, held_up_{0.0};
    veach::Entity lod_viewer_;

    bool started_ = false;
    vs::UniverseWorld* universe_ = nullptr;
    const vs::RealizedBody* home_ = nullptr;
    const vs::RealizedBody* body_ = nullptr;           ///< the body flown over: home, or a moon (ADR 0146)
    std::vector<std::uint32_t> reachable_;             ///< the bodies with terrain
    std::map<std::uint32_t, Site> sites_;              ///< the landing site chosen on each body
    const vs::RealizedBody* travel_target_ = nullptr;  ///< where travel went last (the readout's)
    std::uint32_t anchors_ = 0, body_changes_ = 0;
    bool last_travel_ = false;
    vs::Weather* weather_ = nullptr;
    std::shared_ptr<const vx::ProgramDensity> density_;
    vx::TerrainBody* terrain_ = nullptr;
    ph::PhysicsWorld* physics_ = nullptr;
    veach::Entity inertial_, fixed_;
    double omega_ = 0.0;
    vs::HandoffBands bands_;
    vs::Governor governor_;
    vs::CraftParams params_;
    double top_ = 0.0;
    double up_alpha_ = 0.0;
    double level_alpha_ = 0.0;
    double pitch_ = 0.0;  ///< rad, the craft's nose above its heading (coasting above the air)

    dvec3 site_{0.0}, site_up_{0.0, 1.0, 0.0}, site_east_{1.0, 0.0, 0.0};
    dvec3 cliff_{0.0}, cliff_downhill_{1.0, 0.0, 0.0};  ///< the cliff close-up's target (steepest_near_site)
    bool cliff_found_ = false;
    double site_slope_ = 0.0;
    double craft_ground_ = 0.0;  ///< the surface radius under the craft at the start of this step
    ph::SceneId surface_{}, flight_{};
    std::unique_ptr<veach::TerrainColliders> colliders_;

    ph::BodyId craft_{};
    vs::FlightFrame craft_frame_ = vs::FlightFrame::inertial;
    vs::FlightScene craft_scene_ = vs::FlightScene::free_flight;
    vs::Heading heading_;
    vs::FlightCommand command_;
    vs::WeatherModel::Air air_;  ///< the air at the craft this step (canonical weather)
    Controls controls_;
    bool last_exit_ = false, last_dig_ = false, last_warp_up_ = false, last_warp_down_ = false, last_weather_ = false;
    // Steered flight (FlightSteer, VCH-229): canonical while steering_.
    bool steering_ = false;
    vs::SteerState steer_;
    bool engine_on_ = false;  ///< the steered craft's engine (Space toggles it; R or W start it; touchdown stops it)
    bool engine_toggle_edge_ = false, last_engine_toggle_ = false;
    std::int64_t touch_steps_ = 0;  ///< steps the steered craft has sat on the ground with nothing asked
    double steer_level_ = 1.0;      ///< how much the assist levelled it this step
    bool steer_turn_ = false;       ///< whether it turned toward the reticle this step
    // The steered chase camera and the HUD's markers (display only, never hashed).
    dvec3 cam_fwd_{0.0, 0.0, -1.0}, cam_up_{0.0, 1.0, 0.0};
    bool cam_valid_ = false;
    dvec3 foot_pivot_{0.0};      ///< the third-person camera's pivot over the shoulder (display)
    bool pilot_hidden_ = false;  ///< the camera is too close to the character: it is not drawn
    std::optional<math::vec2> reticle_px_, nose_px_, velocity_px_;
    veach::Entity hud_reticle_, hud_nose_, hud_velocity_;
    Slice options_;
    dvec3 craft_half_ = box_half;       ///< half the craft collider's box
    ph::Shape craft_shape_;             ///< the box, or a ship's compound of its parts' hulls
    double exit_offset_ = exit_offset;  ///< m right of the craft's center where the pilot gets out
    double pitch_rate_ = 0.6;           ///< rad/s, FlightAssist::pitch_rate (or its yaw rate)
    bool last_swap_ = false;
    std::uint32_t engine_swaps_ = 0;
    double craft_mass_ = box_mass;
    std::optional<vs::ShipRecord> ship_;  ///< Slice::craft == "ship"
    vs::ShipStatSheet ship_stats_;
    dvec3 ship_offset_{0.0};  ///< the ship's origin from the collider's center
    veach::Entity ship_entity_;
    veach::Entity universe_entity_;
    std::optional<double> sea_radius_;                  ///< the sea's still level from the center, if home has a sea
    std::shared_ptr<const veach::water::Ocean> ocean_;  ///< home's ocean (its mask says where the sea is)
    std::uint32_t hole_digs_ = 0;                       ///< brush ops in the current hole
    bool landed_ = false;
    std::int64_t rest_steps_ = 0;  ///< steps the craft has been still in the surface scene, engine off
    std::int64_t landed_since_ = -1;
    std::uint64_t landing_hash_ = 0;

    bool on_foot_ = false;
    ph::CharacterId walker_{};
    vs::Heading walker_heading_;
    vs::Heading view_heading_;  ///< on foot: the camera's heading, the walk's reference (canonical)
    bool jump_edge_ = false, last_jump_ = false;
    std::uint32_t jumps_ = 0;
    veach::ScatterBodies* scatter_ = nullptr;
    std::uint32_t scatter_colliders_ = 0, scatter_most_ = 0;
    std::uint64_t scatter_cells_placed_ = 0, scatter_steps_ = 0;
    double scatter_ms_ = 0.0, scatter_ms_max_ = 0.0;
    dvec3 exit_point_{0.0};
    std::uint32_t digs_ = 0;
    dvec3 dig_center_{0.0};
    double dig_ground_ = 0.0;

    std::int64_t steps_ = 0;
    std::int64_t start_tick_ = 0;
    std::uint32_t handoffs_ = 0, recenters_ = 0, collider_installs_ = 0;
    std::vector<vx::ColliderProbe> last_probes_;  ///< what the last step's colliders were asked for (a loading check)
    std::string last_mode_;

    veach::Entity craft_entity_, pilot_entity_, camera_;
    veach::AssetId pilot_mesh_;

    bool autopilot_ = false;
    Autopilot pilot_;
    Autopilot::Phase last_phase_ = Autopilot::Phase::coast;
    Controls autopilot_controls_;
    dvec3 arm_from_{0.0}, arm_to_{0.0}, arm_eye_{0.0};  ///< the camera's last spring arm and the eye it gave
    std::uint32_t arm_digs_ = 0;
    bool arm_valid_ = false;
    std::optional<BenchPilot> bench_;  ///< VEACH_SLICE_BENCH
    std::optional<SteerDemo> demo_;    ///< VEACH_SLICE_DEMO=loop
    SteerDemo::Phase last_demo_phase_ = SteerDemo::Phase::settle;
    Controls demo_controls_;
    BenchPilot::Phase last_bench_phase_ = BenchPilot::Phase::settle;
    Controls bench_controls_;
    std::string shots_;
    std::uint32_t shot_ = 0, altitude_marks_ = 0, done_frames_ = 0;
    std::uint32_t tour_ = 0, tour_frames_ = 0;  ///< the demo's extra view (0: none) and frames on it
    std::uint32_t moon_ = 0;                    ///< home's first moon with terrain (0: none)
    veach::SkyVisibility sky_;
    double frame_ms_ = 0.0, gpu_ms_ = 0.0, last_frame_ = 0.0;
    float render_scale_ = 1.0f;  ///< the renderer's last (RenderScale)
};
}  // namespace

std::array<std::int32_t, 5> raw_axes(const Controls& c) {
    const std::array<std::int32_t, 5> values{c.lift, c.right, c.forward, c.yaw, c.engine};
    std::array<std::int32_t, 5> out{};
    for (std::size_t i = 0; i < values.size(); ++i) {
        const double v = fixed(values.at(i));
        const auto d = static_cast<double>(axis_actions.at(i).dead_zone);
        const double raw = v == 0.0 ? 0.0 : (v < 0.0 ? -1.0 : 1.0) * (d + std::abs(v) * (1.0 - d));
        out.at(i) = veach::quantize_axis(raw);
    }
    return out;
}

namespace {

/// The slice's terrain layers (terrain_layers.json): the Quixel scans in local-assets/ (VEACH_LOCAL_ASSETS, else
/// next to the repository's apps/), cooked once into local-assets/cache; the toolbox's procedural layers for any
/// that are missing. Provided before the startup script sets the Universe, which builds the surfaces from them.
void load_terrain_layers(veach::World& world) {
    veach::Services& registry = veach::services(world);
    const std::filesystem::path project = registry.get<veach::AssetServer>().root();
    const std::filesystem::path config_path = project / "terrain_layers.json";
    std::ifstream in(config_path, std::ios::binary);
    if (!in) {
        return;  // the toolbox's procedural library
    }
    const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::filesystem::path local = veach::env("VEACH_LOCAL_ASSETS")
                                            .transform([](const std::string& p) { return std::filesystem::path(p); })
                                            .value_or(project / ".." / ".." / "local-assets");
    auto config = veach::read_terrain_library_config(json, local, veach::space::surface_layers());
    if (!config) {
        veach::log::error("slice", config.error());
        return;
    }
    auto library = veach::load_terrain_library(config->layers, config->settings, registry.get<veach::JobSystem>());
    if (!library) {
        veach::log::error("slice", library.error());
        return;
    }
    static std::shared_ptr<veach::TerrainLayers> held;  // the service outlives the module's systems
    held = std::make_shared<veach::TerrainLayers>(veach::TerrainLayers{*library});
    registry.provide<veach::TerrainLayers>(*held);
}

}  // namespace

SliceModule::SliceModule(veach::World& world) {
    world.module<SliceModule>();
    world.component<Slice>()
        .member(&Slice::orbit_altitude, "orbit_altitude")
        .member(&Slice::autopilot, "autopilot")
        .member(&Slice::start, "start")
        .member(&Slice::site, "site")
        .member(&Slice::latitude, "latitude")
        .member(&Slice::longitude, "longitude")
        .member(&Slice::local_time, "local_time")
        .member(&Slice::hud, "hud")
        .member(&Slice::sun_elevation, "sun_elevation")
        .member(&Slice::camera_pitch, "camera_pitch")
        .member(&Slice::camera_yaw, "camera_yaw")
        .member(&Slice::camera_turn, "camera_turn")
        .member(&Slice::craft, "craft")
        .member(&Slice::ship_type, "ship_type")
        .member(&Slice::ship_style, "ship_style")
        .member(&Slice::ship_seed, "ship_seed")
        .member(&Slice::body, "body")
        .member(&Slice::flight, "flight")
        .add<veach::Scriptable>();
    world.component<SliceReadout>()
        .member(&SliceReadout::tick, "tick")
        .member(&SliceReadout::step, "step")
        .member(&SliceReadout::mode, "mode")
        .member(&SliceReadout::frame, "frame")
        .member(&SliceReadout::scene, "scene")
        .member(&SliceReadout::scale, "scale")
        .member(&SliceReadout::altitude, "altitude")
        .member(&SliceReadout::height, "height")
        .member(&SliceReadout::speed, "speed")
        .member(&SliceReadout::cap, "cap")
        .member(&SliceReadout::top, "top")
        .member(&SliceReadout::v_up, "v_up")
        .member(&SliceReadout::v_right, "v_right")
        .member(&SliceReadout::v_forward, "v_forward")
        .member(&SliceReadout::to_right, "to_right")
        .member(&SliceReadout::to_forward, "to_forward")
        .member(&SliceReadout::latitude, "latitude")
        .member(&SliceReadout::longitude, "longitude")
        .member(&SliceReadout::local_solar_time, "local_solar_time")
        .member(&SliceReadout::sun_elevation, "sun_elevation")
        .member(&SliceReadout::wind, "wind")
        .member(&SliceReadout::air_density, "air_density")
        .member(&SliceReadout::sea_altitude, "sea_altitude")
        .member(&SliceReadout::orbital_speed, "orbital_speed")
        .member(&SliceReadout::circular_speed, "circular_speed")
        .member(&SliceReadout::periapsis, "periapsis")
        .member(&SliceReadout::apoapsis, "apoapsis")
        .member(&SliceReadout::warp, "warp")
        .member(&SliceReadout::warp_requested, "warp_requested")
        .member(&SliceReadout::warp_limited_by, "warp_limited_by")
        .member(&SliceReadout::boost, "boost")
        .member(&SliceReadout::limited_by, "limited_by")
        .member(&SliceReadout::braking, "braking")
        .member(&SliceReadout::craft_length, "craft_length")
        .member(&SliceReadout::craft_width, "craft_width")
        .member(&SliceReadout::craft_height, "craft_height")
        .member(&SliceReadout::engine_swaps, "engine_swaps")
        .member(&SliceReadout::weather, "weather")
        .member(&SliceReadout::weather_forced, "weather_forced")
        .member(&SliceReadout::forecast, "forecast")
        .member(&SliceReadout::temperature, "temperature")
        .member(&SliceReadout::precipitation, "precipitation")
        .member(&SliceReadout::wind_heading, "wind_heading")
        .member(&SliceReadout::engine, "engine")
        .member(&SliceReadout::landed, "landed")
        .member(&SliceReadout::walked, "walked")
        .member(&SliceReadout::depth, "depth")
        .member(&SliceReadout::digs, "digs")
        .member(&SliceReadout::colliders, "colliders")
        .member(&SliceReadout::scatter_colliders, "scatter_colliders")
        .member(&SliceReadout::pitch, "pitch")
        .member(&SliceReadout::jumps, "jumps")
        .member(&SliceReadout::heading, "heading")
        .member(&SliceReadout::view_heading, "view_heading")
        .member(&SliceReadout::view_forward, "view_forward")
        .member(&SliceReadout::view_right, "view_right")
        .member(&SliceReadout::px, "px")
        .member(&SliceReadout::py, "py")
        .member(&SliceReadout::pz, "pz")
        .member(&SliceReadout::hash_hi, "hash_hi")
        .member(&SliceReadout::hash_lo, "hash_lo")
        .member(&SliceReadout::landing_hi, "landing_hi")
        .member(&SliceReadout::landing_lo, "landing_lo")
        .member(&SliceReadout::body, "body")
        .member(&SliceReadout::target, "target")
        .member(&SliceReadout::target_distance, "target_distance")
        .member(&SliceReadout::gravity, "gravity")
        .member(&SliceReadout::flight, "flight")
        .member(&SliceReadout::throttle, "throttle")
        .member(&SliceReadout::roll, "roll")
        .member(&SliceReadout::aim_offset, "aim_offset")
        .member(&SliceReadout::drift, "drift")
        .add<veach::Scriptable>();
    for (const AxisAction& a : axis_actions) {
        veach::bind_axis(world, a.name,
                         {.source = a.axis, .negative = a.negative, .positive = a.positive, .dead_zone = a.dead_zone});
    }
    for (const AxisAction& a : steer_axes) {
        veach::bind_axis(world, a.name,
                         {.source = a.axis, .negative = a.negative, .positive = a.positive, .dead_zone = a.dead_zone});
    }
    for (const ButtonAction& b : {drift_action, engine_toggle_action}) {
        veach::bind_action(world, b.name, b.key, b.pad);
    }
    for (const ButtonAction& b :
         {exit_action, dig_action,       boost_action,      orbit_action,   warp_up_action,   warp_down_action,
          jump_action, pitch_up_action,  pitch_down_action, travel_action,  help_action,      hud_action,
          quit_action, look_left_action, look_right_action, look_up_action, look_down_action, look_reset_action,
          view_action, weather_action,   swap_action,       click_action}) {
        veach::bind_action(world, b.name, b.key, b.pad);
    }
    // The mouse turns the camera too (radians per window point; up looks up).
    veach::bind_axis(world, "slice_look_x", {.source = veach::Axis::mouse_x, .sensitivity = 0.004f});
    veach::bind_axis(world, "slice_look_y", {.source = veach::Axis::mouse_y, .sensitivity = 0.004f});

    // The scene renderer (real-time and photo mode) with the standard and terrain materials: terrain chunks and the
    // craft are runtime meshes.
    if (auto* renderer = veach::services(world).find<veach::render::Renderer>()) {
        renderer->add_feature(std::make_unique<veach::render::SceneRenderer>(
            veach::render::SceneShaders{slice_shaders::path_tracer(), slice_shaders::realtime_visibility(),
                                        slice_shaders::realtime_shade_bins()},
            slice_shaders::material_kinds, veach::services(world).get<veach::AssetServer>()));
        load_terrain_layers(world);
    }

    auto game = std::make_shared<Game>();
    // In a window, a loading screen from the first frame: the planet's genesis, then the ground around the site (the
    // start re-arms it once the site is known). Headless runs never get one.
    auto* registry = veach::find_services(world);
    const veach::Platform* platform = registry != nullptr ? registry->find<veach::Platform>() : nullptr;
    if (platform != nullptr && platform->backend() != veach::PlatformBackend::headless) {
        veach::begin_loading(world, "VEACH  -  the first slice");
    }
    if (auto* checks = registry != nullptr ? registry->find<veach::LoadingChecks>() : nullptr) {
        checks->add("slice colliders", "Landing pad", [game](veach::World&) { return game->collider_progress(); });
    }
    // The slice lives on an entity named "slice", made here if the script did not set Slice: immediate(), it creates
    // entities and physics scenes.
    world.system("SliceStep").kind<veach::phase::Simulation>().immediate().run([game](veach::Iter& it) {
        veach::World w = it.world();
        veach::Entity e = w.lookup("slice");
        if (!e.is_valid()) {
            e = w.entity("slice");
        }
        if (!game->started()) {
            const Slice* options = e.try_get<Slice>();
            game->start(w, options != nullptr ? *options : Slice{});
            if (!game->started()) {
                return;
            }
        }
        game->simulate(w);
    });
    world.system("SlicePublish").kind<veach::phase::PostSimulation>().immediate().run([game](veach::Iter& it) {
        if (!game->started()) {
            return;
        }
        veach::World w = it.world();
        game->publish(w, w.lookup("slice"));
    });
    world.system("SliceFrameTime").kind<veach::phase::Render>().run([game](veach::Iter& it) {
        veach::World w = it.world();
        game->time_frame(w);
        game->cursor(w);
    });
}

void import_modules(veach::Engine& engine) {
    engine.import<veach::PhysicsModule>();          // scenes per frame, the gravity hook (VCH-113)
    engine.import<veach::TerrainModule>();          // voxel terrain, streamed and drawn (VCH-114)
    engine.import<veach::NatureModule>();           // procedural plants and rocks (ADR 0117)
    engine.import<veach::ScatterModule>();          // biomes' scatter sets on the ground (VCH-159)
    engine.import<veach::space::UniverseModule>();  // the realized universe: frames, terrain, gravity, sky
    engine.import<veach::space::SpaceMcpModule>();  // orrery_state and generate_system over MCP
    engine.import<veach::space::ShipModule>();      // generated ships (VCH-206, VCH-207)
    engine.import<SliceModule>();                   // the craft, the pilot, the dig
}

}  // namespace slice
