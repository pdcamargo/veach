#pragma once

// The toolbox's clouds (docs/specs/clouds/spec.md, ADR 0121 and its amendment): where the drawn clouds take the
// canonical weather from, and what falls under them. Visual tier: gameplay reads the weather where it is.

#include <veach/space/weather.hpp>

#include <veach/veach.hpp>

#include <cstdint>
#include <vector>

namespace veach::space {

class Weather;

/// Where the weather the clouds over body-fixed unit `up` show comes from: the weather's moving systems wind it into
/// spirals, lows cyclonically (a shield into a comma, bands into arms, tighter for tropical cyclones), highs gently the
/// other way. Turned about each system's center by up to a few radians at its center, nothing at its rim. The clouds'
/// maps sample the weather there, and so do the rain and snow particles, so they fall under the clouds drawn raining.
[[nodiscard]] math::dvec3 cloud_weather_place(const WeatherTick& w, const math::dvec3& up);

/// The cover of the sky seen from under a column: the weather's, closing where it rains (from 0.3 mm/h, overcast from
/// 3 mm/h), so the sky over hard rain is never blue between towers (visual tier). The renderer draws the closure as a
/// deck under the clouds (clouds.slang's rain_deck, the same thresholds on the map's rain); the towers above keep the
/// weather's cover.
[[nodiscard]] double cloud_drawn_cover(const WeatherSample& w);

/// Where the map around the camera samples the weather: texel by texel (row j, then column i), a grid of body-fixed
/// unit directions evenly over each texel of its focused square (render::cloud_square_warp) around `center` with axes
/// e1 and e2, `extent_m` a side, on a body of `radius_m`; texel k's are directions[starts[k]] up to starts[k + 1].
/// A texel's column is their mean.
struct CloudLocalSamples {
    std::vector<math::dvec3> directions;
    std::vector<std::uint32_t> starts;  ///< one per texel, and the end
};
[[nodiscard]] CloudLocalSamples cloud_local_samples(const math::dvec3& center, const math::dvec3& e1,
                                                    const math::dvec3& e2, double extent_m, double radius_m);
/// How many samples across texel column (or row) `texel` of the map around the camera takes: 2 near the camera, up to
/// 6 at the rim, where its texels are widest.
[[nodiscard]] std::uint32_t cloud_local_samples_across(std::uint32_t texel);

/// The top of the clouds drawn over a column, m above its ground: the weather's, raised to give cumuliform clouds room
/// to dome (at least 2 km times s_a). 0 where the weather has no cloud.
[[nodiscard]] double cloud_drawn_top(const WeatherSample& w, double s_a);

/// What falls under the clouds that are drawn, for the rain and snow particles: the weather at the clouds' place
/// (cloud_weather_place), nothing above the drawn tops, and the world's Clouds component (turned off or clear: nothing
/// falls; its precipitation, 0 to 1 as 1 - e^(-rate / 3), replaces the weather's rate).
[[nodiscard]] WeatherSample weather_under_clouds(const World& world, Weather& weather, std::uint32_t body,
                                                 const math::dvec3& position, double height, std::int64_t tick,
                                                 double s_a);

}  // namespace veach::space
