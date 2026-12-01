// The procedural nature materials (docs/specs/procedural-models/spec.md, ADR 0117): what veach::nature's models draw
// with. Each reads its parameters packed in the record's custom0 (three 8-bit values per float, or an rgb color;
// engine/nature/src/build.cpp pack3/pack_rgb) and, when its material names a scan, samples the scan's textures
// instead of its procedural look. Visual tier: nothing here feeds gameplay.
//
//   NatureLeaf   a leaf, frond or sprig on a card: shape from parameters (width, widest point, tip, lobes, slant,
//                serration, veins, a hole, a notch), or an atlas cell. uv = cell + local (0..1 across, 0..1 base to
//                tip); the cell picks the atlas sprite or seeds the variation.
//   NatureBark   bark on a stem: uv.x around (whole repeats), uv.y along, in tiles; furrows, plates and lichen.
//   NatureGrass  a card of blades, stalks, fronds or tendrils: uv = cell + local (0..1 across, 0..1 root to tip).
//   NatureBlade  a geometric grass blade the renderer builds from blade data (veach:blades@1, veach/grass.slang).
//   NatureRock   rock from object-space noise: two colors, banding, grit, moss on top, cavities (uv.x) and height
//                (uv.y) baked by the generator; a scan is projected triplanar; metallic: a seed's tint (0: none).
import veach.bindless;  // every DescriptorHandle dereference is checked in debug builds (ADR 0027)
import veach.impostor;
import veach.material;

static const float nature_pi = 3.14159265;

float3 nature_unpack3(float packed) {
    const uint v = uint(max(packed, 0.0) + 0.5);
    return float3(float((v >> 16) & 255u), float((v >> 8) & 255u), float(v & 255u)) / 255.0;
}

