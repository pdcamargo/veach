// Instance batches (render::InstanceBatch, VCH-159): many copies of one model without an entity or a CPU record each.
// Every frame, before culling, one thread per instance writes two InstanceRecords into the GPU scene's tail: the
// instance at the LOD its distance picks and, while it crosses into the next LOD, that one too, the pair dithered
// against each other as the terrain's LOD swaps are (ADR 0104: one at +t, the other at -t, so every pixel shows
// exactly one). The batch's distance window fades it in and out the same way. Swaying batches get this frame's and
// last frame's wind in object space (scene.slang's sway_position). Layout matches render::BatchExpandParams
// (instance_batches.cpp).

import veach.bindless;
import veach.grass;
import veach.scene;

/// Mirrors render::BatchInstance.
struct BatchInstance {
    float3 position;  ///< batch space
    float scale;
    float4 rotation;  ///< quaternion x y z w
    uint id;
    uint flags;
    float weight;    ///< a grass tile: the share of its blades that grow (the cover's weight there)
    float ground_m;  ///< how far its data's ground lies above its origin (batch_grounds)
};

/// Mirrors render::BatchHeader: one per batch per frame.
struct BatchHeader {
    float4 world[3];     ///< rows: render space from batch space
    float4 previous[3];  ///< last frame's, in this frame's render space
    DescriptorHandle<StructuredBuffer<BatchInstance>> instances;
    uint count;
    uint record_base;    ///< its first record in the GPU scene: two per instance
    uint first_group;    ///< its first thread group in this dispatch
    uint lod_template;   ///< LOD 0's template in `templates`; LOD k is lod_template + k
    uint lod_first;      ///< the LODs it may use this frame
    uint lod_last;
    float4 lod_end_lo;   ///< camera distance where LOD k hands over (k = 0..3)...
    float4 lod_end_hi;   ///< ...(k = 4, 5)
    float visible_from;
    float visible_to;
    float band;
    float wind_response;
    float wind_reach;
    float wind_phase;
    float blend_m;
    uint flags;             ///< batch_snaps, batch_grounds
    float shadow_lod_from;  ///< beyond this camera distance (m) the shadow comes from the next LOD; 0: never
    float grass_density;    ///< scales grass tiles' share of growing blades
    uint pad1;
    uint pad2;
};

struct BatchExpandParams {
    DescriptorHandle<StructuredBuffer<BatchHeader>> headers;
    DescriptorHandle<StructuredBuffer<uint>> group_batch;  ///< per thread group: its batch
    DescriptorHandle<StructuredBuffer<InstanceRecord>> templates;
    DescriptorHandle<RWStructuredBuffer<InstanceRecord>> records;
    float4 camera;       ///< render space; w unused
    float4 wind;         ///< render space m/s; w: phase time (s, wrapped)
    float4 wind_before;  ///< last frame's
    uint group_count;
    uint pad0;
    uint pad1;
    uint pad2;
    // The ground map (render::BatchExpandParams): depth seen from above, reverse-Z orthographic.
    DescriptorHandle<Texture2D<float>> ground;
    DescriptorHandle<SamplerState> ground_sampler;
    float4 ground_center;  ///< render space; w: half the map's width (m)
    float4 ground_up;      ///< the map's up; w: the height (along up) of depth 1
    float4 ground_e1;      ///< the map's x axis; w: the depth range (m)
    float4 ground_e2;      ///< its y axis; w: 1 when the map exists
    /// This frame's GrassFrame (veach/grass.slang), for grass tiles' records.
    DescriptorHandle<StructuredBuffer<GrassFrame>> grass;
    uint pad3;
    uint pad4;
};
[[vk::push_constant]] ConstantBuffer<BatchExpandParams> params;

static const uint batch_instance_hidden = 1u;
static const uint batch_snaps = 1u;    ///< BatchHeader::flags: instances sit on the drawn ground (the ground map)
static const uint batch_grounds = 2u;  ///< BatchHeader::flags: instances follow the drawn ground (InstanceBatch::ground)

/// How far to move a render-space point along the ground map's up so it sits on the drawn ground; 0 off the map.
/// `inside`: how far inside the map it is, 1 well inside, falling to 0 at its edge (0 off it or where nothing is drawn).
float ground_offset(float3 p, out float inside) {
    inside = 0.0;
    if (params.ground_e2.w == 0.0) {
        return 0.0;
    }
    const float3 d = p - params.ground_center.xyz;
    const float2 xy = float2(dot(d, params.ground_e1.xyz), dot(d, params.ground_e2.xyz)) / params.ground_center.w;
    if (any(abs(xy) >= float2(0.98, 0.98))) {
        return 0.0;
    }
    const float2 uv = float2(xy.x * 0.5 + 0.5, 0.5 - xy.y * 0.5);
    const float depth = params.ground.SampleLevel(params.ground_sampler, uv, 0.0);
    if (depth <= 0.0) {
        return 0.0;  // no ground drawn there
    }
    inside = 1.0 - smoothstep(0.8, 0.96, max(abs(xy.x), abs(xy.y)));
    const float height = params.ground_up.w - (1.0 - depth) * params.ground_e1.w;
    return height - dot(p, params.ground_up.xyz);
}

