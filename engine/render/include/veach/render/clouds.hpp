#pragma once

// Volumetric clouds and the aurora (docs/specs/clouds/spec.md, VCH-186). The real-time renderer marches a layer of
// clouds in a shell around the sky's planet (the PlanetSky's, or the Sky's flat world's sphere under the camera): from
// the ground, inside a cloud, above a sea of clouds, from orbit and from far away (a 2D layer there), lit by the sky's
// suns and moons through the air and by the sky's ambient light, behind the air in front (aerial perspective) and in
// front of the sky, the stars and the aurora; the clouds shadow the ground and the sea and dim the sky's light under
// them.
//
// What the clouds are made of comes from a CloudFrame (RenderWorld::emplace<CloudFrame>): where the planet's axes are,
// the weather per place (coverage, kind, rain, storm and heights, from maps over the whole body and around the camera)
// and how far the wind has carried the shapes. The renderer's own "clouds" extractor makes one from the Clouds
// component alone (the same weather everywhere); a module that knows the weather replaces it (the space toolbox, from
// the canonical weather, ADR 0112). How it looks is the Clouds and Aurora components' (veach/render/scene.hpp).
//
// Scale (ADR 0049): heights in the air and the formations' horizontal sizes follow s_a (CloudFrame::scale), so clouds
// keep their proportions at every body scale and never flatten into pancakes; the weather's pattern follows the body.

#include <veach/core/math.hpp>
#include <veach/render/renderer.hpp>
#include <veach/render/scene.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace veach::render {

/// The weather over one column of air, as the clouds read it (visual tier).
struct CloudColumn {
    float cover = 0.35f;     ///< 0 to 1
    float kind = 0.55f;      ///< 0 stratus, 0.5 cumulus, 1 cumulonimbus (cloud_kind)
    float rain = 0.0f;       ///< 0 to 1: how rain-bearing (cloud_rain)
    float storm = 0.0f;      ///< 0 to 1
    float base_m = 1000.0f;  ///< above the ground
    float top_m = 3500.0f;   ///< the highest tops above the ground
    /// Where this column's cloud texture comes from: the displacement (unit-sphere lengths, along the map axes east
    /// and north of cloud_map_axes) that winds it into the weather systems' spirals. A module that swirls its weather
    /// sets it so the shapes swirl with the cover; 0 elsewhere.
    float flow_east = 0.0f;
    float flow_north = 0.0f;
    float ground_m = 0.0f;  ///< the ground (or the sea over it) under the column, above the radius: what a forcing's
                            ///< heights are above
};

/// The axes a map column's flow is along at body-fixed unit `up`: east = (0, 1, 0) × up normalized ((1, 0, 0) at the
/// poles), north = up × east. clouds.slang uses the same.
void cloud_map_axes(const math::dvec3& up, math::dvec3& east, math::dvec3& north);

/// The clouds' kind (0 stratus, 0.5 cumulus, 1 cumulonimbus) from a weather's cover and its cloud type (0
/// stratiform to 1 cumulonimbus, ADR 0112): where nothing convects, broken cover reads as cumulus and stratocumulus and
/// a closed deck as stratus; convection raises it toward towers.
[[nodiscard]] float cloud_kind(float cover, float type);
/// How rain-bearing a column is (0 to 1) from its precipitation rate (mm/h): 1 - e^(-rate / 3).
[[nodiscard]] float cloud_rain(float precipitation_mm_h);

/// A map of the weather the clouds read: the whole body (a cube map, `faces` = 6) or a square around the camera in
/// the tangent plane at `center` (`faces` = 1). Texel (i, j) of a face is at (i + 0.5) / size, (j + 0.5) / size; a
/// square's texels crowd toward its center by `focus` (cloud_square_warp).
struct CloudWeatherMap {
    std::uint32_t size = 0;   ///< texels a side; 0: none
    std::uint32_t faces = 0;  ///< 6: a cube map (the RHI's face order: +X, -X, +Y, -Y, +Z, -Z); 1: a square
    /// size² × faces columns, face by face, row j then column i.
    std::shared_ptr<const std::vector<CloudColumn>> columns;
    std::uint64_t key = 0;  ///< a changed key re-uploads it
    // The square's place (faces = 1): body-fixed unit direction of its center, tangent axes, and its side (m).
    math::dvec3 center{0.0, 1.0, 0.0};
    math::dvec3 e1{1.0, 0.0, 0.0};
    math::dvec3 e2{0.0, 0.0, 1.0};
    double extent_m = 0.0;
    /// faces = 1: how much finer than even the texels are at the center (1 + focus times), coarser toward the rim
    /// (1 + focus times): the weather's storms, a few km wide, resolved around the camera on a map that still reaches
    /// the clouds' horizon. 0: even.
    double focus = 0.0;
};

/// A focused square map's texture coordinate (-1..1 across it) of a place at `x` (-1..1: its distance from the
/// center along an axis over half the side), and the inverse: x (1 + focus) / (1 + focus |x|), so texels near the
/// center are (1 + focus) times finer than even ones. clouds.slang's twin reads the map.
[[nodiscard]] double cloud_square_warp(double x, double focus);
[[nodiscard]] double cloud_square_unwarp(double u, double focus);

