// The scene on the GPU, as both renderers read it (ADR 0093, ADR 0041): instance, material, light and emitter
// records, surface reconstruction from barycentrics, alpha coverage, and photo mode's ray tracing with alpha
// continuation. Entry points fill `veach_scene` from their parameters before calling anything here. Layouts
// mirror render::InstanceRecord, LightRecord and EmissiveTriangle (render/src/scene_records.hpp).

import veach.bindless;
import veach.grass;
import veach.impostor;
import veach.material;
import veach.materials_generated;  // evaluateSurface(kind, c), evaluateAlpha(kind, c)
import veach.random;

/// Mirrors render::InstanceRecord: 336 bytes per instance, in the GPU scene's persistent buffer (ADR 0093).
struct InstanceRecord {
    DescriptorHandle<StructuredBuffer<float>> vertices;  ///< 12 floats per vertex: position, normal, tangent, uv
    DescriptorHandle<StructuredBuffer<uint>> indices;
    DescriptorHandle<StructuredBuffer<uint>> slots;  ///< material slot per triangle
    uint material_base;                                 ///< slot 0's index in the material buffer
    uint flags;                                         ///< instance_has_alpha, instance_cone_culling
    float4 object_to_world[3];           ///< rows of a 3x4 matrix: render space from object
    float4 normal_to_world[3];           ///< rows of the inverse transpose
    float4 previous_object_to_world[3];  ///< last frame's, in this frame's render space (motion vectors)
    // Meshlets (ADR 0011): 8 uints per meshlet (offsets, counts, slot, lod, parent, flags), a mesh vertex index
    // per meshlet vertex, 3 local vertex indices packed per triangle, and 3 float4s of bounds per meshlet (sphere,
    // normal cone, error).
    DescriptorHandle<StructuredBuffer<uint>> meshlets;
    DescriptorHandle<StructuredBuffer<uint>> meshlet_vertices;
    DescriptorHandle<StructuredBuffer<uint>> meshlet_triangles;
    DescriptorHandle<StructuredBuffer<float4>> meshlet_bounds;
    float4 sphere;  ///< object space: center, radius
    uint meshlet_count;
    uint id;  ///< 24 bits from the drawing entity, the same every frame: what temporal AA tells surfaces apart by
    uint material_wraps_xy;  ///< MeshDraw::material_wraps: two signed 16-bit halves (x low), then z
    uint material_wraps_z;
    // MeshDraw::material_origin (three floats, not a float3: Metal would align a float3 to 16 bytes).
    float material_origin_x;
    float material_origin_y;
    float material_origin_z;
    float dissolve;  ///< MeshDraw::dissolve: 0 whole, (0, 1] appearing, [-1, 0) disappearing
    /// Wind (VCH-181, sway_position): per vertex, up to three float4s of the branches it moves with (ADR 0117's branch
    /// hierarchy: origin, packed length, phase and kind; RuntimeMesh::deform). Invalid: the whole mesh bends by height.
    DescriptorHandle<StructuredBuffer<float4>> deform;
    float sway_height;  ///< object space: the height the bend is measured against; 0: rigid (no wind)
    float blend_m;      ///< MeshDraw::blend_m: the MeshBlend seam width in meters (VCH-177); 0: no blending
    float4 wind;         ///< object space: the wind (m/s, times the draw's response); w: its phase time in seconds
    float4 wind_before;  ///< the same, last frame (motion vectors)
    // A tile of grass blades (instance_grass; veach/grass.slang): its vertices are blade data.
    DescriptorHandle<StructuredBuffer<GrassFrame>> grass;  ///< this frame's ground, trample map and wind
    float grass_density;  ///< the share of the tile's blades that grow
    float grass_thin_m;   ///< camera distance where half its blades remain
    float grass_end_m;    ///< where they have shrunk to nothing
    float grass_reach;    ///< object space: how far a vertex may move from its root (culling)
    float grass_wind;     ///< the wind's response
    float grass_patches;  ///< bare, wild and flowering patches, 8 bits each (MeshData::grass_patches)
};

/// MeshDraw::material_wraps as floats (whole periods, small integers: exact).
float3 material_wraps_of(InstanceRecord inst) {
    return float3(float(int(inst.material_wraps_xy << 16) >> 16), float(int(inst.material_wraps_xy) >> 16),
                  float(int(inst.material_wraps_z << 16) >> 16));
}

