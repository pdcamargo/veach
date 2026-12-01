// Biome files as assets, the Biomes service, the planet MCP tools and the formats' schemas (biome_module.hpp).

#include <veach/space/biome_module.hpp>

#include "surface_internal.hpp"

#include <veach/core/dmath.hpp>
#include <veach/core/suggest.hpp>
#include <veach/runtime/mcp_tools.hpp>
#include <veach/space/universe.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>

namespace veach::space {

namespace {

using nlohmann::json;
constexpr double pi = 3.141592653589793238462643383279502884;
constexpr double deg = pi / 180.0;
constexpr float big = std::numeric_limits<float>::max();

class BiomeDataLoader final : public TypedAssetLoader<BiomeFileAsset> {
public:
    [[nodiscard]] std::string_view name() const override { return "biome-data"; }
    [[nodiscard]] std::span<const std::string_view> extensions() const override { return extensions_; }
    [[nodiscard]] Result<BiomeFileAsset> load(const LoadContext& ctx) const override {
        // Only the syntax here: the catalog checks the rest, across files, when it is rebuilt.
        if (json::parse(ctx.bytes, nullptr, false).is_discarded()) {
            return make_error(ErrorCode::data_parse_failed, std::format("{}: not valid JSON", ctx.path.string()),
                              "a biome or planet type file is one JSON object; see docs/guides/biomes.md");
        }
        return BiomeFileAsset{std::string(ctx.bytes)};
    }

private:
    static constexpr std::array<std::string_view, 2> extensions_{".biome.json", ".planet.json"};
};

class BiomeHookLoader final : public TypedAssetLoader<BiomeFileAsset> {
public:
    [[nodiscard]] std::string_view name() const override { return "biome-hook"; }
    [[nodiscard]] std::span<const std::string_view> extensions() const override { return extensions_; }
    [[nodiscard]] Result<BiomeFileAsset> load(const LoadContext& ctx) const override {
        return BiomeFileAsset{std::string(ctx.bytes)};
    }

private:
    static constexpr std::array<std::string_view, 1> extensions_{".biome.luau"};
};

bool is_biome_file(const std::string& name) {
    return name.ends_with(".biome.json") || name.ends_with(".planet.json") || name.ends_with(".biome.luau");
}

// ---- MCP ------------------------------------------------------------------------------------------------------------

std::unexpected<Error> invalid(std::string message, std::string hint = {}) {
    return make_error(ErrorCode::mcp_invalid_arguments, std::move(message), std::move(hint));
}

json window_json(const TerrainWindow& w) {
    json out = json::object();
    if (w.lo0 > -big) {
        out["above"] = {w.lo0, w.lo1};
    }
    if (w.hi0 < big) {
        out["below"] = {w.hi0, w.hi1};
    }
    return out;
}

json features_json(const std::vector<FeatureSpec>& list) {
    json out = json::array();
    for (const FeatureSpec& f : list) {
        out.push_back({{"id", f.id}, {"kind", f.kind}, {"params", f.params}, {"enabled", f.enabled}});
    }
    return out;
}

/// The body a tool asks about: `body` ("b1") or the home planet.
Result<std::pair<const UniverseWorld*, const RealizedBody*>> body_argument(World& world, const json& args) {
    const auto* u = services(world).find<UniverseWorld>();
    if (u == nullptr || !u->ready()) {
        return invalid("no universe in this world", "set a Universe component first (the planet lab's script does)");
    }
    const RealizedBody* b = &u->home();
    if (args.contains("body")) {
        if (!args["body"].is_string()) {
            return invalid("'body' must be a body name like \"b1\"");
        }
        b = u->system().find(args["body"].get<std::string>());
        if (b == nullptr) {
            return invalid(std::format("no body '{}'", args["body"].get<std::string>()));
        }
    }
    if (u->planet(b->index) == nullptr) {
        return invalid(std::format("{} has no biome terrain", b->name),
                       "terrain exists on home and its moons, unless Universe.terrain is \"legacy\"");
    }
    return std::pair{u, b};
}

math::dvec3 direction(double latitude_deg, double longitude_deg) {
    // The universe's convention (UniverseWorld::local_sun): latitude from +Y, longitude atan2(-z, x).
    const double lat = latitude_deg * deg;
    const double lon = longitude_deg * deg;
    return {dmath::cos(lat) * dmath::cos(lon), dmath::sin(lat), -dmath::cos(lat) * dmath::sin(lon)};
}

/// The ground at a direction: the query at the surface (two refinements of the radius).
TerrainPoint ground(const PlanetTerrain& planet, const RealizedBody& body, const math::dvec3& n, math::dvec3& at) {
    at = n * body.radius;
    TerrainPoint p = planet.query(at);
    for (int i = 0; i < 2; ++i) {
        at = n * (body.radius + p.height_m);
        p = planet.query(at);
    }
    return p;
}

json point_json(const TerrainPoint& p) {
    json biomes = json::array();
    for (const TerrainPoint::Weight& w : p.biomes) {
        biomes.push_back({{"biome", w.biome}, {"mask", w.mask}, {"weight", w.weight}});
    }
    json features = json::array();
    for (const TerrainPoint::Contribution& c : p.features) {
        features.push_back({{"feature", c.feature}, {"meters", c.meters}});
    }
    return {{"height_m", p.height_m}, {"base_height_m", p.base_height_m},
            {"altitude", p.altitude}, {"temperature_c", p.temperature_c},
            {"moisture", p.moisture}, {"biome", p.biome},
            {"biomes", biomes},       {"features", features},
            {"cave_m", p.cave_m}};
}

Result<McpToolOutput> planet_biomes(World& world, const json& /*args*/) {
    auto* biomes = services(world).find<Biomes>();
    if (biomes == nullptr) {
        return invalid("no Biomes service", "import veach::space::BiomeModule (UniverseModule does)");
    }
    if (auto* assets = services(world).find<AssetServer>()) {
        static_cast<void>(biomes->rebuild(*assets));  // picks up new files; an error shows below
    }
    json out;
    if (biomes->error()) {
        out["error"] = {{"code", slug(biomes->error()->code)},
                        {"message", biomes->error()->message},
                        {"hint", biomes->error()->hint}};
    }
    out["files"] = biomes->files();
    out["generation"] = biomes->generation();
    json kinds = json::array();
    for (const FeatureKindInfo& k : feature_kinds()) {
        kinds.push_back({{"kind", k.id},
                         {"summary", k.summary},
                         {"params", std::vector<std::string>(k.params.begin(), k.params.end())},
                         {"planet_only", k.planet_only}});
    }
    out["feature_kinds"] = kinds;
    if (const auto& catalog = biomes->catalog()) {
        json types = json::array();
        for (const auto& [id, t] : catalog->planet_types()) {
            types.push_back({{"id", id},
                             {"version", t.version},
                             {"source", t.source},
                             {"priority", t.priority},
                             {"description", t.description},
                             {"features", features_json(t.features)},
                             {"finish", features_json(t.finish)},
                             {"biomes", t.biomes},
                             {"cave_depth_m", t.cave_depth_m}});
        }
        json list = json::array();
        for (const auto& [id, b] : catalog->biomes()) {
            json slots = json::array();
            for (const SlotSpec& s : b.slots) {
                slots.push_back(s.role);
            }
            json scatter = json::array();
            for (const ScatterSpec& s : b.scatter) {
                scatter.push_back(s.id);
            }
            list.push_back({{"id", id},
                            {"version", b.version},
                            {"source", b.source},
                            {"description", b.description},
                            {"priority", b.envelope.priority},
                            {"envelope",
                             {{"temperature", window_json(b.envelope.temperature)},
                              {"moisture", window_json(b.envelope.moisture)},
                              {"altitude", window_json(b.envelope.altitude)}}},
                            {"features", features_json(b.features)},
                            {"surface", slots},
                            {"scatter", scatter},
                            {"hook", b.hook}});
        }
        out["planet_types"] = types;
        out["biomes"] = list;
    }
    if (const auto* u = services(world).find<UniverseWorld>(); u != nullptr && u->ready()) {
        if (const auto planet = u->planet(u->home().index)) {
            json biome_order = json::array();
            for (const BiomeSpec& b : planet->biomes()) {
                biome_order.push_back(b.id);
            }
            out["home"] = {{"body", u->home().name},
                           {"planet_type", planet->type().id},
                           {"biomes", biome_order},
                           {"features", std::vector<std::string>(planet->features().begin(), planet->features().end())},
                           {"terrain_hash", std::format("{:016x}", planet->terrain_hash())}};
        }
    }
    return McpToolOutput{std::move(out)};
}

Result<McpToolOutput> planet_point(World& world, const json& args) {
    auto body = body_argument(world, args);
    if (!body) {
        return std::unexpected(body.error());
    }
    if (!args.contains("latitude") || !args.contains("longitude") || !args["latitude"].is_number() ||
        !args["longitude"].is_number()) {
        return invalid("'latitude' and 'longitude' are required, in degrees");
    }
    const auto& [u, b] = *body;
    const PlanetTerrain& planet = *u->planet(b->index);
    math::dvec3 at{};
    const TerrainPoint p =
        ground(planet, *b, direction(args["latitude"].get<double>(), args["longitude"].get<double>()), at);
    json out = point_json(p);
    out["body"] = b->name;
    out["position"] = json::array({at.x, at.y, at.z});
    if (planet.has_inland_water()) {
        // Lakes and rivers (ADR 0151): canonical, like the sea's queries.
        const InlandWater w = planet.inland_water(std::span(&at, 1)).front();
        out["inland_water"] = {{"water", w.water()},
                               {"depth_m", w.depth_m},
                               {"level_m", w.level_m},
                               {"flow", json::array({w.flow.x, w.flow.y, w.flow.z})},
                               {"speed", math::length(w.flow)},
                               {"bank", w.bank}};
    }
    return McpToolOutput{std::move(out)};
}

Result<McpToolOutput> planet_find(World& world, const json& args) {
    auto body = body_argument(world, args);
    if (!body) {
        return std::unexpected(body.error());
    }
    const auto& [u, b] = *body;
    const PlanetTerrain& planet = *u->planet(b->index);
    const std::string biome = args.value("biome", "");
    const std::string feature = args.value("feature", "");
    if (biome.empty() == feature.empty()) {
        return invalid("give one of 'biome' (an id) or 'feature' (\"<owner>/<id>\")",
                       "planet_biomes lists the home planet's biomes and features");
    }
    const auto count = static_cast<std::size_t>(std::clamp(args.value("count", 5), 1, 50));
    // A latitude-longitude grid of about 20,000 points, scored by the biome's weight or the feature's |meters|.
    struct Hit {
        double score, latitude, longitude;
    };
    std::vector<Hit> hits;
    bool known = false;
    for (int i = 0; i < 100; ++i) {
        const double lat = -89.1 + 178.2 * i / 99.0;
        const int columns = std::max(8, static_cast<int>(200.0 * dmath::cos(lat * deg)));
        for (int j = 0; j < columns; ++j) {
            const double lon = -180.0 + 360.0 * (j + 0.5) / columns;
            const TerrainPoint p = planet.query(direction(lat, lon) * b->radius);
            double score = 0.0;
            if (!biome.empty()) {
                for (const TerrainPoint::Weight& w : p.biomes) {
                    if (w.biome == biome) {
                        score = w.weight;
                        known = true;
                    }
                }
            } else {
                for (const TerrainPoint::Contribution& c : p.features) {
                    if (c.feature == feature) {
                        score = std::fabs(c.meters);
                        known = true;
                    }
                }
            }
            if (score > 0.0) {
                hits.push_back({score, lat, lon});
            }
        }
    }
    if (!known) {
        std::vector<std::string> names;
        for (const BiomeSpec& s : planet.biomes()) {
            names.push_back(s.id);
        }
        names.insert(names.end(), planet.features().begin(), planet.features().end());
        const std::string& asked = biome.empty() ? feature : biome;
        return invalid(std::format("{} has no '{}'{}", b->name, asked, detail::suggestion(asked, names)),
                       "planet_biomes lists the home planet's biomes and features");
    }
    // Strongest first; ties (a biome at full weight) nearest the equator, where the light is best.
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& x, const Hit& y) {
        return x.score != y.score ? x.score > y.score : std::fabs(x.latitude) < std::fabs(y.latitude);
    });
    // The strongest places, at least 3 degrees apart.
    json found = json::array();
    std::vector<Hit> kept;
    for (const Hit& h : hits) {
        const bool near = std::any_of(kept.begin(), kept.end(), [&](const Hit& k) {
            return math::dot(direction(h.latitude, h.longitude), direction(k.latitude, k.longitude)) >
                   dmath::cos(3.0 * deg);
        });
        if (near) {
            continue;
        }
        kept.push_back(h);
        found.push_back({{"latitude", h.latitude}, {"longitude", h.longitude}, {"score", h.score}});
        if (kept.size() == count) {
            break;
        }
    }
    return McpToolOutput{json{{"body", b->name}, {"places", found}, {"covered", hits.size()}}};
}

}  // namespace

