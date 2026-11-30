// veach: canonical
// The field-graph loader and compiler (promoted from spike SP-06, docs/research/spikes/sp-06-field-graph.md): JSON in,
// a validated FieldGraph, then a FieldProgram per body with its constants and seeds folded in. Canonical: the folded
// constants are double arithmetic rounded once to float, and seeds come from veach::hash (ADR 0044).

#include "field_graph_ir.hpp"

#include <veach/core/hash.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <format>
#include <map>
#include <optional>
#include <string>

namespace veach::procgen {

namespace {

using nlohmann::json;

constexpr std::array<NodeType, 20> node_types{{
    {"veach:fbm", 1, Op::fbm, {"p"}, {"wavelength", "octaves", "lacunarity", "gain", "amplitude"}},
    {"veach:ridge", 1, Op::ridge, {"x"}, {"offset"}},
    {"veach:remap", 1, Op::remap, {"x"}, {"from", "to"}},
    {"veach:clamp", 1, Op::clamp, {"x"}, {"min", "max"}},
    {"veach:blend", 1, Op::blend, {"a", "b", "t"}, {}},
    {"veach:add", 1, Op::add, {"a", "b"}, {}},
    {"veach:mul", 1, Op::mul, {"a", "b"}, {}},
    {"veach:axis", 1, Op::axis, {"p"}, {"axis"}},
    {"veach:window", 1, Op::window, {"x"}, {"above", "below"}},
    {"veach:terrace", 1, Op::terrace, {"x"}, {"steps", "sharpness"}},
    {"veach:min", 1, Op::min, {"a", "b"}, {}},
    {"veach:max", 1, Op::max, {"a", "b"}, {}},
    {"veach:spots", 1, Op::spots, {"p"}, {"cell", "chance", "radius"}},
    {"veach:abs", 1, Op::abs, {"x"}, {}},
    {"veach:strata", 1, Op::strata, {"x"}, {"thickness", "cliff", "bench"}},
    {"veach:altitude", 1, Op::altitude, {"p"}, {"range"}},
    {"veach:fold", 1, Op::fold, {"x"}, {"period"}},
    {"veach:cells", 1, Op::cells, {"p"}, {"cell"}},
    {"veach:map", 1, Op::map, {"p"}, {"map", "channel"}},
    {"veach:blocks", 1, Op::blocks, {"p"}, {"cell", "joint"}},
}};

constexpr std::string_view unit_name(LengthUnit u) {
    return u == LengthUnit::planet_m ? "planet_m" : "m";
}
constexpr std::string_view kind_name(PositionKind k) {
    switch (k) {
        case PositionKind::p_planet: return "p_planet";
        case PositionKind::p_local: return "p_local";
        case PositionKind::sphere_planet: return "sphere_planet";
        case PositionKind::sphere_local: return "sphere_local";
    }
    return "p_local";
}
constexpr LengthUnit unit_of(PositionKind k) {
    return in_planet_m(k) ? LengthUnit::planet_m : LengthUnit::m;
}

/// Builds errors that start with the graph's name.
struct Errors {
    std::string source;

    [[nodiscard]] std::unexpected<Error> graph(ErrorCode code, std::string_view message, std::string hint = {}) const {
        return make_error(code, std::format("{}: {}", source, message), std::move(hint));
    }
    [[nodiscard]] std::unexpected<Error> node(ErrorCode code, std::string_view id, std::string_view message,
                                              std::string hint = {}) const {
        return make_error(code, std::format("{}: node '{}': {}", source, id, message), std::move(hint));
    }
};

std::string known_types() {
    std::string out;
    for (const NodeType& t : node_types) {
        out += std::format("{}{}@{}", out.empty() ? "" : ", ", t.name, t.version);
    }
    return out;
}

struct ParamReader {
    const Errors& err;
    const NodeIR& node;
    const json& params;

    Result<double> number(std::string_view key, std::optional<double> fallback) const {
        const auto it = params.find(key);
        if (it == params.end()) {
            if (fallback) {
                return *fallback;
            }
            return err.node(ErrorCode::procgen_graph_invalid, node.id, std::format("missing parameter '{}'", key));
        }
        if (!it->is_number()) {
            return err.node(ErrorCode::procgen_graph_invalid, node.id, std::format("'{}' must be a number", key));
        }
        return it->get<double>();
    }

