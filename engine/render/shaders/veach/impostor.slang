// Impostors (ADR 0149, docs/guides/scatter.md): a model baked from impostor_frames x impostor_frames directions over
// the upper hemisphere (a hemi-octahedral grid, Brucks 2018) into an atlas of its albedo and coverage and of its
// shading normal and light transmission, then drawn far away as one quad facing the viewer, its three nearest frames
// blended. The same functions place the frames in the bake (realtime_visibility.slang's impostor_bake_*), build the
// quad in every pass (scene.slang, instance_impostor) and sample the atlas (nature_materials.slang's NatureImpostor),
// so they always agree. render::impostor_frame_direction mirrors impostor_decode on the CPU.
//
// An impostor vertex (render::impostor_quad): position = a corner of an upright square around the capture's center
// (its uv says which), normal = the model's up, tangent.xyz =
// its x axis, tangent.w = the capture's radius (object space), uv = the quad's corner (0 or 1 each). The pass turns it
// into the corner of a square of that radius facing the viewer (or, as a shadow caster, the sun), and its uv into the
// frame coordinates (integer part) and the corner (fraction): impostor_encode_uv.

static const uint impostor_frames = 8;          ///< frames per side of the hemi-octahedral grid
static const float impostor_grid_steps = 64.0;  ///< the frame coordinate's resolution in a uv's integer part
/// How far toward the viewer the quad stands from the capture's center, a share of its radius: the half of the model
/// nearer the viewer is not sunk behind the ground it stands on.
static const float impostor_lift = 0.4;

/// A direction of the upper hemisphere (model space, +Y up) as hemi-octahedral coordinates in [0, 1]^2; directions
/// below the horizon are taken at the horizon.
float2 impostor_encode(float3 d) {
    d.y = max(d.y, 0.0);
    const float s = max(abs(d.x) + abs(d.y) + abs(d.z), 1e-6);
    const float2 p = float2(d.x, d.z) / s;
    return saturate(float2(p.x + p.y, p.x - p.y) * 0.5 + 0.5);
}

/// The direction (unit, model space) at hemi-octahedral coordinates `g` in [0, 1]^2.
float3 impostor_decode(float2 g) {
    const float2 e = g * 2.0 - 1.0;
    const float2 p = float2(e.x + e.y, e.x - e.y) * 0.5;
    const float y = max(1.0 - abs(p.x) - abs(p.y), 0.0);
    return normalize(float3(p.x, y, p.y));
}

/// Frame (i, j)'s direction: the grid's corners are the frames.
float3 impostor_frame_direction(uint2 frame) {
    return impostor_decode(float2(frame) / float(impostor_frames - 1));
}

/// A frame's image axes for viewing direction `d` (model space, toward the viewer): right and up on the image.
void impostor_axes(float3 d, out float3 right, out float3 up) {
    const float3 r = float3(d.z, 0.0, -d.x);  // cross(+Y, d)
    const float len = length(r);
    right = len > 1e-4 ? r / len : float3(1.0, 0.0, 0.0);
    up = cross(d, right);
}

/// A uv carrying the frame coordinates `grid` (0 .. impostor_frames - 1, continuous) in its integer part and the
/// quad's `corner` (0..1) in its fraction: the same across the quad, so interpolation and screen derivatives keep it.
float2 impostor_encode_uv(float2 grid, float2 corner) {
    const float2 q = round(saturate(grid / float(impostor_frames - 1)) * float(impostor_frames - 1) *
                           impostor_grid_steps);
    return q * 2.0 + corner;
}

/// The frame coordinates and the corner (in `local`) a uv of impostor_encode_uv carries.
float2 impostor_decode_uv(float2 uv, out float2 local) {
    const float2 q = floor(uv * 0.5);
    local = saturate(uv - q * 2.0);
    return q / impostor_grid_steps;
}

/// The three frames nearest frame coordinates `grid`, and their weights (summing to 1).
void impostor_blend(float2 grid, out uint2 frames[3], out float3 weights) {
    const float last = float(impostor_frames - 1);
    const float2 g = clamp(grid, 0.0, last);
    const float2 base = min(floor(g), last - 1.0);
    const float2 f = g - base;
    const uint2 b = uint2(base);
    if (f.x + f.y < 1.0) {
        frames[0] = b;
        frames[1] = b + uint2(1, 0);
        frames[2] = b + uint2(0, 1);
        weights = float3(1.0 - f.x - f.y, f.x, f.y);
    } else {
        frames[0] = b + uint2(1, 1);
        frames[1] = b + uint2(0, 1);
        frames[2] = b + uint2(1, 0);
        weights = float3(f.x + f.y - 1.0, 1.0 - f.x, 1.0 - f.y);
    }
}

/// Where the point at `local` (corner coordinates, v up) of a quad seen along `d` (model space) lies in frame
/// `frame`'s own image: the point on the plane through the capture's center, projected along the frame's direction.
/// Frames near the top turn about +Y from one another; sampling each at the quad's own coordinates would blend
/// rotated copies (ghosts).
float2 impostor_frame_local(uint2 frame, float3 d, float2 local) {
    float3 right;
    float3 up;
    impostor_axes(d, right, up);
    const float2 s = local * 2.0 - 1.0;
    const float3 p = right * s.x + up * s.y;
    const float3 f = impostor_frame_direction(frame);
    float3 frame_right;
    float3 frame_up;
    impostor_axes(f, frame_right, frame_up);
    return saturate(float2(dot(p, frame_right), dot(p, frame_up)) * 0.5 + 0.5);
}

/// Where `local` (the quad's corner coordinates, v up) of frame `frame` is in the atlas (uv, v down).
float2 impostor_atlas_uv(uint2 frame, float2 local) {
    return (float2(frame) + float2(local.x, 1.0 - local.y)) / float(impostor_frames);
}

/// A model's frame of reference in its mesh's object space, from an impostor vertex: up and x as stored, made
/// orthonormal; z completes it (right-handed).
struct ImpostorFrame {
    float3 x;
    float3 y;
    float3 z;
};

ImpostorFrame impostor_frame_of(float3 up, float3 x_axis) {
    ImpostorFrame f;
    f.y = normalize(up + float3(0.0, 1e-7, 0.0));
    float3 x = x_axis - f.y * dot(x_axis, f.y);
    f.x = dot(x, x) > 1e-10 ? normalize(x) : normalize(cross(f.y, float3(0.0, 0.0, 1.0)) + float3(1e-5, 0.0, 0.0));
    f.z = cross(f.x, f.y);
    return f;
}

/// The corner of an impostor quad (object space) and its uv, for an impostor vertex whose capture's center is `center`
/// with radius `radius` and frame `frame`, seen along `toward` (object space, unit: from the center toward the viewer
/// or the light).
float3 impostor_corner(ImpostorFrame frame, float3 center, float radius, float3 toward, float2 corner, out float2 uv) {
    float3 d = float3(dot(toward, frame.x), dot(toward, frame.y), dot(toward, frame.z));
    d.y = max(d.y, 0.0);
    d = normalize(d + float3(0.0, 1e-6, 0.0));
    float3 right;
    float3 up;
    impostor_axes(d, right, up);
    const float2 s = corner * 2.0 - 1.0;
    const float3 local = (right * s.x + up * s.y) * radius + d * (impostor_lift * radius);
    uv = impostor_encode_uv(impostor_encode(d) * float(impostor_frames - 1), corner);
    return center + frame.x * local.x + frame.y * local.y + frame.z * local.z;
}
