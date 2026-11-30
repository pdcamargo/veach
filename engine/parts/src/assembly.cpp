// veach: canonical
// Assemblies (veach/parts/parts.hpp): the socket tree, mirrored twins, fit and overlap checks with fixes, the
// aggregate physics, the part cache and part hashes.

#include <veach/parts/parts.hpp>

#include <veach/core/hash.hpp>
#include <veach/core/suggest.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>

namespace veach::parts {

namespace {

constexpr double overlap_tolerance_m = 0.05;
constexpr double envelope_tolerance_m = 0.1;

dvec3 mirror_x(const dvec3& p) {
    return {-p.x, p.y, p.z};
}

std::size_t depth(std::string_view slot) {
    return static_cast<std::size_t>(std::ranges::count(slot, '/'));
}

std::string parent_of(std::string_view slot) {
    const auto at = slot.rfind('/');
    return at == std::string_view::npos ? std::string() : std::string(slot.substr(0, at));
}

std::string leaf_of(std::string_view slot) {
    const auto at = slot.rfind('/');
    return std::string(at == std::string_view::npos ? slot : slot.substr(at + 1));
}

std::string join(const std::string& parent, const std::string& name) {
    return parent.empty() ? name : parent + "/" + name;
}

/// A placed part's sockets as its parent sees them (mirrored with the part).
std::vector<Socket> sockets_of(const PlacedPart& p) {
    std::vector<Socket> out;
    for (const Socket& s : p.part->part.sockets) {
        if (p.mirrored) {
            Socket m = mirror_socket(s, s.name);
            m.mirror = s.mirror;
            out.push_back(std::move(m));
        } else {
            out.push_back(s);
        }
    }
    return out;
}

bool fits(const Generator& g, const Socket& s) {
    return std::ranges::any_of(
        g.fits, [&](const Fit& f) { return f.kind == s.kind && s.size >= f.min_size && s.size <= f.max_size; });
}

std::string fitting(const PartGenerators& generators, const Socket& s) {
    std::string list;
    for (const std::string& id : generators.ids()) {
        if (fits(*generators.find(id), s)) {
            list += (list.empty() ? "" : ", ") + id;
        }
    }
    return list.empty() ? "none registered" : list;
}

bool ancestor(const std::string& a, const std::string& b) {
    // a is an ancestor of b (the root, "", is everyone's).
    return a.empty() || (b.size() > a.size() && b.starts_with(a) && b[a.size()] == '/');
}

std::uint64_t bits(double d) {
    return std::bit_cast<std::uint64_t>(d);
}

std::uint64_t mix(std::uint64_t h, const dvec3& v) {
    return hash(h, bits(v.x), bits(v.y), bits(v.z));
}

}  // namespace

dvec3 PlacedPart::to_root(const dvec3& p) const {
    return origin + basis * (mirrored ? mirror_x(p) : p);
}

const PlacedPart* Assembled::find(std::string_view slot) const {
    for (const PlacedPart& p : parts) {
        if (p.slot == slot) {
            return &p;
        }
    }
    return nullptr;
}

Result<std::shared_ptr<const GeneratedPart>> PartCache::get(const PartGenerators& generators, const PartSpec& spec,
                                                            bool* hit) {
    auto resolved = generators.resolve(spec.generator, spec.params);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }
    const std::uint64_t key = part_key(spec.generator, *resolved, spec.seed);
    const std::scoped_lock lock(mutex_);
    if (const auto it = parts_.find(key); it != parts_.end()) {
        if (hit != nullptr) {
            *hit = true;
        }
        return it->second;
    }
    auto made = generators.make(spec.generator, spec.params, spec.seed);
    if (!made) {
        return std::unexpected(made.error());
    }
    auto part = std::make_shared<const GeneratedPart>(std::move(*made));
    parts_[key] = part;
    if (hit != nullptr) {
        *hit = false;
    }
    return part;
}

std::size_t PartCache::size() const {
    const std::scoped_lock lock(mutex_);
    return parts_.size();
}

void PartCache::clear() {
    const std::scoped_lock lock(mutex_);
    parts_.clear();
}