    /// A length: {"planet_m": x} or {"m": x}, positive. A bare number is an error (ADR 0052: every length has a
    /// unit class).
    Result<std::pair<double, LengthUnit>> length(std::string_view key) const {
        const auto it = params.find(key);
        if (it == params.end()) {
            return err.node(ErrorCode::procgen_graph_invalid, node.id, std::format("missing parameter '{}'", key));
        }
        if (it->is_number()) {
            return err.node(ErrorCode::procgen_graph_invalid, node.id,
                            std::format("'{}' is a length without a unit class", key),
                            std::format("write {{\"planet_m\": {0}}} (scaled with the planet, sampled at p_planet) or "
                                        "{{\"m\": {0}}} (never scaled, sampled at p_local)",
                                        it->dump()));
        }
        if (it->is_object() && it->size() == 1) {
            for (const LengthUnit u : {LengthUnit::planet_m, LengthUnit::m}) {
                const auto v = it->find(unit_name(u));
                if (v != it->end() && v->is_number() && v->get<double>() > 0.0) {
                    return std::pair{v->get<double>(), u};
                }
            }
        }
        return err.node(ErrorCode::procgen_graph_invalid, node.id,
                        std::format("'{}' must be a positive length like {{\"planet_m\": 1000}} or {{\"m\": 3}}", key));
    }

