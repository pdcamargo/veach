#pragma once

// Scene components (docs/specs/first-real-scene/spec.md): what gameplay writes
// to put a glTF scene, lights, the sky and photo mode into the world.
// The renderer reads them only during extraction (ADR 0020).

#include <veach/core/ids.hpp>
#include <veach/core/math.hpp>

#include <cstdint>
#include <string>

namespace veach {

/// Spawns the glTF scene at `path` as children of this entity: one per node, with Transform, MeshInstance and
/// lights (ADR 0011). Changing the path respawns them; removing the component despawns them. Scriptable.
struct SceneInstance {
    std::string path;
};

/// A node of an imported scene that has a mesh. Written by SceneInstance; not Scriptable.
struct MeshInstance {
    AssetId scene;
    std::uint32_t node = 0;
};

/// Draws a mesh made at run time (render::MeshStore, docs/specs/runtime-meshes/spec.md) at the entity's
/// FrameTransform, with the materials the mesh was submitted with. The store owns the mesh: removing this component
/// does not free it, and a removed mesh draws nothing. Not Scriptable.
struct RuntimeMeshInstance {
    AssetId mesh;
};

/// Shines down the entity's −Z (ADR 0036). Illuminance in lux. Light sizes (angle, radius) give soft shadows in photo
/// mode. In the real-time renderer the two brightest directional lights cast cascaded shadow maps whose penumbrae
/// follow `angle` (SunShadows); every other light is punctual and unshadowed. Scriptable.
struct DirectionalLight {
    math::vec3 color{1.0f};
    float illuminance = 1.0f;
    float angle = 0.0f;  ///< apparent angular diameter, radians (the sun: 0.0093); 0 = a point
};

/// Intensity in candela. Scriptable.
struct PointLight {
    math::vec3 color{1.0f};
    float intensity = 1.0f;
    float radius = 0.0f;  ///< meters: a sphere emitting the same intensity; 0 = a point
};

/// Intensity in candela, cone angles in radians (KHR_lights_punctual falloff). Shines down −Z. Scriptable.
struct SpotLight {
    math::vec3 color{1.0f};
    float intensity = 1.0f;
    float inner_angle = 0.0f;
    float outer_angle = 0.7853982f;
    float radius = 0.0f;  ///< meters, as PointLight's
};

/// The environment (docs/specs/physical-sky/spec.md, ADR 0038). On any one entity; none means the defaults.
enum class SkyMode : std::uint8_t {
    physical,  ///< Hillaire's atmosphere: sky light, the sun, aerial perspective
    constant,  ///< `color` in every direction
    none,      ///< black (indoor test scenes)
};

struct Sky {
    SkyMode mode = SkyMode::physical;
    math::vec3 color{0.0f};             ///< constant mode: radiance, nits
    bool drives_sun = true;             ///< physical: the sky's sun replaces the scene's directional lights
    float time_of_day = 12.0f;          ///< hours, local solar time
    float latitude = 45.0f;             ///< degrees
    float day_of_year = 172.0f;         ///< 1..365 (172: the June solstice)
    float north = 0.0f;                 ///< radians: north is -Z turned by this about +Y
    float sun_illuminance = 128000.0f;  ///< lux at the top of the atmosphere
    float ground_albedo = 0.3f;
    float rayleigh = 1.0f;  ///< density multipliers of the Earth defaults
    float mie = 1.0f;
    float ozone = 1.0f;
    float mie_g = 0.8f;
    bool aerial_perspective = true;
};

/// The creator's settings for the space backdrop: the stars, the galactic band and the nebulae beyond every body
/// (docs/specs/space-backdrop/spec.md, ADR 0091). On any one entity; none means the defaults. A module that knows
/// where the camera is in its universe gives the backdrop its content (a star system's, from its address);
/// `seed` makes one here for scenes without such a module. Scriptable.
///
/// Physically a sunlit planet in view makes the stars invisible (they are 13 to 20 stops darker). The backdrop is
/// exposed on its own: `exposure_compensation` stops above its physical brightness in deep space (EV100 -4), and
/// following the camera's exposure only by `exposure_follow`, so it stays visible next to a lit planet. The sky in
/// front hides that boost where it outshines the backdrop both in the world and in the image: whole under a black
/// sky and the faint air around a planet's limb, gone under a day sky (starless), back in twilight with the
/// brightest stars first (docs/specs/space-backdrop/spec.md, "The sky in front hides the boost").
struct SpaceBackdrop {
    std::uint32_t seed = 0;              ///< nonzero: a backdrop from this seed (scenes with no module providing one)
    bool visible = true;                 ///< false hides any backdrop
    float exposure_compensation = 4.0f;  ///< stops above physical at EV100 -4
    float exposure_follow = 0.1f;        ///< 0..1: how much a brighter camera exposure dims it (1: physical)
};

/// On a camera entity: photo mode (ADR 0041). The camera's view is path traced by the reference path tracer and
/// accumulates while nothing changes; moving the camera or changing the scene restarts it. Needs hardware ray
/// tracing. Scriptable.
struct PhotoMode {
    std::uint32_t samples_per_frame = 1;
    std::uint32_t max_bounces = 8;
};

/// On a camera entity: anti-aliasing in the real-time renderer (ADR 0061, docs/specs/temporal-aa/spec.md). Without
/// it, temporal anti-aliasing is on: the projection is jittered by a sub-pixel offset each frame and each pixel blends
/// with its reprojected history. Photo mode never uses it. Visual only. Scriptable.
struct AntiAliasing {
    bool temporal = true;  ///< false: no jitter and no history, each frame's image alone (a debug and test view)
};

/// How a camera's RenderScale picks the internal resolution.
enum class RenderScaleMode : std::uint8_t {
    fixed,    ///< always `scale`
    dynamic,  ///< starts at `scale`, then moves between `min_scale` and `max_scale` to hold `target_ms` of GPU time
};

/// On a camera entity: the real-time renderer shades the scene at a share of the output resolution and temporal AA
/// upsamples it to the output with its jittered history (ADR 0130, docs/specs/render-scale/spec.md); everything after
/// the resolve (the space backdrop, the clouds' composite, bloom, the display transform) and the overlays (the HUD's
/// text) stay at the output's resolution. `scale` is per axis: 0.75 shades 56% of the pixels. Dynamic mode adjusts it
/// to the GPU's frame time, in steps of 2.5%, with a dead band and a settling time so it does not pump; it adapts only
/// while the frame is presented to a window (headless runs keep `scale`, so they stay reproducible). On a high-DPI
/// window the scale never exceeds `max_pixels_per_point` rendered pixels per window point (a 2x Retina window: 0.75);
/// it never exceeds 1 (no supersampling). Without temporal AA (or in photo mode) the scale is 1. Without the component
/// a camera has these defaults: native resolution, capped on high-DPI windows. Visual only. Scriptable.
struct RenderScale {
    RenderScaleMode mode = RenderScaleMode::fixed;
    float scale = 1.0f;                 ///< fixed: the scale; dynamic: where it starts. 0.25 to 1 per axis
    float min_scale = 0.5f;             ///< dynamic: the lowest it goes
    float max_scale = 1.0f;             ///< dynamic: the highest it goes
    float target_ms = 16.6f;            ///< dynamic: the GPU frame time to hold (16.6 for 60 fps, 11.1 for 90)
    float max_pixels_per_point = 1.5f;  ///< the cap on high-DPI windows; 0: none
};

/// On a camera entity: how open its surroundings are to the sky (ADR 0082 rule 5, ADR 0091). Air and surfaces nearer
/// than `reach` receive the sky's light times `visibility`, rising to all of it at twice the reach: caves and
/// interiors get no aerial-perspective haze and less of the sky's ambient light, and both return through openings.
/// Gameplay or a module writes it (physics::sky_visibility measures it with ray casts; an interior may set it
/// outright); without it the camera is in the open. Visual only: nothing in the simulation reads it. Scriptable.
struct SkyVisibility {
    float visibility = 1.0f;  ///< 0..1: the fraction of the sky the surroundings leave open
    float reach = 0.0f;       ///< meters from the camera; 0: no enclosure
};

/// On a camera entity: how the real-time renderer occludes the sky's ambient light (never direct light). Screen-space
/// ambient occlusion (ADR 0096) darkens creases, overhangs and walls within `radius`; the large-scale sky occlusion
/// (docs/specs/sky-occlusion/spec.md) takes out the sky the scene hides from each surface within `sky_distance` of the
/// camera (the buildings across a street, a cave's ceiling, a hole's walls), puts the surroundings' bounce in its
/// place, and dims the ground's bounce where the surroundings are in shadow. On by default: a camera without it uses
/// these values. Distances are meters in the world and never follow scale. Visual only. Scriptable.
struct AmbientOcclusion {
    bool enabled = true;     ///< false turns both off
    float radius = 1.5f;     ///< meters: how far an occluder darkens a surface in screen space
    float intensity = 1.0f;  ///< scales the screen-space darkening (the power on the visible fraction); 0 turns it off
    float sky_distance =
        200.0f;  ///< meters from the camera where the large-scale occlusion has faded out; 0 turns it off
};

/// On a drawn entity (a rock, a trunk, a prop): a soft seam where it meets another blending surface at nearly the same
/// depth (the terrain, another rock) instead of a hard intersection line (VCH-177, MeshBlend-like). The real-time
/// renderer mixes the two surfaces' shading across a noise-broken band `width_m` wide; the narrower of two widths wins.
/// The terrain always blends. Visual only. Scriptable.
struct MeshBlend {
    float width_m = 0.35f;  ///< meters; 0 keeps a hard seam
};

/// On a drawn entity: how much the frame's wind bends it (VCH-181): 0 rigid, 1 a tree, 2 to 4 grass. Procedural plants
/// bend branch by branch (their branch hierarchy, ADR 0117), other meshes as a whole by height. Visual only (colliders
/// never move). Scriptable.
struct Sway {
    float response = 1.0f;
};

/// On a camera entity: screen-space contact shadows (VCH-178), a short march toward each shadowing sun through the
/// depth buffer for what the shadow cascades are too coarse to show (grass blades, pebbles, a boot on the ground,
/// crevices, far terrain whose cascade texels are meters wide), multiplied into the sun's shadow. On by default.
/// Visual only. Scriptable.
struct ContactShadows {
    bool enabled = true;
    float length_m = 0.6f;      ///< how far toward the sun the march looks, meters (scaled up with distance)
    float thickness_m = 0.25f;  ///< how thick a depth-buffer occluder is assumed to be
    float intensity = 1.0f;     ///< 0..1: how dark a contact shadow gets
};

/// On a camera entity: the real-time renderer's bloom (docs/specs/bloom/spec.md), the glare of a lens or an eye: a
/// share of every pixel's light spread around it, wider the brighter, so a cave's opening, the sun's disk, glints and a
/// lit limb read as light instead of flat white. Threshold-free and energy-conserving: what the glow spreads it takes
/// from the pixel. `radius` is a fraction of the image height, so it looks the same at every resolution. Most of the
/// glow stays close (`falloff`, the eye's glare core), and a source far brighter than white glows as one
/// `source_max_stops` over it, so the sun and a moon wear a tight glow, not a ring a third of the frame wide. On by
/// default: a camera without it uses these values; photo mode never blooms. Visual only. Scriptable.
struct Bloom {
    float intensity = 0.04f;  ///< 0..1: the share of each pixel's light the glow spreads; 0 turns it off
    float radius = 0.12f;     ///< the widest blur, as a fraction of the image height
    /// Each octave of distance carries 2^-falloff of the glow of the octave inside it: 1 is a 1/r^3 glare (the eye's
    /// core within a few degrees), 0 equal energy per octave (1/r^2, ADR 0099's wide glow).
    float falloff = 1.0f;
    /// A pixel more than this many stops over white glows as one this bright; 0: no limit.
    float source_max_stops = 8.0f;
};

/// How far auto-exposure adapts to darkness (docs/specs/dark-adaptation/spec.md).
enum class DarkAdaptationMode : std::uint8_t {
    limited,  ///< as an eye: dark scenes stay darker than mid grey, and dim light loses its color to a blue grey
    full,     ///< as a long exposure: every scene is brought to mid grey (the behavior before this setting)
};

/// On a camera entity: how dark a dark scene looks under auto-exposure (docs/specs/dark-adaptation/spec.md, ADR 0107).
/// An eye does not bring a moonlit night up to daylight: below `knee_ev100` the adapted exposure follows only part of
/// each stop the scene loses (`strength`), so a night, a cave or a dim interior shows darker than mid grey (at most
/// `max_stops` darker); a small bright area it looks at (a crescent beside a planet-lit moon) sets its exposure more
/// than a light meter lets it; and below about 5 nits each pixel shifts toward what rods see (`mesopic`): reds go
/// dark, blues pale, colors grey. `full` adapts like a camera on a long exposure, as before this setting. Without it a
/// camera has these defaults; a fixed exposure (no auto-exposure) and photo mode ignore it. Visual only. Scriptable.
struct DarkAdaptation {
    DarkAdaptationMode mode = DarkAdaptationMode::limited;
    float knee_ev100 = 8.0f;  ///< adapted EV100 below which adaptation falls short (8: a dim room, about 30 nits)
    float strength = 0.4f;    ///< 0..1: the share of each stop below the knee the image keeps darker
    float max_stops = 4.5f;   ///< the most it keeps the image darker than full adaptation (stops)
    float mesopic = 1.0f;     ///< 0..1: how much of the rods' look (desaturated, blue-shifted) dim pixels take
    /// An eye adapts to a bright area it looks at (a crescent, an opening) where a light meter averages it away: the
    /// brightest (1 - highlight_percent) of the metered pixels are kept unclipped, darkening the exposure by at most
    /// highlight_max_pull stops (ADR 0082's highlight term over a smaller area, with a longer reach).
    float highlight_percent = 0.9995f;
    float highlight_max_pull = 2.0f;
};

/// What a camera is in (ADR 0060's camera_medium, docs/specs/water/spec.md): what underwater rendering (VCH-155) and
/// the air's effects read. RenderView::medium.
enum class Medium : std::uint8_t {
    air,       ///< a body's air, or the default
    vacuum,    ///< above every atmosphere
    water,     ///< below a water surface
    interior,  ///< inside a sealed, dry volume: whatever is outside
};

/// On a camera entity: the camera is inside a sealed, dry volume (a base below the sea, a ship's cabin): its medium
/// is `interior` whatever water is outside (ADR 0106: sealed interiors stay dry, nothing floods). Gameplay sets and
/// removes it. Visual only: it changes how the camera's view is drawn, nothing in the simulation. Scriptable.
struct SealedInterior {
    bool sealed = true;  ///< false: as if it were not there
};

/// On any one entity: how the ocean looks (docs/specs/visual-ocean/spec.md, ADR 0116). Visual only: the canonical
/// sea (what floats and what physics reads) is not touched. None means the defaults. Scriptable.
struct OceanLook {
    float foam = 1.0f;        ///< whitecaps and surf foam, times this (0: none)
    float foam_decay = 4.0f;  ///< seconds foam lasts after the wave that made it
    float surf = 1.0f;        ///< the surf's breaking waves over shallow ground, times this (0: none)
    float swash = 1.0f;       ///< how far the swash runs up the beach, times this (0: none)
    float clarity = 1.0f;     ///< how far one sees into the water, times this
    float sediment = 1.0f;    ///< the shallows' suspended sediment, times this
    math::vec3 tint{1.0f};    ///< the water's own color (its backscatter), times this
    bool shore = true;        ///< bake the ground near the camera for the shore effects (false: none)
};

/// On any one entity: how lakes and rivers look (docs/guides/water.md, ADR 0149). Visual only: where the water is,
/// how deep and how fast it runs are the generator's. None means the defaults. Scriptable.
struct InlandWaterLook {
    bool enabled = true;    ///< draw lakes and rivers
    float clarity = 1.0f;   ///< how far one sees into the water, times this
    float ripples = 1.0f;   ///< the small waves on lakes and the current's ripples on rivers, times this
    float foam = 1.0f;      ///< foam where a river runs fast, times this (0: none)
    math::vec3 tint{1.0f};  ///< the water's own color, times this
};

/// On any one entity: the volumetric clouds (docs/specs/clouds/spec.md). With it the real-time renderer marches a
/// layer of clouds in a shell around the sky's planet (or under the Sky's flat world), lit by its suns and moons and
/// the sky, seen through the air, shadowing the ground. A module that knows the weather (the space toolbox, from the
/// canonical weather) gives the clouds their coverage, kind, rain and heights per place and the wind that moves them;
/// without one they follow the fields below everywhere. Each field below 0 means "the weather's" (or, with no
/// weather, the default named). Visual only. Scriptable.
struct Clouds {
    bool enabled = true;
    float coverage = -1.0f;        ///< 0 (clear) to 1 (overcast); < 0: the weather's (0.35 without weather)
    float coverage_bias = 0.0f;    ///< added to the weather's coverage (-1 to 1)
    float kind = -1.0f;            ///< 0 stratus, 0.5 cumulus, 1 cumulonimbus; < 0: the weather's (0.55)
    float precipitation = -1.0f;   ///< 0 to 1: rain-bearing (darker, lower, sagging bases); < 0: the weather's (0)
    float base = -1.0f;            ///< cloud base above the ground, m; < 0: the weather's (1,000 m × s_a)
    float thickness = -1.0f;       ///< base to the highest top, m; < 0: the weather's (2,500 m × s_a)
    float density = 1.0f;          ///< extinction, times this
    float shape_scale = 1.0f;      ///< the formations' horizontal size, times this (they follow s_a already)
    float cirrus = 0.3f;           ///< the high ice cloud sheet, 0 to 1
    float wind_speed = -1.0f;      ///< m/s at the clouds' height; < 0: the weather's (6 m/s)
    float wind_heading = 90.0f;    ///< degrees from north toward east, where the wind blows to (with wind_speed >= 0)
    bool shadows = true;           ///< cloud shadows on the ground and the sea (opt-out)
    float shadow_strength = 1.0f;  ///< 0 to 1
    float evolution = 1.0f;        ///< how fast the shapes form, boil and fade, times this
    float quality = 1.0f;          ///< march steps, times this (0.5 to 2)
    float rain_haze = 1.0f;        ///< the falling rain's haze in the air under raining clouds, times this (0: none)
};

/// On any one entity: the aurora (docs/specs/clouds/spec.md): light emitted 100 to 300 km up (times s_a) in ovals
/// around the planet's magnetic poles, in curtains that fold and ripple: green below, red above, a violet lower edge.
/// A module that knows the star's activity and the planet's field gives the defaults (the space toolbox does); the
/// fields below override them. Visual only. Scriptable.
struct Aurora {
    bool enabled = true;
    float intensity = -1.0f;      ///< brightness, times a bright display; < 0: the module's (0 without one)
    float activity = -1.0f;       ///< geomagnetic activity 0 (quiet) to 1 (a storm): brighter, ovals reach lower
                                  ///< latitudes; < 0: the module's (0.4)
    float oval_latitude = 67.0f;  ///< magnetic latitude of the ovals' center at quiet times, degrees
    float speed = 1.0f;           ///< how fast the curtains move, times this
    math::vec3 green{0.12f, 1.0f, 0.35f};  ///< the 557.7 nm emission's color
    math::vec3 red{1.0f, 0.12f, 0.25f};    ///< the 630 nm emission's color (high up)
};

/// On a camera entity: the sun shadows of the real-time renderer (docs/specs/sun-shadows/spec.md, ADR 0095). The
/// brightest directional lights (`suns` of them, at most two) cast cascaded shadow maps from the camera out to
/// `distance` meters, fading out over its last fifth; beyond it, and for every other light, geometry casts no shadow.
/// Distances are meters at every body scale. Without it a camera has these defaults. Photo mode traces its own
/// shadows and ignores it. Scriptable.
struct SunShadows {
    std::uint32_t suns = 2;           ///< 0 turns shadow maps off; at most 2 (ADR 0062)
    float distance = 1000.0f;         ///< meters from the camera where the last cascade ends
    std::uint32_t cascades = 4;       ///< 1 to 4, each four times the reach of the one before
    std::uint32_t resolution = 2048;  ///< texels per side of every cascade, 256 to 4096
};

}  // namespace veach