double overlap_depth(const std::vector<dvec3>& a, const std::vector<dvec3>& b) {
    static const std::array<dvec3, 13> axes = [] {
        std::array<dvec3, 13> v{dvec3(1, 0, 0),  dvec3(0, 1, 0),  dvec3(0, 0, 1), dvec3(1, 1, 0),  dvec3(1, -1, 0),
                                dvec3(1, 0, 1),  dvec3(1, 0, -1), dvec3(0, 1, 1), dvec3(0, 1, -1), dvec3(1, 1, 1),
                                dvec3(1, 1, -1), dvec3(1, -1, 1), dvec3(-1, 1, 1)};
        for (dvec3& x : v) {
            x /= std::sqrt(math::dot(x, x));
        }
        return v;
    }();
    if (a.empty() || b.empty()) {
        return -1.0;
    }
    double depth = 1e300;
    for (const dvec3& axis : axes) {
        double a0 = 1e300, a1 = -1e300, b0 = 1e300, b1 = -1e300;
        for (const dvec3& p : a) {
            const double d = math::dot(p, axis);
            a0 = std::min(a0, d);
            a1 = std::max(a1, d);
        }
        for (const dvec3& p : b) {
            const double d = math::dot(p, axis);
            b0 = std::min(b0, d);
            b1 = std::max(b1, d);
        }
        depth = std::min(depth, std::min(a1, b1) - std::max(a0, b0));
    }
    return depth;
}

