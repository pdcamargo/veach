// veach: canonical
// The hard-surface mesher (ADR 0135 decision 2): superellipse profiles at stations, skinned into rings with creases
// at profile corners and hard stations, caps, UVs in meters (u along the spine, v around), four LODs from fewer
// profile samples and stations; mirroring; the sections' physical quantities.

#include <veach/parts/parts.hpp>

#include <veach/core/dmath.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace veach::parts {

namespace {

constexpr double pi = 3.14159265358979323846;

double power(double x, double e) {
    return x <= 0.0 ? 0.0 : dmath::pow(x, e);
}

dvec3 safe_normalize(const dvec3& v, const dvec3& fallback) {
    const double l2 = math::dot(v, v);
    return l2 > 1e-24 ? v / std::sqrt(l2) : fallback;
}

/// The superellipse's first quadrant from (1, 0) to (0, 1), unit half extents, with crease flags.
void quadrant(double n, double chamfer, std::uint32_t k, bool chamfered, std::vector<dvec2>& q, std::vector<bool>& qc) {
    const double e = 2.0 / n;
    const auto at = [&](double t) {
        return dvec2(power(dmath::cos(t), e), power(dmath::sin(t), e));
    };
    if (chamfered) {
        // The corner is cut by the line x + y = target; at t = 0 the sum is 1, at pi/4 it peaks at 2^(1 - 1/n).
        const double nn = std::max(n, 1.0);
        const double peak = dmath::pow(2.0, 1.0 - 1.0 / nn);
        const double c = std::clamp(chamfer, 0.002, 0.9);
        const double target = peak - c * (peak - 1.0);
        double lo = 0.0, hi = pi / 4.0;
        for (int i = 0; i < 48; ++i) {
            const double mid = 0.5 * (lo + hi);
            const dvec2 p = at(mid);
            (p.x + p.y < target ? lo : hi) = mid;
        }
        const double ta = 0.5 * (lo + hi);
        for (std::uint32_t j = 0; j <= k; ++j) {
            q.push_back(at(ta * static_cast<double>(j) / static_cast<double>(k)));
            qc.push_back(j == k);
        }
        // The other side of the cut, exactly the mirror across the diagonal.
        for (std::uint32_t j = 0; j <= k; ++j) {
            const dvec2 p = at(ta * static_cast<double>(k - j) / static_cast<double>(k));
            q.emplace_back(p.y, p.x);
            qc.push_back(j == 0);
        }
    } else {
        for (std::uint32_t j = 0; j <= 2 * k; ++j) {
            const double t = (pi / 2.0) * static_cast<double>(j) / static_cast<double>(2 * k);
            dvec2 p = at(t);
            if (j == 2 * k) {
                p = dvec2(0.0, 1.0);
            }
            q.push_back(p);
            qc.push_back(false);
        }
    }
    q.front() = dvec2(1.0, 0.0);
    q.back() = dvec2(0.0, 1.0);
}

struct Ring {
    std::vector<dvec3> points;
    dvec3 center{0.0};
    double perimeter = 0.0;
};

dvec3 station_point(const Station& s, const dvec2& p) {
    return s.origin + s.right * p.x + s.up * p.y;
}

std::vector<std::size_t> lod_stations(const Section& section, std::uint32_t lod) {
    std::vector<std::size_t> out;
    const std::size_t n = section.stations.size();
    const std::size_t step = std::size_t{1} << lod;
    for (std::size_t i = 0; i < n; ++i) {
        if (i == 0 || i + 1 == n || section.stations[i].crease || i % step == 0) {
            out.push_back(i);
        }
    }
    return out;
}

bool section_chamfered(const Section& section) {
    return std::ranges::any_of(section.stations, [](const Station& s) { return s.profile.chamfer > 0.0; });
}

class Builder {
public:
    std::uint32_t vertex(const dvec3& p, const dvec3& n, const dvec3& t, double sign, dvec2 uv) {
        nature::Vertex v;
        v.position = {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
        v.normal = {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
        v.tangent = {static_cast<float>(t.x), static_cast<float>(t.y), static_cast<float>(t.z),
                     sign < 0.0 ? -1.0f : 1.0f};
        v.uv = {static_cast<float>(uv.x), static_cast<float>(uv.y)};
        lod_.vertices.push_back(v);
        positions_.push_back(p);
        return static_cast<std::uint32_t>(lod_.vertices.size() - 1);
    }
    void triangle(std::uint32_t a, std::uint32_t b, std::uint32_t c, Region region) {
        const dvec3 e = math::cross(positions_[b] - positions_[a], positions_[c] - positions_[a]);
        if (math::dot(e, e) < 1e-18) {
            return;  // degenerate (a tip)
        }
        lod_.indices.insert(lod_.indices.end(), {a, b, c});
        lod_.triangle_slots.push_back(static_cast<std::uint32_t>(region));
    }
    nature::Lod take() { return std::move(lod_); }

private:
    nature::Lod lod_;
    std::vector<dvec3> positions_;
};

/// Newell's normal of a polygon (unnormalized).
dvec3 newell(const std::vector<dvec3>& p) {
    dvec3 n(0.0);
    for (std::size_t i = 0; i < p.size(); ++i) {
        const dvec3& a = p[i];
        const dvec3& b = p[(i + 1) % p.size()];
        n.x += (a.y - b.y) * (a.z + b.z);
        n.y += (a.z - b.z) * (a.x + b.x);
        n.z += (a.x - b.x) * (a.y + b.y);
    }
    return n;
}

void cap(Builder& b, const Ring& ring, const Station& st, const dvec3& away, Region region) {
    if (ring.perimeter < 1e-6) {
        return;
    }
    dvec3 n = newell(ring.points);
    if (math::dot(n, n) < 1e-18) {
        return;
    }
    n = math::normalize(n);
    const bool flip = math::dot(n, away) < 0.0;
    if (flip) {
        n = -n;
    }
    const dvec3 t = safe_normalize(st.right, dvec3(1.0, 0.0, 0.0));
    const auto uv = [&](const dvec3& p) {
        return dvec2(math::dot(p - ring.center, st.right), math::dot(p - ring.center, st.up));
    };
    const std::uint32_t c = b.vertex(ring.center, n, t, 1.0, uv(ring.center));
    std::vector<std::uint32_t> ids;
    for (const dvec3& p : ring.points) {
        ids.push_back(b.vertex(p, n, t, 1.0, uv(p)));
    }
    const std::size_t m = ids.size();
    for (std::size_t j = 0; j < m; ++j) {
        const std::uint32_t a = ids[j];
        const std::uint32_t d = ids[(j + 1) % m];
        // Newell's normal follows the ring's order: unflipped, (c, a, d) faces n.
        if (flip) {
            b.triangle(c, d, a, region);
        } else {
            b.triangle(c, a, d, region);
        }
    }
}

Result<> mesh_section(Builder& b, const Section& section, std::uint32_t lod) {
    if (section.stations.size() < 2) {
        return make_error(ErrorCode::parts_invalid_part,
                          std::format("section '{}' has {} stations", section.name, section.stations.size()),
                          "A section needs at least two stations to loft between.");
    }
    const std::vector<std::size_t> picked = lod_stations(section, lod);
    const bool chamfered = section_chamfered(section);
    const std::uint32_t k = lod_profile_samples.at(lod);
    // Creases around come from the middle station's profile, so every ring has the same structure.
    const Station& mid = section.stations[section.stations.size() / 2];
    const ProfileRing reference = sample_profile(mid.profile, k, chamfered);
    const std::size_t count = reference.points.size();
    std::vector<Ring> rings;
    for (const std::size_t i : picked) {
        const Station& st = section.stations[i];
        const ProfileRing pr = sample_profile(st.profile, k, chamfered);
        Ring r;
        for (const dvec2& p : pr.points) {
            r.points.push_back(station_point(st, p));
        }
        for (const dvec3& p : r.points) {
            r.center += p;
        }
        r.center /= static_cast<double>(r.points.size());
        for (std::size_t j = 0; j < r.points.size(); ++j) {
            r.perimeter += math::length(r.points[(j + 1) % r.points.size()] - r.points[j]);
        }
        rings.push_back(std::move(r));
    }
    const std::size_t s_count = rings.size();
    // Orientation: n = cross(along, around) must point away from the ring's center.
    double orient_sum = 0.0;
    {
        const std::size_t im = s_count / 2;
        const std::size_t i0 = im == 0 ? 0 : im - 1;
        const std::size_t i1 = std::min(im + 1, s_count - 1);
        for (std::size_t j = 0; j < count; ++j) {
            const dvec3 da = rings[im].points[(j + 1) % count] - rings[im].points[(j + count - 1) % count];
            const dvec3 ds = rings[i1].points[j] - rings[i0].points[j];
            orient_sum += math::dot(math::cross(ds, da), rings[im].points[j] - rings[im].center);
        }
    }
    const double orient = (orient_sum < 0.0 ? -1.0 : 1.0) * (section.inward ? -1.0 : 1.0);
    // u: distance along the spine through the ring centers.
    std::vector<double> u(s_count, 0.0);
    for (std::size_t i = 1; i < s_count; ++i) {
        u[i] = u[i - 1] + math::length(rings[i].center - rings[i - 1].center);
    }
    // v: distance around the ring from point 0, as a share of the ring's perimeter times the middle ring's: seams
    // around stay on the same profile points from end to end instead of spiraling where a section tapers.
    std::vector<std::vector<double>> v(s_count, std::vector<double>(count + 1, 0.0));
    const double girth = std::max(rings[s_count / 2].perimeter, 1e-9);
    for (std::size_t i = 0; i < s_count; ++i) {
        for (std::size_t j = 1; j <= count; ++j) {
            v[i][j] = v[i][j - 1] + math::length(rings[i].points[j % count] - rings[i].points[j - 1]);
        }
        const double scale = v[i][count] > 1e-9 ? girth / v[i][count] : 0.0;
        for (std::size_t j = 1; j <= count; ++j) {
            v[i][j] = scale > 0.0 ? v[i][j] * scale : girth * static_cast<double>(j) / static_cast<double>(count);
        }
    }
    // Runs: around (between creases), along (between hard stations).
    std::vector<std::size_t> creases;
    for (std::size_t j = 0; j < count; ++j) {
        if (reference.crease[j]) {
            creases.push_back(j);
        }
    }
    std::vector<std::pair<std::size_t, std::size_t>> around;  // [first, last] column, last may exceed count
    if (creases.empty()) {
        around.emplace_back(0, count);
    } else {
        for (std::size_t c = 0; c < creases.size(); ++c) {
            const std::size_t a = creases[c];
            const std::size_t z = c + 1 < creases.size() ? creases[c + 1] : creases[0] + count;
            around.emplace_back(a, z);
        }
    }
    std::vector<std::pair<std::size_t, std::size_t>> along;
    {
        std::size_t start = 0;
        for (std::size_t i = 1; i < s_count; ++i) {
            if (section.stations[picked[i]].crease && i + 1 < s_count) {
                along.emplace_back(start, i);
                start = i;
            }
        }
        along.emplace_back(start, s_count - 1);
    }
    const auto point = [&](std::size_t i, std::size_t col) {
        return rings[i].points[col % count];
    };
    for (const auto& [s0, s1] : along) {
        for (const auto& [c0, c1] : around) {
            const std::size_t rows = s1 - s0 + 1;
            const std::size_t cols = c1 - c0 + 1;
            std::vector<dvec3> normals(rows * cols, dvec3(0.0));
            std::vector<dvec3> tangents(rows * cols, dvec3(0.0));
            std::vector<double> signs(rows * cols, 1.0);
            std::vector<bool> ok(rows * cols, false);
            for (std::size_t r = 0; r < rows; ++r) {
                const std::size_t i = s0 + r;
                const std::size_t ip = r == 0 ? i : i - 1;
                const std::size_t in = r + 1 == rows ? i : i + 1;
                for (std::size_t c = 0; c < cols; ++c) {
                    const std::size_t col = c0 + c;
                    const std::size_t cp = c == 0 ? col : col - 1;
                    const std::size_t cn = c + 1 == cols ? col : col + 1;
                    const dvec3 da = point(i, cn) - point(i, cp);
                    const dvec3 ds = point(in, col) - point(ip, col);
                    const dvec3 n = math::cross(ds, da) * orient;
                    const std::size_t at = r * cols + c;
                    if (math::dot(n, n) > 1e-20) {
                        normals[at] = math::normalize(n);
                        ok[at] = true;
                    }
                    tangents[at] = safe_normalize(ds, safe_normalize(math::cross(da, n), dvec3(0.0, 0.0, 1.0)));
                    signs[at] = math::dot(math::cross(normals[at], tangents[at]), da) * orient >= 0.0 ? 1.0 : -1.0;
                }
            }
            // Degenerate rows (a tip): the nearest good normal along the spine.
            for (std::size_t c = 0; c < cols; ++c) {
                for (std::size_t r = 0; r < rows; ++r) {
                    if (ok[r * cols + c]) {
                        continue;
                    }
                    for (std::size_t d = 1; d < rows; ++d) {
                        if (r + d < rows && ok[(r + d) * cols + c]) {
                            normals[r * cols + c] = normals[(r + d) * cols + c];
                            break;
                        }
                        if (r >= d && ok[(r - d) * cols + c]) {
                            normals[r * cols + c] = normals[(r - d) * cols + c];
                            break;
                        }
                    }
                }
            }
            std::vector<std::uint32_t> ids(rows * cols);
            for (std::size_t r = 0; r < rows; ++r) {
                for (std::size_t c = 0; c < cols; ++c) {
                    const std::size_t i = s0 + r;
                    const std::size_t col = c0 + c;
                    const double vv = col <= count ? v[i][col] : v[i][count] + v[i][col - count];
                    const std::size_t at = r * cols + c;
                    ids[at] = b.vertex(point(i, col), normals[at], tangents[at], signs[at], dvec2(u[i], vv));
                }
            }
            for (std::size_t r = 0; r + 1 < rows; ++r) {
                for (std::size_t c = 0; c + 1 < cols; ++c) {
                    const std::uint32_t a = ids[r * cols + c];
                    const std::uint32_t bb = ids[(r + 1) * cols + c];
                    const std::uint32_t cc = ids[r * cols + c + 1];
                    const std::uint32_t d = ids[(r + 1) * cols + c + 1];
                    if (orient > 0.0) {
                        b.triangle(a, bb, cc, section.region);
                        b.triangle(bb, d, cc, section.region);
                    } else {
                        b.triangle(a, cc, bb, section.region);
                        b.triangle(bb, cc, d, section.region);
                    }
                }
            }
        }
    }
    if (section.cap_start && !section.inward) {
        cap(b, rings.front(), section.stations[picked.front()], rings.front().center - rings[1].center,
            section.cap_region);
    }
    if (section.cap_end && !section.inward) {
        cap(b, rings.back(), section.stations[picked.back()], rings.back().center - rings[s_count - 2].center,
            section.cap_region);
    }
    return {};
}

}  // namespace

ProfileRing sample_profile(const Profile& profile, std::uint32_t k, bool chamfered) {
    const double n = std::clamp(profile.exponent, 0.6, 20.0);
    std::vector<dvec2> q;
    std::vector<bool> qc;
    quadrant(n, profile.chamfer, std::max(k, 1u), chamfered, q, qc);
    ProfileRing ring;
    const std::size_t len = q.size();
    const auto push = [&](dvec2 p, bool crease) {
        ring.points.push_back(p);
        ring.crease.push_back(crease);
    };
    for (std::size_t i = 0; i + 1 < len; ++i) {
        push(q[i], qc[i]);
    }
    for (std::size_t i = len - 1; i >= 1; --i) {
        push(dvec2(-q[i].x, q[i].y), qc[i]);
    }
    for (std::size_t i = 0; i + 1 < len; ++i) {
        push(dvec2(-q[i].x, -q[i].y), qc[i]);
    }
    for (std::size_t i = len - 1; i >= 1; --i) {
        push(dvec2(q[i].x, -q[i].y), qc[i]);
    }
    if (n < 1.6) {
        // Pointed ends (lens wings, blades): sharp.
        for (const std::size_t i : {std::size_t{0}, len - 1, 2 * (len - 1), 3 * (len - 1)}) {
            ring.crease[i] = true;
        }
    }
    for (dvec2& p : ring.points) {
        const double t = 0.5 * (p.y + 1.0);
        p.x *= profile.bottom_scale + (profile.top_scale - profile.bottom_scale) * t;
        p.x = p.x * profile.half_width + profile.offset_x;
        p.y = p.y * profile.half_height + profile.offset_y;
    }
    if (n >= 6.0 && !chamfered) {
        // Boxy profiles turn their corners within a sample or two: crease where the outline turns sharply.
        const std::size_t m = ring.points.size();
        for (std::size_t i = 0; i < m; ++i) {
            const dvec2 a = ring.points[(i + m - 1) % m];
            const dvec2 b = ring.points[i];
            const dvec2 c = ring.points[(i + 1) % m];
            const dvec2 d0 = b - a;
            const dvec2 d1 = c - b;
            const double l = std::sqrt(math::dot(d0, d0) * math::dot(d1, d1));
            if (l > 1e-18 && math::dot(d0, d1) < 0.8 * l) {
                ring.crease[i] = true;
            }
        }
    }
    return ring;
}

double profile_area(const Profile& profile) {
    const ProfileRing r = sample_profile(profile, 16, profile.chamfer > 0.0);
    double a = 0.0;
    for (std::size_t i = 0; i < r.points.size(); ++i) {
        const dvec2& p = r.points[i];
        const dvec2& q = r.points[(i + 1) % r.points.size()];
        a += p.x * q.y - q.x * p.y;
    }
    return std::abs(0.5 * a);
}

std::vector<dvec3> section_points(const Section& section, std::uint32_t lod) {
    std::vector<dvec3> out;
    const bool chamfered = section_chamfered(section);
    for (const std::size_t i : lod_stations(section, lod)) {
        const Station& st = section.stations[i];
        for (const dvec2& p : sample_profile(st.profile, lod_profile_samples.at(lod), chamfered).points) {
            out.push_back(station_point(st, p));
        }
    }
    return out;
}

Result<nature::Model> mesh_part(const Part& part, std::string generator) {
    nature::Model model;
    model.generator = std::move(generator);
    model.materials = placeholder_materials();  // drawn with the host's paint_materials
    for (std::uint32_t lod = 0; lod < 4; ++lod) {
        Builder b;
        for (const Section& s : part.sections) {
            if (lod > s.max_lod) {
                continue;
            }
            if (auto ok = mesh_section(b, s, lod); !ok) {
                return std::unexpected(ok.error());
            }
        }
        nature::Lod l = b.take();
        l.min_screen = lod_min_screen.at(lod);
        model.lods.push_back(std::move(l));
    }
    std::array<float, 3> lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (const nature::Lod& l : model.lods) {
        for (const nature::Vertex& v : l.vertices) {
            for (std::size_t a = 0; a < 3; ++a) {
                lo[a] = std::min(lo[a], v.position[a]);
                hi[a] = std::max(hi[a], v.position[a]);
            }
        }
    }
    if (lo[0] > hi[0]) {
        lo = hi = {0.0f, 0.0f, 0.0f};
    }
    model.bounds_min = lo;
    model.bounds_max = hi;
    return model;
}

nature::Model mirror_model(const nature::Model& model) {
    nature::Model out = model;
    for (nature::Lod& lod : out.lods) {
        for (nature::Vertex& v : lod.vertices) {
            v.position[0] = -v.position[0];
            v.normal[0] = -v.normal[0];
            v.tangent[0] = -v.tangent[0];
            v.tangent[3] = -v.tangent[3];
        }
        for (std::size_t t = 0; t + 2 < lod.indices.size(); t += 3) {
            std::swap(lod.indices[t + 1], lod.indices[t + 2]);
        }
    }
    out.bounds_min[0] = -model.bounds_max[0];
    out.bounds_max[0] = -model.bounds_min[0];
    return out;
}

namespace {

/// Adds a body of mass m centered at c with inertia `local` (about c, in axes r, u, f) to the running sums.
struct Accumulator {
    double mass = 0.0;
    dvec3 moment{0.0};
    std::vector<std::tuple<double, dvec3, dmat3>> bodies;
    void add(double m, const dvec3& c, const dmat3& inertia) {
        if (m <= 0.0) {
            return;
        }
        mass += m;
        moment += c * m;
        bodies.emplace_back(m, c, inertia);
    }
};

}  // namespace

Physical section_physics(const std::vector<Section>& sections) {
    Physical out;
    Accumulator acc;
    for (const Section& s : sections) {
        if (s.density <= 0.0) {
            continue;  // trim and greebles: no mass, no volume
        }
        for (std::size_t i = 0; i + 1 < s.stations.size(); ++i) {
            const Station& a = s.stations[i];
            const Station& b = s.stations[i + 1];
            const double a0 = profile_area(a.profile);
            const double a1 = profile_area(b.profile);
            const dvec3 c0 = a.origin + a.right * a.profile.offset_x + a.up * a.profile.offset_y;
            const dvec3 c1 = b.origin + b.right * b.profile.offset_x + b.up * b.profile.offset_y;
            const double len = math::length(c1 - c0);
            const double g = std::sqrt(a0 * a1);
            const double volume = len * (a0 + a1 + g) / 3.0;
            out.volume_m3 += volume;
            if (volume <= 0.0) {
                continue;
            }
            const double m = volume * s.density;
            const double denom = 4.0 * (a0 + g + a1);
            const double t = denom > 0.0 ? (a0 + 2.0 * g + 3.0 * a1) / denom : 0.5;
            const dvec3 c = c0 + (c1 - c0) * t;
            // A box of the mean half extents along the segment.
            const double hx = 0.5 * (a.profile.half_width + b.profile.half_width);
            const double hy = 0.5 * (a.profile.half_height + b.profile.half_height);
            const double hz = 0.5 * len;
            const dvec3 f = safe_normalize(c1 - c0, safe_normalize(math::cross(a.right, a.up), dvec3(0.0, 0.0, 1.0)));
            const dvec3 r = safe_normalize(a.right - f * math::dot(a.right, f), dvec3(1.0, 0.0, 0.0));
            const dvec3 u = math::cross(f, r);
            const dmat3 axes(r, u, f);
            const dmat3 local(dvec3(m * (hy * hy + hz * hz) / 3.0, 0.0, 0.0),
                              dvec3(0.0, m * (hx * hx + hz * hz) / 3.0, 0.0),
                              dvec3(0.0, 0.0, m * (hx * hx + hy * hy) / 3.0));
            acc.add(m, c, axes * local * math::transpose(axes));
        }
    }
    out.mass_kg = acc.mass;
    if (acc.mass > 0.0) {
        out.center_of_mass = acc.moment / acc.mass;
        dmat3 total(0.0);
        for (const auto& [m, c, inertia] : acc.bodies) {
            const dvec3 d = c - out.center_of_mass;
            const dmat3 shift = dmat3(math::dot(d, d)) - math::outerProduct(d, d);
            total += inertia + shift * m;
        }
        out.inertia = {total[0][0], total[1][1], total[2][2], total[1][0], total[2][0], total[2][1]};
    }
    return out;
}

dmat3 socket_basis(const Socket& socket) {
    const dvec3 z = safe_normalize(socket.out, dvec3(0.0, 0.0, 1.0));
    const dvec3 x = safe_normalize(math::cross(socket.up, z), math::cross(dvec3(0.0, 1.0, 0.0), z));
    const dvec3 y = math::cross(z, x);
    return dmat3(x, y, z);
}

Socket mirror_socket(const Socket& socket, std::string name) {
    Socket s = socket;
    s.name = std::move(name);
    s.mirror = socket.name;
    s.origin.x = -s.origin.x;
    s.out.x = -s.out.x;
    s.up.x = -s.up.x;
    s.envelope.min.x = -socket.envelope.max.x;
    s.envelope.max.x = -socket.envelope.min.x;
    return s;
}

}  // namespace veach::parts