/// Whether a dissolving instance casts shadows this frame: the appearing one from 0.5 on, the disappearing one before.
bool dissolve_casts(float dissolve) {
    return dissolve == 0.0 || (dissolve > 0.0 ? dissolve >= 0.5 : -dissolve < 0.5);
}

/// Whether a dissolving instance covers `pixel` in frame `frame`: a noise per pixel (interleaved gradient noise,
/// shifted every frame so temporal AA averages the two LODs), below `dissolve` for the appearing one and at or above
/// its magnitude for the disappearing one, so the two cover each pixel exactly once.
bool dissolve_covers(float dissolve, float2 pixel, uint frame) {
    if (dissolve == 0.0) {
        return true;
    }
    const float2 p = floor(pixel) + float(frame % 64u) * float2(5.588238, 5.588238);
    const float noise = frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
    return dissolve > 0.0 ? noise < dissolve : noise >= -dissolve;
}

static const uint instance_has_alpha = 1;     ///< some slot is alpha-masked or blended
static const uint instance_cone_culling = 2;  ///< uniform scale, not mirrored: normal cones hold in render space
static const uint instance_has_deform = 4;    ///< `deform` holds per-vertex branch data (wind, VCH-181)
static const uint instance_ground = 8;        ///< a ground draw (render::MeshDraw::ground)
static const uint instance_camera_only = 16;  ///< the camera's views alone draw it (an instance batch's LOD...)
static const uint instance_shadow_only = 32;  ///< ...whose shadow comes from this coarser one (ADR 0133)
static const uint instance_weathers = 128;  ///< snow settles on it: an instance batch's plant or rock (VCH-224)
static const uint instance_grass = 64;        ///< a tile of grass blades: vertices are blade data (veach/grass.slang)
static const uint instance_impostor = 256;    ///< impostor quads: vertices are impostor data (veach/impostor.slang)
static const uint instance_bake = 512;        ///< drawn by an impostor bake alone: no view culls or draws it

static const uint light_directional = 0;
static const uint light_point = 1;
static const uint light_spot = 2;

/// Mirrors render::LightRecord: a punctual light, 64 bytes.
struct LightRecord {
    float4 position;   ///< world
    float4 direction;  ///< where it shines (−Z of its transform)
    float4 radiance;   ///< color x intensity: lux (directional) or candela (point, spot)
    float cos_inner;
    float cos_outer;
    uint kind;
    float size;  ///< sphere radius (point, spot) or angular radius (directional); 0 = punctual (ADR 0036)
};

/// Mirrors render::EmissiveTriangle: picked with probability proportional to area x material weight.
struct EmissiveTriangle {
    uint instance;
    uint primitive;
    float cdf;  ///< inclusive running sum, normalized to 1
    float pad;
    // World-space corners: w of p0 is the material's emissive weight, w of p1 is 1 if the material is double sided.
    float4 p0;
    float4 p1;
    float4 p2;
};

/// What the scene functions read. Copied from the entry point's parameters.
struct SceneData {
    DescriptorHandle<RaytracingAccelerationStructure> tlas;
    DescriptorHandle<StructuredBuffer<InstanceRecord>> instances;
    DescriptorHandle<StructuredBuffer<MaterialRecord>> materials;
    DescriptorHandle<StructuredBuffer<LightRecord>> lights;
    DescriptorHandle<StructuredBuffer<EmissiveTriangle>> emissive;
    uint light_count;
    uint emissive_count;
    float emissive_total_weight;  ///< sum of area x weight over every emissive triangle
    uint flags;                   ///< scene_has_alpha
};
static SceneData veach_scene;  // filled by the entry point before any use

// TLAS instance masks (render::SceneRenderer): visibility rays find opaque occluders with a query that stops at
// any hit, and only the alpha-tested instances need the closest-hit search with coverage tests.
static const uint instance_mask_opaque = 1;  ///< no masked or blended slot
static const uint instance_mask_alpha = 2;   ///< some slot is masked or blended (instance_has_alpha)
static const uint scene_has_alpha = 1;       ///< SceneData::flags: some instance is alpha-tested

// ---- geometry ---------------------------------------------------------------------------------------------

float3 to_world(float4 rows[3], float3 p, float w) {
    const float4 v = float4(p, w);
    return float3(dot(rows[0], v), dot(rows[1], v), dot(rows[2], v));
}

struct Corner {
    float3 position;
    float3 normal;
    float4 tangent;
    float2 uv;
};