    Result<std::array<double, 2>> range(std::string_view key) const {
        const auto it = params.find(key);
        if (it == params.end() || !it->is_array() || it->size() != 2 || !(*it)[0].is_number() ||
            !(*it)[1].is_number()) {
            return err.node(ErrorCode::procgen_graph_invalid, node.id, std::format("'{}' must be [lo, hi]", key));
        }
        return std::array<double, 2>{(*it)[0].get<double>(), (*it)[1].get<double>()};
    }
};

/// Resolves a node's parameters into NodeIR::values:
///   fbm:   wavelength, octaves, lacunarity, gain, amplitude (and NodeIR::unit)
///   ridge: offset
///   remap: mul, add (folded from the ranges: a * mul + add maps `from` onto `to`)
///   clamp: min, max
Result<> parse_params(const Errors& err, const json& node_json, NodeIR& node) {
    static const json empty = json::object();
    const json& params = node_json.contains("params") ? node_json.at("params") : empty;
    if (!params.is_object()) {
        return err.node(ErrorCode::procgen_graph_invalid, node.id, "'params' must be an object");
    }
    for (const auto& [key, value] : params.items()) {
        if (std::find(node.type->params.begin(), node.type->params.end(), key) == node.type->params.end()) {
            std::string names;
            for (const std::string_view p : node.type->params) {
                if (!p.empty()) {
                    names += std::format("{}{}", names.empty() ? "" : ", ", p);
                }
            }
            return err.node(ErrorCode::data_unknown_field, node.id,
                            std::format("{}@{} has no parameter '{}'", node.type->name, node.type->version, key),
                            names.empty() ? std::string("this node type takes no parameters")
                                          : std::format("its parameters are {}", names));
        }
    }
    const ParamReader read{err, node, params};
    auto take = [](const auto& r, double& into) -> Result<> {
        if (!r) {
            return std::unexpected(r.error());
        }
        into = *r;
        return {};
    };
    switch (node.type->op) {
        case Op::fbm: {
            auto wavelength = read.length("wavelength");
            if (!wavelength) {
                return std::unexpected(wavelength.error());
            }
            node.values[0] = wavelength->first;
            node.unit = wavelength->second;
            if (auto ok = take(read.number("octaves", std::nullopt), node.values[1]); !ok) {
                return ok;
            }
            const double n = node.values[1];
            if (n < 1.0 || n > max_octaves || n != std::floor(n)) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                std::format("'octaves' must be a whole number from 1 to {}", max_octaves));
            }
            for (const auto& [key, fallback, slot] :
                 {std::tuple{"lacunarity", 2.0, 2}, std::tuple{"gain", 0.5, 3}, std::tuple{"amplitude", 1.0, 4}}) {
                if (auto ok = take(read.number(key, fallback), node.values[static_cast<std::size_t>(slot)]); !ok) {
                    return ok;
                }
            }
            return {};
        }
        case Op::ridge: return take(read.number("offset", 1.0), node.values[0]);
        case Op::remap: {
            auto from = read.range("from");
            if (!from) {
                return std::unexpected(from.error());
            }
            auto to = read.range("to");
            if (!to) {
                return std::unexpected(to.error());
            }
            if ((*from)[1] == (*from)[0]) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id, "'from' is an empty range");
            }
            const double m = ((*to)[1] - (*to)[0]) / ((*from)[1] - (*from)[0]);
            node.values[0] = m;
            node.values[1] = (*to)[0] - (*from)[0] * m;
            return {};
        }
        case Op::clamp:
            if (auto ok = take(read.number("min", 0.0), node.values[0]); !ok) {
                return ok;
            }
            return take(read.number("max", 1.0), node.values[1]);
        case Op::axis: {
            // "x", "y" or "z": the component of the unit direction (latitude is asin of the y axis's).
            const auto it = params.find("axis");
            const std::string a = it != params.end() && it->is_string() ? it->get<std::string>() : std::string();
            if (a != "x" && a != "y" && a != "z") {
                return err.node(ErrorCode::procgen_graph_invalid, node.id, "'axis' must be \"x\", \"y\" or \"z\"",
                                "the space toolbox's spin axis is +Y: {\"axis\": \"y\"} is the sine of the latitude");
            }
            node.values[0] = a == "x" ? 0.0 : (a == "y" ? 1.0 : 2.0);
            return {};
        }
        case Op::window: {
            // values: lo0, lo1, hi0, hi1, has_lo, has_hi
            const bool has_lo = params.contains("above");
            const bool has_hi = params.contains("below");
            if (!has_lo && !has_hi) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id, "a window needs 'above', 'below' or both",
                                "\"above\": [from, to] rises from 0 at from to 1 at to; \"below\": [from, to] falls "
                                "from 1 at from to 0 at to");
            }
            for (const auto& [key, present, slot] : {std::tuple{"above", has_lo, 0}, std::tuple{"below", has_hi, 2}}) {
                if (!present) {
                    continue;
                }
                auto r = read.range(key);
                if (!r) {
                    return std::unexpected(r.error());
                }
                if (!((*r)[1] > (*r)[0])) {
                    return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                    std::format("'{}' must rise: [from, to] with to > from", key),
                                    "a window's edges are smooth ramps of nonzero width");
                }
                node.values[static_cast<std::size_t>(slot)] = (*r)[0];
                node.values[static_cast<std::size_t>(slot) + 1] = (*r)[1];
            }
            if (has_lo && has_hi && node.values[2] < node.values[1]) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id, "'below' starts before 'above' ends",
                                "a window is above[0] < above[1] <= below[0] < below[1]");
            }
            node.values[4] = has_lo ? 1.0 : 0.0;
            node.values[5] = has_hi ? 1.0 : 0.0;
            return {};
        }
        case Op::terrace: {
            if (auto ok = take(read.number("steps", std::nullopt), node.values[0]); !ok) {
                return ok;
            }
            if (auto ok = take(read.number("sharpness", 4.0), node.values[1]); !ok) {
                return ok;
            }
            if (!(node.values[0] > 0.0) || !(node.values[1] >= 1.0)) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                "'steps' must be positive and 'sharpness' at least 1",
                                "steps are levels per unit of x; sharpness 1 is a smooth staircase, 8 flat treads "
                                "with steep risers");
            }
            return {};
        }
        case Op::spots: {
            auto cell = read.length("cell");
            if (!cell) {
                return std::unexpected(cell.error());
            }
            node.values[0] = cell->first;
            node.unit = cell->second;
            if (auto ok = take(read.number("chance", 1.0), node.values[1]); !ok) {
                return ok;
            }
            auto radius = read.range("radius");
            if (!radius) {
                return std::unexpected(radius.error());
            }
            node.values[2] = (*radius)[0];
            node.values[3] = (*radius)[1];
            if (!(node.values[1] >= 0.0 && node.values[1] <= 1.0)) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id, "'chance' must be in [0, 1]",
                                "the chance that a cell holds a spot");
            }
            if (!(node.values[2] > 0.0 && node.values[2] <= node.values[3] && node.values[3] <= 0.5)) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                "'radius' must be [lo, hi] with 0 < lo <= hi <= 0.5",
                                "radii are fractions of the cell: a spot never reaches past its neighbors' cells");
            }
            return {};
        }
        case Op::strata: {
            // values: thickness, cliff lo, cliff hi, bench
            if (auto ok = take(read.number("thickness", std::nullopt), node.values[0]); !ok) {
                return ok;
            }
            node.values[1] = 0.35;
            node.values[2] = 0.65;
            if (params.contains("cliff")) {
                auto cliff = read.range("cliff");
                if (!cliff) {
                    return std::unexpected(cliff.error());
                }
                node.values[1] = (*cliff)[0];
                node.values[2] = (*cliff)[1];
            }
            if (auto ok = take(read.number("bench", 0.2), node.values[3]); !ok) {
                return ok;
            }
            if (!(node.values[0] > 0.0)) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id, "'thickness' must be positive",
                                "the height of one rock layer, in the input's units (meters for a height)");
            }
            if (!(node.values[1] >= 0.05 && node.values[1] <= node.values[2] && node.values[2] <= 0.95)) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                "'cliff' must be [lo, hi] with 0.05 <= lo <= hi <= 0.95",
                                "the share of each layer's height that stands as a cliff (hard rock); the rest is a "
                                "bench or slope (soft rock); each layer draws its own share in the range");
            }
            if (!(node.values[3] >= 0.0 && node.values[3] <= 0.9)) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id, "'bench' must be in [0, 0.9]",
                                "the slope of a layer's soft part as a fraction of the cut's: 0 flat benches, 0.5 "
                                "slopes half as steep as the cut");
            }
            return {};
        }
        case Op::altitude: {
            node.values[0] = -1.0e5;
            node.values[1] = 1.0e5;
            if (params.contains("range")) {
                auto r = read.range("range");
                if (!r) {
                    return std::unexpected(r.error());
                }
                node.values[0] = (*r)[0];
                node.values[1] = (*r)[1];
            }
            if (!(node.values[1] > node.values[0]) ||
                std::max(std::fabs(node.values[0]), std::fabs(node.values[1])) > 1.0e7) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                "'range' must be [lo, hi] with lo < hi, within 10,000 km",
                                "the altitude is clamped to it (realized meters above the body's radius), which keeps "
                                "its rounding bound small");
            }
            return {};
        }
        case Op::fold:
            if (auto ok = take(read.number("period", std::nullopt), node.values[0]); !ok) {
                return ok;
            }
            if (!(node.values[0] > 0.0)) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id, "'period' must be positive",
                                "x folds onto [0, period / 2]: its distance to the nearest multiple of period");
            }
            return {};
        case Op::cells: {
            auto cell = read.length("cell");
            if (!cell) {
                return std::unexpected(cell.error());
            }
            node.values[0] = cell->first;
            node.unit = cell->second;
            return {};
        }
        case Op::blocks: {
            auto cell = read.length("cell");
            if (!cell) {
                return std::unexpected(cell.error());
            }
            node.values[0] = cell->first;
            node.unit = cell->second;
            if (auto ok = take(read.number("joint", 0.1), node.values[1]); !ok) {
                return ok;
            }
            if (!(node.values[1] >= 0.01 && node.values[1] <= 0.25)) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id, "'joint' must be 0.01 to 0.25",
                                "the share of a cell over which a block's value crosses to its neighbor's at the "
                                "wall between them (a joint's width)");
            }
            return {};
        }
        case Op::map: {
            // Names, not numbers: the map a body supplies (BodyConstants::maps) and one of its channels.
            for (std::size_t k = 0; k < 2; ++k) {
                const char* key = k == 0 ? "map" : "channel";
                const auto it = params.find(key);
                if (it == params.end() || !it->is_string() || it->get<std::string>().empty()) {
                    return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                    std::format("'{}' must be a non-empty string", key),
                                    "veach:map@1 reads {\"map\": \"<a map the body supplies>\", \"channel\": "
                                    "\"<one of its channels>\"}");
                }
                node.names[k] = it->get<std::string>();
            }
            return {};
        }
        case Op::abs:
        case Op::blend:
        case Op::add:
        case Op::mul:
        case Op::min:
        case Op::max:
        case Op::constant: return {};
    }
    return {};
}

