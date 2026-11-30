// Particles on the GPU (docs/specs/particles/spec.md, ADR 0119; render/particles.hpp, src/particles.cpp). Per emitter,
// each frame, inside the transparent stage:
//
//   particles_reset    every index on the dead list (a new or restarted emitter)
//   particles_begin    how many to spawn (at most the dead list), the update's and the spawn's indirect arguments, the
//                      next alive list emptied, the depth buckets cleared
//   particles_emit     newborns popped from the dead list onto the alive list, placed along the emitter's path
//   particles_update   every alive particle moved (gravity, drag toward the wind, swirls, depth-buffer collision, the
//                      wrap box), dead ones pushed back on the dead list, the living compacted into the next alive list
//                      with their draw records (render space, lit once per particle) and depth buckets
//   particles_finish   the draw's indirect arguments, and the buckets' exclusive scan (back to front)
//   particles_scatter  each draw record's slot in depth order (a counting sort: order inside a bucket is not kept)
//   particles_vs/fs    a quad per particle, camera-facing or stretched along its motion relative to the camera, soft
//                      against the opaque depth, premultiplied or additive into the radiance, and its motion blended
//                      into the motion target by its coverage
//
// Positions are in the emitter's simulation space (its reference frame's axes, relative to an anchor near the
// emitter) until a draw record turns them into render space with one camera-relative matrix (ADR 0045, 0085). Layouts
// match render::ParticleParams, ParticleConstants, ParticleGpu and ParticleDrawGpu (src/particles.cpp).

import veach.ambient;
import veach.atmosphere;
import veach.bindless;
import veach.lights;
import veach.random;
import veach.scene;
import veach.shadows;
import veach.sky_lights;

static const uint bucket_count = 4096;
static const float bucket_near = 0.05;      ///< m: the nearest depth with a bucket of its own
static const float bucket_log_range = 21.0;  ///< log2(100 km / 5 cm): the farthest
static const uint flag_auto_exposure = 1u;  ///< params.flags: the pre-exposure is exposure_state[0].y
static const uint flag_depth = 2u;          ///< params.flags: `depth` is this frame's opaque depth
static const uint flag_clouds = 4u;  ///< params.flags: `clouds` and `cloud_distance` hold the sky's clouds (ADR 0132)
static const uint particle_newborn = 1u;    ///< Particle.flags: spawned this frame (moves only `step` seconds)
static const uint particle_stuck = 2u;      ///< Particle.flags: stuck to a surface
static const float fp16_max = 65504.0;
static const float pi = 3.14159265358979;
static const float two_pi = 6.28318530717958647692;
static const float min_pixels = 1.5;  ///< a particle is never drawn smaller: thinner ones keep their light as coverage

// Counters (uint, by index).
static const uint counter_dead = 2;
static const uint counter_emit = 3;
static const uint counter_emit_base = 4;
static const uint counter_total = 5;
static const uint counter_drawn = 6;
// Arguments (uint, by index): DispatchIndirectArgs for the spawn, the update and the scatter, then DrawIndirectArgs.
static const uint args_emit = 0;
static const uint args_update = 4;
static const uint args_scatter = 8;
static const uint args_draw = 12;

struct Particle {
    float3 position;  ///< simulation space, m
    float age;        ///< s
    float3 velocity;  ///< simulation axes, m/s
    float lifetime;   ///< s
    uint seed;
    uint flags;
    float size;  ///< × the size curve
    float step;  ///< newborn: the seconds left of the frame it was born in
};

struct ParticleDraw {
    float4 position;  ///< render space; w: size (m)
    float4 velocity;  ///< render axes, m/s; w: coverage (0 to 1)
    float4 radiance;  ///< pre-exposed radiance, through the air (alpha: plus the air in front); w: view depth (m)
};

