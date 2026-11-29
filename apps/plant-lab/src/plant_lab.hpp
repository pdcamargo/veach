#pragma once

// The plant lab (VCH-163, docs/guides/procedural-nature.md): procedural plants, rocks and ground cover from
// veach::NatureModule, laid out in rows from a specimens file (specimens.json: presets, generators, parameters, seeds),
// lit by the physical sky with sun shadows and temporal AA, on a ground scattered with grass. Edit the file and the
// rows rebuild (only changed models regenerate). Its whole state is two components, so keys, Luau and MCP drive it
// the same way.
//
// Keys: arrows (or drag with the left mouse button) orbit, Q/E or the wheel zoom, N/B next/previous specimen,
// 0 overview, L next LOD, G grass on/off, R reload the file.

#include <veach/veach.hpp>

#include <cstdint>
#include <string>

namespace plant_lab {

/// What the lab shows. Scriptable.
struct PlantLab {
    std::string file = "specimens.json";  ///< the specimens, from the project directory
    bool live = true;                     ///< rebuild when the file changes
    float hour = 15.5f;                   ///< the sun: local solar time
    std::uint32_t focus = 0;              ///< 0: the overview; n: the camera orbits the nth specimen
    std::uint32_t lod = 0;                ///< the LOD every specimen draws
    bool grass = true;                    ///< the ground cover around the rows
};

/// The orbit camera around the focus. Scriptable.
struct PlantLabCamera {
    float yaw = 20.0f;      ///< degrees, clockwise from looking down -Z
    float pitch = -12.0f;   ///< degrees above the horizon
    float distance = 0.0f;  ///< m from the focus; 0: framed from its size
};

/// What the lab shows now (on the "lab" entity). Scriptable.
struct PlantLabReadout {
    std::uint32_t specimens = 0;
    std::string focus;            ///< label of the specimen in focus ("overview")
    std::uint32_t triangles = 0;  ///< every specimen at the LOD shown (grass excluded)
    std::uint32_t reloads = 0;
    std::string error;  ///< the last problem with the file or a specimen
};

struct PlantLabModule {
    explicit PlantLabModule(veach::World& world);
};

void import_modules(veach::Engine& engine);

}  // namespace plant_lab
