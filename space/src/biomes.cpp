// The biome catalog (biomes.hpp): built-in and project files, overrides and extends, validation with fixes.

#include <veach/space/biomes.hpp>

#include "surface_internal.hpp"

#include <veach/core/hash.hpp>
#include <veach/core/suggest.hpp>
#include <veach/space/gen/atmosphere.hpp>
#include <veach/space/realization.hpp>

#include <algorithm>
#include <format>
#include <limits>

namespace veach::space {

namespace {

using nlohmann::json;
constexpr float big = std::numeric_limits<float>::max();

/// Errors that start with the file and the document's id.
struct Where {
    std::string file;
    std::string id;

    [[nodiscard]] std::unexpected<Error> invalid(std::string_view message, std::string hint = {}) const {
        return make_error(ErrorCode::biome_invalid,
                          std::format("{}{}: {}", file, id.empty() ? "" : std::format(" ({})", id), message),
                          std::move(hint));
    }
};

Result<> only_keys(const Where& at, const json& object, std::string_view what,
                   std::initializer_list<std::string_view> keys) {
    std::vector<std::string> known(keys.begin(), keys.end());
    for (const auto& [key, value] : object.items()) {
        if (key == "$schema" || std::find(known.begin(), known.end(), key) != known.end()) {
            continue;
        }
        std::string list;
        for (const std::string& k : known) {
            list += (list.empty() ? "" : ", ") + k;
        }
        return at.invalid(std::format("{} has no field '{}'{}", what, key, detail::suggestion(key, known)),
                          std::format("its fields are {}", list));
    }
    return {};
}

Result<std::array<double, 2>> pair_of(const Where& at, const json& v, std::string_view what) {
    if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number()) {
        return at.invalid(std::format("{} must be [from, to]", what));
    }
    return std::array<double, 2>{v[0].get<double>(), v[1].get<double>()};
}

/// {"above": [from, to], "below": [from, to]}: rises from 0 at above[0] to 1 at above[1], falls back to 0 from
/// below[0] to below[1].
Result<TerrainWindow> window_of(const Where& at, const json& v, std::string_view what) {
    if (!v.is_object()) {
        return at.invalid(std::format("{} must be a window like {{\"above\": [0.1, 0.2]}}", what),
                          "a window has \"above\": [from, to] (rises from 0 to 1), \"below\": [from, to] (falls from 1 "
                          "to 0), or both");
    }
    if (auto ok = only_keys(at, v, what, {"above", "below"}); !ok) {
        return std::unexpected(ok.error());
    }
    TerrainWindow w;
    if (v.contains("above")) {
        auto p = pair_of(at, v["above"], std::format("{}.above", what));
        if (!p) {
            return std::unexpected(p.error());
        }
        if (!((*p)[1] > (*p)[0])) {
            return at.invalid(std::format("{}.above must rise: [from, to] with to > from", what));
        }
        w.lo0 = static_cast<float>((*p)[0]);
        w.lo1 = static_cast<float>((*p)[1]);
    }
    if (v.contains("below")) {
        auto p = pair_of(at, v["below"], std::format("{}.below", what));
        if (!p) {
            return std::unexpected(p.error());
        }
        if (!((*p)[1] > (*p)[0])) {
            return at.invalid(std::format("{}.below must fall: [from, to] with to > from", what));
        }
        w.hi0 = static_cast<float>((*p)[0]);
        w.hi1 = static_cast<float>((*p)[1]);
    }
    if (w.lo1 > w.hi0 && w.hi0 != big) {
        return at.invalid(std::format("{}: 'below' starts before 'above' ends", what),
                          "a window is above[0] < above[1] <= below[0] < below[1]");
    }
    return w;
}

Result<TerrainRule> rule_of(const Where& at, const json& v) {
    if (!v.is_object()) {
        return at.invalid("a rule must be an object");
    }
    if (auto ok = only_keys(at, v, "a rule", {"altitude", "slope", "depth", "temperature", "moisture", "strength"});
        !ok) {
        return std::unexpected(ok.error());
    }
    TerrainRule r;
    const auto take = [&](std::string_view key, TerrainWindow& into) -> Result<> {
        if (!v.contains(key)) {
            return {};
        }
        auto w = window_of(at, v[std::string(key)], key);
        if (!w) {
            return std::unexpected(w.error());
        }
        into = *w;
        return {};
    };
    if (v.contains("depth") && v["depth"].is_string()) {
        if (v["depth"] != "surface") {
            return at.invalid("depth is a window or \"surface\"",
                              "\"surface\" is untouched ground: not the walls of a dig (below 0.12 to 0.35 m)");
        }
        r.depth = {-big, -big, 0.12f, 0.35f};
    } else if (auto ok = take("depth", r.depth); !ok) {
        return std::unexpected(ok.error());
    }
    for (const auto& [key, into] : {std::pair<std::string_view, TerrainWindow*>{"altitude", &r.altitude},
                                    {"slope", &r.slope},
                                    {"temperature", &r.field0},
                                    {"moisture", &r.field1}}) {
        if (auto ok = take(key, *into); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (v.contains("strength")) {
        if (!v["strength"].is_number() || !(v["strength"].get<double>() > 0.0)) {
            return at.invalid("a rule's strength must be a positive number");
        }
        r.strength = v["strength"].get<float>();
    }
    return r;
}

Result<std::vector<TerrainRule>> rules_of(const Where& at, const json& v) {
    if (!v.is_array() || v.empty()) {
        return at.invalid("'rules' must be a non-empty array of rules",
                          "a rule is windows over altitude, slope, depth, temperature and moisture; the largest wins");
    }
    std::vector<TerrainRule> out;
    for (const json& r : v) {
        auto rule = rule_of(at, r);
        if (!rule) {
            return std::unexpected(rule.error());
        }
        out.push_back(*rule);
    }
    return out;
}

Result<std::vector<FeatureSpec>> features_of(const Where& at, const json& v, bool planet) {
    if (!v.is_array()) {
        return at.invalid("'features' must be an array");
    }
    std::vector<FeatureSpec> out;
    for (const json& f : v) {
        if (!f.is_object() || !f.contains("id") || !f["id"].is_string() || !f.contains("kind") ||
            !f["kind"].is_string()) {
            return at.invalid("every feature needs a string \"id\" and \"kind\"",
                              "for example {\"id\": \"canyons\", \"kind\": \"space:canyons@1\"}");
        }
        if (auto ok = only_keys(at, f, "a feature", {"id", "kind", "params", "enabled"}); !ok) {
            return std::unexpected(ok.error());
        }
        FeatureSpec spec{.id = f["id"].get<std::string>(), .kind = f["kind"].get<std::string>()};
        if (spec.id.empty() || spec.id.find('/') != std::string::npos) {
            return at.invalid(std::format("feature id '{}' must be a non-empty name without '/'", spec.id));
        }
        for (const FeatureSpec& other : out) {
            if (other.id == spec.id) {
                return at.invalid(std::format("feature id '{}' is used twice", spec.id),
                                  "feature ids seed their nodes: give each its own");
            }
        }
        const auto kinds = feature_kinds();
        const auto kind =
            std::find_if(kinds.begin(), kinds.end(), [&](const FeatureKindInfo& k) { return k.id == spec.kind; });
        if (kind == kinds.end()) {
            std::vector<std::string> names;
            for (const FeatureKindInfo& k : kinds) {
                names.emplace_back(k.id);
            }
            return make_error(ErrorCode::biome_unknown,
                              std::format("{}: feature '{}' has an unknown kind '{}'{}", at.file, spec.id, spec.kind,
                                          detail::suggestion(spec.kind, names)),
                              "kinds are versioned, like space:canyons@1; the planet lab's planet_biomes tool lists "
                              "them");
        }
        if (kind->planet_only && !planet) {
            return at.invalid(std::format("feature '{}': {} shapes a whole planet", spec.id, spec.kind),
                              "put it in a planet type's features, not a biome's");
        }
        if (f.contains("params")) {
            if (!f["params"].is_object()) {
                return at.invalid(std::format("feature '{}': 'params' must be an object", spec.id));
            }
            std::vector<std::string> known(kind->params.begin(), kind->params.end());
            for (const auto& [key, value] : f["params"].items()) {
                if (std::find(known.begin(), known.end(), key) == known.end()) {
                    std::string list;
                    for (const std::string& k : known) {
                        list += (list.empty() ? "" : ", ") + k;
                    }
                    return at.invalid(std::format("feature '{}': {} has no parameter '{}'{}", spec.id, spec.kind, key,
                                                  detail::suggestion(key, known)),
                                      std::format("its parameters are {}", list));
                }
            }
            spec.params = f["params"];
        }
        if (f.contains("enabled")) {
            if (!f["enabled"].is_boolean()) {
                return at.invalid(std::format("feature '{}': 'enabled' must be true or false", spec.id));
            }
            spec.enabled = f["enabled"].get<bool>();
        }
        out.push_back(std::move(spec));
    }
    return out;
}

constexpr std::array<std::string_view, 9> palettes{"vegetation", "rock", "sand", "soil",    "snow",
                                                   "ice",        "salt", "lava", "regolith"};

Result<BiomeSpec> biome_of(const Where& at, const json& doc) {
    if (auto ok = only_keys(at, doc, "a biome",
                            {"veach_biome", "id", "version", "name", "description", "extends", "envelope", "features",
                             "surface", "scatter", "hook", "hook_outputs"});
        !ok) {
        return std::unexpected(ok.error());
    }
    BiomeSpec b;
    b.id = doc["id"].get<std::string>();
    if (doc.contains("version")) {
        if (!doc["version"].is_number_unsigned() || doc["version"].get<std::uint32_t>() == 0) {
            return at.invalid("'version' must be a positive integer",
                              "bump it whenever the biome's output changes (ADR 0055)");
        }
        b.version = doc["version"].get<std::uint32_t>();
    }
    b.name = doc.value("name", b.id);
    b.description = doc.value("description", "");
    if (doc.contains("envelope")) {
        const json& e = doc["envelope"];
        if (!e.is_object()) {
            return at.invalid("'envelope' must be an object");
        }
        if (auto ok = only_keys(at, e, "an envelope", {"priority", "temperature", "moisture", "altitude", "patch"});
            !ok) {
            return std::unexpected(ok.error());
        }
        if (e.contains("priority")) {
            if (!e["priority"].is_number_integer()) {
                return at.invalid("'priority' must be an integer", "higher biomes blend over lower ones");
            }
            b.envelope.priority = e["priority"].get<int>();
        }
        for (const auto& [key, into] :
             {std::pair<std::string_view, TerrainWindow*>{"temperature", &b.envelope.temperature},
              {"moisture", &b.envelope.moisture},
              {"altitude", &b.envelope.altitude}}) {
            if (e.contains(key)) {
                auto w = window_of(at, e[std::string(key)], std::format("envelope.{}", key));
                if (!w) {
                    return std::unexpected(w.error());
                }
                *into = *w;
            }
        }
        if (e.contains("patch")) {
            const json& p = e["patch"];
            if (!p.is_object() || !p.contains("wavelength") || !p["wavelength"].is_object() ||
                !p["wavelength"].contains("planet_m") || !p["wavelength"]["planet_m"].is_number()) {
                return at.invalid("envelope.patch needs a \"wavelength\": {\"planet_m\": ...} and a window",
                                  "for example {\"wavelength\": {\"planet_m\": 400000}, \"above\": [0.1, 0.3]}: "
                                  "patches where a noise of that size is above 0.1 to 0.3");
            }
            b.envelope.patch_wavelength_planet_m = p["wavelength"]["planet_m"].get<double>();
            json window = p;
            window.erase("wavelength");
            auto w = window_of(at, window, "envelope.patch");
            if (!w) {
                return std::unexpected(w.error());
            }
            b.envelope.patch_window = *w;
        }
    }
    if (doc.contains("features")) {
        auto f = features_of(at, doc["features"], false);
        if (!f) {
            return std::unexpected(f.error());
        }
        b.features = std::move(*f);
    }
    if (doc.contains("surface")) {
        if (!doc["surface"].is_array()) {
            return at.invalid("'surface' must be an array of slots");
        }
        for (const json& s : doc["surface"]) {
            if (!s.is_object() || !s.contains("role") || !s["role"].is_string() || !s.contains("rules")) {
                return at.invalid("every surface slot needs a \"role\" and \"rules\"",
                                  "a role names a terrain layer: grass, cliff, snow... (veach::space::surface_layers)");
            }
            if (auto ok = only_keys(
                    at, s, "a surface slot",
                    {"role", "rules", "palette", "palette_scale", "roughness_scale", "tint", "strata", "rock"});
                !ok) {
                return std::unexpected(ok.error());
            }
            SlotSpec slot{.role = s["role"].get<std::string>()};
            auto rules = rules_of(at, s["rules"]);
            if (!rules) {
                return std::unexpected(rules.error());
            }
            slot.rules = std::move(*rules);
            if (s.contains("palette")) {
                const std::string p = s["palette"].is_string() ? s["palette"].get<std::string>() : std::string();
                if (std::find(palettes.begin(), palettes.end(), p) == palettes.end()) {
                    const std::vector<std::string> names(palettes.begin(), palettes.end());
                    return at.invalid(std::format("slot '{}': unknown palette color '{}'{}", slot.role, p,
                                                  detail::suggestion(p, names)),
                                      "palette colors: vegetation, rock, sand, soil, snow, ice, salt, lava, regolith");
                }
                slot.palette = p;
            }
            slot.palette_scale = s.value("palette_scale", 1.0f);
            slot.roughness_scale = s.value("roughness_scale", 1.0f);
            for (const auto& [key, into] : {std::pair{"strata", &slot.strata}, std::pair{"rock", &slot.rock}}) {
                if (s.contains(key)) {
                    if (!s[key].is_number() || s[key].get<double>() < 0.0 || s[key].get<double>() > 1.0) {
                        return at.invalid(std::format("slot '{}': '{}' must be a number from 0 to 1", slot.role, key),
                                          std::string(key) == "strata"
                                              ? "how much the body's rock beds paint the slot (an erosion region's "
                                                "strata colors)"
                                              : "how much fractured rock shows on the slot's steep faces up close");
                    }
                    *into = s[key].get<float>();
                }
            }
            if (s.contains("tint")) {
                const json& t = s["tint"];
                if (!t.is_array() || t.size() != 3 || !t[0].is_number() || !t[1].is_number() || !t[2].is_number() ||
                    t[0].get<double>() < 0.0 || t[1].get<double>() < 0.0 || t[2].get<double>() < 0.0) {
                    return at.invalid(std::format("slot '{}': 'tint' must be [r, g, b], linear, 0 or more", slot.role),
                                      "an albedo like [0.42, 0.16, 0.07] (red sandstone); the scan's light and shade "
                                      "are kept");
                }
                slot.tint = math::vec3(t[0].get<float>(), t[1].get<float>(), t[2].get<float>());
            }
            b.slots.push_back(std::move(slot));
        }
    }
    if (doc.contains("scatter")) {
        if (!doc["scatter"].is_array()) {
            return at.invalid("'scatter' must be an array of scatter sets");
        }
        for (const json& s : doc["scatter"]) {
            if (!s.is_object() || !s.contains("id") || !s["id"].is_string() || !s.contains("items")) {
                return at.invalid("every scatter set needs an \"id\" and \"items\"");
            }
            if (auto ok = only_keys(
                    at, s, "a scatter set",
                    {"id", "density", "spacing_m", "cluster", "colors", "cover", "patch_m", "rules", "items"});
                !ok) {
                return std::unexpected(ok.error());
            }
            ScatterSpec set{.id = s["id"].get<std::string>(),
                            .density = s.value("density", 0.0),
                            .spacing_m = s.value("spacing_m", 4.0)};
            if (set.density < 0.0 || set.spacing_m <= 0.0) {
                return at.invalid(std::format("scatter set '{}': 'density' must be 0 or more and 'spacing_m' more "
                                              "than 0",
                                              set.id),
                                  "density is instances per square meter (a forest: 0.02 to 0.05); spacing_m is about "
                                  "the closest two come (a tree's crown radius)");
            }
            set.colors = s.value("colors", "any");
            set.cover = s.value("cover", false);
            set.patch_m = s.value("patch_m", 18.0);
            if (set.colors != "any" && set.colors != "scanned" && set.colors != "palette") {
                return at.invalid(
                    std::format("scatter set '{}': 'colors' is \"any\", \"scanned\" or \"palette\"", set.id),
                    "\"palette\" grows it only on bodies drawn in palette colors (alien flora), "
                    "\"scanned\" only on Earth-like ones");
            }
            if (s.contains("cluster")) {
                const json& c = s["cluster"];
                if (auto ok = only_keys(at, c, "a scatter cluster",
                                        {"wavelength_m", "cover", "edge", "floor", "with", "outside"});
                    !ok) {
                    return std::unexpected(ok.error());
                }
                set.cluster_m = c.value("wavelength_m", 0.0);
                set.cluster_cover = c.value("cover", 0.5);
                set.cluster_edge = c.value("edge", 0.15);
                set.cluster_floor = c.value("floor", 0.0);
                set.cluster_outside = c.value("outside", false);
                if (c.contains("with")) {
                    // Another set's clusters: the same noise, wavelength, cover and edge (an earlier set of this
                    // biome), so undergrowth grows in its forests or flowers in its clearings.
                    set.cluster_with = c.value("with", "");
                    const auto other = std::ranges::find(b.scatter, set.cluster_with, &ScatterSpec::id);
                    if (other == b.scatter.end() || other->cluster_m <= 0.0 || !other->cluster_with.empty()) {
                        return at.invalid(
                            std::format("scatter set '{}': cluster 'with' names '{}', which is not an earlier set of "
                                        "this biome with its own cluster",
                                        set.id, set.cluster_with),
                            "list the forest first, then {\"cluster\": {\"with\": \"forest\", \"floor\": 0.05}} on the "
                            "set that follows it (\"outside\": true for its clearings)");
                    }
                    set.cluster_m = other->cluster_m;
                    set.cluster_cover = other->cluster_cover;
                    set.cluster_edge = other->cluster_edge;
                }
                if (set.cluster_m < 0.0 || set.cluster_cover < 0.0 || set.cluster_cover > 1.0 ||
                    set.cluster_edge <= 0.0 || set.cluster_floor < 0.0 || set.cluster_floor > 1.0) {
                    return at.invalid(
                        std::format("scatter set '{}': a cluster's wavelength_m is 0 or more, cover and "
                                    "floor 0 to 1, edge more than 0",
                                    set.id),
                        "a forest: {\"wavelength_m\": 600, \"cover\": 0.55, \"edge\": 0.12, \"floor\": 0.05}");
                }
            }
            if (s.contains("rules")) {
                auto rules = rules_of(at, s["rules"]);
                if (!rules) {
                    return std::unexpected(rules.error());
                }
                set.rules = std::move(*rules);
            }
            if (!s["items"].is_array() || s["items"].empty()) {
                return at.invalid(std::format("scatter set '{}': 'items' must be a non-empty array", set.id));
            }
            for (const json& i : s["items"]) {
                if (auto ok = only_keys(
                        at, i, "a scatter item",
                        {"model", "preset", "generator", "params", "weight", "size_m", "variants", "align", "sink_m",
                         "footprint", "bury", "max_slope", "collides", "harvestable", "wind", "blend_m", "draw_m"});
                    !ok) {
                    return std::unexpected(ok.error());
                }
                ScatterItem item;
                item.model = i.value("model", "");
                item.preset = i.value("preset", "");
                item.generator = i.value("generator", "");
                const bool procedural = !item.preset.empty() || !item.generator.empty();
                if (item.model.empty() == !procedural) {
                    return at.invalid(
                        std::format("scatter set '{}': an item is a \"model\" or a procedural one (\"preset\" and/or "
                                    "\"generator\")",
                                    set.id),
                        "a model is a handmade asset (path or id); a procedural one is a nature preset (\"veach:oak\") "
                        "or generator (\"veach:plant@1\") with its params (ADR 0117), placed by the same rules");
                }
                item.variants = i.value("variants", 3u);
                item.align = i.value("align", 0.0);
                item.sink_m = i.value("sink_m", 0.0);
                item.footprint = i.value("footprint", 0.0);
                item.bury = i.value("bury", 0.0);
                item.max_slope_deg = i.value("max_slope", 0.0);
                if (item.footprint < 0.0 || item.footprint > 1.0 || item.bury < 0.0 || item.bury > 1.0 ||
                    item.max_slope_deg < 0.0 || item.max_slope_deg > 90.0) {
                    return at.invalid(
                        std::format("scatter set '{}': an item's footprint and bury are 0 to 1, max_slope 0 to 90",
                                    set.id),
                        "footprint: the radius of what touches the ground as a share of the size (a trunk 0.03, a "
                        "rock 0.3); bury: the share of the size below the ground; max_slope: degrees (0: any)");
                }
                item.harvestable = i.value("harvestable", false);
                item.wind = i.value("wind", 1.0);
                item.blend_m = i.value("blend_m", 0.0);
                item.draw_m = i.value("draw_m", 0.0);
                if (item.variants < 1 || item.variants > 64 || item.align < 0.0 || item.align > 1.0) {
                    return at.invalid(
                        std::format("scatter set '{}': an item's variants is 1 to 64 and align 0 to 1", set.id),
                        "variants: how many seeds of the model a planet shares (3 to 6); align: 0 "
                        "upright (trees), 1 along the ground (rocks)");
                }
                if (i.contains("params")) {
                    item.params = i["params"];
                }
                item.weight = i.value("weight", 1.0);
                if (i.contains("size_m")) {
                    auto size = pair_of(at, i["size_m"], "size_m");
                    if (!size) {
                        return std::unexpected(size.error());
                    }
                    item.size_m = *size;
                }
                item.collides = i.value("collides", false);
                set.items.push_back(std::move(item));
            }
            b.scatter.push_back(std::move(set));
        }
    }
    if (doc.contains("hook")) {
        if (!doc["hook"].is_string() || !doc["hook"].get<std::string>().ends_with(".biome.luau")) {
            return at.invalid("'hook' must name a .biome.luau file next to the biome");
        }
        b.hook = doc["hook"].get<std::string>();
        if (!doc.contains("hook_outputs") || !doc["hook_outputs"].is_object() || doc["hook_outputs"].empty()) {
            return at.invalid("a hook needs 'hook_outputs': the numbers it writes, with their defaults",
                              "for example \"hook_outputs\": {\"volcano_chance\": 0.3}; features read them with "
                              "{\"hook\": \"volcano_chance\"}");
        }
        for (const auto& [key, value] : doc["hook_outputs"].items()) {
            if (!value.is_number()) {
                return at.invalid(std::format("hook output '{}' needs a number (its default)", key));
            }
            b.hook_outputs[key] = value.get<double>();
        }
    }
    return b;
}

Result<std::vector<BodyCondition>> when_of(const Where& at, const json& v) {
    const json list = v.is_array() ? v : json::array({v});
    std::vector<BodyCondition> out;
    for (const json& c : list) {
        if (!c.is_object()) {
            return at.invalid("'when' is a condition or a list of them (any one holds)");
        }
        if (auto ok = only_keys(at, c, "a condition", {"atmosphere", "habitable", "moon", "temperature_k"}); !ok) {
            return std::unexpected(ok.error());
        }
        BodyCondition cond;
        if (c.contains("atmosphere")) {
            if (!c["atmosphere"].is_array()) {
                return at.invalid("'atmosphere' is a list of atmosphere kinds",
                                  "space:atmosphere.none, .temperate, .hazy or .carbon_dioxide");
            }
            for (const json& k : c["atmosphere"]) {
                cond.atmosphere.push_back(k.get<std::string>());
            }
        }
        if (c.contains("habitable")) {
            cond.habitable = c["habitable"].get<bool>();
        }
        if (c.contains("moon")) {
            cond.moon = c["moon"].get<bool>();
        }
        if (c.contains("temperature_k")) {
            auto p = pair_of(at, c["temperature_k"], "temperature_k");
            if (!p) {
                return std::unexpected(p.error());
            }
            cond.temperature_k = *p;
        }
        out.push_back(std::move(cond));
    }
    return out;
}

/// A planet type's "erosion": {"regions": [...]} (ADR 0118). The rates, strata and detail are checked when a
/// body's terrain is built (erosion.cpp), with the region named.
Result<std::vector<ErosionRegionSpec>> erosion_of(const Where& at, const json& v, const std::string& type_id) {
    // A feature name without an owner is the planet type's own ("ranges": "<this type>/ranges"), so a type that
    // extends another keeps its regions on its own features.
    const auto full = [&](const std::string& name) {
        return name.find('/') == std::string::npos ? type_id + "/" + name : name;
    };
    if (!v.is_object()) {
        return at.invalid("'erosion' must be an object like {\"regions\": [...]}");
    }
    if (auto ok = only_keys(at, v, "erosion", {"regions"}); !ok) {
        return std::unexpected(ok.error());
    }
    std::vector<ErosionRegionSpec> out;
    if (!v.contains("regions")) {
        return out;
    }
    if (!v["regions"].is_array()) {
        return at.invalid("'erosion.regions' must be an array");
    }
    for (const json& r : v["regions"]) {
        if (!r.is_object() || !r.contains("id") || !r["id"].is_string() || !r.contains("at") || !r["at"].is_string()) {
            return at.invalid("every erosion region needs a string \"id\" and \"at\"",
                              "for example {\"id\": \"canyon\", \"at\": \"space:desert/canyons\"}: centered where that "
                              "feature changes the ground most");
        }
        if (auto ok = only_keys(at, r, "an erosion region",
                                {"id", "at", "size", "nodes", "blend", "input", "exclude", "avoid", "inland", "coast",
                                 "max_latitude", "seek", "erosion", "strata", "detail", "water"});
            !ok) {
            return std::unexpected(ok.error());
        }
        ErosionRegionSpec e{.id = r["id"].get<std::string>(), .at = r["at"].get<std::string>()};
        if (e.id.empty() || e.id.find('/') != std::string::npos) {
            return at.invalid(std::format("erosion region id '{}' must be a non-empty name without '/'", e.id));
        }
        for (const ErosionRegionSpec& other : out) {
            if (other.id == e.id) {
                return at.invalid(std::format("erosion region id '{}' is used twice", e.id));
            }
        }
        if (e.at.empty()) {
            return at.invalid(std::format("erosion region '{}': 'at' is empty", e.id),
                              "name a feature as <owner id>/<feature id> (space:desert/canyons), or the type's own "
                              "feature by its id (ranges)");
        }
        e.at = full(e.at);
        if (r.contains("size")) {
            const json& size = r["size"];
            if (!size.is_object() || size.size() != 1 || !size.contains("relief") || !size["relief"].is_number() ||
                !(size["relief"].get<double>() > 0.0)) {
                return at.invalid(std::format("erosion region '{}': 'size' must be like {{\"relief\": 12}}", e.id),
                                  "the square's side in reliefs: the landform keeps its proportions at every scale");
            }
            e.size = size["relief"].get<double>();
        }
        if (r.contains("nodes")) {
            if (!r["nodes"].is_number_integer() || r["nodes"].get<std::int64_t>() < 64 ||
                r["nodes"].get<std::int64_t>() > 4096) {
                return at.invalid(std::format("erosion region '{}': 'nodes' must be an integer from 64 to 4096", e.id),
                                  "the grid's side; generation time grows with its square");
            }
            e.nodes = r["nodes"].get<std::uint32_t>();
        }
        if (r.contains("inland")) {
            const json& inland = r["inland"];
            if (!inland.is_object() || inland.size() != 1 || !inland.contains("relief") ||
                !inland["relief"].is_number() || !(inland["relief"].get<double>() >= 0.0)) {
                return at.invalid(std::format("erosion region '{}': 'inland' must be like {{\"relief\": 8}}", e.id),
                                  "how far from the sea the region's center must be, in reliefs (0: anywhere dry)");
            }
            e.inland = inland["relief"].get<double>();
        }
        if (r.contains("coast")) {
            const json& coast = r["coast"];
            if (!coast.is_object() || coast.size() != 1 || !coast.contains("relief") || !coast["relief"].is_number() ||
                !(coast["relief"].get<double>() > 0.0)) {
                return at.invalid(std::format("erosion region '{}': 'coast' must be like {{\"relief\": 2}}", e.id),
                                  "open sea within this many reliefs of the region's center, so its rivers reach it");
            }
            e.coast = coast["relief"].get<double>();
        }
        if (r.contains("seek")) {
            if (!r["seek"].is_string() || (r["seek"] != "point" && r["seek"] != "area")) {
                return at.invalid(std::format("erosion region '{}': 'seek' must be \"point\" or \"area\"", e.id),
                                  "point: centered where the feature changes the ground most; area: where it changes "
                                  "the most ground over the region's square");
            }
            e.seek_area = r["seek"] == "area";
        }
        if (r.contains("max_latitude")) {
            const json& m = r["max_latitude"];
            if (!m.is_number() || !(m.get<double>() > 0.0 && m.get<double>() <= 90.0)) {
                return at.invalid(
                    std::format("erosion region '{}': 'max_latitude' must be a number over 0 up to 90", e.id),
                    "the farthest from the equator its center may be, in degrees");
            }
            e.max_latitude = m.get<double>();
        }
        if (r.contains("blend")) {
            if (!r["blend"].is_number() || !(r["blend"].get<double>() > 0.0 && r["blend"].get<double>() <= 0.4)) {
                return at.invalid(std::format("erosion region '{}': 'blend' must be a number over 0 up to 0.4", e.id),
                                  "the border band, a fraction of the side, over which the region fades out");
            }
            e.blend = r["blend"].get<double>();
        }
        if (r.contains("input")) {
            if (!r["input"].is_object()) {
                return at.invalid(std::format("erosion region '{}': 'input' must map features to params", e.id),
                                  "like {\"space:desert/canyons\": {\"tributaries\": 0}}");
            }
            for (const auto& [feature, entry] : r["input"].items()) {
                if (!entry.is_object() || feature.empty() || !entry.contains("params") ||
                    !entry["params"].is_object() || (entry.contains("kind") && !entry["kind"].is_string())) {
                    return at.invalid(
                        std::format("erosion region '{}': input '{}' must be <owner>/<feature>: {{\"kind\": ..., "
                                    "\"params\": {{...}}}}",
                                    e.id, feature),
                        "params for the feature inside the region; kind (optional) the feature kind they are written "
                        "for: a project that changes the feature's kind keeps it as it is");
                }
                if (auto ok = only_keys(at, entry, "an erosion input", {"kind", "params"}); !ok) {
                    return std::unexpected(ok.error());
                }
                e.input[full(feature)] = entry;
            }
        }
        for (const auto& [key, into] :
             {std::pair<const char*, std::vector<std::string>*>{"exclude", &e.exclude}, {"avoid", &e.avoid}}) {
            if (!r.contains(key)) {
                continue;
            }
            if (!r[key].is_array()) {
                return at.invalid(std::format("erosion region '{}': '{}' must list features", e.id, key));
            }
            for (const json& f : r[key]) {
                if (!f.is_string() || f.get<std::string>().empty()) {
                    return at.invalid(
                        std::format("erosion region '{}': '{}' lists <owner>/<feature> names", e.id, key));
                }
                into->push_back(full(f.get<std::string>()));
            }
        }
        for (const auto& [key, into] : {std::pair<const char*, json*>{"erosion", &e.erosion},
                                        {"strata", &e.strata},
                                        {"detail", &e.detail},
                                        {"water", &e.water}}) {
            if (r.contains(key)) {
                if (!r[key].is_object()) {
                    return at.invalid(std::format("erosion region '{}': '{}' must be an object", e.id, key));
                }
                *into = r[key];
            }
        }
        out.push_back(std::move(e));
    }
    return out;
}

Result<PlanetTypeSpec> planet_of(const Where& at, const json& doc) {
    if (auto ok =
            only_keys(at, doc, "a planet type",
                      {"veach_planet", "id", "version", "name", "description", "extends", "priority", "when", "climate",
                       "colors", "cave_depth_m", "sea_level", "features", "finish", "biomes", "erosion"});
        !ok) {
        return std::unexpected(ok.error());
    }
    PlanetTypeSpec t;
    t.id = doc["id"].get<std::string>();
    t.version = doc.value("version", 1u);
    t.name = doc.value("name", t.id);
    t.description = doc.value("description", "");
    t.priority = doc.value("priority", 0);
    if (doc.contains("when")) {
        auto w = when_of(at, doc["when"]);
        if (!w) {
            return std::unexpected(w.error());
        }
        t.when = std::move(*w);
    }
    if (doc.contains("climate")) {
        const json& c = doc["climate"];
        if (auto ok = only_keys(at, c, "a climate",
                                {"greenhouse_k", "mean_c", "pole_drop_c", "lapse_c", "wobble_c", "equator_c",
                                 "moisture_scale", "moisture_bias"});
            !ok) {
            return std::unexpected(ok.error());
        }
        ClimateSpec& s = t.climate;
        s.greenhouse_k = c.value("greenhouse_k", s.greenhouse_k);
        if (c.contains("mean_c")) {
            auto p = pair_of(at, c["mean_c"], "climate.mean_c");
            if (!p) {
                return std::unexpected(p.error());
            }
            s.mean_c = *p;
        }
        s.pole_drop_c = c.value("pole_drop_c", s.pole_drop_c);
        s.lapse_c = c.value("lapse_c", s.lapse_c);
        s.wobble_c = c.value("wobble_c", s.wobble_c);
        s.equator_c = c.value("equator_c", s.equator_c);
        s.moisture_scale = c.value("moisture_scale", s.moisture_scale);
        s.moisture_bias = c.value("moisture_bias", s.moisture_bias);
    }
    t.colors = doc.value("colors", t.colors);
    if (t.colors != "scanned" && t.colors != "palette") {
        return at.invalid(std::format("'colors' is '{}'", t.colors),
                          "\"scanned\" (the scans' own colors when automatic) or \"palette\" (the planet's palette)");
    }
    t.cave_depth_m = doc.value("cave_depth_m", t.cave_depth_m);
    if (!(t.cave_depth_m > 0.0)) {
        return at.invalid("'cave_depth_m' must be positive",
                          "the cave band below the surface, meters (500 by default)");
    }
    if (doc.contains("sea_level") && !doc["sea_level"].is_null()) {
        const json& v = doc["sea_level"];
        const char* hint =
            "a fraction of the relief above the radius (\"sea_level\": 0.28), or the share of the "
            "surface below it, drawn per body: {\"cover\": [0.35, 0.75]} (\"frozen\": true for ice)";
        SeaLevelSpec sea;
        if (v.is_number()) {
            sea.fraction = v.get<double>();
        } else if (v.is_object()) {
            if (auto ok = only_keys(at, v, "a sea level", {"cover", "frozen"}); !ok) {
                return std::unexpected(ok.error());
            }
            if (!v.contains("cover")) {
                return at.invalid("'sea_level' has no 'cover'", hint);
            }
            auto p = pair_of(at, v["cover"], "sea_level.cover");
            if (!p) {
                return std::unexpected(p.error());
            }
            if (!((*p)[0] >= 0.0 && (*p)[0] <= (*p)[1] && (*p)[1] <= 1.0)) {
                return at.invalid("'sea_level.cover' must be [lo, hi] with 0 <= lo <= hi <= 1", hint);
            }
            sea.cover = *p;
            if (v.contains("frozen")) {
                if (!v["frozen"].is_boolean()) {
                    return at.invalid("'sea_level.frozen' must be true or false", hint);
                }
                sea.frozen = v["frozen"].get<bool>();
            }
        } else {
            return at.invalid("'sea_level' must be a number, an object or null", hint);
        }
        t.sea_level = sea;
    }
    for (const auto& [key, into] :
         {std::pair<std::string_view, std::vector<FeatureSpec>*>{"features", &t.features}, {"finish", &t.finish}}) {
        if (doc.contains(key)) {
            auto f = features_of(at, doc[std::string(key)], true);
            if (!f) {
                return std::unexpected(f.error());
            }
            *into = std::move(*f);
        }
    }
    if (doc.contains("erosion")) {
        auto e = erosion_of(at, doc["erosion"], t.id);
        if (!e) {
            return std::unexpected(e.error());
        }
        t.erosion = std::move(*e);
    }
    if (!doc.contains("biomes") || !doc["biomes"].is_array() || doc["biomes"].empty()) {
        return at.invalid("'biomes' must list at least one biome id",
                          "the first with no envelope is the base; others blend over it by priority");
    }
    for (const json& b : doc["biomes"]) {
        if (!b.is_string()) {
            return at.invalid("'biomes' lists biome ids as strings");
        }
        t.biomes.push_back(b.get<std::string>());
    }
    return t;
}

struct Doc {
    std::string path;
    json value;
    bool planet = false;
};

std::string kind_word(bool planet) {
    return planet ? "planet type" : "biome";
}

}  // namespace

const PlanetTypeSpec* BiomeCatalog::planet_type(std::string_view id) const {
    const auto it = types_.find(id);
    return it == types_.end() ? nullptr : &it->second;
}

const BiomeSpec* BiomeCatalog::biome(std::string_view id) const {
    const auto it = biomes_.find(id);
    return it == biomes_.end() ? nullptr : &it->second;
}

const std::string* BiomeCatalog::hook_source(const BiomeSpec& biome) const {
    const auto it = hooks_.find(biome.id);
    return it == hooks_.end() ? nullptr : &it->second;
}

std::uint64_t BiomeCatalog::hash() const {
    std::uint64_t h = hash_id("space:biome_catalog");
    for (const auto& [id, t] : types_) {
        h = veach::hash(h, t.content_hash);
    }
    for (const auto& [id, b] : biomes_) {
        h = veach::hash(h, b.content_hash);
    }
    return h;
}

namespace {

bool holds(const BodyCondition& c, const StarSystem& system, const RealizedBody& body) {
    if (!c.atmosphere.empty()) {
        const auto* air = detail::air_of(system, body);
        const std::string_view kind = air != nullptr ? air->kind : ::space::gen::atmosphere_none;
        if (std::find(c.atmosphere.begin(), c.atmosphere.end(), kind) == c.atmosphere.end()) {
            return false;
        }
    }
    if (c.habitable) {
        const auto* physics = detail::physics_of(system, body);
        const bool h = physics != nullptr && physics->potentially_habitable;
        if (h != *c.habitable) {
            return false;
        }
    }
    if (c.moon && (body.parent != 0) != *c.moon) {
        return false;
    }
    if (c.temperature_k) {
        const double t = detail::mean_temperature_k(system, body);
        if (t < (*c.temperature_k)[0] || t >= (*c.temperature_k)[1]) {
            return false;
        }
    }
    return true;
}

}  // namespace

Result<const PlanetTypeSpec*> BiomeCatalog::select(const StarSystem& system, const RealizedBody& body) const {
    std::vector<const PlanetTypeSpec*> order;
    for (const auto& [id, t] : types_) {
        order.push_back(&t);
    }
    std::stable_sort(order.begin(), order.end(),
                     [](const PlanetTypeSpec* a, const PlanetTypeSpec* b) { return a->priority > b->priority; });
    for (const PlanetTypeSpec* t : order) {
        if (t->when.empty() || std::any_of(t->when.begin(), t->when.end(),
                                           [&](const BodyCondition& c) { return holds(c, system, body); })) {
            return t;
        }
    }
    return make_error(ErrorCode::biome_unknown, std::format("no planet type claims body {}", body.name),
                      "give one planet type no 'when' (it takes every body nothing else claims), or force one with "
                      "Universe.planet_type");
}

Result<BiomeCatalog> build_biome_catalog(std::span<const BiomeFile> project, const HookReader& hooks) {
    // Two layers, built-in then project: within a layer an id is defined once.
    std::array<std::map<std::string, Doc, std::less<>>, 2> layers;
    std::map<std::string, std::string, std::less<>> builtin_hooks;
    for (int layer = 0; layer < 2; ++layer) {
        const std::span<const BiomeFile> files = layer == 0 ? builtin_biome_files() : project;
        for (const BiomeFile& f : files) {
            if (f.path.ends_with(".luau")) {
                if (layer == 0) {
                    builtin_hooks[f.path] = f.text;
                }
                continue;
            }
            const Where at{f.path, {}};
            json doc = json::parse(f.text, nullptr, false);
            if (doc.is_discarded() || !doc.is_object()) {
                return make_error(ErrorCode::data_parse_failed, std::format("{}: not a JSON object", f.path),
                                  "a biome or planet type file is one JSON object; see docs/guides/biomes.md");
            }
            const bool planet = doc.contains("veach_planet");
            const char* format_key = planet ? "veach_planet" : "veach_biome";
            if (!doc.contains(format_key) || !doc[format_key].is_number_integer() ||
                doc[format_key].get<std::int64_t>() != biome_format) {
                return at.invalid(std::format("\"veach_biome\" or \"veach_planet\" must be {}", biome_format),
                                  "the first key says what the file is: a biome or a planet type, format 1");
            }
            if (!doc.contains("id") || !doc["id"].is_string() ||
                doc["id"].get<std::string>().find(':') == std::string::npos) {
                return at.invalid("\"id\" must be a namespaced string like \"mygame:jungle\"",
                                  "built-in ids start with space:; use your game's or mod's own prefix");
            }
            const std::string id = doc["id"].get<std::string>();
            if (auto [it, fresh] =
                    layers.at(static_cast<std::size_t>(layer)).try_emplace(id, Doc{f.path, std::move(doc), planet});
                !fresh) {
                return Where{f.path, id}.invalid(std::format("the id is also defined in {}", it->second.path),
                                                 "one file per id; to change another file's, use \"extends\"");
            }
        }
    }

    // Resolve: the project's definition wins; "extends" merges a document onto its base (RFC 7386 merge patch:
    // objects merge, arrays and values replace). Extending your own id patches the built-in of that id.
    std::map<std::string, json, std::less<>> resolved;
    std::map<std::string, std::string, std::less<>> source;
    std::map<std::string, bool, std::less<>> is_planet;
    std::set<std::string, std::less<>> visiting;
    std::function<Result<json>(const std::string&, int)> resolve = [&](const std::string& id,
                                                                       int below) -> Result<json> {
        // The topmost definition of `id` strictly below layer `below`.
        for (int layer = below - 1; layer >= 0; --layer) {
            const auto& docs = layers.at(static_cast<std::size_t>(layer));
            const auto it = docs.find(id);
            if (it == docs.end()) {
                continue;
            }
            const Doc& d = it->second;
            if (!d.value.contains("extends")) {
                return d.value;
            }
            const std::string base_id = d.value["extends"].is_string() ? d.value["extends"].get<std::string>() : "";
            const std::string key = std::format("{}@{}", id, layer);
            if (base_id.empty() || visiting.contains(key)) {
                return Where{d.path, id}.invalid(
                    base_id.empty() ? "'extends' must name a biome or planet type id" : "'extends' goes in a circle",
                    "extends names the id whose definition this file patches");
            }
            visiting.insert(key);
            auto base = resolve(base_id, base_id == id ? layer : 2);
            visiting.erase(key);
            if (!base) {
                return std::unexpected(base.error());
            }
            if (base->contains("veach_planet") != d.planet) {
                return Where{d.path, id}.invalid(
                    std::format("a {} cannot extend the {} '{}'", kind_word(d.planet), kind_word(!d.planet), base_id));
            }
            json merged = *base;
            json patch = d.value;
            patch.erase("extends");
            merged.merge_patch(patch);
            merged["id"] = id;
            return merged;
        }
        std::vector<std::string> ids;
        for (const auto& docs : layers) {
            for (const auto& [known, doc] : docs) {
                ids.push_back(known);
            }
        }
        return make_error(ErrorCode::biome_unknown,
                          std::format("'extends' names '{}', which no file defines{}", id, detail::suggestion(id, ids)),
                          "extend a built-in id (space:grassland...) or one of your project's");
    };
    for (int layer = 1; layer >= 0; --layer) {
        for (const auto& [id, doc] : layers.at(static_cast<std::size_t>(layer))) {
            if (resolved.contains(id)) {
                continue;
            }
            auto r = resolve(id, layer + 1);
            if (!r) {
                return std::unexpected(r.error());
            }
            resolved[id] = std::move(*r);
            source[id] = doc.path;
            is_planet[id] = doc.planet;
        }
    }

    BiomeCatalog catalog;
    for (const auto& [id, doc] : resolved) {
        const Where at{source[id], id};
        const std::uint64_t content = hash_id(doc.dump());
        if (is_planet[id]) {
            auto t = planet_of(at, doc);
            if (!t) {
                return std::unexpected(t.error());
            }
            t->source = source[id];
            t->content_hash = content;
            catalog.types_[id] = std::move(*t);
        } else {
            auto b = biome_of(at, doc);
            if (!b) {
                return std::unexpected(b.error());
            }
            b->source = source[id];
            b->content_hash = content;
            if (!b->hook.empty()) {
                Result<std::string> text = make_error(ErrorCode::biome_invalid, "no hook reader");
                if (source[id].starts_with("builtin:")) {
                    const auto it = builtin_hooks.find("builtin:" + b->hook);
                    if (it != builtin_hooks.end()) {
                        text = it->second;
                    }
                } else if (hooks) {
                    text = hooks(source[id], b->hook);
                }
                if (!text) {
                    return at.invalid(std::format("cannot read its hook '{}': {}", b->hook, text.error().message),
                                      "the hook path is relative to the biome's file");
                }
                b->content_hash = veach::hash(content, hash_id(*text));
                catalog.hooks_[id] = std::move(*text);
            }
            catalog.biomes_[id] = std::move(*b);
        }
    }
    // Cross references: every planet type's biomes exist.
    for (const auto& [id, t] : catalog.types_) {
        for (const std::string& b : t.biomes) {
            if (catalog.biomes_.contains(b)) {
                continue;
            }
            std::vector<std::string> ids;
            for (const auto& [known, spec] : catalog.biomes_) {
                ids.push_back(known);
            }
            return make_error(ErrorCode::biome_unknown,
                              std::format("{} ({}): no biome '{}'{}", t.source, id, b, detail::suggestion(b, ids)),
                              "list biome ids that a built-in or a file in the project's biomes/ defines");
        }
    }
    return catalog;
}

}  // namespace veach::space