// An instance's buffers differ from hit to hit across a wave, so every access goes through `nonuniform`.
float vertex_float(InstanceRecord inst, uint i) {
    return nonuniform(inst.vertices)[i];
}
uint vertex_index(InstanceRecord inst, uint i) {
    return nonuniform(inst.indices)[i];
}
uint slot_of(InstanceRecord inst, uint primitive) {
    return nonuniform(inst.slots)[primitive];
}

// ---- wind (VCH-181): plants bend in the visibility pass, the shadow casters and the shading's reconstruction alike,
// all through fetch(), so every pass sees the same bent triangle. Only the position moves (normals keep their rest
// direction: the bend is small). Frequencies are whole multiples of 2 pi / 600 s, so a phase time wrapped to 600 s
// never jumps (render::wind_period_s).

static const float wind_omega = 6.283185307179586 / 600.0;

/// Where object-space point `p` (vertex `vertex`) is in `wind` (object-space m/s times the draw's response; w: phase
/// time in seconds). The whole plant leans with the wind and sways around the lean as gusts come and go, growing with
/// the square of the height; with per-vertex branch data (ADR 0117's hierarchy, RuntimeMesh::deform: up to three
/// branches from the first level down) each branch also bends about its own origin, its children carried along (a
/// child's vertices are evaluated against every ancestor's bend, so they stay attached), and leaves flutter.
float3 sway_position(InstanceRecord inst, uint vertex, float3 p, float4 wind) {
    const float height = inst.sway_height;
    const float speed = length(wind.xyz);
    if (height <= 0.0 || speed < 1e-3) {
        return p;
    }
    const float3 dir = wind.xyz / speed;
    const float t = wind.w;
    // Drag grows with the square of the speed and saturates: a plant leans further in a gale, never flat.
    const float push = speed * speed / (speed * speed + 80.0);
    const float gust = 0.7 + 0.22 * sin(t * wind_omega * 76.0) + 0.08 * sin(t * wind_omega * 191.0 + 1.3);
    const float h = max(p.y, 0.0) / height;
    const float lean = 0.14 * push * gust * h * h;
    float3 q = p + dir * (lean * height);
    q.y -= 0.5 * lean * lean * height;  // a lean keeps the plant's length, roughly
    if ((inst.flags & instance_has_deform) == 0) {
        return q;
    }
    const float3 across = normalize(float3(-dir.z, 0.0, dir.x) + float3(1e-4, 0.0, 0.0));
    for (uint k = 0; k < 3; ++k) {
        const float4 b = nonuniform(inst.deform)[vertex * 3 + k];
        const uint packed = asuint(b.w);
        const float reach = float(packed & 0xFFFFu) * 0.01;  // the branch's length, object space
        if (reach <= 0.0) {
            continue;
        }
        const float phase = float((packed >> 16) & 0xFFu) * (6.283185307179586 / 256.0);
        const uint kind = packed >> 24;  // 1 to 3: a branch of that level; 4: a leaf
        const float r = saturate(length(p - b.xyz) / reach);
        if (kind >= 4) {
            const float flutter = sin(t * wind_omega * 1150.0 + phase) + 0.5 * sin(t * wind_omega * 1730.0 + 1.7 * phase);
            q += (across * 0.7 + float3(0.0, 0.5, 0.0)) * (0.07 * reach * push * (0.4 + gust) * r * flutter);
            continue;
        }
        const float stiff = 1.0 / (1.0 + 0.35 * float(kind - 1));
        const float s = 0.65 * sin(t * wind_omega * (210.0 + 40.0 * float(kind)) + phase) +
                        0.35 * sin(t * wind_omega * 530.0 + 2.1 * phase);
        const float amount = 0.1 * reach * push * r * r / stiff;
        q += dir * (amount * (0.55 + 0.45 * s * gust)) + across * (0.35 * amount * s) + float3(0.0, 0.25 * amount * s, 0.0);
    }
    return q;
}

/// A vertex as the mesh stores it, at rest (no wind).
Corner fetch_rest(InstanceRecord inst, uint vertex) {
    const uint b = vertex * 12;
    Corner c;
    c.position = float3(vertex_float(inst, b), vertex_float(inst, b + 1), vertex_float(inst, b + 2));
    c.normal = float3(vertex_float(inst, b + 3), vertex_float(inst, b + 4), vertex_float(inst, b + 5));
    c.tangent = float4(vertex_float(inst, b + 6), vertex_float(inst, b + 7), vertex_float(inst, b + 8), vertex_float(inst, b + 9));
    c.uv = float2(vertex_float(inst, b + 10), vertex_float(inst, b + 11));
    return c;
}