Result<> Biomes::rebuild(AssetServer& assets) {
    // New files in biomes/ (sorted, so the order never depends on the file system's).
    const std::filesystem::path dir = std::filesystem::path(assets.root()) / "biomes";
    std::error_code ec;
    if (std::filesystem::is_directory(dir, ec)) {
        std::vector<std::string> found;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec)) {
            const std::string name = entry.path().filename().string();
            if (entry.is_regular_file() && is_biome_file(name)) {
                found.push_back("biomes/" + entry.path().lexically_relative(dir).generic_string());
            }
        }
        std::sort(found.begin(), found.end());
        for (const std::string& path : found) {
            if (std::find(files_.begin(), files_.end(), path) == files_.end()) {
                files_.push_back(path);
                handles_.push_back(assets.load<BiomeFileAsset>(path));
            }
        }
    }
    return rebuild_loaded(assets);
}

Result<> Biomes::rebuild_loaded(const AssetServer& assets) {
    std::vector<BiomeFile> files;
    std::map<std::string, std::string, std::less<>> texts;
    for (std::size_t i = 0; i < files_.size(); ++i) {
        const BiomeFileAsset* data = assets.get(handles_[i]);
        if (data == nullptr) {
            const Error* failed = assets.error(handles_[i].id);
            error_ = failed != nullptr
                         ? *failed
                         : Error{ErrorCode::biome_invalid, std::format("{} did not load", files_[i]), "see the log"};
            return std::unexpected(*error_);
        }
        texts[files_[i]] = data->text;
        if (!files_[i].ends_with(".luau")) {
            files.push_back({files_[i], data->text});
        }
    }
    const HookReader hooks = [&](const std::string& biome_path, const std::string& hook) -> Result<std::string> {
        const std::string path = (std::filesystem::path(biome_path).parent_path() / hook).generic_string();
        const auto it = texts.find(path);
        if (it == texts.end()) {
            return make_error(ErrorCode::biome_invalid, std::format("no file {}", path));
        }
        return it->second;
    };
    auto catalog = build_biome_catalog(files, hooks);
    if (!catalog) {
        error_ = catalog.error();
        log::error("space", catalog.error());
        return std::unexpected(catalog.error());
    }
    error_.reset();
    if (catalog_ == nullptr || catalog_->hash() != catalog->hash()) {
        catalog_ = std::make_shared<const BiomeCatalog>(std::move(*catalog));
        ++generation_;
        log::info("space", "biomes: {} planet types and {} biomes ({} project files), generation {}",
                  catalog_->planet_types().size(), catalog_->biomes().size(), files.size(), generation_);
    }
    return {};
}

