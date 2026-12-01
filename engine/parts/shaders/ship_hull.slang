// The hard-surface part material (ADR 0135 decision 8, docs/guides/ships.md): what veach::parts' models draw with.
// One material per region (hull, trim, accent, dark, glass, emissive, nozzle) and paint, written by
// veach::parts::paint_materials (engine/parts/src/params.cpp): the region's color in base_color, and in custom0
//   x  wear, dirt, pattern / 4 (8 bits each)
//   y  region / 8, panel size / 8 m, livery (8 bits each; livery: decals 0..3 in bits 0-1, stripes 0..3 in bits
//      2-3, the livery's seed in bits 4-7)
//   z  the secondary color (8 bits per channel)  w  the accent color (8 bits per channel)
// Panel lines, per-panel tint and roughness come from the mesher's UVs (meters along and around each section), wear
// from panel seams and noise, dirt from facing down and seams. The livery is masks over the panels: pattern 1 paints
// the belly in the secondary color, 2 swaps scattered panels to it, 3 swaps whole blocks of panels; stripes run accent
// pinstripes along chosen panel rows; decals put fleet numbers, chevrons, triangles and hazard bars on a few panels,
// upright and readable on both sides of a mirrored part. The dark region's grilles carry small lit strips in the
// emissive color. Visual tier: nothing here feeds gameplay.
import veach.bindless;  // every DescriptorHandle dereference is checked in debug builds (ADR 0027)
import veach.material;

float3 hull_unpack3(float packed) {
    const uint v = uint(max(packed, 0.0) + 0.5);
    return float3(float((v >> 16) & 255u), float((v >> 8) & 255u), float(v & 255u)) / 255.0;
}