uint nature_hash(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float nature_rand(float2 cell, float salt) {
    const uint h = nature_hash(uint(int(cell.x) + 4099 * int(cell.y)) ^ nature_hash(uint(salt * 977.0)));
    return float(h & 0xffffu) / 65535.0;
}

float nature_lattice(int3 p, uint salt) {
    const uint h = nature_hash(uint(p.x) * 73856093u ^ uint(p.y) * 19349663u ^ uint(p.z) * 83492791u ^ salt);
    return float(h & 0xffffu) / 65535.0 * 2.0 - 1.0;
}

/// Value noise in [-1, 1]; `period` > 0 wraps x (bark around a stem).
float nature_noise(float3 p, uint salt, int period) {
    const float3 f = floor(p);
    const float3 t = p - f;
    const float3 w = t * t * (3.0 - 2.0 * t);
    const int3 i = int3(f);
    float c[8];
    for (int k = 0; k < 8; ++k) {
        int3 q = i + int3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        if (period > 0) {
            q.x = ((q.x % period) + period) % period;
        }
        c[k] = nature_lattice(q, salt);
    }
    const float x0 = lerp(lerp(c[0], c[1], w.x), lerp(c[2], c[3], w.x), w.y);
    const float x1 = lerp(lerp(c[4], c[5], w.x), lerp(c[6], c[7], w.x), w.y);
    return lerp(x0, x1, w.z);
}

float nature_fbm(float3 p, uint salt, int octaves) {
    float sum = 0.0, amplitude = 0.5, norm = 0.0;
    for (int o = 0; o < octaves; ++o) {
        sum += amplitude * nature_noise(p, salt + uint(o), 0);
        norm += amplitude;
        amplitude *= 0.5;
        p = p * 2.03 + float3(17.1, 5.3, 11.7);
    }
    return sum / norm;
}

/// A texture at custom coordinates, filtered by the surface's gradients scaled the same way (mip 0 without them).
float4 nature_sample(MaterialContext c, DescriptorHandle<Texture2D<float4>> texture, float2 uv, float2 scale) {
    if (all(c.surface.uv_dx == 0.0) && all(c.surface.uv_dy == 0.0)) {
        return nonuniform(texture)->SampleLevel(nonuniform(c.record.sampler), uv, 0.0);
    }
    return nonuniform(texture)->SampleGrad(nonuniform(c.record.sampler), uv, c.surface.uv_dx * scale,
                                           c.surface.uv_dy * scale);
}

/// A normal from a height's slopes along the surface's tangent (dh/du) and bitangent (dh/dv).
float3 nature_bump(MaterialContext c, float dhdu, float dhdv) {
    const float3 n = normalize(c.surface.normal);
    float3 t = c.surface.tangent.xyz - n * dot(n, c.surface.tangent.xyz);
    if (dot(t, t) < 1e-12) {
        return n;
    }
    t = normalize(t);
    const float3 b = cross(n, t) * (c.surface.tangent.w < 0.0 ? -1.0 : 1.0);
    const float3 shading = normalize(n - t * dhdu - b * dhdv);
    return dot(shading, c.surface.geometric_normal) > 0.0 ? shading : n;
}

// ---- leaves --------------------------------------------------------------------------------------------------------

struct LeafShape {
    float width, widest, tip, lobes, lobe_depth, slant, serration, vein, hole, notch, variation;
    float2 cells;
};

LeafShape leaf_shape(MaterialContext c) {
    const float3 a = nature_unpack3(c.record.custom0.x);
    const float3 b = nature_unpack3(c.record.custom0.y);
    const float3 d = nature_unpack3(c.record.custom0.z);
    const float3 e = nature_unpack3(c.record.custom0.w);
    LeafShape s;
    s.width = a.x;
    s.widest = clamp(a.y, 0.05, 0.95);
    s.tip = a.z;
    s.lobes = round(b.x * 63.0);
    s.lobe_depth = b.y;
    s.slant = b.z;
    s.serration = d.x;
    s.vein = d.y;
    s.hole = d.z;
    s.notch = e.x;
    s.variation = e.y;
    const uint cells = uint(e.z * 255.0 + 0.5);
    s.cells = float2(float(cells >> 4) + 1.0, float(cells & 15u) + 1.0);
    return s;
}

/// Coverage of the procedural leaf at local (x across 0..1, y base to tip 0..1), and how far along the blade.
/// `footprint`: the pixel's extent along the blade (local units); lobes and teeth finer than the pixel can hold fade
/// into their average width, so a leaf far away keeps its coverage without a pattern the jitter redraws (ADR 0133).
float leaf_coverage(LeafShape s, float2 local, float seed, float footprint, out float along, out float edge) {
    const float u = local.x * 2.0 - 1.0;
    const float stalk = 0.07;
    const float v = (local.y - stalk) / (1.0 - stalk);
    along = saturate(v);
    edge = 0.0;
    if (v < 0.0) {
        return abs(u) < 0.035 ? 1.0 : 0.0;  // the petiole
    }
    const float k = log(0.5) / log(s.widest);
    const float e = lerp(0.45, 1.3, s.tip);
    float w = s.width * pow(saturate(sin(nature_pi * pow(saturate(v), k))), e);
    if (s.lobes > 0.0 && s.lobe_depth > 0.0) {
        const float phase = v * s.lobes - abs(u) * s.slant * s.lobes * 0.6 + seed * 0.3;
        const float fine = saturate(footprint * s.lobes * 4.0 - 1.0);  // from 2 to 4 pixels a lobe
        w *= 1.0 - s.lobe_depth * lerp(0.5 - 0.5 * cos(2.0 * nature_pi * phase), 0.5, fine);
    }
    if (s.serration > 0.0) {
        const float fine = saturate(footprint * 34.0 * 4.0 - 1.0);
        w *= 1.0 - s.serration * 0.2 * lerp(abs(frac(v * 34.0 + seed) - 0.5) * 2.0, 0.5, fine);
    }
    float covered = abs(u) < w ? 1.0 : 0.0;
    covered = max(covered, abs(u) < 0.025 * (1.0 - v) + 0.008 ? 1.0 : 0.0);  // the midrib holds fronds together
    if (s.notch > 0.0 && v < s.notch * 0.25 * (1.0 - abs(u) / max(s.width, 0.01))) {
        covered = 0.0;
    }
    if (s.hole > 0.0 && length(float2(u / max(s.width, 0.01), (v - 0.5) * 2.0)) < s.hole) {
        covered = 0.0;
    }
    edge = saturate(abs(u) / max(w, 1e-3));
    return covered;
}

/// How much light a leaf or a blade lets through, as a share of its color (ADR 0133): a green leaf transmits about what
/// it reflects (Jacquemoud and Baret's PROSPECT spectra), deeper in hue, as the light crossed the whole blade. Half of
/// that here: a crown's inner leaves, which the shadow maps shade only coarsely, glowed as much as its outer ones, and
/// forests seen from the air turned paler than the meadows around them.
static const float leaf_transmittance = 0.4;
static const float grass_transmittance = 0.3;

float3 nature_transmission(float3 base_color, float share) {
    const float y = max(dot(base_color, float3(0.2126, 0.7152, 0.0722)), 1e-4);
    const float3 deeper = base_color * base_color / y;  // the same luminance, more saturated
    return share * lerp(base_color, deeper, 0.5);
}

/// A leaf card's shading normal on the viewer's side of the card. Its vertex normals lean out of the crown (the
/// `normals` parameter) so a canopy shades like a volume; seen from behind, a double-sided card turns its whole normal,
/// which turned the crown's outward lean inward too: half the leaves faced away from the camera, the shading bent them
/// to grazing, and their sky reflection at grazing Fresnel washed whole canopies out to grey-white. The lean along the
/// card is the crown's, whichever side is seen; only the part across the card follows the viewer.
float3 leaf_volume_normal(SurfaceInput s) {
    const float side = s.side < 0.0 ? -1.0 : 1.0;
    const float3 n = normalize(s.normal) * side;  // as the mesh stores it
    const float3 g = s.geometric_normal;          // the card, toward the viewer
    const float across = dot(n, g * side);
    return normalize(n - g * side * across + g * max(abs(across), 0.2));
}

struct NatureLeaf : IMaterial {
    override float4 evalBaseColor(MaterialContext c) {
        const LeafShape s = leaf_shape(c);
        const float2 cell = floor(c.surface.uv);
        const float2 local = c.surface.uv - cell;
        const float r = nature_rand(cell, 1.0);
        const float3 tip_color = nature_unpack3(c.record.emission_metallic.w);
        if ((c.record.flags & material_has_base_color_texture) != 0) {
            // An atlas: sprite `cell` of cells.x by cells.y, base at the sprite's bottom.
            const float2 atlas = (cell + float2(local.x, 1.0 - local.y)) / s.cells;
            const float4 t = nature_sample(c, c.record.base_color_texture, atlas, 1.0 / s.cells);
            const float shade = 1.0 + s.variation * 0.35 * (r - 0.5);
            return float4(t.rgb * shade, t.a);
        }
        float along, edge;
        const float footprint = length(float2(c.surface.uv_dx.y, c.surface.uv_dy.y));
        const float covered = leaf_coverage(s, local, r * 7.0, footprint, along, edge);
        float3 color = lerp(c.record.base_color.rgb, tip_color, saturate(along * along * 0.8 + edge * 0.35));
        color *= 1.0 + s.variation * 0.6 * (r - 0.5);
        color = lerp(color, tip_color, s.variation * 0.5 * nature_rand(cell, 2.0));
        // The midrib and lateral veins, a little lighter.
        const float u = abs(local.x * 2.0 - 1.0);
        const float rib = 1.0 - smoothstep(0.0, 0.05, u);
        const float lateral = 1.0 - smoothstep(0.0, 0.08, abs(frac(along * 9.0 - u * 1.5) - 0.5) * 2.0 - 0.9);
        color *= 1.0 + s.vein * (0.45 * rib + 0.12 * lateral * (1.0 - u));
        return float4(color, covered);
    }
    override SurfaceSample evalSurface(MaterialContext c) {
        SurfaceSample s = evaluateChannels(this, c);
        s.transmission = nature_transmission(s.base_color, leaf_transmittance);
        return s;
    }
    override float3 evalNormal(MaterialContext c) {
        MaterialContext v = c;
        v.surface.normal = leaf_volume_normal(c.surface);
        return standardNormal(v);
    }
    override float2 evalMetallicRoughness(MaterialContext c) { return float2(0.0, c.record.roughness); }
};

// ---- bark ----------------------------------------------------------------------------------------------------------

float bark_height(float2 uv, float ridges, float plates, uint salt) {
    const int period = max(int(ridges), 1) * 4;
    const float3 p = float3(uv.x * float(period), uv.y * max(ridges, 1.0) * 0.6, 0.0);
    // Furrows: ridged noise stretched along the stem.
    const float n = nature_noise(p, salt, period) * 0.7 + nature_noise(p * float3(2.0, 2.0, 1.0), salt + 7u, period * 2) * 0.3;
    const float furrows = 1.0 - abs(n);
    // Plates: cells broken across by horizontal cracks.
    const float row = floor(uv.y * max(ridges, 1.0) * 0.8 + nature_noise(p * 0.5, salt + 3u, period) * 0.6);
    const float crack = abs(frac(uv.y * max(ridges, 1.0) * 0.8 + nature_noise(p * 0.5, salt + 3u, period) * 0.6) - 0.5) * 2.0;
    const float plate = smoothstep(0.75, 1.0, crack) + 0.15 * nature_rand(float2(row, floor(p.x)), 5.0);
    return lerp(furrows, furrows * (1.0 - plate), plates);
}

struct NatureBark : IMaterial {
    override float4 evalBaseColor(MaterialContext c) {
        if ((c.record.flags & material_has_base_color_texture) != 0) {
            return float4(standardBaseColor(c).rgb, 1.0);
        }
        const float ridges = c.record.custom0.x;
        const float3 p = nature_unpack3(c.record.custom0.y);  // depth, lichen, plates
        const float3 lichen_color = nature_unpack3(c.record.custom0.z);
        const float h = bark_height(c.surface.uv, ridges, p.z, 11u);
        float3 color = c.record.base_color.rgb * lerp(0.35, 1.3, h);
        const float patch = nature_noise(float3(c.surface.uv * float2(4.0, 1.5), 0.0), 23u, 4) * 0.5 + 0.5;
        const float lichen = smoothstep(1.0 - p.y, 1.0 - p.y + 0.2, patch + 0.25 * h) * step(0.001, p.y);
        color = lerp(color, lichen_color * lerp(0.7, 1.1, h), lichen);
        return float4(color, 1.0);
    }
    override float3 evalNormal(MaterialContext c) {
        if ((c.record.flags & material_has_normal_texture) != 0) {
            return standardNormal(c);
        }
        const float ridges = c.record.custom0.x;
        const float3 p = nature_unpack3(c.record.custom0.y);
        const float e = 0.004;
        const float h = bark_height(c.surface.uv, ridges, p.z, 11u);
        const float hu = bark_height(c.surface.uv + float2(e, 0.0), ridges, p.z, 11u);
        const float hv = bark_height(c.surface.uv + float2(0.0, e * 4.0), ridges, p.z, 11u);
        const float strength = p.x * 0.012;
        return nature_bump(c, (hu - h) / e * strength, (hv - h) / (e * 4.0) * strength);
    }
    override float2 evalMetallicRoughness(MaterialContext c) { return float2(0.0, c.record.roughness); }
};

// ---- grass ---------------------------------------------------------------------------------------------------------

/// The fewest pixels a grass blade and the gap beside it span before pairs of blades merge (NatureGrass).
static const float grass_pixels_per_blade = 4.0;

/// One blade of a grass card (NatureGrass), in the units of its level's cells (below).
struct GrassBlade {
    float2 key;    ///< its first blade's, for the random choices
    float center;  ///< across the pair, 0..2
    float scale;   ///< width and lean, in cells: 1, growing to 2 as it merges with its sibling
    float tall;
    float lean;
    float curl;  ///< tendrils' phase
};

/// Blade k (0, 1) of pair `pair` at a level of cells `size` blades wide, `merge` of the way to the next level.
GrassBlade grass_blade(float2 card, float pair, float size, uint k, float merge) {
    GrassBlade g;
    const float first = (2.0 * pair + float(k)) * size;
    const float2 key0 = float2(2.0 * pair * size + card.x * 64.0, card.y + 17.0);
    g.key = float2(first + card.x * 64.0, card.y + 17.0);
    g.center = k == 0u ? 0.5 + 0.5 * merge : 1.5 - 0.5 * merge;
    g.scale = 1.0 + merge;
    // The odd blade takes on its sibling's looks as they merge, so the next level shows no seam.
    const float m = k == 0u ? 0.0 : merge;
    g.tall = 0.5 + 0.5 * lerp(nature_rand(g.key, 3.0), nature_rand(key0, 3.0), m);
    g.lean = (lerp(nature_rand(g.key, 7.0), nature_rand(key0, 7.0), m) - 0.5) * 0.8;
    g.curl = lerp(nature_rand(g.key, 9.0), nature_rand(key0, 9.0), m) * 6.0;
    if (k == 1u && merge >= 0.5) {
        g.key = key0;
    }
    return g;
}

struct NatureGrass : IMaterial {
    override float4 evalBaseColor(MaterialContext c) {
        const float3 a = nature_unpack3(c.record.custom0.x);  // blades / 40, blade width, color variation
        const float3 tip_color = nature_unpack3(c.record.custom0.y);
        const float3 d = nature_unpack3(c.record.custom0.z);  // style / 3, root darkening, cells
        const float2 cell = floor(c.surface.uv);
        const float2 local = c.surface.uv - cell;
        const float blades = max(round(a.x * 40.0), 1.0);
        const uint style = uint(d.x * 3.0 + 0.5);
        const float h = local.y;
        const float x = local.x * blades;
        // Band-limited (ADR 0133): blades thinner than the pixel's footprint can hold (two pixels a blade) merge in
        // pairs, each pair into one blade as wide as both, so a card far away keeps its coverage in fewer, wider blades
        // instead of a moire the jitter redraws every frame. Levels of 1, 2, 4... blades a cell; between two levels
        // the pairs slide together and widen. No footprint (photo mode): every blade.
        const float footprint = length(float2(c.surface.uv_dx.x, c.surface.uv_dy.x)) * blades;  // blades a pixel
        const float top = floor(log2(blades));
        const float level = clamp(log2(max(footprint, 1e-6) * grass_pixels_per_blade), 0.0, top);
        const float l = floor(level);
        const float merge = l < top ? level - l : 0.0;
        const float size = exp2(l);
        const float pair = floor(x / (2.0 * size));
        const float v = x / size - 2.0 * pair;  // across the pair, in cells
        // Leaflets along a frond: cycles a pixel, to fade the pattern into its average coverage.
        const float along = length(float2(c.surface.uv_dx.y, c.surface.uv_dy.y)) * 14.0;
        float alpha = 0.0;
        float t = 0.0;
        float2 key = float2(0.0, 0.0);
        for (uint k = 0; k < 2; ++k) {
            if ((2.0 * pair + float(k)) * size >= blades) {
                break;  // a level's last pair may be half outside the card
            }
            const GrassBlade g = grass_blade(cell, pair, size, k, merge);
            float across = v - g.center - g.lean * g.scale * h * h;
            if (style == 3u) {
                across += 0.25 * g.scale * sin(h * 18.0 + g.curl) * h;  // tendrils curl
            }
            const float tk = h / g.tall;
            const float half_width = 0.5 * a.y * g.scale;
            float covered = 0.0;
            if (style == 1u) {
                // Stalks: a thin stem and a round head.
                covered = (abs(across) < 0.09 * g.scale && tk < 1.0) ? 1.0 : 0.0;
                const float2 q = float2(across / (0.3 * g.scale), (tk - 0.9) * blades / size * 1.3 / (0.3 * g.scale));
                covered = max(covered, length(q) < 1.0 ? 1.0 : 0.0);
            } else if (style == 2u) {
                // Fronds: a midrib with leaflets; finer than the pixel, their average width.
                const float leaflets = abs(frac(tk * 14.0 - abs(across) * 3.0) - 0.5) * 2.0;
                const float mask = lerp(step(0.35, leaflets), 0.65, saturate(along / g.tall * 2.0 - 0.5));
                const float w = half_width * 1.6 * saturate(1.0 - tk) * smoothstep(0.0, 0.2, tk) * mask;
                covered = (abs(across) < max(w, 0.04 * g.scale * (1.0 - tk)) && tk < 1.0) ? 1.0 : 0.0;
            } else {
                const float w = half_width * saturate(1.0 - pow(tk, 1.5));
                covered = abs(across) < w ? 1.0 : 0.0;
            }
            if (k == 0u || covered > alpha) {
                alpha = max(alpha, covered);
                t = tk;
                key = g.key;
            }
        }
        float3 color = lerp(c.record.base_color.rgb, tip_color, saturate(pow(t, 1.3)));
        color *= lerp(1.0 - d.y, 1.0, saturate(h * 3.0));
        color *= 1.0 + a.z * 0.8 * (nature_rand(key, 11.0) - 0.5);
        return float4(color, alpha);
    }
    override float2 evalMetallicRoughness(MaterialContext c) { return float2(0.0, c.record.roughness); }
    override SurfaceSample evalSurface(MaterialContext c) {
        SurfaceSample s = evaluateChannels(this, c);
        s.transmission = nature_transmission(s.base_color, grass_transmittance);
        return s;
    }
    override float3 evalEmission(MaterialContext c) {
        // Glow (alien tips) brightens toward the tips.
        return standardEmission(c) * saturate(frac(c.surface.uv.y) * 1.4 - 0.3);
    }
};

// ---- blades (veach:blades@1, docs/specs/grass/spec.md) ---------------------------------------------------------------

/// A blade's values as the renderer's grass vertices pack them (veach/grass.slang's grass_pack).
struct BladeValues {
    float far;      ///< how far into its hand-over to the terrain
    float tone;     ///< its patch's: 0 lush, 0.5 plain, 1 dry
    float value;    ///< its patch's brightness drift (a flower's species)
    float hash;
    float density;  ///< its tile's
    bool flower;
};
BladeValues blade_unpack(float packed) {
    const uint v = uint(round(max(packed, 0.0)));
    BladeValues b;
    b.far = float((v >> 18) & 63u) / 63.0;
    b.tone = float((v >> 12) & 63u) / 63.0;
    b.value = float((v >> 9) & 7u) / 7.0;
    b.hash = float((v >> 4) & 31u) / 31.0;
    b.density = float((v >> 1) & 7u) / 7.0;
    b.flower = (v & 1u) != 0u;
    return b;
}

/// A geometric grass blade (the renderer builds it from blade data, veach/grass.slang): uv = (across, root to tip);
/// object_tangent = the ground's albedo under it (rgb, -1 unknown) and packed (far, drift, hash, density).
///   base_color   the root's color          custom0.x  the tip's (rgb)        custom0.y  dry tips' (rgb, drifts)
///   custom0.z    color variation, root darkening (AO), how much of the ground's color the root takes
///   custom0.w    roundness (unused here), how much drifts dry          metallic: translucency, tip shape
struct NatureBlade : IMaterial {
    float3 blade_color(MaterialContext c, out float far) {
        const float v = saturate(c.surface.uv.y);
        const BladeValues packed = blade_unpack(c.surface.object_tangent.w);
        far = packed.far;
        const float hash = packed.hash;
        const float density = packed.density;
        const float3 tip = nature_unpack3(c.record.custom0.x);
        const float3 dry = nature_unpack3(c.record.custom0.y);
        const float3 p = nature_unpack3(c.record.custom0.z);  // variation, root darkening, ground share
        const float3 q = nature_unpack3(c.record.custom0.w);  // roundness, drift dryness
        const float3 ground = c.surface.object_tangent.xyz;
        const bool has_ground = ground.x >= 0.0;
        // Patches (veach/grass.slang's grass_patch): dry ones go straw-colored from the tips down, lush ones turn a
        // fresher, deeper green; each patch drifts in brightness, each blade a little in brightness and hue.
        const float tone = packed.tone + 0.3 * (hash - 0.5);
        const float dryness = q.y * smoothstep(0.5, 0.85, tone);
        const float lush = smoothstep(0.45, 0.1, tone);
        const float3 tip_color = lerp(tip, dry, dryness);
        float3 root_color = lerp(c.record.base_color.rgb, dry * 0.5, dryness * 0.45);
        float3 color = lerp(root_color, tip_color, pow(v, lerp(1.2, 0.8, dryness)));
        color = lerp(color, color * float3(0.75, 1.08, 0.7), lush * 0.7);
        color *= 0.8 + 0.4 * packed.value;
        color *= 1.0 + p.x * (hash - 0.5) * 1.4;
        color = lerp(color, color.gbr * 0.5 + color * 0.5, p.x * 0.25 * (frac(hash * 7.31) - 0.5));
        // A flower: its stalk the tips' green, its head one of three colors by its patch (the item's, the item's
        // turned in hue, a cream white), lighter toward the top.
        if (packed.flower) {
            const float3 bloom = nature_unpack3(c.record.base_color.a);
            const float species = packed.value * 2.999;
            const float3 head = species < 1.0 ? bloom
                                              : (species < 2.0 ? bloom.gbr * 0.8 + 0.1 : float3(0.82, 0.78, 0.62));
            const float in_head = smoothstep(0.52, 0.66, v);
            color = lerp(tip * (0.9 + 0.2 * hash), head * (0.75 + 0.35 * v), in_head);
        }
        // The root takes the ground's color, so a carpet and its soil read as one surface.
        if (has_ground) {
            color = lerp(color, ground, p.z * (1.0 - v) * (1.0 - v));
        }
        // Occlusion: dark low on the blade, darker in a dense tile.
        const float low = smoothstep(0.0, 0.75, v);
        color *= lerp(1.0 - p.y * (0.55 + 0.45 * density), 1.0, low);
        // Far away the field fades into the terrain's own color, so where grass ends nothing changes: its brightness
        // first (blades thin and widen from about a fifth of the range), its hue over the last stretch (a carpet
        // whose hue differs from its ground, an alien one on a palette body, keeps it as far as it can).
        if (has_ground) {
            const float f = far * far * (3.0 - 2.0 * far);
            const float3 luma = float3(0.2126, 0.7152, 0.0722);
            color *= lerp(1.0, clamp(dot(ground, luma) / max(dot(color, luma), 1e-4), 0.25, 4.0), f);
            const float late = saturate(1.5 * far - 0.875);  // the last two fifths of the range
            color = lerp(color, ground, late * late * (3.0 - 2.0 * late));
        }
        return color;
    }
    override float4 evalBaseColor(MaterialContext c) {
        float far;
        return float4(blade_color(c, far), 1.0);
    }
    override float3 evalNormal(MaterialContext c) { return c.surface.normal; }
    override float2 evalMetallicRoughness(MaterialContext c) {
        // Rougher with distance: far blades are sub-pixel, their sheen would alias.
        const float far = blade_unpack(c.surface.object_tangent.w).far;
        return float2(0.0, lerp(c.record.roughness, 0.9, saturate(far * 1.5)));
    }
    override SurfaceSample evalSurface(MaterialContext c) {
        SurfaceSample s = evaluateChannels(this, c);
        s.metallic = 0.0;
        const float3 m = nature_unpack3(c.record.emission_metallic.w);  // translucency, tip shape
        const float far = blade_unpack(c.surface.object_tangent.w).far;
        s.transmission = nature_transmission(s.base_color, m.x * (1.0 - far));
        return s;
    }
    override float3 evalEmission(MaterialContext c) {
        // Glow (alien tips) brightens toward the tips.
        return standardEmission(c) * saturate(c.surface.uv.y * 1.4 - 0.3);
    }
};

// ---- rock ----------------------------------------------------------------------------------------------------------

/// The scan projected along the three object axes, blended by the normal, filtered by the pixel's footprint.
float3 rock_triplanar(MaterialContext c, float tile) {
    const float3 p = c.surface.object_position / tile;
    const float3 dx = c.surface.object_dx / tile;
    const float3 dy = c.surface.object_dy / tile;
    const bool filtered = any(dx != 0.0) || any(dy != 0.0);
    float3 w = pow(abs(c.surface.object_normal), float3(4.0, 4.0, 4.0));
    w /= w.x + w.y + w.z;
    float3 color = float3(0.0, 0.0, 0.0);
    for (uint axis = 0; axis < 3; ++axis) {
        const float2 uv = axis == 0 ? p.zy : (axis == 1 ? p.xz : p.xy);
        const float2 gx = axis == 0 ? dx.zy : (axis == 1 ? dx.xz : dx.xy);
        const float2 gy = axis == 0 ? dy.zy : (axis == 1 ? dy.xz : dy.xy);
        float4 t;
        if (filtered) {
            t = nonuniform(c.record.base_color_texture)->SampleGrad(nonuniform(c.record.sampler), uv, gx, gy);
        } else {
            t = nonuniform(c.record.base_color_texture)->SampleLevel(nonuniform(c.record.sampler), uv, 0.0);
        }
        color += t.rgb * w[axis];
    }
    return color;
}

struct NatureRock : IMaterial {
    override float4 evalBaseColor(MaterialContext c) {
        const float3 p = c.surface.object_position;
        const float3 color2 = nature_unpack3(c.record.custom0.x);
        const float3 moss_color = nature_unpack3(c.record.custom0.y);
        const float3 m = nature_unpack3(c.record.custom0.z);  // moss, grit, cavity
        const float banding = nature_unpack3(c.record.custom0.w).x;
        float3 color;
        if ((c.record.flags & material_has_base_color_texture) != 0) {
            color = rock_triplanar(c, 1.5);
        } else {
            const float n = nature_fbm(p * 1.1, 31u, 4);
            color = lerp(c.record.base_color.rgb, color2, smoothstep(-0.25, 0.35, n));
            const float bands = sin((c.surface.uv.y * 38.0 + n * 3.0) * 1.0);
            color *= 1.0 + banding * 0.22 * bands;
            const float speck = nature_noise(p * 31.0, 37u, 0);
            color *= 1.0 + m.y * 0.22 * speck;
        }
        color *= 1.0 - m.z * 0.75 * saturate(c.surface.uv.x);
        // A seed's tint (rock@1 color_v), scan or procedural; 0 is none.
        if (c.record.emission_metallic.w > 0.0) {
            color *= nature_unpack3(c.record.emission_metallic.w) * 2.0;
        }
        if (m.x > 0.0) {
            const float up = c.surface.object_normal.y + nature_fbm(p * 2.3, 41u, 3) * 0.35;
            const float moss = smoothstep(1.0 - m.x, 1.0 - m.x + 0.22, up);
            color = lerp(color, moss_color * (0.8 + 0.4 * nature_noise(p * 12.0, 43u, 0)), moss);
        }
        return float4(color, 1.0);
    }
    override float3 evalNormal(MaterialContext c) {
        const float grit = nature_unpack3(c.record.custom0.z).y;
        const float3 n = normalize(c.surface.normal);
        if (grit <= 0.0) {
            return n;
        }
        const float3 p = c.surface.object_position * 9.0;
        const float e = 0.05;
        const float h = nature_fbm(p, 51u, 3);
        const float3 g = float3(nature_fbm(p + float3(e, 0.0, 0.0), 51u, 3) - h,
                                nature_fbm(p + float3(0.0, e, 0.0), 51u, 3) - h,
                                nature_fbm(p + float3(0.0, 0.0, e), 51u, 3) - h) / e;
        float3 gw = mul(c.surface.object_to_world, g);
        gw -= n * dot(gw, n);
        const float3 shading = normalize(n - gw * grit * 0.06);
        return dot(shading, c.surface.geometric_normal) > 0.0 ? shading : n;
    }
    override float2 evalMetallicRoughness(MaterialContext c) {
        const float cavity = saturate(c.surface.uv.x);
        return float2(0.0, lerp(c.record.roughness, 1.0, cavity * 0.5));
    }
};

// ---- impostors (ADR 0149, veach/impostor.slang) -------------------------------------------------------------------
// A far tree as one quad facing the viewer: its three nearest baked frames blended, from the atlas's albedo and
// coverage (base_color_texture) and its normal and light transmission (normal_texture), at the mip the pixel's
// footprint asks (custom0.x: texels per frame; custom0.y: the coarsest mip, which keeps each frame apart). The quad's
// normal and tangent are the model's up and x axis (scene.slang's impostor_vertex): the baked normals turn with them.

struct ImpostorTaps {
    float3 color;
    float alpha;
    float3 normal;  ///< the model's space; zero unless asked
    float share;
};

ImpostorTaps impostor_taps(MaterialContext c, bool with_normal) {
    float2 local;
    const float2 grid = impostor_decode_uv(c.surface.uv, local);
    uint2 frames[3];
    float3 weights;
    impostor_blend(grid, frames, weights);
    const float3 d = impostor_decode(grid / float(impostor_frames - 1));
    const float footprint = max(length(c.surface.uv_dx), length(c.surface.uv_dy)) * c.record.custom0.x;
    const float lod = clamp(log2(max(footprint, 1e-6)), 0.0, c.record.custom0.y);
    ImpostorTaps t;
    t.color = float3(0.0, 0.0, 0.0);
    t.alpha = 0.0;
    t.normal = float3(0.0, 0.0, 0.0);
    t.share = 0.0;
    for (uint k = 0; k < 3; ++k) {
        if (weights[k] <= 0.0) {
            continue;
        }
        const float2 uv = impostor_atlas_uv(frames[k], impostor_frame_local(frames[k], d, local));
        const float4 a = nonuniform(c.record.base_color_texture)->SampleLevel(nonuniform(c.record.sampler), uv, lod);
        const float w = weights[k] * a.a;
        t.color += w * a.rgb;
        t.alpha += w;
        if (with_normal) {
            const float4 n = nonuniform(c.record.normal_texture)->SampleLevel(nonuniform(c.record.sampler), uv, lod);
            t.normal += w * (n.xyz * 2.0 - 1.0);
            t.share += w * n.w;
        }
    }
    if (t.alpha > 1e-4) {
        t.color /= t.alpha;
        t.share /= t.alpha;
    }
    return t;
}

struct NatureImpostor : IMaterial {
    override float4 evalBaseColor(MaterialContext c) {
        const ImpostorTaps t = impostor_taps(c, false);
        return float4(t.color, t.alpha);
    }
    override SurfaceSample evalSurface(MaterialContext c) {
        const ImpostorTaps t = impostor_taps(c, true);
        SurfaceSample s;
        s.base_color = t.color;
        s.alpha = t.alpha;
        const float3 y = normalize(c.surface.normal);
        float3 x = c.surface.tangent.xyz - y * dot(c.surface.tangent.xyz, y);
        x = dot(x, x) > 1e-12 ? normalize(x) : normalize(cross(y, float3(0.0, 0.0, 1.0)) + float3(1e-5, 0.0, 0.0));
        const float3 z = cross(x, y);
        float3 n = x * t.normal.x + y * t.normal.y + z * t.normal.z;
        n = dot(n, n) > 1e-8 ? normalize(n) : c.surface.geometric_normal;
        // A baked normal turned away from the viewer (a leaf seen edge-on in its frame) is brought back to its side.
        const float facing = dot(n, c.surface.geometric_normal);
        if (facing < 0.05) {
            n = normalize(n + c.surface.geometric_normal * (0.05 - facing));
        }
        s.normal = n;
        s.metallic = 0.0;
        s.roughness = c.record.roughness;
        s.emission = float3(0.0, 0.0, 0.0);
        s.transmission = nature_transmission(t.color, t.share);
        return s;
    }
    override float2 evalMetallicRoughness(MaterialContext c) { return float2(0.0, c.record.roughness); }
};

/// A mushroom (veach:mushroom@1): uv.x the part (0 stem, 0.5 gills, 1 cap), uv.y how far out on the cap or up the
/// stem. base_color the cap's middle; custom0 the rim, stem, gills and spots colors; metallic packs the spots' share,
/// the color variation and the spots' frequency (log2 of per-meter, / 16); the record's emission glows on the cap.
struct NatureMushroom : IMaterial {
    override float4 evalBaseColor(MaterialContext c) {
        const float part = c.surface.uv.x;
        const float t = saturate(c.surface.uv.y);
        const float3 m = nature_unpack3(c.record.emission_metallic.w);  // spots, color_v, log2(frequency) / 16
        const float3 p = c.surface.object_position;
        float3 color;
        if (part > 0.75) {
            color = lerp(c.record.base_color.rgb, nature_unpack3(c.record.custom0.x), smoothstep(0.25, 1.0, t));
            color *= 1.0 + m.y * 0.6 * nature_fbm(p * 18.0, 61u, 2);
            if (m.x > 0.0) {
                const float frequency = exp2(m.z * 16.0);
                const float n = nature_noise(p * frequency, 67u, 0);
                const float spot = smoothstep(0.82 - 0.5 * m.x, 0.95 - 0.5 * m.x, n) * smoothstep(0.98, 0.7, t);
                color = lerp(color, nature_unpack3(c.record.custom0.w), spot);
            }
        } else if (part > 0.25) {
            color = nature_unpack3(c.record.custom0.z) * (0.75 + 0.25 * t);
        } else {
            color = nature_unpack3(c.record.custom0.y) * (0.8 + 0.2 * t);
            color *= 1.0 + 0.15 * nature_noise(p * 60.0, 71u, 0);
        }
        return float4(color, 1.0);
    }
    override float2 evalMetallicRoughness(MaterialContext c) {
        return float2(0.0, c.surface.uv.x > 0.75 ? c.record.roughness : 0.85);
    }
    override float3 evalEmission(MaterialContext c) {
        const float cap = c.surface.uv.x > 0.75 ? 0.5 + 0.5 * saturate(c.surface.uv.y) : 0.15;
        return c.record.emission_metallic.xyz * cap;
    }
};