struct ParticleConstants {
    float4x4 render_from_sim;
    float4x4 sim_from_render;
    float4x4 view_projection;           ///< jittered
    float4x4 previous_view_projection;  ///< last frame's, unjittered, in this frame's render space
    float4x4 inverse_view_projection;   ///< jittered
    float4x4 sim_from_local;            ///< the emitter now
    float4x4 previous_sim_from_local;   ///< the emitter a frame ago
    float4x4 local_from_sim;
    float4 camera;            ///< render space; w: the view's exposure
    float4 camera_velocity;   ///< render axes, m/s; w: dt (s)
    float4 rebase;            ///< simulation axes: added to every particle; w: the emitter's time (s)
    float4 gravity;           ///< simulation axes, m/s²; w: drag (1/s)
    float4 wind;              ///< simulation axes, m/s; w: turbulence (m/s²)
    float4 velocity;          ///< local axes, m/s; w: spread (rad)
    float4 extent;            ///< xyz: the shape's extent (m); w: the shape
    float4 emitter_velocity;  ///< simulation axes, m/s, × inherit_velocity; w: speed jitter
    float4 life;              ///< lifetime, lifetime jitter, turbulence scale (m), the camera's near plane (m)
    float4 collision;         ///< mode (0 none, 1 bounce, 2 stick, 3 die), restitution, friction, thickness (m)
    float4 sizes;             ///< start, mid, end, jitter
    float4 color_start;       ///< rgb, alpha
    float4 color_mid;
    float4 color_end;
    float4 look;              ///< mid, emissive (nits), lit, softness (m)
    float4 look2;             ///< stretch (s), hardness, facing (0 camera, 1 velocity), blend (0 alpha, 1 additive)
    float4 viewport;          ///< xy: this frame's jitter in UV; zw: 1 / the target's size
    /// x: the projection's vertical scale (cot of half the field of view); y: the share of the camera's motion a
    /// streak counts (ParticleLook::camera_motion); zw unused
    float4 projection;
    uint4 counts;             ///< spawn this frame, spawned before (low 32 bits), seed, capacity
    uint4 options;            ///< CPU particles this frame (0: GPU-simulated), shadows, sort, wrap
};

struct ParticleParams {
    DescriptorHandle<StructuredBuffer<ParticleConstants>> constants;
    DescriptorHandle<RWStructuredBuffer<Particle>> particles;
    DescriptorHandle<RWStructuredBuffer<uint>> lists;     ///< dead [0, capacity), alive A, alive B
    DescriptorHandle<RWStructuredBuffer<uint>> counters;  ///< alive A, alive B, dead, emit, emit base, total, drawn
    DescriptorHandle<RWStructuredBuffer<uint>> args;      ///< emit, update, scatter dispatch; draw
    DescriptorHandle<RWStructuredBuffer<ParticleDraw>> draws;
    DescriptorHandle<RWStructuredBuffer<uint>> sort;  ///< keys [0, capacity), order, buckets, 64 partial sums
    DescriptorHandle<StructuredBuffer<ParticleDraw>> draws_in;
    DescriptorHandle<StructuredBuffer<uint>> sort_in;
    DescriptorHandle<Texture2D<float>> depth;  ///< the opaque depth (reverse-Z) before the stage
    DescriptorHandle<StructuredBuffer<SkyFrame>> sky;
    DescriptorHandle<StructuredBuffer<LightRecord>> lights;
    DescriptorHandle<StructuredBuffer<ShadowFrame>> shadows;
    DescriptorHandle<StructuredBuffer<float4>> exposure_state;
    /// The sky's clouds as composited before the particles (render::CloudLayer, at their reduced resolution): their
    /// premultiplied radiance and opacity, and their distance (m, x).
    DescriptorHandle<Texture2D<float4>> clouds;
    DescriptorHandle<Texture2D<float4>> cloud_distance;
    uint flags;
    uint light_count;
    uint list;  ///< the alive list read this frame (0 or 1); the other is written
    uint pad;
};
[[vk::push_constant]] ConstantBuffer<ParticleParams> params;

// ---- helpers --------------------------------------------------------------------------------------------------------

uint capacity() {
    return params.constants[0].counts.w;
}

/// The k-th random number of particle `seed`, in [0, 1).
float random(uint seed, uint k) {
    return float(pcg(seed + k * 0x9E3779B9u) >> 8) * (1.0 / 16777216.0);
}