GrassTile grass_tile_of(InstanceRecord inst) {
    GrassTile tile;
    tile.density = inst.grass_density;
    tile.thin_m = inst.grass_thin_m;
    tile.end_m = inst.grass_end_m;
    tile.wind = inst.grass_wind;
    tile.patches = inst.grass_patches;
    return tile;
}

/// Render space to the instance's object space (the inverse of the linear part is the transpose of normal_to_world's).
Corner grass_object_corner(InstanceRecord inst, GrassVertex g, float2 uv) {
    const float3 d = g.position - float3(inst.object_to_world[0].w, inst.object_to_world[1].w,
                                         inst.object_to_world[2].w);
    Corner c;
    c.position = inst.normal_to_world[0].xyz * d.x + inst.normal_to_world[1].xyz * d.y + inst.normal_to_world[2].xyz * d.z;
    c.normal = inst.object_to_world[0].xyz * g.normal.x + inst.object_to_world[1].xyz * g.normal.y +
               inst.object_to_world[2].xyz * g.normal.z;
    c.tangent = g.data;
    c.uv = uv;
    return c;
}

/// A grass vertex (instance_grass) made into its blade (veach/grass.slang), in object space: position and normal,
/// and in the tangent what the material reads per blade (the ground's albedo, packed values). `before`: last frame's
/// wind; `rigid`: no wind; `shadow`: as a shadow caster.
Corner grass_corner(InstanceRecord inst, uint vertex, bool before, bool rigid, bool shadow) {
    const Corner rest = fetch_rest(inst, vertex);
    const GrassFrame f = nonuniform(inst.grass)[0];
    const GrassVertex g = grass_vertex(f, inst.object_to_world, grass_tile_of(inst), rest.position, rest.normal,
                                       rest.tangent, rest.uv, before, rigid, shadow);
    return grass_object_corner(inst, g, rest.uv);
}

/// A grass triangle's three corners this frame: every corner of a triangle belongs to one blade, built once.
void grass_triangle(InstanceRecord inst, uint3 vertices, out Corner c0, out Corner c1, out Corner c2) {
    const Corner r0 = fetch_rest(inst, vertices.x);
    const float2 uv1 = float2(vertex_float(inst, vertices.y * 12 + 10), vertex_float(inst, vertices.y * 12 + 11));
    const float2 uv2 = float2(vertex_float(inst, vertices.z * 12 + 10), vertex_float(inst, vertices.z * 12 + 11));
    const GrassFrame f = nonuniform(inst.grass)[0];
    const GrassTile tile = grass_tile_of(inst);
    const GrassBlade b = grass_blade(f, inst.object_to_world, tile, r0.position, r0.normal, r0.tangent, false);
    const float3 push = grass_wind_push(b, tile, f.wind, false);
    c0 = grass_object_corner(inst, grass_blade_vertex(b, f.camera.xyz, push, r0.uv), r0.uv);
    c1 = grass_object_corner(inst, grass_blade_vertex(b, f.camera.xyz, push, uv1), uv1);
    c2 = grass_object_corner(inst, grass_blade_vertex(b, f.camera.xyz, push, uv2), uv2);
}

/// Which way impostor quads face (ADR 0149): toward the camera (GrassFrame::camera) when zero, else toward this
/// render-space direction: a shadow caster's quad faces the sun (realtime_visibility.slang's shadow entry points set it).
static float3 veach_impostor_light = float3(0.0, 0.0, 0.0);

