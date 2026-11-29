#pragma once

// The planet lab's weather overlay (docs/specs/weather/spec.md, VCH-154): the canonical weather drawn over the home
// planet so it can be read from orbit, a debug view, not the weather's look (clouds and rain come later). Modes:
//
//   "all"            wind arrows at 10 m (colored by speed), precipitation and dust by kind, storms, system centers
//   "wind"           the arrows alone
//   "precipitation"  what falls (or blows) where, by kind; storms in magenta
//   "pressure"       the pressure anomaly per sim cell (reds below the mean, blues above) and the systems' centers
//
// Colors: wind calm blue → cyan → green → yellow → orange → red (0, 3, 6, 10, 15, 22+ m/s); rain blue, sleet light
// blue, snow white, acid rain lime, methane rain orange, methane snow peach, CO2 snow pale blue, dust tan, ash grey,
// storms magenta; lows red, highs blue, tropical cyclones magenta.

#include <veach/space/universe.hpp>
#include <veach/space/weather_module.hpp>

#include <veach/veach.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace planet_lab {

class WeatherOverlay {
public:
    /// Draws `mode` ("" for nothing) for the weather at `tick` on the home planet. Rebuilds the mesh when the mode,
    /// the terrain or the half-hour of the tick changes.
    void update(veach::World& world, const std::string& mode, std::int64_t tick, const veach::space::UniverseWorld& u,
                veach::space::Weather& weather);

private:
    veach::Entity entity_;
    veach::AssetId mesh_;
    std::vector<veach::AssetId> materials_;
    std::string key_;
};

/// The modes V cycles through, in order ("" is off).
[[nodiscard]] std::string next_weather_mode(const std::string& mode);

}  // namespace planet_lab