/// A unit vector within `spread` radians of `axis` (uniform over the cap), from two random numbers.
float3 in_cone(float3 axis, float spread, float u, float v) {
    if (spread <= 0.0) {
        return axis;
    }
    const float cos_max = cos(min(spread, pi));
    const float z = lerp(1.0, cos_max, u);
    const float r = sqrt(max(1.0 - z * z, 0.0));
    const float phi = two_pi * v;
    const float3 helper = abs(axis.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    const float3 t = normalize(cross(helper, axis));
    const float3 b = cross(axis, t);
    return t * (r * cos(phi)) + b * (r * sin(phi)) + axis * z;
}

/// Three keys over a life fraction: start at 0, mid at `mid`, end at 1.
float4 keyed(float4 a, float4 b, float4 c, float mid, float t) {
    return t < mid ? lerp(a, b, saturate(t / max(mid, 1e-4))) : lerp(b, c, saturate((t - mid) / max(1.0 - mid, 1e-4)));
}

/// A smooth swirling push without divergence: each axis is moved by waves along the others.
float3 swirl(float3 p, float scale, float time, uint seed) {
    const float k = two_pi / max(scale, 1e-3);
    const float3 phase = float3(random(seed, 1), random(seed, 2), random(seed, 3)) * two_pi;
    const float3 a = float3(sin(p.y * k + time * 1.3 + phase.x), sin(p.z * k + time * 1.1 + phase.y),
                            sin(p.x * k + time * 0.9 + phase.z));
    const float3 b = float3(sin(p.z * k * 2.1 - time * 1.7 + phase.y), sin(p.x * k * 2.3 - time * 1.5 + phase.z),
                            sin(p.y * k * 1.9 - time * 1.9 + phase.x));
    return a + 0.5 * b;
}

/// The cheap sun shadow for particles: the cascade by view depth, one 2x2 comparison tap (no blocker search).
float particle_shadow(ShadowFrame f, uint light, float3 p, float distance) {
    if (f.light_count == 0 || distance >= f.fade_end) {
        return 1.0;
    }
    uint slot = max_shadowed_lights;
    if (light == f.lights.x) {
        slot = 0;
    } else if (f.light_count > 1 && light == f.lights.y) {
        slot = 1;
    }
    if (slot == max_shadowed_lights) {
        return 1.0;
    }
    const float depth = dot(f.view_axis.xyz, p) + f.view_axis.w;
    uint c = 0;
    while (c < f.cascade_count && depth > f.splits[c]) {
        ++c;
    }
    if (c == f.cascade_count) {
        return 1.0;
    }
    const uint layer = slot * f.cascade_count + c;
    const float4 clip = mul(f.cascades[layer].clip_from_render, float4(p, 1.0));
    const float2 uv = float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5);
    if (clip.z >= 1.0 || clip.z <= 0.0 || any(uv < float2(0.0, 0.0)) || any(uv > float2(1.0, 1.0))) {
        return 1.0;
    }
    const float lit = f.map.SampleCmpLevelZero(f.compare, float3(uv, float(shadow_map_layer(f.cascades[layer]))), clip.z);
    const float fade = saturate((distance - f.fade_start) / max(f.fade_end - f.fade_start, 1e-3));
    return lerp(lit, 1.0, fade);
}

/// The light a particle at `p` (render space) sends toward the camera per unit albedo, nits: the lights through a
/// forward-leaning phase (small grains), with the sun's shadow, and the sky's mean radiance around it.
float3 particle_light(ParticleConstants c, float3 p, float3 view, float distance, bool shadows) {
    const SkyFrame sky = params.sky[0];
    veach_scene.lights = params.lights;
    veach_scene.light_count = params.light_count;
    veach_scene.emissive_count = 0;
    veach_scene.emissive_total_weight = 0.0;
    veach_scene.flags = 0;
    const float3 origin = c.camera.xyz;
    float3 light = float3(0.0, 0.0, 0.0);
    for (uint i = 0; i < params.light_count; ++i) {
        float3 l;
        float light_distance;
        float3 irradiance = punctual_irradiance(veach_scene.lights[i], p, l, light_distance);
        if (sky_light_direction(sky, veach_scene.lights[i], p, origin, l)) {
            irradiance = sky_light_irradiance(sky, veach_scene.lights[i], p, origin, l);
        }
        if (all(irradiance <= float3(0.0, 0.0, 0.0))) {
            continue;
        }
        // Henyey-Greenstein, g = 0.3, × 4: the mean is 1 / pi, a Lambertian sphere's; backlit grains glow.
        const float g = 0.3;
        const float cos_t = dot(l, -view);
        const float phase = (1.0 - g * g) / (pi * pow(max(1.0 + g * g - 2.0 * g * cos_t, 1e-4), 1.5));
        const float shadow = shadows ? particle_shadow(params.shadows[0], i, p, distance) : 1.0;
        light += irradiance * phase * shadow;
    }
    // The sky's light: the mean radiance around the point (band 0 of the ambient table), each sun's share.
    if (sky.mode == sky_constant) {
        light += sky.constant.xyz;
    } else if (sky.mode == sky_physical) {
        float3 ambient = float3(0.0, 0.0, 0.0);
        for (uint s = 0; s < sky.sun_count; ++s) {
            const AmbientSun sun = ambient_sun(sky, p, origin, s);
            ambient += sun.color * ambient_sun_eval(sun, float3(0.0, 1.0, 0.0), float3(1.0, 0.0, 0.0));
        }
        light += ambient * sky_visibility_at(sky, distance * 0.001);
    }
    return light;
}

