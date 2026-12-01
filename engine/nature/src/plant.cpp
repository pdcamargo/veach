// veach: canonical
// veach:plant@1 (docs/specs/procedural-models/spec.md, ADR 0117): a parametric skeleton in the spirit of Weber and
// Penn (1995) — a trunk, up to three levels of branches with phyllotaxis, curvature, twist and tropism, leaves or
// fronds on the last level — meshed into four LODs from the same skeleton. Every draw comes from a counter-based hash
// keyed by the stem's path, so a parameter change moves only what it touches and every LOD shows the same plant.

#include "build.hpp"
#include "generators.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace veach::nature::detail {

namespace {

constexpr std::array<std::string_view, 8> crown_shapes{"conical", "spherical", "hemispherical", "cylindrical",
                                                       "tapered", "flame",     "inverse",       "tend_flame"};
constexpr std::array<std::string_view, 12> leaf_shapes{"broad", "oval",  "lanceolate", "needle", "heart", "lobed",
                                                       "frond", "round", "ring",       "spike",  "fan",   "sprig"};
constexpr std::array<std::string_view, 3> arrangements{"along", "tips", "whorls"};

/// The look of one leaf shape: what the LeafMaterial draws on a card (nature_materials.slang).
struct LeafForm {
    double width, widest, tip, lobes, lobe_depth, slant, serration, vein, hole, notch;
};

LeafForm leaf_form(std::string_view shape) {
    if (shape == "oval") {
        return {0.62, 0.5, 0.25, 0, 0, 0, 0.0, 0.4, 0, 0};
    }
    if (shape == "lanceolate") {
        return {0.22, 0.35, 0.85, 0, 0, 0, 0.05, 0.5, 0, 0};
    }
    if (shape == "needle") {
        return {0.07, 0.5, 0.95, 0, 0, 0, 0, 0.0, 0, 0};
    }
    if (shape == "heart") {
        return {0.75, 0.3, 0.7, 0, 0, 0, 0.1, 0.5, 0, 0.6};
    }
    if (shape == "lobed") {
        return {0.7, 0.55, 0.4, 5, 0.45, 0.25, 0.0, 0.5, 0, 0};
    }
    if (shape == "frond") {
        return {0.85, 0.35, 0.8, 22, 1.0, 0.6, 0.0, 0.3, 0, 0};
    }
    if (shape == "round") {
        return {1.0, 0.5, 0.0, 0, 0, 0, 0.0, 0.6, 0, 0.3};
    }
    if (shape == "ring") {
        return {1.0, 0.5, 0.0, 0, 0, 0, 0.0, 0.2, 0.55, 0};
    }
    if (shape == "spike") {
        return {0.16, 0.12, 1.0, 0, 0, 0, 0.0, 0.2, 0, 0};
    }
    if (shape == "fan") {
        return {0.95, 0.85, 0.0, 9, 0.35, 0.0, 0.0, 0.7, 0, 0.0};
    }
    if (shape == "sprig") {
        return {0.8, 0.45, 0.6, 9, 0.85, 0.4, 0.0, 0.2, 0, 0};
    }
    return {0.55, 0.45, 0.6, 0, 0, 0, 0.12, 0.5, 0, 0};  // broad
}

double crown_ratio(std::string_view shape, double t) {
    t = clamp01(t);
    if (shape == "conical") {
        return 0.2 + 0.8 * (1.0 - t);
    }
    if (shape == "spherical") {
        return 0.2 + 0.8 * dmath::sin(pi * t);
    }
    if (shape == "hemispherical") {
        return 0.2 + 0.8 * dmath::sin(0.5 * pi * (1.0 - t));
    }
    if (shape == "cylindrical") {
        return 1.0;
    }
    if (shape == "flame") {
        return t <= 0.7 ? 0.05 + 0.95 * t / 0.7 : 0.05 + 0.95 * (1.0 - t) / 0.3;
    }
    if (shape == "inverse") {
        return 0.2 + 0.8 * t;
    }
    if (shape == "tend_flame") {
        return t <= 0.7 ? 0.5 + 0.5 * t / 0.7 : 0.5 + 0.5 * (1.0 - t) / 0.3;
    }
    return 0.5 + 0.5 * (1.0 - t);  // tapered
}

struct StemSpec {
    double length = 1.0, length_v = 0.0;  // trunk: m; levels: of the parent's
    double radius = 0.03;                 // trunk: of the height; levels: of the parent's radius there
    double taper = 0.9, flare = 0.0, bulge = 0.0, bulges = 0.0;
    double curve = 0.0, curve_v = 0.0, twist = 0.0, gravity = 0.0;  // degrees, gravity unitless
    double count = 0, start = 0.3, angle = 45.0, angle_v = 10.0, rotate = 137.5;
    std::uint32_t sides = 8, segments = 8;
};

StemSpec read_stem(Params& p, bool trunk, const StemSpec& d) {
    StemSpec s = d;
    if (trunk) {
        s.radius = p.number("radius", d.radius, 0.002, 0.5);
        s.flare = p.number("flare", d.flare, 0.0, 3.0);
    } else {
        s.count = p.integer("count", static_cast<std::uint32_t>(d.count), 0, 200);
        s.start = p.number("start", d.start, 0.0, 1.0);
        s.length = p.number("length", d.length, 0.01, 2.0);
        s.length_v = p.number("length_v", d.length_v, 0.0, 1.0);
        s.radius = p.number("radius", d.radius, 0.05, 1.0);
        s.angle = p.number("angle", d.angle, 0.0, 180.0);
        s.angle_v = p.number("angle_v", d.angle_v, 0.0, 90.0);
        s.rotate = p.number("rotate", d.rotate, -360.0, 360.0);
    }
    s.taper = p.number("taper", d.taper, 0.0, 1.0);
    s.bulge = p.number("bulge", d.bulge, -0.9, 3.0);
    s.bulges = p.number("bulges", d.bulges, 0.0, 40.0);
    s.curve = p.number("curve", d.curve, -1080.0, 1080.0);
    s.curve_v = p.number("curve_v", d.curve_v, 0.0, 360.0);
    s.twist = p.number("twist", d.twist, -1440.0, 1440.0);
    s.gravity = p.number("gravity", d.gravity, -4.0, 4.0);
    s.sides = p.integer("sides", d.sides, 3, 32);
    s.segments = p.integer("segments", d.segments, 1, 64);
    return s;
}

struct Stem {
    std::int32_t parent = -1;
    std::uint32_t level = 0;
    std::vector<dvec3> points;
    std::vector<dvec3> tangents;
    std::vector<double> radii;
    dvec3 normal0{1.0, 0.0, 0.0};  // the first ring's frame (transported along)
    double length = 0.0;
    double nominal = 0.0;  // the length this level aims for (child counts scale by length / nominal)
    std::uint64_t key = 0;
    std::uint32_t branch = 0;
    double bark_repeats = 1.0;
};

struct Leaf {
    dvec3 base, dir, width_dir;
    double length = 0.0, width = 0.0;
    std::uint32_t branch = 0;
    std::uint64_t key = 0;
    dvec2 cell{0.0};
};

struct Plant {
    double height = 8.0;
    std::string crown = "tapered";
    StemSpec trunk;
    std::vector<StemSpec> levels;
    // leaves
    std::uint32_t leaf_count = 0;
    double leaf_size = 0.1, leaf_size_v = 0.2, leaf_aspect = 0.6, leaf_angle = 50.0, leaf_bend = 10.0;
    double leaf_start = 0.3, leaf_roll = 20.0, leaf_normals = 0.5;
    std::uint32_t leaf_from_level = 9;  // leaves on stems of this level and deeper (clamped to the deepest)
    std::uint32_t leaf_segments = 1;
    std::string arrangement = "along";
    std::array<double, 2> cells{16.0, 4.0};
    double bark_tile = 0.6;
    std::uint64_t seed = 0;
};

class Grower {
public:
    explicit Grower(const Plant& plant) : p_(plant) {}