BiomeModule::BiomeModule(World& world) {
    world.module<BiomeModule>();
    auto state = std::make_shared<Biomes>();
    static std::vector<std::shared_ptr<Biomes>> held;  // the service outlives the module's listeners
    held.push_back(state);
    services(world).provide<Biomes>(*state);
    if (auto* assets = services(world).find<AssetServer>()) {
        assets->add_loader(std::make_unique<BiomeDataLoader>());
        assets->add_loader(std::make_unique<BiomeHookLoader>());
        if (auto built = state->rebuild(*assets); !built) {
            log::error("space", "biomes: the project's files were not used: {}", built.error().message);
        }
        Biomes* biomes = state.get();
        const AssetServer* server = assets;
        assets->on_reloaded([biomes, server](AssetId, AssetTypeKey type, const void*) -> Result<> {
            if (type != asset_type_key<BiomeFileAsset>()) {
                return {};
            }
            return biomes->rebuild_loaded(*server);
        });
    } else {
        auto built = build_biome_catalog({});
        if (built) {
            state->catalog_ = std::make_shared<const BiomeCatalog>(std::move(*built));
        } else {
            log::error("space", built.error());
        }
    }

    // A windowed run also finds new files: the folder is rescanned once a second (reload only re-reads loaded
    // files). Headless runs rescan only when asked (planet_biomes, Biomes::rebuild), so they stay deterministic.
    if (const auto* platform = services(world).find<Platform>();
        platform != nullptr && platform->backend() != PlatformBackend::headless) {
        auto frames = std::make_shared<std::uint64_t>(0);
        world.system("BiomeFolderScan").kind<phase::Input>().run([state, frames](Iter& it) {
            if (++*frames % 60 != 0) {
                return;
            }
            if (auto* assets = services(it.world()).find<AssetServer>()) {
                static_cast<void>(state->rebuild(*assets));
            }
        });
    }

    Services* registry = find_services(world);
    McpTools* tools = registry != nullptr ? registry->find<McpTools>() : nullptr;
    if (tools == nullptr) {
        return;
    }
    const auto add = [&](McpTool tool) {
        if (auto added = tools->add(std::move(tool)); !added) {
            log::error("space", added.error());
        }
    };
    const json body_property = {{"type", "string"}, {"description", "A body with terrain (\"b1\"); default: home."}};
    add({.name = "planet_biomes",
         .description =
             "The biome catalog: every planet type and biome (id, version, source file, envelope, features, surface "
             "roles, scatter sets), the feature kinds and their parameters, the last load error, and the home "
             "planet's planet type, biome blend order, enabled features and terrain hash. Rescans the project's "
             "biomes/ folder for new files.",
         .input_schema = {{"type", "object"}, {"properties", json::object()}, {"additionalProperties", false}},
         .handler = planet_biomes});
    add({.name = "planet_point",
         .description = "The ground at a latitude and longitude (degrees) of a body with biome terrain: height above "
                        "the radius (m), the base height the climate sees, temperature (C), moisture, every biome's "
                        "mask and blend weight, the dominant biome, what each feature adds there (m), the cave "
                        "field and, in a region with rivers and lakes, the inland water (depth, level, flow, bank). "
                        "Canonical: the same programs as the terrain.",
         .input_schema = {{"type", "object"},
                          {"properties",
                           {{"latitude", {{"type", "number"}, {"minimum", -90}, {"maximum", 90}}},
                            {"longitude", {{"type", "number"}}},
                            {"body", body_property}}},
                          {"required", {"latitude", "longitude"}},
                          {"additionalProperties", false}},
         .handler = planet_point});
    add({.name = "planet_find",
         .description = "Where a biome dominates or a feature is strongest on a body: a ~20,000-point latitude and "
                        "longitude grid scored by the biome's weight or the feature's |meters|, the best places at "
                        "least 3 degrees apart. Use it to aim the planet lab's camera at a volcano or a canyon.",
         .input_schema = {{"type", "object"},
                          {"properties",
                           {{"biome", {{"type", "string"}, {"description", "A biome id (\"space:desert\")."}}},
                            {"feature",
                             {{"type", "string"},
                              {"description", "\"<owner>/<feature id>\" (\"space:temperate/volcanoes\")."}}},
                            {"count", {{"type", "integer"}, {"minimum", 1}, {"maximum", 50}, {"default", 5}}},
                            {"body", body_property}}},
                          {"additionalProperties", false}},
         .handler = planet_find});
}