Result<const NodeType*> find_type(const Errors& err, const std::string& id, const std::string& type) {
    const std::size_t at = type.find('@');
    const std::string name = type.substr(0, at);
    std::uint32_t version = 0;
    if (at != std::string::npos) {
        char* end = nullptr;
        const unsigned long v = std::strtoul(type.c_str() + at + 1, &end, 10);
        version = end != nullptr && *end == '\0' && at + 1 < type.size() ? static_cast<std::uint32_t>(v) : 0u;
    }
    for (const NodeType& t : node_types) {
        if (t.name == name && t.version == version) {
            return &t;
        }
    }
    const auto same =
        std::find_if(node_types.begin(), node_types.end(), [&](const NodeType& t) { return t.name == name; });
    return err.node(
        ErrorCode::procgen_graph_invalid, id, std::format("unknown node type '{}'", type),
        same != node_types.end()
            ? std::format("this build has {}@{}; a different version is a different node", name, same->version)
            : std::format("node types are versioned, like veach:fbm@1; this build has {}", known_types()));
}

std::uint32_t bits(double v) {
    return std::bit_cast<std::uint32_t>(static_cast<float>(v));
}

void push_double(std::vector<std::uint32_t>& out, double v) {
    const auto b = std::bit_cast<std::uint64_t>(v);
    out.push_back(static_cast<std::uint32_t>(b));
    out.push_back(static_cast<std::uint32_t>(b >> 32));
}

}  // namespace

const std::string& FieldGraph::id() const {
    return impl_->id;
}
std::uint64_t FieldGraph::hash() const {
    return impl_->hash;
}
std::size_t FieldGraph::node_count() const {
    return impl_->nodes.size();
}
std::span<const std::string> FieldGraph::outputs() const {
    return impl_->output_names;
}

Result<FieldGraph> parse_field_graph(std::string_view text, std::string_view source_name) {
    const json doc = json::parse(text, nullptr, false);
    if (doc.is_discarded()) {
        return make_error(ErrorCode::data_parse_failed,
                          std::format("{}: not valid JSON", source_name.empty() ? "field graph" : source_name),
                          "a field graph is a JSON object; see docs/guides/procgen.md");
    }
    return parse_field_graph_json(doc, source_name);
}

