// veach: canonical
// Ship records, styles, types, the ship generator space:ship@1, the rules (tiers, uniques, sets, effects) and
// validation (veach/space/ships.hpp, ADR 0134). Data comes from space/ships/*.json, compiled in.

#include <veach/space/ships.hpp>

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>
#include <veach/core/suggest.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace veach::space {

namespace detail {
std::string_view builtin_ship_file(std::string_view name);
}  // namespace detail

namespace {

using parts::dvec3;

const nlohmann::json& data(std::string_view name) {
    static const std::map<std::string, nlohmann::json, std::less<>> files = [] {
        std::map<std::string, nlohmann::json, std::less<>> out;
        for (const char* n : {"styles.json", "types.json", "rules.json"}) {
            out[n] = nlohmann::json::parse(detail::builtin_ship_file(n));
        }
        return out;
    }();
    return files.find(name)->second;
}

std::unexpected<Error> bad_record(std::string message, std::string hint) {
    return make_error(ErrorCode::ship_invalid_record, std::move(message), std::move(hint));
}

std::string list_of(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& n : names) {
        out += (out.empty() ? "" : ", ") + n;
    }
    return out;
}

std::optional<std::uint64_t> seed_of(const nlohmann::json& j) {
    if (j.is_null()) {
        return 0;
    }
    if (j.is_number_unsigned()) {
        return j.get<std::uint64_t>();
    }
    if (j.is_number_integer() && j.get<std::int64_t>() >= 0) {
        return static_cast<std::uint64_t>(j.get<std::int64_t>());
    }
    if (!j.is_string() || j.get<std::string>().empty() || j.get<std::string>().size() > 20) {
        return std::nullopt;
    }
    std::uint64_t v = 0;
    for (const char c : j.get<std::string>()) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        v = v * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return v;
}

std::array<double, 2> pair_of(const nlohmann::json& j, const char* key, std::array<double, 2> fallback) {
    if (!j.contains(key)) {
        return fallback;
    }
    return {j[key][0].get<double>(), j[key][1].get<double>()};
}

dvec3 color_of(const nlohmann::json& j) {
    return {j[0].get<double>(), j[1].get<double>(), j[2].get<double>()};
}

/// Counter-based draws (ADR 0043: one stream per purpose).
struct Draws {
    std::uint64_t seed;
    std::uint64_t domain;
    std::uint64_t n = 0;
    double unit() { return unit_double(hash(seed, domain, n++)); }
    double in(const std::array<double, 2>& r) { return r[0] + (r[1] - r[0]) * unit(); }
    std::size_t index(std::size_t count) {
        return static_cast<std::size_t>(range(hash(seed, domain, n++), 0, static_cast<std::int64_t>(count) - 1));
    }
    std::uint32_t whole(const std::array<std::uint32_t, 2>& r) {
        return static_cast<std::uint32_t>(range(hash(seed, domain, n++), r[0], r[1]));
    }
};

Effect effect_of(const nlohmann::json& j) {
    Effect e;
    e.stat = j.value("stat", "");
    e.mul = j.value("mul", 1.0);
    e.add = j.value("add", 0.0);
    e.hook = j.value("hook", "");
    e.args = j.value("args", nlohmann::json::object());
    return e;
}

bool valid_tier(std::string_view t) {
    return t == "C" || t == "B" || t == "A" || t == "S" || t == "U";
}

}  // namespace

// ---- Records ----------------------------------------------------------------------------------------------------

namespace {

Result<ShipPart> parse_part(const nlohmann::json& j, std::string_view where, bool hull) {
    if (!j.is_object()) {
        return bad_record(
            std::format("{} is {}, not an object", where, j.type_name()),
            R"(Write a part: {"generator": "space:wing.swept@1", "seed": "4", "params": {}, "tier": "C"}.)");
    }
    ShipPart p;
    if (!hull) {
        if (!j.contains("slot") || !j["slot"].is_string()) {
            return bad_record(std::format("{} names no slot", where),
                              R"(Every slot entry names its socket: "slot": "wing.l".)");
        }
        p.slot = j["slot"].get<std::string>();
        if (j.contains("mirror")) {
            if (!j["mirror"].is_string()) {
                return bad_record(std::format("{}: mirror is not a slot name", where), R"(Write "mirror": "wing.l".)");
            }
            p.mirror = j["mirror"].get<std::string>();
            return p;
        }
    }
    p.unique = j.value("unique", "");
    const ShipRules& rules = ship_rules();
    const UniquePart* unique = nullptr;
    if (!p.unique.empty()) {
        const auto it = rules.uniques.find(p.unique);
        if (it == rules.uniques.end()) {
            std::vector<std::string> ids;
            for (const auto& [id, u] : rules.uniques) {
                ids.push_back(id);
            }
            return bad_record(std::format("{}: no unique part '{}'", where, p.unique), did_you_mean(p.unique, ids));
        }
        unique = &it->second;
    }
    if (j.contains("generator")) {
        if (!j["generator"].is_string()) {
            return bad_record(std::format("{}: generator is not a string", where),
                              R"(Write "generator": "space:wing.swept@1".)");
        }
        p.generator = j["generator"].get<std::string>();
    } else if (unique != nullptr) {
        p.generator = unique->generator;
    } else {
        return bad_record(std::format("{} names no generator", where),
                          R"(Add "generator": "<namespace>:<name>@<version>".)");
    }
    if (j.contains("seed")) {
        const auto seed = seed_of(j["seed"]);
        if (!seed) {
            return bad_record(std::format("{}: seed {} is not a decimal number", where, j["seed"].dump()),
                              R"(Write the seed in decimal digits: "42".)");
        }
        p.seed = *seed;
    } else if (unique != nullptr) {
        p.seed = unique->seed;
    }
    p.params = j.value("params", unique != nullptr ? unique->params : nlohmann::json::object());
    if (!p.params.is_object()) {
        return bad_record(std::format("{}: params is not an object", where),
                          R"(Write params as an object: {"span_m": 6}.)");
    }
    p.tier = j.value("tier", unique != nullptr ? std::string("U") : std::string("C"));
    if (!valid_tier(p.tier)) {
        return bad_record(std::format("{}: tier '{}' is not C, B, A, S or U", where, p.tier),
                          "Tiers are C, B, A and S; U marks a unique part (with \"unique\": its id).");
    }
    if ((p.tier == "U") != (unique != nullptr)) {
        return bad_record(std::format("{}: tier U goes with a unique part and only with one", where),
                          unique == nullptr
                              ? "Name the unique part (\"unique\": \"space:unique.ember_drive\") or pick C, B, A or S."
                              : "A unique part's tier is U.");
    }
    if (unique != nullptr && (p.generator != unique->generator || p.seed != unique->seed)) {
        return bad_record(std::format("{}: unique part '{}' is {} seed {}, not {} seed {}", where, p.unique,
                                      unique->generator, unique->seed, p.generator, p.seed),
                          "A unique part's generator, seed and parameters are fixed: leave them out or copy them.");
    }
    p.set = j.value("set", "");
    if (!p.set.empty()) {
        const auto it = rules.sets.find(p.set);
        if (it == rules.sets.end()) {
            std::vector<std::string> ids;
            for (const auto& [id, s] : rules.sets) {
                ids.push_back(id);
            }
            return bad_record(std::format("{}: no set '{}'", where, p.set), did_you_mean(p.set, ids));
        }
        if (std::ranges::find(it->second.generators, p.generator) == it->second.generators.end()) {
            return bad_record(std::format("{}: {} is not part of set '{}'", where, p.generator, p.set),
                              std::format("The set's parts are {}.", list_of(it->second.generators)));
        }
    }
    return p;
}

nlohmann::json part_json(const ShipPart& p, bool hull) {
    nlohmann::json j = nlohmann::json::object();
    if (!hull) {
        j["slot"] = p.slot;
    }
    if (!p.mirror.empty()) {
        j["mirror"] = p.mirror;
        return j;
    }
    j["generator"] = p.generator;
    j["seed"] = std::to_string(p.seed);
    j["params"] = p.params;
    j["tier"] = p.tier;
    if (!p.unique.empty()) {
        j["unique"] = p.unique;
    }
    if (!p.set.empty()) {
        j["set"] = p.set;
    }
    return j;
}

}  // namespace