// ---- simulation -----------------------------------------------------------------------------------------------------

[shader("compute")]
[numthreads(64, 1, 1)]
void particles_reset(uint3 id: SV_DispatchThreadID) {
    const uint n = capacity();
    if (id.x == 0) {
        params.counters[0] = 0;
        params.counters[1] = 0;
        params.counters[counter_dead] = n;
        for (uint i = 3; i < 8; ++i) {
            params.counters[i] = 0;
        }
    }
    if (id.x < n) {
        params.lists[id.x] = n - 1 - id.x;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void particles_begin(uint3 id: SV_DispatchThreadID) {
    const ParticleConstants c = params.constants[0];
    for (uint b = id.x; b < bucket_count; b += 64) {
        params.sort[2 * capacity() + b] = 0;
    }
    if (id.x != 0) {
        return;
    }
    const uint alive = params.counters[params.list];
    uint emit = 0;
    uint total = alive;
    if (c.options.x != 0) {
        total = c.options.x - 1;  // CPU particles: options.x is the count plus one
    } else {
        const uint dead = params.counters[counter_dead];
        emit = min(c.counts.x, dead);
        params.counters[counter_dead] = dead - emit;
        total = alive + emit;
    }
    params.counters[counter_emit] = emit;
    params.counters[counter_emit_base] = alive;
    params.counters[counter_total] = total;
    params.counters[1 - params.list] = 0;
    params.args[args_emit] = (emit + 63) / 64;
    params.args[args_emit + 1] = 1;
    params.args[args_emit + 2] = 1;
    params.args[args_update] = (total + 63) / 64;
    params.args[args_update + 1] = 1;
    params.args[args_update + 2] = 1;
}

/// The opaque surface the camera sees through render-space point `p` (in front of it or behind it): its position and
/// normal (facing the camera). False off screen, in the sky or behind the camera.
bool depth_surface(ParticleConstants c, float3 p, out float3 surface, out float3 normal) {
    surface = p;
    normal = float3(0.0, 1.0, 0.0);
    const float4 clip = mul(c.view_projection, float4(p, 1.0));
    if (clip.w <= c.life.w) {
        return false;
    }
    const float2 ndc = clip.xy / clip.w;
    if (any(abs(ndc) >= float2(0.99, 0.99))) {
        return false;
    }
    const float2 size = 1.0 / c.viewport.zw;
    const int2 pixel = int2(float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * size);
    const int2 last = int2(size) - 1;
    const int2 pixels[3] = { pixel, int2(min(pixel.x + 1, last.x), pixel.y), int2(pixel.x, min(pixel.y + 1, last.y)) };
    float3 at[3];
    [unroll]
    for (uint i = 0; i < 3; ++i) {
        const float d = params.depth.Load(int3(pixels[i], 0));
        if (d <= 0.0) {
            return false;  // the sky
        }
        const float2 uv = (float2(pixels[i]) + 0.5) * c.viewport.zw;
        const float4 h = mul(c.inverse_view_projection, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0));
        at[i] = h.xyz / h.w;
    }
    surface = at[0];
    float3 n = cross(at[1] - at[0], at[2] - at[0]);
    if (dot(n, n) < 1e-12) {
        return false;
    }
    n = normalize(n);
    normal = dot(n, c.camera.xyz - at[0]) < 0.0 ? -n : n;
    return true;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void particles_emit(uint3 id: SV_DispatchThreadID) {
    const ParticleConstants c = params.constants[0];
    const uint emit = params.counters[counter_emit];
    if (id.x >= emit) {
        return;
    }
    const uint n = c.counts.w;
    const uint index = params.lists[params.counters[counter_dead] + id.x];
    const uint seed = pcg(c.counts.z ^ pcg(c.counts.y + id.x));
    // Born at fraction t of the frame, where the emitter was then.
    const float t = (float(id.x) + random(seed, 0)) / float(emit);
    const float4x4 m = c.previous_sim_from_local * (1.0 - t) + c.sim_from_local * t;
    float3 local = float3(0.0, 0.0, 0.0);
    const uint shape = uint(c.extent.w + 0.5);
    const float3 u = float3(random(seed, 1), random(seed, 2), random(seed, 3));
    if (shape == 1) {  // sphere
        const float3 d = in_cone(float3(0.0, 1.0, 0.0), pi, u.x, u.y);
        local = d * (c.extent.x * pow(u.z, 1.0 / 3.0));
    } else if (shape == 2) {  // box
        local = (u * 2.0 - 1.0) * c.extent.xyz;
    } else if (shape == 3) {  // disc
        const float r = c.extent.x * sqrt(u.x);
        local = float3(r * cos(two_pi * u.y), 0.0, r * sin(two_pi * u.y));
    } else if (shape == 4) {  // surface: a point of the box carried along the camera's ray onto the depth buffer
        local = (u * 2.0 - 1.0) * c.extent.xyz;
    }
    bool stillborn = false;
    if (shape == 4) {
        stillborn = true;
        if ((params.flags & flag_depth) != 0) {
            const float3 at = mul(c.render_from_sim, float4(mul(m, float4(local, 1.0)).xyz, 1.0)).xyz;
            float3 surface;
            float3 normal;
            if (depth_surface(c, at, surface, normal)) {
                const float3 up = normalize(mul(c.render_from_sim, float4(mul(m, float4(0.0, 1.0, 0.0, 0.0)).xyz, 0.0)).xyz);
                const float3 landed = mul(c.local_from_sim, float4(mul(c.sim_from_render, float4(surface, 1.0)).xyz, 1.0)).xyz;
                if (dot(normal, up) > 0.5 && all(abs(landed) <= c.extent.xyz)) {
                    // Just off the surface, so its own depth does not collide it at once.
                    local = landed + float3(0.0, 0.01, 0.0);
                    stillborn = false;
                }
            }
        }
    }
    const float speed = length(c.velocity.xyz) * (1.0 + c.emitter_velocity.w * (random(seed, 4) * 2.0 - 1.0));
    const float3 axis = length(c.velocity.xyz) > 0.0 ? normalize(c.velocity.xyz) : float3(0.0, 1.0, 0.0);
    const float3 v = in_cone(axis, c.velocity.w, random(seed, 5), random(seed, 6)) * speed;
    Particle p;
    p.position = mul(m, float4(local, 1.0)).xyz;
    p.velocity = mul(m, float4(v, 0.0)).xyz + c.emitter_velocity.xyz;
    p.age = 0.0;
    p.lifetime = stillborn ? 1e-6 : max(c.life.x * (1.0 + c.life.y * (random(seed, 7) * 2.0 - 1.0)), 1e-3);
    p.seed = seed;
    p.flags = particle_newborn;
    p.size = stillborn ? 0.0 : max(1.0 + c.sizes.w * (random(seed, 8) * 2.0 - 1.0), 0.0);
    p.step = (1.0 - t) * c.camera_velocity.w;
    params.particles[index] = p;
    params.lists[n * (1 + params.list) + params.counters[counter_emit_base] + id.x] = index;
}

/// The opaque surface at a render-space point's pixel, when the point is just behind it: its position and normal.
bool depth_hit(ParticleConstants c, float3 p, float reach, out float3 surface, out float3 normal) {
    surface = p;
    normal = float3(0.0, 1.0, 0.0);
    const float4 clip = mul(c.view_projection, float4(p, 1.0));
    if (clip.w <= c.life.w) {
        return false;
    }
    const float2 ndc = clip.xy / clip.w;
    if (any(abs(ndc) >= float2(1.0, 1.0))) {
        return false;
    }
    const float2 size = 1.0 / c.viewport.zw;
    const int2 pixel = int2(float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * size);
    const float z = params.depth.Load(int3(pixel, 0));
    if (z <= 0.0) {
        return false;  // the sky
    }
    const float scene_depth = c.life.w / z;  // reverse-Z, infinite far plane: z = near / depth
    if (clip.w < scene_depth || clip.w > scene_depth + reach) {
        return false;
    }
    // The surface's position at this pixel and its neighbors': the normal across them.
    const int2 last = int2(size) - 1;
    const int2 px = int2(min(pixel.x + 1, last.x), pixel.y);
    const int2 py = int2(pixel.x, min(pixel.y + 1, last.y));
    float3 at[3];
    const int2 pixels[3] = { pixel, px, py };
    [unroll]
    for (uint i = 0; i < 3; ++i) {
        const float2 uv = (float2(pixels[i]) + 0.5) * c.viewport.zw;
        const float d = max(params.depth.Load(int3(pixels[i], 0)), 1e-12);
        const float4 h = mul(c.inverse_view_projection, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0));
        at[i] = h.xyz / h.w;
    }
    surface = at[0];
    float3 n = cross(at[1] - at[0], at[2] - at[0]);
    if (dot(n, n) < 1e-12) {
        return false;
    }
    n = normalize(n);
    normal = dot(n, c.camera.xyz - at[0]) < 0.0 ? -n : n;
    return true;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void particles_update(uint3 id: SV_DispatchThreadID) {
    const ParticleConstants c = params.constants[0];
    if (id.x >= params.counters[counter_total]) {
        return;
    }
    const uint n = c.counts.w;
    const bool cpu = c.options.x != 0;
    const uint index = cpu ? id.x : params.lists[n * (1 + params.list) + id.x];
    Particle p = params.particles[index];
    const float frame_dt = c.camera_velocity.w;
    if (!cpu) {
        const float dt = (p.flags & particle_newborn) != 0 ? p.step : frame_dt;
        p.flags &= ~particle_newborn;
        p.position += c.rebase.xyz;
        p.age += dt;
        if (p.age >= p.lifetime) {
            uint slot;
            InterlockedAdd(params.counters[counter_dead], 1u, slot);
            params.lists[slot] = index;
            return;
        }
        if ((p.flags & particle_stuck) == 0 && dt > 0.0) {
            const float drag = c.gravity.w;
            float3 push = c.gravity.xyz + drag * c.wind.xyz;
            if (c.wind.w > 0.0) {
                push += c.wind.w * swirl(p.position, c.life.z, c.rebase.w, c.counts.z);
            }
            // Semi-implicit drag: stable at any drag × dt.
            p.velocity = (p.velocity + push * dt) / (1.0 + drag * dt);
            p.position += p.velocity * dt;
            const uint mode = uint(c.collision.x + 0.5);
            if (mode != 0 && (params.flags & flag_depth) != 0) {
                const float3 rp = mul(c.render_from_sim, float4(p.position, 1.0)).xyz;
                float3 surface;
                float3 normal;
                if (depth_hit(c, rp, c.collision.w + length(p.velocity) * dt, surface, normal)) {
                    if (mode == 3) {
                        uint slot;
                        InterlockedAdd(params.counters[counter_dead], 1u, slot);
                        params.lists[slot] = index;
                        return;
                    }
                    const float3 sim_normal = normalize(mul(c.sim_from_render, float4(normal, 0.0)).xyz);
                    const float3 sim_surface = mul(c.sim_from_render, float4(surface, 1.0)).xyz;
                    if (mode == 2) {
                        p.position = sim_surface + sim_normal * 0.01;
                        p.velocity = float3(0.0, 0.0, 0.0);
                        p.flags |= particle_stuck;
                    } else {
                        const float vn = dot(p.velocity, sim_normal);
                        if (vn < 0.0) {
                            const float3 tangent = p.velocity - vn * sim_normal;
                            p.velocity = tangent * (1.0 - c.collision.z) - c.collision.y * vn * sim_normal;
                        }
                        p.position = sim_surface + sim_normal * 0.02;
                    }
                }
            }
            if (c.options.w != 0) {
                // The wrap box: what leaves it comes back on the other side.
                const float3 half_extent = max(c.extent.xyz, float3(1e-3, 1e-3, 1e-3));
                float3 q = mul(c.local_from_sim, float4(p.position, 1.0)).xyz + half_extent;
                q = q - floor(q / (2.0 * half_extent)) * (2.0 * half_extent) - half_extent;
                p.position = mul(c.sim_from_local, float4(q, 1.0)).xyz;
            }
        }
        params.particles[index] = p;
    }

    // ---- alive: compacted, with its draw record.
    uint slot;
    InterlockedAdd(params.counters[1 - params.list], 1u, slot);
    if (!cpu) {
        params.lists[n * (2 - params.list) + slot] = index;
    }
    const float life = saturate(p.age / max(p.lifetime, 1e-6));
    const float4 color = keyed(c.color_start, c.color_mid, c.color_end, c.look.x, life);
    const float size = keyed(float4(c.sizes.x), float4(c.sizes.y), float4(c.sizes.z), c.look.x, life).x * p.size;
    const float3 position = mul(c.render_from_sim, float4(p.position, 1.0)).xyz;
    const float3 velocity = mul(c.render_from_sim, float4(p.velocity, 0.0)).xyz;
    const float distance = max(length(position - c.camera.xyz), 1e-4);
    const float3 view = (c.camera.xyz - position) / distance;
    float3 radiance = color.rgb * c.look.y;
    if (c.look.z > 0.0) {
        radiance += color.rgb * (c.look.z * particle_light(c, position, view, distance, c.options.y != 0));
    }
    const float exposure = (params.flags & flag_auto_exposure) != 0 ? params.exposure_state[0].y : c.camera.w;
    const float4 clip = mul(c.view_projection, float4(position, 1.0));
    const float2 uv = clip.w > 0.0 ? float2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5) : float2(0.5, 0.5);
    const float4 air = aerial_perspective(params.sky[0], -view, saturate(uv), distance);
    const bool additive = c.look2.w > 0.5;
    // Something as bright as lightning's channel (1e5 nits and more) is seen through rain and haze farther than their
    // transmittance says: the light its glow scatters forward keeps it a blurred line kilometers deep into rain.
    const float through = c.look.y >= 1e5 ? pow(max(air.a, 0.0), 0.3) : air.a;
    radiance = (radiance * through + (additive ? float3(0.0, 0.0, 0.0) : air.rgb)) * exposure;
    ParticleDraw d;
    d.position = float4(position, size);
    d.velocity = float4(velocity, saturate(color.a));
    d.radiance = float4(min(radiance, float3(fp16_max, fp16_max, fp16_max)), max(clip.w, 0.0));
    params.draws[slot] = d;
    // Back to front: the farthest bucket first.
    const float depth_key = saturate(log2(max(clip.w, bucket_near) / bucket_near) / bucket_log_range);
    const uint bucket = bucket_count - 1 - min(uint(depth_key * float(bucket_count)), bucket_count - 1);
    if (c.options.z != 0) {
        params.sort[slot] = bucket;
        InterlockedAdd(params.sort[2 * n + bucket], 1u);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void particles_finish(uint3 id: SV_DispatchThreadID) {
    const ParticleConstants c = params.constants[0];
    const uint n = c.counts.w;
    const uint drawn = params.counters[1 - params.list];
    if (id.x == 0) {
        params.counters[counter_drawn] = drawn;
        params.args[args_scatter] = c.options.z != 0 ? (drawn + 63) / 64 : 0;
        params.args[args_scatter + 1] = 1;
        params.args[args_scatter + 2] = 1;
        params.args[args_draw] = 6;
        params.args[args_draw + 1] = drawn;
        params.args[args_draw + 2] = 0;
        params.args[args_draw + 3] = 0;
    }
    if (c.options.z == 0) {
        return;
    }
    // The buckets' exclusive scan: each of the 64 threads sums its 64 buckets into a partial (after the buckets), then
    // turns its buckets into offsets from the partials before its own.
    const uint per_thread = bucket_count / 64;
    const uint buckets = 2 * n;
    const uint partials = buckets + bucket_count;
    uint sum = 0;
    for (uint i = 0; i < per_thread; ++i) {
        sum += params.sort[buckets + id.x * per_thread + i];
    }
    params.sort[partials + id.x] = sum;
    DeviceMemoryBarrierWithGroupSync();
    uint running = 0;
    for (uint t = 0; t < id.x; ++t) {
        running += params.sort[partials + t];
    }
    for (uint i = 0; i < per_thread; ++i) {
        const uint b = buckets + id.x * per_thread + i;
        const uint count = params.sort[b];
        params.sort[b] = running;
        running += count;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void particles_scatter(uint3 id: SV_DispatchThreadID) {
    const uint n = capacity();
    if (id.x >= params.counters[counter_drawn]) {
        return;
    }
    uint slot;
    InterlockedAdd(params.sort[2 * n + params.sort[id.x]], 1u, slot);
    params.sort[n + slot] = id.x;
}

// ---- drawing --------------------------------------------------------------------------------------------------------

struct ParticleVertex {
    float4 position : SV_Position;
    float2 corner : TEXCOORD0;     ///< -1 to 1 across the quad
    float4 radiance : TEXCOORD1;   ///< pre-exposed; w: coverage
    float4 previous : TEXCOORD2;   ///< clip position last frame
    float depth : TEXCOORD3;       ///< view depth, m
    float distance : TEXCOORD4;    ///< from the camera, m
};

[shader("vertex")]
ParticleVertex particles_vs(uint vertex: SV_VertexID, uint instance: SV_InstanceID) {
    const ParticleConstants c = params.constants[0];
    const uint n = c.counts.w;
    const uint slot = c.options.z != 0 ? params.sort_in[n + instance] : instance;
    const ParticleDraw d = params.draws_in[slot];
    const float2 corners[6] = { float2(-1, -1), float2(1, -1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(-1, 1) };
    const float2 corner = corners[vertex % 6u];
    const float3 p = d.position.xyz;
    const float distance = max(length(c.camera.xyz - p), 1e-4);
    const float3 view = (c.camera.xyz - p) / distance;
    float half_size = 0.5 * d.position.w;
    float coverage = d.velocity.w;
    float3 right;
    float3 up;
    // What the eye sees move: the particle's motion less the camera's share (speed lines count all of it; rain and
    // snow none, so their streaks stay along their fall however the camera swings about).
    float3 relative = d.velocity.xyz - c.camera_velocity.xyz * c.projection.y;
    relative -= view * dot(relative, view);  // across the view: what the eye sees move
    const float across = length(relative);
    const bool streak = c.look2.z > 0.5 && across > 1e-3;
    float half_length = half_size;
    if (streak) {
        up = relative / across;
        right = normalize(cross(up, view));
        half_length = half_size + 0.5 * min(across * c.look2.x, 200.0 * half_size);
    } else {
        const float3 helper = abs(view.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        right = normalize(cross(helper, view));
        up = cross(view, right);
    }
    // Never thinner than min_pixels: a smaller particle grows and keeps its light as coverage (no sub-pixel twinkle
    // for temporal AA and bloom to amplify). A disc keeps its area's share, a streak its width's (its length stays).
    const float pixel_size = 2.0 * distance * c.viewport.w / max(c.projection.x, 1e-6);  // m per pixel at p
    const float smallest = 0.5 * min_pixels * pixel_size;
    if (half_size < smallest) {
        const float shrink = half_size / smallest;
        coverage *= streak ? shrink : shrink * shrink;
        half_length = max(half_length, smallest);
        half_size = smallest;
    }
    // Near the camera: fade within a size of the lens.
    coverage *= saturate(d.radiance.w / max(4.0 * half_size, c.life.w) - 0.25);
    const float3 world = p + right * (corner.x * half_size) + up * (corner.y * half_length);
    ParticleVertex out;
    out.position = mul(c.view_projection, float4(world, 1.0));
    out.corner = corner;
    out.radiance = float4(d.radiance.rgb, coverage);
    out.previous = mul(c.previous_view_projection, float4(world - d.velocity.xyz * c.camera_velocity.w, 1.0));
    out.depth = d.radiance.w;
    out.distance = distance;
    return out;
}

struct ParticleOut {
    float4 radiance : SV_Target0;
    float4 motion : SV_Target1;  ///< rg into the rg16_float target; a carries the coverage it blends by
};

[shader("fragment")]
ParticleOut particles_fs(ParticleVertex in) {
    const ParticleConstants c = params.constants[0];
    const float r2 = dot(in.corner, in.corner);
    if (r2 >= 1.0) {
        discard;
    }
    // The disc: soft (a puff) to hard (a spark).
    const float soft = (1.0 - r2) * (1.0 - r2);
    const float hard = saturate((1.0 - sqrt(r2)) * 8.0);
    float alpha = in.radiance.a * lerp(soft, hard, c.look2.y);
    // Soft against the opaque surface behind it.
    if (c.look.w > 0.0 && (params.flags & flag_depth) != 0) {
        const float z = params.depth.Load(int3(int2(in.position.xy), 0));
        if (z > 0.0) {
            alpha *= saturate((c.life.w / z - in.depth) / c.look.w);
        }
    }
    // Behind the sky's clouds (composited before the particles, ADR 0132): hidden by their opacity where they are
    // nearer. An exhaust high over a deck stays in front of it; a plume entering a cloud fades into it.
    if ((params.flags & flag_clouds) != 0) {
        const float2 uv = in.position.xy * c.viewport.zw - c.viewport.xy;  // unjittered, as the clouds are marched
        uint w;
        uint h;
        params.clouds.GetDimensions(w, h);
        const int2 texel = clamp(int2(uv * float2(float(w), float(h))), int2(0, 0), int2(int(w), int(h)) - 1);
        const float cover = saturate(params.clouds.Load(int3(texel, 0)).a);
        const float at = params.cloud_distance.Load(int3(texel, 0)).x;
        // Something as bright as lightning's channel (1e5 nits and more) still shows through a third of the cloud and
        // rain in front of it: its own glow.
        const float hides = c.look.y >= 1e5 ? 0.7 : 1.0;
        alpha *= 1.0 - hides * cover * smoothstep(0.8 * at, at, in.distance);
    }
    if (alpha <= 1e-4) {
        discard;
    }
    ParticleOut out;
    const bool additive = c.look2.w > 0.5;
    out.radiance = float4(in.radiance.rgb * alpha, additive ? 0.0 : alpha);
    const float2 ndc = in.previous.xy / in.previous.w;
    const float2 previous = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    const float2 motion = previous - (in.position.xy * c.viewport.zw - c.viewport.xy);
    const float coverage = saturate(alpha);
    out.motion = float4(motion * coverage, 0.0, coverage);
    return out;
}