Result<FieldGraph> parse_field_graph_json(const json& doc, std::string_view source_name) {
    Errors err{source_name.empty() ? std::string("field graph") : std::string(source_name)};
    if (!doc.is_object()) {
        return err.graph(ErrorCode::procgen_graph_invalid, "not a JSON object");
    }
    const auto format = doc.find("veach_graph");
    if (format == doc.end() || !format->is_number_integer() || format->get<std::int64_t>() != field_graph_format) {
        return err.graph(ErrorCode::procgen_graph_invalid, "\"veach_graph\" must be 1",
                         std::format("this build reads field graph format {}", field_graph_format));
    }
    for (const auto& [key, value] : doc.items()) {
        if (key != "veach_graph" && key != "id" && key != "inputs" && key != "nodes" && key != "outputs") {
            return err.graph(ErrorCode::data_unknown_field, std::format("unknown field '{}'", key),
                             "a graph has veach_graph, id, inputs, nodes and outputs");
        }
    }
    auto impl = std::make_shared<FieldGraph::Impl>();
    const auto id = doc.find("id");
    if (id == doc.end() || !id->is_string() || id->get<std::string>().empty()) {
        return err.graph(ErrorCode::procgen_graph_invalid, "\"id\" must be a non-empty string",
                         "name the graph like \"mymod:terrain/canyons\"");
    }
    impl->id = id->get<std::string>();
    if (source_name.empty()) {
        err.source = std::format("field graph '{}'", impl->id);
    }

    // Inputs: name -> position kind.
    if (const auto in = doc.find("inputs"); in != doc.end()) {
        if (!in->is_object()) {
            return err.graph(ErrorCode::procgen_graph_invalid, "\"inputs\" must map names to position kinds");
        }
        for (const auto& [name, kind] : in->items()) {
            const std::string k = kind.is_string() ? kind.get<std::string>() : std::string();
            std::optional<PositionKind> parsed;
            for (const PositionKind c : {PositionKind::p_planet, PositionKind::p_local, PositionKind::sphere_planet,
                                         PositionKind::sphere_local}) {
                parsed = k == kind_name(c) ? std::optional(c) : parsed;
            }
            if (!parsed) {
                return err.graph(ErrorCode::procgen_graph_invalid, std::format("input '{}': unknown kind", name),
                                 "an input is \"p_planet\" (unscaled body-fixed position, planet_m), \"p_local\" "
                                 "(realized position, m), or either projected onto the body's sphere "
                                 "(\"sphere_planet\", \"sphere_local\": a heightfield)");
            }
            impl->inputs.emplace_back(name, *parsed);
        }
    }
    auto input_kind = [&](std::string_view name) -> std::optional<PositionKind> {
        for (const auto& [n, k] : impl->inputs) {
            if (n == name) {
                return k;
            }
        }
        return std::nullopt;
    };

    // Nodes.
    const auto nodes = doc.find("nodes");
    if (nodes == doc.end() || !nodes->is_array()) {
        return err.graph(ErrorCode::procgen_graph_invalid, "\"nodes\" must be an array");
    }
    std::map<std::string, std::size_t, std::less<>> by_id;
    for (const json& n : *nodes) {
        if (!n.is_object() || !n.contains("id") || !n["id"].is_string() || !n.contains("type") ||
            !n["type"].is_string()) {
            return err.graph(ErrorCode::procgen_graph_invalid, "every node needs a string \"id\" and \"type\"");
        }
        NodeIR node;
        node.id = n["id"].get<std::string>();
        for (const auto& [key, value] : n.items()) {
            if (key != "id" && key != "type" && key != "inputs" && key != "params" && key != "seed") {
                return err.node(ErrorCode::data_unknown_field, node.id, std::format("unknown field '{}'", key),
                                "a node has id, type, inputs, params and seed");
            }
        }
        // "seed": another stable name to seed the node with (default its id): a copy of a fragment under new ids
        // draws the same noise as the original (VCH-175: a feature lowered twice, inside and outside a region).
        if (n.contains("seed")) {
            if (!n["seed"].is_string() || n["seed"].get<std::string>().empty()) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id, "'seed' must be a non-empty string",
                                "the name the node's seed is hashed from in place of its id");
            }
            node.seed_id = n["seed"].get<std::string>();
        }
        if (by_id.contains(node.id) || input_kind(node.id)) {
            return err.node(ErrorCode::procgen_graph_invalid, node.id, "the id is used twice",
                            "node ids are stable names that seed the node; give each its own");
        }
        auto type = find_type(err, node.id, n["type"].get<std::string>());
        if (!type) {
            return std::unexpected(type.error());
        }
        node.type = *type;
        static const json empty = json::object();
        const json& in = n.contains("inputs") ? n["inputs"] : empty;
        if (!in.is_object()) {
            return err.node(ErrorCode::procgen_graph_invalid, node.id, "'inputs' must map ports to node ids");
        }
        for (const auto& [port, ref] : in.items()) {
            const auto& ports = node.type->ports;
            const auto slot = std::find(ports.begin(), ports.end(), port);
            if (slot == ports.end() || port.empty()) {
                return err.node(ErrorCode::data_unknown_field, node.id,
                                std::format("{}@{} has no input '{}'", node.type->name, node.type->version, port));
            }
            if (!ref.is_string()) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                std::format("input '{}' must be a node id or a graph input", port));
            }
            node.inputs[static_cast<std::size_t>(slot - ports.begin())] = ref.get<std::string>();
        }
        if (auto ok = parse_params(err, n, node); !ok) {
            return std::unexpected(ok.error());
        }
        by_id[node.id] = impl->nodes.size();
        impl->nodes.push_back(std::move(node));
    }

    // Ports: every one connected, positions to graph inputs, scalars to nodes; lengths match their position's unit.
    for (NodeIR& node : impl->nodes) {
        for (std::size_t s = 0; s < node.type->ports.size() && !node.type->ports[s].empty(); ++s) {
            const std::string_view port = node.type->ports[s];
            const std::string& ref = node.inputs[s];
            const bool position = port == "p";
            if (ref.empty()) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                std::format("input '{}' is not connected", port));
            }
            const std::optional<PositionKind> kind = input_kind(ref);
            if (position != kind.has_value() || (!position && !by_id.contains(ref))) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                std::format("input '{}' refers to '{}'", port, ref),
                                position ? "connect a graph input (p_planet or p_local)" : "connect a node's output");
            }
            if (position) {
                node.position = *kind;
                if ((node.type->op == Op::fbm || node.type->op == Op::spots || node.type->op == Op::cells ||
                     node.type->op == Op::blocks) &&
                    node.unit != unit_of(*kind)) {
                    return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                    std::format("'{}' is in {} but its position '{}' is {}",
                                                node.type->op == Op::fbm ? "wavelength" : "cell", unit_name(node.unit),
                                                ref, kind_name(*kind)),
                                    std::format("planet_m lengths go with p_planet and m lengths with p_local: write "
                                                "{{\"{}\": ...}}, or connect a {} input",
                                                unit_name(unit_of(*kind)),
                                                node.unit == LengthUnit::planet_m ? "p_planet" : "p_local"));
                }
            }
        }
    }

    // Outputs, sorted by name (a JSON object is).
    const auto outputs = doc.find("outputs");
    if (outputs == doc.end() || !outputs->is_object() || outputs->empty()) {
        return err.graph(ErrorCode::procgen_graph_invalid, "\"outputs\" must map one or more names to node ids");
    }
    for (const auto& [name, ref] : outputs->items()) {
        if (!ref.is_string() || !by_id.contains(ref.get<std::string>())) {
            return err.graph(ErrorCode::procgen_graph_invalid,
                             std::format("output '{}' is {}, not a node", name, ref.dump()),
                             "an output names the node whose value it is");
        }
        impl->output_names.push_back(name);
        impl->output_nodes.push_back(by_id.find(ref.get<std::string>())->second);
    }

    // Depth first from each output: dependency order, cycles, dead nodes left out.
    std::vector<std::uint8_t> mark(impl->nodes.size(), 0);  // 0 new, 1 on the stack, 2 done
    std::string cycle;
    auto visit = [&](auto&& self, std::size_t i) -> void {
        if (mark[i] == 2 || !cycle.empty()) {
            return;
        }
        if (mark[i] == 1) {
            cycle = impl->nodes[i].id;
            return;
        }
        mark[i] = 1;
        for (const std::string& ref : impl->nodes[i].inputs) {
            if (const auto it = by_id.find(ref); it != by_id.end()) {
                self(self, it->second);
            }
        }
        mark[i] = 2;
        impl->order.push_back(i);
    };
    for (const std::size_t o : impl->output_nodes) {
        visit(visit, o);
    }
    if (!cycle.empty()) {
        return err.node(ErrorCode::procgen_graph_invalid, cycle, "is part of a cycle", "field graphs are acyclic");
    }
    impl->hash = hash_id(doc.dump(-1, ' ', false, json::error_handler_t::replace));
    return FieldGraph(std::move(impl));
}