Result<ShipRecord> parse_ship_record(const nlohmann::json& j) {
    if (!j.is_object()) {
        return bad_record(
            std::format("a ship record is {}, not an object", j.type_name()),
            R"(Write {"format": 1, "type": "space:fighter", "style": {...}, "hull": {...}, "slots": [...]}.)");
    }
    ShipRecord r;
    r.format = j.value("format", 0u);
    if (r.format != ship_record_format) {
        return bad_record(
            std::format("record format {} is not {}", j.value("format", nlohmann::json()).dump(), ship_record_format),
            std::format("Set \"format\": {}.", ship_record_format));
    }
    r.type = j.value("type", "");
    if (auto t = ship_type(r.type); !t) {
        return std::unexpected(t.error());
    }
    const nlohmann::json style = j.value("style", nlohmann::json::object());
    r.style = style.value("family", "");
    const auto families = style_families();
    if (std::ranges::find(families, r.style) == families.end()) {
        return bad_record(std::format("no style family '{}'", r.style), did_you_mean(r.style, families));
    }
    const auto style_seed = seed_of(style.value("seed", nlohmann::json()));
    if (!style_seed) {
        return bad_record("style.seed is not a decimal number", R"(Write the seed in decimal digits: "77".)");
    }
    r.style_seed = *style_seed;
    r.paint = style.value("paint", nlohmann::json::object());
    if (auto p = parts::read_paint(r.paint); !p) {
        return std::unexpected(p.error());
    }
    if (!j.contains("hull")) {
        return bad_record("the record has no hull", R"(Add "hull": {"generator": "space:hull.dart@1", "seed": "1"}.)");
    }
    auto hull = parse_part(j["hull"], "hull", true);
    if (!hull) {
        return std::unexpected(hull.error());
    }
    r.hull = std::move(*hull);
    const nlohmann::json slots = j.value("slots", nlohmann::json::array());
    if (!slots.is_array()) {
        return bad_record("slots is not an array", R"(Write "slots": [{"slot": "cockpit", ...}].)");
    }
    for (std::size_t i = 0; i < slots.size(); ++i) {
        auto p = parse_part(slots[i], std::format("slots[{}]", i), false);
        if (!p) {
            return std::unexpected(p.error());
        }
        r.slots.push_back(std::move(*p));
    }
    r.requires_ = j.value("requires", r.requires_);
    return r;
}

nlohmann::json ship_record_json(const ShipRecord& r) {
    nlohmann::json slots = nlohmann::json::array();
    for (const ShipPart& p : r.slots) {
        slots.push_back(part_json(p, false));
    }
    return {{"format", r.format},
            {"type", r.type},
            {"style", {{"family", r.style}, {"seed", std::to_string(r.style_seed)}, {"paint", r.paint}}},
            {"hull", part_json(r.hull, true)},
            {"slots", slots},
            {"requires", r.requires_}};
}

std::uint64_t ship_record_hash(const ShipRecord& record) {
    return hash_id(ship_record_json(record).dump());
}

// ---- Styles -----------------------------------------------------------------------------------------------------

std::vector<std::string> style_families() {
    std::vector<std::string> out;
    for (const auto& [id, v] : data("styles.json").items()) {
        if (id != "$comment") {
            out.push_back(id);
        }
    }
    return out;
}

Result<Style> resolve_style(std::string_view family, std::uint64_t seed) {
    const nlohmann::json& all = data("styles.json");
    const auto it = all.find(std::string(family));
    if (it == all.end() || family == "$comment") {
        return bad_record(std::format("no style family '{}'", family), did_you_mean(family, style_families()));
    }
    const nlohmann::json& sj = (*it)["shape"];
    const nlohmann::json& pj = (*it)["paint"];
    Style s;
    s.family = std::string(family);
    s.seed = seed;
    Draws d{seed, hash_id(family)};
    ShapeLanguage& sh = s.shape;
    sh.exponent = d.in(pair_of(sj, "exponent", {2.5, 2.5}));
    sh.chamfer = d.in(pair_of(sj, "chamfer", {0.0, 0.0}));
    sh.top_scale = d.in(pair_of(sj, "top_scale", {0.8, 0.8}));
    sh.wing_exponent = d.in(pair_of(sj, "wing_exponent", {1.4, 1.4}));
    sh.wing_chamfer = d.in(pair_of(sj, "wing_chamfer", {0.0, 0.0}));
    sh.wing_thickness = d.in(pair_of(sj, "wing_thickness", {0.06, 0.06}));
    sh.sweep_deg = pair_of(sj, "sweep_deg", sh.sweep_deg);
    sh.taper = pair_of(sj, "taper", sh.taper);
    sh.greebles = d.in(pair_of(sj, "greebles", {0.2, 0.2}));
    const auto choose = [&](const char* key, std::string fallback) {
        if (!sj.contains(key)) {
            return fallback;
        }
        return sj[key][d.index(sj[key].size())].get<std::string>();
    };
    sh.nozzle = choose("nozzle", "bell");
    sh.canopy = choose("canopy", "bubble");
    sh.tips = choose("tips", "raked");
    sh.chines = sj.value("chines", true);
    sh.hulls = sj.value("hulls", std::vector<std::string>{});
    parts::Paint& p = s.paint;
    p.base = color_of(pj["base"][d.index(pj["base"].size())]);
    // The secondary contrasts with the base: skip a pick within 0.25 of its lightness.
    const auto lightness = [](const dvec3& c) {
        return 0.2126 * c.x + 0.7152 * c.y + 0.0722 * c.z;
    };
    const std::size_t secondaries = pj["secondary"].size();
    std::size_t k = d.index(secondaries);
    for (std::size_t tries = 0; tries < secondaries; ++tries) {
        if (std::abs(lightness(color_of(pj["secondary"][k])) - lightness(p.base)) > 0.12) {
            break;
        }
        k = (k + 1) % secondaries;
    }
    p.secondary = color_of(pj["secondary"][k]);
    p.accent = color_of(pj["accent"][d.index(pj["accent"].size())]);
    p.emissive = color_of(pj["emissive"][d.index(pj["emissive"].size())]);
    p.wear = d.in(pair_of(pj, "wear", {0.3, 0.3}));
    p.dirt = d.in(pair_of(pj, "dirt", {0.25, 0.25}));
    p.panel_m = d.in(pair_of(pj, "panel_m", {1.2, 1.2}));
    p.metallic = pj.value("metallic", 0.15);
    p.roughness = pj.value("roughness", 0.45);
    p.pattern = pj["pattern"][d.index(pj["pattern"].size())].get<double>();
    // The livery (visual only, drawn after everything above so shapes and earlier picks never move).
    if (pj.contains("glass")) {
        p.glass = color_of(pj["glass"][d.index(pj["glass"].size())]);
    }
    p.decals = std::floor(d.in(pair_of(pj, "decals", {1.0, 1.0})) + 0.5);
    p.stripes = std::floor(d.in(pair_of(pj, "stripes", {1.0, 1.0})) + 0.5);
    p.livery = std::floor(d.in({0.0, 15.99}));
    return s;
}

