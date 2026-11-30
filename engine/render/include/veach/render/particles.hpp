#pragma once

// Particles (docs/specs/particles/spec.md, ADR 0119, guide: docs/guides/particles.md). The components a game puts on
// an entity to make it emit (ParticleEmitter and its optional friends), and the GPU side that simulates and draws
// them: the ParticleRenderer feature, fed each frame a render::ParticleFrame by the ParticleModule's extractor
// (veach/runtime/particles.hpp). The components are registered (reflected, Scriptable) by that module, which the
// engine imports with the renderer, so every app can use them from C++, Luau and MCP alike (ADR 0113).
//
//   world.entity("exhaust").child_of(craft)
//       .set(veach::Transform{.translation = {0.0, -1.2, 0.0}})
//       .set(veach::ParticleEmitter{.rate = 400.0f, .velocity = {0.0f, -30.0f, 0.0f}, .spread = 0.15f})
//       .set(veach::ParticleLook{.blend = veach::ParticleBlend::additive, .emissive = 4000.0f});
//
// The emitter's particles live in its entity's reference frame (FrameTransform::frame), as float offsets from an
// anchor that follows the emitter, and reach render space through one camera-relative matrix per emitter each frame
// (ADR 0045, 0085): a puff of dust on a planet stays put on the ground while the planet turns and the render origin
// moves. GPU particles are visual (ADR 0043): nothing reads them back into the simulation. An emitter with
// `simulation = cpu` is simulated by the module in the fixed step (replay tier) and only drawn here.

#include <veach/core/math.hpp>
#include <veach/render/renderer.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace veach {

/// Where an emitter's particles start, in its local space.
enum class ParticleShape : std::uint8_t {
    point,   ///< at the emitter's origin
    sphere,  ///< inside a sphere of radius extent.x
    box,     ///< inside a box of half extents `extent`
    disc,    ///< on a disc of radius extent.x in the local XZ plane
    /// On the surfaces the camera sees inside the box of half extents `extent`, facing up (local +Y) by at least
    /// half: a point of the box carried along the camera's ray onto the depth buffer, kept if it lands in the box.
    /// Where rain lands (WeatherSplashes), dust is kicked. GPU only (a CPU emitter spawns in the box).
    surface,
};

/// The axes an emitter's shape, velocity and wrap box are in.
enum class ParticleAxes : std::uint8_t {
    entity,  ///< the entity's rotation and scale (an exhaust follows its nozzle)
    frame,   ///< its reference frame's axes (a box that does not turn with the camera)
    up,      ///< +Y along veach::up at the emitter, X and Z level: down is down anywhere on a planet (rain)
};

/// Who moves an emitter's particles.
enum class ParticleSimulation : std::uint8_t {
    gpu,  ///< the GPU, every rendered frame (visual tier: never read by gameplay)
    cpu,  ///< the module, every fixed step (replay tier: the same run gives the same particles; gameplay may read them)
};

/// Makes an entity emit particles. Scriptable. Needs a Transform (the emitter's pose); everything else is optional:
/// ParticleForces (default: gravity only), ParticleCollision (default: none), ParticleLook (default: small lit grey
/// puffs). Changing `capacity`, `simulation` or `seed` starts the emitter over.
struct ParticleEmitter {
    bool enabled = true;  ///< false stops spawning; particles alive keep living
    ParticleSimulation simulation = ParticleSimulation::gpu;
    std::uint32_t capacity = 4096;  ///< the most particles alive at once (GPU memory: about 120 bytes each)
    float rate = 100.0f;            ///< particles per second while enabled
    ParticleShape shape = ParticleShape::point;
    ParticleAxes axes = ParticleAxes::entity;
    math::vec3 extent{0.5f};        ///< m: the shape's radius (x) or half extents
    math::vec3 velocity{0.0f};      ///< m/s at birth, in the emitter's local axes
    float spread = 0.0f;            ///< radians: the velocity's direction is random within this cone around it
    float speed_jitter = 0.0f;      ///< the speed varies by up to this fraction either way
    float inherit_velocity = 0.0f;  ///< the fraction of the emitter's own velocity a particle starts with
    float lifetime = 2.0f;          ///< s
    float lifetime_jitter = 0.0f;   ///< the lifetime varies by up to this fraction either way
    /// Box only: particles that leave the box around the emitter's current pose come back in on the other side, so a
    /// box that follows the camera is filled everywhere the camera goes (rain, snow, the streaks of speed).
    bool wrap = false;
    std::uint32_t seed = 0;  ///< the hash's key: two emitters with the same seed spawn alike
};