    std::vector<Stem> stems;
    std::vector<Leaf> leaves;

    void grow() {
        const StemSpec& t = p_.trunk;
        Random r(p_.seed, hash_id("trunk"));
        const dvec3 up(0.0, 1.0, 0.0);
        const double lean = radians(r.signed_unit() * t.curve_v * 0.25);
        const dvec3 lean_axis = rotate(dvec3(1.0, 0.0, 0.0), up, r.unit() * 2.0 * pi);
        const dvec3 dir = rotate(up, lean_axis, lean);
        const double r0 = t.radius * p_.height;
        Stem trunk = grow_stem(-1, 0, dvec3(0.0), dir, p_.height, r0, r0 * (1.0 - t.taper), t, hash(p_.seed, 1), true);
        trunk.nominal = p_.height;
        stems.push_back(std::move(trunk));
        // Breadth first: stems of a level are numbered before the next level's.
        for (std::size_t i = 0; i < stems.size(); ++i) {
            const std::uint32_t level = stems[i].level;
            if (level < p_.levels.size()) {
                spawn_children(static_cast<std::uint32_t>(i));
            }
        }
        for (std::size_t i = 0; i < stems.size(); ++i) {
            if (stems[i].level >= std::min<std::size_t>(p_.leaf_from_level, p_.levels.size())) {
                add_leaves(static_cast<std::uint32_t>(i));
            }
        }
    }

private:
    Stem grow_stem(std::int32_t parent, std::uint32_t level, dvec3 origin, dvec3 dir, double length, double r0,
                   double r1, const StemSpec& s, std::uint64_t key, bool is_trunk) {
        Stem stem;
        stem.parent = parent;
        stem.level = level;
        stem.length = length;
        stem.key = key;
        Random r(key, hash_id("stem"));
        const dvec3 up(0.0, 1.0, 0.0);
        dvec3 axis = math::cross(dir, up);
        axis = math::dot(axis, axis) < 1e-10 ? rotate(perpendicular(dir), dir, r.unit() * 2.0 * pi)
                                             : safe_normalize(axis, perpendicular(dir));
        if (is_trunk) {
            axis = rotate(axis, dir, r.unit() * 2.0 * pi);
        }
        stem.normal0 = perpendicular(dir);
        const std::uint32_t n = std::max<std::uint32_t>(1, s.segments);
        const double step = length / n;
        const double curve = radians(s.curve) / n;
        const double twist = radians(s.twist) / n;
        dvec3 p = origin;
        dvec3 d = dir;
        for (std::uint32_t i = 0; i <= n; ++i) {
            const double t = static_cast<double>(i) / n;
            double radius = lerp(r0, r1, t);
            if (s.flare > 0.0 && t < 0.25) {
                const double f = 1.0 - t / 0.25;
                radius *= 1.0 + s.flare * f * f * f;
            }
            if (s.bulge != 0.0 && s.bulges > 0.0) {
                radius *= 1.0 + s.bulge * (0.5 - 0.5 * dmath::cos(2.0 * pi * s.bulges * t));
            }
            stem.points.push_back(p);
            stem.tangents.push_back(d);
            stem.radii.push_back(std::max(radius, 1e-4));
            if (i == n) {
                break;
            }
            d = rotate(d, axis, curve + radians(s.curve_v) / n * r.signed_unit());
            if (s.gravity != 0.0) {
                d = safe_normalize(d + up * (s.gravity / n), d);
            }
            axis = rotate(axis, d, twist);
            axis = safe_normalize(axis - d * math::dot(axis, d), perpendicular(d));
            p += d * step;
        }
        // The tip closes to a point.
        stem.radii.back() = std::min(stem.radii.back(), r1 > 0.0 ? r1 : stem.radii.back());
        stem.branch = static_cast<std::uint32_t>(stems.size());
        return stem;
    }

