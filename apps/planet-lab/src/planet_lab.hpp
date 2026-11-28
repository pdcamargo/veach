#pragma once

// The planet lab (docs/specs/biomes/spec.md, VCH-158): one generated planet, its biomes and terrain features, a camera
// to look at it from orbit down to the ground, switches for every biome and feature, and the biome files edited
// live. Humans and agents drive it the same way: the PlanetLab and PlanetCamera components (keys in a window,
// set_component or Luau over MCP) and the planet_* MCP tools (veach/space/biome_module.hpp).
//
//   veach.spawn("universe"):set(c.Universe, { seed = "42", system = "S:1000400100008000", scale = 0.1 })
//   veach.spawn("lab"):set(c.PlanetLab, { disabled_features = "space:temperate/volcanoes" })
//   veach.spawn("camera"):set(c.PlanetCamera, { latitude = 12, longitude = 40, altitude = 3000, pitch = -20 })
//
// Keys (windowed): W/S forward and back, A/D strafe, Q/E turn, R/F up and down (speed follows the altitude), arrows
// pitch, 1-9 toggle the planet type's biomes in blend order, F1-F9 its features in lowering order, O orbit view,
// V cycles the weather overlay (weather_overlay.hpp), N and M move the weather shown 6 hours back and ahead.

#include <veach/veach.hpp>

#include <cstdint>
#include <string>

namespace planet_lab {

/// The planet's switches. Scriptable. Changing any rebuilds the home planet's terrain; so does a reloaded biome file
/// while `live` is on.
struct PlanetLab {
    std::string planet_type;        ///< force a planet type ("space:arid"); empty: the catalog's choice
    std::string disabled_biomes;    ///< ids, separated by commas or spaces
    std::string disabled_features;  ///< "<owner>/<feature id>", separated by commas or spaces
    bool live = true;               ///< rebuild when the biome catalog changes (a file was edited and reloaded)
    double hour = 10.0;             ///< hold the sun at this local solar time where the camera is; < 0: let it run
    /// The weather overlay: "" (off), "all", "wind", "precipitation" or "pressure" (weather_overlay.hpp).
    std::string weather;
    double weather_hours = 0.0;  ///< the weather shown is this many hours after the universe's tick
};

/// Where the camera is, over the home planet's body-fixed frame (above the ground or the sea, whichever is higher).
/// Scriptable.
struct PlanetCamera {
    double latitude = 20.0;    ///< degrees
    double longitude = 0.0;    ///< degrees, east
    double altitude = 2000.0;  ///< m above the generated ground below the camera, or the sea over it
    double heading = 0.0;      ///< degrees from north, clockwise
    double pitch = -15.0;      ///< degrees above the horizon (-90 straight down)
};

/// What the lab shows (published every frame on the "lab" entity). Scriptable.
struct PlanetLabReadout {
    std::string planet_type;
    std::string biome;    ///< the dominant biome under the camera
    std::string feature;  ///< the feature that changes the ground most under the camera
    double feature_m = 0.0;
    double ground_m = 0.0;  ///< the ground's height above the radius under the camera
    /// The canonical sea's surface above the radius under the camera (waves and tide), 0 without a sea there.
    double sea_m = 0.0;
    double temperature_c = 0.0;
    double moisture = 0.0;
    std::string weather;          ///< the condition under the camera ("clear", "rain"...), at the weather shown
    double wind = 0.0;            ///< m/s at 10 m under the camera
    double precipitation = 0.0;   ///< mm/h under the camera
    std::string weather_tick;     ///< the tick of the weather shown, decimal
    std::string terrain_hash;     ///< hex
    std::int64_t generation = 0;  ///< the biome catalog's
    std::string error;            ///< the last rebuild's or the catalog's error, empty when fine
    std::int64_t rebuilds = 0;
};

struct PlanetLabModule {
    explicit PlanetLabModule(veach::World& world);
};

/// Imports what the lab runs on: PhysicsModule, TerrainModule, UniverseModule, SpaceMcpModule, PlanetLabModule.
void import_modules(veach::Engine& engine);

}  // namespace planet_lab
