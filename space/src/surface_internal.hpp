#pragma once

// Shared by surface.cpp (the legacy biome sets) and biome_terrain.cpp (biomes from data): the planet's palette
// colors, the role fallbacks of a layer library, the body's mean temperature.

#include <veach/core/suggest.hpp>
#include <veach/runtime/terrain_surface.hpp>
#include <veach/space/realization.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace veach::space::detail {

/// The palette color named `name` (vegetation, rock, sand, soil, snow, ice, salt, lava, regolith) of the body:
/// from its star and its address. Display data.
[[nodiscard]] math::vec3 palette_color(const StarSystem& system, const RealizedBody& body, std::string_view name);

/// A library layer for `role`, or the nearest it has by the toolbox's fixed preference list.
[[nodiscard]] std::optional<std::uint32_t> find_role(const TerrainLayerLibrary& library, std::string_view role);

/// The body's own B1 and atmosphere records, or null (the star has none). StarSystem::physics and atmospheres hold
/// one record per body from body 1, so body i's is at i - 1.
[[nodiscard]] inline const ::space::gen::BodyPhysics* physics_of(const StarSystem& system, const RealizedBody& body) {
    return body.index >= 1 && body.index - 1 < system.physics.size() ? &system.physics[body.index - 1] : nullptr;
}
[[nodiscard]] inline const ::space::gen::AtmosphereComposition* air_of(const StarSystem& system,
                                                                       const RealizedBody& body) {
    return body.index >= 1 && body.index - 1 < system.atmospheres.size() ? &system.atmospheres[body.index - 1]
                                                                         : nullptr;
}

/// The body's mean surface temperature, K: its atmosphere's, else its equilibrium temperature.
[[nodiscard]] double mean_temperature_k(const StarSystem& system, const RealizedBody& body);

/// " Did you mean 'X'?" to append to a message, or "".
[[nodiscard]] inline std::string suggestion(std::string_view needle, std::span<const std::string> candidates) {
    const std::string text = did_you_mean(needle, candidates);
    return text.empty() ? text : " " + text;
}

}  // namespace veach::space::detail
