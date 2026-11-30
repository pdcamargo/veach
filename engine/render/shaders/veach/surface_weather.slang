// Weather on the ground (docs/specs/surface-weather/spec.md, ADR 0145): what rain and snow do to a shaded surface, as
// the real-time shading applies it after the material (realtime_shade.slang). The state comes from the SkyFrame's
// weather block (render::SurfaceWeatherFrame: wetness, puddles, snow, rain); how much of it a point gets from how open
// it is to the sky above (veach/sky_occlusion.slang's sky_open_above).
//
//   - Wet: porous surfaces (rough dielectrics: soil, rock, bark) darken and saturate as water fills their pores and
//     turn glossy; smooth and metallic ones gain a water film (lower roughness, bumps filled). Thin sheets (leaves,
//     blades) take a sheen.
//   - Puddles: on flat ground, where a world-anchored field of hollows lies below the water's level: dark, mirror-
//     smooth, flat, with rings where drops land.
//   - Runs: water running down steep wet faces (a hull, a rock face) in thin rivulets.
//   - Snow: settles on what faces up, the more the more it has snowed, in drifts.
//
// Everything is band-limited by the pixel's footprint (rings and runs fade before they are a pixel wide, puddle and
// drift edges are at least a few pixels soft), anchored in the world (render space's origin wrapped by a period every
// lattice divides) and animated by the simulated time: temporally stable at any render scale. Visual tier.

import veach.atmosphere;
import veach.material;
import veach.sky_occlusion;

/// render::weather_world_period_m: lattices of world-anchored patterns divide it.
static const float weather_world_period = 4200.0;

/// What the weather needs to know about a shaded point beside its material's sample.
struct WeatherSurface {
    float3 position;        ///< render space
    float3 vertex_normal;   ///< the interpolated normal (no normal map), facing the viewer
    float3 view;            ///< toward the viewer
    float footprint;        ///< m: a pixel's width at the point
    float open;             ///< 0 to 1: how open to the sky above (sky_open_above)
    bool thin;              ///< a thin sheet that lets light through (a leaf, a blade)
    float3 object_position; ///< the mesh's own space (runs follow a moving hull)
    float3 object_up;       ///< up in the mesh's own space, unit
    /// Snow settles on it: the world's surfaces (the ground, plants and rocks), not characters or craft (VCH-224).
    bool snow;
    /// A grass blade: snow lies on the sward as on the ground under it, never by the blade's own normal (which the
    /// wind turns every frame).
    bool blade;
};

