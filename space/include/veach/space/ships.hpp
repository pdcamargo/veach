#pragma once

// veach: canonical
// Ships (ADR 0134, 0135; docs/specs/ships/spec.md; guide: docs/guides/ships.md): ship records of generated parts at
// sockets, the toolbox's ship part generators, style families (a shape language baked into each part's parameters,
// and a paint the host ship applies), ship types, the ship generator `space:ship@1` (best of N candidates), tiers,
// unique parts and sets with their effects on the stats, and validation with fixes. Everything here is canonical:
// records, parts and stats are the same bits on every platform (the tests commit their hashes); paint is visual.
//
//   veach::parts::PartGenerators generators;
//   veach::space::register_ship_parts(generators);
//   auto record = veach::space::generate_ship("space:fighter", "space:style.sleek@1", 42);
//   veach::parts::PartCache cache;
//   veach::space::ShipCheck check = veach::space::check_ship(*record, generators, cache);
//
// The ECS side (Ship, ShipGenerate, ShipInfo, ShipStats, ShipModule) is veach/space/ship_module.hpp.

#include <veach/core/error.hpp>
#include <veach/parts/parts.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veach::space {

/// The current record format (ADR 0134 decision 1).
inline constexpr std::uint32_t ship_record_format = 1;

/// A part in a record: a generator with its seed, parameter overrides and tier, or a mirror of another slot.
struct ShipPart {
    std::string slot;  ///< "" for the hull
    std::string generator;
    std::uint64_t seed = 0;
    nlohmann::json params = nlohmann::json::object();
    std::string tier = "C";  ///< C, B, A, S, or U (unique: `unique` names it)
    std::string unique;      ///< a unique part's id (rules data), or ""
    std::string set;         ///< the set this part belongs to (rules data), or ""
    std::string mirror;      ///< a mirrored twin: the slot it reflects (generator and the rest are that slot's)
};

/// A ship record (ADR 0134 decision 1): what saves, items, share codes and multiplayer carry.
struct ShipRecord {
    std::uint32_t format = ship_record_format;
    std::string type;  ///< "space:fighter"
    std::string style = "space:style.industrial@1";
    std::uint64_t style_seed = 0;
    nlohmann::json paint = nlohmann::json::object();  ///< overrides over the style's paint
    ShipPart hull;
    std::vector<ShipPart> slots;
    nlohmann::json requires_ = nlohmann::json::array({{{"mod", "space"}, {"version", "0.1.0"}}});
};

/// Reads a record. Errors: ship.invalid_record (format, type, style, tiers, uniques, sets), data.parse_failed.
[[nodiscard]] Result<ShipRecord> parse_ship_record(const nlohmann::json& j);
/// The canonical JSON of a record (keys sorted, seeds as decimal strings): what the hash covers.
[[nodiscard]] nlohmann::json ship_record_json(const ShipRecord& record);
/// Canonical hash of the record's canonical JSON text.
[[nodiscard]] std::uint64_t ship_record_hash(const ShipRecord& record);

// ---- Styles -----------------------------------------------------------------------------------------------------

/// A style's shape language: values written into every part's parameters when a ship is generated, so they travel
/// with the part (ADR 0134 decision 4).
struct ShapeLanguage {
    double exponent = 2.5;  ///< hull and pod profiles
    double chamfer = 0.0;
    double top_scale = 0.8;
    double wing_exponent = 1.4;  ///< wing and fin profiles
    double wing_chamfer = 0.0;
    double wing_thickness = 0.06;  ///< of the chord
    std::array<double, 2> sweep_deg{35.0, 55.0};
    std::array<double, 2> taper{0.2, 0.4};
    double greebles = 0.2;          ///< 0 .. 1
    std::string nozzle = "bell";    ///< bell, block
    std::string canopy = "bubble";  ///< bubble, faceted
    std::string tips = "raked";     ///< wing tips: raked, cut
    bool chines = true;             ///< side strakes along the hull
    /// Hull generators the style builds with, in preference: a type's hulls are narrowed to these (empty: any).
    std::vector<std::string> hulls;
};

struct Style {
    std::string family;
    std::uint64_t seed = 0;
    ShapeLanguage shape;
    parts::Paint paint;
};

/// The style families: space:style.industrial@1 and space:style.sleek@1 (data: space/ships/styles.json).
[[nodiscard]] std::vector<std::string> style_families();
/// A family and seed to a style. Errors: ship.invalid_record (unknown family, with a did-you-mean).
[[nodiscard]] Result<Style> resolve_style(std::string_view family, std::uint64_t seed);

// ---- Types ------------------------------------------------------------------------------------------------------