Result<FieldProgram> compile(const FieldGraph& graph, const BodyConstants& body) {
    const FieldGraph::Impl& g = graph.impl();
    const Errors err{std::format("field graph '{}'", g.id)};
    std::map<std::string, std::size_t, std::less<>> by_id;
    for (std::size_t i = 0; i < g.nodes.size(); ++i) {
        by_id[g.nodes[i].id] = i;
    }
    auto node_of = [&](const std::string& ref) -> std::optional<std::size_t> {
        const auto it = by_id.find(ref);
        return it == by_id.end() ? std::nullopt : std::optional(it->second);
    };

    // Uses of each node by reachable nodes; outputs keep their registers to the end.
    std::vector<std::uint32_t> uses(g.nodes.size(), 0);
    for (const std::size_t i : g.order) {
        for (const std::string& ref : g.nodes[i].inputs) {
            if (const auto n = node_of(ref)) {
                ++uses[*n];
            }
        }
    }
    std::vector<bool> pinned(g.nodes.size(), false);
    for (const std::size_t o : g.output_nodes) {
        pinned[o] = true;
    }

    FieldProgram program;
    program.graph_hash = g.hash;
    std::vector<std::uint32_t> reg(g.nodes.size(), 0);
    std::vector<std::uint32_t> free_regs;
    for (std::uint32_t r = max_registers; r-- > 0;) {
        free_regs.push_back(r);
    }
    for (const std::size_t i : g.order) {
        const NodeIR& node = g.nodes[i];
        if (free_regs.empty()) {
            return err.node(ErrorCode::procgen_graph_invalid, node.id,
                            std::format("needs more than {} live values", max_registers),
                            "split the graph, or reorder it so fewer intermediate values are alive at once");
        }
        const std::uint32_t dst = free_regs.back();
        free_regs.pop_back();
        program.registers = std::max(program.registers, max_registers - static_cast<std::uint32_t>(free_regs.size()));
        reg[i] = dst;
        std::array<std::uint32_t, 3> src{};
        for (std::size_t s = 0; s < 3; ++s) {
            if (const auto n = node_of(node.inputs[s])) {
                src[s] = reg[*n];
            }
        }
        // A position port reads p, or (source word 1) p projected onto the body's sphere.
        if (node.type->ports[0] == "p" && on_sphere(node.position)) {
            if (!(body.radius_planet_m > 0.0 && body.planet_m_per_m > 0.0)) {
                return err.node(ErrorCode::procgen_graph_invalid, node.id, "a sphere position needs the body's radius",
                                "set BodyConstants::radius_planet_m (positions are projected onto that sphere)");
            }
            src[0] = 1;
            program.sphere_radius_m = body.radius_planet_m / body.planet_m_per_m;
        }

        std::vector<std::uint32_t> payload;
        const std::array<double, 6>& v = node.values;
        switch (node.type->op) {
            case Op::fbm: {
                const double wavelength = v[0];
                const auto octaves = static_cast<std::uint32_t>(v[1]);
                // Cube-face domain: the position is the unit direction, so the radius (in the position's unit) folds
                // into the frequency.
                const double radius =
                    in_planet_m(node.position) ? body.radius_planet_m : body.radius_planet_m / body.planet_m_per_m;
                payload.insert(payload.end(), {octaves, bits(radius / wavelength), bits(v[2]), bits(v[3]), bits(v[4])});
                // ADR 0052: the node's seed is hash(body_seed, hash_id(node_id)); each octave hashes its index into it.
                const std::uint64_t node_seed =
                    veach::hash(body.seed, hash_id(node.seed_id.empty() ? node.id : node.seed_id));
                for (std::uint32_t o = 0; o < octaves; ++o) {
                    const std::uint64_t h = veach::hash(node_seed, o);
                    payload.push_back(static_cast<std::uint32_t>(h ^ (h >> 32)));
                }
                // Lattice domain: cycles per realized meter for each octave, in double.
                double f = (in_planet_m(node.position) ? body.planet_m_per_m : 1.0) / wavelength;
                for (std::uint32_t o = 0; o < octaves; ++o) {
                    push_double(payload, f);
                    f = f * v[2];
                }
                program.noise_octaves += octaves;
                break;
            }
            case Op::ridge: payload.push_back(bits(v[0])); break;
            case Op::remap:
            case Op::clamp: payload.insert(payload.end(), {bits(v[0]), bits(v[1])}); break;
            case Op::axis:
                // The radius only bounds the slope (lattice_bounds): 1 / |p| <= 2 / radius above half of it.
                payload.push_back(static_cast<std::uint32_t>(v[0]));
                push_double(payload, body.radius_planet_m > 0.0 ? body.radius_planet_m / body.planet_m_per_m : 0.0);
                break;
            case Op::window:
                payload.insert(payload.end(), {bits(v[0]), bits(v[4] != 0.0 ? 1.0 / (v[1] - v[0]) : 0.0), bits(v[2]),
                                               bits(v[5] != 0.0 ? 1.0 / (v[3] - v[2]) : 0.0),
                                               static_cast<std::uint32_t>(v[4]), static_cast<std::uint32_t>(v[5])});
                break;
            case Op::terrace:
                // steps, 1 / steps, sharpness: the riser is the last 1 / sharpness of each step.
                payload.insert(payload.end(), {bits(v[0]), bits(1.0 / v[0]), bits(v[1])});
                break;
            case Op::spots: {
                // Positions in cells: k cells per realized meter on the lattice; the sphere's radius in cells (the
                // body's radius in the position's unit over the cell).
                const double radius =
                    in_planet_m(node.position) ? body.radius_planet_m : body.radius_planet_m / body.planet_m_per_m;
                if (!(radius > 0.0)) {
                    return err.node(ErrorCode::procgen_graph_invalid, node.id, "veach:spots@1 needs the body's radius",
                                    "set BodyConstants::radius_planet_m (the spots lie on that sphere)");
                }
                push_double(payload, (in_planet_m(node.position) ? body.planet_m_per_m : 1.0) / v[0]);
                push_double(payload, radius / v[0]);
                const std::uint64_t node_seed =
                    veach::hash(body.seed, hash_id(node.seed_id.empty() ? node.id : node.seed_id));
                payload.insert(payload.end(),
                               {static_cast<std::uint32_t>(node_seed), static_cast<std::uint32_t>(node_seed >> 32),
                                bits(v[1]), bits(v[2]), bits(v[3])});
                break;
            }
            case Op::strata: {
                const std::uint64_t node_seed =
                    veach::hash(body.seed, hash_id(node.seed_id.empty() ? node.id : node.seed_id));
                payload.insert(payload.end(),
                               {bits(v[0]), bits(1.0 / v[0]), bits(v[1]), bits(v[2]), bits(v[3]),
                                static_cast<std::uint32_t>(node_seed), static_cast<std::uint32_t>(node_seed >> 32)});
                break;
            }
            case Op::altitude:
                // The realized radius: |p| - R in realized meters whatever the position's unit.
                push_double(payload, body.planet_m_per_m > 0.0 ? body.radius_planet_m / body.planet_m_per_m : 0.0);
                payload.insert(payload.end(), {bits(v[0]), bits(v[1])});
                break;
            case Op::fold: payload.insert(payload.end(), {bits(v[0]), bits(1.0 / v[0])}); break;
            case Op::blocks:
            case Op::cells: {
                // As veach:fbm@1: cells per unit direction (cube faces) and per realized meter (lattice).
                const double radius =
                    in_planet_m(node.position) ? body.radius_planet_m : body.radius_planet_m / body.planet_m_per_m;
                const std::uint64_t node_seed =
                    veach::hash(body.seed, hash_id(node.seed_id.empty() ? node.id : node.seed_id));
                payload.insert(payload.end(), {bits(radius / v[0]), static_cast<std::uint32_t>(node_seed),
                                               static_cast<std::uint32_t>(node_seed >> 32)});
                push_double(payload, (in_planet_m(node.position) ? body.planet_m_per_m : 1.0) / v[0]);
                if (node.type->op == Op::blocks) {
                    payload.push_back(bits(v[1]));
                }
                break;
            }
            case Op::map: {
                if (!(body.radius_planet_m > 0.0 && body.planet_m_per_m > 0.0)) {
                    return err.node(ErrorCode::procgen_graph_invalid, node.id, "veach:map@1 needs the body's radius",
                                    "set BodyConstants::radius_planet_m (a map lies on that sphere)");
                }
                const auto named = std::find_if(body.maps.begin(), body.maps.end(),
                                                [&](const NamedMap& m) { return m.name == node.names[0]; });
                if (named == body.maps.end() || named->map == nullptr) {
                    std::string names;
                    for (const NamedMap& m : body.maps) {
                        names += std::format("{}{}", names.empty() ? "" : ", ", m.name);
                    }
                    return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                    std::format("the body supplies no map '{}'", node.names[0]),
                                    names.empty() ? std::string("BodyConstants::maps is empty")
                                                  : std::format("it supplies {}", names));
                }
                const std::ptrdiff_t channel = named->map->find(node.names[1]);
                if (channel < 0) {
                    std::string names;
                    for (std::size_t c = 0; c < named->map->channel_count(); ++c) {
                        names += std::format("{}{}", names.empty() ? "" : ", ", named->map->channel(c).name);
                    }
                    return err.node(ErrorCode::procgen_graph_invalid, node.id,
                                    std::format("map '{}' has no channel '{}'", node.names[0], node.names[1]),
                                    std::format("its channels are {}", names));
                }
                auto at = std::find(program.maps.begin(), program.maps.end(), named->map);
                if (at == program.maps.end()) {
                    program.maps.push_back(named->map);
                    at = program.maps.end() - 1;
                }
                payload.insert(payload.end(), {static_cast<std::uint32_t>(at - program.maps.begin()),
                                               static_cast<std::uint32_t>(channel)});
                // The realized radius bounds the slope: a direction turns by at most 1.25 / R per meter of p.
                push_double(payload, body.planet_m_per_m > 0.0 ? body.radius_planet_m / body.planet_m_per_m : 0.0);
                break;
            }
            case Op::abs:
            case Op::blend:
            case Op::add:
            case Op::mul:
            case Op::min:
            case Op::max:
            case Op::constant: break;
        }
        program.words.insert(program.words.end(), {static_cast<std::uint32_t>(node.type->op), dst, src[0], src[1],
                                                   src[2], static_cast<std::uint32_t>(payload.size())});
        program.words.insert(program.words.end(), payload.begin(), payload.end());
        for (std::size_t s = 0; s < 3; ++s) {
            if (const auto n = node_of(node.inputs[s]); n && --uses[*n] == 0 && !pinned[*n]) {
                free_regs.push_back(reg[*n]);
            }
        }
    }
    for (std::size_t o = 0; o < g.output_names.size(); ++o) {
        program.outputs.push_back({g.output_names[o], reg[g.output_nodes[o]]});
    }
    return program;
}

}  // namespace veach::procgen