uint weather_hash(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float weather_lattice3(int3 p, uint salt) {
    return float(weather_hash(uint(p.x) * 73856093u ^ uint(p.y) * 19349663u ^ uint(p.z) * 83492791u ^ salt) &
                 0xffffu) /
           65535.0;
}

/// 3D value noise in [0, 1] with `cells` lattice cells per weather_world_period on each axis (periodic: a wrap of
/// render space's origin shows nothing).
float weather_noise3(float3 q, float cell, uint salt) {
    const float3 p = q / cell;
    const int period = int(weather_world_period / cell + 0.5);
    const float3 f = floor(p);
    const float3 t = p - f;
    const float3 w = t * t * (3.0 - 2.0 * t);
    int3 i0 = int3(f);
    i0 = ((i0 % period) + period) % period;
    const int3 i1 = (i0 + 1) % period;
    const float a = lerp(weather_lattice3(int3(i0.x, i0.y, i0.z), salt), weather_lattice3(int3(i1.x, i0.y, i0.z), salt), w.x);
    const float b = lerp(weather_lattice3(int3(i0.x, i1.y, i0.z), salt), weather_lattice3(int3(i1.x, i1.y, i0.z), salt), w.x);
    const float c = lerp(weather_lattice3(int3(i0.x, i0.y, i1.z), salt), weather_lattice3(int3(i1.x, i0.y, i1.z), salt), w.x);
    const float d = lerp(weather_lattice3(int3(i0.x, i1.y, i1.z), salt), weather_lattice3(int3(i1.x, i1.y, i1.z), salt), w.x);
    return lerp(lerp(a, b, w.y), lerp(c, d, w.y), w.z);
}

/// Two octaves (cell and cell / 2.5, 0.7 and 0.3), in [0, 1].
float weather_field(float3 q, float cell, uint salt) {
    return 0.7 * weather_noise3(q, cell, salt) + 0.3 * weather_noise3(q, cell * 0.4, salt + 1u);
}

/// Two unit axes across `up`.
void weather_axes(float3 up, out float3 e1, out float3 e2) {
    const float3 helper = abs(up.x) < 0.9 ? float3(1.0, 0.0, 0.0) : float3(0.0, 0.0, 1.0);
    e1 = normalize(cross(helper, up));
    e2 = cross(up, e1);
}

/// The slope of the water's surface (along e1, e2) from the rings drops make in one lattice of cells `cell` m wide,
/// each cell a drop at a random place and moment every `period` s (a divisor of 600 s), `rate` of the cells active.
float2 weather_rings(float2 xy, float cell, float period, float time, float rate, uint salt) {
    const float2 g = xy / cell;
    const int2 base = int2(floor(g));
    float2 slope = float2(0.0, 0.0);
    [unroll]
    for (int j = -1; j <= 1; ++j) {
        [unroll]
        for (int i = -1; i <= 1; ++i) {
            const int2 c = base + int2(i, j);
            const uint h = weather_hash(uint(c.x) * 73856093u ^ uint(c.y) * 19349663u ^ salt);
            const float r0 = float(h & 0xffu) / 255.0;
            const float r1 = float((h >> 8) & 0xffu) / 255.0;
            const float r2 = float((h >> 16) & 0xffu) / 255.0;
            const float phase = time / period + r2;
            const float cycle = floor(phase);
            // Each cycle a cell is active by its own draw: the rate says how many drops land.
            const uint hc = weather_hash(h ^ uint(int(cycle)) * 2654435761u);
            if (float(hc & 0xffffu) / 65535.0 > rate) {
                continue;
            }
            const float t = phase - cycle;
            const float2 drop = (float2(c) + 0.2 + 0.6 * float2(r0, r1)) * cell;
            const float2 d = xy - drop;
            const float dist = length(d);
            const float radius = t * 0.9 * cell;
            const float x = (dist - radius) / (0.12 * cell);
            if (abs(x) > 3.0 || dist < 1e-5) {
                continue;
            }
            // A ring's crest and trough, fading as it spreads.
            const float wave = -x * exp(-x * x) * (1.0 - t) * (1.0 - t);
            slope += (d / dist) * wave;
        }
    }
    return slope;
}

/// Applies the ground's weather to material sample `s` at `w`.
void apply_surface_weather(SkyFrame sky, WeatherSurface w, inout SurfaceSample s) {
    if (sky.weather_origin.w < 0.5) {
        return;
    }
    const float wetness = sky.weather_state.x;
    const float puddles = sky.weather_state.y;
    const float snow = sky.weather_state.z;
    const float rain = sky.weather_state.w;
    const float darkening = sky.weather_look.x;
    const float ripple_strength = sky.weather_look.y;
    const float streak_strength = sky.weather_look.z;
    const float time = sky.weather_look.w;
    const float3 up = sky.weather_up.xyz;
    const float3 q = w.position + sky.weather_origin.xyz;  // the world, wrapped
    const float3 nv = normalize(w.vertex_normal);
    const float facing_up = dot(nv, up);
    const float open = saturate(w.open);
    float3 e1;
    float3 e2;
    weather_axes(up, e1, e2);
    const float2 xy = float2(dot(q, e1), dot(q, e2));

    // ---- wet.
    const float porosity = w.thin ? 0.2 : saturate((s.roughness - 0.3) / 0.5) * (1.0 - s.metallic);
    float wet = wetness * open;
    // ---- puddles: flat ground where the hollows' field lies under the water's level.
    float puddle = 0.0;
    if (puddles > 0.0 && !w.thin && open > 0.0) {
        // Water stands only where the ground is within about 5 degrees of level; steeper, it runs off.
        const float flat = smoothstep(0.992, 0.998, facing_up);
        if (flat > 0.0) {
            const float hollows = weather_field(q, 4.2, 11u);
            const float level = 1.0 - 0.4 * puddles;
            // At least a few pixels of the field's slope soft: no shimmer along the rims far away.
            const float soft = max(0.03, w.footprint * 0.15);
            puddle = smoothstep(level - soft, level + soft, hollows) * flat * open;
            wet = max(wet, saturate(smoothstep(level - 0.12, level, hollows) * flat * open));  // the damp rims
        }
    }
    // ---- snow on what faces up (before the wet look: snow lying is not wet).
    // Only by the interpolated normal (VCH-224): a normal map's detail at the pixel's scale flipped bark between snow
    // and its color as the jitter moved the sample. Snow settles on faces up to about 60 degrees from level when it
    // has snowed most, only on the flattest at first; never on a vertical face or an underside.
    float cover = 0.0;
    if (snow > 0.0 && open > 0.0 && w.snow) {
        const float upness = w.blade ? 1.0 : facing_up;
        const float drift = weather_field(q, 2.1, 23u);
        const float threshold = lerp(0.97, 0.5, snow);
        cover = smoothstep(threshold - 0.08, threshold + 0.08, upness + 0.12 * (drift - 0.5)) *
                smoothstep(0.35, 0.5, upness) * open;
        cover *= w.blade ? 0.6 * saturate(snow * 1.5) : (w.thin ? 0.85 : 1.0);
    }

    if (wet > 0.0) {
        // Water in the pores: darker and more saturated (Lagarde's wet surfaces), most for the most porous.
        const float k = wet * darkening;
        const float3 base = s.base_color;
        const float3 saturated = pow(max(base, 1e-4), float3(1.0 + 0.4 * porosity, 1.0 + 0.4 * porosity,
                                                            1.0 + 0.4 * porosity));
        s.base_color = lerp(base, saturated * lerp(1.0, 0.5, porosity), k);
        // A film: glossier, bumps filled. Far away (a footprint of centimeters) a floor keeps the film from glinting
        // off normal-mapped detail no pixel resolves.
        const float wet_roughness = w.thin ? 0.5 : lerp(0.15, 0.6, porosity);
        const float floor_far = saturate(w.footprint / 0.03) * 0.55;
        s.roughness = lerp(s.roughness, max(min(s.roughness, wet_roughness), floor_far), w.thin ? 0.35 * wet : wet);
        if (!w.thin) {
            s.normal = normalize(lerp(s.normal, nv, 0.5 * wet));
        }
    }
    if (puddle > 0.0) {
        float3 n = normalize(lerp(nv, up, 0.5));
        // Rings where drops land, faded before their crests are three pixels apart.
        const float ring_fade = saturate(1.0 - w.footprint / 0.02) * ripple_strength * rain;
        if (ring_fade > 0.0) {
            const float rate = saturate(0.25 + rain);
            const float2 slope = weather_rings(xy, 0.42, 0.75, time, rate, 31u) +
                                 weather_rings(xy + float2(0.17, 0.31), 0.31, 0.6, time, rate, 47u);
            n = normalize(n - (e1 * slope.x + e2 * slope.y) * (0.35 * ring_fade));
        }
        s.base_color = lerp(s.base_color, s.base_color * 0.45, puddle);
        s.metallic = lerp(s.metallic, 0.0, puddle);
        s.roughness = lerp(s.roughness, max(0.04, saturate(w.footprint / 0.05) * 0.12), puddle);
        s.normal = normalize(lerp(s.normal, n, puddle));
    }
    // ---- runs down steep wet faces: thin rivulets in the mesh's own space, so they stay on a hull that moves.
    if (wet > 0.2 && rain > 0.0 && streak_strength > 0.0 && abs(facing_up) < 0.8) {
        const float fade = saturate(1.0 - w.footprint / 0.012) * streak_strength * rain * (wet - 0.2) / 0.8;
        if (fade > 0.0) {
            const bool local = all(abs(w.object_position) < float3(1e4, 1e4, 1e4));
            const float3 p = local ? w.object_position : q;
            const float3 u = local ? w.object_up : up;
            const float3 across_axis = cross(u, nv);
            if (dot(across_axis, across_axis) > 1e-4) {
                const float across = dot(p, normalize(across_axis)) / 0.035;
                const float along = dot(p, u);
                const int column = int(floor(across));
                const uint h = weather_hash(uint(column) * 2246822519u ^ 0x5bd1e995u);
                const float r0 = float(h & 0xffu) / 255.0;
                const float r1 = float((h >> 8) & 0xffu) / 255.0;
                // A rivulet in some columns, wandering a little; a drop running down it every few seconds.
                const float x = frac(across) - 0.5 - 0.25 * sin(along * 7.0 + r0 * 6.283);
                const float line = exp(-x * x * 40.0) * step(0.55, r1);
                const float run = frac(along * 0.8 + time * (0.6 + r0) / 3.0 + r1);
                const float head = smoothstep(0.75, 0.95, run) * (1.0 - smoothstep(0.95, 1.0, run));
                const float m = line * (0.35 + 0.65 * head) * fade;
                s.roughness = lerp(s.roughness, 0.05, m);
                s.base_color *= lerp(1.0, 0.85, m * porosity);
            }
        }
    }
    if (cover > 0.0) {
        const float grain = weather_noise3(q, 0.35, 59u);
        s.base_color = lerp(s.base_color, float3(0.80, 0.83, 0.88) * lerp(0.92, 1.0, grain), cover);
        s.metallic = lerp(s.metallic, 0.0, cover);
        s.roughness = lerp(s.roughness, 0.65, cover);
        s.normal = normalize(lerp(s.normal, normalize(nv + up * 0.5), cover));
        s.transmission = lerp(s.transmission, float3(0.0, 0.0, 0.0), cover);
    }
}