/// A ship type: proportions and what it carries (data: space/ships/types.json).
struct ShipType {
    std::string id;  ///< "space:fighter"
    std::string name;
    std::vector<std::string> hulls;  ///< hull generators
    std::array<double, 2> length_m{10.0, 14.0};
    std::array<double, 2> width{0.25, 0.3};    ///< of the length
    std::array<double, 2> height{0.13, 0.18};  ///< of the length
    std::array<std::uint32_t, 2> engines{1, 2};
    std::array<double, 2> engine_radius{0.25, 0.35};   ///< of the hull's height
    std::array<double, 2> wing_span{0.35, 0.5};        ///< of the length; 0 .. 0: none
    std::array<double, 2> wing_chord{0.25, 0.35};      ///< of the length
    std::array<double, 2> cockpit_length{0.25, 0.32};  ///< of the length
    std::array<std::uint32_t, 2> pods{0, 0};           ///< cargo pod pairs (brick hulls)
    std::string fins = "tail";                         ///< tail, tips, none
    double hover_min = 1.2;                            ///< the least upward thrust to weight at 1 g (validation)
    /// The lift jets' thrust to weight at 1 g the generator sizes the thruster pods for, and each maneuvering
    /// nozzle's area over a pod's lift area.
    std::array<double, 2> lift{2.2, 2.8};
    std::array<double, 2> rcs{0.45, 0.6};
    /// The wing generator: "space:wing.swept@1" (wings and tip fins), or "space:wing.dragonfly@1" (a hub per side with
    /// `blade_pairs` jointed dragonfly blades `blade_length` of the ship's length; the ornithopter set).
    std::string wings = "space:wing.swept@1";
    std::array<std::uint32_t, 2> blade_pairs{2, 2};
    std::array<double, 2> blade_length{0.6, 0.75};
    std::string set;  ///< the set every generated part belongs to (rules data), "" none
};

[[nodiscard]] std::vector<std::string> ship_types();
[[nodiscard]] Result<ShipType> ship_type(std::string_view id);

// ---- Part generators --------------------------------------------------------------------------------------------

/// Registers the toolbox's ship part generators: space:hull.dart@1, space:hull.brick@1, space:cockpit.canopy@1,
/// space:wing.swept@1, space:fin.blade@1, space:engine.nozzle@1, space:gear.strut@1.
void register_ship_parts(parts::PartGenerators& generators);
/// The same, once, for tools and tests.
[[nodiscard]] const parts::PartGenerators& ship_part_generators();

// ---- The ship generator -----------------------------------------------------------------------------------------

/// Candidates `space:ship@1` scores per ship.
inline constexpr std::uint32_t ship_candidates = 8;

/// `space:ship@1`: a type, a style family and a seed to the best of N candidate records (ADR 0134 decision 5).
/// Every part's seed is explicit in the record; the style's shape values are written into its parameters.
[[nodiscard]] Result<ShipRecord> generate_ship(std::string_view type, std::string_view style, std::uint64_t seed);

// ---- Rules: tiers, uniques, sets, effects -----------------------------------------------------------------------

/// A modifier on a stat ({"stat": "thrust", "mul": 1.1}) or a named hook ({"hook": "trail", ...}).
struct Effect {
    std::string stat;
    double mul = 1.0;
    double add = 0.0;
    std::string hook;
    nlohmann::json args;
};

/// A unique part (the owner's tier U): a fixed generator, seed and parameters, plus effects.
struct UniquePart {
    std::string id;
    std::string name;
    std::string generator;
    std::uint64_t seed = 0;
    nlohmann::json params = nlohmann::json::object();
    std::vector<Effect> effects;
};

/// A set: matching parts (by generator) whose bonuses apply when `count` of them are fitted.
struct PartSet {
    std::string id;
    std::string name;
    std::vector<std::string> generators;
    struct Bonus {
        std::uint32_t count = 2;
        std::vector<Effect> effects;
    };
    std::vector<Bonus> bonuses;
};

/// The ship rules (data: space/ships/rules.json, simulation role, ADR 0134 decision 7): per-tier factors, the stat
/// laws' constants, unique parts and sets.
struct ShipRules {
    std::map<std::string, double, std::less<>> tier_thrust;  ///< thrust factor per tier
    std::map<std::string, double, std::less<>> tier_mass;    ///< mass factor per tier
    double thrust_per_m2 = 1.2e6;                            ///< N per m² of nozzle exit at tier factor 1
    /// FlightAssist from the stats (VCH-207): the boost (every nozzle in overdrive: its thrust times this), the turn
    /// law (rate = turn_k √(torque / inertia), within [turn_min, turn_max] rad/s) and the drag coefficient on the
    /// frontal area.
    double boost = 2.0;
    double turn_k = 0.5;
    double turn_min = 0.2;
    double turn_max = 1.4;
    double drag_coefficient = 0.8;
    /// The gravity hover margins and warnings are measured against (m/s²).
    double reference_gravity = 9.81;
    std::map<std::string, UniquePart, std::less<>> uniques;
    std::map<std::string, PartSet, std::less<>> sets;
};