// ---- schemas --------------------------------------------------------------------------------------------------------

namespace {

json window_schema() {
    const json pair = {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 2}, {"maxItems", 2}};
    return {{"type", "object"},
            {"description",
             "A smooth window: rises from 0 at above[0] to 1 at above[1], falls to 0 from below[0] to "
             "below[1]."},
            {"properties", {{"above", pair}, {"below", pair}}},
            {"additionalProperties", false}};
}

json length_schema(bool height) {
    json units = {{"planet_m", {{"type", "number"}, {"exclusiveMinimum", 0}}},
                  {"m", {{"type", "number"}, {"exclusiveMinimum", 0}}}};
    if (height) {
        units["relief"] = {{"type", "number"}};
        units["planet_m"] = {{"type", "number"}};
        units["m"] = {{"type", "number"}};
    }
    return {{"type", "object"},
            {"properties", units},
            {"minProperties", 1},
            {"maxProperties", 1},
            {"additionalProperties", false}};
}

json feature_schema() {
    std::vector<std::string> ids;
    for (const FeatureKindInfo& k : feature_kinds()) {
        ids.emplace_back(k.id);
    }
    return {{"type", "array"},
            {"items",
             {{"type", "object"},
              {"properties",
               {{"id", {{"type", "string"}, {"pattern", "^[^/]+$"}}},
                {"kind", {{"type", "string"}, {"enum", ids}}},
                {"params", {{"type", "object"}}},
                {"enabled", {{"type", "boolean"}}}}},
              {"required", {"id", "kind"}},
              {"additionalProperties", false}}}};
}