/// An impostor vertex (instance_impostor, veach/impostor.slang) made into its quad's corner, in object space: the
/// position, the model's up as the normal and its x axis as the tangent (NatureImpostor turns the atlas's normals
/// with them), and the uv carrying the frame coordinates and the corner.
Corner impostor_vertex(InstanceRecord inst, uint vertex) {
    const Corner rest = fetch_rest(inst, vertex);
    const ImpostorFrame frame = impostor_frame_of(rest.normal, rest.tangent.xyz);
    // Stored as an upright square's corner (render::impostor_quad): its center back from the corner.
    const float3 center = rest.position - (frame.x * (rest.uv.x * 2.0 - 1.0) + frame.y * (rest.uv.y * 2.0 - 1.0)) *
                                              rest.tangent.w;
    float3 toward;
    if (dot(veach_impostor_light, veach_impostor_light) > 0.0) {
        toward = veach_impostor_light;
    } else {
        const GrassFrame f = nonuniform(inst.grass)[0];
        toward = f.camera.xyz - to_world(inst.object_to_world, center, 1.0);
    }
    // Into object space (the inverse of the linear part is the transpose of normal_to_world's rows).
    float3 t = inst.normal_to_world[0].xyz * toward.x + inst.normal_to_world[1].xyz * toward.y +
               inst.normal_to_world[2].xyz * toward.z;
    t = normalize(t + float3(0.0, 1e-9, 0.0));
    Corner c;
    c.position = impostor_corner(frame, center, rest.tangent.w, t, rest.uv, c.uv);
    c.normal = frame.y;
    c.tangent = float4(frame.x, 1.0);
    return c;
}

/// A vertex's object-space positions this frame and last frame (motion vectors), its blade built once for both.
void vertex_positions(InstanceRecord inst, uint vertex, out float3 now, out float3 before) {
    if ((inst.flags & instance_impostor) != 0) {
        now = impostor_vertex(inst, vertex).position;
        before = now;  // a quad turning with a camera kilometers away moves by a fraction of a pixel
        return;
    }
    if ((inst.flags & instance_grass) != 0) {
        const Corner rest = fetch_rest(inst, vertex);
        const GrassFrame f = nonuniform(inst.grass)[0];
        const GrassTile tile = grass_tile_of(inst);
        const GrassBlade b = grass_blade(f, inst.object_to_world, tile, rest.position, rest.normal, rest.tangent, false);
        now = grass_object_corner(inst, grass_blade_vertex(b, f.camera.xyz, grass_wind_push(b, tile, f.wind, false),
                                                           rest.uv), rest.uv).position;
        before = grass_object_corner(inst, grass_blade_vertex(b, f.camera.xyz,
                                                              grass_wind_push(b, tile, f.wind_before, false), rest.uv),
                                     rest.uv).position;
        return;
    }
    const uint b = vertex * 12;
    const float3 rest = float3(vertex_float(inst, b), vertex_float(inst, b + 1), vertex_float(inst, b + 2));
    now = sway_position(inst, vertex, rest, inst.wind);
    before = sway_position(inst, vertex, rest, inst.wind_before);
}

/// A vertex's object-space position this frame (`before`: with last frame's wind; `rigid`: without the wind's sway;
/// `shadow`: as a shadow caster, which a far grass blade is not).
float3 vertex_position(InstanceRecord inst, uint vertex, bool before, bool rigid, bool shadow) {
    if ((inst.flags & instance_impostor) != 0) {
        return impostor_vertex(inst, vertex).position;
    }
    if ((inst.flags & instance_grass) != 0) {
        return grass_corner(inst, vertex, before, rigid, shadow).position;
    }
    const uint b = vertex * 12;
    const float3 rest = float3(vertex_float(inst, b), vertex_float(inst, b + 1), vertex_float(inst, b + 2));
    return rigid ? rest : sway_position(inst, vertex, rest, before ? inst.wind_before : inst.wind);
}

/// A vertex where it is this frame: bent by the wind (sway_position), or made into its blade (grass).
Corner fetch(InstanceRecord inst, uint vertex) {
    if ((inst.flags & instance_impostor) != 0) {
        return impostor_vertex(inst, vertex);
    }
    if ((inst.flags & instance_grass) != 0) {
        return grass_corner(inst, vertex, false, false, false);
    }
    Corner c = fetch_rest(inst, vertex);
    c.position = sway_position(inst, vertex, c.position, inst.wind);
    return c;
}

/// A vertex's uv as a pass draws it: an impostor's carries its frame coordinates (impostor_vertex).
float2 vertex_uv(InstanceRecord inst, uint vertex) {
    if ((inst.flags & instance_impostor) != 0) {
        return impostor_vertex(inst, vertex).uv;
    }
    return float2(vertex_float(inst, vertex * 12 + 10), vertex_float(inst, vertex * 12 + 11));
}

struct TriangleHit {
    SurfaceInput surface;
    MaterialRecord material;
    float area;  ///< world space
    bool front;  ///< the ray hit the side the vertex winding faces
};

