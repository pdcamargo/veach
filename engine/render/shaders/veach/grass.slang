// Grass blades (docs/specs/grass/spec.md, ADR 0140): a tile of blades is a mesh whose vertices are blade data, not
// positions (nature's veach:blades@1 writes them; render::MeshData::grass_reach marks the mesh). Every pass that reads
// a vertex (the visibility pass, the shadow casters, the shading's reconstruction, through scene.slang's fetch) turns
// it into the same bent blade on the ground as drawn:
//
//   1. the root sits on the ground map (the terrain near the camera seen from above), a little sunk;
//   2. distance thins the blades by rank (half remain at the tile's grass_thin_m, then fewer as the square of the
//      distance) and widens the survivors, and every blade shrinks to nothing toward grass_end_m: no LOD pops, no
//      dither, and the meshes' LODs drop only blades already gone;
//   3. a cubic Bézier from the root to a tip pushed by the blade's lean, the wind (gust fronts rolling downwind, a
//      flutter per blade) and the trample map (bodies flattening it, recovering over time);
//   4. a taper, a little view-space thickening where a blade is seen edge-on, normals rolled across the blade
//      (rounded) and turned toward the ground's with distance (specular anti-aliasing);
//   5. what the material needs per blade in the tangent: the ground's albedo under it, and packed, how far it is
//      into the hand-over to the terrain, its drift (patch color), its hash and the tile's density.
//
// Vertex layout (veach:blades@1): position = root (object space, on the tile's plane); normal = (facing angle about
// +Y, rank 0..1, stiffness + 8 x the tip's roundness in 15ths); tangent = (width m, height m, rest lean, hash 0..1);
// uv = (across 0..1, along 0..1).
// Visual tier: GPU output, never read by gameplay (ADR 0043). Layout of GrassFrame mirrors render::GrassFrame.

import veach.bindless;

/// Mirrors render::GrassFrame: one per frame, shared by every grass tile (InstanceRecord::grass).
struct GrassFrame {
    float4 camera;       ///< render space; w: unused
    float4 wind;         ///< render space m/s (the scene's wind near the camera); w: phase time (s, wrapped)
    float4 wind_before;  ///< last frame's
    float4 world;        ///< xyz: render space's origin in its frame, wrapped (grass_world_period); w: 1 if valid
    // The ground map (render::GroundMapFit): depth seen from above, reverse-Z orthographic, and the albedo there.
    float4 ground_center;  ///< render space; w: half the map's width (m)
    float4 ground_up;      ///< the map's up; w: the height (along up) of depth 1
    float4 ground_e1;      ///< the map's x axis; w: the depth range (m)
    float4 ground_e2;      ///< its y axis; w: 1 when the map exists, 2 when its albedo does too
    float4 trample_center; ///< render space, on the trample map's texel grid; w: half its width (m)
    float4 trample_e1;     ///< its x axis; w: 1 when the map exists
    float4 trample_e2;     ///< its y axis
    DescriptorHandle<Texture2D<float>> ground;
    DescriptorHandle<Texture2D<float4>> albedo;
    DescriptorHandle<Texture2D<float4>> trample;
    DescriptorHandle<SamplerState> sampler;  ///< linear, clamped
};

/// The wind's phase time wraps every 600 s (render::wind_period_s); gust fronts roll downwind at grass_gust_speed,
/// so 600 s of them is 4,200 m: the gust noise's lattices divide that and never jump at the wrap.
static const float grass_gust_speed = 7.0;
static const float grass_gust_m = 14.0;   ///< 4200 / 14 = 300 cells
static const float grass_gust2_m = 5.25;  ///< 4200 / 5.25 = 800 cells
static const float grass_drift_m = 11.0;  ///< the wavelength of drifts (patches of taller, drier grass)
static const float grass_shadow_m = 30.0;  ///< blades farther from the camera cast no shadow