// ---- Types ------------------------------------------------------------------------------------------------------

std::vector<std::string> ship_types() {
    std::vector<std::string> out;
    for (const auto& [id, v] : data("types.json").items()) {
        if (id != "$comment") {
            out.push_back(id);
        }
    }
    return out;
}

Result<ShipType> ship_type(std::string_view id) {
    const nlohmann::json& all = data("types.json");
    const auto it = all.find(std::string(id));
    if (it == all.end() || id == "$comment") {
        return bad_record(std::format("no ship type '{}'", id), did_you_mean(id, ship_types()));
    }
    const nlohmann::json& j = *it;
    ShipType t;
    t.id = std::string(id);
    t.name = j.value("name", t.id);
    t.hulls = j.value("hulls", std::vector<std::string>{});
    t.length_m = pair_of(j, "length_m", t.length_m);
    t.width = pair_of(j, "width", t.width);
    t.height = pair_of(j, "height", t.height);
    if (j.contains("engines")) {
        t.engines = {j["engines"][0].get<std::uint32_t>(), j["engines"][1].get<std::uint32_t>()};
    }
    if (j.contains("pods")) {
        t.pods = {j["pods"][0].get<std::uint32_t>(), j["pods"][1].get<std::uint32_t>()};
    }
    t.engine_radius = pair_of(j, "engine_radius", t.engine_radius);
    t.wing_span = pair_of(j, "wing_span", t.wing_span);
    t.wing_chord = pair_of(j, "wing_chord", t.wing_chord);
    t.cockpit_length = pair_of(j, "cockpit_length", t.cockpit_length);
    t.fins = j.value("fins", t.fins);
    t.hover_min = j.value("hover_min", t.hover_min);
    t.lift = pair_of(j, "lift", t.lift);
    t.rcs = pair_of(j, "rcs", t.rcs);
    t.wings = j.value("wings", t.wings);
    if (j.contains("blade_pairs")) {
        t.blade_pairs = {j["blade_pairs"][0].get<std::uint32_t>(), j["blade_pairs"][1].get<std::uint32_t>()};
    }
    t.blade_length = pair_of(j, "blade_length", t.blade_length);
    t.set = j.value("set", t.set);
    return t;
}

// ---- Rules ------------------------------------------------------------------------------------------------------

const ShipRules& ship_rules() {
    static const ShipRules rules = [] {
        const nlohmann::json& j = data("rules.json");
        ShipRules r;
        for (const auto& [tier, v] : j["tiers"].items()) {
            r.tier_thrust[tier] = v.value("thrust", 1.0);
            r.tier_mass[tier] = v.value("mass", 1.0);
        }
        r.thrust_per_m2 = j.value("thrust_per_m2", r.thrust_per_m2);
        const nlohmann::json flight = j.value("flight", nlohmann::json::object());
        r.boost = flight.value("boost", r.boost);
        r.turn_k = flight.value("turn_k", r.turn_k);
        r.turn_min = flight.value("turn_min", r.turn_min);
        r.turn_max = flight.value("turn_max", r.turn_max);
        r.drag_coefficient = flight.value("drag_coefficient", r.drag_coefficient);
        r.reference_gravity = flight.value("reference_gravity", r.reference_gravity);
        for (const auto& [id, v] : j["uniques"].items()) {
            UniquePart u;
            u.id = id;
            u.name = v.value("name", id);
            u.generator = v["generator"].get<std::string>();
            u.seed = seed_of(v["seed"]).value_or(0);
            u.params = v.value("params", nlohmann::json::object());
            for (const nlohmann::json& e : v.value("effects", nlohmann::json::array())) {
                u.effects.push_back(effect_of(e));
            }
            r.uniques[id] = std::move(u);
        }
        for (const auto& [id, v] : j["sets"].items()) {
            PartSet s;
            s.id = id;
            s.name = v.value("name", id);
            s.generators = v.value("generators", std::vector<std::string>{});
            for (const nlohmann::json& b : v.value("bonuses", nlohmann::json::array())) {
                PartSet::Bonus bonus;
                bonus.count = b.value("count", 2u);
                for (const nlohmann::json& e : b.value("effects", nlohmann::json::array())) {
                    bonus.effects.push_back(effect_of(e));
                }
                s.bonuses.push_back(std::move(bonus));
            }
            r.sets[id] = std::move(s);
        }
        return r;
    }();
    return rules;
}

FlightStrength flight_strength(const ShipStatSheet& stats) {
    const ShipRules& r = ship_rules();
    FlightStrength f;
    f.axis_acceleration = stats.axis_acceleration;
    const auto axis = [&](ShipAxis a) {
        return stats.axis_acceleration[static_cast<std::size_t>(a)];
    };
    f.max_acceleration =
        std::min({axis(ShipAxis::right), axis(ShipAxis::left), axis(ShipAxis::up), axis(ShipAxis::down)});
    f.boost_acceleration = f.max_acceleration * r.boost;
    f.orbit_thrust = stats.rcs_forward_acceleration;
    // Turns: the maneuvering thrusters' torque about the center of mass over the inertia (rad/s²), as a rate.
    const auto rate = [&](double alpha) {
        return std::clamp(r.turn_k * std::sqrt(std::max(alpha, 0.0)), r.turn_min, r.turn_max);
    };
    f.pitch_rate = rate(stats.angular_acceleration[0]);
    f.yaw_rate = rate(stats.angular_acceleration[1]);
    f.drag_area = r.drag_coefficient * stats.frontal_area_m2;
    return f;
}

std::map<std::string, EffectHook, std::less<>>& effect_hooks() {
    static std::map<std::string, EffectHook, std::less<>> hooks{
        {"trail", [](ShipStatSheet& stats,
                     const nlohmann::json& args) { stats.hooks.push_back({{"hook", "trail"}, {"args", args}}); }},
    };
    return hooks;
}

// ---- The ship generator -----------------------------------------------------------------------------------------

