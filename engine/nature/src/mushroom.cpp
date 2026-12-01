// veach: canonical
// veach:mushroom@1 (docs/guides/procedural-nature.md): a cluster of mushrooms, each a stem and a cap turned on a
// lathe: a stem leaning out of the cluster, swelling at its foot; a cap from a flat disc to a tall bell or a cone, its
// rim drooping, gills underneath. Small forest-floor clutter on Earth-like bodies, big glowing caps on alien ones.
// Drawn by NatureMushroom (nature_materials.slang): uv.x is the part (0 stem, 0.5 gills, 1 cap), uv.y how far out on
// the cap (0 center, 1 rim) or up the stem.

#include "build.hpp"
#include "generators.hpp"

#include <algorithm>
#include <cmath>

namespace veach::nature::detail {

namespace {

/// One profile point of a lathe: its radius, height, outward normal in the (radial, up) plane, and uv.
struct ProfilePoint {
    double r = 0.0, y = 0.0;
    double nr = 1.0, ny = 0.0;
    dvec2 uv{0.0};
};

/// Turns `profile` around the axis through `base` along `up` (sides around, first ring at `e1`).
void lathe(MeshBuilder& b, const std::vector<ProfilePoint>& profile, const dvec3& base, const dvec3& up,
           const dvec3& e1, std::uint32_t sides, double lean_x, double lean_z, double height) {
    const dvec3 e2 = math::cross(up, e1);
    std::uint32_t previous = 0;
    for (std::size_t k = 0; k < profile.size(); ++k) {
        const ProfilePoint& q = profile[k];
        // The lean bends the axis toward (lean_x, lean_z) as the square of the height.
        const double t = q.y / std::max(height, 1e-6);
        const dvec3 axis = base + up * q.y + (e1 * lean_x + e2 * lean_z) * (t * t * height);
        const std::uint32_t first = b.vertex_count();
        for (std::uint32_t j = 0; j <= sides; ++j) {
            const double a = 2.0 * pi * j / sides;
            const dvec3 radial = e1 * dmath::cos(a) + e2 * dmath::sin(a);
            const dvec3 n = safe_normalize(radial * q.nr + up * q.ny, up);
            const dvec3 around = safe_normalize(math::cross(up, radial), e2);
            b.vertex(axis + radial * q.r, n, around, 1.0, q.uv, 0);
        }
        if (k > 0) {
            for (std::uint32_t j = 0; j < sides; ++j) {
                const std::uint32_t a0 = previous + j, c0 = first + j;
                b.triangle(a0, c0, a0 + 1, 0);
                b.triangle(a0 + 1, c0, c0 + 1, 0);
            }
        }
        previous = first;
    }
}

/// Normals of a profile from its neighbors: outward (to the right of the direction of travel in (r, y)).
void profile_normals(std::vector<ProfilePoint>& p) {
    for (std::size_t k = 0; k < p.size(); ++k) {
        const ProfilePoint& a = p[k == 0 ? 0 : k - 1];
        const ProfilePoint& c = p[std::min(k + 1, p.size() - 1)];
        const double dr = c.r - a.r, dy = c.y - a.y;
        const double l = std::sqrt(dr * dr + dy * dy);
        if (l > 1e-9) {
            p[k].nr = dy / l;
            p[k].ny = -dr / l;
        }
    }
}

}  // namespace

Result<nlohmann::json> resolve_mushroom(const nlohmann::json& params) {
    Params p(params, "", "veach:mushroom@1");
    p.integer("count", 5, 1, 24);
    p.number("spread_m", 0.12, 0.0, 10.0);
    p.number("height_m", 0.1, 0.005, 20.0);
    p.number("size_v", 0.35, 0.0, 0.9);
    p.number("cap", 0.5, 0.1, 3.0);     // the cap's radius, a share of the height
    p.number("dome", 0.6, 0.0, 2.0);    // the cap's height over its radius: 0 a flat disc, 1 a dome, 2 a bell
    p.number("point", 0.0, 0.0, 1.0);   // 0 a round top, 1 a cone
    p.number("droop", 0.25, 0.0, 1.0);  // how far the rim curls down, a share of the cap's height
    p.number("stem", 0.12, 0.02, 0.6);  // the stem's radius, a share of the height
    p.number("foot", 0.4, 0.0, 2.0);    // how much the stem swells at its foot
    p.number("lean", 0.25, 0.0, 1.5);   // how far stems lean out of the cluster, a share of the height
    p.color("color", {0.45, 0.07, 0.03});
    p.color("color_rim", {0.6, 0.25, 0.06});
    p.color("color_stem", {0.62, 0.58, 0.5});
    p.color("color_gills", {0.5, 0.42, 0.33});
    p.color("color_spots", {0.8, 0.78, 0.72});
    p.number("spots", 0.0, 0.0, 1.0);
    p.number("color_v", 0.2, 0.0, 1.0);
    p.number("glow", 0.0, 0.0, 100.0);
    p.number("roughness", 0.55, 0.05, 1.0);
    p.integer("sides", 12, 4, 32);
    return p.finish();
}

Result<Model> generate_mushroom(const nlohmann::json& j, std::uint64_t seed) {
    const std::uint64_t s = hash(seed, hash_id("veach:mushroom"));
    const auto count = j.at("count").get<std::uint32_t>();
    const double spread = get(j, "spread_m");
    const double height = get(j, "height_m"), size_v = get(j, "size_v");
    const double cap = get(j, "cap"), dome = get(j, "dome"), point = get(j, "point"), droop = get(j, "droop");
    const double stem = get(j, "stem"), foot = get(j, "foot"), lean = get(j, "lean");
    const auto sides = j.at("sides").get<std::uint32_t>();

    struct One {
        dvec3 base;
        double h, lean_x, lean_z, turn, cap_r, dome;
    };
    std::vector<One> ones;
    for (std::uint32_t i = 0; i < count; ++i) {
        Random r(s, hash_id("one"), i);
        One o;
        // The first stands in the middle, the rest around it (the biggest near the middle).
        const double a = r.unit() * 2.0 * pi;
        const double d = i == 0 ? 0.0 : spread * std::sqrt((static_cast<double>(i) + r.unit()) / count);
        o.base = dvec3(dmath::cos(a) * d, 0.0, dmath::sin(a) * d);
        const double shrink = 1.0 - 0.45 * (i == 0 ? 0.0 : d / std::max(spread, 1e-6));
        o.h = height * shrink * (1.0 + size_v * r.signed_unit());
        const double out = lean * o.h * (0.4 + 0.6 * r.unit());
        o.lean_x = i == 0 ? 0.3 * out * r.signed_unit() : dmath::cos(a) * out;
        o.lean_z = i == 0 ? 0.3 * out * r.signed_unit() : dmath::sin(a) * out;
        o.turn = r.unit() * 2.0 * pi;
        o.cap_r = cap * o.h * (1.0 + 0.5 * size_v * r.signed_unit());
        o.dome = dome * (1.0 + 0.3 * r.signed_unit());
        ones.push_back(o);
    }

    Model model;
    model.generator = "veach:mushroom@1";
    const std::array<double, 4> side_share{1.0, 0.67, 0.5, 0.34};
    const std::array<std::uint32_t, 4> rings{8, 5, 3, 2};
    const std::array<float, 4> screens{0.3f, 0.12f, 0.05f, 0.015f};
    for (std::size_t lod = 0; lod < 4; ++lod) {
        MeshBuilder b;
        const auto n_sides =
            std::max<std::uint32_t>(4, static_cast<std::uint32_t>(std::floor(sides * side_share.at(lod) + 0.5)));
        const std::uint32_t n_rings = rings.at(lod);
        for (const One& o : ones) {
            const dvec3 up(0.0, 1.0, 0.0);
            const dvec3 e1(dmath::cos(o.turn), 0.0, dmath::sin(o.turn));
            const double rs = stem * o.h;
            const double cap_h = o.cap_r * o.dome;
            const double top = o.h + cap_h * (1.0 - droop);
            const double rim_y = o.h - cap_h * droop;
            // The stem: from a little below the ground to under the cap, swelling at its foot.
            std::vector<ProfilePoint> stem_p;
            for (std::uint32_t k = 0; k <= n_rings; ++k) {
                const double t = static_cast<double>(k) / n_rings;
                ProfilePoint q;
                q.y = -0.05 * o.h + t * (o.h * 1.02);
                const double swell = 1.0 + foot * (1.0 - t) * (1.0 - t) * (1.0 - t);
                q.r = rs * swell * (1.0 - 0.15 * t);
                q.uv = dvec2(0.0, t);
                stem_p.push_back(q);
            }
            profile_normals(stem_p);
            // The cap: its top from the center out to the rim, then the gills back in to the stem.
            std::vector<ProfilePoint> cap_p;
            const std::uint32_t cap_rings = n_rings + 2;
            for (std::uint32_t k = 0; k <= cap_rings; ++k) {
                const double t = static_cast<double>(k) / cap_rings;  // 0 center, 1 rim
                ProfilePoint q;
                q.r = o.cap_r * t;
                // Round: a quarter ellipse; pointed: a cone; both fall toward the drooping rim.
                const double round = std::sqrt(std::max(0.0, 1.0 - t * t));
                const double shape = lerp(round, 1.0 - t, point);
                q.y = rim_y + (top - rim_y) * shape;
                q.uv = dvec2(1.0, t);
                cap_p.push_back(q);
            }
            for (std::uint32_t k = 1; k <= 2; ++k) {
                const double t = static_cast<double>(k) / 2.0;  // the gills, rim to stem
                ProfilePoint q;
                q.r = lerp(o.cap_r * 0.97, rs * 0.8, t);
                q.y = rim_y + cap_h * 0.05 + (o.h - rim_y) * t * 0.9;
                q.uv = dvec2(0.5, 1.0 - t);
                cap_p.push_back(q);
            }
            profile_normals(cap_p);
            cap_p.front().nr = 0.0;
            cap_p.front().ny = 1.0;
            lathe(b, stem_p, o.base, up, e1, n_sides, o.lean_x, o.lean_z, o.h);
            lathe(b, cap_p, o.base, up, e1, n_sides, o.lean_x, o.lean_z, o.h);
        }
        Lod l = b.take(false);
        l.min_screen = screens.at(lod);
        model.lods.push_back(std::move(l));
    }

    Material m;
    m.name = "mushroom";
    m.kind = "NatureMushroom";
    const dvec3 c = get_color(j, "color");
    m.base_color = {static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z), 1.0f};
    m.roughness = static_cast<float>(get(j, "roughness"));
    m.custom = {pack_rgb(get_color(j, "color_rim")), pack_rgb(get_color(j, "color_stem")),
                pack_rgb(get_color(j, "color_gills")), pack_rgb(get_color(j, "color_spots"))};
    // Spots about a fifth of the cap across: their frequency per model meter, as log2 / 16.
    const double frequency = 4.0 / std::max(cap * height, 1e-3);
    m.metallic = pack3(get(j, "spots"), get(j, "color_v"), dmath::log2(frequency) / 16.0);
    // The cap glows (the material keeps the stem dark): its rim color, brightened.
    const double glow = get(j, "glow");
    const dvec3 rim = get_color(j, "color_rim");
    m.emissive = {static_cast<float>(rim.x * glow), static_cast<float>(rim.y * glow), static_cast<float>(rim.z * glow)};
    m.double_sided = true;  // the gills' inner edge leaves a gap to the stem
    model.materials.push_back(m);
    finish_bounds(model);
    return model;
}

}  // namespace veach::nature::detail
