#pragma once

// The universe in a world (docs/specs/first-slice/spec.md, ADR 0088): the realization layer's star system as
// entities. Import with engine.import<veach::space::UniverseModule>() after veach::PhysicsModule and
// veach::TerrainModule; nothing happens until an entity gets a `Universe` (the creator's settings, from a startup
// script or MCP):
//
//   veach.spawn("universe"):set(c.Universe, { seed = "42", system = "S:1000400100008000", scale = 0.01 })
//
// Setting it realizes the system (veach/space/realization.hpp) and builds:
//
//   universe (the settings and its UniverseClock)
//     system            ReferenceFrame, inertial: the star system's frame, the root of every body
//       star, b1, ...   ReferenceFrame, inertial, radial up: each body's center, on rails (ADR 0048)
//         fixed         ReferenceFrame, rotating, radial up: the body-fixed frame (spin and axial tilt, ADR 0048)
//
// Each fixed step, in PostSimulation, the clock advances one tick and every body frame is written for the end of the
// step from the orbit tree (ADR 0085 decision 5): positions and velocities from the tick, orientations from the
// exact spin phase, never integrated. The planet the creator's settings name (`home`) and its moons get a voxel
// TerrainBody in their body-fixed frame (TerrainModule draws and streams it); the physics gravity hook answers for
// every body frame with that body's g R² (ADR 0059); an extractor gives the renderer the sky of the nearest body with
// an atmosphere, the sun from the orbit tree at its physical illuminance, the system's space backdrop
// (veach/space/backdrop.hpp, under the creator's SpaceBackdrop settings) and auto-exposure.

#include <veach/space/biomes.hpp>
#include <veach/space/ocean.hpp>
#include <veach/space/realization.hpp>
#include <veach/space/surface.hpp>

#include <veach/veach.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace veach::space {

/// The creator's settings (UniverseConfig, with 64-bit values as strings, ADR 0046). Scriptable. Set once: a second
/// set with different values rebuilds nothing and logs an error.
struct Universe {
    std::string seed = "42";                    ///< decimal
    std::string system = "S:1000400100008000";  ///< a system address (ADR 0050)
    double scale = 0.1;                         ///< s_p (ADR 0066's default)
    double orbit_scale = 0.0;                   ///< s_o; 0: s_p
    double atmosphere_exponent = 0.5;
    double relief_exponent = 0.5;
    double gravity = 1.0;  ///< surface gravity multiplier
    double day = 1.0;      ///< day-length multiplier
    double habitability_bias = 0.5;
    std::string home;             ///< the body to draw terrain on ("b1"); empty: StarSystem::home()
    std::int64_t start_tick = 0;  ///< the universe clock at the start
    /// How the ground is colored (veach/space/surface.hpp): "" automatic (scanned colors on habitable planets,
    /// palettes elsewhere), "scanned", or "palette" (the opt-in procedural albedo everywhere).
    std::string surface_colors;
    /// How terrain is generated: "" (the biomes: the planet type and biomes from data, docs/specs/biomes/spec.md) or
    /// "legacy" (the first slice's fixed graphs, space:terrain.rocky and space:terrain.moon).
    std::string terrain;
    /// The planet type for home ("space:arid"...); empty: the catalog's choice by each type's `when`.
    std::string planet_type;
    /// The tides' height multiplier (ADR 0106): tides keep their real heights in meters at every scale, times this.
    double tide = 1.0;
    // The generator's moons (space::gen::MoonSettings, ADR 0115): genesis, like the habitability bias.
    double moon_impact_chance = 0.4;         ///< a giant-impact moon, solid planets of at least half an Earth mass
    double moon_small_impact_chance = 0.15;  ///< the same below half an Earth mass
    double moon_impact_mass_ratio = 0.007;   ///< its median mass over its planet's
    double moon_tidal_q_min = 15.0;          ///< the planets' tidal Q, log-uniform: lower pushes moons out faster
    double moon_tidal_q_max = 80.0;
    double moon_small_chance = 0.35;          ///< a solid planet's first small captured moon
    double moon_gas_giant_satellites = 2e-4;  ///< a gas giant's regular satellites' share of its mass
    double moon_ice_giant_satellites = 1e-4;  ///< an ice giant's
};

/// A steady wind over home's sea (docs/specs/water/spec.md): on the Universe entity, the same wind everywhere, by
/// speed and heading relative to local north, in place of the weather's (WeatherModule sets the weather's wind when
/// there is none): for labs and tests that want one sea state. Scriptable.
struct WindStub {
    double speed = 8.0;     ///< m/s, 10 m above the surface
    double heading = 90.0;  ///< degrees from north toward east: where the wind blows to
};

/// On each body frame entity: which body and which of its two frames. Scriptable.
struct CelestialFrame {
    std::string body;
    std::uint32_t index = 0;
    bool body_fixed = false;
    double radius = 0.0;  ///< m, realized
};

/// The realized universe in a world: a service of UniverseModule, ready once a Universe is set.
class UniverseWorld {
public:
    [[nodiscard]] bool ready() const { return system_ != nullptr; }
    [[nodiscard]] const StarSystem& system() const { return *system_; }
    [[nodiscard]] const RealizedBody& home() const { return system_->bodies.at(home_); }
    [[nodiscard]] std::int64_t tick() const { return tick_; }  ///< the universe tick of the state (start of a step)

