#pragma once

// veach::parts (ADR 0134, 0135; docs/specs/parts/spec.md; guide: docs/guides/ships.md): objects assembled from
// generated parts at sockets. A part generator turns validated parameters and a seed into sections (lofts of
// superellipse profiles: hulls, pods, wings, nozzles, plates), sockets for child parts, and physical quantities
// computed from the parameters. One hard-surface mesher turns any part's sections into a veach::nature::Model (the
// MeshStore path is shared) with four LODs, creases at profile corners, UVs in meters along and around each section,
// and a material slot per region. An assembly is a tree of parts: the root's sockets take children, mirrored twins
// copy their sibling reflected across the parent's YZ plane, and the assembler checks what fits, what is missing and
// what overlaps, with errors that name the fix.
//
// Canonical (ADR 0043): only + - * /, sqrt, floor, veach::dmath and veach::hash. A part's mesh, hulls and physical
// quantities are the same bits on every platform (the tests commit their hashes). It never links ecs, rhi or render:
// veach::runtime's AssemblyModule draws assemblies (veach/runtime/assembly.hpp). Ships are one use (space/), a rover,
// a base module or a piece of furniture another.
//
//   veach::parts::PartGenerators generators;
//   generators.add(my_wing_generator);
//   veach::parts::PartCache cache;
//   veach::Result<veach::parts::Assembled> a = veach::parts::assemble(generators, cache, spec);

#include <veach/core/error.hpp>
#include <veach/core/math.hpp>
#include <veach/nature/model.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace veach::parts {

using math::dmat3;
using math::dvec2;
using math::dvec3;

/// What a triangle is made of; also its material slot in a part's Model (Model::materials[region]). The host's paint
/// colors hull, trim and accent; the rest are fixed looks.
enum class Region : std::uint32_t { hull = 0, trim, accent, dark, glass, emissive, nozzle };
inline constexpr std::uint32_t region_count = 7;
[[nodiscard]] std::string_view region_name(Region region);

/// A cross-section: a superellipse |x/w|^n + |y/h|^n = 1 (n = 2 an ellipse, larger boxier, smaller pointed), its four
/// corners cut by chamfers, narrowed toward the top or bottom (a wedge or a keel), then offset. Corners and chamfer
/// edges become creases.
struct Profile {
    double half_width = 1.0;   ///< m
    double half_height = 1.0;  ///< m
    double exponent = 2.0;     ///< 0.6 .. 20
    double chamfer = 0.0;      ///< 0 .. 0.9: how much of each corner is cut
    double top_scale = 1.0;    ///< width at the top over the width at the middle
    double bottom_scale = 1.0;
    double offset_x = 0.0;  ///< m, the profile's center in the station's plane
    double offset_y = 0.0;
};

/// A profile placed in the part's space: its plane spanned by `right` (profile x) and `up` (profile y).
struct Station {
    dvec3 origin{0.0};
    dvec3 right{1.0, 0.0, 0.0};
    dvec3 up{0.0, 1.0, 0.0};
    Profile profile;
    bool crease = false;  ///< shading breaks across this station (a hard ring)
};

/// One loft: profiles at stations, skinned in order. Wings, lathes and plates are lofts too (a span of airfoil-like
/// profiles, a stack of circles, a chamfered box), so one mesher serves them all.
struct Section {
    std::string name;  ///< "body", "canopy": in hull and overlap reports
    std::vector<Station> stations;
    Region region = Region::hull;
    Region cap_region = Region::hull;
    bool cap_start = true;
    bool cap_end = true;
    /// Faces point toward the spine (a nozzle's or intake's inner wall); no caps.
    bool inward = false;
    /// Coarsest LOD that still draws it (greebles stop at 1).
    std::uint32_t max_lod = 3;
    /// Kept in the convex hulls (colliders, overlap checks).
    bool collide = true;
    /// kg per m³ of the section's volume (0: massless trim).
    double density = 0.0;
};