namespace {

const char* pick_tier(Draws& d) {
    const double u = d.unit();
    return u < 0.45 ? "C" : u < 0.75 ? "B" : u < 0.92 ? "A" : "S";
}

struct Candidate {
    ShipRecord record;
    double score = 0.0;
    double lift = 2.5;  ///< the lift jets' thrust to weight the thruster pods are sized for
    double rcs = 0.5;   ///< each maneuvering nozzle's area over a pod's lift area
};

/// How far a ratio strays past the comfortable middle of its range (0 inside the middle 60 %).
double stray(double x, const std::array<double, 2>& r) {
    const double mid = 0.5 * (r[0] + r[1]);
    const double half = std::max(0.5 * (r[1] - r[0]), 1e-9);
    return std::max(0.0, std::abs(x - mid) / half - 0.6);
}

Candidate make_candidate(const ShipType& t, const Style& base_style, std::uint64_t seed, std::uint32_t index) {
    Draws d{hash(seed, index), hash_id("space:ship@1")};
    // The style's seed mixed with the type, so ships of one seed and different types don't share a paint.
    const Style style =
        resolve_style(base_style.family, hash(base_style.seed, hash_id(t.id)) % 100000ULL).value_or(base_style);
    const ShapeLanguage& sh = style.shape;
    Candidate c;
    ShipRecord& r = c.record;
    r.type = t.id;
    r.style = style.family;
    r.style_seed = style.seed;
    const auto part_seed = [&](std::string_view slot) {
        return hash(seed, index, hash_id(slot)) % 1000000007ULL;
    };
    const auto shape = [&](nlohmann::json& p, double exponent, double chamfer, double top) {
        p["exponent"] = exponent;
        p["chamfer"] = chamfer;
        p["top_scale"] = top;
        p["greebles"] = sh.greebles;
    };
    // The hull family: the type's, narrowed to the style's (a sleek hauler is a lifting body, never a box).
    std::vector<std::string> hulls;
    for (const std::string& h : t.hulls) {
        if (sh.hulls.empty() || std::ranges::find(sh.hulls, h) != sh.hulls.end()) {
            hulls.push_back(h);
        }
    }
    if (hulls.empty()) {
        hulls = t.hulls;
    }
    const std::string hull_gen = hulls[d.index(hulls.size())];
    const bool brick = hull_gen == "space:hull.brick@1";
    const bool wedge = hull_gen == "space:hull.wedge@1";
    const bool industrial = sh.chamfer > 0.1;
    const double L = d.in(t.length_m);
    // A lifting body is wider in plan (its nose is narrow) and lower in body (its cabin rides on top).
    const double W = L * d.in(t.width) * (wedge ? (t.pods[1] >= 2 ? 1.6 : 1.45) : 1.0);
    const double H = L * d.in(t.height) * (wedge ? 0.62 : 1.0);
    const std::uint32_t engines =
        brick   ? (t.engines[1] >= 4 && d.unit() < 0.5 ? 4u
                   : d.unit() < 0.4                    ? 3u
                                                       : 2u)
        : wedge ? static_cast<std::uint32_t>(range(hash(seed, index, 77u), 2, t.engines[1] >= 4 ? 4 : 3))
                : d.whole(t.engines);
    const double er = H * d.in(t.engine_radius) *
                      (engines >= 3   ? 0.72
                       : engines == 2 ? 0.8
                                      : 1.0) *
                      (wedge ? 1.1 : 1.0);
    const double cockpit_m = L * d.in(t.cockpit_length);
    const double span = L * d.in(t.wing_span);
    const double chord = L * d.in(t.wing_chord);
    const bool wings = span > 0.3;
    const std::uint32_t hull_size = static_cast<std::uint32_t>(std::clamp(std::floor(L / 4.0) + 2.0, 1.0, 8.0));
    const std::uint32_t engine_size = static_cast<std::uint32_t>(std::clamp(std::floor(er * 4.0) + 1.0, 1.0, 8.0));
    const std::uint32_t wing_size = static_cast<std::uint32_t>(std::clamp(std::floor(span / 2.5) + 2.0, 1.0, 8.0));
    const std::uint32_t cockpit_size =
        static_cast<std::uint32_t>(std::clamp(std::floor(cockpit_m / 2.0) + 1.0, 1.0, 8.0));
    const std::uint32_t fin_size = 2;
    std::string fins = t.fins;
    if (fins == "tail" && !brick && d.unit() < 0.45) {
        fins = "twin";
    }
    if (fins == "tail" && brick) {
        fins = d.unit() < 0.6 ? "twin" : "tail";
    }
    // The hull.
    nlohmann::json hp = nlohmann::json::object();
    hp["size"] = hull_size;
    hp["length_m"] = L;
    hp["width_m"] = W;
    hp["height_m"] = H;
    hp["engines"] = engines;
    hp["engine_radius_m"] = er;
    hp["engine_size"] = engine_size;
    hp["cockpit_m"] = cockpit_m;
    hp["cockpit_size"] = cockpit_size;
    hp["wing_size"] = wing_size;
    hp["fins"] = fins == "tips" ? std::string("none") : fins;
    hp["fin_size"] = fin_size;
    shape(hp, sh.exponent, sh.chamfer, sh.top_scale);
    const bool hauler = t.pods[1] >= 2;
    const bool explorer = t.id == "space:explorer";
    if (brick) {
        hp["cab"] = d.in({0.2, 0.3});
        hp["slope"] = d.in({0.35, 0.75});
        hp["pods"] = d.whole(t.pods);
        hp["ribs"] = static_cast<std::uint32_t>(std::floor(sh.greebles * 4.0 + 0.5));
        hp["cab_scale"] = d.unit() < 0.5 ? d.in({1.08, 1.2}) : d.in({0.9, 1.0});
        hp["bridge"] = d.unit() < 0.55 ? d.in({0.5, 1.0}) : 0.0;
        hp["radiators"] = d.unit() < 0.5 ? d.whole({1, 3}) : 0u;
    } else if (wedge) {
        hp["nose_width"] = d.in(hauler ? std::array<double, 2>{0.3, 0.5} : std::array<double, 2>{0.14, 0.32});
        hp["flare"] = d.in({0.45, 0.85});
        hp["deck"] = d.in(hauler ? std::array<double, 2>{0.45, 0.75} : std::array<double, 2>{0.5, 0.8});
        hp["deck_width"] = d.in({0.32, 0.5});
        hp["deck_length"] = d.in(hauler ? std::array<double, 2>{0.22, 0.34} : std::array<double, 2>{0.45, 0.68});
        const double u = d.unit();
        // Sleek haulers carry their containers on the back behind the bridge (never a row along the flanks, which
        // reads as a train); industrial ones either way.
        hp["cargo"] = !hauler                     ? std::string("none")
                      : (!industrial || u < 0.55) ? std::string("top")
                                                  : std::string("side");
        hp["pods"] = hauler ? d.whole(t.pods) : 0u;
        hp["intakes"] = d.unit() < 0.5;
        hp["keel"] = d.unit() < 0.35 ? d.in({0.4, 0.9}) : 0.0;
    } else {
        hp["nose"] = d.in(explorer ? std::array<double, 2>{0.26, 0.36} : std::array<double, 2>{0.32, 0.45});
        hp["tail"] = d.in({0.6, 0.8});
        hp["droop"] = d.in({0.05, 0.2});
        hp["wing_z"] = d.in({0.52, 0.64});
        hp["wing_y"] = d.in({-0.45, -0.1});
        hp["cockpit_z"] = d.in({0.1, 0.17});
        hp["spine"] = d.in({0.2, 0.7});
        hp["chines"] = sh.chines;
        // Structure within the style: the nose, intakes, a keel, a stepped deck, engines on outboard nacelles.
        const double u = d.unit();
        hp["nose_shape"] = explorer     ? (u < 0.5 ? std::string("blunt") : std::string("point"))
                           : industrial ? (u < 0.55 ? std::string("chisel") : std::string("point"))
                                        : (u < 0.3 ? std::string("chisel") : std::string("point"));
        hp["intakes"] = d.unit() < (explorer ? 0.3 : 0.6);
        hp["keel"] = d.unit() < 0.4 ? d.in({0.4, 1.0}) : 0.0;
        hp["deck"] = d.unit() < (explorer ? 0.55 : 0.2) ? d.in({0.5, 1.0}) : 0.0;
        hp["nacelles"] = engines >= 2 && d.unit() < (explorer ? 0.6 : 0.3);
    }
    r.hull = ShipPart{.generator = hull_gen, .seed = part_seed("hull"), .params = hp, .tier = pick_tier(d)};
    // The cockpit.
    nlohmann::json cp = nlohmann::json::object();
    cp["size"] = cockpit_size;
    cp["length_m"] = cockpit_m;
    cp["width_m"] = wedge ? std::min(W * hp["deck_width"].get<double>() * 0.85, 3.0 + W * 0.15)
                          : std::min(W * (brick ? 0.6 : 0.5), 3.0 + W * 0.2);
    cp["height_m"] = H * (brick ? 0.34 : wedge ? 0.5 : 0.44);
    cp["canopy"] = sh.canopy;
    cp["glass"] = d.in({0.6, 0.78});
    cp["droop"] = brick ? 0.35 : d.in({0.4, 0.7});
    shape(cp, sh.exponent, sh.chamfer, sh.top_scale);
    r.slots.push_back(ShipPart{.slot = "cockpit",
                               .generator = "space:cockpit.canopy@1",
                               .seed = part_seed("cockpit"),
                               .params = cp,
                               .tier = pick_tier(d)});
    // Wings, with fins at their tips.
    if (wings) {
        nlohmann::json wp = nlohmann::json::object();
        wp["size"] = wing_size;
        wp["span_m"] = span;
        wp["root_chord_m"] = chord;
        wp["taper"] = d.in(sh.taper);
        wp["sweep_deg"] = d.in(sh.sweep_deg);
        wp["dihedral_deg"] = d.in({-4.0, 6.0});
        wp["thickness"] = sh.wing_thickness * d.in({0.9, 1.15});
        wp["root_depth_m"] = std::min(0.4 * W, 1.0);
        wp["tips"] = sh.tips;
        wp["accent"] = d.in({0.1, 0.2});
        wp["tip_size"] = fin_size;
        shape(wp, sh.wing_exponent, sh.wing_chamfer, 1.0);
        r.slots.push_back(ShipPart{.slot = "wing.l",
                                   .generator = "space:wing.swept@1",
                                   .seed = part_seed("wing.l"),
                                   .params = wp,
                                   .tier = pick_tier(d)});
        r.slots.push_back(ShipPart{.slot = "wing.r", .mirror = "wing.l"});
        if (fins == "tips") {
            nlohmann::json fp = nlohmann::json::object();
            fp["size"] = fin_size;
            fp["span_m"] = H * d.in({0.5, 0.8});
            fp["root_chord_m"] = chord * (1.0 - wp["taper"].get<double>() * 0.2) * d.in({0.4, 0.6});
            fp["taper"] = d.in(sh.taper);
            fp["sweep_deg"] = d.in(sh.sweep_deg) + 5.0;
            fp["thickness"] = sh.wing_thickness;
            fp["root_depth_m"] = 0.05;
            fp["tips"] = sh.tips == "pod" ? std::string("cut") : sh.tips;
            fp["accent"] = 0.25;
            fp["tip_size"] = fin_size;
            shape(fp, sh.wing_exponent, sh.wing_chamfer, 1.0);
            r.slots.push_back(ShipPart{.slot = "wing.l/tip",
                                       .generator = "space:fin.blade@1",
                                       .seed = part_seed("wing.l/tip"),
                                       .params = fp,
                                       .tier = pick_tier(d)});
            r.slots.push_back(ShipPart{.slot = "wing.r/tip", .mirror = "wing.l/tip"});
        }
    }
    // Tail fins.
    if (fins == "tail" || fins == "twin") {
        nlohmann::json fp = nlohmann::json::object();
        fp["size"] = fin_size;
        fp["span_m"] = H * d.in(fins == "tail" ? std::array<double, 2>{0.7, 1.0} : std::array<double, 2>{0.5, 0.75});
        fp["root_chord_m"] = L * d.in({0.14, 0.2});
        fp["taper"] = d.in(sh.taper);
        fp["sweep_deg"] = d.in(sh.sweep_deg) + 8.0;
        fp["thickness"] = sh.wing_thickness;
        fp["root_depth_m"] = 0.12;
        fp["tips"] = sh.tips == "pod" ? std::string("cut") : sh.tips;
        fp["accent"] = 0.2;
        fp["tip_size"] = fin_size;
        shape(fp, sh.wing_exponent, sh.wing_chamfer, 1.0);
        if (fins == "tail") {
            r.slots.push_back(ShipPart{.slot = "fin",
                                       .generator = "space:fin.blade@1",
                                       .seed = part_seed("fin"),
                                       .params = fp,
                                       .tier = pick_tier(d)});
        } else {
            r.slots.push_back(ShipPart{.slot = "fin.l",
                                       .generator = "space:fin.blade@1",
                                       .seed = part_seed("fin.l"),
                                       .params = fp,
                                       .tier = pick_tier(d)});
            r.slots.push_back(ShipPart{.slot = "fin.r", .mirror = "fin.l"});
        }
    }
    // Engines.
    nlohmann::json ep = nlohmann::json::object();
    ep["size"] = engine_size;
    ep["length_m"] = std::max(er * d.in({3.2, 4.6}), 0.8);
    ep["radius_m"] = er * 0.82;
    ep["nacelle"] = d.in({0.45, 0.6});
    ep["bell"] = sh.nozzle == "bell" ? d.in({0.35, 0.8}) : d.in({0.1, 0.3});
    ep["nozzle"] = sh.nozzle;
    shape(ep, sh.exponent, sh.chamfer, 1.0);
    const std::string engine_tier = pick_tier(d);
    if (engines == 1 || engines == 3) {
        r.slots.push_back(ShipPart{.slot = "engine.main",
                                   .generator = "space:engine.nozzle@1",
                                   .seed = part_seed("engine"),
                                   .params = ep,
                                   .tier = engine_tier});
    }
    if (engines >= 2) {
        r.slots.push_back(ShipPart{.slot = "engine.l",
                                   .generator = "space:engine.nozzle@1",
                                   .seed = part_seed("engine"),
                                   .params = ep,
                                   .tier = engine_tier});
        r.slots.push_back(ShipPart{.slot = "engine.r", .mirror = "engine.l"});
        if (engines == 4) {
            r.slots.push_back(ShipPart{.slot = "engine.l2",
                                       .generator = "space:engine.nozzle@1",
                                       .seed = part_seed("engine"),
                                       .params = ep,
                                       .tier = engine_tier});
            r.slots.push_back(ShipPart{.slot = "engine.r2", .mirror = "engine.l2"});
        }
    }
    // Gear.
    nlohmann::json gp = nlohmann::json::object();
    const double gear_len = std::min(brick ? H * 0.22 : H * 0.42, L * 0.07);
    gp["length_m"] = gear_len;
    gp["width_m"] = std::clamp(L * 0.012, 0.08, 0.4);
    gp["foot"] = "pad";
    gp["foot_m"] = std::clamp(L * 0.025, 0.15, 0.9);
    shape(gp, std::max(sh.exponent, 3.0), std::max(sh.chamfer, 0.15), 1.0);
    const std::string gear_tier = pick_tier(d);
    if (brick) {
        gp["size"] = 2;
        r.slots.push_back(ShipPart{.slot = "gear.fl",
                                   .generator = "space:gear.strut@1",
                                   .seed = part_seed("gear"),
                                   .params = gp,
                                   .tier = gear_tier});
        r.slots.push_back(ShipPart{.slot = "gear.fr", .mirror = "gear.fl"});
        r.slots.push_back(ShipPart{.slot = "gear.bl",
                                   .generator = "space:gear.strut@1",
                                   .seed = part_seed("gear"),
                                   .params = gp,
                                   .tier = gear_tier});
        r.slots.push_back(ShipPart{.slot = "gear.br", .mirror = "gear.bl"});
    } else {
        gp["size"] = 1;
        r.slots.push_back(ShipPart{.slot = "gear.front",
                                   .generator = "space:gear.strut@1",
                                   .seed = part_seed("gear"),
                                   .params = gp,
                                   .tier = gear_tier});
        r.slots.push_back(ShipPart{.slot = "gear.l",
                                   .generator = "space:gear.strut@1",
                                   .seed = part_seed("gear"),
                                   .params = gp,
                                   .tier = gear_tier});
        r.slots.push_back(ShipPart{.slot = "gear.r", .mirror = "gear.l"});
    }
    // Maneuvering thruster pods, fore and aft: their lift jets are sized for the type's thrust to weight once the
    // ship's mass is known (size_lift), their other nozzles as a share of a pod's lift.
    const std::uint32_t thruster_size = brick ? 2u : 1u;
    r.hull.params["thruster_size"] = thruster_size;
    c.lift = d.in(t.lift);
    c.rcs = d.in(t.rcs);
    const double rcs_share = c.rcs;
    nlohmann::json tp = nlohmann::json::object();
    tp["size"] = thruster_size;
    tp["length_m"] = L * (brick ? 0.07 : 0.13);
    tp["height_m"] = H * (brick ? 0.22 : 0.34);
    tp["depth_m"] = std::max(H * (brick ? 0.12 : 0.16), 0.25);
    tp["lift_jets"] = brick || sh.nozzle == "block" ? 2 : 1;
    tp["lift_m2"] = 0.1;
    tp["rcs_m2"] = 0.1 * rcs_share;
    shape(tp, std::max(sh.exponent, 2.4), sh.chamfer, std::min(1.0, sh.top_scale + 0.2));
    const std::string thruster_tier = pick_tier(d);
    for (const char* side : {"fl", "bl"}) {
        r.slots.push_back(ShipPart{.slot = std::format("thruster.{}", side),
                                   .generator = "space:thruster.rcs@1",
                                   .seed = part_seed("thruster"),
                                   .params = tp,
                                   .tier = thruster_tier});
        r.slots.push_back(
            ShipPart{.slot = std::format("thruster.{}r", side[0]), .mirror = std::format("thruster.{}", side)});
    }
    if (wedge) {
        r.hull.params["thruster_size"] = 1u;
        for (ShipPart& p : r.slots) {
            if (p.generator == "space:thruster.rcs@1") {
                p.params["size"] = 1u;
            }
        }
    }
    // The score: proportions inside the type's comfortable middle, engines in proportion to the hull, wings in
    // proportion to the length, the cockpit narrower than the hull.
    double score = 0.0;
    score -= wedge ? 0.0 : stray(W / L, t.width) + stray(H / L, t.height);
    if (wings) {
        score -= stray(span / L, t.wing_span) + stray(chord / L, t.wing_chord);
        score -= std::max(0.0, chord / span - 1.1);  // stubby wide wings read as a mistake
    }
    score -= 2.0 * std::max(0.0, er / H - 0.36);
    score -= 2.0 * std::max(0.0, cp["width_m"].get<double>() / W - 0.62);
    c.score = score - 1e-6 * index;
    return c;
}

}  // namespace