/// A triangle by its mesh vertex indices and material slot: what a ray hit (index buffer) or a visibility-buffer
/// pixel (meshlet) names.
struct TriangleRef {
    uint3 vertices;
    uint slot;
};

TriangleRef triangle_of(InstanceRecord inst, uint primitive) {
    TriangleRef t;
    t.vertices = uint3(vertex_index(inst, primitive * 3), vertex_index(inst, primitive * 3 + 1),
                       vertex_index(inst, primitive * 3 + 2));
    t.slot = slot_of(inst, primitive);
    return t;
}

TriangleRef meshlet_triangle(InstanceRecord inst, uint meshlet, uint triangle) {
    const uint vertex_offset = nonuniform(inst.meshlets)[meshlet * 8];
    const uint triangle_offset = nonuniform(inst.meshlets)[meshlet * 8 + 1];
    const uint packed = nonuniform(inst.meshlet_triangles)[triangle_offset + triangle];
    TriangleRef t;
    t.vertices = uint3(nonuniform(inst.meshlet_vertices)[vertex_offset + (packed & 0xFFu)],
                       nonuniform(inst.meshlet_vertices)[vertex_offset + ((packed >> 8) & 0xFFu)],
                       nonuniform(inst.meshlet_vertices)[vertex_offset + ((packed >> 16) & 0xFFu)]);
    t.slot = nonuniform(inst.meshlets)[meshlet * 8 + 4];
    return t;
}

/// Object-space positions of a triangle's corners.
float3x3 triangle_positions(InstanceRecord inst, TriangleRef t) {
    if ((inst.flags & instance_grass) != 0) {
        Corner c0;
        Corner c1;
        Corner c2;
        grass_triangle(inst, t.vertices, c0, c1, c2);
        return float3x3(c0.position, c1.position, c2.position);
    }
    return float3x3(fetch(inst, t.vertices.x).position, fetch(inst, t.vertices.y).position,
                    fetch(inst, t.vertices.z).position);
}

TriangleHit surface_at(uint instance_index, uint primitive, float2 bary, float3 view_origin) {
    const InstanceRecord inst = veach_scene.instances[instance_index];
    return surface_of(inst, triangle_of(inst, primitive), bary, view_origin);
}

/// The surface at barycentrics (u, v) of a triangle, seen from `view_origin`. UV gradients are zero (mip 0); the
/// real-time renderer sets them from neighboring pixels.
/// A triangle's corners this frame (fetch(), a grass blade built once for all three).
void triangle_corners(InstanceRecord inst, TriangleRef tri, out Corner c0, out Corner c1, out Corner c2) {
    if ((inst.flags & instance_grass) != 0) {
        grass_triangle(inst, tri.vertices, c0, c1, c2);
    } else {
        c0 = fetch(inst, tri.vertices.x);
        c1 = fetch(inst, tri.vertices.y);
        c2 = fetch(inst, tri.vertices.z);
    }
}

TriangleHit surface_of(InstanceRecord inst, TriangleRef tri, float2 bary, float3 view_origin) {
    Corner c0;
    Corner c1;
    Corner c2;
    triangle_corners(inst, tri, c0, c1, c2);
    return surface_of_corners(inst, tri, c0, c1, c2, bary, view_origin);
}

