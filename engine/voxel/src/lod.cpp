// Octree LOD selection (lod.hpp), promoted from spike SP-09 (docs/research/spikes/sp-09-descent.md).

#include <veach/core/hash.hpp>
#include <veach/core/profile.hpp>
#include <veach/voxel/lod.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace veach::voxel {

std::size_t ChunkKeyHash::operator()(const ChunkKey& k) const {
    std::uint64_t h = mix64(std::uint64_t{k.level} + hash_golden);
    h = mix64(h ^ static_cast<std::uint32_t>(k.x));
    h = mix64(h ^ (static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.y)) << 21));
    h = mix64(h ^ (static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.z)) << 42));
    return static_cast<std::size_t>(h);
}

OctreeBounds OctreeBounds::around_origin(double radius_m) {
    OctreeBounds b;
    b.root_level = 0;
    while (static_cast<double>(chunk_units(b.root_level)) * lod0_cell_meters < radius_m && b.root_level < 30) {
        ++b.root_level;
    }
    b.root_min = {-1, -1, -1};
    b.root_max = {0, 0, 0};
    return b;
}

namespace {

double distance_sq(const std::array<double, 3>& p, const ChunkKey& k) {
    const auto o = chunk_origin(k);
    const auto e = static_cast<double>(chunk_units(k.level));
    double d2 = 0.0;
    for (std::size_t a = 0; a < 3; ++a) {
        const auto lo = static_cast<double>(o[a]);
        const double hi = lo + e;
        const double d = p[a] < lo ? lo - p[a] : (p[a] > hi ? p[a] - hi : 0.0);
        d2 += d * d;
    }
    return d2;
}

double split_reach(double edges, const ChunkKey& k) {
    return edges * static_cast<double>(chunk_units(k.level - 1));
}

/// The refinement select() and prefetch() share: split by distance, then restrict. `split` decides a node; `ensure`
/// classifies the keys the cache lacks; `class_of` reads one. Fills `interior` with the split nodes and returns the
/// leaves (unsorted).
/// `wait(k)`: true keeps a node that should split a leaf this time (its children are not classified yet).
template <typename Split, typename Wait, typename Ensure, typename ClassOf>
std::vector<ChunkKey> refine(const OctreeBounds& bounds, const Split& split, const Wait& wait, const Ensure& ensure,
                             const ClassOf& class_of, std::unordered_set<ChunkKey, ChunkKeyHash>& interior) {
    const auto surface = [&](const ChunkKey& k) {
        return class_of(k) == BoxClass::surface;
    };
    std::vector<ChunkKey> frontier;
    for (std::int32_t z = bounds.root_min[2]; z <= bounds.root_max[2]; ++z) {
        for (std::int32_t y = bounds.root_min[1]; y <= bounds.root_max[1]; ++y) {
            for (std::int32_t x = bounds.root_min[0]; x <= bounds.root_max[0]; ++x) {
                frontier.push_back({static_cast<std::uint8_t>(bounds.root_level), x, y, z});
            }
        }
    }
    ensure(std::span<const ChunkKey>(frontier));
    std::erase_if(frontier, [&](const ChunkKey& k) { return !surface(k); });

    // Distance refinement, one level at a time, so each level's new nodes are classified in one batch.
    std::unordered_set<ChunkKey, ChunkKeyHash> leaves;
    while (!frontier.empty()) {
        std::vector<ChunkKey> children;
        for (const ChunkKey& k : frontier) {
            if (split(k) && !wait(k)) {
                interior.insert(k);
                for (int i = 0; i < 8; ++i) {
                    children.push_back(child_of(k, i));
                }
            } else {
                leaves.insert(k);
            }
        }
        ensure(std::span<const ChunkKey>(children));
        std::erase_if(children, [&](const ChunkKey& k) { return !surface(k); });
        frontier = std::move(children);
    }

    // Restrict: a leaf touching a split node one level finer than itself touches leaves two levels finer. Splitting
    // only ever adds, so the fixed point is unique. After a first pass over every leaf, a pass checks only the leaves
    // the previous pass's splits can have changed: their new children, and the leaves one level coarser whose
    // neighborhood of finer keys holds one of the split nodes.
    const auto touches_split_finer = [&](const ChunkKey& k) {
        const auto level = static_cast<std::uint8_t>(k.level - 1);
        for (std::int32_t dz = -1; dz <= 2; ++dz) {
            for (std::int32_t dy = -1; dy <= 2; ++dy) {
                for (std::int32_t dx = -1; dx <= 2; ++dx) {
                    if (dx >= 0 && dx <= 1 && dy >= 0 && dy <= 1 && dz >= 0 && dz <= 1) {
                        continue;  // k's own children
                    }
                    if (interior.contains({level, 2 * k.x + dx, 2 * k.y + dy, 2 * k.z + dz})) {
                        return true;
                    }
                }
            }
        }
        return false;
    };
    std::vector<ChunkKey> check(leaves.begin(), leaves.end());
    for (;;) {
        std::vector<ChunkKey> split_now;
        for (const ChunkKey& k : check) {
            if (k.level >= 2 && leaves.contains(k) && touches_split_finer(k)) {
                split_now.push_back(k);
            }
        }
        std::ranges::sort(split_now);
        split_now.erase(std::ranges::unique(split_now).begin(), split_now.end());
        if (split_now.empty()) {
            break;
        }
        std::vector<ChunkKey> children;
        for (const ChunkKey& k : split_now) {
            interior.insert(k);
            leaves.erase(k);
            for (int i = 0; i < 8; ++i) {
                children.push_back(child_of(k, i));
            }
        }
        ensure(std::span<const ChunkKey>(children));
        check.clear();
        for (const ChunkKey& c : children) {
            if (surface(c)) {
                leaves.insert(c);
                check.push_back(c);
            }
        }
        // The leaves one level coarser than a split node n with n in their neighborhood: 2 k + d = n for some d in
        // [-1, 2], two values of k per axis.
        for (const ChunkKey& n : split_now) {
            const std::array<std::int32_t, 3> at{n.x, n.y, n.z};
            std::array<std::array<std::int32_t, 2>, 3> ks{};
            for (std::size_t a = 0; a < 3; ++a) {
                std::size_t m = 0;
                for (std::int32_t d = -1; d <= 2; ++d) {
                    if (const std::int32_t v = at.at(a) - d; (v & 1) == 0) {
                        ks.at(a).at(m++) = v / 2;  // even: exact for negative v too
                    }
                }
            }
            const auto up = static_cast<std::uint8_t>(n.level + 1);
            for (const std::int32_t z : ks[2]) {
                for (const std::int32_t y : ks[1]) {
                    for (const std::int32_t x : ks[0]) {
                        check.push_back({up, x, y, z});
                    }
                }
            }
        }
    }
    return {leaves.begin(), leaves.end()};
}

}  // namespace

