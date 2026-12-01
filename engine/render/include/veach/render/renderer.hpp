#pragma once

// The renderer and the extraction boundary (ADR 0020).
//
// Renderer data (GPU resources, acceleration structures) lives outside the ECS.
// The Extract phase is the ONLY place ECS data crosses into the renderer:
// extractors read components and write RenderWorld. The Render phase builds a
// render graph (ADR 0029) from the registered features and submits it.
//
// Modules extend rendering without touching renderer internals:
//   auto& renderer = veach::services(world).get<veach::render::Renderer>();
//   renderer.add_extractor("spin", [](const veach::World& w, veach::render::RenderWorld& rw) {...});
//   renderer.add_feature(std::make_unique<MyFeature>());

#include <veach/asset/scene.hpp>
#include <veach/core/error.hpp>
#include <veach/core/math.hpp>
#include <veach/ecs/flecs.hpp>
#include <veach/ecs/frames.hpp>
#include <veach/ecs/transform.hpp>
#include <veach/render/atmosphere.hpp>
#include <veach/render/backdrop.hpp>
#include <veach/render/camera.hpp>
#include <veach/render/impostors.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/render/png.hpp>
#include <veach/render/readback.hpp>
#include <veach/render/reflected_light.hpp>
#include <veach/render/render_graph.hpp>
#include <veach/render/scene.hpp>
#include <veach/render/upload.hpp>
#include <veach/rhi/rhi.hpp>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace veach::render {

/// Spike SP-14 (VCH-090), throwaway (docs/research/spikes/sp-14-exposure-depth.md): histogram auto-exposure that stays
/// on the GPU, with pre-exposure (ADR 0063). A module's extractor sets RenderView::auto_exposure; without it the
/// camera's ev100 is used as before. EV values are EV100: luminance L (nits) meters to log2(L * 100 / 12.5).
struct AutoExposureSettings {
    float min_ev100 = -4.0f;  ///< the adapted exposure's range
    float max_ev100 = 18.0f;
    float histogram_min_ev = -8.0f;  ///< the histogram's range (128 bins); darker pixels are not metered
    float histogram_max_ev = 24.0f;
    float low_percent = 0.5f;  ///< the metered band of the sorted metered pixels: the darkest half is ignored
    float high_percent = 0.9f;
    float speed_to_bright = 3.0f;      ///< exponential adaptation toward a brighter scene (1/s)
    float speed_to_dark = 1.5f;        ///< and toward a darker one (1/s)
    float max_rate_to_bright = 15.0f;  ///< the most it moves per second (stops)
    float max_rate_to_dark = 6.0f;
    /// Stops added to the metered EV (positive = darker image). -1 shows the metered band near AgX's mid grey.
    float compensation = -1.0f;
    float highlight_percent = 0.99f;  ///< this percentile of the metered pixels is kept unclipped...
    float highlight_white = 16.0f;    ///< ...at or below this exposed luminance (AgX's white is 16.3)...
    /// ...darkening the metered exposure by at most this (stops). 2 with bloom (ADR 0099): an opening that clips reads
    /// as light through its glow, so a dark interior seen with it keeps 2 more stops than ADR 0082's 4.
    float highlight_max_pull = 2.0f;
    float delta_time = 1.0f / 60.0f;
    bool reset = false;      ///< snap to the metered exposure this frame
    bool clamp_fp16 = true;  ///< clamp pre-exposed radiance to the fp16 maximum (off only to show the overflow)
    bool report = false;     ///< log each frame's exposure and counters (a few frames late)
};

/// Where render space is this frame (ADR 0045, docs/specs/frames/spec.md). Everything in RenderWorld is relative to
/// `origin`, in the axes of `frame`: the primary camera's reference frame and its position there, rounded to a 64 m
/// grid (so static content keeps its matrices while the camera moves inside a cell, and a flat scene near the origin
/// renders exactly as it did in world space). The one absolute position here, for extractors that rebase their own
/// content (RenderSpaceMap); nothing on the GPU sees it.
struct RenderSpace {
    std::uint64_t frame = 0;  ///< the ReferenceFrame entity; 0 is the root world
    math::dvec3 origin{0.0};  ///< meters, in that frame
};

/// The render origin for a camera at `position` in its frame: the nearest point of the 64 m grid.
[[nodiscard]] math::dvec3 render_origin(const math::dvec3& position);

/// Puts poses from any frame into render space: their frame's pose in the render frame (composed in double through
/// the lowest common ancestor, once per frame and map), minus the origin, cast to float32. Build one per extraction.
class RenderSpaceMap {
public:
    RenderSpaceMap(const World& world, const RenderSpace& space);
    /// A point given in `frame`, in render space; nullopt if `frame` is not a live reference frame (or 0).
    [[nodiscard]] std::optional<math::vec3> point(std::uint64_t frame, const math::dvec3& p);
    /// A direction given in `frame`, in render space's axes.
    [[nodiscard]] std::optional<math::vec3> direction(std::uint64_t frame, const math::vec3& d);
    /// render space from local, for an entity's FrameTransform.
    [[nodiscard]] std::optional<math::mat4> matrix(const FrameTransform& pose);
    /// The rotation of `frame`'s axes in render space's (identity for the render frame itself).
    [[nodiscard]] std::optional<math::dmat3> rotation(std::uint64_t frame);

private:
    const FramePose* pose_of(std::uint64_t frame);
    World world_;
    RenderSpace space_;
    std::unordered_map<std::uint64_t, std::optional<FramePose>> poses_;
};