/// A region where the weather the clouds show is replaced (a creator's or a test's choice, such as the space toolbox's
/// WeatherOverride), blended over the maps' weather by `weight` and toward the region's rim. Visual tier.
struct CloudForcing {
    CloudColumn column;  ///< cover, kind, rain; base_m and top_m above the ground there (flow and ground unused)
    math::dvec3 center{0.0, 1.0, 0.0};  ///< body-fixed unit direction of the region's center
    double radius_m = 0.0;              ///< 0: the whole body
    double edge_m = 0.0;                ///< the blend's width inside the rim
    float weight = 1.0f;                ///< 0 to 1
};
inline constexpr std::size_t max_cloud_forcings = 4;

/// The body-fixed unit direction of a cube map texel (face in the RHI's order, s and t in -1..1 across it): what the
/// map's columns are sampled at.
[[nodiscard]] math::dvec3 cloud_cube_direction(std::uint32_t face, double s, double t);
/// The body-fixed unit direction of a square map's texel center (i, j).
[[nodiscard]] math::dvec3 cloud_square_direction(const CloudWeatherMap& map, double radius_m, std::uint32_t i,
                                                 std::uint32_t j);

/// What the clouds are this frame (RenderWorld::emplace<CloudFrame>).
struct CloudFrame {
    Clouds look;    ///< the Clouds component's (or its defaults)
    Aurora aurora;  ///< the Aurora component's, with a module's data filled in where it says "the module's"
    float aurora_intensity = 0.0f;             ///< resolved: 0 is none
    float aurora_activity = 0.4f;              ///< resolved
    math::dvec3 magnetic_pole{0.0, 1.0, 0.0};  ///< body-fixed unit direction of the north magnetic pole
    /// Rotation: body-fixed axes into render space's (identity for the Sky's flat world, whose "body" is render space
    /// with +Y up).
    math::dmat3 render_from_body{1.0};
    /// The camera in the body-fixed frame, m from the center. For the Sky's flat world: its world position with the
    /// sphere's radius added to y (the sphere's center is straight below it).
    math::dvec3 camera_body{0.0};
    float scale = 1.0f;     ///< s_a: heights in the air and the formations' horizontal sizes, times this
    CloudColumn uniform;    ///< the weather where no map reaches
    CloudWeatherMap cube;   ///< the whole body (optional)
    CloudWeatherMap local;  ///< around the camera (optional), finer
    /// How far the wind has carried the cloud shapes, body-fixed m (accumulated, any length: the renderer wraps it).
    math::dvec3 drift_m{0.0};
    math::vec3 wind{0.0f};  ///< the wind at the clouds' height near the camera, body-fixed m/s (shear, reprojection)
    double time_s = 0.0;    ///< simulated seconds: the shapes evolve and boil with it
    float frame_s = 1.0f / 60.0f;  ///< simulated seconds since the last frame (RenderTime.delta): the drift's motion
    /// Regions of forced weather, applied in order over the maps' (at most max_cloud_forcings), before the Clouds
    /// component's own overrides.
    std::vector<CloudForcing> forced;
};

/// Accumulates the wind's displacement of the cloud shapes tick by tick (deterministic: the same ticks and winds give
/// the same drift on every machine, and a recording replays it). A jump of more than an hour restarts from zero.
class CloudDrift {
public:
    /// Moves the drift to `tick` (1/60 s ticks) under `wind` (m/s, body-fixed), and returns it.
    const math::dvec3& advance(std::int64_t tick, const math::dvec3& wind);
    [[nodiscard]] const math::dvec3& drift() const { return drift_; }

private:
    math::dvec3 drift_{0.0};
    std::int64_t tick_ = 0;
    bool started_ = false;
};

/// The wind of the Clouds component (m/s, in the axes of a frame whose north is -Z and up is +Y, as the Sky's), or
/// nullopt when it says "the weather's".
[[nodiscard]] std::optional<math::dvec3> cloud_component_wind(const Clouds& look);

/// The renderer's own "clouds" extractor: a CloudFrame from the Clouds and Aurora components when a world has one
/// (the same weather everywhere, the Sky's flat world or the PlanetSky's planet without axes).
[[nodiscard]] Extractor cloud_extractor();

/// Where the cloud shadow map lies (the tangent plane at the camera's footpoint) and what the sky's shading reads
/// (SkyFrame's cloud block, veach/atmosphere.slang's cloud_light).
struct CloudShadowInfo {
    bool active = false;
    math::vec3 center{0.0f};  ///< the footpoint, relative to the camera, render space, m
    math::vec3 u{1.0f, 0.0f, 0.0f};
    math::vec3 v{0.0f, 0.0f, 1.0f};
    math::vec3 up{0.0f, 1.0f, 0.0f};
    float extent_m = 0.0f;      ///< the near level's side
    float far_extent_m = 0.0f;  ///< the far level's side
    float strength = 1.0f;
    float top_m = 0.0f;  ///< the cloud layer's highest top above the radius: air above it is in sunlight
    rhi::DescriptorHandle
        map;  ///< rg16_float: x = transmittance toward the main light, y = the sky's light let through
};

/// The cloud shadow map's side for a camera `altitude_m` above a body of `radius_m`, with cloud tops at `top_m`: a
/// few tens of kilometers near the ground (times s_a), the visible disk from orbit: the far level's (the near level
/// is cloud_shadow_near_extent).
[[nodiscard]] double cloud_shadow_extent(double radius_m, double altitude_m, double top_m, double scale);
/// The near level's side: 50 km times s_a, never more than the far level's.
[[nodiscard]] double cloud_shadow_near_extent(double far_extent_m, double scale);

}  // namespace veach::render