uint hull_unpack_byte(float packed, uint index) {
    const uint v = uint(max(packed, 0.0) + 0.5);
    return (v >> (16u - 8u * index)) & 255u;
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

float hull_luma(float3 c) {
    return dot(c, float3(0.2126, 0.7152, 0.0722));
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
    float rough;  ///< per-panel roughness offset, about 0
    float2 cell;  ///< the panel's id
    float2 f;     ///< where in the panel, 0 .. 1 along u and v
    float2 size;  ///< the panel's size, m along u and v
    float row;    ///< the panel row (around)
    float pix;    ///< meters per pixel here
    float fade;   ///< 1 near, 0 where panels are smaller than a few pixels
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
    o.tint = 1.0 + (hull_rand(cell, 11u) - 0.5) * 0.09 * fade;
    o.rough = (hull_rand(cell, 13u) - 0.5) * 0.14 * fade;
    o.cell = cell;
    o.f = f;
    o.size = float2(panel * stretch, panel);
    o.row = row;
    o.pix = max(length(c.surface.uv_dx) + length(c.surface.uv_dy), 1e-4);
    o.fade = fade;
    return o;
}

// ---- Decals: shapes in a panel's glyph space (meters, x right and y up as seen from outside) ----------------------

float hull_box(float2 p, float2 center, float2 half_size) {
    const float2 d = abs(p - center) - half_size;
    return length(max(d, float2(0.0, 0.0))) + min(max(d.x, d.y), 0.0);
}

float hull_segment(float2 p, float2 a, float2 b) {
    const float2 pa = p - a;
    const float2 ba = b - a;
    const float h = saturate(dot(pa, ba) / dot(ba, ba));
    return length(pa - ba * h);
}

/// A stencil seven-segment digit `n` in a box `h` tall, centered on 0: the signed distance to its ink.
float hull_digit(float2 p, uint n, float h) {
    // Segments a b c d e f g as bits 0 .. 6.
    static const uint masks[10] = { 0x3Fu, 0x06u, 0x5Bu, 0x4Fu, 0x66u, 0x6Du, 0x7Du, 0x07u, 0x7Fu, 0x6Fu };
    const uint m = masks[n % 10u];
    const float w = 0.3 * h;   // half width
    const float t = 0.08 * h;  // half thickness
    const float g = 0.035 * h; // the stencil's gaps between segments
    const float half_h = 0.5 * h;
    float d = 1e9;
    if ((m & 1u) != 0u) d = min(d, hull_box(p, float2(0.0, half_h - t), float2(w - t - g, t)));
    if ((m & 2u) != 0u) d = min(d, hull_box(p, float2(w - t, 0.25 * h), float2(t, 0.25 * h - g)));
    if ((m & 4u) != 0u) d = min(d, hull_box(p, float2(w - t, -0.25 * h), float2(t, 0.25 * h - g)));
    if ((m & 8u) != 0u) d = min(d, hull_box(p, float2(0.0, -half_h + t), float2(w - t - g, t)));
    if ((m & 16u) != 0u) d = min(d, hull_box(p, float2(-w + t, -0.25 * h), float2(t, 0.25 * h - g)));
    if ((m & 32u) != 0u) d = min(d, hull_box(p, float2(-w + t, 0.25 * h), float2(t, 0.25 * h - g)));
    if ((m & 64u) != 0u) d = min(d, hull_box(p, float2(0.0, 0.0), float2(w - t - g, t)));
    return d;
}

/// The decal on a panel, if it has one: ink coverage in x (0 .. 1), and in y 1 where the ink is the dark half of a
/// hazard bar.
float2 hull_decal(float2 p, uint kind, uint salt, float h, float aa) {
    float d = 1e9;
    float dark = 0.0;
    if (kind <= 1u) {
        // A fleet number: two digits.
        const uint a = hull_hash(salt) % 10u;
        const uint b = hull_hash(salt + 7u) % 10u;
        const float pitch = 0.36 * h;
        d = min(hull_digit(p - float2(-pitch, 0.0), a == 0u ? 5u : a, h), hull_digit(p - float2(pitch, 0.0), b, h));
    } else if (kind == 2u) {
        // A double chevron, pointing right (toward the nose on most flanks).
        const float s = 0.42 * h;
        const float t = 0.07 * h;
        for (int k = 0; k < 2; ++k) {
            const float x = (float(k) - 0.5) * 0.55 * s;
            d = min(d, min(hull_segment(p, float2(x - 0.5 * s, s), float2(x + 0.25 * s, 0.0)),
                           hull_segment(p, float2(x + 0.25 * s, 0.0), float2(x - 0.5 * s, -s))) - t);
        }
    } else if (kind == 3u) {
        // A solid triangle with a band under it (the concept sheets' insignia).
        const float s = 0.38 * h;
        const float2 q = p - float2(0.0, 0.08 * h);
        const float k = 1.7320508;
        float2 r = float2(abs(q.x) - s, q.y + s / k);
        if (r.x + k * r.y > 0.0) {
            r = float2(r.x - k * r.y, -k * r.x - r.y) * 0.5;
        }
        r.x -= clamp(r.x, -2.0 * s, 0.0);
        const float tri = -length(r) * sign(r.y);
        d = min(tri, hull_box(p, float2(0.0, -0.36 * h), float2(0.42 * h, 0.04 * h)));
    } else {
        // A hazard bar: diagonal bands, alternate ones dark.
        const float2 half_size = float2(0.75 * h, 0.16 * h);
        d = hull_box(p, float2(0.0, 0.0), half_size);
        const float band = frac((p.x + p.y) / (0.22 * h));
        dark = step(0.5, band);
    }
    return float2(1.0 - smoothstep(-aa, aa, d), dark);
}

/// The panel's glyph space: the offset from the panel's center (meters) as seen from outside, x right and y up, in xy;
/// z is 1 where a decal may stand (a flank, or a flat top). Up is the part's +Y on a flank, the part's forward (-Z) on a
/// top; right follows from up and the normal, so a mirrored part reads the same way round.
float3 hull_glyph_space(MaterialContext c, HullPanels panels) {
    const float3 on = c.surface.object_normal;
    float3 t = c.surface.object_tangent.xyz - on * dot(on, c.surface.object_tangent.xyz);
    t = dot(t, t) > 1e-12 ? normalize(t) : float3(1.0, 0.0, 0.0);
    // The mesher's tangent runs along u; its bitangent (by the sign) runs against v.
    const float3 v_dir = -cross(on, t) * (c.surface.object_tangent.w < 0.0 ? -1.0 : 1.0);
    const float3 offset = t * ((panels.f.x - 0.5) * panels.size.x) + v_dir * ((panels.f.y - 0.5) * panels.size.y);
    float3 up = float3(0.0, 1.0, 0.0) - on * on.y;
    float allowed = abs(on.y) < 0.55 ? 1.0 : 0.0;
    if (on.y > 0.8) {
        up = float3(0.0, 0.0, -1.0) - on * -on.z;  // a top: read from behind the ship
        allowed = 1.0;
    }
    up = dot(up, up) > 1e-8 ? normalize(up) : float3(0.0, 0.0, -1.0);
    const float3 right = cross(up, on);
    return float3(dot(offset, right), dot(offset, up), allowed);
}

struct ShipHull : IMaterial {
    override SurfaceSample evalSurface(MaterialContext c) {
        SurfaceSample s;
        const float3 wdp = hull_unpack3(c.record.custom0.x);  // wear, dirt, pattern / 4
        const uint region = uint(float(hull_unpack_byte(c.record.custom0.y, 0u)) / 255.0 * 8.0 + 0.5);
        const float panel = max(float(hull_unpack_byte(c.record.custom0.y, 1u)) / 255.0 * 8.0, 0.1);
        const uint livery = hull_unpack_byte(c.record.custom0.y, 2u);
        const uint decals = livery & 3u;
        const uint stripes = (livery >> 2u) & 3u;
        const uint seed = livery >> 4u;
        const float3 secondary = hull_unpack3(c.record.custom0.z);
        const float3 accent = hull_unpack3(c.record.custom0.w);
        const float pattern = wdp.z * 4.0;
        const float3 p = c.surface.object_position;
        const float3 on = c.surface.object_normal;
        float3 color = c.record.base_color.rgb;
        float metallic = c.record.emission_metallic.w;
        float roughness = c.record.roughness;
        float3 n = normalize(c.surface.normal);
        s.emission = float3(0.0, 0.0, 0.0);
        s.alpha = 1.0;
        s.transmission = float3(0.0, 0.0, 0.0);
        if (region == hull_region_glass) {
            // Glossy dark glass: a near-black tinted pane whose look is its reflections (the BRDF's Fresnel at a low
            // roughness); a faint lift toward the crown keeps the canopy's shape where nothing bright reflects.
            const float crown = smoothstep(0.1, 0.95, on.y);
            const float streak = smoothstep(0.05, 0.0, abs(frac((p.x + p.z) * 0.3) - 0.5) - 0.42);
            s.base_color = color * lerp(0.7, 1.4, crown) + float3(0.012, 0.014, 0.016) * streak * crown;
            s.metallic = metallic;
            s.roughness = roughness;
            s.normal = n;
            return s;
        }
        if (region == hull_region_emissive) {
            s.base_color = color;
            s.metallic = 0.0;
            s.roughness = 0.4;
            s.normal = n;
            s.emission = c.record.emission_metallic.xyz;
            return s;
        }
        const bool painted = region == hull_region_hull || region == hull_region_trim || region == hull_region_accent;
        const HullPanels panels = hull_panels(c, region == hull_region_dark ? panel * 0.25 : panel);
        const uint salt = 97u + seed * 131u;
        if (region == hull_region_hull) {
            if (pattern > 0.5 && pattern < 1.5 && on.y < -0.25) {
                color = secondary;  // two-tone: the belly
            }
            if (pattern > 1.5 && pattern < 2.5 && hull_rand(panels.cell, 23u + salt) < 0.16) {
                color = lerp(color, secondary, 0.9);  // patchwork panels
            }
            if (pattern > 2.5 && hull_rand(floor(panels.cell / float2(3.0, 2.0)), 29u + salt) < 0.3) {
                color = secondary;  // color blocks: groups of panels
            }
        }
        if (painted) {
            color *= panels.tint;
            roughness = saturate(roughness + panels.rough);
        }
        // Bare metal panels among the paint (worn industrial hulls): brushed, darker, more metallic.
        if (region == hull_region_hull && wdp.x > 0.25 && hull_rand(panels.cell, 59u + salt) < 0.06) {
            const float brushed = hull_noise(float3(c.surface.uv.x * 40.0, c.surface.uv.y * 0.8, 0.0), 61u);
            color = float3(0.42, 0.42, 0.41) * (0.9 + 0.1 * brushed);
            metallic = 0.9;
            roughness = 0.38 + 0.08 * brushed;
        }
        // Accent pinstripes along chosen panel rows, a wide and a thin line.
        if (painted && stripes > 0u && hull_rand(float2(panels.row, 5.0), 67u + salt) < 0.12 * float(stripes)) {
            const float v = panels.f.y * panels.size.y;  // meters across the row
            const float aa = panels.pix;
            const float wide = smoothstep(0.1 - aa, 0.1 + aa, v) * (1.0 - smoothstep(0.28 - aa, 0.28 + aa, v));
            const float thin = smoothstep(0.36 - aa, 0.36 + aa, v) * (1.0 - smoothstep(0.42 - aa, 0.42 + aa, v));
            const float ink = max(wide, thin) * panels.fade;
            const float3 stripe = abs(hull_luma(accent) - hull_luma(color)) > 0.12 ? accent : secondary;
            color = lerp(color, stripe, ink);
        }
        // Decals: a few panels carry a number, a chevron, an insignia or a hazard bar.
        if ((region == hull_region_hull || region == hull_region_trim) && decals > 0u && panels.fade > 0.3 && panels.size.y > 0.45) {
            const float2 key = panels.cell + float2(panels.row * 17.0, 0.0);
            if (hull_rand(key, 71u + salt) < 0.05 * float(decals)) {
                const uint kind = hull_hash(uint(hull_rand(key, 73u + salt) * 65535.0)) % 5u;
                const float h = min(0.62 * min(panels.size.y, panels.size.x * 0.8), 0.85);
                const float3 g = hull_glyph_space(c, panels);
                const float2 ink = hull_decal(g.xy, kind, uint(hull_rand(key, 79u + salt) * 65535.0), h, panels.pix);
                const float3 bright = float3(0.86, 0.84, 0.78);
                const float3 dark = float3(0.03, 0.03, 0.032);
                float3 decal = abs(hull_luma(accent) - hull_luma(color)) > 0.15
                                   ? accent
                                   : (hull_luma(color) > 0.3 ? dark : bright);
                if (kind == 4u) {
                    decal = ink.y > 0.5 ? dark : float3(0.9, 0.68, 0.06);  // hazard: yellow and black
                }
                color = lerp(color, decal, ink.x * g.z * panels.fade);
                roughness = lerp(roughness, max(roughness - 0.08, 0.15), ink.x * g.z);
            }
        }
        if (region == hull_region_dark) {
            // Vents and grilles: tight slats across the spine; some carry a lit strip.
            const float g = abs(frac(c.surface.uv.x * 14.0) - 0.5) * 2.0;
            color *= lerp(0.35, 1.0, smoothstep(0.3, 0.7, g));
            if (hull_rand(panels.cell, 83u + salt) < 0.22) {
                const float strip = 1.0 - smoothstep(0.08, 0.14, abs(panels.f.y - 0.5));
                const float inset = smoothstep(0.08, 0.14, panels.f.x) * smoothstep(0.08, 0.14, 1.0 - panels.f.x);
                s.emission = c.record.emission_metallic.xyz * (strip * inset);
            }
        }
        if (region == hull_region_nozzle) {
            // Heat discoloration rings along the bell.
            const float ring = 0.5 + 0.5 * sin(c.surface.uv.x * 9.0);
            color = lerp(color, color * float3(1.25, 1.0, 1.35), ring * 0.4);
        }
        // Seams: dark, slightly rough.
        color *= 1.0 - 0.6 * panels.line;
        roughness = lerp(roughness, 0.8, panels.line * 0.5);
        // Wear: chipped paint at panel borders and exposed corners, worn to primer, bare metal at the chips' edges.
        const float wear = wdp.x;
        if (wear > 0.0 && region != hull_region_nozzle) {
            const float chips = hull_fbm(p * 2.7, 41u) * 0.5 + 0.5;
            const float exposure = panels.edge * 0.7 + saturate(hull_fbm(p * 0.6, 43u)) * 0.5;
            const float worn = smoothstep(1.05 - wear * 0.55, 1.15 - wear * 0.55, chips + exposure * 0.45);
            const float bare = worn * smoothstep(0.3, 0.0, abs(worn - 0.5));
            color = lerp(color, float3(0.16, 0.155, 0.15), worn);
            color = lerp(color, float3(0.52, 0.51, 0.49), bare * 0.7);
            metallic = lerp(metallic, 0.85, bare);
            roughness = lerp(roughness, 0.72, worn);
            // Fine scratches through the clear paint: a little rougher in streaks.
            const float scratch = smoothstep(0.55, 0.75, hull_noise(float3(p.x * 9.0, p.y * 0.7, p.z * 9.0), 89u));
            roughness = lerp(roughness, roughness + 0.12, scratch * wear);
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
            metallic = lerp(metallic, metallic * 0.5, grime);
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