/// One camera's view of the frame, extracted from a Camera and its FrameTransform (docs/specs/render-views/spec.md).
/// Column-major matrices, reverse-Z, infinite far plane (ADR 0013), in render space (RenderSpace).
struct RenderView {
    math::mat4 view{1.0f};        ///< view from world
    math::mat4 projection{1.0f};  ///< clip from view
    math::mat4 view_projection{1.0f};
    math::mat4 inverse_view_projection{1.0f};
    math::vec3 position{0.0f};  ///< render space (relative to RenderWorld::space.origin)
    /// The body context (ADR 0045): the camera's height along `up` from its frame's origin (its y in a flat frame,
    /// its distance from the center in a radial one) and that up, in render space. Use these, not position.y.
    double height_in_frame = 0.0;
    math::vec3 up{0.0f, 1.0f, 0.0f};
    float near_plane = 0.1f;
    std::uint32_t width = 0;  ///< the target it was built for, pixels
    std::uint32_t height = 0;
    float exposure = 1.0f / 1.2f;         ///< 1 / (1.2 * 2^ev100)
    std::optional<PhotoMode> photo_mode;  ///< the camera's PhotoMode component, if it has one (ADR 0041)
    std::uint64_t camera = 0;             ///< the camera entity
    /// Spike SP-14 (VCH-090), throwaway: auto-exposure in the real-time renderer; `exposure` is then its first value.
    std::optional<AutoExposureSettings> auto_exposure;
    /// The camera's SkyVisibility (or the open sky): aerial perspective and the sky's ambient light near the camera.
    SkyVisibility sky_visibility;
    /// The camera's AmbientOcclusion (or its defaults: on).
    AmbientOcclusion ambient_occlusion;
    /// The camera's ContactShadows (or its defaults: on).
    ContactShadows contact_shadows;
    /// The camera's SunShadows (or the defaults): the real-time renderer's shadow maps (shadows.cpp).
    SunShadows shadows;
    /// The camera's Bloom (or the defaults); intensity 0 with a PhotoMode or VEACH_DISABLE_BLOOM=1.
    Bloom bloom;
    /// The camera's DarkAdaptation (or the defaults: limited); used only with `auto_exposure`.
    DarkAdaptation dark_adaptation;
    /// Temporal anti-aliasing (ADR 0061): on unless the camera's AntiAliasing turns it off, it has a PhotoMode, or
    /// VEACH_DISABLE_TAA=1 (the goldens). The matrices above are never jittered; the real-time renderer offsets its
    /// own projection by `jitter` (jittered_view_projection) and publishes motion without it.
    bool temporal_aa = false;
    math::vec2 jitter{0.0f};  ///< internal pixels (+x right, +y down), within half a pixel of the center; 0 without TAA
    /// The camera's RenderScale (or the defaults). Renderer::render resolves it into `render_scale`, `render_width` and
    /// `render_height` before features record: the internal resolution the real-time renderer shades at, upsampled to
    /// width x height by temporal AA (ADR 0130). Without temporal AA or with photo mode it is the output's.
    RenderScale render_scale_settings;
    float render_scale = 1.0f;
    std::uint32_t render_width = 0;  ///< 0 until resolved: then width
    std::uint32_t render_height = 0;
    /// What the camera is in (ADR 0060's camera_medium, docs/specs/water/spec.md). Extraction gives `interior` to a
    /// camera with a SealedInterior and `air` to the others; a module's extractor that knows the media refines it (the
    /// toolbox's ocean: `water` below its canonical surface). Underwater rendering (VCH-155) will read it.
    struct CameraMedium {
        Medium kind = Medium::air;
        std::uint64_t body = 0;  ///< the frame entity of the body whose air or water it is; 0: none
        float depth_m = 0.0f;    ///< water: how far below the surface over the camera (negative above it)
    } medium;
};

/// The sub-pixel offset of frame `frame` (ADR 0061): the Halton (2, 3) sequence of length 8, points 1 to 8, minus half
/// a pixel. Indexed by the frame counter, never by time, so a recording replays to the same images.
[[nodiscard]] math::vec2 taa_jitter(std::uint64_t frame, std::uint32_t period = 8);
/// The jitter sequence's length at a render scale: 8 at native resolution, 16 below it (each output pixel needs more
/// sample positions when fewer pixels are shaded, ADR 0130).
[[nodiscard]] std::uint32_t taa_jitter_period(float render_scale);

