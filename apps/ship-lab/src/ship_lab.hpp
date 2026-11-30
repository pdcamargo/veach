#pragma once

// The ship lab (VCH-206, docs/guides/ships.md): ships from generated parts laid out in rows from a specimens file
// (ships.json: types, style families and seeds for space:ship@1, or whole records), under the physical sky with sun
// shadows. Edit the file and the rows rebuild (only changed parts regenerate). The focused ship can be changed in
// place: its type, style and seed, one slot's part swapped for another seed, one parameter tuned within its range.
// Its whole state is components, so keys, Luau and MCP drive it the same way.
//
// Keys: arrows (or drag with the left mouse button) orbit, Q/E or the wheel zoom, N/B next/previous ship, 0 overview,
// L next LOD, R reload the file. On the focused ship: T next type, Y next style, S/A seed up/down, Tab next slot,
// X swap the slot's part (its seed + 1), P next parameter, K/J tune it up/down (a tenth of its range).

#include <veach/veach.hpp>

#include <cstdint>
#include <string>

namespace ship_lab {

/// What the lab shows. Scriptable.
struct ShipLab {
    std::string file = "ships.json";  ///< the specimens, from the project directory
    bool live = true;                 ///< rebuild when the file changes
    float hour = 15.0f;               ///< the sun: local solar time
    std::uint32_t focus = 0;          ///< 0: the overview; n: the camera orbits the nth ship
    std::uint32_t lod = 0;            ///< the LOD every ship draws
    std::uint32_t slot = 0;           ///< the focused ship's selected slot (0 the hull, then the record's slots)
    std::uint32_t param = 0;          ///< the selected slot's selected parameter (numbers only)
};

/// The orbit camera around the focus. Scriptable.
struct ShipLabCamera {
    float yaw = 200.0f;     ///< degrees, clockwise from looking down -Z (180: facing the ships)
    float pitch = -16.0f;   ///< degrees above the horizon
    float distance = 0.0f;  ///< m from the focus; 0: framed from its size
};

/// What the lab shows now (on the "lab" entity). Scriptable.
struct ShipLabReadout {
    std::uint32_t ships = 0;
    std::string focus;  ///< label of the ship in focus ("overview")
    std::string slot;   ///< the selected slot and its generator
    std::string param;  ///< the selected parameter, its value and range
    std::uint32_t triangles = 0;
    std::uint32_t reloads = 0;
    std::string error;  ///< the last problem with the file or a ship
};

struct ShipLabModule {
    explicit ShipLabModule(veach::World& world);
};

void import_modules(veach::Engine& engine);

}  // namespace ship_lab