const BoxClass* LodSelector::find_class(const ChunkKey& k) const {
    if (const auto it = classes_.find(k); it != classes_.end()) {
        return &it->second;
    }
    if (const auto it = fresh_.find(k); it != fresh_.end()) {
        return &it->second;
    }
    return nullptr;
}

void LodSelector::classify_missing(std::span<const ChunkKey> keys, const ChunkClassifier& classify) {
    std::vector<ChunkKey> missing;
    for (const ChunkKey& k : keys) {
        if (find_class(k) == nullptr) {
            missing.push_back(k);
        }
    }
    if (missing.empty()) {
        return;
    }
    std::vector<BoxClass> out(missing.size(), BoxClass::surface);
    classify(missing, out);
    ChunkClasses& into = holding_ ? fresh_ : classes_;
    for (std::size_t i = 0; i < missing.size(); ++i) {
        into.emplace(missing[i], out[i]);
    }
    classified_ += missing.size();
}

std::vector<ChunkSlot> LodSelector::select(std::span<const std::array<double, 3>> viewers, double lambda,
                                           double hysteresis, const ChunkClassifier& classify, bool defer) {
    VEACH_ZONE("voxel: select");
    if (reusable_ && lambda == last_lambda_ && hysteresis == last_hysteresis_ &&
        std::ranges::equal(viewers, last_viewers_)) {
        return last_;  // the same inputs and the same (pure) classes: the same selection
    }
    std::vector<std::array<double, 3>> focus;
    focus.reserve(viewers.size());
    for (const auto& v : viewers) {
        focus.push_back({v[0] / lod0_cell_meters, v[1] / lod0_cell_meters, v[2] / lod0_cell_meters});
    }
    const auto split = [&](const ChunkKey& k) {
        if (k.level == 0 || focus.empty()) {
            return false;
        }
        const double reach = split_reach(was_interior_.contains(k) ? lambda * (1.0 + hysteresis) : lambda, k);
        for (const auto& f : focus) {
            if (distance_sq(f, k) < reach * reach) {
                return true;
            }
        }
        return false;
    };
    // Deferring: a node whose children are not classified yet stays a leaf this time, and they go to the next
    // prefetch; the selection reaches the same one a few updates later, without the caller waiting on classification.
    bool waited = false;
    std::uint32_t waits = 0;
    const auto wait = [&](const ChunkKey& k) {
        if (!defer) {
            return false;
        }
        bool unknown = false;
        for (int i = 0; i < 8; ++i) {
            const ChunkKey c = child_of(k, i);
            if (find_class(c) == nullptr) {
                unknown = true;
                if (deferred_set_.insert(c).second) {
                    deferred_.push_back(c);
                }
            }
        }
        waited = waited || unknown;
        waits += unknown ? 1 : 0;
        return unknown;
    };
    interior_.clear();
    const std::vector<ChunkKey> leaves = refine(
        bounds_, split, wait, [&](std::span<const ChunkKey> keys) { classify_missing(keys, classify); },
        [&](const ChunkKey& k) { return *find_class(k); }, interior_);

    std::vector<ChunkSlot> out;
    out.reserve(leaves.size());
    for (const ChunkKey& k : leaves) {
        std::uint8_t finer = 0;
        if (k.level > 0) {
            for (int f = 0; f < 6; ++f) {
                ChunkKey n = k;
                const int step = (f & 1) ? 1 : -1;
                (f / 2 == 0 ? n.x : (f / 2 == 1 ? n.y : n.z)) += step;
                if (interior_.contains(n)) {
                    finer = static_cast<std::uint8_t>(finer | (1U << f));
                }
            }
        }
        out.push_back({k, finer});
    }
    std::ranges::sort(out);
    // Hysteresis makes a selection depend on the one before: only a fixed point may be returned again.
    reusable_ = !waited && interior_ == was_interior_;
    last_waits_ = waits;
    was_interior_ = interior_;
    last_viewers_.assign(viewers.begin(), viewers.end());
    last_lambda_ = lambda;
    last_hysteresis_ = hysteresis;
    last_ = out;
    return out;
}

