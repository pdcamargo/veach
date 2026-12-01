#pragma once

// Biomes and terrain features (docs/specs/biomes/spec.md, ADR 0103; guide: docs/guides/biomes.md).
//
// A planet's ground is creator data: a *planet type* (`<name>.planet.json`) and the *biomes* it lists
// (`<name>.biome.json`), with optional Luau hooks (`<name>.biome.luau`). The toolbox ships built-in ones
// (space/biomes/, compiled in); a project's `biomes/` folder overrides a built-in by id, extends one ("extends": a JSON
// merge patch on it) or adds new ones. Humans and agents use the same files and the same API: the planet lab edits and
// reloads them, and its MCP tools query the result.
//
//   planet type   which bodies it claims (`when`), its climate, its planet-wide features (the shape of the planetary
//                 band: continents, the meter band, volcanoes...), its biomes, its sea level (altitude is above it)
//   biome         where it is (an envelope over temperature, moisture, altitude and an optional noise patch, and a
//                 priority), its terrain features, its surface layers and rules (ADR 0098), its scatter sets
//                 (declared now, placed by the scatter engine later)
//   feature       a kind (`space:canyons@1`) with parameters, lowered to a fragment of procgen field-graph nodes
//
// Lowering: the planet type and its biomes become one field graph per body (terrain_graph): planet features in
// order, then the climate from that height, then every biome's features blended over it by its mask, in priority
// order (h = h + mask (h_biome - h)), then caves. The graph is canonical (ADR 0043): procgen's interpreter, so the
// shape, and every collider made from it, is the same bits on every platform. A body's terrain hash is the graph's
// hash: the identity a save pins (ADR 0055).

#include <veach/core/error.hpp>
#include <veach/core/math.hpp>
#include <veach/procgen/field_graph.hpp>
#include <veach/procgen/field_map.hpp>
#include <veach/runtime/terrain_surface.hpp>
#include <veach/voxel/density.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace veach {
class JobSystem;
}