/// What pushes an emitter's particles. Scriptable. Without it: gravity only.
struct ParticleForces {
    float gravity = 1.0f;           ///< × the gravity at the emitter (the physics gravity hook, else 9.81 m/s² down)
    math::vec3 acceleration{0.0f};  ///< m/s², more, in the emitter frame's axes
    float drag = 0.0f;              ///< 1/s: how fast a particle takes the air's velocity
    float wind = 1.0f;              ///< × the wind at the emitter (veach::WindSampler) the drag pulls toward
    float turbulence = 0.0f;        ///< m/s²: a smooth random push, swirling
    float turbulence_scale = 1.0f;  ///< m: the swirls' size
};

/// What a particle does when it meets the depth buffer (GPU particles; the opaque scene as this frame drew it, so a
/// particle off screen meets nothing). Scriptable.
enum class ParticleCollide : std::uint8_t { none, bounce, stick, die };
struct ParticleCollision {
    ParticleCollide mode = ParticleCollide::bounce;
    float restitution = 0.3f;  ///< bounce: the share of the normal speed kept
    float friction = 0.3f;     ///< bounce: the share of the tangent speed lost per bounce
    float thickness = 0.5f;    ///< m: how far behind the depth buffer a particle still counts as touching it
};

enum class ParticleBlend : std::uint8_t {
    alpha,     ///< covers what is behind it (dust, smoke, snow, spray); sorted back to front
    additive,  ///< adds light (sparks, exhaust, streaks); never sorted
};
enum class ParticleFacing : std::uint8_t {
    camera,    ///< a disc facing the camera
    velocity,  ///< a streak along the particle's motion relative to the camera (rain, sparks, speed lines)
};

/// How an emitter's particles look. Scriptable. Colors and sizes are three keys over a particle's life (birth, `mid`,
/// death), linear in between.
struct ParticleLook {
    ParticleBlend blend = ParticleBlend::alpha;
    ParticleFacing facing = ParticleFacing::camera;
    float size_start = 0.2f;  ///< m, across
    float size_mid = 0.3f;
    float size_end = 0.4f;
    float size_jitter = 0.0f;      ///< each particle's size varies by up to this fraction either way
    math::vec3 color_start{0.6f};  ///< linear albedo (lit) and emission color
    math::vec3 color_mid{0.6f};
    math::vec3 color_end{0.6f};
    float alpha_start = 0.0f;  ///< coverage, 0 to 1
    float alpha_mid = 0.6f;
    float alpha_end = 0.0f;
    float mid = 0.3f;       ///< where in a particle's life the mid keys are, 0 to 1
    float emissive = 0.0f;  ///< nits of emission at color 1
    float lit = 1.0f;       ///< 0: emission only; 1: lit by the sun, the sky's ambient light and the air
    bool shadows = true;    ///< receive the sun's shadow (one lookup per particle)
    float softness = 0.5f;  ///< m: fade where the particle nears the opaque surface behind it (0: hard)
    float stretch = 0.02f;  ///< velocity facing: the streak is this many seconds of relative motion long
    /// Velocity facing: the share of the camera's motion the streak counts, 0 to 1. 1 streaks the motion relative to
    /// the camera (speed lines, sparks flying past); 0 the particle's own, in the world (rain and snow fall along
    /// their path however the camera moves or swings around).
    float camera_motion = 1.0f;
    float hardness = 0.0f;  ///< the disc's edge: 0 soft (a puff), 1 hard (a spark)
    bool sort = true;       ///< alpha: draw back to front
};

/// A one-shot: spawns `count` particles from the entity's ParticleEmitter on the next frame, then the module removes
/// it. Scriptable: `entity:set(c.ParticleBurst, { count = 200 })` from Luau or set_component over MCP.
struct ParticleBurst {
    std::uint32_t count = 0;
};

/// What an emitter is doing, written by the module each fixed step (never write it). Scriptable. GPU counts arrive
/// a few frames late (the renderer's readback, ADR 0089).
struct ParticleStats {
    std::uint32_t alive = 0;
    std::uint32_t spawned = 0;  ///< since the emitter started (wraps at 2^32)
};

}  // namespace veach

