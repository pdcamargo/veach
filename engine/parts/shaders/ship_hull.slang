// The hard-surface part material (ADR 0135 decision 8, docs/guides/ships.md): what veach::parts' models draw with.
// One material per region (hull, trim, accent, dark, glass, emissive, nozzle) and paint, written by
// veach::parts::paint_materials (engine/parts/src/params.cpp): the region's color in base_color, and in custom0
//   x  wear, dirt, pattern / 2 (8 bits each)     y  region / 8
//   z  the secondary color (8 bits per channel)  w  panel size, m
// Panel lines and per-panel tint come from the mesher's UVs (meters along and around each section), wear from panel
// seams and noise, dirt from facing down and seams; pattern 1 paints the belly in the secondary color, pattern 2
// swaps scattered panels to it. Visual tier: nothing here feeds gameplay.
import veach.bindless;  // every DescriptorHandle dereference is checked in debug builds (ADR 0027)
import veach.material;

float3 hull_unpack3(float packed) {
    const uint v = uint(max(packed, 0.0) + 0.5);
    return float3(float((v >> 16) & 255u), float((v >> 8) & 255u), float(v & 255u)) / 255.0;
}

uint hull_hash(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float hull_rand(float2 cell, uint salt) {
    const uint h = hull_hash(uint(int(cell.x) * 7919 + 104729 * int(cell.y)) ^ hull_hash(salt));
    return float(h & 0xffffu) / 65535.0;
}

float hull_lattice(int3 p, uint salt) {
    const uint h = hull_hash(uint(p.x) * 73856093u ^ uint(p.y) * 19349663u ^ uint(p.z) * 83492791u ^ salt);
    return float(h & 0xffffu) / 65535.0 * 2.0 - 1.0;
}

float hull_noise(float3 p, uint salt) {
    const float3 f = floor(p);
    const float3 t = p - f;
    const float3 w = t * t * (3.0 - 2.0 * t);
    const int3 i = int3(f);
    float c[8];
    for (int k = 0; k < 8; ++k) {
        c[k] = hull_lattice(i + int3(k & 1, (k >> 1) & 1, (k >> 2) & 1), salt);
    }
    const float x0 = lerp(lerp(c[0], c[1], w.x), lerp(c[2], c[3], w.x), w.y);
    const float x1 = lerp(lerp(c[4], c[5], w.x), lerp(c[6], c[7], w.x), w.y);
    return lerp(x0, x1, w.z);
}

float hull_fbm(float3 p, uint salt) {
    return 0.5 * hull_noise(p, salt) + 0.3 * hull_noise(p * 2.1 + 7.3, salt + 1u) +
           0.2 * hull_noise(p * 4.3 + 3.1, salt + 2u);
}

static const uint hull_region_hull = 0u;
static const uint hull_region_trim = 1u;
static const uint hull_region_accent = 2u;
static const uint hull_region_dark = 3u;
static const uint hull_region_glass = 4u;
static const uint hull_region_emissive = 5u;
static const uint hull_region_nozzle = 6u;

struct HullPanels {
    float line;   ///< 1 on a panel seam
    float edge;   ///< 1 at a panel's border, 0 inside (for wear)
    float2 tilt;  ///< the seam's bevel, along u and v
    float tint;   ///< per-panel brightness, about 1
    float swap;   ///< 1 for the panels pattern 2 repaints
};

HullPanels hull_panels(MaterialContext c, float panel) {
    HullPanels o;
    // Panels are longer along the spine (u) than around (v); each row (around) has its own panel length and offset,
    // so seams never line up like bricks.
    const float row = floor(c.surface.uv.y / panel);
    const float stretch = 1.1 + 1.2 * hull_rand(float2(row, 3.0), 31u);
    const float2 scale = float2(1.0 / (panel * stretch), 1.0 / panel);
    float2 q = c.surface.uv * scale;
    q.x += hull_rand(float2(row, 7.0), 37u);
    const float2 cell = floor(q);
    const float2 f = q - cell;
    const float2 pix = (abs(c.surface.uv_dx) + abs(c.surface.uv_dy)) * scale;
    const float2 d = min(f, 1.0 - f);  // distance to the nearest seam, panel units
    const float2 width = 0.012 / (panel * float2(1.6, 1.0));
    const float2 aa = max(pix, float2(1e-4, 1e-4));
    const float2 seam = 1.0 - smoothstep(width, width + aa, d);
    const float fade = 1.0 - saturate((max(pix.x, pix.y) - 0.08) * 6.0);  // seams vanish once far
    o.line = max(seam.x, seam.y) * fade;
    o.edge = 1.0 - smoothstep(0.0, 0.08, min(d.x, d.y));
    const float2 side = float2(f.x < 0.5 ? -1.0 : 1.0, f.y < 0.5 ? -1.0 : 1.0);
    const float2 bevel = 1.0 - smoothstep(width, width * 3.0 + aa, d);
    o.tilt = side * bevel * fade;
    o.tint = 1.0 + (hull_rand(cell, 11u) - 0.5) * 0.07 * fade;
    o.swap = hull_rand(cell, 23u) < 0.14 ? 1.0 : 0.0;
    return o;
}

struct ShipHull : IMaterial {
    override SurfaceSample evalSurface(MaterialContext c) {
        SurfaceSample s;
        const float3 wdp = hull_unpack3(c.record.custom0.x);  // wear, dirt, pattern / 2
        const uint region = uint(hull_unpack3(c.record.custom0.y).x * 8.0 + 0.5);
        const float3 secondary = hull_unpack3(c.record.custom0.z);
        const float panel = max(c.record.custom0.w, 0.1);
        const float pattern = wdp.z * 2.0;
        const float3 p = c.surface.object_position;
        const float3 on = c.surface.object_normal;
        float3 color = c.record.base_color.rgb;
        float metallic = c.record.emission_metallic.w;
        float roughness = c.record.roughness;
        float3 n = normalize(c.surface.normal);
        s.emission = c.record.emission_metallic.xyz;
        s.alpha = 1.0;
        s.transmission = float3(0.0, 0.0, 0.0);
        if (region == hull_region_glass) {
            // Tinted glass: dark where it faces sideways and down (the cabin behind it), a cool sheen toward the
            // crown where it mirrors the sky, and a soft streak across it, so it reads as glass and not as paint.
            const float crown = smoothstep(0.1, 0.95, on.y);
            const float streak = smoothstep(0.08, 0.0, abs(frac((p.x + p.z) * 0.35) - 0.5) - 0.38);
            s.base_color = color * lerp(0.45, 1.35, crown) + float3(0.05, 0.06, 0.065) * streak * crown;
            s.metallic = metallic;
            s.roughness = roughness;
            s.normal = n;
            s.emission = float3(0.0, 0.0, 0.0);
            return s;
        }
        if (region == hull_region_emissive) {
            s.base_color = color;
            s.metallic = 0.0;
            s.roughness = 0.4;
            s.normal = n;
            return s;
        }
        const HullPanels panels = hull_panels(c, region == hull_region_dark ? panel * 0.25 : panel);
        if (region == hull_region_hull && pattern > 0.5 && pattern < 1.5 && on.y < -0.25) {
            color = secondary;  // two-tone: the belly
        }
        if (region == hull_region_hull && pattern > 1.5 && panels.swap > 0.5) {
            color = lerp(color, secondary, 0.85);  // patchwork panels
        }
        if (region == hull_region_hull || region == hull_region_trim || region == hull_region_accent) {
            color *= panels.tint;
        }
        if (region == hull_region_dark) {
            // Vents and grilles: tight slats across the spine.
            const float g = abs(frac(c.surface.uv.x * 14.0) - 0.5) * 2.0;
            color *= lerp(0.35, 1.0, smoothstep(0.3, 0.7, g));
        }
        if (region == hull_region_nozzle) {
            // Heat discoloration rings along the bell.
            const float ring = 0.5 + 0.5 * sin(c.surface.uv.x * 9.0);
            color = lerp(color, color * float3(1.25, 1.0, 1.35), ring * 0.4);
        }
        // Seams: dark, slightly rough.
        color *= 1.0 - 0.6 * panels.line;
        roughness = lerp(roughness, 0.8, panels.line * 0.5);
        // Wear: chipped paint at panel borders and exposed corners, worn to bare metal.
        const float wear = wdp.x;
        if (wear > 0.0 && region != hull_region_nozzle) {
            const float chips = hull_fbm(p * 2.7, 41u) * 0.5 + 0.5;
            const float exposure = panels.edge * 0.7 + saturate(hull_fbm(p * 0.6, 43u)) * 0.5;
            const float worn = smoothstep(1.05 - wear * 0.55, 1.15 - wear * 0.55, chips + exposure * 0.45);
            // Chipped to the dark primer; only the very edge of a chip shows bare metal.
            const float bare = worn * smoothstep(0.3, 0.0, abs(worn - 0.5));
            color = lerp(color, float3(0.16, 0.155, 0.15), worn);
            color = lerp(color, float3(0.5, 0.49, 0.47), bare * 0.6);
            metallic = lerp(metallic, 0.7, bare);
            roughness = lerp(roughness, 0.7, worn);
        }
        // Dirt: grime under the hull, in seams and streaked along the spine.
        const float dirt = wdp.y;
        if (dirt > 0.0) {
            const float under = saturate(-on.y * 0.8 + 0.1);
            const float streak =
                hull_noise(float3(c.surface.uv.x * 0.6, c.surface.uv.y * 7.0, 0.0), 47u) * 0.5 + 0.5;
            const float grime = saturate(under * 0.7 + panels.line * 0.6 + streak * 0.35 - 0.25) * dirt;
            color *= 1.0 - 0.55 * grime;
            roughness = lerp(roughness, 0.9, grime * 0.6);
        }
        // The seams' bevel in the shading normal.
        float3 t = c.surface.tangent.xyz - n * dot(n, c.surface.tangent.xyz);
        if (dot(t, t) > 1e-12 && region != hull_region_dark) {
            t = normalize(t);
            const float3 b = cross(n, t) * (c.surface.tangent.w < 0.0 ? -1.0 : 1.0);
            const float3 bent = normalize(n + (t * panels.tilt.x + b * panels.tilt.y) * 0.35);
            n = dot(bent, c.surface.geometric_normal) > 0.0 ? bent : n;
        }
        s.base_color = saturate(color);
        s.metallic = saturate(metallic);
        s.roughness = saturate(roughness);
        s.normal = n;
        return s;
    }
};
