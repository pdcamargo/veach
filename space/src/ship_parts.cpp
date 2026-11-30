// veach: canonical
// The toolbox's ship part generators (veach/space/ships.hpp, ADR 0135): hulls (dart, brick), the canopy cockpit,
// swept wings and blade fins, nozzle engines and gear struts. Each emits lofted sections in its part space (+Z out
// of its socket, +Y the socket's up), the sockets its children fit, and physical quantities from its parameters.
// The style's shape language arrives as parameters (exponent, chamfer, top_scale, greebles...), so a part keeps its
// shape on any ship. Accents repeat across parts (wing tips, engine rings, fin tips, canopy frames) so a ship of
// independently generated parts reads as one design.

#include <veach/space/ships.hpp>

#include <veach/core/dmath.hpp>
#include <veach/core/hash.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace veach::space {

namespace {

using parts::dvec3;
using parts::Fit;
using parts::ParamSpec;
using parts::Part;
using parts::Profile;
using parts::Region;
using parts::Section;
using parts::Socket;
using parts::Station;

constexpr double pi = 3.14159265358979323846;

// ---- Parameter specs --------------------------------------------------------------------------------------------

ParamSpec num(std::string key, double lo, double hi, double fallback, std::string doc) {
    return ParamSpec{.key = std::move(key),
                     .kind = ParamSpec::Kind::number,
                     .lo = lo,
                     .hi = hi,
                     .fallback = fallback,
                     .options = {},
                     .doc = std::move(doc)};
}

ParamSpec whole(std::string key, double lo, double hi, double fallback, std::string doc) {
    return ParamSpec{.key = std::move(key),
                     .kind = ParamSpec::Kind::integer,
                     .lo = lo,
                     .hi = hi,
                     .fallback = static_cast<std::int64_t>(fallback),
                     .options = {},
                     .doc = std::move(doc)};
}

ParamSpec pick(std::string key, std::vector<std::string> options, std::string fallback, std::string doc) {
    return ParamSpec{.key = std::move(key),
                     .kind = ParamSpec::Kind::choice,
                     .lo = 0.0,
                     .hi = 0.0,
                     .fallback = std::move(fallback),
                     .options = std::move(options),
                     .doc = std::move(doc)};
}

ParamSpec flag(std::string key, bool fallback, std::string doc) {
    return ParamSpec{.key = std::move(key),
                     .kind = ParamSpec::Kind::flag,
                     .lo = 0.0,
                     .hi = 0.0,
                     .fallback = fallback,
                     .options = {},
                     .doc = std::move(doc)};
}

/// The shape-language parameters every part takes (a style writes them; they travel with the part).
void shape_params(std::vector<ParamSpec>& p, double exponent, double chamfer, double top_scale) {
    p.push_back(num("exponent", 0.8, 16.0, exponent, "profile superellipse exponent: 2 round, larger boxier"));
    p.push_back(num("chamfer", 0.0, 0.6, chamfer, "how much of each profile corner is cut"));
    p.push_back(num("top_scale", 0.3, 1.3, top_scale, "profile width at the top over the middle (a wedge below 1)"));
    p.push_back(num("greebles", 0.0, 1.0, 0.3, "density of vents, panels, lights and antennas"));
}

struct Read {
    const nlohmann::json& j;
    [[nodiscard]] double n(const char* k) const { return j.at(k).get<double>(); }
    [[nodiscard]] std::int64_t i(const char* k) const { return j.at(k).get<std::int64_t>(); }
    [[nodiscard]] std::string s(const char* k) const { return j.at(k).get<std::string>(); }
    [[nodiscard]] bool b(const char* k) const { return j.at(k).get<bool>(); }
    [[nodiscard]] std::uint32_t size() const { return static_cast<std::uint32_t>(i("size")); }
};

// ---- Geometry helpers -------------------------------------------------------------------------------------------

struct Shape {
    double exponent = 2.0;
    double chamfer = 0.0;
    double top_scale = 1.0;
};

Shape shape_of(const Read& r) {
    return {r.n("exponent"), r.n("chamfer"), r.n("top_scale")};
}

Profile prof(double hw, double hh, const Shape& s, double oy = 0.0, double ox = 0.0) {
    return Profile{.half_width = hw,
                   .half_height = hh,
                   .exponent = s.exponent,
                   .chamfer = s.chamfer,
                   .top_scale = s.top_scale,
                   .bottom_scale = 1.0,
                   .offset_x = ox,
                   .offset_y = oy};
}

Station at_z(double z, const Profile& p, bool crease = false) {
    return Station{.origin = dvec3(0.0, 0.0, z),
                   .right = dvec3(1.0, 0.0, 0.0),
                   .up = dvec3(0.0, 1.0, 0.0),
                   .profile = p,
                   .crease = crease};
}

Station at(const dvec3& origin, const Profile& p, bool crease = false, dvec3 right = dvec3(1.0, 0.0, 0.0),
           dvec3 up = dvec3(0.0, 1.0, 0.0)) {
    return Station{.origin = origin, .right = right, .up = up, .profile = p, .crease = crease};
}

Section section(std::string name, std::vector<Station> stations, Region region, double density,
                Region cap = Region::hull) {
    Section s;
    s.name = std::move(name);
    s.stations = std::move(stations);
    s.region = region;
    s.cap_region = cap == Region::hull ? region : cap;
    s.density = density;
    return s;
}

/// A small box along +Z of `length` at `center` (a vent, a panel, a light, a pod).
Section box(std::string name, const dvec3& center, double hw, double hh, double length, Region region,
            const Shape& shape, std::uint32_t max_lod = 1) {
    Section s = section(std::move(name),
                        {at(center - dvec3(0.0, 0.0, 0.5 * length), prof(hw, hh, shape), true),
                         at(center + dvec3(0.0, 0.0, 0.5 * length), prof(hw, hh, shape), true)},
                        region, 0.0);
    s.max_lod = max_lod;
    s.collide = false;
    return s;
}

/// A ring (lathe) about +Z from z0 to z1 at radius r centered at (x, y).
Section ring(std::string name, double x, double y, double z0, double z1, double r, Region region, const Shape& shape,
             Region cap = Region::hull) {
    return section(std::move(name),
                   {at(dvec3(x, y, z0), prof(r, r, shape), true), at(dvec3(x, y, z1), prof(r, r, shape), true)}, region,
                   0.0, cap);
}

/// Counter-based draws for one purpose.
struct Draws {
    std::uint64_t seed;
    std::uint64_t domain;
    std::uint64_t n = 0;
    double unit() { return unit_double(hash(seed, domain, n++)); }
    double range(double lo, double hi) { return lo + (hi - lo) * unit(); }
};

Socket socket(std::string name, std::string kind, std::uint32_t size, const dvec3& origin, const dvec3& out,
              const dvec3& up, parts::Envelope envelope, bool required = false, std::string mirror = "") {
    Socket s;
    s.name = std::move(name);
    s.kind = std::move(kind);
    s.size = size;
    s.origin = origin;
    s.out = out;
    s.up = up;
    s.envelope = envelope;
    s.required = required;
    s.mirror = std::move(mirror);
    return s;
}

/// Adds a socket and its twin reflected across x = 0 (the left one named first).
void pair(Part& part, Socket left, std::string right_name) {
    Socket right = parts::mirror_socket(left, std::move(right_name));
    left.mirror = right.name;
    part.sockets.push_back(std::move(left));
    part.sockets.push_back(std::move(right));
}

void finish_physics(Part& part) {
    const parts::Physical sections = parts::section_physics(part.sections);
    part.physical.mass_kg = sections.mass_kg;
    part.physical.center_of_mass = sections.center_of_mass;
    part.physical.inertia = sections.inertia;
    part.physical.volume_m3 = sections.volume_m3;
}

double lerp(double a, double b, double t) {
    return a + (b - a) * t;
}

// ---- Hulls ------------------------------------------------------------------------------------------------------

/// A hull's body as stations; the helpers read its width, height and center line anywhere along it.
struct Body {
    std::vector<Station> stations;
    [[nodiscard]] std::size_t segment(double z) const {
        std::size_t i = 0;
        while (i + 2 < stations.size() && stations[i + 1].origin.z < z) {
            ++i;
        }
        return i;
    }
    [[nodiscard]] double t(double z, std::size_t i) const {
        const double z0 = stations[i].origin.z;
        const double z1 = stations[i + 1].origin.z;
        return std::clamp((z - z0) / std::max(z1 - z0, 1e-9), 0.0, 1.0);
    }
    [[nodiscard]] double hw(double z) const {
        const std::size_t i = segment(z);
        return lerp(stations[i].profile.half_width, stations[i + 1].profile.half_width, t(z, i));
    }
    [[nodiscard]] double hh(double z) const {
        const std::size_t i = segment(z);
        return lerp(stations[i].profile.half_height, stations[i + 1].profile.half_height, t(z, i));
    }
    [[nodiscard]] double oy(double z) const {
        const std::size_t i = segment(z);
        return lerp(stations[i].profile.offset_y, stations[i + 1].profile.offset_y, t(z, i));
    }
    [[nodiscard]] double top(double z) const { return oy(z) + hh(z); }
    [[nodiscard]] double bottom(double z) const { return oy(z) - hh(z); }
};

/// Greebles on a hull's top and sides, mirrored: vents (dark), raised panels (trim), lights (emissive), an antenna.
void hull_greebles(Part& part, const Body& body, double z_from, double z_to, double density, const Shape& shape,
                   std::uint64_t seed, double scale) {
    Draws d{seed, hash_id("space:greebles")};
    const Shape boxy{8.0, 0.2, 1.0};
    const auto vents = static_cast<int>(std::floor(density * 5.0 + 0.5));
    for (int k = 0; k < vents; ++k) {
        const double z = d.range(z_from, z_to);
        const double x = d.range(0.15, 0.45) * body.hw(z) * shape.top_scale;
        const double w = d.range(0.12, 0.22) * scale;
        const double l = d.range(0.35, 0.8) * scale;
        const double y =
            body.top(z) - 0.25 * body.hh(z) * (x / std::max(body.hw(z), 1e-6)) * (x / std::max(body.hw(z), 1e-6));
        for (const double sx : {-1.0, 1.0}) {
            part.sections.push_back(
                box(std::format("vent.{}", k), dvec3(sx * x, y, z), w, 0.05 * scale, l, Region::dark, boxy));
        }
    }
    const auto panels = static_cast<int>(std::floor(density * 4.0 + 0.5));
    for (int k = 0; k < panels; ++k) {
        const double z = d.range(z_from, z_to);
        const double l = d.range(0.6, 1.6) * scale;
        const double h = d.range(0.12, 0.3) * body.hh(z);
        for (const double sx : {-1.0, 1.0}) {
            Section s = box(std::format("panel.{}", k), dvec3(sx * body.hw(z), body.oy(z) + 0.15 * body.hh(z), z),
                            0.04 * scale, h, l, Region::trim, boxy);
            part.sections.push_back(std::move(s));
        }
    }
    // Navigation lights at the widest point and the tail: red left, green right are paint's; here, emissive.
    const double zl = lerp(z_from, z_to, 0.7);
    for (const double sx : {-1.0, 1.0}) {
        part.sections.push_back(box("light", dvec3(sx * body.hw(zl) * 1.0, body.oy(zl), zl), 0.05 * scale, 0.05 * scale,
                                    0.18 * scale, Region::emissive, Shape{2.0, 0.0, 1.0}, 2));
    }
    if (density > 0.15) {
        const double z = lerp(z_from, z_to, d.range(0.2, 0.6));
        const double h = d.range(0.4, 1.0) * scale;
        Section mast =
            section("antenna",
                    {at(dvec3(0.0, body.top(z) - 0.05, z), prof(0.025 * scale, 0.025 * scale, Shape{2, 0, 1}), true,
                        dvec3(1.0, 0.0, 0.0), dvec3(0.0, 0.0, 1.0)),
                     at(dvec3(0.0, body.top(z) + h, z), prof(0.012 * scale, 0.012 * scale, Shape{2, 0, 1}), true,
                        dvec3(1.0, 0.0, 0.0), dvec3(0.0, 0.0, 1.0))},
                    Region::dark, 0.0);
        mast.max_lod = 1;
        mast.collide = false;
        part.sections.push_back(std::move(mast));
    }
}

/// An air intake: a short box along +Z from `front`, its mouth (the front cap) dark, framed in trim.
Section intake(std::string name, const dvec3& front, double hw, double hh, double length, const Shape& shape) {
    Section s = section(std::move(name),
                        {at(front, prof(hw, hh, shape), true),
                         at(front + dvec3(0.0, 0.0, 0.3 * length), prof(hw * 1.04, hh * 1.04, shape), true),
                         at(front + dvec3(0.0, 0.0, length), prof(hw * 0.75, hh * 0.6, shape), true)},
                        Region::trim, 0.0, Region::dark);
    s.collide = false;
    s.max_lod = 2;
    return s;
}

/// A thin blade under (`down`) or over a body between za and zb, deepest toward zb: a keel or a dorsal fin.
Section blade(std::string name, const Body& body, double za, double zb, double depth, double thickness, bool down) {
    std::vector<Station> st;
    const Shape knife{2.4, 0.0, 1.0};
    for (int k = 0; k <= 3; ++k) {
        const double z = lerp(za, zb, k / 3.0);
        const double f = k == 0 ? 0.15 : k == 1 ? 0.6 : k == 2 ? 1.0 : 0.8;
        const double h = 0.5 * depth * f + 0.02;
        const double y = down ? body.bottom(z) + 0.15 * body.hh(z) - h : body.top(z) - 0.15 * body.hh(z) + h;
        st.push_back(at_z(z, prof(thickness, h, knife, y), k == 3));
    }
    Section s = section(std::move(name), st, Region::trim, 0.0);
    s.collide = false;
    return s;
}

std::vector<ParamSpec> dart_params() {
    std::vector<ParamSpec> p{
        whole("size", 1, 8, 5, "the hull's size class"),
        num("length_m", 4.0, 60.0, 12.0, "nose to tail"),
        num("width_m", 1.0, 16.0, 3.4, "widest"),
        num("height_m", 0.6, 10.0, 1.9, "tallest"),
        num("nose", 0.15, 0.7, 0.38, "the nose's share of the length"),
        num("tail", 0.35, 1.1, 0.72, "the tail's width over the widest"),
        num("droop", -0.3, 0.4, 0.12, "how far the nose tip sits below the center line, of the height"),
        whole("engines", 1, 3, 1, "main engines: one on the center line, a mirrored pair, or both"),
        flag("nacelles", false, "the engine pair on outboard nacelles, high on pylons"),
        pick("nose_shape", {"point", "chisel", "blunt"}, "point", "a needle point, a flat wide chisel, or round"),
        flag("intakes", false, "dorsal air intakes behind the cockpit"),
        num("keel", 0.0, 1.0, 0.0, "a ventral blade under the tail"),
        num("deck", 0.0, 1.0, 0.0, "a raised deck along the back (replaces the spine when set)"),
        num("engine_radius_m", 0.15, 4.0, 0.5, "the engine sockets' collar radius"),
        whole("engine_size", 1, 8, 3, "engine socket size class"),
        num("wing_z", 0.25, 0.85, 0.58, "wing roots along the length (0 nose, 1 tail)"),
        num("wing_y", -0.8, 0.6, -0.2, "wing roots above the center line, of the half height"),
        whole("wing_size", 1, 8, 3, "wing socket size class"),
        num("cockpit_z", 0.04, 0.5, 0.14, "the cockpit's front along the length"),
        num("cockpit_m", 0.8, 12.0, 3.2, "the cockpit's expected length (its socket sits at its back)"),
        whole("cockpit_size", 1, 8, 2, "cockpit socket size class"),
        pick("fins", {"none", "tail", "twin"}, "tail", "tail fin sockets"),
        whole("fin_size", 1, 8, 2, "fin socket size class"),
        whole("thruster_size", 1, 8, 1, "maneuvering thruster socket size class"),
        num("spine", 0.0, 1.0, 0.4, "a dorsal ridge's height"),
        flag("chines", true, "sharp strakes along the nose's sides"),
    };
    shape_params(p, 2.6, 0.0, 0.7);
    return p;
}

Result<Part> generate_dart(const nlohmann::json& j, std::uint64_t seed) {
    const Read r{j};
    const Shape shape = shape_of(r);
    const double L = r.n("length_m"), W = r.n("width_m"), H = r.n("height_m");
    const double hw = 0.5 * W, hh = 0.5 * H, N = r.n("nose") * L, tail = r.n("tail"), droop = r.n("droop") * H;
    const double z0 = -0.5 * L, z1 = 0.5 * L;
    // The nose: a needle, a flat chisel (wide and thin, a shovel), or a round blunt bow.
    const std::string nose = r.s("nose_shape");
    const std::array<double, 4> nw = nose == "chisel"  ? std::array<double, 4>{0.24, 0.52, 0.78, 0.93}
                                     : nose == "blunt" ? std::array<double, 4>{0.28, 0.62, 0.86, 0.96}
                                                       : std::array<double, 4>{0.05, 0.34, 0.66, 0.88};
    const std::array<double, 4> nh = nose == "chisel"  ? std::array<double, 4>{0.05, 0.2, 0.46, 0.78}
                                     : nose == "blunt" ? std::array<double, 4>{0.26, 0.6, 0.84, 0.95}
                                                       : std::array<double, 4>{0.05, 0.40, 0.68, 0.88};
    const Shape nose_shape =
        nose == "chisel" ? Shape{shape.exponent, shape.chamfer, std::max(shape.top_scale - 0.2, 0.3)} : shape;
    Body body;
    body.stations = {
        at_z(z0, prof(hw * nw[0], hh * nh[0], nose_shape, -droop), nose == "chisel"),
        at_z(z0 + 0.22 * N, prof(hw * nw[1], hh * nh[1], nose_shape, -droop * 0.75)),
        at_z(z0 + 0.5 * N, prof(hw * nw[2], hh * nh[2], shape, -droop * 0.4)),
        at_z(z0 + 0.78 * N, prof(hw * nw[3], hh * nh[3], shape, -droop * 0.12)),
        at_z(z0 + N, prof(hw * 0.97, hh * 0.97, shape, 0.0)),
        at_z(lerp(z0 + N, z1, 0.5), prof(hw, hh, shape, 0.0)),
        at_z(z1 - 0.12 * L, prof(hw * tail, hh * 0.9, shape, 0.03 * H)),
        at_z(z1, prof(hw * tail * 0.9, hh * 0.8, shape, 0.05 * H), true),
    };
    Part part;
    part.sections.push_back(section("body", body.stations, Region::hull, 140.0));
    const double scale = std::clamp(L / 12.0, 0.6, 2.5);
    // Chines: thin sharp blades along the nose's sides (trim), the sleek styles' signature line.
    if (r.b("chines")) {
        const Shape blade{1.3, 0.0, 1.0};
        std::vector<Station> left, right;
        const double zc0 = z0 + 0.18 * N, zc1 = lerp(z0 + N, z1, 0.25);
        for (int k = 0; k <= 4; ++k) {
            const double z = lerp(zc0, zc1, k / 4.0);
            const double reach = (0.08 + 0.14 * dmath::sin(pi * k / 8.0)) * hw;
            const double y = body.oy(z) - 0.12 * body.hh(z);
            const double x = body.hw(z) * 0.92;
            left.push_back(at(dvec3(-x, y, z), prof(reach, 0.035 * hh + 0.01, blade)));
            right.push_back(at(dvec3(x, y, z), prof(reach, 0.035 * hh + 0.01, blade)));
        }
        Section a = section("chine.l", left, Region::trim, 0.0);
        Section b = section("chine.r", right, Region::trim, 0.0);
        a.collide = b.collide = false;
        part.sections.push_back(std::move(a));
        part.sections.push_back(std::move(b));
    }
    // The cockpit sits on the nose; the spine runs from behind it to the tail.
    const double zc_front = z0 + r.n("cockpit_z") * L;
    const double zc_back = std::min(zc_front + r.n("cockpit_m"), z1 - 0.2 * L);
    const double deck = r.n("deck");
    if (deck > 0.05) {
        // A stepped deck: a narrower, boxier block along the back from behind the cockpit, a hard step at its front.
        const Shape boxy{std::max(shape.exponent * 1.5, 3.0), std::max(shape.chamfer, 0.1), 0.85};
        const double dh = deck * 0.3 * H;
        const double za = zc_back - 0.04 * L, zb = z1 - 0.06 * L;
        std::vector<Station> st;
        for (int k = 0; k <= 3; ++k) {
            const double z = lerp(za, zb, k / 3.0);
            const double f = k == 0 ? 0.55 : k == 3 ? 0.7 : 1.0;
            st.push_back(at_z(z,
                              prof(0.5 * body.hw(z), 0.5 * dh * f + 0.12 * body.hh(z), boxy,
                                   body.top(z) + 0.5 * dh * f - 0.12 * body.hh(z)),
                              k == 0 || k == 3));
        }
        part.sections.push_back(section("deck", st, Region::hull, 120.0));
    } else if (r.n("spine") > 0.0) {
        const double sh = r.n("spine") * 0.22 * H;
        const Shape ridge{shape.exponent, shape.chamfer, std::min(shape.top_scale, 0.7)};
        const double za = zc_back - 0.1 * L, zb = z1 - 0.04 * L;
        std::vector<Station> st;
        for (int k = 0; k <= 3; ++k) {
            const double z = lerp(za, zb, k / 3.0);
            const double f = k == 0 ? 0.25 : k == 3 ? 0.55 : 1.0;
            st.push_back(at_z(z, prof(0.16 * hw, sh * f + 0.02, ridge, body.top(z) - 0.15 * body.hh(z)), k == 3));
        }
        part.sections.push_back(section("spine", st, Region::trim, 120.0));
    }
    if (r.b("intakes")) {
        // Dorsal intakes on the shoulders behind the cockpit, mouths forward.
        const double z = zc_back - 0.02 * L;
        const double ih = 0.2 * body.hh(z) + 0.04;
        const Shape box{std::max(shape.exponent, 3.0), std::max(shape.chamfer, 0.15), 0.9};
        for (const double sx : {-1.0, 1.0}) {
            part.sections.push_back(intake("intake",
                                           dvec3(sx * 0.5 * body.hw(z), body.top(z) - 0.25 * body.hh(z) + ih, z),
                                           0.2 * body.hw(z) + 0.04, ih, 0.2 * L, box));
        }
    }
    if (r.n("keel") > 0.0) {
        part.sections.push_back(
            blade("keel", body, z1 - 0.34 * L, z1 - 0.05 * L, r.n("keel") * 0.55 * H, 0.03 * hw + 0.015, true));
    }
    // Sockets.
    const double ze = z1 - 0.02;
    const double er = r.n("engine_radius_m");
    const auto engine_env = parts::Envelope{dvec3(-er * 1.6, -er * 1.6, -0.45 * L), dvec3(er * 1.6, er * 1.6, 0.6 * L)};
    const Shape collar{std::max(shape.exponent, 2.0), shape.chamfer, 1.0};
    const auto engines = r.i("engines");
    const bool nacelles = r.b("nacelles") && engines >= 2;
    // Outboard nacelles: high on pylons from the upper flanks, the engine pair at their ends.
    const double xn = hw * 1.02 + er * 1.35;
    const double yn = body.oy(ze) + 0.55 * hh;
    if (nacelles) {
        const double rn = er * 1.3;
        const double zn0 = z1 - 0.42 * L;
        const Shape pod{std::max(shape.exponent, 2.0), shape.chamfer, 1.0};
        const Shape plate{std::max(shape.exponent * 1.4, 3.0), std::max(shape.chamfer, 0.1), 1.0};
        for (const double sx : {-1.0, 1.0}) {
            part.sections.push_back(section("nacelle",
                                            {at(dvec3(sx * xn, yn, zn0), prof(rn * 0.35, rn * 0.35, pod)),
                                             at(dvec3(sx * xn, yn, zn0 + 0.1 * L), prof(rn * 0.92, rn * 0.92, pod)),
                                             at(dvec3(sx * xn, yn, z1 - 0.06 * L), prof(rn, rn, pod), true),
                                             at(dvec3(sx * xn, yn, ze), prof(rn * 0.96, rn * 0.96, pod), true)},
                                            Region::hull, 120.0));
            const double x_in = body.hw(z1 - 0.2 * L) * 0.6;
            const double half = 0.5 * (xn - x_in);
            part.sections.push_back(section(
                "pylon",
                {at(dvec3(sx * (x_in + half), yn - 0.2 * rn, zn0 + 0.12 * L), prof(half, 0.18 * rn + 0.02, plate),
                    true),
                 at(dvec3(sx * (x_in + half), yn - 0.2 * rn, z1 - 0.1 * L), prof(half, 0.18 * rn + 0.02, plate), true)},
                Region::trim, 200.0));
        }
    }
    if (engines == 1 || engines == 3) {
        const double y = body.oy(ze);
        part.sockets.push_back(socket("engine.main", "engine", static_cast<std::uint32_t>(r.i("engine_size")),
                                      dvec3(0.0, y, ze), dvec3(0.0, 0.0, 1.0), dvec3(0.0, 1.0, 0.0), engine_env, true));
        part.sections.push_back(
            ring("collar.engine", 0.0, y, ze - 0.12, ze + 0.06, er * 1.22, Region::trim, collar, Region::dark));
    }
    if (engines >= 2) {
        const double x = nacelles       ? xn
                         : engines == 3 ? std::min(body.hw(ze) * 0.72, body.hw(ze) - er * 0.45)
                                        : std::min(body.hw(ze) * 0.62, body.hw(ze) - er * 0.6);
        const double y = nacelles ? yn : body.oy(ze) + (engines == 3 ? 0.12 * hh : 0.0);
        pair(part,
             socket("engine.l", "engine", static_cast<std::uint32_t>(r.i("engine_size")), dvec3(-x, y, ze),
                    dvec3(0.0, 0.0, 1.0), dvec3(0.0, 1.0, 0.0), engine_env, true),
             "engine.r");
        for (const double sx : {-1.0, 1.0}) {
            part.sections.push_back(
                ring("collar.engine", sx * x, y, ze - 0.12, ze + 0.06, er * 1.22, Region::trim, collar, Region::dark));
        }
    }
    {
        const double zs = zc_back;
        const double y = body.top(zs) - 0.18 * body.hh(zs);
        const double cm = r.n("cockpit_m");
        part.sockets.push_back(
            socket("cockpit", "cockpit", static_cast<std::uint32_t>(r.i("cockpit_size")), dvec3(0.0, y, zs),
                   dvec3(0.0, 0.0, -1.0), dvec3(0.0, 1.0, 0.0),
                   parts::Envelope{dvec3(-hw * 1.2, -hh * 1.5, -0.6), dvec3(hw * 1.2, hh * 2.0, cm + 0.8)}, true));
    }
    {
        const double zw = lerp(z0, z1, r.n("wing_z"));
        const double y = body.oy(zw) + r.n("wing_y") * body.hh(zw);
        const double x = body.hw(zw) * 0.82;
        pair(part,
             socket("wing.l", "wing", static_cast<std::uint32_t>(r.i("wing_size")), dvec3(-x, y, zw),
                    dvec3(-1.0, 0.0, 0.0), dvec3(0.0, 1.0, 0.0),
                    parts::Envelope{dvec3(-0.6 * L, -0.4 * L, -hw), dvec3(0.6 * L, 0.4 * L, 1.2 * L)}),
             "wing.r");
        // A fairing over the wing roots (the wings' collar).
        const Shape fair{shape.exponent, shape.chamfer, 1.0};
        for (const double sx : {-1.0, 1.0}) {
            Section s = section("collar.wing",
                                {at(dvec3(sx * x * 0.95, y, zw - 0.22 * L), prof(0.04 * hw, 0.05 * hh, fair)),
                                 at(dvec3(sx * x * 1.02, y, zw - 0.05 * L), prof(0.14 * hw, 0.16 * hh, fair)),
                                 at(dvec3(sx * x * 1.02, y, zw + 0.12 * L), prof(0.14 * hw, 0.16 * hh, fair)),
                                 at(dvec3(sx * x * 0.95, y, zw + 0.2 * L), prof(0.07 * hw, 0.1 * hh, fair), true)},
                                Region::hull, 0.0);
            s.collide = false;
            part.sections.push_back(std::move(s));
        }
    }
    {
        const std::string fins = r.s("fins");
        const auto size = static_cast<std::uint32_t>(r.i("fin_size"));
        const double zf = z1 - 0.2 * L;
        const auto env = parts::Envelope{dvec3(-0.5 * L, -0.5, -0.3), dvec3(0.5 * L, 0.5, 0.6 * L)};
        if (fins == "tail") {
            part.sockets.push_back(socket("fin", "fin", size, dvec3(0.0, body.top(zf) - 0.05 * H, zf),
                                          dvec3(0.0, 1.0, 0.0), dvec3(1.0, 0.0, 0.0), env));
        } else if (fins == "twin") {
            const double cant = 0.35;
            const double x = body.hw(zf) * 0.55;
            const dvec3 out = math::normalize(dvec3(-dmath::sin(cant), dmath::cos(cant), 0.0));
            const dvec3 up(dmath::cos(cant), dmath::sin(cant), 0.0);
            pair(part, socket("fin.l", "fin", size, dvec3(-x, body.top(zf) - 0.12 * H, zf), out, up, env), "fin.r");
        }
    }
    {
        const auto env = parts::Envelope{dvec3(-0.5, -0.5, -0.2), dvec3(0.5, 0.5, 2.0 * H + 1.0)};
        const double zf = z0 + 0.95 * N;
        part.sockets.push_back(socket("gear.front", "gear", 1, dvec3(0.0, body.bottom(zf) + 0.05, zf),
                                      dvec3(0.0, -1.0, 0.0), dvec3(0.0, 0.0, -1.0), env));
        const double zr = lerp(z0, z1, 0.72);
        pair(part,
             socket("gear.l", "gear", 1, dvec3(-body.hw(zr) * 0.45, body.bottom(zr) + 0.08, zr), dvec3(0.0, -1.0, 0.0),
                    dvec3(0.0, 0.0, -1.0), env),
             "gear.r");
    }
    {
        // Maneuvering thruster pods: a pair low on the nose's flanks, a pair high on the tail's.
        const auto size = static_cast<std::uint32_t>(r.i("thruster_size"));
        const auto env = parts::Envelope{dvec3(-0.25 * L, -hh, -0.3), dvec3(0.25 * L, hh, 0.4 * W)};
        const double zf = z0 + 0.72 * N, zr = lerp(z0, z1, 0.84);
        pair(part,
             socket("thruster.fl", "thruster", size, dvec3(-body.hw(zf) * 0.88, body.oy(zf) - 0.4 * body.hh(zf), zf),
                    dvec3(-1.0, 0.0, 0.0), dvec3(0.0, 1.0, 0.0), env),
             "thruster.fr");
        const dvec3 aft = nacelles ? dvec3(-(xn + er * 1.2), yn, z1 - 0.2 * L)
                                   : dvec3(-body.hw(zr) * 0.9, body.oy(zr) + 0.2 * body.hh(zr), zr);
        pair(part, socket("thruster.bl", "thruster", size, aft, dvec3(-1.0, 0.0, 0.0), dvec3(0.0, 1.0, 0.0), env),
             "thruster.br");
    }
    hull_greebles(part, body, zc_back + 0.3, z1 - 0.15 * L, r.n("greebles") * (deck > 0.05 ? 0.5 : 1.0), shape, seed,
                  scale);
    finish_physics(part);
    part.physical.frontal_area_m2 = parts::profile_area(body.stations[5].profile);
    return part;
}

std::vector<ParamSpec> brick_params() {
    std::vector<ParamSpec> p{
        whole("size", 1, 8, 6, "the hull's size class"),
        num("length_m", 6.0, 80.0, 20.0, "nose to tail"),
        num("width_m", 2.0, 24.0, 5.5, "widest"),
        num("height_m", 1.5, 20.0, 4.4, "tallest"),
        num("cab", 0.12, 0.5, 0.26, "the cab's share of the length"),
        num("slope", 0.0, 1.0, 0.55, "how much the cab's nose slopes back"),
        whole("pods", 0, 4, 2, "cargo pods along each side"),
        whole("ribs", 0, 8, 3, "reinforcing hoops around the bay"),
        whole("engines", 2, 4, 2, "main engines: a pair, a pair under a center one, or two stacked pairs"),
        num("cab_scale", 0.8, 1.25, 1.0, "the cab's size over the bay's (above 1 a raised hammerhead cab)"),
        num("bridge", 0.0, 1.0, 0.0, "a raised bridge block behind the cab"),
        whole("radiators", 0, 4, 0, "radiator fin pairs along the top of the bay"),
        num("engine_radius_m", 0.2, 5.0, 0.8, "the engine sockets' collar radius"),
        whole("engine_size", 1, 8, 4, "engine socket size class"),
        whole("wing_size", 1, 8, 2, "stub wing socket size class"),
        num("cockpit_m", 0.8, 14.0, 3.0, "the cockpit's expected length"),
        whole("cockpit_size", 1, 8, 3, "cockpit socket size class"),
        pick("fins", {"none", "tail", "twin"}, "twin", "tail fin sockets"),
        whole("fin_size", 1, 8, 2, "fin socket size class"),
        whole("thruster_size", 1, 8, 2, "maneuvering thruster socket size class"),
    };
    shape_params(p, 6.0, 0.25, 0.92);
    return p;
}

Result<Part> generate_brick(const nlohmann::json& j, std::uint64_t seed) {
    const Read r{j};
    const Shape style = shape_of(r);
    // Haulers are boxier than the style's fighters, in the same language.
    const Shape shape{std::clamp(style.exponent * 1.6, 3.0, 14.0), std::max(style.chamfer, 0.06),
                      std::max(style.top_scale, 0.72)};
    const double L = r.n("length_m"), W = r.n("width_m"), H = r.n("height_m");
    const double hw = 0.5 * W, hh = 0.5 * H, cab = r.n("cab") * L, slope = r.n("slope");
    const double z0 = -0.5 * L, z1 = 0.5 * L;
    const double zb = z0 + cab;
    // The cab: scaled over the bay with its floor kept level, so a larger cab rises above it in a step.
    const double cs = r.n("cab_scale");
    const double cw = hw * cs, ch = hh * cs, lift = hh * (cs - 1.0);
    Body body;
    body.stations = {
        at_z(z0, prof(cw * 0.82, ch * lerp(0.6, 0.3, slope), shape, lift - ch * lerp(0.35, 0.62, slope)), true),
        at_z(z0 + 0.3 * cab, prof(cw * 0.93, ch * lerp(0.8, 0.62, slope), shape, lift - ch * lerp(0.18, 0.36, slope))),
        at_z(z0 + 0.7 * cab, prof(cw * 0.99, ch * 0.92, shape, lift - ch * 0.06)),
        at_z(zb - 0.02 * L, prof(cw, ch, shape, lift), true),
        at_z(zb, prof(hw, hh, shape, 0.0), true),
        at_z(lerp(zb, z1, 0.5), prof(hw, hh, shape, 0.0)),
        at_z(z1 - 0.05 * L, prof(hw, hh, shape, 0.0)),
        at_z(z1, prof(hw * 0.9, hh * 0.88, shape, 0.0), true),
    };
    Part part;
    part.sections.push_back(section("body", body.stations, Region::hull, 160.0));
    const double scale = std::clamp(L / 18.0, 0.7, 3.0);
    // Hoops around the bay.
    const auto ribs = r.i("ribs");
    for (std::int64_t k = 0; k < ribs; ++k) {
        const double z = lerp(zb + 0.4, z1 - 0.06 * L, (static_cast<double>(k) + 0.5) / static_cast<double>(ribs));
        const double t = 0.18 * scale;
        part.sections.push_back(section(std::format("rib.{}", k),
                                        {at_z(z - t, prof(hw * 1.035, hh * 1.035, shape), true),
                                         at_z(z + t, prof(hw * 1.035, hh * 1.035, shape), true)},
                                        Region::trim, 0.0));
        part.sections.back().collide = false;
    }
    // Cargo pods along the sides, with an accent band at each pod's front.
    const auto pods = r.i("pods");
    double hold = 0.6 * (z1 - zb) * W * H;
    if (pods > 0) {
        const double pw = 0.26 * hw, ph = 0.62 * hh;
        const double span = (z1 - 0.08 * L) - (zb + 0.3);
        const double gap = 0.25 * scale;
        const double pl = (span - gap * static_cast<double>(pods - 1)) / static_cast<double>(pods);
        const Shape pod{std::min(shape.exponent * 1.3, 16.0), std::max(shape.chamfer, 0.12), 1.0};
        for (std::int64_t k = 0; k < pods; ++k) {
            const double za = zb + 0.3 + static_cast<double>(k) * (pl + gap);
            for (const double sx : {-1.0, 1.0}) {
                const double x = sx * (hw + pw * 0.7);
                part.sections.push_back(section(std::format("pod.{}", k),
                                                {at(dvec3(x, -hh * 0.18, za), prof(pw, ph, pod), true),
                                                 at(dvec3(x, -hh * 0.18, za + 0.12 * pl), prof(pw, ph, pod), true)},
                                                Region::accent, 60.0));
                part.sections.back().cap_end = false;
                part.sections.push_back(section(std::format("pod.{}", k),
                                                {at(dvec3(x, -hh * 0.18, za + 0.12 * pl), prof(pw, ph, pod), true),
                                                 at(dvec3(x, -hh * 0.18, za + pl), prof(pw, ph, pod), true)},
                                                Region::trim, 60.0));
                part.sections.back().cap_start = false;
                hold += 4.0 * pw * ph * pl * 0.8;
            }
        }
    }
    // A raised bridge behind the cab: a block with a raked front, windows along its face (dark band).
    if (r.n("bridge") > 0.05) {
        const double bh = r.n("bridge") * 0.32 * H;
        const double za = zb - 0.01 * L, zb2 = zb + 0.2 * L;
        const double base = body.top(zb + 0.05 * L) - 0.1 * hh;
        const Shape block{shape.exponent, shape.chamfer, std::min(shape.top_scale, 0.85)};
        part.sections.push_back(section("bridge",
                                        {at_z(za, prof(0.5 * hw, 0.3 * bh, block, base + 0.3 * bh), true),
                                         at_z(za + 0.05 * L, prof(0.56 * hw, 0.5 * bh, block, base + 0.5 * bh), true),
                                         at_z(zb2, prof(0.56 * hw, 0.5 * bh, block, base + 0.5 * bh), true)},
                                        Region::hull, 120.0));
        Section band = section("bridge.windows",
                               {at_z(za + 0.045 * L, prof(0.565 * hw, 0.12 * bh, block, base + 0.7 * bh), true),
                                at_z(za + 0.1 * L, prof(0.565 * hw, 0.12 * bh, block, base + 0.7 * bh), true)},
                               Region::glass, 0.0);
        band.collide = false;
        band.max_lod = 2;
        part.sections.push_back(std::move(band));
    }
    {
        const auto fins = r.i("radiators");
        const Shape plate{8.0, 0.1, 1.0};
        for (std::int64_t k = 0; k < fins; ++k) {
            const double z = lerp(zb + 0.25 * L, z1 - 0.22 * L,
                                  fins == 1 ? 0.5 : static_cast<double>(k) / static_cast<double>(fins - 1));
            // A bank of thin fins (a heat sink) each side of the spine.
            const double fh = 0.2 * hh;
            for (const double sx : {-1.0, 1.0}) {
                for (const double dx : {0.0, 0.07, 0.14}) {
                    part.sections.push_back(box("radiator",
                                                dvec3(sx * (0.22 + dx) * hw, body.top(z) + 0.5 * fh - 0.05, z),
                                                0.008 * hw + 0.01, 0.5 * fh, 0.13 * L, Region::trim, plate, 2));
                }
            }
        }
    }
    // Sockets.
    const double ze = z1 - 0.02;
    const double er = r.n("engine_radius_m");
    const auto engine_env = parts::Envelope{dvec3(-er * 1.6, -er * 1.6, -0.3 * L), dvec3(er * 1.6, er * 1.6, 0.5 * L)};
    const Shape collar{std::max(style.exponent, 2.0), style.chamfer, 1.0};
    const auto engines = r.i("engines");
    const double ex = std::min(hw * 0.52, hw * 0.9 - er);
    const double ey = engines == 4 ? hh * 0.42 : engines == 3 ? -hh * 0.3 : 0.0;
    pair(part,
         socket("engine.l", "engine", static_cast<std::uint32_t>(r.i("engine_size")), dvec3(-ex, ey, ze),
                dvec3(0.0, 0.0, 1.0), dvec3(0.0, 1.0, 0.0), engine_env, true),
         "engine.r");
    std::vector<dvec3> rings{dvec3(-ex, ey, ze), dvec3(ex, ey, ze)};
    if (engines == 4) {
        pair(part,
             socket("engine.l2", "engine", static_cast<std::uint32_t>(r.i("engine_size")), dvec3(-ex, -ey, ze),
                    dvec3(0.0, 0.0, 1.0), dvec3(0.0, 1.0, 0.0), engine_env, true),
             "engine.r2");
        rings.push_back(dvec3(-ex, -ey, ze));
        rings.push_back(dvec3(ex, -ey, ze));
    } else if (engines == 3) {
        part.sockets.push_back(socket("engine.main", "engine", static_cast<std::uint32_t>(r.i("engine_size")),
                                      dvec3(0.0, hh * 0.38, ze), dvec3(0.0, 0.0, 1.0), dvec3(0.0, 1.0, 0.0), engine_env,
                                      true));
        rings.push_back(dvec3(0.0, hh * 0.38, ze));
    }
    for (const dvec3& c : rings) {
        part.sections.push_back(
            ring("collar.engine", c.x, c.y, ze - 0.15, ze + 0.08, er * 1.2, Region::trim, collar, Region::dark));
    }
    {
        const double zs = z0 + 0.92 * cab;
        const double y = body.top(zs) - 0.12 * body.hh(zs);
        const double cm = r.n("cockpit_m");
        part.sockets.push_back(
            socket("cockpit", "cockpit", static_cast<std::uint32_t>(r.i("cockpit_size")), dvec3(0.0, y, zs),
                   dvec3(0.0, 0.0, -1.0), dvec3(0.0, 1.0, 0.0),
                   parts::Envelope{dvec3(-hw * 1.1, -hh * 1.2, -0.6), dvec3(hw * 1.1, hh * 1.5, cm + 1.0)}, true));
    }
    {
        const double zw = lerp(zb, z1, 0.45);
        pair(part,
             socket("wing.l", "wing", static_cast<std::uint32_t>(r.i("wing_size")), dvec3(-hw * 0.95, -hh * 0.55, zw),
                    dvec3(-1.0, 0.0, 0.0), dvec3(0.0, 1.0, 0.0),
                    parts::Envelope{dvec3(-0.4 * L, -0.3 * L, -hw), dvec3(0.4 * L, 0.3 * L, 0.6 * L)}),
             "wing.r");
    }
    {
        const std::string fins = r.s("fins");
        const auto size = static_cast<std::uint32_t>(r.i("fin_size"));
        const double zf = z1 - 0.1 * L;
        const auto env = parts::Envelope{dvec3(-0.4 * L, -0.5, -0.3), dvec3(0.4 * L, 0.5, 0.5 * L)};
        if (fins == "tail") {
            part.sockets.push_back(
                socket("fin", "fin", size, dvec3(0.0, hh - 0.05, zf), dvec3(0.0, 1.0, 0.0), dvec3(1.0, 0.0, 0.0), env));
        } else if (fins == "twin") {
            const double cant = 0.2;
            const dvec3 out = math::normalize(dvec3(-dmath::sin(cant), dmath::cos(cant), 0.0));
            const dvec3 up(dmath::cos(cant), dmath::sin(cant), 0.0);
            pair(part, socket("fin.l", "fin", size, dvec3(-hw * 0.7, hh - 0.08, zf), out, up, env), "fin.r");
        }
    }
    {
        const auto env = parts::Envelope{dvec3(-0.8, -0.8, -0.2), dvec3(0.8, 0.8, H + 1.5)};
        const double zf = lerp(z0, z1, 0.2), zr = lerp(z0, z1, 0.82);
        pair(part,
             socket("gear.fl", "gear", 2, dvec3(-hw * 0.6, body.bottom(zf) + 0.06, zf), dvec3(0.0, -1.0, 0.0),
                    dvec3(0.0, 0.0, -1.0), env),
             "gear.fr");
        pair(part,
             socket("gear.bl", "gear", 2, dvec3(-hw * 0.6, -hh + 0.06, zr), dvec3(0.0, -1.0, 0.0),
                    dvec3(0.0, 0.0, -1.0), env),
             "gear.br");
    }
    {
        // Maneuvering thruster pods: a pair on the cab's flanks, a pair at the tail behind the cargo pods.
        const auto size = static_cast<std::uint32_t>(r.i("thruster_size"));
        const auto env = parts::Envelope{dvec3(-0.2 * L, -hh, -0.3), dvec3(0.2 * L, hh, 0.5 * W)};
        const double zf = z0 + 0.6 * cab, zr = z1 - 0.035 * L;
        pair(part,
             socket("thruster.fl", "thruster", size, dvec3(-body.hw(zf) * 0.96, body.oy(zf) - 0.1 * body.hh(zf), zf),
                    dvec3(-1.0, 0.0, 0.0), dvec3(0.0, 1.0, 0.0), env),
             "thruster.fr");
        pair(part,
             socket("thruster.bl", "thruster", size, dvec3(-hw * 0.97, 0.1 * hh, zr), dvec3(-1.0, 0.0, 0.0),
                    dvec3(0.0, 1.0, 0.0), env),
             "thruster.br");
    }
    hull_greebles(part, body, zb + 0.3, z1 - 0.1 * L, r.n("greebles"), style, seed, scale);
    finish_physics(part);
    part.physical.hold_volume_m3 = hold;
    part.physical.frontal_area_m2 = parts::profile_area(body.stations[4].profile);
    return part;
}

std::vector<ParamSpec> wedge_params() {
    std::vector<ParamSpec> p{
        whole("size", 1, 8, 5, "the hull's size class"),
        num("length_m", 5.0, 80.0, 14.0, "nose to tail"),
        num("width_m", 2.0, 30.0, 7.0, "widest (at the tail)"),
        num("height_m", 0.8, 16.0, 2.6, "the body's tallest, without the deck"),
        num("nose_width", 0.08, 0.6, 0.22, "the nose's width over the widest"),
        num("flare", 0.3, 0.95, 0.65, "where along the length the plan reaches its full width"),
        num("deck", 0.0, 1.2, 0.6, "a raised cabin along the back, of the body's height (0: none)"),
        num("deck_width", 0.25, 0.75, 0.45, "the cabin's width over the widest"),
        num("deck_length", 0.2, 0.85, 0.6, "the cabin's share of the length"),
        pick("cargo", {"none", "top", "side"}, "none",
             "cargo containers on the back behind the cabin, or slung "
             "along the flanks"),
        whole("pods", 0, 4, 0, "cargo containers along each side (top: in pairs)"),
        flag("intakes", false, "intake scoops on the shoulders beside the cabin"),
        num("keel", 0.0, 1.0, 0.0, "a ventral blade under the tail"),
        whole("engines", 2, 4, 2, "main engines in a row across the tail: 2, 3 or 4"),
        num("engine_radius_m", 0.15, 4.0, 0.6, "the engine sockets' collar radius"),
        whole("engine_size", 1, 8, 3, "engine socket size class"),
        whole("wing_size", 1, 8, 2, "wing socket size class"),
        num("cockpit_m", 0.8, 12.0, 3.0, "the cockpit's expected length (its socket sits at its back)"),
        whole("cockpit_size", 1, 8, 2, "cockpit socket size class"),
        pick("fins", {"none", "tail", "twin"}, "twin", "tail fin sockets (twin: canted out at the tail's corners)"),
        whole("fin_size", 1, 8, 2, "fin socket size class"),
        whole("thruster_size", 1, 8, 1, "maneuvering thruster socket size class"),
    };
    shape_params(p, 2.6, 0.0, 0.6);
    return p;
}

/// A lifting body: a flat wedge in plan, narrow at the nose and widest at the tail, with a raised cabin (its deck)
/// along the back, engines in a row across the tail and canted fins at the tail's corners. Shuttles, haulers.
Result<Part> generate_wedge(const nlohmann::json& j, std::uint64_t seed) {
    const Read r{j};
    const Shape style = shape_of(r);
    const Shape shape{style.exponent, style.chamfer, std::clamp(style.top_scale * 0.9, 0.3, 1.0)};
    const double L = r.n("length_m"), W = r.n("width_m"), H = r.n("height_m");
    const double hw = 0.5 * W, hh = 0.5 * H;
    const double z0 = -0.5 * L, z1 = 0.5 * L;
    const double nose = r.n("nose_width"), flare = r.n("flare");
    // Width eases out from the nose to full at `flare`; height rises to full by mid-length and eases at the tail.
    const auto width = [&](double t) {
        const double u = std::min(t / flare, 1.0);
        return nose + (1.0 - nose) * u * (2.0 - u);
    };
    const auto height = [&](double t) {
        const double u = std::min(t / 0.55, 1.0);
        return t > 0.9 ? lerp(1.0, 0.86, (t - 0.9) / 0.1) : 0.22 + 0.78 * u * (2.0 - u);
    };
    Body body;
    for (const double t : {0.0, 0.05, 0.14, 0.28, 0.45, 0.62, 0.8, 0.93, 1.0}) {
        // The nose sits low: the deck line climbs from it, the belly stays nearly flat.
        const double h = hh * height(t);
        const double oy = -hh * (1.0 - height(t)) * 0.8;
        body.stations.push_back(at_z(lerp(z0, z1, t), prof(hw * width(t), h, shape, oy), t == 0.0 || t == 1.0));
    }
    Part part;
    part.sections.push_back(section("body", body.stations, Region::hull, 130.0));
    const double scale = std::clamp(L / 14.0, 0.6, 3.0);
    // The cabin: a raised, narrower deck along the back from behind the nose, with a raked front and back.
    const double deck = r.n("deck");
    const double dw = r.n("deck_width") * hw;
    const double dl = r.n("deck_length") * L;
    const double zd0 = lerp(z0, z1, 0.1), zd1 = std::min(zd0 + dl, z1 - 0.05 * L);
    const double dh = deck * H;
    const auto deck_base = [&](double z) {
        return body.top(z) - 0.15 * body.hh(z);
    };
    if (deck > 0.02) {
        const Shape cabin{shape.exponent, shape.chamfer, std::clamp(shape.top_scale * 0.95, 0.3, 1.0)};
        std::vector<Station> st;
        // Faired into the body: a long ramp up at the front, a taper down at the back.
        constexpr std::array<double, 7> ts{0.0, 0.12, 0.28, 0.5, 0.72, 0.9, 1.0};
        constexpr std::array<double, 7> fs{0.08, 0.5, 0.88, 1.0, 0.95, 0.62, 0.3};
        constexpr std::array<double, 7> ws{0.45, 0.8, 0.97, 1.0, 1.0, 0.9, 0.7};
        for (std::size_t k = 0; k < ts.size(); ++k) {
            const double z = lerp(zd0, zd1, ts[k]);
            st.push_back(at_z(z, prof(dw * ws[k], 0.5 * dh * fs[k] + 0.1 * hh, cabin, deck_base(z) + 0.5 * dh * fs[k]),
                              k + 1 == ts.size()));
        }
        part.sections.push_back(section("deck", st, Region::hull, 110.0));
        // A window band along the cabin's flanks (dark glass, the crew deck).
        Section band =
            section("deck.windows",
                    {at_z(lerp(zd0, zd1, 0.3),
                          prof(dw * 1.01, 0.09 * dh + 0.03, cabin, deck_base(lerp(zd0, zd1, 0.3)) + 0.62 * dh)),
                     at_z(lerp(zd0, zd1, 0.62),
                          prof(dw * 1.01, 0.09 * dh + 0.03, cabin, deck_base(lerp(zd0, zd1, 0.62)) + 0.62 * dh))},
                    Region::glass, 0.0);
        band.collide = false;
        band.max_lod = 2;
        part.sections.push_back(std::move(band));
    }
    // Cargo: containers on the back behind the cabin, in pairs, or slung along the flanks.
    const std::string cargo = r.s("cargo");
    const auto pods = r.i("pods");
    double hold = 0.5 * L * W * H * 0.5;
    if (cargo != "none" && pods > 0) {
        const Shape crate{std::max(shape.exponent * 1.6, 4.0), std::max(shape.chamfer, 0.08), 1.0};
        const double za = cargo == "top" ? zd1 + 0.02 * L : lerp(z0, z1, 0.32);
        const double zz = z1 - (cargo == "top" ? 0.1 : 0.14) * L;
        const double gap = 0.03 * L;
        const double pl = (zz - za - gap * static_cast<double>(pods - 1)) / static_cast<double>(pods);
        for (std::int64_t k = 0; k < pods; ++k) {
            const double a = za + static_cast<double>(k) * (pl + gap);
            const double zm = a + 0.5 * pl;
            for (const double sx : {-1.0, 1.0}) {
                dvec3 c{0.0};
                double pw = 0.0, ph = 0.0;
                if (cargo == "top") {
                    pw = 0.22 * hw;
                    ph = 0.32 * hh;
                    c = dvec3(sx * 0.27 * hw, deck_base(zm) + ph * 0.9, 0.0);
                } else {
                    pw = 0.16 * hw;
                    ph = 0.42 * hh;
                    c = dvec3(sx * (body.hw(zm) + 0.6 * pw), body.oy(zm) - 0.1 * hh, 0.0);
                }
                Section front = section("pod",
                                        {at(dvec3(c.x, c.y, a), prof(pw, ph, crate), true),
                                         at(dvec3(c.x, c.y, a + 0.14 * pl), prof(pw, ph, crate), true)},
                                        Region::accent, 60.0);
                front.cap_end = false;
                part.sections.push_back(std::move(front));
                Section rest = section("pod",
                                       {at(dvec3(c.x, c.y, a + 0.14 * pl), prof(pw, ph, crate), true),
                                        at(dvec3(c.x, c.y, a + pl), prof(pw, ph, crate), true)},
                                       Region::trim, 60.0);
                rest.cap_start = false;
                part.sections.push_back(std::move(rest));
                hold += 4.0 * pw * ph * pl * 0.8;
            }
        }
    }
    if (r.b("intakes")) {
        const double z = lerp(zd0, zd1, 0.22);
        const double ih = 0.22 * hh + 0.04;
        const Shape box{std::max(shape.exponent, 3.0), std::max(shape.chamfer, 0.12), 0.85};
        for (const double sx : {-1.0, 1.0}) {
            part.sections.push_back(intake("intake", dvec3(sx * (dw + 0.18 * hw + 0.05), body.top(z) + 0.4 * ih, z),
                                           0.14 * hw + 0.04, ih, 0.22 * L, box));
        }
    }
    if (r.n("keel") > 0.0) {
        part.sections.push_back(
            blade("keel", body, z1 - 0.4 * L, z1 - 0.06 * L, r.n("keel") * 0.5 * H, 0.025 * hw + 0.015, true));
    }
    // Engines in a row across the tail.
    const double ze = z1 - 0.02;
    const double er = r.n("engine_radius_m");
    const auto engine_env = parts::Envelope{dvec3(-er * 1.6, -er * 1.6, -0.35 * L), dvec3(er * 1.6, er * 1.6, 0.5 * L)};
    const Shape collar{std::max(style.exponent, 2.0), style.chamfer, 1.0};
    const auto engines = r.i("engines");
    const double tail_hw = body.hw(ze);
    const double y = body.oy(ze) + 0.1 * body.hh(ze);
    std::vector<dvec3> rings;
    const auto size = static_cast<std::uint32_t>(r.i("engine_size"));
    if (engines == 3) {
        part.sockets.push_back(socket("engine.main", "engine", size, dvec3(0.0, y, ze), dvec3(0.0, 0.0, 1.0),
                                      dvec3(0.0, 1.0, 0.0), engine_env, true));
        rings.push_back(dvec3(0.0, y, ze));
    }
    const double x1 = engines == 2   ? std::min(0.36 * tail_hw, tail_hw - 1.3 * er)
                      : engines == 3 ? std::min(0.62 * tail_hw, tail_hw - 1.3 * er)
                                     : std::min(0.24 * tail_hw, tail_hw - 1.3 * er);
    pair(part,
         socket("engine.l", "engine", size, dvec3(-x1, y, ze), dvec3(0.0, 0.0, 1.0), dvec3(0.0, 1.0, 0.0), engine_env,
                true),
         "engine.r");
    rings.push_back(dvec3(-x1, y, ze));
    rings.push_back(dvec3(x1, y, ze));
    if (engines == 4) {
        const double x2 = std::min(0.68 * tail_hw, tail_hw - 1.25 * er);
        pair(part,
             socket("engine.l2", "engine", size, dvec3(-x2, y, ze), dvec3(0.0, 0.0, 1.0), dvec3(0.0, 1.0, 0.0),
                    engine_env, true),
             "engine.r2");
        rings.push_back(dvec3(-x2, y, ze));
        rings.push_back(dvec3(x2, y, ze));
    }
    for (const dvec3& c : rings) {
        part.sections.push_back(
            ring("collar.engine", c.x, c.y, ze - 0.12, ze + 0.06, er * 1.22, Region::trim, collar, Region::dark));
    }
    // The cockpit at the cabin's front (or the body's, without a cabin), its pod draped forward.
    {
        const double cm = r.n("cockpit_m");
        const double zs = deck > 0.02 ? zd0 + 0.9 * cm : lerp(z0, z1, 0.08) + cm;
        const double ys = deck > 0.02 ? deck_base(zs) + 0.7 * dh : body.top(zs) - 0.15 * body.hh(zs);
        part.sockets.push_back(
            socket("cockpit", "cockpit", static_cast<std::uint32_t>(r.i("cockpit_size")), dvec3(0.0, ys, zs),
                   dvec3(0.0, 0.0, -1.0), dvec3(0.0, 1.0, 0.0),
                   parts::Envelope{dvec3(-hw * 1.2, -hh * 2.5, -0.6), dvec3(hw * 1.2, hh * 2.0, cm + 1.0)}, true));
    }
    // Stub wings low at the trailing flanks.
    {
        const double zw = lerp(z0, z1, 0.68);
        pair(part,
             socket("wing.l", "wing", static_cast<std::uint32_t>(r.i("wing_size")),
                    dvec3(-body.hw(zw) * 0.95, body.oy(zw) - 0.35 * body.hh(zw), zw), dvec3(-1.0, 0.0, 0.0),
                    dvec3(0.0, 1.0, 0.0), parts::Envelope{dvec3(-0.4 * L, -0.3 * L, -hw), dvec3(0.4 * L, 0.3 * L, L)}),
             "wing.r");
    }
    {
        const std::string fins = r.s("fins");
        const auto fs = static_cast<std::uint32_t>(r.i("fin_size"));
        const double zf = z1 - 0.12 * L;
        const auto env = parts::Envelope{dvec3(-0.4 * L, -0.5, -0.3), dvec3(0.4 * L, 0.5, 0.6 * L)};
        if (fins == "tail") {
            const double yt = deck > 0.02 && zf < zd1 ? deck_base(zf) + dh : body.top(zf) - 0.05 * H;
            part.sockets.push_back(
                socket("fin", "fin", fs, dvec3(0.0, yt, zf), dvec3(0.0, 1.0, 0.0), dvec3(1.0, 0.0, 0.0), env));
        } else if (fins == "twin") {
            const double cant = 0.42;
            const double x = body.hw(zf) * 0.8;
            const dvec3 out = math::normalize(dvec3(-dmath::sin(cant), dmath::cos(cant), 0.0));
            const dvec3 up(dmath::cos(cant), dmath::sin(cant), 0.0);
            const double yf = body.oy(zf) + body.hh(zf) * 0.55;
            pair(part, socket("fin.l", "fin", fs, dvec3(-x, yf, zf), out, up, env), "fin.r");
        }
    }
    {
        const auto env = parts::Envelope{dvec3(-0.5, -0.5, -0.2), dvec3(0.5, 0.5, 2.0 * H + 1.0)};
        const double zf = lerp(z0, z1, 0.2);
        part.sockets.push_back(socket("gear.front", "gear", 1, dvec3(0.0, body.bottom(zf) + 0.05, zf),
                                      dvec3(0.0, -1.0, 0.0), dvec3(0.0, 0.0, -1.0), env));
        const double zr = lerp(z0, z1, 0.76);
        const double xg = body.hw(zr) * (cargo == "side" ? 0.45 : 0.55);
        pair(part,
             socket("gear.l", "gear", 1, dvec3(-xg, body.bottom(zr) + 0.08, zr), dvec3(0.0, -1.0, 0.0),
                    dvec3(0.0, 0.0, -1.0), env),
             "gear.r");
    }
    {
        // Maneuvering thruster pods on the flanks, fore and aft (ahead of and behind slung cargo).
        const auto ts = static_cast<std::uint32_t>(r.i("thruster_size"));
        const auto env = parts::Envelope{dvec3(-0.25 * L, -hh, -0.3), dvec3(0.25 * L, hh, 0.4 * W)};
        const double zf = lerp(z0, z1, 0.22), zr = lerp(z0, z1, 0.92);
        pair(part,
             socket("thruster.fl", "thruster", ts, dvec3(-body.hw(zf) * 0.9, body.oy(zf), zf), dvec3(-1.0, 0.0, 0.0),
                    dvec3(0.0, 1.0, 0.0), env),
             "thruster.fr");
        pair(part,
             socket("thruster.bl", "thruster", ts, dvec3(-body.hw(zr) * 0.92, body.oy(zr) + 0.1 * body.hh(zr), zr),
                    dvec3(-1.0, 0.0, 0.0), dvec3(0.0, 1.0, 0.0), env),
             "thruster.br");
    }
    hull_greebles(part, body, lerp(z0, z1, 0.3), z1 - 0.12 * L, r.n("greebles") * 0.7, style, seed, scale);
    finish_physics(part);
    part.physical.hold_volume_m3 = hold;
    part.physical.frontal_area_m2 = parts::profile_area(body.stations[6].profile);
    return part;
}

// ---- Cockpit ----------------------------------------------------------------------------------------------------

std::vector<ParamSpec> canopy_params() {
    std::vector<ParamSpec> p{
        whole("size", 1, 8, 2, "socket size class"),
        num("length_m", 0.8, 12.0, 3.2, "back (the socket) to the front"),
        num("width_m", 0.5, 6.0, 1.4, "widest"),
        num("height_m", 0.3, 4.0, 0.9, "tallest above the hull"),
        pick("canopy", {"bubble", "faceted"}, "bubble", "the glass: one smooth bubble or flat framed panes"),
        num("glass", 0.3, 0.95, 0.72, "the glass's share of the length"),
        num("droop", 0.0, 1.0, 0.5, "how far the front dips into the hull"),
    };
    shape_params(p, 2.6, 0.0, 0.8);
    return p;
}

Result<Part> generate_canopy(const nlohmann::json& j, std::uint64_t) {
    const Read r{j};
    const Shape shape = shape_of(r);
    const double L = r.n("length_m"), hw = 0.5 * r.n("width_m"), hh = 0.5 * r.n("height_m");
    const double droop = r.n("droop");
    Part part;
    // The pod: +Z is forward along the ship, its back sunk into the hull at the socket.
    part.sections.push_back(
        section("pod",
                {at_z(-0.5, prof(hw * 0.9, hh * 0.8, shape, -0.2 * hh)), at_z(0.0, prof(hw, hh * 0.95, shape, 0.0)),
                 at_z(0.42 * L, prof(hw, hh, shape, 0.0)),
                 at_z(0.78 * L, prof(hw * 0.7, hh * lerp(0.8, 0.55, droop), shape, -hh * 0.6 * droop)),
                 at_z(L, prof(hw * 0.18, hh * 0.18, shape, -hh * 1.3 * droop))},
                Region::hull, 120.0));
    // The glass rides on the pod's top, protruding.
    const bool faceted = r.s("canopy") == "faceted";
    const Shape pane = faceted ? Shape{7.0, 0.42, 0.55} : Shape{2.0, 0.0, 0.85};
    const double g = r.n("glass");
    const double za = 0.5 * (1.0 - g) * L * 0.6, zb = za + g * L;
    std::vector<Station> glass{
        at_z(za, prof(hw * 0.6, hh * 0.4, pane, hh * 0.62), faceted),
        at_z(lerp(za, zb, 0.4), prof(hw * 0.8, hh * 0.62, pane, hh * 0.55), faceted),
        at_z(lerp(za, zb, 0.75), prof(hw * 0.62, hh * 0.5, pane, hh * 0.32), faceted),
        at_z(zb, prof(hw * 0.2, hh * 0.15, pane, hh * 0.1 - hh * 0.6 * droop * (zb / L)), faceted),
    };
    part.sections.push_back(section("glass", glass, Region::glass, 0.0));
    part.sections.back().collide = false;
    // Frames: a bow across the glass (faceted panes have one at every crease) and a sill.
    const Shape bar{pane.exponent, pane.chamfer, pane.top_scale};
    const auto bow = [&](double t, double thickness) {
        const double z = lerp(za, zb, t);
        const std::size_t i = t < 0.4 ? 0 : t < 0.75 ? 1 : 2;
        const double u = i == 0 ? t / 0.4 : i == 1 ? (t - 0.4) / 0.35 : (t - 0.75) / 0.25;
        const Profile& p0 = glass[i].profile;
        const Profile& p1 = glass[i + 1].profile;
        const Profile p = prof(lerp(p0.half_width, p1.half_width, u) * 1.06,
                               lerp(p0.half_height, p1.half_height, u) * 1.06, bar, lerp(p0.offset_y, p1.offset_y, u));
        Section s = section("frame", {at_z(z - thickness, p, true), at_z(z + thickness, p, true)}, Region::trim, 0.0);
        s.collide = false;
        s.max_lod = 2;
        part.sections.push_back(std::move(s));
    };
    const double frame = std::max(0.025 * L, 0.04);
    if (faceted) {
        bow(0.03, frame);
        bow(0.4, frame);
        bow(0.75, frame);
    } else {
        bow(0.08, frame);
        bow(0.55, frame * 0.7);
    }
    // A rail along the glass's crown from the front bow back: the frame reads against the sky and the panes.
    {
        std::vector<Station> rail;
        const double rw = std::max(0.035 * hw, 0.025);
        for (std::size_t i = 0; i < glass.size(); ++i) {
            const Profile& pane_profile = glass[i].profile;
            rail.push_back(at_z(glass[i].origin.z, prof(rw, rw * 0.8, Shape{2.0, 0.0, 1.0},
                                                        pane_profile.offset_y + pane_profile.half_height)));
        }
        Section s = section("rail", rail, Region::trim, 0.0);
        s.collide = false;
        s.max_lod = 2;
        part.sections.push_back(std::move(s));
    }
    finish_physics(part);
    part.physical.seat = dvec3(0.0, 0.2 * hh, 0.45 * L);
    part.physical.boarding = dvec3(-hw * 2.0, 0.0, 0.45 * L);
    part.physical.frontal_area_m2 = parts::profile_area(part.sections.front().stations[2].profile);
    return part;
}

// ---- Wings and fins ---------------------------------------------------------------------------------------------

std::vector<ParamSpec> wing_params(double span, double chord, double taper, double sweep, double thickness,
                                   std::string kind) {
    std::vector<ParamSpec> p{
        whole("size", 1, 8, kind == "fin" ? 2 : 3, "socket size class"),
        num("span_m", 0.3, 30.0, span, "root (the socket) to tip"),
        num("root_chord_m", 0.3, 20.0, chord, "chord at the root"),
        num("taper", 0.05, 1.0, taper, "tip chord over root chord"),
        num("sweep_deg", -20.0, 75.0, sweep, "leading edge sweep"),
        num("dihedral_deg", -30.0, 40.0, kind == "fin" ? 0.0 : 4.0, "the tip's rise"),
        num("thickness", 0.015, 0.25, thickness, "of the chord"),
        num("root_depth_m", 0.0, 3.0, 0.35, "how deep the root sinks into the parent"),
        pick("tips", {"raked", "cut", "pod"}, "raked", "the tip: swept back, square, or a pod"),
        num("accent", 0.0, 0.4, 0.14, "the tip's accent band, of the span"),
        whole("tip_size", 1, 8, 2, "the tip socket's size class (fins)"),
    };
    shape_params(p, 1.4, 0.0, 1.0);
    return p;
}

Result<Part> generate_wing(const nlohmann::json& j, std::uint64_t, bool fin) {
    const Read r{j};
    const Shape shape{r.n("exponent"), r.n("chamfer"), r.n("top_scale")};
    const double span = r.n("span_m"), root = r.n("root_chord_m"), tip_chord = root * r.n("taper");
    const double sweep = r.n("sweep_deg") * (pi / 180.0), dihedral = r.n("dihedral_deg") * (pi / 180.0);
    const double th = r.n("thickness"), depth = r.n("root_depth_m");
    const std::string tips = r.s("tips");
    const double accent = r.n("accent");
    const double tan_sweep = dmath::tan(sweep);
    const double tan_dihedral = dmath::tan(dihedral);
    // Span along +Z, chord along +X (the leading edge at -X), thickness along +Y.
    const auto station = [&](double z, double chord_scale, bool crease) {
        const double t = std::clamp(z / span, 0.0, 1.0);
        double chord = lerp(root, tip_chord, t) * chord_scale;
        double le = -0.5 * root + tan_sweep * z;
        if (tips == "raked" && t > 0.8) {
            const double k = (t - 0.8) / 0.2;
            le += 0.35 * k * k * root;  // the leading edge sweeps back toward the tip
            chord *= 1.0 - 0.45 * k * k;
        }
        const double cx = le + 0.5 * chord;
        const double y = tan_dihedral * std::max(z, 0.0);
        return at(dvec3(cx, y, z), prof(0.5 * chord, 0.5 * th * chord + 0.005, shape), crease);
    };
    Part part;
    const double za = (1.0 - accent) * span;
    std::vector<Station> main{station(-depth, 1.0, false), station(0.0, 1.0, false), station(0.45 * span, 1.0, false)};
    if (tips == "raked") {
        main.push_back(station(0.8 * std::min(za, span), 1.0, false));
    }
    main.push_back(station(za, 1.0, accent > 0.0));
    Section body = section(fin ? "fin" : "wing", main, Region::hull, 260.0);
    body.cap_end = accent <= 0.0;
    part.sections.push_back(std::move(body));
    if (accent > 0.0) {
        std::vector<Station> band{station(za, 1.0, true)};
        if (tips == "raked") {
            band.push_back(station(lerp(za, span, 0.5), 1.0, false));
            band.push_back(station(lerp(za, span, 0.85), 1.0, false));
        }
        band.push_back(station(span, tips == "raked" ? 0.6 : 1.0, true));
        Section s = section("tip", band, Region::accent, 260.0);
        s.cap_start = false;
        part.sections.push_back(std::move(s));
    }
    const Station tip = station(span, 1.0, true);
    if (tips == "pod") {
        // A boxy pod (a rail or a tank) at the tip, along the chord.
        const double pr = std::max(0.9 * th * tip_chord, 0.08);
        const Shape pod{std::max(r.n("exponent"), 3.0), std::max(r.n("chamfer"), 0.2), 1.0};
        const dvec3 c = tip.origin;
        part.sections.push_back(section("pod",
                                        {at(c + dvec3(-0.75 * tip_chord, 0.0, 0.0), prof(pr * 0.3, pr * 0.3, pod), true,
                                            dvec3(0.0, 0.0, 1.0), dvec3(0.0, 1.0, 0.0)),
                                         at(c + dvec3(-0.45 * tip_chord, 0.0, 0.0), prof(pr, pr, pod), false,
                                            dvec3(0.0, 0.0, 1.0), dvec3(0.0, 1.0, 0.0)),
                                         at(c + dvec3(0.7 * tip_chord, 0.0, 0.0), prof(pr, pr, pod), true,
                                            dvec3(0.0, 0.0, 1.0), dvec3(0.0, 1.0, 0.0))},
                                        Region::trim, 300.0, Region::dark));
    }
    if (!fin) {
        part.sockets.push_back(socket("tip", "fin", static_cast<std::uint32_t>(r.i("tip_size")),
                                      tip.origin + dvec3(0.0, 0.5 * th * tip_chord, 0.0), dvec3(0.0, 1.0, 0.0),
                                      dvec3(0.0, 0.0, -1.0),
                                      parts::Envelope{dvec3(-2.0 * root, -0.3, -0.2), dvec3(2.0 * root, 0.3, span)}));
    }
    finish_physics(part);
    part.physical.span_m = span;
    part.physical.planform_area_m2 = 0.5 * (root + tip_chord) * span;
    return part;
}

// ---- Engines ----------------------------------------------------------------------------------------------------

std::vector<ParamSpec> nozzle_params() {
    std::vector<ParamSpec> p{
        whole("size", 1, 8, 3, "socket size class"),
        num("length_m", 0.4, 20.0, 2.6, "embedded front to the nozzle's exit"),
        num("radius_m", 0.1, 4.0, 0.5, "the nozzle throat's radius"),
        num("nacelle", 0.2, 0.85, 0.55, "the housing's share of the length"),
        num("bell", 0.0, 1.0, 0.5, "how much the nozzle flares"),
        pick("nozzle", {"bell", "block"}, "bell", "a round bell or a square block nozzle"),
        num("glow", 0.0, 1.0, 1.0, "how bright the exhaust's core is"),
    };
    shape_params(p, 2.6, 0.0, 1.0);
    return p;
}

Result<Part> generate_nozzle(const nlohmann::json& j, std::uint64_t) {
    const Read r{j};
    const Shape housing = shape_of(r);
    const double len = r.n("length_m"), R = r.n("radius_m"), bell = r.n("bell");
    const double embed = 0.35 * len;
    const double a = r.n("nacelle") * len;
    const double ring_len = std::max(0.06 * len, 0.05);
    const bool block = r.s("nozzle") == "block";
    Part part;
    part.sections.push_back(section(
        "nacelle",
        {at_z(-embed, prof(R * 1.02, R * 1.02, housing)), at_z(0.6 * (a - ring_len), prof(R * 1.14, R * 1.14, housing)),
         at_z(a - ring_len, prof(R * 1.1, R * 1.1, housing), true)},
        Region::hull, 500.0));
    part.sections.back().cap_end = false;
    const Shape band{std::max(housing.exponent, 2.0), housing.chamfer, 1.0};
    part.sections.push_back(section(
        "ring",
        {at_z(a - ring_len, prof(R * 1.17, R * 1.17, band), true), at_z(a, prof(R * 1.17, R * 1.17, band), true)},
        Region::accent, 0.0, Region::dark));
    const Shape bell_shape = block ? Shape{5.0, 0.28, 1.0} : Shape{2.0, 0.0, 1.0};
    std::vector<Station> outer, inner;
    for (int k = 0; k <= 3; ++k) {
        const double t = k / 3.0;
        const double z = lerp(a, len, t);
        const double rr = R * (0.9 + bell * 0.38 * t * std::sqrt(t));
        outer.push_back(at_z(z, prof(rr, rr, bell_shape), k == 0));
        inner.push_back(at_z(z, prof(rr * 0.95, rr * 0.95, bell_shape), k == 0));
    }
    Section o = section("nozzle", outer, Region::nozzle, 900.0);
    o.cap_start = o.cap_end = false;
    part.sections.push_back(std::move(o));
    Section in = section("nozzle.inner", inner, Region::nozzle, 0.0);
    in.inward = true;
    in.collide = false;
    part.sections.push_back(std::move(in));
    if (r.n("glow") > 0.0) {
        Section core = section("core",
                               {at_z(a + 0.03, prof(R * 0.86, R * 0.86, bell_shape)),
                                at_z(a + 0.05, prof(R * 0.86, R * 0.86, bell_shape))},
                               Region::emissive, 0.0);
        core.cap_start = false;
        core.collide = false;
        part.sections.push_back(std::move(core));
    }
    // Feed pipes along the housing (industrial looks).
    if (r.n("greebles") > 0.45) {
        const Shape pipe{2.0, 0.0, 1.0};
        for (const double sx : {-1.0, 1.0}) {
            Section p =
                section("pipe",
                        {at(dvec3(sx * R * 0.8, R * 0.95, -0.1 * embed), prof(0.09 * R, 0.09 * R, pipe), true),
                         at(dvec3(sx * R * 0.8, R * 0.95, a - ring_len - 0.02), prof(0.09 * R, 0.09 * R, pipe), true)},
                        Region::dark, 0.0);
            p.collide = false;
            p.max_lod = 1;
            part.sections.push_back(std::move(p));
        }
    }
    finish_physics(part);
    const double exit = R * (0.9 + bell * 0.38);
    part.physical.nozzle_area_m2 = block ? 4.0 * exit * exit * 0.9 : pi * exit * exit;
    part.physical.thrust_axis = dvec3(0.0, 0.0, -1.0);
    part.physical.nozzles.push_back({.origin = dvec3(0.0, 0.0, len),
                                     .push = dvec3(0.0, 0.0, -1.0),
                                     .area_m2 = part.physical.nozzle_area_m2,
                                     .main = true});
    return part;
}

// ---- Maneuvering thrusters --------------------------------------------------------------------------------------

std::vector<ParamSpec> thruster_params() {
    std::vector<ParamSpec> p{
        whole("size", 1, 8, 1, "socket size class"),
        num("length_m", 0.3, 8.0, 1.2, "along the hull (part X)"),
        num("height_m", 0.2, 6.0, 0.7, "up and down"),
        num("depth_m", 0.15, 4.0, 0.55, "how far it stands out of the hull"),
        num("lift_m2", 0.005, 4.0, 0.12, "the belly lift jets' exit area (what holds the ship up)"),
        whole("lift_jets", 1, 2, 1, "lift jets side by side along the pod"),
        num("rcs_m2", 0.002, 2.0, 0.05, "each maneuvering nozzle's exit area (top, out, fore, aft)"),
    };
    shape_params(p, 6.0, 0.2, 0.9);
    return p;
}

/// A nozzle: a short collar `length` long along `dir` (the exhaust's way) from `at`, radius r, its exit a dark cap.
Section jet(std::string name, const dvec3& from, const dvec3& dir, double r, double length, const Shape& shape,
            double r_up = 0.0) {
    const double ry = r_up > 0.0 ? r_up : r;
    // A frame whose right x up is `dir` (the mesher's loft direction for at_z-style stations).
    dvec3 up = std::abs(dir.y) > 0.5 ? dvec3(0.0, 0.0, dir.y > 0.0 ? -1.0 : 1.0) : dvec3(0.0, 1.0, 0.0);
    const dvec3 right = math::cross(up, dir);
    up = math::cross(dir, right);
    Section s = section(std::move(name),
                        {at(from, prof(r * 1.12, ry * 1.12, shape), true, right, up),
                         at(from + dir * (0.6 * length), prof(r * 1.12, ry * 1.12, shape), true, right, up),
                         at(from + dir * length, prof(r, ry, shape), true, right, up)},
                        Region::nozzle, 0.0, Region::dark);
    s.collide = false;
    s.max_lod = 2;
    return s;
}

Result<Part> generate_thruster(const nlohmann::json& j, std::uint64_t) {
    const Read r{j};
    const Shape shape = shape_of(r);
    const double len = r.n("length_m"), h = r.n("height_m"), depth = r.n("depth_m");
    const auto jets = static_cast<int>(r.i("lift_jets"));
    // The pod: sunk a little into the hull at the socket, out along +Z, in the hull's paint, its outer face
    // chamfered smaller so it reads as a faired blister, not a box stuck on.
    Part part;
    const double sink = std::min(0.25 * depth, 0.2);
    part.sections.push_back(section(
        "pod",
        {at_z(-sink, prof(0.5 * len, 0.5 * h, shape)), at_z(0.55 * depth, prof(0.5 * len, 0.5 * h, shape), true),
         at_z(depth, prof(0.4 * len, 0.38 * h, shape), true)},
        Region::hull, 320.0));
    // An accent band around the pod's outer end, as on wing tips and engine rings.
    const double band = std::min(0.12 * depth, 0.1);
    Section stripe = section("band",
                             {at_z(0.7 * depth - band, prof(0.505 * len, 0.505 * h, shape), true),
                              at_z(0.7 * depth, prof(0.505 * len, 0.505 * h, shape), true)},
                             Region::accent, 0.0);
    stripe.collide = false;
    stripe.max_lod = 2;
    part.sections.push_back(std::move(stripe));
    // Nozzles. Their exits are sized from the areas, kept inside the pod's faces (the physics uses the kept size).
    const Shape round{2.0, 0.0, 1.0};
    const double zc = 0.45 * depth;  // the faces' middle, out from the hull
    const double lift_r =
        std::min(std::sqrt(r.n("lift_m2") / (pi * jets)), std::min(0.42 * len / jets, 0.4 * (depth + sink)));
    const double rcs_r = std::min(std::sqrt(r.n("rcs_m2") / pi), 0.38 * std::min({len, h, depth + sink}));
    const double stand = std::max(0.05 * h, 0.025);
    for (int k = 0; k < jets; ++k) {
        const double x = jets == 1 ? 0.0 : (k == 0 ? -0.25 : 0.25) * len;
        const dvec3 exit(x, -0.5 * h - stand, zc);
        part.sections.push_back(
            jet("jet.lift", dvec3(x, -0.5 * h + 0.02, zc), dvec3(0.0, -1.0, 0.0), lift_r, stand + 0.02, round));
        part.physical.nozzles.push_back(
            {.origin = exit, .push = dvec3(0.0, 1.0, 0.0), .area_m2 = pi * lift_r * lift_r, .main = false});
    }
    const auto rcs = [&](std::string name, const dvec3& from, const dvec3& dir, double radius) {
        part.sections.push_back(jet(std::move(name), from, dir, radius, stand + 0.02, round));
        part.physical.nozzles.push_back(
            {.origin = from + dir * (stand + 0.02), .push = -dir, .area_m2 = pi * radius * radius, .main = false});
    };
    rcs("jet.top", dvec3(0.0, 0.42 * h - 0.02, 0.8 * depth - rcs_r), dvec3(0.0, 1.0, 0.0), rcs_r);
    // The outer face: one wide oval nozzle of twice a nozzle's area (a ship's pods push sideways only from one flank
    // at a time) in a dark recessed plate.
    {
        const double wide = std::min(2.0 * rcs_r, 0.42 * len);
        const double tall = std::min(2.0 * rcs_r * rcs_r / wide, 0.38 * h);
        const Shape plate{6.0, 0.2, 1.0};
        Section back = section("jet.plate",
                               {at_z(depth - 0.03, prof(wide * 1.3, tall * 1.45, plate), true),
                                at_z(depth + 0.01, prof(wide * 1.3, tall * 1.45, plate), true)},
                               Region::dark, 0.0);
        back.collide = false;
        back.max_lod = 2;
        part.sections.push_back(std::move(back));
        const dvec3 from(0.0, 0.0, depth - 0.02);
        part.sections.push_back(jet("jet.out", from, dvec3(0.0, 0.0, 1.0), wide, stand + 0.02, round, tall));
        part.physical.nozzles.push_back({.origin = from + dvec3(0.0, 0.0, stand + 0.02),
                                         .push = dvec3(0.0, 0.0, -1.0),
                                         .area_m2 = pi * wide * tall,
                                         .main = false});
    }
    rcs("jet.fore", dvec3(-0.44 * len + 0.02, 0.0, zc), dvec3(-1.0, 0.0, 0.0), rcs_r);
    rcs("jet.aft", dvec3(0.44 * len - 0.02, 0.0, zc), dvec3(1.0, 0.0, 0.0), rcs_r);
    finish_physics(part);
    part.physical.nozzle_area_m2 = 0.0;  // no main thrust
    return part;
}

// ---- Gear -------------------------------------------------------------------------------------------------------

std::vector<ParamSpec> strut_params() {
    std::vector<ParamSpec> p{
        whole("size", 1, 8, 1, "socket size class"),
        num("length_m", 0.2, 6.0, 0.9, "socket to the ground"),
        num("width_m", 0.06, 1.0, 0.14, "the strut's thickness"),
        pick("foot", {"pad", "ski"}, "pad", "a round pad or a ski"),
        num("foot_m", 0.1, 2.0, 0.32, "the foot's radius (pad) or half length (ski)"),
    };
    shape_params(p, 6.0, 0.25, 1.0);
    return p;
}

Result<Part> generate_strut(const nlohmann::json& j, std::uint64_t) {
    const Read r{j};
    const Shape shape = shape_of(r);
    const double len = r.n("length_m"), w = r.n("width_m"), f = r.n("foot_m");
    Part part;
    part.sections.push_back(
        section("strut",
                {at_z(-0.25, prof(w * 1.3, w * 1.6, shape)), at_z(0.45 * len, prof(w, w * 1.3, shape)),
                 at_z(len, prof(w * 0.8, w * 1.0, shape))},
                Region::dark, 2000.0));
    const Shape round{2.0, 0.0, 1.0};
    part.sections.push_back(ring("oleo", 0.0, 0.0, 0.42 * len, 0.5 * len, w * 1.25, Region::trim, round));
    const double pad = std::max(0.06, 0.15 * f);
    if (r.s("foot") == "pad") {
        part.sections.push_back(section(
            "foot", {at_z(len - 0.02, prof(f * 0.7, f * 0.7, round), true), at_z(len + pad, prof(f, f, round), true)},
            Region::trim, 1500.0));
    } else {
        const Shape ski{6.0, 0.3, 1.0};
        part.sections.push_back(section(
            "foot", {at_z(len - 0.02, prof(w * 1.2, f, ski), true), at_z(len + pad, prof(w * 1.4, f, ski), true)},
            Region::trim, 1500.0));
    }
    finish_physics(part);
    part.physical.contacts = {dvec3(0.0, 0.0, len + pad)};
    return part;
}

// ---- Dragonfly wings (VCH-211) ------------------------------------------------------------------------------------

std::vector<ParamSpec> dragonfly_params() {
    std::vector<ParamSpec> p{
        whole("size", 1, 8, 2, "socket size class"),
        whole("pairs", 1, 3, 2, "blades on the hub (each side's; the mirrored wing makes the pairs)"),
        num("hub_length_m", 0.4, 8.0, 1.8, "the root hub along the ship"),
        num("hub_radius_m", 0.1, 2.0, 0.32, "the hub's radius"),
        num("spacing_m", 0.2, 4.0, 0.8, "between the blades' roots along the hub"),
        whole("blade_size", 1, 8, 2, "the blade sockets' size class"),
        num("flap_up_deg", 0.0, 70.0, 40.0, "how far a blade beats up"),
        num("flap_down_deg", 0.0, 70.0, 30.0, "how far it beats down"),
        num("fold_deg", 0.0, 90.0, 78.0, "how far it sweeps back to fold along the hull"),
    };
    shape_params(p, 2.4, 0.0, 1.0);
    return p;
}

/// A dragonfly wing's root hub: a pod along the ship on a short stub out of the hull, with blade sockets along it,
/// each a joint (role "flap"): the blade beats about the ship's fore-aft axis and folds back about the hub's up.
Result<Part> generate_dragonfly(const nlohmann::json& j, std::uint64_t) {
    const Read r{j};
    const Shape shape = shape_of(r);
    const double hl = r.n("hub_length_m"), hr = r.n("hub_radius_m"), spacing = r.n("spacing_m");
    const auto pairs = static_cast<int>(r.i("pairs"));
    Part part;
    // The stub out of the hull, then the hub along part X (the ship's fore-aft) at its end.
    part.sections.push_back(
        section("stub",
                {at_z(-0.25, prof(0.55 * hr, 0.6 * hr, shape)), at_z(hr, prof(0.5 * hr, 0.55 * hr, shape)),
                 at_z(1.5 * hr, prof(0.4 * hr, 0.45 * hr, shape), true)},
                Region::trim, 400.0));
    const double zc = 1.6 * hr;
    const auto along = [&](double x, double radius, bool crease = false) {
        return at(dvec3(x, 0.0, zc), prof(radius, radius, shape), crease, dvec3(0.0, 0.0, -1.0), dvec3(0.0, 1.0, 0.0));
    };
    part.sections.push_back(section("hub",
                                    {along(-0.5 * hl, 0.25 * hr), along(-0.35 * hl, 0.85 * hr), along(0.0, hr),
                                     along(0.35 * hl, 0.85 * hr), along(0.5 * hl, 0.3 * hr)},
                                    Region::hull, 500.0));
    // An accent ring at each blade root.
    const double first = -0.5 * spacing * (pairs - 1);
    for (int k = 0; k < pairs; ++k) {
        const double x = first + spacing * k;
        Section ring_k =
            section(std::format("collar.{}", k), {along(x - 0.06, 1.04 * hr, true), along(x + 0.06, 1.04 * hr, true)},
                    Region::accent, 0.0);
        ring_k.collide = false;
        part.sections.push_back(std::move(ring_k));
        Socket sk = socket(std::format("blade.{}", k), "blade", static_cast<std::uint32_t>(r.i("blade_size")),
                           dvec3(x, 0.0, zc + 0.8 * hr), dvec3(0.0, 0.0, 1.0), dvec3(0.0, 1.0, 0.0),
                           parts::Envelope{dvec3(-6.0, -1.0, -0.3), dvec3(6.0, 1.0, 30.0)});
        // +X here is the ship's aft on the left wing: a turn about it beats the tip down (positive) or up; a turn
        // about +Y sweeps the tip aft (the fold).
        sk.joint = parts::Joint{.role = "flap",
                                .axis = dvec3(1.0, 0.0, 0.0),
                                .min_deg = -r.n("flap_up_deg"),
                                .max_deg = r.n("flap_down_deg"),
                                .axis2 = dvec3(0.0, 1.0, 0.0),
                                .min2_deg = 0.0,
                                .max2_deg = r.n("fold_deg")};
        part.sockets.push_back(std::move(sk));
    }
    finish_physics(part);
    return part;
}

std::vector<ParamSpec> blade_params() {
    std::vector<ParamSpec> p{
        whole("size", 1, 8, 2, "socket size class"),
        num("length_m", 0.5, 30.0, 6.0, "root to tip"),
        num("chord_m", 0.1, 6.0, 0.9, "widest chord"),
        num("taper", 0.1, 1.0, 0.45, "tip chord over the widest"),
        num("sweep_deg", -20.0, 40.0, 6.0, "the leading edge's sweep"),
        whole("veins", 0, 8, 4, "cross veins"),
    };
    shape_params(p, 1.6, 0.0, 1.0);
    return p;
}

/// A long, narrow dragonfly blade along +Z: a tinted membrane (glass) behind a leading-edge spar, cross veins, and a
/// pterostigma (an accent cell near the tip). Visual: it does not collide (it beats and folds, the collider would not).
Result<Part> generate_blade(const nlohmann::json& j, std::uint64_t) {
    const Read r{j};
    const double L = r.n("length_m"), c = r.n("chord_m"), taper = r.n("taper");
    const double tan_sweep = dmath::tan(r.n("sweep_deg") * (pi / 180.0));
    const Shape lens{std::max(r.n("exponent"), 1.2), 0.0, 1.0};
    // Chord along the span: narrow at the root, widest at a third, tapering to a rounded tip.
    const auto chord = [&](double t) {
        if (t < 0.3) {
            return c * (0.45 + 0.55 * dmath::sin(0.5 * pi * t / 0.3));
        }
        const double u = (t - 0.3) / 0.7;
        return c * (1.0 - (1.0 - taper) * u * u) * (t > 0.92 ? std::max(0.2, 1.0 - (t - 0.92) / 0.08 * 0.8) : 1.0);
    };
    const auto leading = [&](double z) {
        return tan_sweep * z;
    };  // x of the leading edge (part X: aft is +X)
    Part part;
    std::vector<Station> membrane, spar;
    const int n = 9;
    for (int k = 0; k <= n; ++k) {
        const double t = static_cast<double>(k) / n;
        const double z = -0.04 + (L + 0.04) * t;
        const double ch = chord(t);
        membrane.push_back(at(dvec3(leading(z) + 0.5 * ch, 0.0, z), prof(0.5 * ch, 0.006 + 0.004 * c, lens)));
        spar.push_back(
            at(dvec3(leading(z) + 0.02 * c, 0.0, z), prof(0.025 * c + 0.01, 0.025 * c + 0.01, Shape{2.0, 0.0, 1.0})));
    }
    Section m = section("membrane", membrane, Region::glass, 30.0);
    m.collide = false;
    part.sections.push_back(std::move(m));
    Section sp = section("spar", spar, Region::trim, 600.0);
    sp.collide = false;
    part.sections.push_back(std::move(sp));
    const auto veins = static_cast<int>(r.i("veins"));
    for (int k = 1; k <= veins; ++k) {
        const double t = static_cast<double>(k) / (veins + 1);
        const double z = L * t;
        const double ch = chord(t);
        Section v = section(
            std::format("vein.{}", k),
            {at(dvec3(leading(z), 0.0, z), prof(0.012 * c + 0.006, 0.012 * c + 0.006, Shape{2.0, 0.0, 1.0}), true,
                dvec3(0.0, 0.0, -1.0), dvec3(0.0, 1.0, 0.0)),
             at(dvec3(leading(z) + 0.97 * ch, 0.0, z), prof(0.008 * c + 0.004, 0.008 * c + 0.004, Shape{2.0, 0.0, 1.0}),
                true, dvec3(0.0, 0.0, -1.0), dvec3(0.0, 1.0, 0.0))},
            Region::dark, 0.0);
        v.collide = false;
        v.max_lod = 1;
        part.sections.push_back(std::move(v));
    }
    // The pterostigma: a small accent cell on the leading edge near the tip.
    const double zs = 0.86 * L;
    Section stigma = box("stigma", dvec3(leading(zs) + 0.12 * c, 0.0, zs), 0.1 * c, 0.008 + 0.006 * c, 0.07 * L,
                         Region::accent, Shape{4.0, 0.2, 1.0}, 2);
    part.sections.push_back(std::move(stigma));
    finish_physics(part);
    part.physical.span_m = L;
    part.physical.planform_area_m2 = 0.75 * c * L;
    return part;
}

void add_all(parts::PartGenerators& g) {
    g.add({.id = "space:hull.dart@1",
           .summary = "A pointed fuselage: fighters, explorers, light shuttles",
           .fits = {{"hull", 1, 8}},
           .params = dart_params(),
           .generate = generate_dart});
    g.add({.id = "space:hull.brick@1",
           .summary = "A boxy cab and bay with cargo pods: haulers and shuttles",
           .fits = {{"hull", 1, 8}},
           .params = brick_params(),
           .generate = generate_brick});
    g.add({.id = "space:hull.wedge@1",
           .summary = "A lifting body: a flat wedge with a raised cabin, engines across the tail: shuttles, haulers",
           .fits = {{"hull", 1, 8}},
           .params = wedge_params(),
           .generate = generate_wedge});
    g.add({.id = "space:cockpit.canopy@1",
           .summary = "A pod with a glass canopy, bubble or faceted",
           .fits = {{"cockpit", 1, 8}},
           .params = canopy_params(),
           .generate = generate_canopy});
    g.add({.id = "space:wing.swept@1",
           .summary = "A swept, tapered wing with an accent tip and a fin socket",
           .fits = {{"wing", 1, 8}},
           .params = wing_params(5.0, 3.4, 0.35, 38.0, 0.07, "wing"),
           .generate = [](const nlohmann::json& j, std::uint64_t s) { return generate_wing(j, s, false); }});
    g.add({.id = "space:fin.blade@1",
           .summary = "A thin swept blade: tail and wing-tip fins",
           .fits = {{"fin", 1, 8}},
           .params = wing_params(1.4, 1.6, 0.35, 45.0, 0.06, "fin"),
           .generate = [](const nlohmann::json& j, std::uint64_t s) { return generate_wing(j, s, true); }});
    g.add({.id = "space:engine.nozzle@1",
           .summary = "A main engine: a housing, an accent ring and a bell or block nozzle with a glowing core",
           .fits = {{"engine", 1, 8}},
           .params = nozzle_params(),
           .generate = generate_nozzle});
    g.add({.id = "space:gear.strut@1",
           .summary = "A landing leg with a pad or ski",
           .fits = {{"gear", 1, 8}},
           .params = strut_params(),
           .generate = generate_strut});
    g.add({.id = "space:thruster.rcs@1",
           .summary = "A maneuvering thruster pod: belly lift jets, and nozzles up, out, fore and aft",
           .fits = {{"thruster", 1, 8}},
           .params = thruster_params(),
           .generate = generate_thruster});
    g.add({.id = "space:wing.dragonfly@1",
           .summary = "A dragonfly wing's root hub with jointed blade sockets (the ornithopter set)",
           .fits = {{"wing", 1, 8}},
           .params = dragonfly_params(),
           .generate = generate_dragonfly});
    g.add({.id = "space:blade.dragonfly@1",
           .summary = "A long, narrow dragonfly blade: membrane, spar, veins and a pterostigma",
           .fits = {{"blade", 1, 8}},
           .params = blade_params(),
           .generate = generate_blade});
}

}  // namespace

void register_ship_parts(parts::PartGenerators& generators) {
    add_all(generators);
}

const parts::PartGenerators& ship_part_generators() {
    static const parts::PartGenerators generators = [] {
        parts::PartGenerators g;
        add_all(g);
        return g;
    }();
    return generators;
}

}  // namespace veach::space
