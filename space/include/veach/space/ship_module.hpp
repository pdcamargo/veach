#pragma once

// Ships in a world (ADR 0134, 0113; docs/specs/ships/spec.md; guide: docs/guides/ships.md). A `Ship` is the record;
// ShipModule validates it, writes its `ShipInfo` (hash, errors with fixes, warnings) and `ShipStats` (the stat
// sheet, with tier, unique and set effects), and gives the entity an `Assembly` (veach/runtime/assembly.hpp) that
// draws its parts in the style's paint. `ShipGenerate` asks space:ship@1 for a record and is replaced by the Ship.
//
//   engine.import<veach::space::ShipModule>();
//   world.entity().set(veach::Transform{}).set(veach::space::ShipGenerate{.type = "space:fighter", .seed = "7"});
//
// From Luau:  e:set(c.ShipGenerate, { type = "space:hauler", style = "space:style.industrial@1", seed = "3" })
// MCP tools:  parts_list, ship_generate {type, style, seed}, ship_validate {record}.

#include <veach/ecs/flecs.hpp>
#include <veach/space/flight.hpp>
#include <veach/space/ships.hpp>

#include <string>

namespace veach::space {

/// A ship record as a component (Scriptable). Parts are JSON text until reflected arrays exist (VCH-099).
struct Ship {
    std::string type = "space:fighter";
    std::string style = "space:style.industrial@1";
    std::string style_seed = "0";
    std::string paint;  ///< JSON overrides over the style's paint; "" none
    std::string hull;   ///< the hull part, JSON: {"generator", "seed", "params", "tier"}
    std::string
        slots;  ///< JSON array of slot entries: {"slot", "generator", "seed", "params", "tier"} or {"slot", "mirror"}
    bool derive_flight = true;  ///< FlightAssist's authority from ShipStats (VCH-207)
};

/// A request for a generated ship (Scriptable): ShipModule replaces it with the Ship space:ship@1 makes.
struct ShipGenerate {
    std::string type = "space:fighter";
    std::string style = "space:style.industrial@1";
    std::string seed = "0";
};

/// What ShipModule made of a Ship (Scriptable).
struct ShipInfo {
    std::string record_hash;  ///< 16 hex digits
    bool valid = false;
    std::string errors;    ///< one per line, each with its fix
    std::string warnings;  ///< one per line
    std::uint32_t parts = 0;
    std::uint32_t generated = 0;   ///< parts made by the last check
    std::uint32_t cache_hits = 0;  ///< parts reused
    std::string tiers;             ///< "C 3, B 2, A 1"
    std::string record;            ///< the canonical record JSON (the share code's content)
};

/// The stat sheet and what it gives FlightAssist (Scriptable; docs/research/ships/03-stats.md).
struct ShipStats {
    double mass_kg = 0.0;
    double thrust_n = 0.0;      ///< the main engines along the nose
    double acceleration = 0.0;  ///< thrust_n / mass
    /// Every nozzle's thrust over the mass per direction (m/s²), the ship's axes: what the assist has per axis.
    double accel_right = 0.0;
    double accel_left = 0.0;
    double accel_up = 0.0;
    double accel_down = 0.0;
    double accel_forward = 0.0;
    double accel_back = 0.0;
    double com_x = 0.0, com_y = 0.0, com_z = 0.0;                 ///< center of mass, the hull's space (m)
    double inertia_xx = 0.0, inertia_yy = 0.0, inertia_zz = 0.0;  ///< about it (kg m²)
    double lift_area_m2 = 0.0;
    double hover_margin = 0.0;
    double length_m = 0.0;
    /// FlightAssist's authority from the stats (flight_strength); written into the entity's FlightAssist when
    /// Ship.derive_flight is on and it has one.
    double max_acceleration = 0.0;
    double boost_acceleration = 0.0;
    double orbit_thrust = 0.0;
    double yaw_rate = 0.0;
    double pitch_rate = 0.0;
    double drag_area = 0.0;
    std::string effects;  ///< every tier, unique and set effect applied, one per line
};

/// How a ship's articulated parts move (Scriptable; VCH-211): whatever knows the flight state sets `mode`, and
/// ShipModule turns every "flap" joint of the ship's parts: "hover" beats the blades (fore and aft pairs in counter
/// phase), "flight" spreads them with a light flutter, "landed" folds them back along the hull. Visual only: never in
/// a record, never in the simulation's state.
struct ShipArticulation {
    std::string mode = "landed";  ///< hover, flight, landed
    float beat_hz = 9.0f;         ///< hover wing beats a second (a dragonfly's are far faster: this reads as a blur)
    float beat_deg = 32.0f;       ///< half the beat's swing
    float fold_rate = 120.0f;     ///< degrees a second the blades fold and spread
};

/// The stats as the component holds them.
[[nodiscard]] ShipStats ship_stats(const ShipStatSheet& sheet);
/// Writes a ship's authority into a FlightAssist (its feel fields stay).
void set_flight_strength(FlightAssist& assist, const FlightStrength& f);

/// The record of a Ship component. Errors: ship.invalid_record, data.parse_failed.
[[nodiscard]] Result<ShipRecord> ship_record(const Ship& ship);
/// The component holding a record.
[[nodiscard]] Ship ship_component(const ShipRecord& record);

/// Imports AssemblyModule, registers the ship part generators with its Assemblies, reflects the ship components,
/// and builds ships from records and requests; adds the ship MCP tools.
struct ShipModule {
    explicit ShipModule(World& world);
};

}  // namespace veach::space