float ground_offset(float3 p) {
    float inside;
    return ground_offset(p, inside);
}

/// How far a tree or rock moves along the ground map's up to follow the ground as drawn (batch_grounds): on the map,
/// by the drawn ground's offset from the ground its data stands on; past it, down by about the coarse chunks' error
/// (a thousandth of the distance, at most 1.5 m), so it is sunk a little rather than floating.
float ground_follow(float3 p, float ground_m, float distance) {
    float inside;
    const float drawn = clamp(ground_offset(p, inside) - ground_m, -2.0, 0.5);
    const float far = -min(distance * 0.001, 1.5);
    return lerp(far, drawn, inside);
}
static const uint groups_per_row = 32768;
static const float wind_period = 600.0;
static const float gust_speed = 7.0;  ///< m/s: how fast gust fronts cross the land

float3x3 rotation_of(float4 q) {
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    // Rows of the rotation matrix of a unit quaternion.
    return float3x3(1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - w * z), 2.0 * (x * z + w * y),
                    2.0 * (x * y + w * z), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - w * x),
                    2.0 * (x * z - w * y), 2.0 * (y * z + w * x), 1.0 - 2.0 * (x * x + y * y));
}

/// Rows of the 3x4 matrix `rows` (render from batch) times the local transform (rotation `r` rows, scale, position).
void compose(float4 rows[3], float3x3 r, float scale, float3 position, out float4 result[3]) {
    const float3x3 a = float3x3(rows[0].xyz, rows[1].xyz, rows[2].xyz);
    const float3x3 m = mul(a, r);
    const float3 t = mul(a, position) + float3(rows[0].w, rows[1].w, rows[2].w);
    result[0] = float4(m[0] * scale, t.x);
    result[1] = float4(m[1] * scale, t.y);
    result[2] = float4(m[2] * scale, t.z);
}

float wrap_time(float t) {
    return t - wind_period * floor(t / wind_period);
}

float lod_end(BatchHeader h, uint k) {
    return k < 4 ? h.lod_end_lo[k] : h.lod_end_hi[k - 4];
}