namespace {

/// Sizes a candidate's thruster pods so its lift jets hold `c.lift` times its weight at the reference gravity (the
/// pods' own mass moves the target, so twice), and their maneuvering nozzles at `c.rcs` of a pod's lift.
void size_lift(Candidate& c, parts::PartCache& cache) {
    const double g = ship_rules().reference_gravity;
    for (int round = 0; round < 2; ++round) {
        const ShipCheck check = check_ship(c.record, ship_part_generators(), cache);
        const double up = check.stats.axis_thrust_n[static_cast<std::size_t>(ShipAxis::up)];
        if (!check.assembled || up <= 0.0 || check.stats.mass_kg <= 0.0) {
            return;
        }
        for (ShipPart& p : c.record.slots) {
            if (p.generator != "space:thruster.rcs@1" || !p.mirror.empty()) {
                continue;
            }
            nlohmann::json& q = p.params;
            const double lift = q["lift_m2"].get<double>() * c.lift * check.stats.mass_kg * g / up;
            const double jets = q["lift_jets"].get<double>();
            const double r = std::sqrt(lift / (3.14159265358979323846 * jets));
            const double rcs = c.rcs * lift;
            const double rcs_r = std::sqrt(rcs / 3.14159265358979323846);
            q["lift_m2"] = lift;
            q["rcs_m2"] = rcs;
            q["length_m"] = std::max({q["length_m"].get<double>(), (jets > 1.0 ? 5.0 : 2.6) * r, 2.7 * rcs_r});
            q["depth_m"] = std::max({q["depth_m"].get<double>(), 2.7 * r, 2.7 * rcs_r});
            q["height_m"] = std::max(q["height_m"].get<double>(), 2.8 * rcs_r);
        }
    }
}

/// An ornithopter's wings (VCH-211): a dragonfly hub high on each flank with `pairs` jointed blades, the record's
/// parts tagged with the type's set. Draws its own stream, after the candidate's.
void add_dragonfly(Candidate& c, const ShipType& t, std::uint64_t seed, std::uint32_t index) {
    if (t.wings != "space:wing.dragonfly@1") {
        return;
    }
    Draws d{hash(seed, index), hash_id("space:ship@1/dragonfly")};
    ShipRecord& r = c.record;
    const double L = r.hull.params["length_m"].get<double>();
    const double H = r.hull.params["height_m"].get<double>();
    r.hull.params["wing_y"] = 0.5;
    const std::uint32_t size = r.hull.params.value("wing_size", 2u);
    const std::uint32_t pairs = d.whole(t.blade_pairs);
    const double blade = L * d.in(t.blade_length);
    nlohmann::json hp = nlohmann::json::object();
    hp["size"] = size;
    hp["pairs"] = pairs;
    hp["hub_radius_m"] = std::max(0.12, 0.09 * H);
    hp["spacing_m"] = 0.09 * L;
    hp["hub_length_m"] = 0.09 * L * (pairs + 0.6);
    hp["blade_size"] = 2;
    hp["exponent"] = r.hull.params["exponent"];
    hp["chamfer"] = r.hull.params["chamfer"];
    hp["top_scale"] = 1.0;
    hp["greebles"] = r.hull.params["greebles"];
    nlohmann::json bp = nlohmann::json::object();
    bp["size"] = 2;
    bp["length_m"] = blade;
    bp["chord_m"] = blade * d.in({0.11, 0.14});
    bp["taper"] = d.in({0.35, 0.55});
    bp["sweep_deg"] = d.in({2.0, 9.0});
    bp["veins"] = 4;
    bp["exponent"] = 1.6;
    bp["chamfer"] = 0.0;
    bp["top_scale"] = 1.0;
    bp["greebles"] = 0.0;
    const auto part_seed = [&](std::string_view slot) {
        return hash(seed, index, hash_id(slot)) % 1000000007ULL;
    };
    r.slots.push_back(ShipPart{.slot = "wing.l",
                               .generator = "space:wing.dragonfly@1",
                               .seed = part_seed("wing.l"),
                               .params = hp,
                               .tier = r.hull.tier,
                               .set = t.set});
    r.slots.push_back(ShipPart{.slot = "wing.r", .mirror = "wing.l"});
    for (std::uint32_t k = 0; k < pairs; ++k) {
        const std::string slot = std::format("wing.l/blade.{}", k);
        // The aft blades a little shorter, as a dragonfly's hind wings are broader and its fore wings longer.
        nlohmann::json bk = bp;
        bk["length_m"] = blade * (1.0 - 0.06 * k);
        r.slots.push_back(ShipPart{.slot = slot,
                                   .generator = "space:blade.dragonfly@1",
                                   .seed = part_seed(slot),
                                   .params = bk,
                                   .tier = r.hull.tier,
                                   .set = t.set});
        r.slots.push_back(ShipPart{.slot = std::format("wing.r/blade.{}", k), .mirror = slot});
    }
    if (!t.set.empty()) {
        r.hull.set = t.set;
        for (ShipPart& p : r.slots) {
            if (p.mirror.empty() && (p.slot == "cockpit" || p.generator == "space:engine.nozzle@1")) {
                p.set = t.set;
            }
        }
    }
}

/// Lengthens a candidate's landing gear until, on ground tilted 5° from its own floor in any direction, only its feet
/// touch: every other part's hull points stay 5 cm or more over it. A landed ship settles parallel to the slope it
/// stands on (the slice tilts it), so the gear covers bumps and what the settling leaves, not the slope itself.
void size_gear(Candidate& c, parts::PartCache& cache) {
    constexpr double slope = 0.08748866352592401;  // tan 5°
    const ShipCheck check = check_ship(c.record, ship_part_generators(), cache);
    if (!check.assembled) {
        return;
    }
    std::vector<dvec3> feet, hull;
    for (const parts::PlacedPart& p : check.assembled->parts) {
        const bool gear = p.slot.starts_with("gear");
        for (const dvec3& f : p.part->part.physical.contacts) {
            feet.push_back(p.to_root(f));
        }
        if (!gear) {
            for (const auto& h : p.part->hulls) {
                for (const dvec3& q : h) {
                    hull.push_back(p.to_root(q));
                }
            }
        }
    }
    if (feet.empty()) {
        return;
    }
    double extra = 0.0;
    for (int k = 0; k < 16; ++k) {
        const double angle = 2.0 * 3.14159265358979323846 * k / 16.0;
        const double dx = dmath::cos(angle), dz = dmath::sin(angle);
        // The ground: y = slope (x dx + z dz) + top, through the foot that sits highest over it.
        double top = -1e300;
        for (const dvec3& f : feet) {
            top = std::max(top, f.y - slope * (f.x * dx + f.z * dz));
        }
        for (const dvec3& q : hull) {
            extra = std::max(extra, 0.05 - (q.y - slope * (q.x * dx + q.z * dz) - top));
        }
    }
    if (extra <= 0.0) {
        return;
    }
    for (ShipPart& p : c.record.slots) {
        if (p.mirror.empty() && p.generator == "space:gear.strut@1") {
            p.params["length_m"] = p.params.value("length_m", 0.9) + extra;
        }
    }
}

}  // namespace