void LodSelector::prefetch(std::span<const std::array<double, 3>> viewers, std::span<const ChunkKey> deferred,
                           double lambda, double hysteresis, const ChunkClassifier& classify, ChunkClasses& out) const {
    VEACH_ZONE("voxel: prefetch");
    std::vector<std::array<double, 3>> focus;
    focus.reserve(viewers.size());
    for (const auto& v : viewers) {
        focus.push_back({v[0] / lod0_cell_meters, v[1] / lod0_cell_meters, v[2] / lod0_cell_meters});
    }
    const double edges = lambda * (1.0 + hysteresis);
    const auto split = [&](const ChunkKey& k) {
        if (k.level == 0) {
            return false;
        }
        const double reach = split_reach(edges, k);
        return std::ranges::any_of(focus, [&](const auto& f) { return distance_sq(f, k) < reach * reach; });
    };
    const auto class_of = [&](const ChunkKey& k) {
        const auto it = classes_.find(k);
        return it != classes_.end() ? it->second : out.at(k);
    };
    const auto ensure = [&](std::span<const ChunkKey> keys) {
        std::vector<ChunkKey> missing;
        for (const ChunkKey& k : keys) {
            if (!classes_.contains(k) && !out.contains(k)) {
                missing.push_back(k);
            }
        }
        if (missing.empty()) {
            return;
        }
        std::vector<BoxClass> got(missing.size(), BoxClass::surface);
        classify(missing, got);
        for (std::size_t i = 0; i < missing.size(); ++i) {
            out.emplace(missing[i], got[i]);
        }
    };
    ensure(deferred);  // what selections deferred first: they are wanted now
    std::unordered_set<ChunkKey, ChunkKeyHash> interior;
    static_cast<void>(refine(bounds_, split, [](const ChunkKey&) { return false; }, ensure, class_of, interior));
}

std::vector<ChunkKey> LodSelector::take_deferred() {
    deferred_set_.clear();
    return std::exchange(deferred_, {});
}

void LodSelector::hold(bool on) {
    if (on) {
        holding_ = true;
    } else {
        merge({});
    }
}

void LodSelector::merge(ChunkClasses&& prefetched) {
    classes_.merge(prefetched);
    classes_.merge(fresh_);
    fresh_.clear();
    holding_ = false;
}

void LodSelector::clear_classes() {
    classes_.clear();
    fresh_.clear();
    reusable_ = false;
}

void LodSelector::invalidate(const LatticeBox& box) {
    const auto meets = [&](const auto& entry) {
        return sample_box(entry.first).intersects(box);
    };
    std::erase_if(classes_, meets);
    std::erase_if(fresh_, meets);
    reusable_ = false;
}

}  // namespace veach::voxel