Result<Assembled> assemble(const PartGenerators& generators, PartCache& cache, const AssemblySpec& spec) {
    Assembled out;
    bool hit = false;
    auto root = cache.get(generators, spec.root, &hit);
    if (!root) {
        return std::unexpected(root.error());
    }
    (hit ? out.cache_hits : out.generated) += 1;
    out.parts.push_back(PlacedPart{.slot = "", .parent = "", .part = *root});

    // Parents before children; record order otherwise.
    std::vector<const SlotSpec*> order;
    for (const SlotSpec& s : spec.slots) {
        order.push_back(&s);
    }
    std::ranges::stable_sort(order,
                             [](const SlotSpec* a, const SlotSpec* b) { return depth(a->slot) < depth(b->slot); });

    std::map<std::string, std::size_t> placed{{"", 0}};
    std::map<std::string, std::string> mirror_of;  // a mirrored slot to the slot it reflects
    std::map<std::string, const SlotSpec*> by_slot;
    for (const SlotSpec* s : order) {
        if (!by_slot.emplace(s->slot, s).second) {
            out.errors.push_back(Error{ErrorCode::parts_unknown_socket,
                                       std::format("slot '{}' is filled twice", s->slot), "Keep one entry per slot."});
        }
    }
    for (const SlotSpec* s : order) {
        if (placed.contains(s->slot)) {
            continue;
        }
        const std::string parent_slot = parent_of(s->slot);
        const auto parent_it = placed.find(parent_slot);
        if (parent_it == placed.end()) {
            out.errors.push_back(
                Error{ErrorCode::parts_unknown_socket,
                      std::format("slot '{}' hangs from '{}', which holds no part", s->slot, parent_slot),
                      std::format("Fill '{}' first, or remove '{}'.", parent_slot, s->slot)});
            continue;
        }
        const PlacedPart parent = out.parts[parent_it->second];
        const std::vector<Socket> sockets = sockets_of(parent);
        const std::string leaf = leaf_of(s->slot);
        const auto socket_it = std::ranges::find_if(sockets, [&](const Socket& k) { return k.name == leaf; });
        if (socket_it == sockets.end()) {
            std::vector<std::string> names;
            for (const Socket& k : sockets) {
                names.push_back(join(parent_slot, k.name));
            }
            out.errors.push_back(
                Error{ErrorCode::parts_unknown_socket,
                      std::format("'{}' has no socket '{}' ({})", parent_slot.empty() ? "the root" : parent_slot, leaf,
                                  parent.part->generator),
                      did_you_mean(s->slot, names)});
            continue;
        }
        const Socket& socket = *socket_it;
        PlacedPart p{.slot = s->slot, .parent = parent_slot};
        if (!s->part) {
            // A mirrored twin: the same part, reflected.
            const auto twin = placed.find(s->mirror);
            if (s->mirror.empty() || twin == placed.end()) {
                out.errors.push_back(Error{
                    ErrorCode::parts_missing_part,
                    std::format("slot '{}' mirrors '{}', which holds no part", s->slot, s->mirror),
                    socket.mirror.empty() ? std::format("Give '{}' a part of its own.", s->slot)
                                          : std::format("Fill '{}' and mirror it.", join(parent_slot, socket.mirror))});
                continue;
            }
            const PlacedPart& t = out.parts[twin->second];
            // The twin socket on the same parent, or the same socket on the parent's own twin (wing.r/tip mirrors
            // wing.l/tip).
            const bool same_parent = parent_of(s->mirror) == parent_slot && leaf_of(s->mirror) == socket.mirror;
            const auto parent_twin = mirror_of.find(parent_slot);
            const bool twin_parents =
                leaf_of(s->mirror) == leaf &&
                ((parent_twin != mirror_of.end() && parent_twin->second == parent_of(s->mirror)) ||
                 (mirror_of.contains(parent_of(s->mirror)) && mirror_of.at(parent_of(s->mirror)) == parent_slot));
            if (!same_parent && !twin_parents) {
                out.errors.push_back(Error{
                    ErrorCode::parts_socket_mismatch,
                    std::format("slot '{}' mirrors '{}', but its socket's twin is '{}'", s->slot, s->mirror,
                                socket.mirror.empty() ? "none" : join(parent_slot, socket.mirror)),
                    socket.mirror.empty() ? std::format("Give '{}' a part of its own.", s->slot)
                                          : std::format("Mirror '{}' instead.", join(parent_slot, socket.mirror))});
                continue;
            }
            p.part = t.part;
            p.mirrored = !t.mirrored;
            ++out.cache_hits;
            mirror_of[s->slot] = s->mirror;
        } else {
            const Generator* g = generators.find(s->part->generator);
            if (g == nullptr) {
                out.errors.push_back(
                    Error{ErrorCode::parts_unknown_generator,
                          std::format("slot '{}': no part generator '{}'", s->slot, s->part->generator),
                          did_you_mean(s->part->generator, generators.ids())});
                continue;
            }
            if (!fits(*g, socket)) {
                std::string sizes;
                for (const Fit& f : g->fits) {
                    sizes += std::format("{}{} {}..{}", sizes.empty() ? "" : ", ", f.kind, f.min_size, f.max_size);
                }
                out.errors.push_back(Error{ErrorCode::parts_socket_mismatch,
                                           std::format("slot '{}' is a {} socket of size {}; {} fits {}", s->slot,
                                                       socket.kind, socket.size, g->id, sizes),
                                           std::format("Fit a part made for {} size {}: {}.", socket.kind, socket.size,
                                                       fitting(generators, socket))});
                continue;
            }
            PartSpec ps = *s->part;
            if (!ps.params.is_object()) {
                ps.params = nlohmann::json::object();
            }
            if (const auto size = ps.params.find("size"); size != ps.params.end() && size->is_number()) {
                if (size->get<double>() != static_cast<double>(socket.size)) {
                    out.errors.push_back(Error{ErrorCode::parts_socket_mismatch,
                                               std::format("slot '{}': this {} is size {}; the socket takes size {}",
                                                           s->slot, socket.kind, size->dump(), socket.size),
                                               std::format("Fit a size {} part, or move this one to a size {} socket.",
                                                           socket.size, size->dump())});
                    continue;
                }
            } else {
                ps.params["size"] = socket.size;
            }
            if (!socket.mirror.empty() && !socket.asymmetric_allowed) {
                const std::string twin = join(parent_slot, socket.mirror);
                const auto other = by_slot.find(twin);
                if (other != by_slot.end() && other->second->part && twin < s->slot) {
                    out.errors.push_back(Error{
                        ErrorCode::parts_socket_mismatch,
                        std::format("slot '{}' has a part of its own, but its socket mirrors '{}'", s->slot, twin),
                        std::format(R"(This socket pair is symmetric: write {{"slot": "{}", "mirror": "{}"}}.)",
                                    s->slot, twin)});
                    continue;
                }
            }
            auto part = cache.get(generators, ps, &hit);
            if (!part) {
                Error e = part.error();
                e.message = std::format("slot '{}': {}", s->slot, e.message);
                out.errors.push_back(std::move(e));
                continue;
            }
            (hit ? out.cache_hits : out.generated) += 1;
            p.part = *part;
        }
        // sockets_of() already reflected the socket into a mirrored parent's space, where its frame is a rotation.
        p.origin = parent.origin + parent.basis * socket.origin;
        p.basis = parent.basis * socket_basis(socket);
        p.joint = socket.joint;
        // Envelope: the part's bounds in socket space.
        const nature::Model& m = p.part->model;
        dvec3 lo(m.bounds_min[0], m.bounds_min[1], m.bounds_min[2]);
        dvec3 hi(m.bounds_max[0], m.bounds_max[1], m.bounds_max[2]);
        if (p.mirrored) {
            const double x0 = -hi.x;
            hi.x = -lo.x;
            lo.x = x0;
        }
        const Envelope& env = socket.envelope;
        const double over = std::max({env.min.x - lo.x, env.min.y - lo.y, env.min.z - lo.z, hi.x - env.max.x,
                                      hi.y - env.max.y, hi.z - env.max.z});
        if (over > envelope_tolerance_m) {
            out.warnings.push_back(std::format("'{}' ({}) reaches {:.2f} m outside its socket's envelope", s->slot,
                                               p.part->generator, over));
        }
        placed[s->slot] = out.parts.size();
        out.parts.push_back(std::move(p));
    }

    // Sockets: filled, open, required.
    for (const PlacedPart& p : out.parts) {
        for (const Socket& s : sockets_of(p)) {
            PlacedSocket ps;
            ps.slot = join(p.slot, s.name);
            ps.kind = s.kind;
            ps.size = s.size;
            ps.required = s.required;
            ps.filled = placed.contains(ps.slot);
            ps.origin = p.origin + p.basis * s.origin;
            ps.basis = p.basis * socket_basis(s);
            if (s.required && !ps.filled) {
                out.errors.push_back(
                    Error{ErrorCode::parts_missing_part,
                          std::format("the required {} socket '{}' (size {}) is empty", s.kind, ps.slot, s.size),
                          std::format("Fit a part made for {} sockets: {}.", s.kind, fitting(generators, s))});
            }
            if (!ps.filled && !s.mirror.empty() && placed.contains(join(p.slot, s.mirror))) {
                out.warnings.push_back(
                    std::format(R"('{}' is empty but its twin '{}' is filled: add {{"slot": "{}", "mirror": "{}"}})",
                                ps.slot, join(p.slot, s.mirror), ps.slot, join(p.slot, s.mirror)));
            }
            out.sockets.push_back(std::move(ps));
        }
    }

    // Overlaps between parts that do not hang from one another.
    std::vector<std::vector<std::vector<dvec3>>> hulls(out.parts.size());
    for (std::size_t i = 0; i < out.parts.size(); ++i) {
        for (const auto& h : out.parts[i].part->hulls) {
            std::vector<dvec3> pts;
            pts.reserve(h.size());
            for (const dvec3& q : h) {
                pts.push_back(out.parts[i].to_root(q));
            }
            hulls[i].push_back(std::move(pts));
        }
    }
    for (std::size_t i = 1; i < out.parts.size(); ++i) {
        for (std::size_t j = i + 1; j < out.parts.size(); ++j) {
            const PlacedPart& a = out.parts[i];
            const PlacedPart& b = out.parts[j];
            if (ancestor(a.slot, b.slot) || ancestor(b.slot, a.slot)) {
                continue;
            }
            double worst = -1.0;
            for (const auto& ha : hulls[i]) {
                for (const auto& hb : hulls[j]) {
                    worst = std::max(worst, overlap_depth(ha, hb));
                }
            }
            if (worst > overlap_tolerance_m) {
                out.errors.push_back(Error{
                    ErrorCode::parts_part_overlap,
                    std::format("'{}' ({}) and '{}' ({}) overlap by {:.2f} m", a.slot, a.part->generator, b.slot,
                                b.part->generator, worst),
                    std::format("Make one of them smaller (its length, span or radius), or leave one socket empty.")});
            }
        }
    }
    return out;
}