/// The box (socket space) a fitted part must stay inside.
struct Envelope {
    dvec3 min{-1.0};
    dvec3 max{1.0};
};

/// A joint at a socket: the fitted part turns through the socket's origin about up to two axes of the socket's frame
/// (the second applied first), within limits. Visual only: angles live on the drawn entity (AssemblyJoint), never in
/// a record, so a part's shape, key and the assembly's checks ignore them.
struct Joint {
    std::string role;  ///< what drives it: "flap" (wing blades), "gear", "canopy"...
    dvec3 axis{1.0, 0.0, 0.0};
    double min_deg = 0.0;
    double max_deg = 0.0;
    dvec3 axis2{0.0};  ///< zero: one axis
    double min2_deg = 0.0;
    double max2_deg = 0.0;
};

/// Where a child part attaches. Its frame is the child's part space: +Z out of the socket, +Y `up`, +X their cross
/// (Y x Z). A collar (a flange the parent draws around the opening) hides the seam: the child's root overlaps it.
struct Socket {
    std::string name;        ///< unique among the part's sockets: "wing.l", "tip"
    std::string kind;        ///< open set: cockpit, wing, fin, engine, thruster, gear, utility, weapon, door, hangar...
    std::uint32_t size = 1;  ///< class; characteristic length about 1 m x sqrt(2)^(size - 1)
    dvec3 origin{0.0};
    dvec3 out{0.0, 0.0, 1.0};
    dvec3 up{0.0, 1.0, 0.0};
    std::string mirror;  ///< the twin socket, reflected across the part's YZ plane
    bool required = false;
    bool asymmetric_allowed = false;  ///< the twin may hold a different part
    Envelope envelope;
    double collar_radius = 0.0;  ///< m; 0: no collar
    std::optional<Joint> joint;  ///< the fitted part may turn here (articulated parts, VCH-211)
};

/// A socket kind and size range a generator's parts fit.
struct Fit {
    std::string kind;
    std::uint32_t min_size = 1;
    std::uint32_t max_size = 8;
};

/// A nozzle a part fires through (part space): where it is, which way it pushes the part, and its exit area. The rules
/// turn the area into a force (thrust per m² by tier); `main` marks a main engine's (the nose's thrust), the rest are
/// maneuvering thrusters (every axis and the turn rates).
struct Nozzle {
    dvec3 origin{0.0};
    dvec3 push{0.0, 0.0, -1.0};  ///< unit: the force's direction on the part (opposite the exhaust)
    double area_m2 = 0.0;
    bool main = false;
};

/// Physical quantities of a part, from its parameters (never from triangles), in its part space. What gameplay reads
/// (ADR 0134 decision 7); the ship rules turn them into stats.
struct Physical {
    double mass_kg = 0.0;
    dvec3 center_of_mass{0.0};
    /// Inertia tensor about the center of mass (kg m²): xx, yy, zz, xy, xz, yz.
    std::array<double, 6> inertia{};
    double volume_m3 = 0.0;
    double nozzle_area_m2 = 0.0;    ///< engines and thrusters
    dvec3 thrust_axis{0.0};         ///< unit direction of the force on the part (engines: -Z, out of the nozzle)
    double planform_area_m2 = 0.0;  ///< wings and fins
    double span_m = 0.0;
    double frontal_area_m2 = 0.0;
    double hold_volume_m3 = 0.0;    ///< cargo
    double tank_volume_m3 = 0.0;    ///< fuel
    std::optional<dvec3> seat;      ///< cockpits
    std::optional<dvec3> boarding;  ///< cockpits: where a pilot gets in
    std::vector<dvec3> contacts;    ///< landing gear feet
    std::vector<Nozzle> nozzles;    ///< engines: their main nozzle; thrusters: one per direction they fire
};