    /// Point, tangent and radius at t in [0, 1] along a stem.
    void sample(const Stem& s, double t, dvec3& point, dvec3& tangent, double& radius) const {
        const double x = clamp01(t) * static_cast<double>(s.points.size() - 1);
        const auto i = std::min<std::size_t>(static_cast<std::size_t>(std::floor(x)), s.points.size() - 2);
        const double f = x - static_cast<double>(i);
        point = s.points[i] + (s.points[i + 1] - s.points[i]) * f;
        tangent = safe_normalize(s.tangents[i] + (s.tangents[i + 1] - s.tangents[i]) * f, s.tangents[i]);
        radius = lerp(s.radii[i], s.radii[i + 1], f);
    }

    void spawn_children(std::uint32_t parent_index) {
        const Stem parent = stems[parent_index];  // copy: stems grows
        const StemSpec& s = p_.levels[parent.level];
        double count = s.count;
        if (parent.level > 0 && parent.nominal > 0.0) {
            count *= std::min(1.0, 0.35 + 0.65 * parent.length / parent.nominal);
        }
        const auto n = static_cast<std::uint32_t>(std::floor(count + 0.5));
        Random r(parent.key, hash_id("children"));
        const double phi0 = r.unit() * 2.0 * pi;
        for (std::uint32_t i = 0; i < n; ++i) {
            Random c(parent.key, hash_id("child"), i);
            const double t = s.start + (1.0 - s.start) * ((static_cast<double>(i) + 0.5 + 0.4 * c.signed_unit()) / n);
            dvec3 point, tangent;
            double radius = 0.0;
            sample(parent, t, point, tangent, radius);
            const double phi = phi0 + radians(s.rotate) * i + radians(8.0) * c.signed_unit();
            const dvec3 side = rotate(parent.normal0, parent.tangents.front(), phi);
            const dvec3 side_here = safe_normalize(side - tangent * math::dot(side, tangent), perpendicular(tangent));
            const double angle = radians(s.angle + s.angle_v * c.signed_unit());
            const dvec3 dir =
                rotate(tangent, safe_normalize(math::cross(tangent, side_here), perpendicular(tangent)), angle);
            double shape = parent.level == 0 ? crown_ratio(p_.crown, (t - s.start) / std::max(1e-6, 1.0 - s.start))
                                             : 1.0 - 0.5 * t;
            const double length =
                std::max(0.01, parent.length * s.length * shape * (1.0 + s.length_v * c.signed_unit()));
            const double r0 =
                std::min(radius * 0.9, radius * s.radius * std::sqrt(std::max(0.05, length / parent.length)) * 1.6);
            Stem child = grow_stem(static_cast<std::int32_t>(parent_index), parent.level + 1, point, dir, length, r0,
                                   r0 * (1.0 - s.taper), s, hash(parent.key, hash_id("stem"), i), false);
            child.nominal = parent.nominal * s.length;
            stems.push_back(std::move(child));
        }
    }

