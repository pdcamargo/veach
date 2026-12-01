// veach: canonical
// veach:rock@1 (docs/specs/procedural-models/spec.md, ADR 0117): a star-shaped solid around its center, r(direction):
// an ellipsoid chipped by random planes (smooth-min'd, so edges are worn by `roundness`), with fractal or ridged noise,
// sedimentary strata, crystal spikes and a flat or sunk base. Meshed as a spherified cube at four resolutions from the
// same function, so LODs nest and every vertex is a pure function of its direction. Overhangs and arches need a
// volume (an SDF through the voxel mesher): a later generator (VCH-182).

#include "build.hpp"
#include "generators.hpp"

#include <algorithm>
#include <cmath>

namespace veach::nature::detail {

namespace {

struct Rock {
    dvec3 scale{1.0, 0.7, 0.85};
    std::uint32_t facets = 12;
    double facet_depth = 0.25, roundness = 0.15;
    double noise = 0.08, noise_scale = 2.0, ridged = 0.0, detail = 0.02;
    std::uint32_t octaves = 5;
    double strata = 0.0, strata_count = 6.0, strata_tilt = 10.0;
    std::uint32_t spikes = 0;
    double spike_length = 1.0, spike_sharpness = 40.0;
    double base = 0.35;  // fraction of the height below which the rock is flattened (sits on the ground)
    std::uint64_t seed = 0;
    std::vector<dvec3> planes;  // unit normals
    std::vector<double> offsets;
    std::vector<dvec3> spike_dirs;
    std::vector<double> spike_scale;
    dvec3 strata_axis{0.0, 1.0, 0.0};
};

double smin(double a, double b, double k) {
    if (k <= 0.0) {
        return std::min(a, b);
    }
    const double h = clamp01(0.5 + 0.5 * (b - a) / k);
    return lerp(b, a, h) - k * h * (1.0 - h);
}

dvec3 sphere_point(Random& r) {
    const double z = r.signed_unit();
    const double phi = r.unit() * 2.0 * pi;
    const double s = std::sqrt(std::max(0.0, 1.0 - z * z));
    return {s * dmath::cos(phi), z, s * dmath::sin(phi)};
}

/// The ellipsoid's radius along the unit direction d.
double ellipsoid(const Rock& k, const dvec3& d) {
    const dvec3 q = d / k.scale;
    return 1.0 / std::sqrt(math::dot(q, q));
}

struct Sample {
    double radius = 1.0;
    double hull = 1.0;  // the chipped shape before noise (cavities are where noise cut in)
};

Sample rock_radius(const Rock& k, const dvec3& d) {
    double r = ellipsoid(k, d);
    for (std::size_t i = 0; i < k.planes.size(); ++i) {
        const double c = math::dot(d, k.planes[i]);
        if (c > 1e-4) {
            r = smin(r, k.offsets[i] / c, k.roundness * 0.35);
        }
    }
    // The base: flattened below a plane at -base * height.
    const double floor_y = -k.base * k.scale.y;
    if (d.y < -1e-4 && k.base < 1.0) {
        r = smin(r, floor_y / d.y, k.roundness * 0.2);
    }
    Sample s;
    s.hull = r;
    const dvec3 p = d * r;
    double n = fbm(k.seed, p * k.noise_scale, k.octaves);
    if (k.ridged > 0.0) {
        const double ridge = 1.0 - 2.0 * std::abs(n);
        n = lerp(n, ridge * 0.6, k.ridged);
    }
    r *= 1.0 + k.noise * n;
    if (k.detail > 0.0) {
        // Fine relief: chips and pits a few centimeters across on a meter-sized rock.
        const double fine = fbm(k.seed + 101, p * (k.noise_scale * 5.0), 4, 0.55);
        r *= 1.0 + k.detail * (1.0 - 2.0 * std::abs(fine));
    }
    if (k.strata > 0.0) {
        const double h = math::dot(p, k.strata_axis) * k.strata_count;
        const double f = h - std::floor(h);
        // Each layer's lip sticks out; its underside erodes back.
        r *= 1.0 - k.strata * 0.08 * smoothstep(0.55, 1.0, f) + k.strata * 0.03 * smoothstep(0.0, 0.2, f);
    }
    for (std::size_t i = 0; i < k.spike_dirs.size(); ++i) {
        const double c = math::dot(d, k.spike_dirs[i]);
        if (c > 0.0) {
            r += k.spike_length * k.spike_scale[i] * dmath::pow(c, k.spike_sharpness);
        }
    }
    s.radius = r;
    return s;
}

/// The spherified cube's direction for face f at (a, b) in [-1, 1].
dvec3 cube_direction(int face, double a, double b) {
    dvec3 c;
    switch (face) {
        case 0: c = {1.0, b, -a}; break;
        case 1: c = {-1.0, b, a}; break;
        case 2: c = {a, 1.0, -b}; break;
        case 3: c = {a, -1.0, b}; break;
        case 4: c = {a, b, 1.0}; break;
        default: c = {-a, b, -1.0}; break;
    }
    const double x2 = c.x * c.x, y2 = c.y * c.y, z2 = c.z * c.z;
    const dvec3 s(c.x * std::sqrt(1.0 - y2 / 2.0 - z2 / 2.0 + y2 * z2 / 3.0),
                  c.y * std::sqrt(1.0 - z2 / 2.0 - x2 / 2.0 + z2 * x2 / 3.0),
                  c.z * std::sqrt(1.0 - x2 / 2.0 - y2 / 2.0 + x2 * y2 / 3.0));
    return safe_normalize(s, dvec3(0.0, 1.0, 0.0));
}

Lod mesh_rock(const Rock& k, std::uint32_t n, double size, double height_span) {
    MeshBuilder b;
    const double eps = 0.5 / n;
    for (int face = 0; face < 6; ++face) {
        const std::uint32_t first = b.vertex_count();
        for (std::uint32_t j = 0; j <= n; ++j) {
            for (std::uint32_t i = 0; i <= n; ++i) {
                const double a = -1.0 + 2.0 * i / n;
                const double c = -1.0 + 2.0 * j / n;
                const dvec3 d = cube_direction(face, a, c);
                const Sample s = rock_radius(k, d);
                const dvec3 p = d * s.radius;
                // The normal from two neighbors along a basis fixed by the direction alone (seams agree).
                const dvec3 t1 = perpendicular(d);
                const dvec3 t2 = math::cross(d, t1);
                const dvec3 d1 = safe_normalize(d + t1 * eps, d);
                const dvec3 d2 = safe_normalize(d + t2 * eps, d);
                const dvec3 p1 = d1 * rock_radius(k, d1).radius;
                const dvec3 p2 = d2 * rock_radius(k, d2).radius;
                dvec3 normal = safe_normalize(math::cross(p1 - p, p2 - p), d);
                if (math::dot(normal, d) < 0.0) {
                    normal = -normal;
                }
                const dvec3 tangent = safe_normalize(t1 - normal * math::dot(t1, normal), perpendicular(normal));
                // uv: x = cavity (how far noise cut below the chipped shape), y = height in the rock (strata color).
                const double cavity = clamp01((s.hull - s.radius) / std::max(1e-6, s.hull) * 6.0);
                const double height = clamp01((p.y * size / height_span) + 0.5);
                b.vertex(p * size, normal, tangent, 1.0, dvec2(cavity, height), 0);
            }
        }
        for (std::uint32_t j = 0; j < n; ++j) {
            for (std::uint32_t i = 0; i < n; ++i) {
                const std::uint32_t v = first + j * (n + 1) + i;
                b.triangle(v, v + 1, v + n + 1, 0);
                b.triangle(v + 1, v + n + 2, v + n + 1, 0);
            }
        }
    }
    return b.take(false);
}

}  // namespace

Result<nlohmann::json> resolve_rock(const nlohmann::json& params) {
    Params p(params, "", "veach:rock@1");
    p.number("size_m", 1.0, 0.01, 200.0);
    p.vector("scale", {1.0, 0.7, 0.85}, 0.05, 10.0);
    p.integer("facets", 12, 0, 64);
    p.number("facet_depth", 0.25, 0.0, 0.9);
    p.number("roundness", 0.15, 0.0, 1.0);
    p.number("noise", 0.08, 0.0, 1.0);
    p.number("detail", 0.02, 0.0, 0.3);
    p.number("noise_scale", 2.0, 0.1, 32.0);
    p.integer("octaves", 5, 1, 8);
    p.number("ridged", 0.0, 0.0, 1.0);
    p.number("strata", 0.0, 0.0, 1.0);
    p.number("strata_count", 6.0, 1.0, 60.0);
    p.number("strata_tilt", 10.0, 0.0, 90.0);
    p.integer("spikes", 0, 0, 64);
    p.number("spike_length", 1.0, 0.0, 10.0);
    p.number("spike_sharpness", 40.0, 2.0, 400.0);
    p.number("base", 0.35, 0.0, 1.0);
    p.integer("resolution", 40, 4, 96);
    p.color("color", {0.33, 0.31, 0.28});
    p.color("color2", {0.22, 0.2, 0.18});
    p.color("moss_color", {0.12, 0.17, 0.06});
    p.number("moss", 0.0, 0.0, 1.0);
    p.number("grit", 0.5, 0.0, 1.0);
    p.number("cavity", 0.6, 0.0, 1.0);
    p.number("banding", 0.3, 0.0, 1.0);
    p.number("roughness", 0.8, 0.0, 1.0);
    p.number("glow", 0.0, 0.0, 100.0);
    p.color("glow_color", {0.2, 0.6, 1.0});
    p.text("scan", "");
    // Read only when given, so every model made without it keeps its resolved parameters (and cache key).
    if (p.has("color_v")) {
        p.number("color_v", 0.0, 0.0, 1.0);
    }
    if (p.has("tint")) {
        p.vector("tint", {1.0, 1.0, 1.0}, 0.0, 2.0);
    }
    return p.finish();
}

Result<Model> generate_rock(const nlohmann::json& j, std::uint64_t seed) {
    Rock k;
    k.seed = hash(seed, hash_id("veach:rock"));
    k.scale = get_color(j, "scale");
    k.scale = dvec3(std::max(k.scale.x, 0.05), std::max(k.scale.y, 0.05), std::max(k.scale.z, 0.05));
    k.facets = j.at("facets").get<std::uint32_t>();
    k.facet_depth = get(j, "facet_depth");
    k.roundness = get(j, "roundness");
    k.noise = get(j, "noise");
    k.detail = get(j, "detail");
    k.noise_scale = get(j, "noise_scale");
    k.octaves = j.at("octaves").get<std::uint32_t>();
    k.ridged = get(j, "ridged");
    k.strata = get(j, "strata");
    k.strata_count = get(j, "strata_count");
    k.spikes = j.at("spikes").get<std::uint32_t>();
    k.spike_length = get(j, "spike_length");
    k.spike_sharpness = get(j, "spike_sharpness");
    k.base = get(j, "base");
    Random r(k.seed, hash_id("facets"));
    for (std::uint32_t i = 0; i < k.facets; ++i) {
        const dvec3 n = sphere_point(r);
        k.planes.push_back(n);
        k.offsets.push_back(ellipsoid(k, n) * (1.0 - k.facet_depth * r.unit()));
    }
    Random sr(k.seed, hash_id("spikes"));
    for (std::uint32_t i = 0; i < k.spikes; ++i) {
        dvec3 d = sphere_point(sr);
        d.y = std::abs(d.y) * 0.8 + 0.2;  // crystals grow up and out
        k.spike_dirs.push_back(safe_normalize(d, dvec3(0.0, 1.0, 0.0)));
        k.spike_scale.push_back(0.4 + 0.6 * sr.unit());
    }
    Random tr(k.seed, hash_id("strata"));
    k.strata_axis =
        rotate(dvec3(0.0, 1.0, 0.0), rotate(dvec3(1.0, 0.0, 0.0), dvec3(0.0, 1.0, 0.0), tr.unit() * 2.0 * pi),
               radians(get(j, "strata_tilt")) * tr.unit());

    const double size = get(j, "size_m");
    const double span = 2.0 * k.scale.y * size;
    const auto n0 = j.at("resolution").get<std::uint32_t>();
    Model model;
    model.generator = "veach:rock@1";
    const std::array<std::uint32_t, 4> resolutions{n0, std::max(2u, n0 / 2), std::max(2u, n0 / 4),
                                                   std::max(2u, n0 / 8)};
    const std::array<float, 4> screens{0.3f, 0.12f, 0.05f, 0.015f};
    for (std::size_t i = 0; i < resolutions.size(); ++i) {
        Lod lod = mesh_rock(k, resolutions[i], size, span);
        lod.min_screen = screens[i];
        model.lods.push_back(std::move(lod));
    }
    // Sit on the ground: the lowest point of the finest LOD at y = 0 is the creator's job (size_m and base set it);
    // the origin stays the rock's center, so scatter can sink it.
    Material m;
    m.name = "rock";
    m.kind = "NatureRock";
    const dvec3 c = get_color(j, "color");
    m.base_color = {static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z), 1.0f};
    m.roughness = static_cast<float>(get(j, "roughness"));
    m.custom = {pack_rgb(get_color(j, "color2")), pack_rgb(get_color(j, "moss_color")),
                pack3(get(j, "moss"), get(j, "grit"), get(j, "cavity")), pack3(get(j, "banding"))};
    const double glow = get(j, "glow");
    const dvec3 gc = get_color(j, "glow_color");
    m.emissive = {static_cast<float>(gc.x * glow), static_cast<float>(gc.y * glow), static_cast<float>(gc.z * glow)};
    m.scan = j.at("scan").get<std::string>();
    // Color variety: `tint` multiplies the rock's color, scan or procedural (a palette body's blue boulders), and
    // `color_v` makes each seed (a scatter item's variant) lighter or darker, warmer or cooler, with more or less
    // moss. Packed into the never-metallic slot; 0 is no tint.
    const double color_v = j.contains("color_v") ? get(j, "color_v") : 0.0;
    if (color_v > 0.0 || j.contains("tint")) {
        Random cr(k.seed, hash_id("tint"));
        const double value = 1.0 + 0.4 * color_v * cr.signed_unit();
        const double warm = color_v * cr.signed_unit();
        const dvec3 base = j.contains("tint") ? get_color(j, "tint") : dvec3(1.0);
        const dvec3 tint = base * dvec3(1.0 + 0.22 * warm, 1.0 + 0.04 * warm, 1.0 - 0.22 * warm) * value;
        m.metallic = pack3(tint.x * 0.5, tint.y * 0.5, tint.z * 0.5);
        const double moss = std::clamp(get(j, "moss") * (1.0 + 0.7 * color_v * cr.signed_unit()), 0.0, 1.0);
        m.custom[2] = pack3(moss, get(j, "grit"), get(j, "cavity"));
    }
    model.materials.push_back(m);
    finish_bounds(model);
    return model;
}

}  // namespace veach::nature::detail