uint grass_hash(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float grass_lattice(int2 p, uint salt) {
    return float(grass_hash(uint(p.x) * 73856093u ^ uint(p.y) * 19349663u ^ salt) & 0xffffu) / 65535.0;
}

/// Value noise in [0, 1]; x wraps every `period` cells (0: never).
float grass_noise(float2 p, uint salt, int period) {
    const float2 f = floor(p);
    const float2 t = p - f;
    const float2 w = t * t * (3.0 - 2.0 * t);
    int2 i = int2(f);
    int x1 = i.x + 1;
    if (period > 0) {
        i.x = ((i.x % period) + period) % period;
        x1 = ((x1 % period) + period) % period;
    }
    const float a = grass_lattice(int2(i.x, i.y), salt);
    const float b = grass_lattice(int2(x1, i.y), salt);
    const float c = grass_lattice(int2(i.x, i.y + 1), salt);
    const float d = grass_lattice(int2(x1, i.y + 1), salt);
    return lerp(lerp(a, b, w.x), lerp(c, d, w.x), w.y);
}

/// What a grass vertex becomes, in render space.
struct GrassVertex {
    float3 position;
    float3 normal;
    float4 data;  ///< xyz: the ground's albedo under the blade (-1: unknown); w: packed (grass_pack)
};

/// The ground map's height (along its up) under render-space point `p`, and whether there is ground there.
bool grass_ground_height(GrassFrame f, float3 p, out float height) {
    height = 0.0;
    if (f.ground_e2.w < 0.5) {
        return false;
    }
    const float3 d = p - f.ground_center.xyz;
    const float2 xy = float2(dot(d, f.ground_e1.xyz), dot(d, f.ground_e2.xyz)) / f.ground_center.w;
    if (any(abs(xy) >= float2(0.98, 0.98))) {
        return false;
    }
    const float2 uv = float2(xy.x * 0.5 + 0.5, 0.5 - xy.y * 0.5);
    const float depth = nonuniform(f.ground).SampleLevel(nonuniform(f.sampler), uv, 0.0);
    if (depth <= 0.0) {
        return false;
    }
    height = f.ground_up.w - (1.0 - depth) * f.ground_e1.w;
    return true;
}

/// The ground's albedo under `p` (the ground map's color), or -1 off the map.
float3 grass_ground_albedo(GrassFrame f, float3 p) {
    if (f.ground_e2.w < 1.5) {
        return float3(-1.0, -1.0, -1.0);
    }
    const float3 d = p - f.ground_center.xyz;
    const float2 xy = float2(dot(d, f.ground_e1.xyz), dot(d, f.ground_e2.xyz)) / f.ground_center.w;
    if (any(abs(xy) >= float2(0.98, 0.98))) {
        return float3(-1.0, -1.0, -1.0);
    }
    const float2 uv = float2(xy.x * 0.5 + 0.5, 0.5 - xy.y * 0.5);
    const float4 c = nonuniform(f.albedo).SampleLevel(nonuniform(f.sampler), uv, 0.0);
    return c.a > 0.5 ? c.rgb : float3(-1.0, -1.0, -1.0);
}

/// The trample map's push at `p` (render space, horizontal; its length is how flat, 0..1).
float3 grass_trample(GrassFrame f, float3 p) {
    if (f.trample_e1.w < 0.5) {
        return float3(0.0, 0.0, 0.0);
    }
    const float3 d = p - f.trample_center.xyz;
    const float2 xy = float2(dot(d, f.trample_e1.xyz), dot(d, f.trample_e2.xyz)) / f.trample_center.w;
    if (any(abs(xy) >= float2(0.97, 0.97))) {
        return float3(0.0, 0.0, 0.0);
    }
    const float2 uv = float2(xy.x * 0.5 + 0.5, 0.5 - xy.y * 0.5);
    const float2 push = nonuniform(f.trample).SampleLevel(nonuniform(f.sampler), uv, 0.0).xy;
    return f.trample_e1.xyz * push.x + f.trample_e2.xyz * push.y;
}

uint grass_quantize(float x, uint levels) {
    return uint(saturate(x) * float(levels) + 0.5);
}

/// A blade's values for the material in one float, exact (24 bits): the same at every corner of a blade, so a
/// triangle's interpolation keeps it (round() undoes the rounding of the weights' sum). From the top: how far into the
/// hand-over to the terrain (6 bits), its patch's tone (6: 0 lush, 0.5 plain, 1 dry), its patch's value (3: a
/// flower's species), its hash (5), its tile's density (3), whether it flowers (1). Mirrored by nature_materials.slang's
/// blade_unpack.
float grass_pack(float far, float tone, float value, float hash, float density, bool flower) {
    return float((grass_quantize(far, 63u) << 18) | (grass_quantize(tone, 63u) << 12) |
                 (grass_quantize(value, 7u) << 9) | (grass_quantize(hash, 31u) << 4) |
                 (grass_quantize(density, 7u) << 1) | (flower ? 1u : 0u));
}

/// The tile's patch fields (InstanceRecord::grass_patches): bare, wild and flowers, 0..1.
float3 grass_unpack3(float packed) {
    const uint v = uint(max(packed, 0.0) + 0.5);
    return float3(float((v >> 16) & 255u), float((v >> 8) & 255u), float(v & 255u)) / 255.0;
}

/// What the patch fields make of the field at a point (world-anchored, in meters on the ground map's plane): where
/// it opens to bare ground, where it is cut short or grows wild and tall, its tone (lush, plain or dry) and value,
/// and whether a blade of hash `hash` there is a flower. A meadow, not a lawn: the owner's playtest (VCH-225).
struct GrassPatch {
    float density;  ///< scales the share of blades that grow (0: bare ground)
    float height;   ///< scales the blades' height
    float tone;     ///< 0 lush and fresh, 0.5 plain, 1 dry
    float value;    ///< the patch's brightness drift, 0..1 (a flower's species)
    bool flower;
};

GrassPatch grass_patch(float2 xz, float3 fields, float hash) {
    GrassPatch g;
    if (all(fields == 0.0)) {
        // One even carpet (a tile without patch fields): only the drifts of dry tips.
        g.density = 1.0;
        g.height = 1.0;
        g.tone = 0.5 + 0.8 * (grass_noise(xz / grass_drift_m, 0x5D1Fu, 0) - 0.5);
        g.value = 0.5;
        g.flower = false;
        return g;
    }
    // Open ground: the low parts of a broad two-octave field, frayed by a fine one.
    const float open = 0.6 * grass_noise(xz / 38.0 + 3.1, 0xB0A1u, 0) + 0.4 * grass_noise(xz / 13.0 + 7.7, 0xB0A2u, 0) +
                       0.2 * (grass_noise(xz / 3.3, 0xB0A3u, 0) - 0.5);
    const float bare_at = fields.x > 0.0 ? 0.22 + 0.5 * fields.x : -1.0;
    g.density = smoothstep(bare_at - 0.05, bare_at + 0.15, open);
    const float edge = smoothstep(bare_at - 0.02, bare_at + 0.26, open);
    // Short and wild: a field of heights; wild patches stand twice as tall and dry out, short ones stay fresh.
    const float h = 0.7 * grass_noise(xz / 21.0 + 11.3, 0xB0B1u, 0) + 0.3 * grass_noise(xz / 6.5 + 2.9, 0xB0B2u, 0);
    const float wild = fields.y * smoothstep(0.56, 0.7, h);
    const float lawn = min(fields.y * 2.0, 1.0) * smoothstep(0.42, 0.27, h);
    g.height = lerp(0.55, 1.0, edge) * lerp(1.0, 0.5, lawn) * (1.0 + 1.1 * wild);
    // Tone: broad drifts of lush and dry, the finer drifts of dry tips, wild patches drier, short ones fresher.
    g.tone = saturate(0.5 + 1.1 * (grass_noise(xz / 57.0 + 5.3, 0xB0C1u, 0) - 0.5) +
                      0.8 * (grass_noise(xz / grass_drift_m, 0x5D1Fu, 0) - 0.5) + 0.3 * wild - 0.25 * lawn +
                      0.15 * (1.0 - edge));
    g.value = grass_noise(xz / 9.0 + 1.3, 0xB0D1u, 0);
    // Flowering patches: a share of the blades there are flowers, one species to a patch (by its value).
    const float bloom = 0.75 * grass_noise(xz / 8.5 + 9.1, 0xB0E1u, 0) + 0.25 * grass_noise(xz / 2.7, 0xB0E2u, 0);
    const float bloom_at = 1.02 - 0.6 * fields.z;
    const float in_bloom = fields.z > 0.0 ? smoothstep(bloom_at, bloom_at + 0.08, bloom) : 0.0;
    g.flower = frac(hash * 13.71) < 0.2 * in_bloom * (1.0 - lawn);
    if (g.flower) {
        g.value = grass_noise(xz / 5.0 + 4.4, 0xB0E3u, 0);
    }
    return g;
}

float3 grass_bezier(float3 p0, float3 p1, float3 p2, float3 p3, float t) {
    const float s = 1.0 - t;
    return p0 * (s * s * s) + p1 * (3.0 * s * s * t) + p2 * (3.0 * s * t * t) + p3 * (t * t * t);
}
float3 grass_bezier_tangent(float3 p0, float3 p1, float3 p2, float3 p3, float t) {
    const float s = 1.0 - t;
    return (p1 - p0) * (3.0 * s * s) + (p2 - p1) * (6.0 * s * t) + (p3 - p2) * (3.0 * t * t);
}

/// The tile's per-instance values (InstanceRecord's grass fields).
struct GrassTile {
    float density;  ///< the share of its blades that grow
    float thin_m;   ///< camera distance where half the blades remain
    float end_m;    ///< where every blade has shrunk to nothing
    float wind;     ///< the wind's response
    float patches;  ///< packed patch fields: bare, wild, flowers (grass_unpack3)
};

/// A blade's state this frame, everything but the wind: what its vertices share (each vertex then needs only its place
/// on the curve), so a triangle's three corners, or a vertex's this-frame and last-frame positions, build it once.
struct GrassBlade {
    float3 root;           ///< on the ground, a little sunk
    float3 up;             ///< the ground map's up
    float3 ground_normal;  ///< the drawn ground's
    float3 blade_up;       ///< between the sky's up and the slope's
    float3 facing;         ///< where it leans
    float3 across;
    float3 pw;             ///< its root in render space's frame, wrapped (the noises' coordinates)
    float3 rest_push;      ///< its lean and the trample map's push
    float length_m;        ///< 0: no blade (thinned out, or past the range)
    float width;
    float round_tip;
    float stiffness;
    float hash;
    float distance;
    float far;
    bool flower;  ///< a flower's stalk and head, facing the camera
    float head;   ///< a flower head's half width (m)
    float4 data;  ///< GrassVertex::data
};

/// Blade data `p`, `n`, `t` (the layout above) of a tile with object-to-render `rows`, made into its blade's state;
/// `shadow`: as a shadow caster (blades past grass_shadow_m cast nothing).
GrassBlade grass_blade(GrassFrame f, float4 rows[3], GrassTile tile, float3 p, float3 n, float4 t, bool shadow) {
    GrassBlade b;
    const float3 axis_x = float3(rows[0].x, rows[1].x, rows[2].x);
    const float3 axis_y = float3(rows[0].y, rows[1].y, rows[2].y);
    const float3 axis_z = float3(rows[0].z, rows[1].z, rows[2].z);
    float3 root = axis_x * p.x + axis_y * p.y + axis_z * p.z + float3(rows[0].w, rows[1].w, rows[2].w);
    const float3 up = f.ground_e2.w > 0.5 ? f.ground_up.xyz : normalize(axis_y);
    const float angle = n.x;
    const float rank = n.y;
    const float tip_steps = floor(n.z / 8.0);
    b.stiffness = max(n.z - 8.0 * tip_steps, 0.05);
    b.round_tip = tip_steps / 15.0;
    b.hash = t.w;
    b.up = up;

    // 1. On the ground as drawn; its slope from two more texels (half a meter).
    float3 ground_normal = up;
    float h0;
    // 0 on a ledge: where the map's height steps by more than a meter within 0.6 m (a cave mouth's lip, a skylight's
    // rim, an overhang's edge), its filtered height is between the top and the bottom, in the air (VCH-235).
    float ledge = 1.0;
    if (grass_ground_height(f, root, h0)) {
        root += up * (h0 - dot(root, up));
        float hx;
        float hz;
        const float3 e1 = f.ground_e1.xyz;
        const float3 e2 = f.ground_e2.xyz;
        if (grass_ground_height(f, root + e1 * 0.6, hx) && grass_ground_height(f, root + e2 * 0.6, hz)) {
            ground_normal = normalize(up * 0.6 - e1 * (hx - h0) - e2 * (hz - h0));
            float hxn;
            float hzn;
            float step = max(abs(hx - h0), abs(hz - h0));
            if (grass_ground_height(f, root - e1 * 0.6, hxn) && grass_ground_height(f, root - e2 * 0.6, hzn)) {
                step = max(step, max(abs(hxn - h0), abs(hzn - h0)));
            }
            ledge = saturate((1.4 - step) / 0.4);
        }
    }
    b.ground_normal = ground_normal;

    // 2. Thinning and the end of the range.
    const float d = length(root - f.camera.xyz);
    b.distance = d;
    // The patch fields, world-anchored: bare ground, short and wild grass, tones, flowers.
    b.pw = root + f.world.xyz;
    const float2 ground_xz = float2(dot(b.pw, f.ground_e1.xyz), dot(b.pw, f.ground_e2.xyz));
    const GrassPatch patch = grass_patch(ground_xz, grass_unpack3(tile.patches), t.w);
    const float thin = min(1.0, 0.5 * (tile.thin_m * tile.thin_m) / max(d * d, 1e-4));
    const float keep = max(thin, 0.03) * tile.density * patch.density;
    const float grow = saturate((keep - rank) / max(0.2 * keep, 1e-4));
    const float end = saturate((tile.end_m - d) / max(0.35 * tile.end_m, 1e-3));
    const float tall = (0.7 + 0.6 * grass_noise(ground_xz / (grass_drift_m * 1.7) + 31.7, 0x7A11u, 0)) * patch.height;
    b.flower = patch.flower;
    b.stiffness *= b.flower ? 2.0 : 1.0;  // a flower's stalk stands up to the wind
    // Blades cast shadows near the camera only (the nearest cascades): farther, a blade's shadow is a speck of a
    // texel on its neighbors and the ground, darker than the terrain the field fades into.
    const float casts = shadow ? saturate((grass_shadow_m - d) / (0.3 * grass_shadow_m)) : 1.0;
    b.length_m = t.y * tall * (b.flower ? 1.2 : 1.0) * grow * end * (0.35 + 0.65 * end) * casts * ledge;
    // Survivors widen as blades thin, so the field keeps its coverage in fewer, wider blades.
    const float widen = clamp(1.0 / max(thin, 1e-3), 1.0, 5.0);
    b.width = t.x * widen * lerp(0.6, 1.0, grow);
    b.head = (0.016 + 0.012 * frac(t.w * 7.3)) * sqrt(widen) * lerp(0.6, 1.0, grow);
    b.far = saturate((d - 0.2 * tile.end_m) / (0.6 * tile.end_m));
    b.data.xyz = shadow ? float3(-1.0, -1.0, -1.0) : grass_ground_albedo(f, root);
    b.data.w = grass_pack(b.far, patch.tone, patch.value, b.hash, tile.density, b.flower);
    b.root = root - up * (0.015 + 0.04 * t.y);  // roots a little into the ground

    // 3. The blade's frame: facing (its lean), across, and an up between the sky's and the slope's.
    b.blade_up = normalize(up * 0.7 + ground_normal * 0.3);
    float3 facing = axis_x * cos(angle) + axis_z * sin(angle);
    b.facing = normalize(facing - b.blade_up * dot(facing, b.blade_up) + float3(1e-5, 0.0, 0.0));
    b.across = normalize(cross(b.blade_up, b.facing));
    // Its lean, and the bodies that trampled it.
    b.rest_push = b.facing * (t.z * (b.flower ? 0.35 : 1.0));
    if (b.length_m > 1e-4) {
        b.rest_push += grass_trample(f, root) * (3.2 / sqrt(b.stiffness));
    }
    return b;
}

/// Where the wind pushes the blade's tip with `wind` (render space m/s; w: phase time): gust fronts rolling downwind,
/// a finer noise on them, a flutter per blade; none when `rigid`.
float3 grass_wind_push(GrassBlade b, GrassTile tile, float4 wind, bool rigid) {
    const float speed = length(wind.xyz);
    if (rigid || speed < 1e-3 || tile.wind <= 0.0 || b.length_m <= 1e-4) {
        return float3(0.0, 0.0, 0.0);
    }
    float3 dir = wind.xyz - b.up * dot(wind.xyz, b.up);
    const float flat_speed = length(dir);
    dir = flat_speed > 1e-4 ? dir / flat_speed : b.across;
    const float3 cross_dir = cross(b.up, dir);
    const float u = dot(b.pw, dir) - grass_gust_speed * wind.w;
    const float v = dot(b.pw, cross_dir);
    const float gust = 0.62 * grass_noise(float2(u / grass_gust_m, v / (grass_gust_m * 2.2)), 0x6057u, 300) +
                       0.38 * grass_noise(float2(u / grass_gust2_m, v / (grass_gust2_m * 1.6)), 0x6058u, 800);
    const float drag = speed * speed / (speed * speed + 70.0);
    const float strength = drag * tile.wind / b.stiffness;
    const float sway = sin(wind.w * (5.0 + 3.0 * b.hash) + b.hash * 6.2831853 + u * 0.8) * (0.06 + 0.1 * gust);
    return dir * (strength * (0.15 + 1.35 * gust * gust)) + cross_dir * (strength * sway);
}

/// The vertex at `uv` (across, along) of blade `b` with the wind's push `wind_push`, seen from `camera`.
GrassVertex grass_blade_vertex(GrassBlade b, float3 camera, float3 wind_push, float2 uv) {
    GrassVertex out;
    out.data = b.data;
    if (b.length_m <= 1e-4) {
        out.position = b.root;
        out.normal = b.up;
        return out;
    }
    const float side = uv.x;
    const float along = uv.y;
    float3 push = b.rest_push + wind_push;
    push -= b.blade_up * dot(push, b.blade_up);
    const float bend = length(push);
    // The blade's width stays across its bend: a blade pushed along its own width (the wind or a foot from the side)
    // turns to bend over its flat side, as a real one does, instead of folding into a sliver that vanishes.
    float3 across = b.across;
    if (bend > 1e-3) {
        const float3 bend_dir = push / bend;
        float3 turned = cross(b.blade_up, bend_dir);
        turned *= dot(turned, across) < 0.0 ? -1.0 : 1.0;
        across = normalize(lerp(across, turned, abs(dot(across, bend_dir)) * saturate(bend * 2.0)) + turned * 1e-4);
    }
    // A flower faces the camera from its root (the same for every vertex of it): its head never shows its edge.
    if (b.flower) {
        float3 facing_right = cross(camera - b.root, b.up);
        const float fr = length(facing_right);
        if (fr > 1e-4) {
            facing_right /= fr;
            across = facing_right * (dot(facing_right, across) < 0.0 ? -1.0 : 1.0);
        }
    }

    // 4. The curve: a stiff base, a tip as far over as the push takes it, the chord shortening as it bends.
    const float3 tip_dir = normalize(b.blade_up + push);
    const float3 p0 = b.root;
    const float3 p1 = p0 + normalize(b.blade_up + push * 0.3) * (b.length_m * 0.36);
    const float3 p3 = p0 + tip_dir * (b.length_m * (1.0 - 0.18 * bend / (1.0 + bend)));
    const float3 p2 = lerp(p1, p3, 0.5) + b.blade_up * (b.length_m * 0.14 / (1.0 + bend));
    const float3 center = grass_bezier(p0, p1, p2, p3, along);
    const float3 tangent = normalize(grass_bezier_tangent(p0, p1, p2, p3, max(along, 0.02)) + b.blade_up * 1e-4);

    // Pointed: nearly parallel sides narrowing into the tip; rounded (alien fronds): full width nearly to the end.
    const float pointed = saturate(1.0 - pow(along, 1.6)) * (0.75 + 0.25 * (1.0 - along));
    const float rounded = sqrt(saturate(1.0 - pow(along, 2.5 + 6.0 * b.round_tip)));
    const float profile = lerp(pointed, rounded, b.round_tip);
    float half_width = 0.5 * b.width * profile;
    if (b.flower) {
        // A thin stalk, then a head widening to the last ring below the tip (a spike of blossom).
        half_width = lerp(0.12 * b.width, b.head, smoothstep(0.5, 0.72, along));
    }
    const float s = side * 2.0 - 1.0;
    // Seen edge-on (its width along the view) a blade disappears: push its edges apart across the screen, at right
    // angles to both the blade and the view, as far as its width is lost. Measured in 3D, not on the horizontal
    // plane: looking down at a standing blade, or at one lying flat, shows its width, and the horizontal sideways
    // directions there were ill-defined: they spun and thickened blades into dark bars as the camera turned
    // (VCH-225).
    const float3 view = normalize(camera - center + b.up * 1e-4);
    float3 face = cross(tangent, across);
    const float3 sideways = cross(tangent, view);
    const float sideways_len = length(sideways);
    float thicken = 0.0;
    float3 screen_right = across;
    if (sideways_len > 0.05 && !b.flower) {
        const float lost = abs(dot(across, view));
        // Where the blade lies flat (trampled, or a tip bent over) it stays flat: thickened, it would stand up again.
        thicken = lost * lost * saturate((sideways_len - 0.05) / 0.25) * saturate(abs(dot(tangent, b.up)) * 1.6);
        screen_right = sideways / sideways_len;
        screen_right *= dot(screen_right, across) < 0.0 ? -1.0 : 1.0;
    }
    out.position = center + across * (s * half_width) + screen_right * (s * half_width * 0.9 * thicken);

    // Normals: the blade's face, rolled across it (two normals blended: a rounded blade), toward the ground's normal
    // with distance (far blades are sub-pixel: their own normals alias in the specular).
    face = normalize(face);
    const float3 normal = normalize(face + across * (s * (b.flower ? 0.4 : 0.9)));
    const float settle = max(saturate((b.distance - 4.0) / 30.0) * 0.85, b.far);
    out.normal = normalize(lerp(normal, b.ground_normal, settle));
    return out;
}

/// One grass vertex: `rows` the tile's object-to-render transform, `p`, `n`, `t`, `uv` its stored data (layout
/// above), `before` last frame's wind (motion vectors), `rigid` no wind at all (far shadow cascades), `shadow` as a
/// shadow caster.
GrassVertex grass_vertex(GrassFrame f, float4 rows[3], GrassTile tile, float3 p, float3 n, float4 t, float2 uv,
                         bool before, bool rigid, bool shadow) {
    const GrassBlade b = grass_blade(f, rows, tile, p, n, t, shadow);
    return grass_blade_vertex(b, f.camera.xyz, grass_wind_push(b, tile, before ? f.wind_before : f.wind, rigid), uv);
}