    [[nodiscard]] Entity system_frame() const { return system_frame_; }
    /// The body's center frame (inertial, on rails) and its body-fixed frame.
    [[nodiscard]] Entity orbit_frame(std::uint32_t body) const;
    [[nodiscard]] Entity fixed_frame(std::uint32_t body) const;
    /// The body a frame entity belongs to (either of its two frames), or null.
    [[nodiscard]] const RealizedBody* body_of_frame(std::uint64_t frame) const;
    [[nodiscard]] bool is_fixed_frame(std::uint64_t frame) const;

    /// The body's orientation at `tick` (its axes in the system frame) and its spin rate about its own +Y, rad/s.
    [[nodiscard]] Orientation orientation(std::uint32_t body, std::int64_t tick) const;
    [[nodiscard]] double spin_rate(std::uint32_t body) const;
    /// The body's terrain density and streamed terrain (home and its moons only), or null.
    [[nodiscard]] std::shared_ptr<const voxel::ProgramDensity> density(std::uint32_t body) const;
    [[nodiscard]] voxel::TerrainBody* terrain(std::uint32_t body) const;
    /// The body's terrain from its biomes (null with Universe.terrain "legacy", or for a body without terrain).
    [[nodiscard]] std::shared_ptr<const PlanetTerrain> planet(std::uint32_t body) const;
    /// The body's canonical sea (veach/space/ocean.hpp): null without terrain from biomes or without a sea level in
    /// its planet type. Built with its terrain (rebuild_terrain rebuilds it).
    [[nodiscard]] std::shared_ptr<const water::Ocean> ocean(std::uint32_t body) const;
    /// The wind the body's sea reads (the weather core's, VCH-154; until then the WindStub's). Null: calm.
    void set_wind(std::uint32_t body, std::shared_ptr<const water::WindField> wind);
    /// The wind the body's sea reads now; null: calm (or no sea yet).
    [[nodiscard]] std::shared_ptr<const water::WindField> wind(std::uint32_t body) const;
    /// The options its terrain was built with.
    [[nodiscard]] const TerrainOptions* terrain_options(std::uint32_t body) const;
    /// Rebuilds a body's terrain from the world's biome catalog with these options (the planet lab's switches, a
    /// reloaded catalog): a new TerrainBody and surface in its frame. The toolbox never calls it by itself: a
    /// realized universe's terrain is genesis (ADR 0055). Fails for bodies without terrain and with the lowering's
    /// errors (the old terrain stays).
    Result<> rebuild_terrain(World& world, std::uint32_t body, const TerrainOptions& options);

    /// Local solar time (hours) and the sun's elevation (radians) at a body-fixed point on `body` at `tick`.
    struct LocalSun {
        double latitude = 0.0, longitude = 0.0;  ///< radians
        double local_solar_time = 0.0;
        double elevation = 0.0;
    };
    [[nodiscard]] LocalSun local_sun(std::uint32_t body, const math::dvec3& body_fixed, std::int64_t tick) const;

    /// The body's albedo as a lit sphere seen from afar, per channel (ADR 0102): planet_albedo with an atmosphere, its
    /// Bond albedo (grey) without.
    [[nodiscard]] math::dvec3 albedo(std::uint32_t body) const;

    // The module's own state.
    struct Frames {
        ecs::entity_t orbit = 0;
        ecs::entity_t fixed = 0;
    };
    std::shared_ptr<const StarSystem> system_;
    render::Backdrop backdrop_;  ///< the system's sky beyond its bodies, in the system frame's axes
    std::size_t home_ = 0;
    std::int64_t tick_ = 0;
    Entity system_frame_;
    std::vector<Frames> frames_;  ///< by body index
    std::map<std::uint64_t, std::uint32_t> body_by_frame_;
    std::map<std::uint32_t, std::shared_ptr<const voxel::ProgramDensity>> densities_;
    std::map<std::uint32_t, std::shared_ptr<voxel::TerrainBody>> terrains_;
    std::map<std::uint32_t, std::shared_ptr<const PlanetTerrain>> planets_;
    std::map<std::uint32_t, std::shared_ptr<const water::Ocean>> oceans_;
    std::map<std::uint32_t, std::shared_ptr<const water::WindField>> winds_;
    double tide_multiplier_ = 1.0;
    std::map<std::uint32_t, TerrainOptions> options_;
    std::shared_ptr<const TerrainLayerLibrary> library_;
    SurfaceColors colors_ = SurfaceColors::automatic;
    bool legacy_terrain_ = false;
    std::vector<Pose> poses_;
    std::vector<math::dvec3> albedos_;  ///< by body index (albedo())
    std::string key_;                   ///< the settings it was built from
    /// Genesis on background jobs (a windowed run: a cold start erodes for seconds; ADR 0127): the bodies' terrains
    /// being generated before the rest of the build runs. Null when none is. The simulation holds meanwhile.
    struct Genesis;
    std::shared_ptr<Genesis> genesis_;
    [[nodiscard]] bool building() const { return genesis_ != nullptr; }
};

/// The renderer's atmosphere medium (kilometers) from a realized record (meters).
[[nodiscard]] render::AtmosphereParams render_medium(const AtmosphereRecord& record);

struct UniverseModule {
    explicit UniverseModule(World& world);
};

/// The universe tick a frame shows and how far past it, in ticks (RenderTime, ADR 0138): while frames blend between
/// steps at 1x, the tick before the universe's and the blend; otherwise (headless, warp) the universe's tick and 0.
[[nodiscard]] std::pair<std::int64_t, double> shown_tick(const World& world, const UniverseWorld& u);

}  // namespace veach::space