namespace veach::space {

struct StarSystem;
struct RealizedBody;

/// The formats this build reads (`"veach_biome": 1`, `"veach_planet": 1`).
inline constexpr std::uint32_t biome_format = 1;

/// One feature of a planet type or a biome: a registered kind and its parameters.
struct FeatureSpec {
    std::string id;    ///< a stable name in its owner: seeds its nodes, names it in queries and toggles
    std::string kind;  ///< "space:volcanoes@1"
    nlohmann::json params = nlohmann::json::object();
    bool enabled = true;
};

/// A surface slot a biome contributes (ADR 0098): a layer role with its rules. Altitude windows are in fractions
/// of the body's relief above its datum; depth in meters; field0 is temperature (C) and field1 moisture (0 to 1).
struct SlotSpec {
    std::string role;
    std::vector<TerrainRule> rules;
    std::string palette = "rock";  ///< vegetation, rock, sand, soil, snow, ice, salt, lava, regolith
    float palette_scale = 1.0f;
    float roughness_scale = 1.0f;
    /// Linear RGB this slot is painted on every body, scanned or palette (the scan's light and shade in this color):
    /// red canyon walls on a scanned planet. Unset: the body's colors.
    std::optional<math::vec3> tint;
    /// 0 to 1: how much the body's rock beds paint this slot (an erosion region's strata colors, ADR 0122): canyon
    /// walls banded by bed, debris colored by the beds above it.
    float strata = 0.0f;
    /// 0 to 1: fractured rock (joint blocks, cracks, ledges) on this slot's steep faces up close.
    float rock = 0.0f;
};

/// What a scatter set places (VCH-159, ADR 0124): a procedural model (a nature preset and/or generator with its
/// parameters, ADR 0117) or a handmade one (an asset path or id), placed by the same rules.
struct ScatterItem {
    std::string model;                                 ///< asset path or id; empty for a procedural model
    std::string preset;                                ///< "veach:oak" (veach::nature::presets())
    std::string generator;                             ///< "veach:plant@1"; empty: the preset's
    nlohmann::json params = nlohmann::json::object();  ///< merged over the preset's
    double weight = 1.0;
    std::array<double, 2> size_m{1.0, 1.0};  ///< the model's largest extent is scaled into this range
    std::uint32_t variants = 3;              ///< seeds of the model a planet shares (a forest is a handful of meshes)
    double align = 0.0;                      ///< 0 upright, 1 along the ground's normal
    double sink_m = 0.0;                     ///< how far below the ground the model's origin goes
    /// Footing (ADR 0141): the radius of what touches the ground as a share of the size (0: placed as before), a share
    /// of the size buried, and the steepest ground it stands on (degrees; 0: any).
    double footprint = 0.0;
    double bury = 0.0;
    double max_slope_deg = 0.0;
    bool collides = false;     ///< promoted near players with a collider (trees, boulders)
    bool harvestable = false;  ///< can be removed for good (a canonical edit)
    double wind = 1.0;         ///< sway response: 0 rigid, 1 a tree, more for bushes and flowers
    double blend_m = 0.0;      ///< MeshBlend seam width at its base (rocks, trunks)
    double draw_m = 0.0;       ///< drawn out to this distance (small things); 0: the scatter's mid distance
};

struct ScatterSpec {
    std::string id;
    double density = 0.0;    ///< instances per square meter where the rules give 1
    double spacing_m = 4.0;  ///< about the closest two instances come
    /// Clusters (forests and clearings, scree, groves): a smooth noise patch of this wavelength (0: none), covering
    /// `cluster_cover` of the land with `cluster_edge` softness; `cluster_floor` of the density stays outside them.
    double cluster_m = 0.0;
    double cluster_cover = 0.5;
    double cluster_edge = 0.15;
    double cluster_floor = 0.0;
    /// Another set of the same biome whose clusters this one follows (its wavelength, cover and edge, and the same
    /// noise): undergrowth, mushrooms and fallen logs inside the forest, flowers in its clearings. Empty: its own.
    std::string cluster_with;
    bool cluster_outside = false;  ///< grows outside the clusters instead (the clearings), `cluster_floor` inside
    /// Which bodies grow it, by how their surface is drawn: "any", "scanned" (Earth-like) or "palette" (alien
    /// colors get alien flora).
    std::string colors = "any";
    /// Ground cover (grass carpets, VCH-184): dense clumps placed near the viewer only, items in drifts `patch_m`
    /// wide. Visual: nothing collides with it.
    bool cover = false;
    double patch_m = 18.0;
    std::vector<TerrainRule> rules;
    std::vector<ScatterItem> items;
};

/// Where a biome is: smooth windows over the climate fields and the base altitude, times a noise patch.
struct Envelope {
    TerrainWindow temperature;  ///< C
    TerrainWindow moisture;     ///< 0 to 1
    TerrainWindow altitude;     ///< fraction of the relief, from the planet features' height
    /// A patch: veach:fbm@1 in planet meters (wavelength_planet_m > 0) through `patch_window`.
    double patch_wavelength_planet_m = 0.0;
    TerrainWindow patch_window;
    int priority = 0;  ///< higher biomes blend over lower ones; ties by id
};

struct BiomeSpec {
    std::string id;
    std::uint32_t version = 1;
    std::string name;
    std::string description;
    Envelope envelope;
    std::vector<FeatureSpec> features;
    std::vector<SlotSpec> slots;
    std::vector<ScatterSpec> scatter;
    std::string hook;                            ///< a .biome.luau path, as the file wrote it
    std::map<std::string, double> hook_outputs;  ///< the hook's outputs and their defaults
    std::string source;                          ///< "builtin:<file>" or the project path
    std::uint64_t content_hash = 0;              ///< of the resolved document (after extends)
};

/// One condition of a planet type's `when` (all its fields must hold; a list of them is any).
struct BodyCondition {
    std::vector<std::string> atmosphere;  ///< atmosphere kinds (space:atmosphere.temperate...); empty: any
    std::optional<bool> habitable;
    std::optional<bool> moon;
    std::optional<std::array<double, 2>> temperature_k;  ///< mean surface temperature in [lo, hi)
};

struct ClimateSpec {
    double greenhouse_k = 0.0;                    ///< added to the body's mean temperature
    std::optional<std::array<double, 2>> mean_c;  ///< and clamped to this
    double pole_drop_c = 30.0;                    ///< colder by this × sin² latitude
    double lapse_c = 20.0;                        ///< colder by this per relief of altitude
    double wobble_c = 6.0;                        ///< ± this from a noise
    double equator_c = 12.0;                      ///< warmer than the mean at the equator
    double moisture_scale = 1.0;                  ///< moisture = clamp(bias + scale × (0.5 + 0.45 n - 0.15 h))
    double moisture_bias = 0.0;
};

/// A region of a planet type eroded once when the body is generated (VCH-175, ADR 0118): a square of ground around a
/// feature, its rivers, weathering and collapse simulated over rock layers (veach/procgen/erosion.hpp), cached on
/// disk per seed and generator version, read back by the terrain as maps (veach:map@1). Lengths follow the body's
/// relief, so the landform keeps its proportions at every scale. docs/guides/biomes.md#erosion.
struct ErosionRegionSpec {
    std::string id;
    std::string at;              ///< "<owner>/<feature id>": centered where that feature changes the ground most
    double size = 12.0;          ///< the square's side, in reliefs
    std::uint32_t nodes = 1024;  ///< a side of the grid (cost grows with its square)
    double blend = 0.15;         ///< the border band, a fraction of the side, over which the region fades out
    /// "<owner>/<feature id>" to that feature's params inside the region: the ground the erosion starts from (a
    /// canyon's trunk without its side canyons, say). Outside the region the feature keeps its own.
    std::map<std::string, nlohmann::json, std::less<>> input;
    /// Features left out of the erosion's input ground ("<owner>/<feature id>"): fine detail finer than the grid,
    /// which the terrain adds back over the eroded ground.
    std::vector<std::string> exclude;
    /// Features the region's place should keep clear of ("<owner>/<feature id>"): it is centered where `at` changes
    /// the ground most less what these change there.
    std::vector<std::string> avoid;
    /// How far from the sea the region's center must be, in reliefs (ADR 0122): canyon country inland, whose rivers
    /// leave through the region's border rather than drown in the sea. 0: anywhere on dry ground.
    double inland = 0.0;
    /// Open sea within this many reliefs of the region's center (ADR 0151): a coastal region whose rivers run into the
    /// sea inside it. 0: no condition.
    double coast = 0.0;
    /// The farthest from the equator the region's center may be, degrees (90: anywhere): canyon country under a high
    /// sun, not in a polar winter.
    double max_latitude = 90.0;
    /// Where in the feature to center: false, where it changes the ground most (one point); true, where it changes the
    /// most ground over the region's square (canyon country rather than its deepest gorge).
    bool seek_area = false;
    nlohmann::json erosion = nlohmann::json::object();  ///< rates (docs/guides/biomes.md#erosion)
    nlohmann::json strata = nlohmann::json::object();   ///< the rock column
    nlohmann::json detail = nlohmann::json::object();   ///< fine beds and joints over the eroded ground
    /// Rivers and lakes on the eroded ground (ADR 0151, docs/guides/water.md); empty: none.
    nlohmann::json water = nlohmann::json::object();
};

/// A planet type's sea (ADR 0110, 0115): `"sea_level": 0.28` is a fixed level, a fraction of the relief above the
/// radius; `"sea_level": {"cover": [0.35, 0.75]}` draws each body's share of the surface below the level (the mean of
/// two uniform draws: middle values are common, the ends rare) and finds the level under that share of its ground.
/// `"frozen": true` makes it ice, not water: the biomes shape the ice and no liquid sea is made.
struct SeaLevelSpec {
    std::optional<double> fraction;              ///< of the relief above the radius
    std::optional<std::array<double, 2>> cover;  ///< [lo, hi]: the share of the surface below sea level
    bool frozen = false;
};

struct PlanetTypeSpec {
    std::string id;
    std::uint32_t version = 1;
    std::string name;
    std::string description;
    int priority = 0;                 ///< the first matching type by priority (then id) claims a body
    std::vector<BodyCondition> when;  ///< empty: every body
    ClimateSpec climate;
    std::vector<FeatureSpec> features;  ///< planet-wide, in order, before the biomes (what the climate sees)
    std::vector<FeatureSpec> finish;    ///< planet-wide, after the biomes (the meter detail band)
    std::vector<std::string> biomes;
    std::vector<ErosionRegionSpec> erosion;  ///< regions eroded at generation (ADR 0118)
    std::string colors = "palette";          ///< what "automatic" surface colors are on it: "scanned" or "palette"
    double cave_depth_m = 500.0;             ///< the cave band below the generated surface (ADR 0053)
    std::optional<SeaLevelSpec> sea_level;   ///< none: no sea, altitude from the radius
    std::string source;
    std::uint64_t content_hash = 0;
};

/// A feature kind's parameter names and their meaning, for tools and errors.
struct FeatureKindInfo {
    std::string_view id;  ///< "space:volcanoes@1"
    std::string_view summary;
    std::span<const std::string_view> params;
    bool planet_only = false;  ///< the planet type's base shape (one per planet)
};
[[nodiscard]] std::span<const FeatureKindInfo> feature_kinds();

/// A validated set of planet types and biomes: the built-ins plus a project's files, overrides applied.
class BiomeCatalog {
public:
    [[nodiscard]] const PlanetTypeSpec* planet_type(std::string_view id) const;
    [[nodiscard]] const BiomeSpec* biome(std::string_view id) const;
    [[nodiscard]] const std::map<std::string, PlanetTypeSpec, std::less<>>& planet_types() const { return types_; }
    [[nodiscard]] const std::map<std::string, BiomeSpec, std::less<>>& biomes() const { return biomes_; }
    /// The planet type that claims `body`: the highest priority whose `when` holds (ties by id); biome.unknown if
    /// none does.
    [[nodiscard]] Result<const PlanetTypeSpec*> select(const StarSystem& system, const RealizedBody& body) const;
    /// Hash of every type and biome's content hash, in id order.
    [[nodiscard]] std::uint64_t hash() const;
    /// Hook sources by the path a biome names (read when the catalog was built).
    [[nodiscard]] const std::string* hook_source(const BiomeSpec& biome) const;