InstanceRecord hidden_record() {
    InstanceRecord r = params.templates[0];
    r.meshlet_count = 0;
    return r;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void batch_expand(uint3 group_id: SV_GroupID, uint3 thread: SV_GroupThreadID) {
    const uint group = group_id.y * groups_per_row + group_id.x;
    if (group >= params.group_count) {
        return;
    }
    const BatchHeader h = params.headers[params.group_batch[group]];
    const uint i = (group - h.first_group) * 64 + thread.x;
    if (i >= h.count) {
        return;
    }
    const BatchInstance b = nonuniform(h.instances)[i];
    const uint first = h.record_base + 2 * i;

    const float3x3 r = rotation_of(b.rotation);
    float4 now[3];
    float4 before[3];
    compose(h.world, r, b.scale, b.position, now);
    compose(h.previous, r, b.scale, b.position, before);
    if ((h.flags & batch_grounds) != 0) {
        const float3 origin = float3(now[0].w, now[1].w, now[2].w);
        const float3 lift = params.ground_up.xyz * ground_follow(origin, b.ground_m, length(origin - params.camera.xyz));
        now[0].w += lift.x;
        now[1].w += lift.y;
        now[2].w += lift.z;
        before[0].w += lift.x;
        before[1].w += lift.y;
        before[2].w += lift.z;
    } else if ((h.flags & batch_snaps) != 0) {
        // Visual-tier cover follows the ground as drawn (a coarse terrain chunk sits a little off the canonical
        // surface its placement read), so a carpet never sinks into a far chunk or floats over it.
        const float3 lift = params.ground_up.xyz * ground_offset(float3(now[0].w, now[1].w, now[2].w));
        now[0].w += lift.x;
        now[1].w += lift.y;
        now[2].w += lift.z;
        before[0].w += lift.x;
        before[1].w += lift.y;
        before[2].w += lift.z;
    }
    const float3 at = float3(now[0].w, now[1].w, now[2].w);
    const float d = length(at - params.camera.xyz);
    if ((b.flags & batch_instance_hidden) != 0 || d >= h.visible_to || d < h.visible_from || b.scale <= 0.0) {
        params.records[first] = hidden_record();
        params.records[first + 1] = hidden_record();
        return;
    }
    // The LOD its distance picks (for its size), and how far into the hand-over to the next it is.
    const float de = d / b.scale;
    uint k = h.lod_first;
    while (k < h.lod_last && de >= lod_end(h, k)) {
        ++k;
    }
    float t_lod = 0.0;
    if (k < h.lod_last) {
        const float end = lod_end(h, k);
        const float start = end * (1.0 - h.band);
        t_lod = de > start ? saturate((de - start) / max(end - start, 1e-3)) : 0.0;
    }
    // The window's edges: dithered out toward visible_to, in from visible_from.
    const float out_start = h.visible_to * (1.0 - h.band);
    const float t_out = d > out_start ? saturate((d - out_start) / max(h.visible_to - out_start, 1e-3)) : 0.0;
    const float t_in = h.visible_from > 0.0 ? saturate((d - h.visible_from) / max(h.visible_from * h.band, 1e-3))
                                            : 1.0;

    // Wind in object space (the batch's axes, then the instance's rotation; the scale cancels: the bend is measured
    // against the mesh's own height), fading out toward wind_reach.
    const float sway = h.wind_response * saturate((h.wind_reach - d) / max(0.25 * h.wind_reach, 1e-3));
    const float3x3 a = float3x3(h.world[0].xyz, h.world[1].xyz, h.world[2].xyz);
    const float3x3 to_object = transpose(mul(a, r));
    const float3 dir = length(params.wind.xyz) > 1e-4 ? normalize(params.wind.xyz) : float3(0.0, 0.0, 0.0);
    // Gust fronts roll downwind: an instance further along the wind sways later.
    const float lag = h.wind_phase + dot(mul(a, b.position), dir) / gust_speed;
    const float jitter = float(b.id & 0xFFu) * (1.7 / 256.0);
    const float4 wind_now = float4(mul(to_object, params.wind.xyz) * sway, wrap_time(params.wind.w - lag + jitter));
    const float4 wind_then =
        float4(mul(to_object, params.wind_before.xyz) * sway, wrap_time(params.wind_before.w - lag + jitter));

    // Far enough, and not crossing over to the next LOD: the second record draws that LOD into the shadow maps alone
    // and the first one is the camera's (ADR 0133). While crossing over, both dither for every view, as before.
    const bool shadow_lod = h.shadow_lod_from > 0.0 && d >= h.shadow_lod_from && t_lod <= 0.0 && k < h.lod_last;
    // The shadow's LOD: the next coarser one, the coarsest from four times as far (the far cascades' texels are tens of
    // centimeters there).
    const uint shadow_lod_k = d >= 4.0 * h.shadow_lod_from ? h.lod_last : k + 1;
    for (uint n = 0; n < 2; ++n) {
        const uint lod = (n == 1 && shadow_lod) ? shadow_lod_k : k + n;
        float dissolve = 0.0;
        bool drawn = true;
        uint only = 0u;
        if (n == 0) {
            dissolve = t_out > 0.0 ? -t_out : (t_in < 1.0 ? t_in : (t_lod > 0.0 ? -t_lod : 0.0));
            only = shadow_lod ? instance_camera_only : 0u;
        } else if (shadow_lod) {
            // The window's fade still applies: the coarser LOD dissolves as the camera's does.
            dissolve = t_out > 0.0 ? -t_out : (t_in < 1.0 ? t_in : 0.0);
            only = instance_shadow_only;
        } else {
            drawn = t_lod > 0.0 && t_out <= 0.0 && t_in >= 1.0 && lod <= h.lod_last;
            dissolve = t_lod;
        }
        if (!drawn) {
            params.records[first + n] = hidden_record();
            continue;
        }
        InstanceRecord rec = params.templates[h.lod_template + lod];
        rec.object_to_world = now;
        rec.previous_object_to_world = before;
        const float inv = 1.0 / b.scale;
        rec.normal_to_world[0] = float4(now[0].xyz * (inv * inv), 0.0);
        rec.normal_to_world[1] = float4(now[1].xyz * (inv * inv), 0.0);
        rec.normal_to_world[2] = float4(now[2].xyz * (inv * inv), 0.0);
        if ((rec.flags & instance_grass) != 0) {
            // A tile of blades (veach/grass.slang): the blades thin from where its first LOD hands over (half remain
            // there; each LOD keeps the ranks the thinning has left) and shrink away before the window ends.
            rec.grass = params.grass;
            rec.grass_density = saturate(b.weight * h.grass_density);
            rec.grass_thin_m = lod_end(h, 0) * (1.0 - h.band) * b.scale;
            rec.grass_end_m = h.visible_to * (1.0 - h.band);
            rec.grass_reach += 0.5 * rec.sphere.w;  // blades follow the ground's slope across the tile
            rec.grass_wind = h.wind_response;
            rec.flags |= only;
        } else if ((rec.flags & instance_impostor) != 0) {
            // Impostor quads (veach/impostor.slang) turn toward the camera this frame's GrassFrame holds.
            rec.grass = params.grass;
            rec.flags |= only;
        } else {
            rec.flags |= instance_cone_culling | only;
        }
        rec.id = (b.id & 0xFFFFFFu) == 0xFFFFFFu ? 0xFFFFFEu : (b.id & 0xFFFFFFu);
        rec.dissolve = dissolve;
        rec.blend_m = h.blend_m;
        if (sway > 0.0) {
            rec.wind = wind_now;
            rec.wind_before = wind_then;
            rec.sphere.w *= 1.15;  // the bend's reach
        } else {
            rec.sway_height = 0.0;
        }
        params.records[first + n] = rec;
    }
}