    void add_leaves(std::uint32_t stem_index) {
        const Stem& stem = stems[stem_index];
        const std::uint32_t n = p_.leaf_count;
        const dvec3 up(0.0, 1.0, 0.0);
        Random r(stem.key, hash_id("leaves"));
        const double phi0 = r.unit() * 2.0 * pi;
        for (std::uint32_t i = 0; i < n; ++i) {
            Random c(stem.key, hash_id("leaf"), i);
            double t = 1.0;
            double phi = phi0 + radians(137.5) * i;
            if (p_.arrangement == "along") {
                t = p_.leaf_start +
                    (1.0 - p_.leaf_start) * ((static_cast<double>(i) + 0.5 + 0.3 * c.signed_unit()) / n);
            } else if (p_.arrangement == "tips") {
                phi = phi0 + 2.0 * pi * i / n + radians(10.0) * c.signed_unit();
            } else {  // whorls of five
                const std::uint32_t whorls = std::max<std::uint32_t>(1, (n + 4) / 5);
                const std::uint32_t w = i / 5;
                t = p_.leaf_start + (1.0 - p_.leaf_start) * ((static_cast<double>(w) + 0.5) / whorls);
                phi = phi0 + 2.0 * pi * (i % 5) / 5.0 + radians(36.0) * w;
            }
            dvec3 point, tangent;
            double radius = 0.0;
            sample(stem, t, point, tangent, radius);
            const dvec3 side = rotate(stem.normal0, stem.tangents.front(), phi);
            const dvec3 side_here = safe_normalize(side - tangent * math::dot(side, tangent), perpendicular(tangent));
            const double angle = radians(p_.leaf_angle + 12.0 * c.signed_unit());
            dvec3 dir = rotate(tangent, safe_normalize(math::cross(tangent, side_here), perpendicular(tangent)), angle);
            dvec3 width = math::cross(up, dir);
            width = math::dot(width, width) < 1e-8 ? side_here : safe_normalize(width, side_here);
            width = rotate(width, dir, radians(p_.leaf_roll) * c.signed_unit());
            Leaf leaf;
            leaf.base = point;
            leaf.dir = dir;
            leaf.width_dir = width;
            leaf.length = p_.leaf_size * (1.0 + p_.leaf_size_v * c.signed_unit());
            leaf.width = leaf.length * p_.leaf_aspect;
            leaf.branch = stem.branch;
            leaf.key = hash(stem.key, hash_id("leaf"), i);
            const auto cols = static_cast<std::uint64_t>(p_.cells[0]);
            const auto rows = static_cast<std::uint64_t>(p_.cells[1]);
            const std::uint64_t cell = c.bits() % (cols * rows);
            leaf.cell = dvec2(static_cast<double>(cell % cols), static_cast<double>(cell / cols));
            leaves.push_back(leaf);
        }
    }