    std::map<std::string, PlanetTypeSpec, std::less<>> types_;
    std::map<std::string, BiomeSpec, std::less<>> biomes_;
    std::map<std::string, std::string, std::less<>> hooks_;  ///< by "<biome id>": the source
};

/// One data file: a biome or a planet type (by its "veach_biome" or "veach_planet" key), as text.
struct BiomeFile {
    std::string path;  ///< "builtin:<name>" or project-relative
    std::string text;
};

/// The toolbox's built-in files (space/biomes/, compiled in).
[[nodiscard]] std::span<const BiomeFile> builtin_biome_files();

/// Reads a hook file named by a biome (path relative to the biome's file). Null: hooks can't be read.
using HookReader = std::function<Result<std::string>(const std::string& biome_path, const std::string& hook_path)>;

/// Builds a catalog: the built-ins, then `project` files over them (same id replaces, "extends" merges onto the
/// named one). Every error is biome.invalid or biome.unknown and names the file and the fix; nothing partial is
/// returned.
[[nodiscard]] Result<BiomeCatalog> build_biome_catalog(std::span<const BiomeFile> project,
                                                       const HookReader& hooks = {});

/// The JSON Schemas of the two formats (written to schemas/ by `veach schemas`).
[[nodiscard]] nlohmann::json biome_schema();
[[nodiscard]] nlohmann::json planet_type_schema();

// ---- a body's terrain from its planet type ------------------------------------------------------------------------

/// An eroded region of a body's terrain (ADR 0118): where it is and what it cost.
struct ErosionRegionInfo {
    std::string name;  ///< "<planet type id>/erosion.<region id>"
    double latitude_deg = 0.0;
    double longitude_deg = 0.0;  ///< east
    double size_m = 0.0;         ///< the square's side, realized meters
    double cell_m = 0.0;         ///< node spacing
    std::uint32_t nodes = 0;     ///< a side
    double milliseconds = 0.0;   ///< sampling and erosion when generated here; reading when from disk (not canonical)
    std::string source;          ///< "generated", "disk" or "memory"
    std::uint64_t key = 0;       ///< the cache key: everything the region is made from
    std::uint64_t map_hash = 0;  ///< the result's identity (veach::procgen::FieldMap::hash)
    std::size_t file_bytes = 0;  ///< its cache file's size
};

/// What to leave out (the planet lab's switches): biome ids, and features as "<owner id>/<feature id>" (owner: the
/// planet type's or a biome's id).
struct TerrainOptions {
    std::set<std::string, std::less<>> disabled_biomes;
    /// Also erosion regions, as "<planet type id>/erosion.<region id>" (the region's ground is then the noise's).
    std::set<std::string, std::less<>> disabled_features;
    std::string planet_type;  ///< force this type; empty: BiomeCatalog::select
    /// Where eroded regions are cached (ADR 0118): one file per region, keyed by everything it is made from. Empty:
    /// only in memory (a region generated once per process).
    std::filesystem::path erosion_cache;
    JobSystem* jobs = nullptr;  ///< runs region erosion and sampling in parallel (the same bits without)
    /// Called once per region generated (not read from a cache) with its input ground, eroded ground, sediment and
    /// drainage area on the grid (row-major, `nodes` a side): tools that show what the erosion did.
    std::function<void(const ErosionRegionInfo& region, std::span<const float> input, std::span<const float> eroded,
                       std::span<const float> sediment, std::span<const float> area)>
        on_eroded;
};

/// A point's ground as the biomes see it (canonical: the same programs as the terrain).
struct TerrainPoint {
    double base_height_m = 0.0;  ///< after the planet features (what climate and envelopes see)
    double height_m = 0.0;       ///< the generated ground above the radius (without caves)
    double altitude = 0.0;       ///< (base height - sea level) / relief: 0 at the shore (ADR 0115)
    double temperature_c = 0.0;
    double moisture = 0.0;
    struct Weight {
        std::string biome;
        double mask = 0.0;    ///< its envelope
        double weight = 0.0;  ///< after the biomes above it: the weights sum to 1
    };
    std::vector<Weight> biomes;  ///< in blend order (lowest priority first)
    std::string biome;           ///< the largest weight
    struct Contribution {
        std::string feature;  ///< "<owner>/<feature id>"
        double meters = 0.0;  ///< what it adds to the height here (negative: carves), after its biome's mask
    };
    std::vector<Contribution> features;
    double cave_m = 0.0;  ///< the cave output (positive inside a tunnel), 0 without caves
    /// The caves that follow the ground (space:caves@3, ADR 0152) here: positive where one opens, about meters from its
    /// wall where it does not; -60 without them. The scatter grows nothing within 1.5 m of an opening.
    double cave_open_m = -60.0;
};

/// Rivers and lakes at a point (ADR 0151): canonical, from the eroded regions' water (none elsewhere yet).
struct InlandWater {
    double depth_m = -1.0;  ///< of the water over the ground; zero or less: dry (how far below the ground it is)
    double level_m = 0.0;   ///< the water's surface above the radius (the ground less depth_m when dry)
    math::dvec3 flow{0.0};  ///< the water's velocity at its surface, body-fixed, m/s (0 when dry)
    double bank = 0.0;      ///< 1 at the water, falling to 0 over its region's banks_m (wet ground, no trees)
    [[nodiscard]] bool water() const { return depth_m > 0.0; }
};

/// One body's terrain: the lowered graph and its programs, the density for voxel terrain, the query.
class PlanetTerrain {
public:
    [[nodiscard]] const PlanetTypeSpec& type() const { return type_; }
    [[nodiscard]] std::span<const BiomeSpec> biomes() const { return biomes_; }
    [[nodiscard]] const std::shared_ptr<const voxel::ProgramDensity>& density() const { return density_; }
    /// The lowered field graph (JSON): what the terrain is, readable by tools.
    [[nodiscard]] const std::string& graph_json() const { return graph_json_; }
    /// The terrain's identity: the graph's hash with the cave band (ADR 0055 pins it).
    [[nodiscard]] std::uint64_t terrain_hash() const { return terrain_hash_; }
    /// Every feature as "<owner>/<id>", enabled ones only, in lowering order.
    [[nodiscard]] std::span<const std::string> features() const { return feature_names_; }
    /// The ground at a body-fixed position (meters; only its direction and the lattice point matter).
    [[nodiscard]] TerrainPoint query(const math::dvec3& position) const;
    /// TerrainPoint::height_m at many body-fixed positions (query's values, canonical), in fixed chunks on `jobs`
    /// when given (the same bits on any thread count). The ocean mask's ground (ocean.hpp).
    [[nodiscard]] std::vector<float> heights(std::span<const math::dvec3> positions, JobSystem* jobs = nullptr) const;
    /// The same at many positions, each program evaluated once over all of them (the weather's climate bake).
    [[nodiscard]] std::vector<TerrainPoint> query(std::span<const math::dvec3> positions) const;
    /// The body's surface (ADR 0098) from its biomes' slots: at most six roles over every biome, found in
    /// `library` (biome.invalid with a hint if more). `palette` paints the palette colors.
    [[nodiscard]] Result<TerrainSurfaceDesc> surface(const TerrainLayerLibrary& library, bool palette) const;
    /// Every biome's scatter sets (VCH-159) with their rules as the surface reads its slots': altitude in meters above
    /// the radius, inside the biome's envelope. In biome order, then set order.
    struct ScatterSet {
        std::string biome;  ///< its biome's id
        const ScatterSpec* spec = nullptr;
        std::vector<TerrainRule> rules;  ///< empty: everywhere in the biome
    };
    [[nodiscard]] std::vector<ScatterSet> scatter_sets() const;
    /// The body's radius, the datum heights are measured from.
    [[nodiscard]] double radius_m() const;
    /// Whether any eroded region has rivers and lakes (ADR 0151).
    [[nodiscard]] bool has_inland_water() const;
    /// Rivers and lakes at many body-fixed positions (canonical: the terrain's height there plus the regions' water
    /// over it), on `jobs` when given.
    [[nodiscard]] std::vector<InlandWater> inland_water(std::span<const math::dvec3> positions,
                                                        JobSystem* jobs = nullptr) const;
    /// The same from the regions' maps alone (cheap): level_m is -1e30 where no region's water reaches.
    [[nodiscard]] std::vector<InlandWater> water_over(std::span<const math::dvec3> positions) const;
    /// The maps of the regions with water (channels water, level, flow_e, flow_n, calm, bank; docs/guides/water.md)
    /// and the datum their level channel is measured from (the sea level, or the radius without a sea): what the
    /// renderer builds the water's surfaces from.
    struct WaterMap {
        std::shared_ptr<const procgen::FieldMap> map;
        double datum_m = 0.0;
    };
    [[nodiscard]] std::vector<WaterMap> water_maps() const;
    /// The regions eroded at generation (ADR 0118), in the planet type's order; empty when it has none.
    [[nodiscard]] std::span<const ErosionRegionInfo> erosion_regions() const { return erosion_; }
    /// Whether "automatic" colors are palettes on this body (its type's `colors`).
    [[nodiscard]] bool palette_by_default() const { return type_.colors != "scanned"; }
    /// The body's sea level in meters above the radius (its type's `sea_level`, ADR 0115): what altitude is measured
    /// from. Nullopt: the type has no sea (altitude from the radius).
    [[nodiscard]] std::optional<double> sea_level_m() const { return sea_level_m_; }
    /// The share of the surface the level was drawn to have below it (`"cover"`), or nullopt for a fixed level.
    [[nodiscard]] std::optional<double> sea_cover() const { return sea_cover_; }
    /// Whether the sea is ice (no liquid water: ocean.hpp makes none).
    [[nodiscard]] bool sea_frozen() const { return type_.sea_level && type_.sea_level->frozen; }

    struct Impl;
    [[nodiscard]] static TerrainPoint point_of(const Impl& m, std::map<std::string, double, std::less<>>& values);
    std::shared_ptr<const Impl> impl_;
    PlanetTypeSpec type_;
    std::vector<BiomeSpec> biomes_;
    std::vector<std::string> feature_names_;
    std::vector<ErosionRegionInfo> erosion_;
    std::shared_ptr<const voxel::ProgramDensity> density_;
    std::string graph_json_;
    std::uint64_t terrain_hash_ = 0;
    std::optional<double> sea_level_m_;
    std::optional<double> sea_cover_;
};

/// Lowers the body's planet type (selected or forced) and biomes into its terrain. Runs the biomes' hooks (in the
/// generator sandbox, with the body's physical record) first. Fails with biome.invalid / biome.unknown, or with the
/// procgen and voxel errors of a fragment that does not compile.
[[nodiscard]] Result<std::shared_ptr<const PlanetTerrain>> planet_terrain(const StarSystem& system,
                                                                          const RealizedBody& body,
                                                                          const BiomeCatalog& catalog,
                                                                          const TerrainOptions& options = {});

}  // namespace veach::space