namespace veach::render {

/// One particle as the GPU keeps it (Particle in shaders/particles.slang), and as the CPU path simulates it.
struct ParticleState {
    math::vec3 position{0.0f};  ///< simulation space, m
    float age = 0.0f;           ///< s
    math::vec3 velocity{0.0f};  ///< simulation axes, m/s
    float lifetime = 1.0f;      ///< s
    std::uint32_t seed = 0;
    std::uint32_t flags = 0;  ///< 1: newborn (GPU), 2: stuck
    float size = 1.0f;        ///< × the size curve
    float step = 0.0f;        ///< newborn (GPU): the seconds left of the frame it was born in
};
static_assert(sizeof(ParticleState) == 48);

/// One emitter's frame, filled by the ParticleModule's extractor. Positions and directions are in the emitter's
/// simulation space: its reference frame's axes, relative to `anchor_offset`'s anchor.
struct ParticleEmitterFrame {
    std::uint64_t key = 0;         ///< stable across frames: the GPU state is kept per key
    std::uint64_t generation = 0;  ///< a change starts the emitter over (its particles are dropped)
    ParticleEmitter emitter;
    ParticleForces forces;
    std::optional<ParticleCollision> collision;
    ParticleLook look;
    std::uint32_t spawn = 0;                   ///< particles to spawn this frame
    std::uint64_t spawned = 0;                 ///< spawned before this frame (the hash's counter)
    float dt = 0.0f;                           ///< s of simulation this frame (0: drawn only)
    float time = 0.0f;                         ///< s since the emitter started (turbulence)
    math::mat4 render_from_sim{1.0f};          ///< camera-relative: computed in double, then cast
    math::vec3 rebase{0.0f};                   ///< added to every particle this frame: the anchor moved by minus this
    math::mat4 sim_from_local{1.0f};           ///< the emitter's pose now
    math::mat4 previous_sim_from_local{1.0f};  ///< ...and one frame ago: births spread along the path between
    math::vec3 emitter_velocity{0.0f};         ///< sim axes, m/s
    math::vec3 camera_velocity{0.0f};  ///< render axes, m/s: streaks stretch along motion relative to the camera
    math::vec3 gravity{0.0f};          ///< sim axes, m/s², × ParticleForces::gravity, plus its acceleration
    math::vec3 wind{0.0f};             ///< sim axes, m/s, × ParticleForces::wind
    bool cpu = false;                  ///< the particles below replace the GPU's simulation
    /// CPU emitters: the particles to draw, in simulation space.
    std::shared_ptr<const std::vector<ParticleState>> cpu_particles;
};

/// Every emitter in view this frame, nearest last (the order they blend in). From RenderWorld::emplace.
struct ParticleFrame {
    std::vector<ParticleEmitterFrame> emitters;
};

/// What the GPU reported about an emitter, `ReadbackQueue::latency()` frames late.
struct ParticleCounts {
    std::uint32_t alive = 0;
    std::uint64_t frame = 0;  ///< the device frame it was counted in
};

/// The particle feature (ADR 0119): per emitter, a spawn and an update kernel over compacted alive lists with
/// indirect arguments (ADR 0089), a counting sort by depth for alpha emitters, and an indirect draw of camera-facing
/// or stretched quads in the transparent stage (ADR 0110), after forward surfaces (transparent_order), lit per
/// particle by the shade pass's sun, sky and shadows.
class ParticleRenderer final : public RenderFeature {
public:
    ParticleRenderer();
    ~ParticleRenderer() override;
    ParticleRenderer(const ParticleRenderer&) = delete;
    ParticleRenderer& operator=(const ParticleRenderer&) = delete;
    ParticleRenderer(ParticleRenderer&&) = delete;
    ParticleRenderer& operator=(ParticleRenderer&&) = delete;

    [[nodiscard]] std::string_view name() const override { return "veach.particles"; }
    [[nodiscard]] Result<> prepare(rhi::Device& device) override;
    /// Frees the GPU state of emitters that left the frame.
    void record(RenderGraph& graph, const FrameContext& frame) override;
    /// Simulates (spawn, update against this frame's opaque depth), sorts and draws every emitter.
    void record_transparent(RenderGraph& graph, const FrameContext& frame, const TransparentStage& stage) override;
    [[nodiscard]] bool reads_opaque_copy() const override { return has_emitters_; }
    [[nodiscard]] int transparent_order() const override { return 100; }

    /// The last counts the GPU reported, per emitter key.
    [[nodiscard]] std::optional<ParticleCounts> counts(std::uint64_t key) const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
    bool has_emitters_ = false;
};

}  // namespace veach::render
