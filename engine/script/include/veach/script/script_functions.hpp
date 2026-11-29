#pragma once

// Functions modules give Luau scripts (docs/specs/scripting-luau-api-v0/spec.md, VCH-154): read-only queries a
// script calls by name with a table of arguments, `veach.call("weather_at", { body = "b1", latitude = 12 })`, and
// gets a table back. The arguments and the result cross as JSON values, so a module can register the same handler
// as an MCP tool (veach/runtime/mcp_tools.hpp) and agents and scripts share one API. The engine provides one registry
// per world as a service before any module is imported:
//
//   auto added = veach::services(world).get<veach::ScriptFunctions>().add({
//       .name = "health_of",
//       .description = "The health of an entity.",
//       .handler = [](veach::World& w, const nlohmann::json& args) -> veach::Result<nlohmann::json> {
//           return nlohmann::json{{"health", 3}};
//       },
//   });
//
// Handlers run inside the calling script's invocation, on the main thread. They must not write the world (a script's
// writes are a transaction, ADR 0007, and a handler's would escape it) and must be deterministic: scripts run in
// recordings and replays. Luau tables become JSON objects (string keys) or arrays (keys 1..n), vectors become
// [x, y, z], and JSON comes back the same way (null as nil).

#include <veach/core/error.hpp>
#include <veach/ecs/flecs.hpp>

#include <nlohmann/json.hpp>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace veach {

using ScriptFunctionHandler = std::function<Result<nlohmann::json>(World& world, const nlohmann::json& arguments)>;

struct ScriptFunction {
    std::string name;  ///< unique, 1-64 of [A-Za-z0-9_.]; snake_case
    std::string description;
    ScriptFunctionHandler handler;
};

/// The registry. A service: `veach::services(world).get<veach::ScriptFunctions>()`.
class ScriptFunctions {
public:
    /// Adds a function. Fails with script.invalid_function (bad name, no handler, or a name already taken); nothing
    /// is added then.
    [[nodiscard]] Result<> add(ScriptFunction function);
    /// Removes a function; returns whether it was there.
    bool remove(std::string_view name);

    [[nodiscard]] const ScriptFunction* find(std::string_view name) const;
    /// In registration order.
    [[nodiscard]] std::span<const ScriptFunction> functions() const { return functions_; }

    /// Runs a function's handler: script.unknown_function (with a did-you-mean) if `name` is not registered. A
    /// handler that throws nlohmann::json::exception fails with script.invalid_value.
    [[nodiscard]] Result<nlohmann::json> call(std::string_view name, World& world,
                                              const nlohmann::json& arguments) const;

    void clear() { functions_.clear(); }

private:
    std::vector<ScriptFunction> functions_;
};

}  // namespace veach