    const Plant& p_;
};

/// A plant with at most this many leaves keeps them all in every LOD, with at least few_leaves_segments segments.
constexpr std::size_t few_leaves_count = 48;
constexpr std::uint32_t few_leaves_segments = 4;

struct LodSettings {
    double sides = 1.0;  // fraction of the sides
    std::uint32_t stride = 1;
    std::uint32_t max_level = 9;  // stems deeper than this are dropped
    std::uint32_t leaf_keep = 1;  // keep one leaf in this many, scaled up to keep the area
    std::uint32_t leaf_segments = 99;
    float min_screen = 0.0f;
};

void mesh_stem(MeshBuilder& b, const Stem& s, std::uint32_t sides, std::uint32_t stride, double tile) {
    std::vector<std::size_t> rows;
    for (std::size_t i = 0; i < s.points.size(); i += stride) {
        rows.push_back(i);
    }
    if (rows.back() != s.points.size() - 1) {
        rows.push_back(s.points.size() - 1);
    }
    const double repeats = s.bark_repeats;
    // Rotation-minimizing frames: carry the first ring's normal along the tangents.
    dvec3 normal =
        safe_normalize(s.normal0 - s.tangents[0] * math::dot(s.normal0, s.tangents[0]), perpendicular(s.tangents[0]));
    double along = 0.0;
    std::uint32_t previous = 0;
    for (std::size_t k = 0; k < rows.size(); ++k) {
        const std::size_t i = rows[k];
        const dvec3 t = s.tangents[i];
        normal = safe_normalize(normal - t * math::dot(normal, t), perpendicular(t));
        const dvec3 binormal = math::cross(t, normal);
        if (k > 0) {
            along += math::length(s.points[i] - s.points[rows[k - 1]]);
        }
        const bool tip = k + 1 == rows.size();
        const std::uint32_t first = b.vertex_count();
        for (std::uint32_t j = 0; j <= sides; ++j) {
            const double a = 2.0 * pi * j / sides;
            const dvec3 radial = normal * dmath::cos(a) + binormal * dmath::sin(a);
            const dvec3 around = safe_normalize(math::cross(t, radial), binormal);
            const double radius = tip ? s.radii[i] * 0.15 : s.radii[i];
            b.vertex(s.points[i] + radial * radius, radial, around, 1.0, dvec2(repeats * j / sides, along / tile),
                     static_cast<std::uint16_t>(std::min<std::uint32_t>(s.branch, 65535)));
        }
        if (k > 0) {
            for (std::uint32_t j = 0; j < sides; ++j) {
                const std::uint32_t a = previous + j, c = first + j;
                b.triangle(a, a + 1, c, 0);
                b.triangle(a + 1, c + 1, c, 0);
            }
        }
        previous = first;
    }
}

void mesh_leaf(MeshBuilder& b, const Leaf& leaf, double scale, std::uint32_t segments, double bend,
               const dvec3& crown_center, double crown_radius, double normal_blend) {
    const dvec3 w = leaf.width_dir;
    dvec3 dir = leaf.dir;
    dvec3 p = leaf.base;
    const double length = leaf.length * scale;
    const double half = 0.5 * leaf.width * scale;
    const double step_bend = radians(bend) / segments;
    std::uint32_t previous = 0;
    for (std::uint32_t k = 0; k <= segments; ++k) {
        const double v = static_cast<double>(k) / segments;
        const dvec3 card = safe_normalize(math::cross(dir, w), dvec3(0.0, 1.0, 0.0));
        const dvec3 radial = safe_normalize(p - crown_center, card) *
                             std::min(1.0, math::length(p - crown_center) / std::max(crown_radius, 1e-6));
        const dvec3 n = safe_normalize(card * (1.0 - normal_blend) + radial * normal_blend, card);
        const std::uint32_t first = b.vertex_count();
        const auto branch = static_cast<std::uint16_t>(std::min<std::uint32_t>(leaf.branch, 65535));
        b.vertex(p - w * half, n, w, 1.0, dvec2(leaf.cell.x + 0.002, leaf.cell.y + 0.001 + 0.997 * v), branch);
        b.vertex(p + w * half, n, w, 1.0, dvec2(leaf.cell.x + 0.998, leaf.cell.y + 0.001 + 0.997 * v), branch);
        if (k > 0) {
            b.triangle(previous, previous + 1, first, 1);
            b.triangle(previous + 1, first + 1, first, 1);
        }
        previous = first;
        if (k < segments) {
            p += dir * (length / segments);
            dir = rotate(dir, w, step_bend);
        }
    }
}

}  // namespace

