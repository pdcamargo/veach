#include <veach/script/script_functions.hpp>

#include <veach/core/suggest.hpp>

#include <algorithm>
#include <format>

namespace veach {

namespace {

bool valid_name(std::string_view name) {
    return !name.empty() && name.size() <= 64 && std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
    });
}

}  // namespace

Result<> ScriptFunctions::add(ScriptFunction function) {
    if (!valid_name(function.name)) {
        return make_error(ErrorCode::script_invalid_function,
                          std::format("script function name '{}' is not 1-64 of A-Z a-z 0-9 _ .", function.name),
                          "Use snake_case, prefixed with the module's area if it could clash (weather_at).");
    }
    if (!function.handler) {
        return make_error(ErrorCode::script_invalid_function,
                          std::format("script function '{}' has no handler", function.name));
    }
    if (find(function.name) != nullptr) {
        return make_error(ErrorCode::script_invalid_function,
                          std::format("a script function named '{}' already exists", function.name),
                          "Register it from one module only, or rename one of them.");
    }
    functions_.push_back(std::move(function));
    return {};
}

bool ScriptFunctions::remove(std::string_view name) {
    const auto it = std::ranges::find(functions_, name, &ScriptFunction::name);
    if (it == functions_.end()) {
        return false;
    }
    functions_.erase(it);
    return true;
}

const ScriptFunction* ScriptFunctions::find(std::string_view name) const {
    const auto it = std::ranges::find(functions_, name, &ScriptFunction::name);
    return it == functions_.end() ? nullptr : &*it;
}

Result<nlohmann::json> ScriptFunctions::call(std::string_view name, World& world,
                                             const nlohmann::json& arguments) const {
    const ScriptFunction* f = find(name);
    if (f == nullptr) {
        std::vector<std::string> names;
        for (const ScriptFunction& g : functions_) {
            names.push_back(g.name);
        }
        std::string hint = did_you_mean(name, names);
        if (hint.empty()) {
            std::string list;
            for (const std::string& n : names) {
                list += (list.empty() ? "" : ", ") + n;
            }
            hint = names.empty() ? "No module registered a script function in this app."
                                 : std::format("The registered functions are: {}.", list);
        }
        return make_error(ErrorCode::script_unknown_function, std::format("no script function '{}'", name),
                          std::move(hint));
    }
    try {
        return f->handler(world, arguments);
    } catch (const nlohmann::json::exception& e) {
        return make_error(ErrorCode::script_invalid_value,
                          std::format("veach.call('{}'): bad arguments: {}", name, e.what()),
                          "Check the argument names and types in the function's documentation.");
    }
}

}  // namespace veach