/// What a generator returns.
struct Part {
    std::vector<Section> sections;
    std::vector<Socket> sockets;
    Physical physical;
};

/// One parameter a generator takes: what describe() lists and resolve() checks. Flat: numbers, whole numbers, flags,
/// choices and colors.
struct ParamSpec {
    enum class Kind : std::uint8_t { number, integer, flag, choice, color };
    std::string key;
    Kind kind = Kind::number;
    double lo = 0.0;
    double hi = 1.0;
    nlohmann::json fallback;           ///< the default
    std::vector<std::string> options;  ///< choices
    std::string doc;
};

/// A part generator (ADR 0134 decision 3). The id carries the version: "space:wing.swept@1". Its output for given
/// resolved parameters and seed never changes; a new output is a new version.
struct Generator {
    std::string id;
    std::string summary;
    std::vector<Fit> fits;
    std::vector<ParamSpec> params;  ///< every parameter, "size" included (the socket size class it is made for)
    std::function<Result<Part>(const nlohmann::json& resolved, std::uint64_t seed)> generate;
};

/// Checks `params` against a generator's specs: unknown keys (with a did-you-mean), wrong types and values out of
/// range are parts.invalid_params with the fix; absent keys take their defaults. Canonical: what the key hashes.
[[nodiscard]] Result<nlohmann::json> resolve_params(const Generator& generator, const nlohmann::json& params);

/// The parameters as data (what a UI, MCP or the ship lab lists): [{key, kind, lo, hi, default, options, doc}].
[[nodiscard]] nlohmann::json describe(const Generator& generator);

/// A part made and meshed, shared by every assembly that uses it (cached by key).
struct GeneratedPart {
    std::uint64_t key = 0;  ///< canonical: generator id, resolved parameters, seed
    std::string generator;
    nlohmann::json resolved;
    std::uint64_t seed = 0;
    Part part;
    nature::Model model;  ///< four LODs, materials per region (default paint)
    /// Convex hulls as point sets, one per colliding section, from its LOD 2 rings (part space).
    std::vector<std::vector<dvec3>> hulls;
    double generate_ms = 0.0;  ///< the generator (sections, sockets, physics)
    double mesh_ms = 0.0;      ///< the mesher (four LODs, hulls)
};

/// The registry of part generators (a world's is AssemblyModule's service; games add theirs).
class PartGenerators {
public:
    void add(Generator generator);
    [[nodiscard]] const Generator* find(std::string_view id) const;
    [[nodiscard]] std::vector<std::string> ids() const;
    /// parts.unknown_generator (with a did-you-mean) or resolve_params' errors.
    [[nodiscard]] Result<nlohmann::json> resolve(std::string_view id, const nlohmann::json& params) const;
    /// hash(id, canonical resolved text, seed). Canonical.
    [[nodiscard]] Result<std::uint64_t> key(std::string_view id, const nlohmann::json& params,
                                            std::uint64_t seed) const;
    /// Generates and meshes (no cache).
    [[nodiscard]] Result<GeneratedPart> make(std::string_view id, const nlohmann::json& params,
                                             std::uint64_t seed) const;

private:
    std::map<std::string, Generator, std::less<>> generators_;
};

/// The key of resolved parameters (the canonical JSON text) for a generator id and seed.
[[nodiscard]] std::uint64_t part_key(std::string_view id, const nlohmann::json& resolved, std::uint64_t seed);

// ---- The mesher -------------------------------------------------------------------------------------------------