Result<nlohmann::json> resolve_plant(const nlohmann::json& params) {
    Params p(params, "", "veach:plant@1");
    p.number("height_m", 8.0, 0.02, 200.0);
    p.choice("crown", "tapered", crown_shapes);
    Params trunk = p.object("trunk");
    read_stem(trunk, true,
              StemSpec{.radius = 0.03, .taper = 0.85, .flare = 0.4, .curve_v = 12.0, .sides = 10, .segments = 12});
    p.adopt("trunk", trunk);
    std::vector<Params> levels = p.objects("levels", 2, 3);
    const std::array<StemSpec, 3> level_defaults{StemSpec{.length = 0.45,
                                                          .length_v = 0.2,
                                                          .radius = 0.55,
                                                          .taper = 0.9,
                                                          .curve = -20.0,
                                                          .curve_v = 25.0,
                                                          .gravity = 0.0,
                                                          .count = 18,
                                                          .start = 0.35,
                                                          .angle = 55.0,
                                                          .angle_v = 12.0,
                                                          .rotate = 137.5,
                                                          .sides = 7,
                                                          .segments = 8},
                                                 StemSpec{.length = 0.45,
                                                          .length_v = 0.25,
                                                          .radius = 0.6,
                                                          .taper = 0.95,
                                                          .curve = 10.0,
                                                          .curve_v = 30.0,
                                                          .count = 9,
                                                          .start = 0.15,
                                                          .angle = 45.0,
                                                          .angle_v = 15.0,
                                                          .rotate = 140.0,
                                                          .sides = 4,
                                                          .segments = 4},
                                                 StemSpec{.length = 0.5,
                                                          .length_v = 0.25,
                                                          .radius = 0.6,
                                                          .taper = 1.0,
                                                          .curve = 0.0,
                                                          .curve_v = 20.0,
                                                          .count = 6,
                                                          .start = 0.2,
                                                          .angle = 45.0,
                                                          .angle_v = 15.0,
                                                          .rotate = 140.0,
                                                          .sides = 3,
                                                          .segments = 2}};
    for (std::size_t i = 0; i < levels.size(); ++i) {
        read_stem(levels[i], false, level_defaults[i]);
    }
    p.adopt_array("levels", levels);
    Params leaves = p.object("leaves");
    leaves.integer("count", 10, 0, 400);
    const std::string shape = leaves.choice("shape", "broad", leaf_shapes);
    const LeafForm f = leaf_form(shape);
    leaves.number("size_m", 0.12, 0.002, 20.0);
    leaves.number("size_v", 0.25, 0.0, 0.9);
    leaves.number("aspect", shape == "needle" || shape == "spike" ? 0.25 : 0.7, 0.02, 4.0);
    leaves.number("angle", 55.0, 0.0, 180.0);
    leaves.number("bend", 15.0, -360.0, 360.0);
    leaves.integer("segments", 1, 1, 12);
    leaves.number("start", 0.25, 0.0, 1.0);
    leaves.integer("from_level", 9, 0, 9);
    leaves.number("roll", 25.0, 0.0, 180.0);
    leaves.number("normals", 0.55, 0.0, 1.0);
    leaves.choice("arrangement", "along", arrangements);
    leaves.number("width", f.width, 0.0, 1.0);
    leaves.number("widest", f.widest, 0.05, 0.95);
    leaves.number("tip", f.tip, 0.0, 1.0);
    leaves.number("lobes", f.lobes, 0.0, 63.0);
    leaves.number("lobe_depth", f.lobe_depth, 0.0, 1.0);
    leaves.number("slant", f.slant, 0.0, 1.0);
    leaves.number("serration", f.serration, 0.0, 1.0);
    leaves.number("vein", f.vein, 0.0, 1.0);
    leaves.number("hole", f.hole, 0.0, 0.95);
    leaves.number("notch", f.notch, 0.0, 1.0);
    leaves.color("color", {0.11, 0.24, 0.05});
    leaves.color("color_tip", {0.20, 0.30, 0.06});
    leaves.number("color_v", 0.25, 0.0, 1.0);
    leaves.number("glow", 0.0, 0.0, 100.0);
    leaves.number("roughness", 0.6, 0.0, 1.0);
    leaves.text("scan", "");
    leaves.pair("cells", {16.0, 4.0}, 1.0, 16.0);
    p.adopt("leaves", leaves);
    Params bark = p.object("bark");
    bark.color("color", {0.16, 0.12, 0.09});
    bark.number("ridges", 6.0, 0.0, 64.0);
    bark.number("depth", 0.6, 0.0, 1.0);
    bark.number("plates", 0.2, 0.0, 1.0);
    bark.number("lichen", 0.15, 0.0, 1.0);
    bark.color("lichen_color", {0.25, 0.3, 0.18});
    bark.number("tile_m", 0.6, 0.02, 20.0);
    bark.number("roughness", 0.85, 0.0, 1.0);
    bark.text("scan", "");
    p.adopt("bark", bark);
    // A fallen trunk: read only when given, so every model made without it keeps its resolved parameters.
    if (p.has("lying")) {
        p.flag("lying", false);
    }
    return p.finish();
}

