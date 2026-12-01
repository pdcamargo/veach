#pragma once

// Fog (ADR 0150, VCH-227): a layer of fog over the low ground, thick at the bottom and thinning above, broken into
// banks and patches, lit by the sun and the sky through the aerial-perspective volume (veach/atmosphere.slang), so
// every surface, the clouds, the particles, the water and the sky behind them fade into it alike. Its floor is an
// altitude, not the camera's: fog pools in valleys and over the sea and hills stand out of it, and walking uphill
// leaves it below. Visual tier (ADR 0043): nothing in the simulation reads it.
//
// What drives it is a FogSource the module that knows the weather sets (the space toolbox: thick at dawn, burning off
// by late morning, back at dusk, heavier in humid air and rain; its floor the valley floors around the camera);
// without one, the Fog component's own `amount` and `floor_m` do:
//
//   world.entity("fog").set(veach::Fog{.amount = 0.8f, .floor_m = 0.0f});   // a game making a foggy morning
//   world.entity("fog").set(veach::Fog{.enabled = false});                  // or none at all

#include <veach/core/math.hpp>
#include <veach/render/renderer.hpp>

#include <memory>
#include <optional>

namespace veach {

/// On any one entity: the fog's look. Scriptable. Without one, a module that knows the weather still drives the fog
/// with these defaults.
struct Fog {
    bool enabled = true;  ///< false: no fog whatever the weather
    /// How foggy, 0 to 1, replacing the source's (below 0: the source's; with no source, none).
    float amount = -1.0f;
    /// The layer's floor: an altitude (m) above the body's radius, or a flat world's ground (y = 0). Below -1e8: the
    /// source's (with no source, 0).
    float floor_m = -1.0e9f;
    float visibility_m = 200.0f;  ///< how far one sees at the floor when the amount is 1 (Koschmieder: 3.912 / density)
    float height_m = 35.0f;  ///< how fast it thins above the floor (m to a third), at an amount of 1; less when thinner
    float density = 1.0f;    ///< times the layer's density
    float mist = 0.65f;      ///< 0: an even layer; 1: broken into banks and clear gaps
    float mist_m = 180.0f;   ///< the banks' size (m)
    float haze = 1.0f;       ///< times the thin haze the fog leaves higher up (hundreds of meters)
    math::vec3 color{0.94f, 0.96f, 1.0f};  ///< what it scatters of the light it receives (its albedo)
    float glow = 0.6f;   ///< how much it glows toward the sun (forward scattering: 0 even, 0.9 a tight halo)
    float speed = 1.0f;  ///< how fast it follows the source, times this
};

/// What the fog is now around the camera, written by the module each fixed step (never write it). Scriptable.
struct FogState {
    float amount = 0.0f;   ///< 0 to 1
    float floor_m = 0.0f;  ///< the layer's floor, as Fog::floor_m
    bool started = false;  ///< false until the first step (or a jump) set it from the source
};

/// What the fog should be now, from whoever knows the weather.
struct FogInput {
    float amount = 0.0f;   ///< 0 to 1: the time of day and the weather's humidity, rain and fog
    float floor_m = 0.0f;  ///< the layer's floor (Fog::floor_m), anchored in the world (the valley floors around)
    /// The camera jumped (a teleport, a time skip) or the first step: take these values now instead of easing to them.
    bool jump = false;
};

/// Set on the FogSystem service by a module that knows the weather (the space toolbox). Called on the main thread once
/// per fixed step.
class FogSource {
public:
    virtual ~FogSource() = default;
    [[nodiscard]] virtual std::optional<FogInput> sample(const World& world) = 0;
};

/// The service the renderer module provides.
class FogSystem {
public:
    void set_source(std::shared_ptr<FogSource> source) { source_ = std::move(source); }
    [[nodiscard]] FogSource* source() const { return source_.get(); }

private:
    std::shared_ptr<FogSource> source_;
};

/// How a state moves toward an input over `seconds` (already times the speeds): the amount eases with a time constant
/// of 20 s, the floor follows within a few seconds; a jump takes the input. Pure.
[[nodiscard]] FogState step_fog(FogState state, const FogInput& input, double seconds);

}  // namespace veach

namespace veach::render {

/// The fog this frame (RenderWorld::emplace<FogFrame>, from the Fog component and its state), read into the SkyFrame's
/// fog block. Densities are per meter.
struct FogFrame {
    float density = 0.0f;    ///< extinction at the floor (1/m), the banks' mean
    float height_m = 30.0f;  ///< e-folding height above the floor
    float floor_m = 0.0f;    ///< altitude above the atmosphere's ground radius (or a flat world's y = 0)
    float mist = 0.0f;       ///< 0 to 1
    float mist_m = 180.0f;
    float haze = 0.0f;  ///< the thin haze's extinction at the floor (1/m)
    float haze_height_m = 400.0f;
    math::vec3 albedo{0.94f, 0.96f, 1.0f};
    float g = 0.6f;
};

/// The density a fog of `amount` (0 to 1) has at its floor for a Fog's settings, per meter; and its e-folding height.
/// a² x 3.912 / visibility, a = (amount - 0.05) / 0.95: none below 0.05 (a clear day), a morning amount of 0.45 sees
/// about 1.1 km, 0.2 about 8 km. Pure.
[[nodiscard]] FogFrame fog_frame(const Fog& settings, float amount, float floor_m);

/// The renderer's "fog" extractor: a FogFrame from the first Fog component and its state, its forced fields over the
/// state's; none when it is off or there is no fog to speak of.
[[nodiscard]] Extractor fog_extractor();

}  // namespace veach::render