Physical aggregate(const Assembled& assembly, std::span<const double> mass_scale) {
    Physical out;
    struct Body {
        double m;
        dvec3 c;
        dmat3 inertia;
    };
    std::vector<Body> bodies;
    dvec3 moment(0.0);
    for (std::size_t i = 0; i < assembly.parts.size(); ++i) {
        const PlacedPart& p = assembly.parts[i];
        const Physical& ph = p.part->part.physical;
        if (ph.mass_kg <= 0.0) {
            continue;
        }
        const double k = i < mass_scale.size() ? mass_scale[i] : 1.0;
        const auto& t = ph.inertia;
        dmat3 local(dvec3(t[0] * k, t[3] * k, t[4] * k), dvec3(t[3] * k, t[1] * k, t[5] * k),
                    dvec3(t[4] * k, t[5] * k, t[2] * k));
        if (p.mirrored) {
            const dmat3 m(dvec3(-1.0, 0.0, 0.0), dvec3(0.0, 1.0, 0.0), dvec3(0.0, 0.0, 1.0));
            local = m * local * m;
        }
        const dmat3 rotated = p.basis * local * math::transpose(p.basis);
        const dvec3 c = p.to_root(ph.center_of_mass);
        const double mass = ph.mass_kg * k;
        bodies.push_back({mass, c, rotated});
        out.mass_kg += mass;
        out.volume_m3 += ph.volume_m3;
        moment += c * mass;
    }
    if (out.mass_kg > 0.0) {
        out.center_of_mass = moment / out.mass_kg;
        dmat3 total(0.0);
        for (const Body& b : bodies) {
            const dvec3 d = b.c - out.center_of_mass;
            total += b.inertia + (dmat3(math::dot(d, d)) - math::outerProduct(d, d)) * b.m;
        }
        out.inertia = {total[0][0], total[1][1], total[2][2], total[1][0], total[2][0], total[2][1]};
    }
    return out;
}