Result<Model> generate_plant(const nlohmann::json& j, std::uint64_t seed) {
    Plant plant;
    plant.seed = hash(seed, hash_id("veach:plant"));
    plant.height = get(j, "height_m");
    plant.crown = j.at("crown").get<std::string>();
    const auto stem_spec = [](const nlohmann::json& s, bool trunk) {
        StemSpec out;
        if (trunk) {
            out.radius = get(s, "radius");
            out.flare = get(s, "flare");
        } else {
            out.count = get(s, "count");
            out.start = get(s, "start");
            out.length = get(s, "length");
            out.length_v = get(s, "length_v");
            out.radius = get(s, "radius");
            out.angle = get(s, "angle");
            out.angle_v = get(s, "angle_v");
            out.rotate = get(s, "rotate");
        }
        out.taper = get(s, "taper");
        out.bulge = get(s, "bulge");
        out.bulges = get(s, "bulges");
        out.curve = get(s, "curve");
        out.curve_v = get(s, "curve_v");
        out.twist = get(s, "twist");
        out.gravity = get(s, "gravity");
        out.sides = s.at("sides").get<std::uint32_t>();
        out.segments = s.at("segments").get<std::uint32_t>();
        return out;
    };
    plant.trunk = stem_spec(j.at("trunk"), true);
    for (const auto& level : j.at("levels")) {
        plant.levels.push_back(stem_spec(level, false));
    }
    const nlohmann::json& lj = j.at("leaves");
    plant.leaf_count = lj.at("count").get<std::uint32_t>();
    plant.leaf_size = get(lj, "size_m");
    plant.leaf_size_v = get(lj, "size_v");
    plant.leaf_aspect = get(lj, "aspect");
    plant.leaf_angle = get(lj, "angle");
    plant.leaf_bend = get(lj, "bend");
    plant.leaf_segments = lj.at("segments").get<std::uint32_t>();
    plant.leaf_start = get(lj, "start");
    plant.leaf_from_level = lj.at("from_level").get<std::uint32_t>();
    plant.leaf_roll = get(lj, "roll");
    plant.leaf_normals = get(lj, "normals");
    plant.arrangement = lj.at("arrangement").get<std::string>();
    plant.cells = {lj.at("cells")[0].get<double>(), lj.at("cells")[1].get<double>()};
    plant.cells = {std::floor(plant.cells[0]), std::floor(plant.cells[1])};
    const nlohmann::json& bj = j.at("bark");
    plant.bark_tile = get(bj, "tile_m");

    Grower grower(plant);
    grower.grow();
    if (grower.stems.size() > 60000) {
        return make_error(ErrorCode::nature_invalid_params,
                          std::format("veach:plant@1: {} stems is too many", grower.stems.size()),
                          "Lower levels[].count: a plant holds at most 60,000 stems.");
    }
    for (Stem& s : grower.stems) {
        const double circumference = 2.0 * pi * s.radii.front();
        s.bark_repeats = std::max(1.0, std::floor(circumference / plant.bark_tile + 0.5));
    }

    Model model;
    model.generator = "veach:plant@1";
    for (const Stem& s : grower.stems) {
        Branch b;
        b.parent =
            s.parent < 0 ? -1 : static_cast<std::int32_t>(grower.stems[static_cast<std::size_t>(s.parent)].branch);
        b.level = s.level;
        b.origin = {static_cast<float>(s.points.front().x), static_cast<float>(s.points.front().y),
                    static_cast<float>(s.points.front().z)};
        const dvec3 axis = safe_normalize(s.points.back() - s.points.front(), s.tangents.front());
        b.axis = {static_cast<float>(axis.x), static_cast<float>(axis.y), static_cast<float>(axis.z)};
        b.length = static_cast<float>(s.length);
        b.radius = static_cast<float>(s.radii.front());
        model.branches.push_back(b);
    }

    // The crown: where the leaves are (their normals lean away from its center, so a canopy shades like a volume).
    dvec3 center(0.0);
    for (const Leaf& l : grower.leaves) {
        center += l.base;
    }
    center = grower.leaves.empty() ? dvec3(0.0, plant.height * 0.6, 0.0)
                                   : center / static_cast<double>(grower.leaves.size());
    double crown_radius = 0.0;
    for (const Leaf& l : grower.leaves) {
        crown_radius = std::max(crown_radius, math::length(l.base - center));
    }

    const std::uint32_t deepest = static_cast<std::uint32_t>(plant.levels.size());
    const std::array<LodSettings, 4> lods{LodSettings{1.0, 1, 9, 1, 99, 0.35f}, LodSettings{0.5, 2, 9, 2, 3, 0.15f},
                                          LodSettings{0.34, 4, deepest >= 2 ? deepest - 1 : deepest, 5, 2, 0.06f},
                                          LodSettings{0.2, 8, std::min<std::uint32_t>(1, deepest), 14, 1, 0.02f}};
    for (const LodSettings& settings : lods) {
        MeshBuilder b;
        for (const Stem& s : grower.stems) {
            if (s.level > settings.max_level) {
                continue;
            }
            const StemSpec& spec = s.level == 0 ? plant.trunk : plant.levels[s.level - 1];
            const auto sides =
                std::max<std::uint32_t>(3, static_cast<std::uint32_t>(std::floor(spec.sides * settings.sides + 0.5)));
            mesh_stem(b, s, sides, settings.stride, plant.bark_tile);
        }
        // A plant of few large leaves (a palm's fronds, a fern's) keeps every one in every LOD, at its own size and
        // with enough segments for its curve (VCH-226): dropping most and scaling the rest up to keep the area turned
        // a palm's crown into a few giant blurred cards that popped against the near model. Many small leaves still
        // thin out, scaled to keep the area.
        const bool few_leaves = grower.leaves.size() <= few_leaves_count;
        const std::uint32_t keep = few_leaves ? 1u : settings.leaf_keep;
        const std::uint32_t segments =
            few_leaves ? std::max(settings.leaf_segments, few_leaves_segments) : settings.leaf_segments;
        const double scale = std::sqrt(static_cast<double>(keep));
        for (const Leaf& l : grower.leaves) {
            if (keep > 1 && hash(l.key, hash_id("lod")) % keep != 0) {
                continue;
            }
            mesh_leaf(b, l, scale, std::min(plant.leaf_segments, segments), plant.leaf_bend, center, crown_radius,
                      plant.leaf_normals);
        }
        Lod lod = b.take(true);
        lod.min_screen = settings.min_screen;
        model.lods.push_back(std::move(lod));
    }

    // Materials: slot 0 bark, slot 1 leaves (packed parameters, nature_materials.slang).
    const dvec3 bark_color = get_color(bj, "color");
    Material bark;
    bark.name = "bark";
    bark.kind = "NatureBark";
    bark.base_color = {static_cast<float>(bark_color.x), static_cast<float>(bark_color.y),
                       static_cast<float>(bark_color.z), 1.0f};
    bark.roughness = static_cast<float>(get(bj, "roughness"));
    bark.custom = {static_cast<float>(std::floor(get(bj, "ridges") + 0.5)),
                   pack3(get(bj, "depth"), get(bj, "lichen"), get(bj, "plates")),
                   pack_rgb(get_color(bj, "lichen_color")), 0.0f};
    bark.scan = bj.at("scan").get<std::string>();
    model.materials.push_back(bark);

    const dvec3 leaf_color = get_color(lj, "color");
    const double glow = get(lj, "glow");
    Material leaf;
    leaf.name = "leaves";
    leaf.kind = "NatureLeaf";
    leaf.base_color = {static_cast<float>(leaf_color.x), static_cast<float>(leaf_color.y),
                       static_cast<float>(leaf_color.z), 1.0f};
    leaf.roughness = static_cast<float>(get(lj, "roughness"));
    // Atlas cells (1 to 16 each) share the last word; the tip color rides in `metallic` (leaves never are).
    const double cells = ((plant.cells[0] - 1.0) * 16.0 + (plant.cells[1] - 1.0)) / 255.0;
    leaf.custom = {pack3(get(lj, "width"), get(lj, "widest"), get(lj, "tip")),
                   pack3(get(lj, "lobes") / 63.0, get(lj, "lobe_depth"), get(lj, "slant")),
                   pack3(get(lj, "serration"), get(lj, "vein"), get(lj, "hole")),
                   pack3(get(lj, "notch"), get(lj, "color_v"), cells)};
    leaf.metallic = pack_rgb(get_color(lj, "color_tip"));
    leaf.emissive = {static_cast<float>(leaf_color.x * glow), static_cast<float>(leaf_color.y * glow),
                     static_cast<float>(leaf_color.z * glow)};
    leaf.scan = lj.at("scan").get<std::string>();
    leaf.masked = true;
    leaf.double_sided = true;
    model.materials.push_back(leaf);
    // A fallen trunk (`lying`): the plant turned onto its side, the trunk along +X centered on the origin, resting on
    // the ground (y = 0) by its base's radius. Read only when given (see resolve_plant).
    if (j.contains("lying") && j.at("lying").get<bool>()) {
        const double lift = plant.trunk.radius * plant.height;
        const double half = 0.5 * plant.height;
        const auto turn = [](std::array<float, 3>& v) {
            v = {v[1], -v[0], v[2]};
        };
        for (Lod& lod : model.lods) {
            for (Vertex& v : lod.vertices) {
                v.position = {static_cast<float>(v.position[1] - half), static_cast<float>(lift - v.position[0]),
                              v.position[2]};
                turn(v.normal);
                v.tangent = {v.tangent[1], -v.tangent[0], v.tangent[2], v.tangent[3]};
            }
        }
        for (Branch& b : model.branches) {
            b.origin = {static_cast<float>(b.origin[1] - half), static_cast<float>(lift - b.origin[0]), b.origin[2]};
            turn(b.axis);
        }
    }
    finish_bounds(model);
    return model;
}

}  // namespace veach::nature::detail