[[nodiscard]] const ShipRules& ship_rules();

/// The ship's six directions of thrust, in its own axes (+X right, +Y up, -Z the nose).
enum class ShipAxis : std::uint8_t { right, left, up, down, forward, back };
inline constexpr std::size_t ship_axes = 6;

/// The stat sheet (ADR 0134 decision 7; docs/research/ships/03-stats.md): what the parts' physical quantities become
/// through the rules. Root space, the hull's origin; every force and torque at the tier's factors and effects.
struct ShipStatSheet {
    double mass_kg = 0.0;  ///< every part's mass times its tier's factor, then the mass effects
    parts::dvec3 center_of_mass{0.0};
    /// About the center of mass (kg m²): xx, yy, zz, xy, xz, yz.
    std::array<double, 6> inertia{};
    double thrust_n = 0.0;      ///< the main engines along the nose
    double acceleration = 0.0;  ///< thrust_n / mass, m/s²
    /// Every nozzle's thrust summed along each ShipAxis (N) and over the mass (m/s²): what the assist has per axis.
    std::array<double, ship_axes> axis_thrust_n{};
    std::array<double, ship_axes> axis_acceleration{};
    /// The maneuvering thrusters' alone along the nose (m/s²): direct thrust while coasting above the air.
    double rcs_forward_acceleration = 0.0;
    /// The maneuvering thrusters' torque about the center of mass over the inertia, about X (pitch), Y (yaw) and Z
    /// (roll), rad/s² (the weaker of the two senses).
    std::array<double, 3> angular_acceleration{};
    double lift_area_m2 = 0.0;
    double hover_margin = 0.0;     ///< upward thrust / (mass x the rules' reference gravity)
    double frontal_area_m2 = 0.0;  ///< the hull's widest section
    double length_m = 0.0;         ///< nose to tail of the assembled ship
    std::vector<std::string>
        effects;  ///< every effect applied, in order ("unique space:unique.ember_drive: thrust x1.15")
    nlohmann::json hooks = nlohmann::json::array();  ///< named hooks applied, with their arguments
};

/// What a ship can do in flight, from its stats and the rules (ADR 0134 decision 8): FlightAssist's authority
/// fields. Feel fields (assist_tau, landing_tau, touchdown_speed, the governor) stay authored.
struct FlightStrength {
    /// The assist's authority per ShipAxis (m/s²): every nozzle at normal thrust.
    std::array<double, ship_axes> axis_acceleration{};
    double max_acceleration = 0.0;    ///< the weakest of right, left, up and down (the assist's scalar fallback)
    double boost_acceleration = 0.0;  ///< max_acceleration x the rules' boost: every axis scales by that ratio
    double orbit_thrust = 0.0;  ///< direct thrust coasting above the air: the maneuvering thrusters' along the nose
    double yaw_rate = 0.0;      ///< rad/s
    double pitch_rate = 0.0;    ///< rad/s
    double drag_area = 0.0;     ///< m², drag coefficient x frontal area
};
[[nodiscard]] FlightStrength flight_strength(const ShipStatSheet& stats);

/// A named effect hook (C++ for now; Luau hooks come with the generator sandbox's part hooks).
using EffectHook = std::function<void(ShipStatSheet& stats, const nlohmann::json& args)>;
/// The hooks effects may name. "trail" (a colored exhaust trail, visual) is built in.
[[nodiscard]] std::map<std::string, EffectHook, std::less<>>& effect_hooks();

// ---- Validation -------------------------------------------------------------------------------------------------

/// The record as an assembly spec (root: the hull; mirrors kept).
[[nodiscard]] parts::AssemblySpec ship_assembly_spec(const ShipRecord& record);
/// The style's paint with the record's overrides.
[[nodiscard]] Result<parts::Paint> ship_paint(const ShipRecord& record);

struct ShipCheck {
    std::optional<parts::Assembled> assembled;
    std::vector<Error> errors;
    std::vector<std::string> warnings;
    ShipStatSheet stats;
    [[nodiscard]] bool valid() const { return errors.empty(); }
};

/// Assembles and checks a record: the parts' fit, overlaps and required sockets (parts.*), the record's tiers,
/// uniques and sets (ship.invalid_record), hover (a warning below the type's minimum), and the stats with every
/// tier, unique and set effect applied.
[[nodiscard]] ShipCheck check_ship(const ShipRecord& record, const parts::PartGenerators& generators,
                                   parts::PartCache& cache);

}  // namespace veach::space