/// surface_of() with the triangle's corners already fetched (the shading reads them for its ray first).
TriangleHit surface_of_corners(InstanceRecord inst, TriangleRef tri, Corner c0, Corner c1, Corner c2, float2 bary,
                               float3 view_origin) {
    const float3 w = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
    const float3 p0 = to_world(inst.object_to_world, c0.position, 1.0);
    const float3 p1 = to_world(inst.object_to_world, c1.position, 1.0);
    const float3 p2 = to_world(inst.object_to_world, c2.position, 1.0);
    TriangleHit hit;
    const float3 cross_edges = cross(p1 - p0, p2 - p0);
    hit.area = 0.5 * length(cross_edges);
    float3 geometric = normalize(cross_edges);
    hit.surface.position = p0 * w.x + p1 * w.y + p2 * w.z;
    hit.surface.view = normalize(view_origin - hit.surface.position);
    float3 normal = normalize(to_world(inst.normal_to_world, c0.normal * w.x + c1.normal * w.y + c2.normal * w.z, 0.0));
    const float4 t = c0.tangent * w.x + c1.tangent * w.y + c2.tangent * w.z;
    hit.surface.tangent = float4(to_world(inst.object_to_world, t.xyz, 0.0), t.w);
    hit.surface.uv = c0.uv * w.x + c1.uv * w.y + c2.uv * w.z;
    hit.surface.uv_dx = float2(0.0, 0.0);
    hit.surface.uv_dy = float2(0.0, 0.0);
    hit.surface.object_position = c0.position * w.x + c1.position * w.y + c2.position * w.z;
    float3 object_normal = c0.normal * w.x + c1.normal * w.y + c2.normal * w.z;
    const float object_normal_length = length(object_normal);
    object_normal = object_normal_length > 1e-20 ? object_normal / object_normal_length : float3(0.0, 1.0, 0.0);
    hit.surface.object_tangent = t;
    hit.surface.object_dx = float3(0.0, 0.0, 0.0);
    hit.surface.object_dy = float3(0.0, 0.0, 0.0);
    hit.surface.material_origin = float3(inst.material_origin_x, inst.material_origin_y, inst.material_origin_z);
    hit.surface.material_wraps = material_wraps_of(inst);
    hit.surface.object_to_world = float3x3(inst.object_to_world[0].xyz, inst.object_to_world[1].xyz,
                                           inst.object_to_world[2].xyz);
    hit.material = veach_scene.materials[inst.material_base + tri.slot];
    // Every surface is two-sided for the path tracer; `front` remembers which side was hit (emission is one-sided).
    hit.front = dot(geometric, hit.surface.view) >= 0.0;
    if (!hit.front) {
        geometric = -geometric;
        // A double-sided material is a thin sheet: seen from behind, its normal turns with it (glTF). A single-sided
        // one bounds a solid whose vertex normals are the surface: they turn only if they face away from the viewer.
        // A thin triangle standing in a smooth surface (a fold, a Transvoxel transition cell in a chunk's face plane)
        // is seen from behind while its vertex normals face the camera; turning those shaded it dark (VCH-108).
        if ((inst.flags & instance_grass) != 0) {
            // A blade's normal leans toward the ground's with distance (veach/grass.slang): seen from behind, only
            // the part across the blade turns, as a leaf's (ADR 0133), so a far blade's stays up.
            const float3 g_world = -geometric;
            normal = normal - 2.0 * dot(normal, g_world) * g_world;
            object_normal = normalize(inst.object_to_world[0].xyz * normal.x + inst.object_to_world[1].xyz * normal.y +
                                      inst.object_to_world[2].xyz * normal.z);
        } else if ((hit.material.flags & material_double_sided) != 0 || dot(normal, hit.surface.view) < 0.0) {
            normal = -normal;
            object_normal = -object_normal;
        }
    }
    hit.surface.geometric_normal = geometric;
    hit.surface.side = hit.front ? 1.0 : -1.0;
    hit.surface.normal = normal;
    hit.surface.object_normal = object_normal;
    return hit;
}

/// Alpha coverage at a hit: mask tests the cutoff, blend is stochastic (ADR 0041). Minimal on purpose (the
/// material and one UV): it runs for every masked or blended surface a ray meets.
bool covered(uint instance_index, uint primitive, float2 bary, inout Rng rng) {
    const InstanceRecord inst = veach_scene.instances[instance_index];
    const MaterialRecord material = veach_scene.materials[inst.material_base + slot_of(inst, primitive)];
    if ((material.flags & (material_alpha_mask | material_alpha_blend)) == 0) {
        return true;
    }
    const float3 w = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
    float2 uv = float2(0.0, 0.0);
    for (uint k = 0; k < 3; ++k) {
        const uint b = vertex_index(inst, primitive * 3 + k) * 12 + 10;
        uv += float2(vertex_float(inst, b), vertex_float(inst, b + 1)) * w[k];
    }
    SurfaceInput surface = {};  // alpha needs only the UV
    surface.uv = uv;
    MaterialContext ctx = { surface, material };
    const float alpha = evaluateAlpha(material.kind, ctx);
    if ((material.flags & material_alpha_mask) != 0) {
        return alpha >= material.alpha_cutoff;
    }
    return rng.next() < alpha;
}

struct Trace {
    bool hit;
    uint instance;
    uint primitive;
    float2 bary;
    float t;
};