/// The internal resolution at `scale` of a width x height output: each side rounded to the nearest pixel, at least 1
/// and at most the output's.
[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> scaled_size(std::uint32_t width, std::uint32_t height,
                                                                  float scale);
/// The highest scale RenderScale allows on a window with `pixels_per_point` (1 headless or at 1x): `max_scale`
/// (dynamic) or 1, capped at max_pixels_per_point / pixels_per_point, never below the lowest.
[[nodiscard]] float render_scale_cap(const RenderScale& settings, float pixels_per_point);

/// Dynamic resolution's controller (ADR 0130), one per camera, fed the GPU time of each finished frame. After a change
/// it discards the samples of frames still in flight, then takes the median of the next few; over the target it steps
/// down, under 80% of it it steps up (more slowly), in between it holds. A step aims at 92% of the target assuming the
/// GPU time follows the pixel count, at most 10% down or 5% up, quantized to 2.5%.
struct DynamicScale {
    float scale = 0.0f;  ///< 0: not started
    std::uint32_t skip = 0;
    std::vector<double> samples;
    std::uint64_t camera = 0;
    int pending = 0;            ///< the last window's verdict: -1 down, +1 up, 0 hold; a step needs two in a row
    int last_step = 0;          ///< the direction of the last step
    std::uint32_t windows = 0;  ///< windows decided since the last step
};
inline constexpr float render_scale_step = 0.025f;
inline constexpr std::uint32_t dynamic_scale_latency = 3;  ///< samples discarded after a change (frames in flight)
inline constexpr std::uint32_t dynamic_scale_window = 20;  ///< samples a decision takes the median of
inline constexpr float dynamic_scale_raise_below = 0.7f;   ///< steps up while under this share of the target
/// Windows after a step before the opposite step (VCH-223: never alternating; about 4 s at 60 Hz). A step always
/// needs two windows in a row that agree.
inline constexpr std::uint32_t dynamic_scale_reverse_windows = 12;
inline constexpr float dynamic_scale_aim = 0.92f;  ///< a step aims at this share of the target
/// The scale for the next frame. `gpu_ms` is the last finished frame's (0 when unknown: no sample); `cap` is
/// render_scale_cap's.
[[nodiscard]] float next_dynamic_scale(DynamicScale& state, const RenderScale& settings, float cap, double gpu_ms);

/// What the primary view rendered at, for readouts and MCP (Renderer::render_scale_status).
struct RenderScaleStatus {
    RenderScaleMode mode = RenderScaleMode::fixed;
    float scale = 1.0f;
    std::uint32_t width = 0;  ///< internal resolution
    std::uint32_t height = 0;
    std::uint32_t output_width = 0;
    std::uint32_t output_height = 0;
    bool adapting = false;  ///< dynamic and presenting to a window (or VEACH_RENDER_SCALE_ADAPT=1)
};
/// `view_projection` moved by `jitter` pixels on a width x height target: what a pixel center sees in a jittered frame.
[[nodiscard]] math::mat4 jittered_view_projection(const math::mat4& view_projection, math::vec2 jitter,
                                                  std::uint32_t width, std::uint32_t height);

/// A mesh to draw this frame: an imported or runtime mesh (MeshStore), the material of each of its slots, and where
/// it is.
struct MeshDraw {
    AssetId mesh;
    std::vector<AssetId> materials;
    math::mat4 world{1.0f};
    std::uint64_t entity = 0;  ///< the entity it was extracted from: identifies the draw across frames
    /// Where the mesh's object origin is in a space shared by many draws, wrapped to a period the material knows
    /// (SurfaceInput::material_origin): procedural materials continue across meshes there. Terrain chunks give their
    /// origin in the body frame modulo 65,536 m (docs/specs/terrain-materials/spec.md).
    math::vec3 material_origin{0.0f};
    /// How many whole periods material_origin was wrapped by, per axis: the unwrapped origin is material_wraps *
    /// period + material_origin (SurfaceInput::material_wraps). Terrain chunks: the body-frame position for far
    /// terrain's per-pixel layer weights (ADR 0104).
    std::array<std::int16_t, 3> material_wraps{};
    /// A dithered cross-fade (terrain LOD swaps, ADR 0104). 0: drawn whole. In (0, 1]: drawn where a per-pixel noise,
    /// new every frame, is below it (appearing); in [-1, 0): where the noise is at or above its magnitude
    /// (disappearing). A draw at d and its replacement at -d cover each pixel exactly once between them. Shadows take
    /// the appearing draw from d = 0.5 on and the disappearing one before; photo mode skips disappearing draws.
    float dissolve = 0.0f;
    /// How much the frame's wind (RenderWorld::wind) bends it (VCH-181): 0 rigid, 1 a tree, more for grass. Meshes with
    /// branch data (RuntimeMesh::deform) bend branch by branch; others as a whole, by height.
    float wind_response = 0.0f;
    /// MeshBlend (VCH-177): the width in meters of the soft seam where it meets another blending surface (terrain,
    /// rocks); 0 keeps a hard intersection.
    float blend_m = 0.0f;
    /// The ground (terrain chunks): what snapping instance batches sit on (InstanceBatch::snap) and what mesh blending
    /// always blends.
    bool ground = false;
};

/// The wind the frame's vegetation bends in (VCH-181): one velocity near the camera, set by a module's extractor from
/// the simulation's wind (the toolbox: the canonical weather, ADR 0112). Visual only.
struct SceneWind {
    math::vec3 velocity{0.0f};  ///< render space, m/s at plant height
    /// Seconds of simulated time, for the sway's phase (wrapped to wind_period_s on the GPU, so no jump).
    double time_s = 0.0;
};

/// The period the wind's sway repeats over: every sway frequency is a whole multiple of 2 pi / it.
inline constexpr double wind_period_s = 600.0;

/// One instance of an InstanceBatch (48 bytes, as shaders/instance_batches.slang reads it).
struct BatchInstance {
    math::vec3 position{0.0f};                    ///< batch space, m
    float scale = 1.0f;                           ///< uniform
    math::vec4 rotation{0.0f, 0.0f, 0.0f, 1.0f};  ///< a unit quaternion, x y z w
    std::uint32_t id = 0;  ///< any stable key's low bits: temporal AA's surface id and the sway's phase derive from it
    std::uint32_t flags = 0;  ///< batch_instance_hidden
    float weight = 1.0f;      ///< a grass tile (docs/specs/grass/spec.md): the share of its blades that grow
    /// How far its data's ground lies above its origin along the batch's up, m (InstanceBatch::ground: the ground it
    /// was placed on, which a coarser drawn ground differs from).
    float ground_m = 0.0f;
};
static_assert(sizeof(BatchInstance) == 48);
/// BatchInstance::flags: not drawn (a promoted or removed instance whose slot is kept).
inline constexpr std::uint32_t batch_instance_hidden = 1u;

/// What an InstanceBatch draws: its instances, uploaded once and kept on the GPU while some batch names them.
struct BatchData {
    std::vector<BatchInstance> instances;
    float min_scale = 1.0f;  ///< the smallest and largest BatchInstance::scale (LOD ranges)
    float max_scale = 1.0f;
    /// A sphere around every instance's mesh, batch space (center, radius): batches wholly outside their distance
    /// window write no records.
    math::vec4 bounds{0.0f, 0.0f, 0.0f, 1e30f};
};

/// The most LODs an InstanceBatch picks from.
inline constexpr std::uint32_t batch_max_lods = 6;

/// Many copies of one model drawn without an entity or a CPU record each (VCH-159, the scatter's path; VCH-139's
/// bulk-instance path): the instances live on the GPU, and every frame a compute pass writes their InstanceRecords into
/// the GPU scene, picking each one's LOD by its distance and cross-fading LODs, and the batch's distance window, with
/// the terrain's dither (ADR 0104). Culling, the visibility buffer, shadows, shading and temporal AA then treat them
/// as any instance.
struct InstanceBatch {
    std::shared_ptr<const BatchData> data;
    /// The model's LOD meshes, finest first (MeshStore or cooked); each draws with its own materials (RuntimeMesh's).
    std::array<AssetId, batch_max_lods> lods{};
    std::uint32_t lod_count = 0;
    /// Materials per slot for every LOD; empty: each LOD mesh's own (RuntimeMesh::materials).
    std::vector<AssetId> materials;
    /// Camera distance (m, for an instance of scale 1; scaled by each instance's) where LOD k hands over to k + 1.
    std::array<float, batch_max_lods> lod_end_m{};
    /// The camera distances it is drawn between; it dithers in past `visible_from_m` and out before `visible_to_m`
    /// over `fade_band` of the distance.
    float visible_from_m = 0.0f;
    float visible_to_m = 1e30f;
    float fade_band = 0.12f;     ///< the fraction of a distance an LOD or window cross-fade spans
    math::mat4 world{1.0f};      ///< batch space to render space (a rotation and a translation)
    std::uint64_t key = 0;       ///< stable across frames: last frame's transform for motion vectors
    float wind_response = 0.0f;  ///< MeshDraw::wind_response
    float wind_reach_m = 0.0f;   ///< the sway fades out toward this camera distance (0: no sway)
    float wind_phase_s = 0.0f;   ///< the batch origin's offset in the sway's phase, so gusts roll across the land
    float blend_m = 0.0f;        ///< MeshDraw::blend_m
    /// Sit every instance on the ground as drawn (MeshDraw::ground) near the camera, instead of where its data puts it:
    /// visual-tier cover over terrain chunks that are coarser than the surface its placement read.
    bool snap = false;
    /// Follow the ground as drawn (trees, rocks: ADR 0141): near the camera each instance moves by how far the drawn
    /// ground (the ground map) is from the ground its data stood it on (BatchInstance::ground_m), within -2 and +0.5 m;
    /// past the map, where coarser terrain chunks sit up to about a thousandth of the distance off the surface, it
    /// goes down by that much so it never floats. Visual only: its data and colliders stay where placement put them.
    bool ground = false;
    /// Beyond this camera distance (m) an instance's shadow comes from its next coarser LOD, drawn into the shadow maps
    /// alone (ADR 0133): a far cascade's texels are coarser than the difference. 0: shadows from the LOD the camera
    /// sees.
    float shadow_lod_m = 0.0f;
    /// Grass tiles (docs/specs/grass/spec.md): scales each tile's share of growing blades (BatchInstance::weight).
    float grass_density = 1.0f;
};

/// The ground map snapping batches sit on (InstanceBatch::snap): the ground draws near the camera seen from above,
/// depth only, ground_map_texels texels over ground_map_half_m on each side of `center`, which is the camera's position
/// moved onto a grid of whole texels anchored near the camera (ADR 0133), so a camera that moves by a fraction of a
/// texel never changes where the ground's texels are, nor any clump's height.
struct GroundMapFit {
    math::vec3 center{0.0f};  ///< render space
    math::vec3 up{0.0f, 1.0f, 0.0f};
    math::vec3 e1{1.0f, 0.0f, 0.0f};  ///< the map's x axis
    math::vec3 e2{0.0f, 0.0f, 1.0f};  ///< its y axis
};
inline constexpr std::uint32_t ground_map_texels = 640;
inline constexpr float ground_map_half_m = 160.0f;
/// The ground map around a camera at `position` (render space) with `up`, render space's origin being `origin` in the
/// frame (double).
[[nodiscard]] GroundMapFit fit_ground_map(const math::vec3& position, const math::vec3& up, const math::dvec3& origin);

/// A punctual light this frame (ADR 0036). `radiance` is color x intensity (lux or candela).
struct RenderLight {
    LightKind kind = LightKind::point;
    math::vec3 position{0.0f};
    math::vec3 direction{0.0f, 0.0f, -1.0f};
    math::vec3 radiance{0.0f};
    float cos_inner = 1.0f;
    float cos_outer = 0.0f;
    float size = 0.0f;  ///< sphere radius (point, spot), angular radius (directional); 0 = punctual (ADR 0036)
    /// A directional light that is sun `sky_sun` of the frame's PlanetSky (ADR 0102): the real-time shading takes its
    /// illuminance from that sun at the top of the air and applies, at each lit point, the air's transmittance toward
    /// it, the planet's shadow and the eclipses there, so a moon is lit while the camera is in the night. `radiance` is
    /// what reaches the camera (photo mode, and which lights cast shadow maps). -1: none.
    std::int32_t sky_sun = -1;
    /// Light reflected by body `reflected` of ResolvedSky::reflected (ADR 0102), added by resolve_reflected_light:
    /// the real-time shading evaluates its phase, distance and direction at each lit point; `radiance` is its value at
    /// the camera. -1: none.
    std::int32_t reflected = -1;
};

/// The frame's sky (ADR 0038), resolved by extraction from the Sky component (or its defaults) and the lights.
struct ResolvedSky {
    SkyMode mode = SkyMode::physical;
    Sky settings;
    math::vec3 sun_direction{0.0f, 1.0f, 0.0f};  ///< toward the sun
    float sun_illuminance_top = 128000.0f;       ///< lux at the top of the atmosphere
    /// A planet's sky (ADR 0063), set by a module's extractor; replaces the Sky's atmosphere in the real-time
    /// renderer when `mode` is physical.
    std::optional<PlanetSky> planet;
    /// Spike SP-14 (VCH-090), throwaway: a starfield, in planet mode or with mode none.
    std::optional<Starfield> stars;
    /// The space backdrop (ADR 0091): drawn behind the sky when set and `backdrop_settings.visible`. From the
    /// SpaceBackdrop component's seed, or a module's extractor (which sets its orientation every frame).
    std::optional<Backdrop> backdrop;
    SpaceBackdrop backdrop_settings;  ///< the first SpaceBackdrop in entity order, or the defaults
    /// Bodies that reflect a sun's light onto others (ADR 0102), from a module's extractor; any number.
    std::vector<ReflectedBody> reflectors;
    /// The ones this frame lights with (at most max_reflected_lights), chosen by resolve_reflected_light.
    std::vector<ReflectedBody> reflected;
};

/// A body pressing the grass this frame (runtime's GrassInteractor, docs/specs/grass/spec.md): blades within its
/// radius bend away from it into the trample map, which recovers over a few seconds once it has passed.
struct GrassInteraction {
    math::vec3 position{0.0f};  ///< render space
    float radius_m = 0.6f;      ///< how far around it blades bend
    float strength = 1.0f;      ///< 1 lays them nearly flat
    float reach_m = 1.0f;       ///< it presses while its position is at most this far above the ground
    /// A craft's downwash: pushes outward over a wide disc, more the lower it hovers, rather than a footprint.
    bool downwash = false;
};

/// Renderer-owned snapshot of what to draw this frame. Rebuilt by extraction every frame.
class RenderWorld {
public:
    std::uint64_t frame = 0;
    std::uint32_t target_width = 0;  ///< pixels: the primary window's drawable, or its Window size headless
    std::uint32_t target_height = 0;
    std::uint32_t window_count = 0;
    float pixels_per_point = 1.0f;       ///< the primary window's drawable pixels per point (2 on a Retina display)
    RenderSpace space;                   ///< where render space is; every position below is relative to it
    std::vector<RenderView> views;       ///< active cameras, in entity-id order; the first is the primary view
    std::vector<MeshDraw> meshes;        ///< in entity-id order
    std::vector<InstanceBatch> batches;  ///< instances without entities (the scatter), drawn after `meshes`
    SceneWind wind;                      ///< what swaying draws bend in
    std::vector<GrassInteraction> grass_bodies;  ///< what flattens the grass this frame (the trample map)
    /// Models to bake into impostor atlases (ADR 0149): the renderer bakes those not yet submitted, a few a frame.
    std::vector<ImpostorBake> impostor_bakes;
    std::vector<RenderLight> lights;
    ResolvedSky sky;
    /// The MeshStore's meshes and materials this frame (runtime meshes in `meshes` name them by id).
    std::shared_ptr<const RuntimeAssets> runtime_assets;

    /// Per-frame data extracted by modules, one value per type.
    template <class T>
    T& emplace(T value = {}) {
        auto holder = std::make_shared<T>(std::move(value));
        T& ref = *holder;
        data_[std::type_index(typeid(T))] = std::move(holder);
        return ref;
    }
    template <class T>
    [[nodiscard]] const T* get() const {
        const auto it = data_.find(std::type_index(typeid(T)));
        return it == data_.end() ? nullptr : static_cast<const T*>(it->second.get());
    }

private:
    std::unordered_map<std::type_index, std::shared_ptr<void>> data_;
};

/// Runs after every extractor (Renderer::extract; ADR 0102): picks the reflected light of the frame from
/// `sky.reflectors` (the sky's planet, if it is one, and the brightest other at the camera; at most
/// max_reflected_lights), adds a directional RenderLight for each (its `reflected` index; its radiance at the camera,
/// through the planet's air), and scatters the others' light in the planet's sky as extra suns without a disk when it
/// is at least reflected_sky_threshold of the brightest direct light at the camera (moonlight in a night sky). In
/// daylight inside a planet's air (every reflected light under that share of the sun at the camera) it adds none.
void resolve_reflected_light(RenderWorld& world);

using Extractor = std::function<void(const World& world, RenderWorld& out)>;

/// Named resources of this frame's graph that features share (ADR 0060's frame blackboard). The real-time renderer
/// (ADR 0093) publishes "visibility" (rg32_uint: instance, meshlet << 7 | triangle), "depth" (depth32_float,
/// reverse-Z, jittered with temporal AA), "motion" (rg16_float: previous minus current position, in UV, without the
/// jitter) and "hdr_color" (rgba16_float: exposed radiance before the display transform, after temporal AA and the
/// space backdrop). Features recorded after it read and write them like any graph resource.
class FrameBlackboard {
public:
    void set(std::string name, GraphResource resource) { entries_[std::move(name)] = resource; }
    [[nodiscard]] std::optional<GraphResource> get(std::string_view name) const {
        const auto it = entries_.find(name);
        return it == entries_.end() ? std::nullopt : std::optional<GraphResource>(it->second);
    }

private:
    std::map<std::string, GraphResource, std::less<>> entries_;
};

class RenderFeature;

/// visibility.x of a pixel a forward surface drew in the transparent stage: this bit, and its surface id in the low 24
/// bits (temporal AA tells surfaces apart by it; an instance index never reaches this bit).
inline constexpr std::uint32_t forward_surface_bit = 0x80000000u;
/// A forward surface's 24-bit id from a stable key (an entity, a hash): the same every frame.
[[nodiscard]] std::uint32_t forward_surface_id(std::uint64_t key);

/// The clouds as composited into the scene (ADR 0132), at their own reduced resolution: what draws after them reads
/// them to be hidden where a cloud is nearer.
struct CloudLayer {
    GraphResource color;  ///< rgba16_float: the clouds' pre-exposed radiance (premultiplied) and their opacity
    GraphResource
        distance;  ///< rgba32_float: x their opacity-weighted distance along the unjittered ray (m; 1e8: none)
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

/// Where the sky's clouds are composited inside the transparent stage (ADR 0132): features whose transparent_order()
/// is below this draw before them (surfaces that write depth: water), the others after (what blends without writing
/// depth: particles, which read TransparentStage::clouds).
inline constexpr int transparent_order_after_sky = 50;

/// ADR 0060's transparent stage, as built (ADR 0110): the frame's targets after opaque shading and before temporal AA,
/// handed to every feature's record_transparent. What a feature draws here writes depth, motion and a surface id like
/// opaque geometry, so temporal AA treats it as a surface (water, glass, particles). Draw with `view_projection`
/// (jittered), test and write `depth` (reverse-Z, greater_equal), write pre-exposed radiance (alpha 1) into color
/// target 0, motion (previous minus current UV, without the jitter: realtime_visibility.slang's motion_of) into 1 and
/// {forward_surface_bit | id, 0} into 2.
struct TransparentStage {
    const RenderView* view = nullptr;
    /// The clouds, once composited into `radiance` (ADR 0132): present for the features at or after
    /// transparent_order_after_sky when the sky has clouds.
    std::optional<CloudLayer> clouds;
    math::mat4 view_projection{1.0f};           ///< jittered: what this frame's pixels see
    math::mat4 previous_view_projection{1.0f};  ///< last frame's without jitter, in this frame's render space
    math::vec2 jitter_uv{0.0f};                 ///< this frame's jitter in UV: subtract it from the current position
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    GraphResource radiance;    ///< rgba16_float, pre-exposed radiance: color target 0
    GraphResource motion;      ///< rg16_float: color target 1
    GraphResource visibility;  ///< rg32_uint: color target 2
    GraphResource depth;       ///< depth32_float, reverse-Z
    /// The opaque image (rgba16_float) and its depth (r32_float) before the stage, sampled, for refraction and depth
    /// fades: present when any feature's reads_opaque_copy() is true.
    std::optional<GraphResource> opaque_radiance;
    std::optional<GraphResource> opaque_depth;
    /// The lighting the shade pass uses: the SkyFrame (ADR 0038), the lights (LightRecord), the sun shadow maps
    /// (ShadowFrame), and with auto-exposure its state (the pre-exposure is element 0's y).
    rhi::BufferHandle sky;
    rhi::BufferHandle lights;
    std::uint32_t light_count = 0;
    rhi::BufferHandle shadows;
    std::optional<GraphResource> exposure_state;
    std::function<void(PassBuilder&)> read_lighting;  ///< declares every read the lighting above needs
};

/// What a feature gets each frame.
struct FrameContext {
    rhi::Device& device;
    const RenderWorld& world;
    GraphResource scene_color;  ///< rgba8_unorm; cleared to the background color by the renderer first
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    const RenderView* view = nullptr;  ///< the primary view, or null when no camera is active
    /// GPU-to-CPU readback that never stalls (VCH-073): results arrive readbacks->latency() frames later. Never null
    /// inside Renderer::render().
    ReadbackQueue* readbacks = nullptr;
    /// Upload memory for this frame's texture updates (render::upload_texture, VCH-076); never null in a frame.
    UploadRing* uploads = nullptr;
    /// This frame's shared resources (FrameBlackboard); never null in a frame.
    FrameBlackboard* blackboard = nullptr;
    /// The prepared features in registration order (overlays included): the real-time renderer calls their stage
    /// hooks.
    std::span<RenderFeature* const> features;
};

/// The frame's target size: the primary window's, or 1280x720 when nothing says otherwise.
[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> target_size(const RenderWorld& world);

/// A unit of rendering contributed by a module: creates its GPU resources once
/// and records passes into each frame's graph.
class RenderFeature {
public:
    virtual ~RenderFeature() = default;
    [[nodiscard]] virtual std::string_view name() const = 0;
    /// Called once before the first frame. A failure disables the feature (and is logged).
    [[nodiscard]] virtual Result<> prepare(rhi::Device& device) = 0;
    virtual void record(RenderGraph& graph, const FrameContext& frame) = 0;
    /// The transparent stage (TransparentStage): called by the real-time renderer inside its own record, after opaque
    /// shading, for every prepared feature in registration order (so possibly before this feature's record() of the
    /// same frame). Photo mode has no stage.
    virtual void record_transparent(RenderGraph& /*graph*/, const FrameContext& /*frame*/,
                                    const TransparentStage& /*stage*/) {}
    /// True to get TransparentStage::opaque_radiance and opaque_depth (a copy each frame).
    [[nodiscard]] virtual bool reads_opaque_copy() const { return false; }
    /// Where in the transparent stage record_transparent is called: lower first, then registration order. Surfaces
    /// that write depth (water, 0) come before what blends over them without writing it (particles, 100); the clouds
    /// are composited between the two, at transparent_order_after_sky (ADR 0132).
    [[nodiscard]] virtual int transparent_order() const { return 0; }
    /// True for an overlay: Renderer::render records overlays' record() after every other feature's (each group in
    /// registration order), so what it draws into FrameContext::scene_color lands over the finished, display-referred
    /// frame whatever order the features were added in (the text overlay, render/text.hpp). An overlay must not
    /// write anything a later feature reads.
    [[nodiscard]] virtual bool overlay() const { return false; }
};

inline constexpr rhi::Format scene_color_format = rhi::Format::rgba8_unorm;
inline constexpr std::array<float, 4> background_color{0.05f, 0.05f, 0.08f, 1.0f};

class Renderer {
public:
    explicit Renderer(rhi::Device& device);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&) = delete;
    Renderer& operator=(Renderer&&) = delete;

    void add_extractor(std::string name, Extractor extractor);
    void add_feature(std::unique_ptr<RenderFeature> feature);
    /// The swapchain to present into (windowed runs). Headless runs have none.
    void set_surface(rhi::SurfaceId surface, std::uint32_t width, std::uint32_t height);
    /// Capture the next rendered frame's scene color to a PNG file.
    void request_screenshot(std::filesystem::path path);
    /// Capture the next rendered frame's scene color and hand it to `done` (after the GPU finished it).
    using CaptureCallback = std::function<void(Result<Image>)>;
    void request_capture(CaptureCallback done);

    /// Extract phase: rebuilds RenderWorld by running every extractor in registration order.
    void extract(const World& world);
    /// Render phase: builds, compiles and submits the frame's render graph.
    void render();

    [[nodiscard]] const RenderWorld& render_world() const { return render_world_; }
    /// The first feature of type T, or null.
    template <class T>
    [[nodiscard]] T* feature() {
        for (const auto& f : features_) {
            if (auto* typed = dynamic_cast<T*>(f.get())) {
                return typed;
            }
        }
        return nullptr;
    }
    [[nodiscard]] rhi::Device& device() { return device_; }
    /// Meshes and materials made at run time (also the engine's MeshStore service).
    [[nodiscard]] MeshStore& meshes() { return meshes_; }
    /// Non-blocking readback of this frame's GPU buffers (also FrameContext::readbacks).
    [[nodiscard]] ReadbackQueue& readbacks() { return readbacks_; }
    /// The upload ring features get as FrameContext::uploads.
    [[nodiscard]] UploadRing& uploads() { return uploads_; }
    /// The last compiled graph, as text (RenderGraph::describe()).
    [[nodiscard]] const std::string& last_graph() const { return last_graph_; }
    /// Milliseconds the last render() spent blocked on the GPU: a free frame slot and the next drawable.
    [[nodiscard]] double last_wait_ms() const { return last_wait_ms_; }
    /// The primary view's render scale in the last render() (RenderScale, ADR 0130).
    [[nodiscard]] const RenderScaleStatus& render_scale_status() const { return render_scale_status_; }

private:
    struct NamedExtractor {
        std::string name;
        Extractor fn;
    };

    Result<> ensure_targets(std::uint32_t width, std::uint32_t height);
    Result<> ensure_present_pipeline();
    void finish_capture(std::uint32_t width, std::uint32_t height);

    rhi::Device& device_;
    MeshStore meshes_;
    RenderWorld render_world_;
    std::vector<NamedExtractor> extractors_;
    std::vector<std::unique_ptr<RenderFeature>> features_;
    std::vector<bool> prepared_;  ///< per feature: true = ready, false = disabled
    bool features_prepared_ = false;
    TransientPool pool_;
    ReadbackQueue readbacks_;
    double last_wait_ms_ = 0.0;
    UploadRing uploads_;  ///< its buffer is made on first use

    rhi::TextureHandle scene_color_;
    rhi::ResourceState scene_color_state_ = rhi::ResourceState::undefined;
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;

    rhi::SurfaceId surface_;
    std::uint32_t surface_width_ = 0;
    std::uint32_t surface_height_ = 0;
    rhi::PipelineHandle present_pipeline_;
    rhi::SamplerHandle present_sampler_;

    CaptureCallback capture_;
    rhi::BufferHandle readback_;
    std::uint64_t readback_size_ = 0;

    std::string last_graph_;

    /// VEACH_GPU_TIMINGS=samples[,warmup]: after `warmup` frames (default 120), log the median GPU ms of every pass
    /// over `samples` frames as one `gpu_timings {json}` line (docs/guides/profiling.md).
    struct TimingReport {
        std::uint32_t samples = 0;
        std::uint32_t warmup = 120;
        std::uint64_t last_frame = 0;
        std::map<std::string, std::vector<double>> passes;
        std::vector<double> totals;
        std::vector<double> frames;  ///< the command buffers' GPU spans (Device::last_frame_gpu_ms)
    };
    std::optional<TimingReport> timing_report_;
    /// VEACH_GPU_PASS_CSV=path: every completed frame's GPU ms per pass, one `frame,pass,gpu_ms` row each (worst
    /// frames of a pass that runs every few frames, which medians and means hide).
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> pass_csv_{nullptr, &std::fclose};
    std::uint64_t pass_csv_frame_ = 0;
    void collect_timings();
    DynamicScale dynamic_scale_;
    RenderScaleStatus render_scale_status_;
    void resolve_render_scale();
};

/// Registers the Extract and Render phase systems. Requires a Renderer service.
struct RenderModule {
    explicit RenderModule(World& world);
};

}  // namespace veach::render