json rule_schema() {
    return {{"type", "object"},
            {"properties",
             {{"altitude", window_schema()},
              {"slope", window_schema()},
              {"depth", {{"oneOf", {window_schema(), {{"const", "surface"}}}}}},
              {"temperature", window_schema()},
              {"moisture", window_schema()},
              {"strength", {{"type", "number"}, {"exclusiveMinimum", 0}}}}},
            {"additionalProperties", false}};
}

}  // namespace

namespace {

// The biome schema is built in pieces: as one initializer expression it ran MSVC out of heap (C1060).
json envelope_schema() {
    return {{"type", "object"},
            {"properties",
             {{"priority", {{"type", "integer"}}},
              {"temperature", window_schema()},
              {"moisture", window_schema()},
              {"altitude", window_schema()},
              {"patch", {{"type", "object"}, {"properties", {{"wavelength", length_schema(false)}}}}}}},
            {"additionalProperties", false}};
}

json surface_schema(const json& rules) {
    return {
        {"type", "array"},
        {"items",
         {{"type", "object"},
          {"properties",
           {{"role", {{"type", "string"}}},
            {"rules", rules},
            {"palette", {{"enum", {"vegetation", "rock", "sand", "soil", "snow", "ice", "salt", "lava", "regolith"}}}},
            {"palette_scale", {{"type", "number"}}},
            {"roughness_scale", {{"type", "number"}}},
            {"tint",
             {{"type", "array"}, {"items", {{"type", "number"}, {"minimum", 0}}}, {"minItems", 3}, {"maxItems", 3}}},
            {"strata", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
            {"rock", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}}}},
          {"required", {"role", "rules"}},
          {"additionalProperties", false}}}};
}

json scatter_item_schema() {
    return {{"type", "object"},
            {"properties",
             {{"model", {{"type", "string"}, {"description", "A handmade model: an asset path or id."}}},
              {"preset", {{"type", "string"}, {"description", "A nature preset (\"veach:oak\", ADR 0117)."}}},
              {"generator",
               {{"type", "string"},
                {"description", "A procedural generator id (\"veach:plant@1\") with its params (ADR 0117)."}}},
              {"params", {{"type", "object"}}},
              {"weight", {{"type", "number"}, {"minimum", 0}}},
              {"size_m", {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 2}, {"maxItems", 2}}},
              {"variants", {{"type", "integer"}, {"minimum", 1}, {"maximum", 64}}},
              {"align", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
              {"sink_m", {{"type", "number"}}},
              {"footprint",
               {{"type", "number"},
                {"minimum", 0},
                {"maximum", 1},
                {"description",
                 "Footing (ADR 0141): the radius of what touches the ground as a share of the size (a trunk 0.03, a "
                 "rock 0.3). Above 0 the ground is refined on the distance field, spots without rock under them are "
                 "skipped and the item goes down by its footprint's drop across the slope."}}},
              {"bury",
               {{"type", "number"},
                {"minimum", 0},
                {"maximum", 1},
                {"description", "A share of the size below the ground, added to sink_m (rocks)."}}},
              {"max_slope",
               {{"type", "number"},
                {"minimum", 0},
                {"maximum", 90},
                {"description", "Degrees: none where the ground is steeper (0: any slope)."}}},
              {"collides", {{"type", "boolean"}}},
              {"harvestable", {{"type", "boolean"}}},
              {"wind", {{"type", "number"}, {"minimum", 0}}},
              {"blend_m", {{"type", "number"}, {"minimum", 0}}},
              {"draw_m", {{"type", "number"}, {"minimum", 0}}}}},
            {"anyOf", {{{"required", {"model"}}}, {{"required", {"preset"}}}, {{"required", {"generator"}}}}},
            {"additionalProperties", false}};
}

json scatter_schema(const json& rules) {
    const json cluster = {{"type", "object"},
                          {"properties",
                           {{"wavelength_m", {{"type", "number"}, {"minimum", 0}}},
                            {"cover", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
                            {"edge", {{"type", "number"}, {"exclusiveMinimum", 0}}},
                            {"floor", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
                            {"with", {{"type", "string"}}},
                            {"outside", {{"type", "boolean"}}}}},
                          {"additionalProperties", false}};
    const json items = {{"type", "array"}, {"minItems", 1}, {"items", scatter_item_schema()}};
    const json set = {{"type", "object"},
                      {"properties",
                       {{"id", {{"type", "string"}}},
                        {"density", {{"type", "number"}, {"minimum", 0}}},
                        {"spacing_m", {{"type", "number"}, {"exclusiveMinimum", 0}}},
                        {"colors", {{"enum", {"any", "scanned", "palette"}}}},
                        {"cover", {{"type", "boolean"}}},
                        {"patch_m", {{"type", "number"}, {"exclusiveMinimum", 0}}},
                        {"cluster", cluster},
                        {"rules", rules},
                        {"items", items}}},
                      {"required", {"id", "items"}},
                      {"additionalProperties", false}};
    return {{"type", "array"}, {"items", set}};
}

}  // namespace

json biome_schema() {
    const json rules = {{"type", "array"}, {"items", rule_schema()}, {"minItems", 1}};
    return {{"$schema", "https://json-schema.org/draft/2020-12/schema"},
            {"$id", "biome.schema.json"},
            {"description", "A Veach biome (<name>.biome.json): docs/guides/biomes.md. Generated by `veach schemas`."},
            {"type", "object"},
            {"properties",
             {{"$schema", {{"type", "string"}}},
              {"veach_biome", {{"const", biome_format}}},
              {"id", {{"type", "string"}, {"pattern", "^[^:]+:.+$"}}},
              {"version", {{"type", "integer"}, {"minimum", 1}}},
              {"name", {{"type", "string"}}},
              {"description", {{"type", "string"}}},
              {"extends", {{"type", "string"}}},
              {"envelope", envelope_schema()},
              {"features", feature_schema()},
              {"surface", surface_schema(rules)},
              {"scatter", scatter_schema(rules)},
              {"hook", {{"type", "string"}, {"pattern", "\\.biome\\.luau$"}}},
              {"hook_outputs", {{"type", "object"}, {"additionalProperties", {{"type", "number"}}}}}}},
            {"required", {"veach_biome", "id"}},
            {"additionalProperties", false}};
}

json planet_type_schema() {
    const json condition = {
        {"type", "object"},
        {"properties",
         {{"atmosphere", {{"type", "array"}, {"items", {{"type", "string"}}}}},
          {"habitable", {{"type", "boolean"}}},
          {"moon", {{"type", "boolean"}}},
          {"temperature_k", {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 2}, {"maxItems", 2}}}}},
        {"additionalProperties", false}};
    json climate_props = json::object();
    for (const char* key :
         {"greenhouse_k", "pole_drop_c", "lapse_c", "wobble_c", "equator_c", "moisture_scale", "moisture_bias"}) {
        climate_props[key] = {{"type", "number"}};
    }
    climate_props["mean_c"] = {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 2}, {"maxItems", 2}};
    // Erosion regions (ADR 0118, docs/guides/biomes.md#erosion): the rates, strata and detail are checked when a body's
    // terrain is built, with the region named; the schema lists their fields.
    const json number = {{"type", "number"}};
    const json relief = {{"type", "object"},
                         {"properties", {{"relief", number}}},
                         {"required", {"relief"}},
                         {"additionalProperties", false}};
    const json rock = {{"type", "object"},
                       {"properties", {{"erodibility", number}, {"weathering", number}, {"talus", number}}},
                       {"additionalProperties", false}};
    json erosion_props = json::object();
    for (const char* key : {"iterations", "incision", "weathering", "weathering_slope", "talus_rate", "talus_steps",
                            "sediment_talus", "sediment_erodibility", "sediment_decay", "shield", "channel",
                            "roughness", "flood_every", "drainage_every", "diffusion", "diffusion_slope"}) {
        erosion_props[key] = number;
    }
    erosion_props["routing"] = {{"enum", {"mfd", "d8"}}};
    erosion_props["uplift"] = relief;
    erosion_props["rock"] = rock;
    // Built in pieces: as one initializer expression the schema ran MSVC out of heap (C1060).
    const json triple = {{"type", "array"},
                         {"items", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
                         {"minItems", 3},
                         {"maxItems", 3}};
    const json bed_range = {{"type", "array"},
                            {"items", {{"type", "integer"}, {"minimum", 1}, {"maximum", 64}}},
                            {"minItems", 2},
                            {"maxItems", 2}};
    const json formation = {{"type", "object"},
                            {"properties", {{"color", triple}, {"beds", bed_range}}},
                            {"required", {"color"}},
                            {"additionalProperties", false}};
    const json colors = {
        {"type", "object"},
        {"properties", {{"formations", {{"type", "array"}, {"items", formation}}}, {"soft", number}, {"vary", number}}},
        {"additionalProperties", false}};
    const json strata = {{"type", "object"},
                         {"properties",
                          {{"thickness", number},
                           {"cliff", {{"type", "array"}, {"items", number}, {"minItems", 2}, {"maxItems", 2}}},
                           {"bench", number},
                           {"hard", rock},
                           {"soft", rock},
                           {"colors", colors}}},
                         {"additionalProperties", false}};
    const json detail = {{"type", "object"},
                         {"properties",
                          {{"keep", number},
                           {"beds", number},
                           {"wetness", number},
                           {"talus", number},
                           {"cliffs",
                            {{"type", "object"},
                             {"description",
                              "Rock detail on the region's steep walls (ADR 0142): joint blocks that cut the beds at "
                              "their own heights and thin beds that break a wall into ledges. slope: the eroded "
                              "ground's rise over run where it fades in; cell_m: a block's width; depth_m: how far its "
                              "beds move; joint: the share of a block over which it meets its neighbor; beds_m, cliff, "
                              "bench: the thin beds (as strata's)."},
                             {"properties",
                              {{"slope", {{"type", "array"}, {"items", number}, {"minItems", 2}, {"maxItems", 2}}},
                               {"cell_m", number},
                               {"depth_m", number},
                               {"joint", number},
                               {"beds_m", number},
                               {"cliff", {{"type", "array"}, {"items", number}, {"minItems", 2}, {"maxItems", 2}}},
                               {"bench", number}}},
                             {"additionalProperties", false}}}}},
                         {"additionalProperties", false}};
    const json input_source = {{"type", "object"},
                               {"properties", {{"kind", {{"type", "string"}}}, {"params", {{"type", "object"}}}}},
                               {"required", {"params"}},
                               {"additionalProperties", false}};
    json region_props = json::object();
    region_props["id"] = {{"type", "string"}};
    region_props["at"] = {{"type", "string"},
                          {"description", "<owner id>/<feature id>: centered where it changes the ground most"}};
    region_props["size"] = relief;
    region_props["nodes"] = {{"type", "integer"}, {"minimum", 64}, {"maximum", 4096}};
    region_props["blend"] = {{"type", "number"}, {"exclusiveMinimum", 0}, {"maximum", 0.4}};
    region_props["input"] = {{"type", "object"}, {"additionalProperties", input_source}};
    region_props["exclude"] = {{"type", "array"}, {"items", {{"type", "string"}}}};
    region_props["avoid"] = {{"type", "array"}, {"items", {{"type", "string"}}}};
    region_props["inland"] = relief;
    region_props["max_latitude"] = {{"type", "number"}, {"exclusiveMinimum", 0}, {"maximum", 90}};
    region_props["seek"] = {{"enum", {"point", "area"}}};
    region_props["erosion"] = {{"type", "object"}, {"properties", erosion_props}, {"additionalProperties", false}};
    region_props["strata"] = strata;
    region_props["detail"] = detail;
    const json region = {
        {"type", "object"}, {"properties", region_props}, {"required", {"id", "at"}}, {"additionalProperties", false}};
    const json sea_cover = {{"type", "array"},
                            {"items", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
                            {"minItems", 2},
                            {"maxItems", 2}};
    const json sea_object = {{"type", "object"},
                             {"properties", {{"cover", sea_cover}, {"frozen", {{"type", "boolean"}}}}},
                             {"required", {"cover"}},
                             {"additionalProperties", false}};
    const json sea_level = {{"oneOf", {{{"type", {"number", "null"}}}, sea_object}}};
    return {{"$schema", "https://json-schema.org/draft/2020-12/schema"},
            {"$id", "planet.schema.json"},
            {"description",
             "A Veach planet type (<name>.planet.json): docs/guides/biomes.md. Generated by `veach schemas`."},
            {"type", "object"},
            {"properties",
             {{"$schema", {{"type", "string"}}},
              {"veach_planet", {{"const", biome_format}}},
              {"id", {{"type", "string"}, {"pattern", "^[^:]+:.+$"}}},
              {"version", {{"type", "integer"}, {"minimum", 1}}},
              {"name", {{"type", "string"}}},
              {"description", {{"type", "string"}}},
              {"extends", {{"type", "string"}}},
              {"priority", {{"type", "integer"}}},
              {"when", {{"oneOf", {condition, {{"type", "array"}, {"items", condition}}}}}},
              {"climate", {{"type", "object"}, {"properties", climate_props}, {"additionalProperties", false}}},
              {"colors", {{"enum", {"scanned", "palette"}}}},
              {"cave_depth_m", {{"type", "number"}, {"exclusiveMinimum", 0}}},
              {"sea_level", sea_level},
              {"features", feature_schema()},
              {"finish", feature_schema()},
              {"biomes", {{"type", "array"}, {"items", {{"type", "string"}}}, {"minItems", 1}}},
              {"erosion",
               {{"type", "object"},
                {"properties", {{"regions", {{"type", "array"}, {"items", region}}}}},
                {"additionalProperties", false}}}}},
            {"required", {"veach_planet", "id", "biomes"}},
            {"additionalProperties", false}};
}

}  // namespace veach::space