/// The paint a part is drawn with by default (a mid grey hull); hosts repaint the materials (AssemblyModule).
struct Paint {
    dvec3 base{0.55, 0.56, 0.58};
    dvec3 secondary{0.18, 0.19, 0.21};
    dvec3 accent{0.85, 0.42, 0.08};
    dvec3 emissive{0.4, 0.8, 1.0};  ///< color; brightness is emissive_nits
    double emissive_nits = 40.0;
    double metallic = 0.15;
    double roughness = 0.45;
    double wear = 0.3;     ///< 0 .. 1: edges and panel seams worn to metal
    double dirt = 0.25;    ///< 0 .. 1: grime under the hull and in seams
    double panel_m = 1.2;  ///< panel line spacing, 0.1 .. 8 m
    double pattern = 0.0;  ///< secondary over base: 0 none, 1 the belly, 2 scattered panels, 3 blocks of panels
    dvec3 glass{0.018, 0.021, 0.026};  ///< the canopy's tint: near black reads as glossy dark glass
    double decals = 1.0;               ///< 0 .. 3: how many panels carry numbers, chevrons, insignia, hazard bars
    double stripes = 1.0;              ///< 0 .. 3: how many panel rows carry accent pinstripes
    double livery = 0.0;               ///< 0 .. 15: which panels the decals and stripes land on
};

/// Reads a paint object ({"base": [r, g, b], "wear": 0.3, ...}); unknown keys and bad values are
/// parts.invalid_params. Missing keys keep `base`'s.
[[nodiscard]] Result<Paint> read_paint(const nlohmann::json& j, const Paint& base = {});
[[nodiscard]] nlohmann::json paint_json(const Paint& paint);
/// Hash of a paint (which materials a host needs). Visual tier.
[[nodiscard]] std::uint64_t paint_key(const Paint& paint);

/// The materials of the seven regions for a paint: kind "ShipHull" (engine/parts/shaders/ship_hull.slang), the
/// region's color in base_color, panel size, wear, dirt and region packed in custom.
[[nodiscard]] std::vector<nature::Material> paint_materials(const Paint& paint);
/// The slots a part's model carries (one per region, the default paint as SP-ship-1 packed it), frozen: part hashes
/// include a model's materials, and what is drawn always comes from paint_materials of the host's paint, so the hull
/// material's look and data can change without moving a part hash.
[[nodiscard]] std::vector<nature::Material> placeholder_materials();

/// Profile samples per quadrant for each LOD.
inline constexpr std::array<std::uint32_t, 4> lod_profile_samples{6, 4, 2, 1};
/// Below these heights on screen (fraction of the view) the next LOD takes over.
inline constexpr std::array<float, 4> lod_min_screen{0.25f, 0.1f, 0.03f, 0.0f};

/// Sections to a four-LOD Model (finest first), one material slot per region. Fails with parts.invalid_part when a
/// section has fewer than two stations or a degenerate frame.
[[nodiscard]] Result<nature::Model> mesh_part(const Part& part, std::string generator);
/// One section's ring of points at a LOD (part space), for hulls and tools.
[[nodiscard]] std::vector<dvec3> section_points(const Section& section, std::uint32_t lod);
/// The profile's 2D points (CCW from +x) and which are creases, `k` samples per quadrant side.
struct ProfileRing {
    std::vector<dvec2> points;
    std::vector<bool> crease;
};
[[nodiscard]] ProfileRing sample_profile(const Profile& profile, std::uint32_t k, bool chamfered);
/// The model reflected across its YZ plane (x to -x), winding and tangents fixed: a mirrored twin.
[[nodiscard]] nature::Model mirror_model(const nature::Model& model);
/// Physical quantities from sections alone (volume x density per section, center, inertia); generators add the
/// kind-specific ones.
[[nodiscard]] Physical section_physics(const std::vector<Section>& sections);
/// The area of a profile (m²), from a fine fixed sampling: canonical.
[[nodiscard]] double profile_area(const Profile& profile);

/// A socket frame's rotation (columns: the child's +X, +Y, +Z in the parent's space).
[[nodiscard]] dmat3 socket_basis(const Socket& socket);
/// The socket reflected across the YZ plane (its twin), named `name`.
[[nodiscard]] Socket mirror_socket(const Socket& socket, std::string name);

// ---- Assemblies -------------------------------------------------------------------------------------------------

