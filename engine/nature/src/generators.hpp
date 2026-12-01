#pragma once

// The built-in generators (model.cpp registers them).

#include <veach/core/error.hpp>
#include <veach/nature/model.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>

namespace veach::nature::detail {

[[nodiscard]] Result<nlohmann::json> resolve_plant(const nlohmann::json& params);
[[nodiscard]] Result<Model> generate_plant(const nlohmann::json& resolved, std::uint64_t seed);
[[nodiscard]] Result<nlohmann::json> resolve_rock(const nlohmann::json& params);
[[nodiscard]] Result<Model> generate_rock(const nlohmann::json& resolved, std::uint64_t seed);
[[nodiscard]] Result<nlohmann::json> resolve_grass(const nlohmann::json& params);
[[nodiscard]] Result<Model> generate_grass(const nlohmann::json& resolved, std::uint64_t seed);
[[nodiscard]] Result<nlohmann::json> resolve_blades(const nlohmann::json& params);
[[nodiscard]] Result<Model> generate_blades(const nlohmann::json& resolved, std::uint64_t seed);
[[nodiscard]] Result<nlohmann::json> resolve_mushroom(const nlohmann::json& params);
[[nodiscard]] Result<Model> generate_mushroom(const nlohmann::json& resolved, std::uint64_t seed);

}  // namespace veach::nature::detail