/// The closest covered hit. Everything is traced as opaque; when the closest hit is a transparent texel of a
/// masked or blended surface, the same ray continues just past it. That is deterministic on every backend,
/// unlike committing non-opaque candidates, whose results varied run to run on Metal (and whose inlined
/// candidate loop crashed Metal's shader compiler).
static const uint max_trace_layers = 64;

Trace trace(float3 origin, float3 direction, float tmax, inout Rng rng, uint instance_mask = 0xFF) {
    Trace result;
    result.hit = false;
    result.instance = 0;
    result.primitive = 0;
    result.bary = float2(0.0, 0.0);
    result.t = 0.0;
    float tmin = 0.0;
    // One query object, traced again per layer: a query allocated inside the loop is a new allocation per
    // iteration in DXIL.
    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    // Dense foliage puts dozens of transparent texels on one ray. A ray that runs out of layers stops at the last one
    // it reached, as if covered: reporting a miss would let it see the sky through a canopy (VCH-064).
    for (uint layer = 0; layer < max_trace_layers; ++layer) {
        RayDesc ray;
        ray.Origin = origin;
        ray.Direction = direction;
        ray.TMin = tmin;
        ray.TMax = tmax;
        query.TraceRayInline(veach_scene.tlas, RAY_FLAG_NONE, instance_mask, ray);
        while (query.Proceed()) {
        }
        if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
            result.hit = false;
            return result;
        }
        const uint instance = query.CommittedInstanceIndex();
        const uint primitive = query.CommittedPrimitiveIndex();
        const float2 bary = query.CommittedTriangleBarycentrics();
        const float t = query.CommittedRayT();
        // Only instances with a masked or blended slot pay for the coverage test: an optimization. (WARP's
        // device removal blamed on this test came from handles used without `nonuniform`, ADR 0027.)
        const bool opaque = (veach_scene.instances[instance].flags & instance_has_alpha) == 0;
        result.hit = true;
        result.instance = instance;
        result.primitive = primitive;
        result.bary = bary;
        result.t = t;
        if (opaque || covered(instance, primitive, bary, rng)) {
            return result;
        }
        tmin = t * (1.0 + 1e-5) + 1e-5;
    }
    return result;
}

/// Shadow rays start a little off the surface along the geometric normal, on the side they leave from.
float3 offset_origin(float3 p, float3 geometric, float3 direction) {
    return p + geometric * (dot(geometric, direction) >= 0.0 ? 1e-3 : -1e-3);
}

/// Whether nothing covers the segment (ADR 0041). Opaque instances first, with a query that ends at the first hit
/// it finds; then the alpha-tested ones in one traversal that tests each candidate's coverage and ends at the first
/// covered texel. Rays that need the closest hit (trace()) force everything opaque and continue past transparent
/// texels instead.
bool visible(float3 from, float3 to_direction, float distance, inout Rng rng) {
    RayDesc ray;
    ray.Origin = from;
    ray.Direction = to_direction;
    ray.TMin = 0.0;
    ray.TMax = distance;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> opaque;
    opaque.TraceRayInline(veach_scene.tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH,
                          instance_mask_opaque, ray);
    while (opaque.Proceed()) {
    }
    if (opaque.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        return false;
    }
    if ((veach_scene.flags & scene_has_alpha) == 0) {
        return true;
    }
    RayQuery<RAY_FLAG_NONE> alpha;
    alpha.TraceRayInline(veach_scene.tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, instance_mask_alpha, ray);
    while (alpha.Proceed()) {
        if (alpha.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            covered(alpha.CandidateInstanceIndex(), alpha.CandidatePrimitiveIndex(),
                    alpha.CandidateTriangleBarycentrics(), rng)) {
            alpha.CommitNonOpaqueTriangleHit();
        }
    }
    return alpha.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
}

/// Whether the light at `distance` along `l` reaches surface point p (geometric normal g); `distance` >= 1e29 means
/// a directional light. The ray starts pushed off the surface and is aimed from there at the light point itself:
/// keeping the unpushed direction and length would move the segment's end by the push, into an emitter that is
/// close and oblique, which hid the brightest light samples of an emitter beside the surface.
bool light_visible(float3 p, float3 g, float3 l, float distance, inout Rng rng) {
    const float3 from = offset_origin(p, g, l);
    if (distance >= 1e29) {
        return visible(from, l, distance, rng);
    }
    const float3 to_light = p + l * distance - from;
    const float length_to_light = length(to_light);
    return visible(from, to_light / length_to_light, length_to_light * 0.999, rng);
}