/// A part as a record names it: generator, seed and parameter overrides (merged over the generator's defaults).
struct PartSpec {
    std::string generator;
    std::uint64_t seed = 0;
    nlohmann::json params = nlohmann::json::object();
};

/// One filled socket: a path through the socket tree ("wing.l", "wing.l/tip") and its part, or the twin it mirrors.
struct SlotSpec {
    std::string slot;
    std::optional<PartSpec> part;
    std::string mirror;  ///< the slot whose part this one reflects (its socket must be that one's twin)
};

struct AssemblySpec {
    PartSpec root;
    std::vector<SlotSpec> slots;
};

/// A part placed in the root's space.
struct PlacedPart {
    std::string slot;    ///< "" for the root
    std::string parent;  ///< the parent's slot ("" for children of the root); empty for the root too
    std::shared_ptr<const GeneratedPart> part;
    bool mirrored = false;
    dvec3 origin{0.0};           ///< root space
    dmat3 basis{1.0};            ///< columns: the part's axes in root space (a rotation)
    std::optional<Joint> joint;  ///< its socket's joint, in its own frame (a mirrored part turns the mirrored way)
    [[nodiscard]] dvec3 to_root(const dvec3& p) const;
};

/// A socket of the assembled tree, filled or open.
struct PlacedSocket {
    std::string slot;  ///< its path
    std::string kind;
    std::uint32_t size = 0;
    bool filled = false;
    bool required = false;
    dvec3 origin{0.0};  ///< root space
    dmat3 basis{1.0};
};

struct Assembled {
    std::vector<PlacedPart> parts;  ///< the root first, then slots in record order
    std::vector<PlacedSocket> sockets;
    std::vector<Error> errors;  ///< parts.socket_mismatch, parts.unknown_socket, parts.missing_part, parts.part_overlap
    std::vector<std::string> warnings;
    std::uint32_t generated = 0;   ///< parts made by this call
    std::uint32_t cache_hits = 0;  ///< parts reused from the cache
    [[nodiscard]] bool valid() const { return errors.empty(); }
    [[nodiscard]] const PlacedPart* find(std::string_view slot) const;
};

/// Generated parts by key, shared across assemblies. Thread-safe.
class PartCache {
public:
    /// The part for a spec, made on first use. Errors: parts.unknown_generator, parts.invalid_params.
    [[nodiscard]] Result<std::shared_ptr<const GeneratedPart>> get(const PartGenerators& generators,
                                                                   const PartSpec& spec, bool* hit = nullptr);
    [[nodiscard]] std::size_t size() const;
    void clear();

private:
    mutable std::mutex mutex_;
    std::map<std::uint64_t, std::shared_ptr<const GeneratedPart>> parts_;
};

/// Builds the tree: every slot's part generated (or taken from the cache) for its socket's size, placed, mirrored
/// where the record says so, and checked. Only a record that cannot be read at all (an unknown root generator, bad
/// root parameters) fails; everything else lands in Assembled::errors so a tool can show every problem at once.
[[nodiscard]] Result<Assembled> assemble(const PartGenerators& generators, PartCache& cache, const AssemblySpec& spec);

/// The assembly's mass, center of mass and inertia (root space, about the center), by the parallel-axis rule.
/// `mass_scale`, when given, holds a factor per placed part (its tier's) applied to its mass and inertia.
[[nodiscard]] Physical aggregate(const Assembled& assembly, std::span<const double> mass_scale = {});

/// The penetration of two point sets' 26-DOPs along their least-overlapping axis (m); <= 0 when apart.
[[nodiscard]] double overlap_depth(const std::vector<dvec3>& a, const std::vector<dvec3>& b);

/// A canonical hash of everything a part holds: its model (nature::model_hash), sockets, hulls and physics.
[[nodiscard]] std::uint64_t part_hash(const GeneratedPart& part);

}  // namespace veach::parts