std::uint64_t part_hash(const GeneratedPart& part) {
    std::uint64_t h = hash(nature::model_hash(part.model), part.key);
    for (const Socket& s : part.part.sockets) {
        h = hash(h, hash_id(s.name), hash_id(s.kind), s.size, s.required ? 1u : 0u, hash_id(s.mirror));
        h = mix(mix(mix(h, s.origin), s.out), s.up);
        h = mix(mix(h, s.envelope.min), s.envelope.max);
        h = hash(h, bits(s.collar_radius));
        if (s.joint) {
            h = mix(mix(hash(h, hash_id(s.joint->role)), s.joint->axis), s.joint->axis2);
            h = hash(h, bits(s.joint->min_deg), bits(s.joint->max_deg), bits(s.joint->min2_deg),
                     bits(s.joint->max2_deg));
        }
    }
    for (const auto& hull : part.hulls) {
        h = hash(h, hull.size());
        for (const dvec3& p : hull) {
            h = mix(h, p);
        }
    }
    const Physical& ph = part.part.physical;
    h = hash(h, bits(ph.mass_kg), bits(ph.volume_m3), bits(ph.nozzle_area_m2), bits(ph.planform_area_m2),
             bits(ph.span_m), bits(ph.frontal_area_m2));
    h = mix(mix(h, ph.center_of_mass), ph.thrust_axis);
    for (const double v : ph.inertia) {
        h = hash(h, bits(v));
    }
    h = hash(h, bits(ph.hold_volume_m3), bits(ph.tank_volume_m3), ph.seat ? 1u : 0u, ph.boarding ? 1u : 0u);
    if (ph.seat) {
        h = mix(h, *ph.seat);
    }
    if (ph.boarding) {
        h = mix(h, *ph.boarding);
    }
    for (const dvec3& c : ph.contacts) {
        h = mix(h, c);
    }
    for (const Nozzle& n : ph.nozzles) {
        h = mix(mix(h, n.origin), n.push);
        h = hash(h, bits(n.area_m2), n.main ? 1u : 0u);
    }
    return h;
}

}  // namespace veach::parts