Result<ShipRecord> generate_ship(std::string_view type, std::string_view style, std::uint64_t seed) {
    auto t = ship_type(type);
    if (!t) {
        return std::unexpected(t.error());
    }
    auto s = resolve_style(style, hash(seed, hash_id("space:ship@1/style")) % 100000ULL);
    if (!s) {
        return std::unexpected(s.error());
    }
    std::vector<Candidate> candidates;
    for (std::uint32_t i = 0; i < ship_candidates; ++i) {
        candidates.push_back(make_candidate(*t, *s, seed, i));
        add_dragonfly(candidates.back(), *t, seed, i);
    }
    std::ranges::stable_sort(candidates, [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
    // The best candidate that assembles cleanly (fits, nothing missing, no overlaps) once its thruster pods are sized.
    parts::PartCache scratch;
    for (Candidate& c : candidates) {
        size_lift(c, scratch);
        size_gear(c, scratch);
        const ShipCheck check = check_ship(c.record, ship_part_generators(), scratch);
        if (check.valid()) {
            return c.record;
        }
    }
    const ShipCheck check = check_ship(candidates.front().record, ship_part_generators(), scratch);
    Error e = check.errors.empty() ? Error{ErrorCode::internal, "no candidate", ""} : check.errors.front();
    e.message = std::format("space:ship@1 {} seed {}: no valid candidate: {}", type, seed, e.message);
    return std::unexpected(e);
}

// ---- Validation -------------------------------------------------------------------------------------------------

parts::AssemblySpec ship_assembly_spec(const ShipRecord& record) {
    parts::AssemblySpec spec;
    spec.root = parts::PartSpec{record.hull.generator, record.hull.seed, record.hull.params};
    for (const ShipPart& p : record.slots) {
        parts::SlotSpec s;
        s.slot = p.slot;
        if (p.mirror.empty()) {
            s.part = parts::PartSpec{p.generator, p.seed, p.params};
        } else {
            s.mirror = p.mirror;
        }
        spec.slots.push_back(std::move(s));
    }
    return spec;
}

Result<parts::Paint> ship_paint(const ShipRecord& record) {
    auto style = resolve_style(record.style, record.style_seed);
    if (!style) {
        return std::unexpected(style.error());
    }
    return parts::read_paint(record.paint, style->paint);
}

namespace {

void apply(ShipStatSheet& stats, const Effect& e, const std::string& source) {
    if (!e.hook.empty()) {
        auto& hooks = effect_hooks();
        if (const auto it = hooks.find(e.hook); it != hooks.end()) {
            it->second(stats, e.args);
            stats.effects.push_back(std::format("{}: {}", source, e.hook));
        } else {
            stats.effects.push_back(std::format("{}: unknown hook '{}' (ignored)", source, e.hook));
        }
        return;
    }
    double* v = e.stat == "thrust"      ? &stats.thrust_n
                : e.stat == "mass"      ? &stats.mass_kg
                : e.stat == "lift_area" ? &stats.lift_area_m2
                                        : nullptr;
    if (v == nullptr) {
        stats.effects.push_back(std::format("{}: unknown stat '{}' (ignored)", source, e.stat));
        return;
    }
    *v = *v * e.mul + e.add;
    stats.effects.push_back(
        std::format("{}: {} x{}{}", source, e.stat, e.mul, e.add != 0.0 ? std::format(" + {}", e.add) : std::string()));
}

}  // namespace

ShipCheck check_ship(const ShipRecord& record, const parts::PartGenerators& generators, parts::PartCache& cache) {
    ShipCheck out;
    auto type = ship_type(record.type);
    if (!type) {
        out.errors.push_back(type.error());
        return out;
    }
    auto assembled = parts::assemble(generators, cache, ship_assembly_spec(record));
    if (!assembled) {
        out.errors.push_back(assembled.error());
        return out;
    }
    out.assembled = std::move(*assembled);
    const parts::Assembled& a = *out.assembled;
    out.errors = a.errors;
    out.warnings = a.warnings;
    // Stats: each part's mass and thrust through its tier's factors.
    const ShipRules& rules = ship_rules();
    std::map<std::string, const ShipPart*, std::less<>> by_slot{{"", &record.hull}};
    for (const ShipPart& p : record.slots) {
        by_slot[p.slot] = &p;
    }
    const auto source = [&](std::string slot) -> const ShipPart* {
        for (int guard = 0; guard < 8; ++guard) {
            const auto it = by_slot.find(slot);
            if (it == by_slot.end()) {
                return nullptr;
            }
            if (it->second->mirror.empty()) {
                return it->second;
            }
            slot = it->second->mirror;
        }
        return nullptr;
    };
    ShipStatSheet& st = out.stats;
    std::map<std::string, std::uint32_t> set_counts;
    // Every nozzle in root space with its force (N) at its tier: the stats below sum them per axis and as torques.
    struct Force {
        dvec3 at;
        dvec3 push;
        double newtons;
        bool main;
    };
    std::vector<Force> forces;
    std::vector<double> mass_scale;
    for (const parts::PlacedPart& p : a.parts) {
        const ShipPart* sp = source(p.slot);
        const std::string tier = sp != nullptr ? sp->tier : "C";
        const parts::Physical& ph = p.part->part.physical;
        mass_scale.push_back(rules.tier_mass.at(tier));
        st.mass_kg += ph.mass_kg * rules.tier_mass.at(tier);
        for (const parts::Nozzle& n : ph.nozzles) {
            const dvec3 push = p.basis * (p.mirrored ? dvec3(-n.push.x, n.push.y, n.push.z) : n.push);
            const double newtons = n.area_m2 * rules.thrust_per_m2 * rules.tier_thrust.at(tier);
            forces.push_back({p.to_root(n.origin), push, newtons, n.main});
            if (n.main) {
                st.thrust_n += newtons * std::max(-push.z, 0.0);
            }
        }
        st.lift_area_m2 += ph.planform_area_m2;
        if (sp != nullptr && !sp->set.empty()) {
            ++set_counts[sp->set];
        }
    }
    const double main_before = st.thrust_n;
    const double mass_before = st.mass_kg;
    for (const parts::PlacedPart& p : a.parts) {
        const ShipPart* sp = source(p.slot);
        if (sp != nullptr && !sp->unique.empty() && p.mirrored == false) {
            for (const Effect& e : rules.uniques.at(sp->unique).effects) {
                apply(st, e, std::format("unique {}", sp->unique));
            }
        }
    }
    for (const auto& [set, count] : set_counts) {
        for (const PartSet::Bonus& b : rules.sets.at(set).bonuses) {
            if (count >= b.count) {
                for (const Effect& e : b.effects) {
                    apply(st, e, std::format("set {} ({} parts)", set, b.count));
                }
            }
        }
    }
    // The ship's length and its hull's frontal area (drag).
    {
        double z0 = 1e300, z1 = -1e300;
        for (const parts::PlacedPart& p : a.parts) {
            const auto& m = p.part->model;
            for (int c = 0; c < 8; ++c) {
                const dvec3 q((c & 1) ? m.bounds_max[0] : m.bounds_min[0], (c & 2) ? m.bounds_max[1] : m.bounds_min[1],
                              (c & 4) ? m.bounds_max[2] : m.bounds_min[2]);
                const double z = p.to_root(q).z;
                z0 = std::min(z0, z);
                z1 = std::max(z1, z);
            }
        }
        st.length_m = a.parts.empty() ? 0.0 : z1 - z0;
        st.frontal_area_m2 = a.parts.empty() ? 0.0 : a.parts.front().part->part.physical.frontal_area_m2;
    }
    // Mass, center and inertia: the parts' at their tiers' factors (parallel-axis), then the mass effects' ratio.
    const parts::Physical body = parts::aggregate(a, mass_scale);
    st.center_of_mass = body.center_of_mass;
    const double mass_ratio = mass_before > 0.0 ? st.mass_kg / mass_before : 1.0;
    for (std::size_t i = 0; i < 6; ++i) {
        st.inertia[i] = body.inertia[i] * mass_ratio;
    }
    // Thrust per axis: each nozzle pushes along its direction only; the thrust effects scale the main engines.
    const double main_ratio = main_before > 0.0 ? st.thrust_n / main_before : 1.0;
    const std::array<dvec3, ship_axes> axes{dvec3(1.0, 0.0, 0.0),  dvec3(-1.0, 0.0, 0.0), dvec3(0.0, 1.0, 0.0),
                                            dvec3(0.0, -1.0, 0.0), dvec3(0.0, 0.0, -1.0), dvec3(0.0, 0.0, 1.0)};
    std::array<double, 3> torque_pos{}, torque_neg{};
    double rcs_forward = 0.0;
    for (const Force& f : forces) {
        const double newtons = f.newtons * (f.main ? main_ratio : 1.0);
        for (std::size_t k = 0; k < ship_axes; ++k) {
            st.axis_thrust_n[k] += newtons * std::max(math::dot(f.push, axes[k]), 0.0);
        }
        if (f.main) {
            continue;  // main engines are fixed along the nose: no steering
        }
        rcs_forward += newtons * std::max(-f.push.z, 0.0);
        const dvec3 torque = math::cross(f.at - st.center_of_mass, f.push * newtons);
        for (std::size_t k = 0; k < 3; ++k) {
            const auto i = static_cast<glm::length_t>(k);
            torque_pos[k] += std::max(torque[i], 0.0);
            torque_neg[k] += std::max(-torque[i], 0.0);
        }
    }
    for (std::size_t k = 0; k < ship_axes; ++k) {
        st.axis_acceleration[k] = st.mass_kg > 0.0 ? st.axis_thrust_n[k] / st.mass_kg : 0.0;
    }
    st.rcs_forward_acceleration = st.mass_kg > 0.0 ? rcs_forward / st.mass_kg : 0.0;
    for (std::size_t k = 0; k < 3; ++k) {
        const double inertia = st.inertia[k];
        st.angular_acceleration[k] = inertia > 0.0 ? std::min(torque_pos[k], torque_neg[k]) / inertia : 0.0;
    }
    st.acceleration = st.mass_kg > 0.0 ? st.thrust_n / st.mass_kg : 0.0;
    const double up = st.axis_thrust_n[static_cast<std::size_t>(ShipAxis::up)];
    st.hover_margin = st.mass_kg > 0.0 ? up / (st.mass_kg * rules.reference_gravity) : 0.0;
    if (out.errors.empty() && st.hover_margin < 1.0) {
        out.warnings.push_back(std::format(
            "cannot hover: the lift jets' thrust is {:.2f} of the weight at {:.2f} m/s²; it flies in space but lands "
            "in a controlled fall (fit stronger thrusters or a lighter part)",
            st.hover_margin, rules.reference_gravity));
    } else if (out.errors.empty() && st.hover_margin < type->hover_min) {
        out.warnings.push_back(std::format("underpowered: lift to weight {:.2f} at 1 g, below the {}'s {:.2f}",
                                           st.hover_margin, type->name, type->hover_min));
    }
    return out;
}

}  // namespace veach::space
