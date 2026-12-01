// A streamed terrain body (terrain.hpp), promoted from spikes SP-09 (docs/research/spikes/sp-09-descent.md) and
// SP-12 (docs/research/spikes/sp-12-dig-collide.md). Sampling, edits and meshing are canonical; selection and
// scheduling are not, and never change what a chunk holds.

#include <veach/core/hash.hpp>
#include <veach/core/jobs.hpp>
#include <veach/core/profile.hpp>
#include <veach/voxel/terrain.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace veach::voxel {

namespace {

double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

std::uint64_t absorb(std::uint64_t h, std::uint64_t w) {
    return mix64(h ^ mix64(w + hash_golden));
}

constexpr std::int64_t floor_div(std::int64_t a, std::int64_t b) {
    std::int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) {
        --q;
    }
    return q;
}

/// True if `box` holds a lattice point of the chunk's samples (its grid, or a face at half spacing).
bool box_holds_sample(const ChunkKey& key, const LatticeBox& box) {
    const LatticeBox sb = sample_box(key);
    if (!sb.intersects(box)) {
        return false;
    }
    // Face samples sit at half spacing; level 0 has none, so its spacing is the cell.
    const std::int64_t step = key.level == 0 ? 1 : cell_units(key.level) / 2;
    for (std::size_t a = 0; a < 3; ++a) {
        const std::int64_t lo = std::max(sb.lo[a], box.lo[a]);
        const std::int64_t hi = std::min(sb.hi[a], box.hi[a]);
        const std::int64_t first = sb.lo[a] + (floor_div(lo - sb.lo[a] + step - 1, step)) * step;
        if (first > hi) {
            return false;
        }
    }
    return true;
}

}  // namespace

TerrainStreamingBudget TerrainStreamingBudget::from_rate(double chunks_per_second, double frames_per_second) {
    TerrainStreamingBudget b;
    b.jobs_per_frame = static_cast<std::uint32_t>(std::max(1.0, std::floor(chunks_per_second / frames_per_second)));
    return b;
}

WeldReport weld_check(std::span<const ChunkMesh* const> meshes, const std::optional<LatticeBox>& domain) {
    const auto on_boundary = [&](const std::array<std::int64_t, 3>& a, const std::array<std::int64_t, 3>& b) {
        if (!domain) {
            return false;
        }
        for (std::size_t i = 0; i < 3; ++i) {
            for (const std::int64_t plane : {domain->lo[i] * fixed_one, domain->hi[i] * fixed_one}) {
                if (a[i] == plane && b[i] == plane) {
                    return true;
                }
            }
        }
        return false;
    };
    std::vector<std::uint64_t> edges;
    const std::uint64_t seed = hash_id("veach:voxel.edge");
    WeldReport report;
    for (const ChunkMesh* m : meshes) {
        report.triangles += m->indices.size() / 3;
        for (std::size_t t = 0; t + 2 < m->indices.size(); t += 3) {
            for (std::size_t k = 0; k < 3; ++k) {
                const auto& a = m->fixed[m->indices[t + k]];
                const auto& b = m->fixed[m->indices[t + (k + 1) % 3]];
                if (a == b || on_boundary(a, b)) {
                    continue;
                }
                const auto& lo = a < b ? a : b;
                const auto& hi = a < b ? b : a;
                std::uint64_t h = seed;
                for (const std::int64_t v : {lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]}) {
                    h = absorb(h, static_cast<std::uint64_t>(v));
                }
                edges.push_back(h);
            }
        }
    }
    std::ranges::sort(edges);
    for (std::size_t i = 0; i < edges.size();) {
        std::size_t j = i;
        while (j < edges.size() && edges[j] == edges[i]) {
            ++j;
        }
        ++report.edges;
        report.open += j - i == 1 ? 1 : 0;
        report.non_manifold += j - i > 2 ? 1 : 0;
        i = j;
    }
    return report;
}

std::vector<bool> sealed_cavity_triangles(const ChunkMesh& mesh) {
    const std::size_t triangles = mesh.indices.size() / 3;
    if (triangles == 0) {
        return {};
    }
    // Weld the vertices by lattice position (a mesh may repeat a position), then join each triangle's corners.
    std::vector<std::uint32_t> weld(mesh.fixed.size());
    {
        std::vector<std::uint32_t> order(mesh.fixed.size());
        for (std::uint32_t i = 0; i < order.size(); ++i) {
            order[i] = i;
        }
        std::ranges::sort(order, [&](std::uint32_t a, std::uint32_t b) {
            return mesh.fixed[a] != mesh.fixed[b] ? mesh.fixed[a] < mesh.fixed[b] : a < b;
        });
        for (std::size_t k = 0; k < order.size(); ++k) {
            weld[order[k]] = k > 0 && mesh.fixed[order[k]] == mesh.fixed[order[k - 1]] ? weld[order[k - 1]] : order[k];
        }
    }
    std::vector<std::uint32_t> parent(mesh.fixed.size());
    for (std::uint32_t i = 0; i < parent.size(); ++i) {
        parent[i] = i;
    }
    const auto find = [&](std::uint32_t x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    for (std::size_t t = 0; t < triangles; ++t) {
        const std::uint32_t a = find(weld[mesh.indices[3 * t]]);
        for (std::size_t k = 1; k < 3; ++k) {
            const std::uint32_t b = find(weld[mesh.indices[3 * t + k]]);
            if (a != b) {
                parent[b] = a;
            }
        }
    }
    // Per component: whether every edge is used twice (closed), and how its normals face its centroid.
    struct Edge {
        std::uint32_t lo, hi;
        auto operator<=>(const Edge&) const = default;
    };
    std::vector<Edge> edges;
    edges.reserve(3 * triangles);
    for (std::size_t t = 0; t < triangles; ++t) {
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t a = weld[mesh.indices[3 * t + k]];
            const std::uint32_t b = weld[mesh.indices[3 * t + (k + 1) % 3]];
            if (a != b) {
                edges.push_back({std::min(a, b), std::max(a, b)});
            }
        }
    }
    std::ranges::sort(edges);
    std::unordered_set<std::uint32_t> open;  // components with an edge not used twice
    for (std::size_t i = 0; i < edges.size();) {
        std::size_t j = i;
        while (j < edges.size() && edges[j] == edges[i]) {
            ++j;
        }
        if (j - i != 2) {
            open.insert(find(edges[i].lo));
        }
        i = j;
    }
    struct Facing {
        double x = 0.0, y = 0.0, z = 0.0, n = 0.0;
        double facing = 0.0;
    };
    std::unordered_map<std::uint32_t, Facing> comps;
    const auto at = [&](std::uint32_t v, std::size_t a) {
        return static_cast<double>(mesh.position[v][a]);
    };
    for (std::size_t i = 0; i < 3 * triangles; ++i) {
        const std::uint32_t v = mesh.indices[i];
        const std::uint32_t c = find(weld[v]);
        if (open.contains(c)) {
            continue;
        }
        Facing& f = comps[c];
        f.x += at(v, 0);
        f.y += at(v, 1);
        f.z += at(v, 2);
        f.n += 1.0;
    }
    if (comps.empty()) {
        return {};
    }
    for (std::size_t i = 0; i < 3 * triangles; ++i) {
        const std::uint32_t v = mesh.indices[i];
        const auto it = comps.find(find(weld[v]));
        if (it == comps.end()) {
            continue;
        }
        Facing& f = it->second;
        f.facing += static_cast<double>(mesh.normal[v][0]) * (at(v, 0) - f.x / f.n) +
                    static_cast<double>(mesh.normal[v][1]) * (at(v, 1) - f.y / f.n) +
                    static_cast<double>(mesh.normal[v][2]) * (at(v, 2) - f.z / f.n);
    }
    std::vector<bool> sealed(triangles, false);
    bool any = false;
    for (std::size_t t = 0; t < triangles; ++t) {
        const auto it = comps.find(find(weld[mesh.indices[3 * t]]));
        if (it != comps.end() && it->second.facing < 0.0) {
            sealed[t] = true;
            any = true;
        }
    }
    return any ? sealed : std::vector<bool>{};
}

struct TerrainBody::Job {
    ChunkSlot slot;
    ChunkRecord record;
    double sample_ms = 0.0;
    double mesh_ms = 0.0;
    std::atomic<bool> done{false};  ///< set by the job when record is complete
};

struct TerrainBody::ColliderPrefetch {
    std::vector<ChunkKey> keys;
    std::vector<BoxClass> classes;
    std::vector<Job> meshed;  ///< per key; meshed only where the class is surface; done once its class is known
    std::vector<bool> taken;  ///< moved to collider_ahead_ already
    std::unique_ptr<TaskGroup> group;  ///< last: destroyed (waited for) first
};

struct TerrainBody::Prefetch {
    std::vector<std::array<double, 3>> viewers;
    double start_ms = 0.0;
    std::atomic<bool> cancel{false};  ///< teardown: stop classifying; the classes are dropped
    std::vector<ChunkKey> deferred;   ///< what the selection waited for, classified first
    double lambda = 0.0;
    ChunkClasses classes;
    std::unique_ptr<TaskGroup> group;
};

TerrainBody::TerrainBody(std::shared_ptr<const DensitySource> source, TerrainSettings settings)
    : source_(std::move(source)),
      settings_(std::move(settings)),
      selector_(settings_.octree),
      edits_(source_->encoding()),
      lambda_(settings_.lambda) {
    settings_.mesher.encoding = source_->encoding();
    load_classes();
}

namespace {

constexpr std::uint32_t classes_magic = 0x534C4356;  // "VCLS"
constexpr std::uint32_t classes_version = 1;

struct ClassRecord {
    std::uint8_t level = 0;
    std::uint8_t cls = 0;
    std::uint16_t pad = 0;
    std::int32_t x = 0, y = 0, z = 0;
};
static_assert(sizeof(ClassRecord) == 16);

}  // namespace

void TerrainBody::load_classes() {
    if (settings_.class_cache.empty()) {
        return;
    }
    std::ifstream in(settings_.class_cache, std::ios::binary);
    std::uint32_t head[2] = {0, 0};
    std::uint64_t key = 0, count = 0;
    if (!in.read(reinterpret_cast<char*>(head), sizeof(head)) || head[0] != classes_magic ||
        head[1] != classes_version || !in.read(reinterpret_cast<char*>(&key), sizeof(key)) ||
        key != settings_.class_cache_key || !in.read(reinterpret_cast<char*>(&count), sizeof(count)) ||
        count > (std::uint64_t{1} << 26)) {
        return;  // none yet, or made for another source: replaced by stop()
    }
    std::vector<ClassRecord> records(static_cast<std::size_t>(count));
    if (!in.read(reinterpret_cast<char*>(records.data()),
                 static_cast<std::streamsize>(records.size() * sizeof(ClassRecord)))) {
        return;
    }
    ChunkClasses classes;
    classes.reserve(records.size());
    for (const ClassRecord& r : records) {
        if (r.cls > static_cast<std::uint8_t>(BoxClass::surface)) {
            return;  // not a file this wrote
        }
        classes.emplace(ChunkKey{r.level, r.x, r.y, r.z}, static_cast<BoxClass>(r.cls));
    }
    loaded_classes_ = classes.size();
    selector_.merge(std::move(classes));
}

void TerrainBody::save_classes() {
    if (settings_.class_cache.empty() || selector_.classes().size() <= loaded_classes_) {
        return;  // nothing new
    }
    std::vector<ClassRecord> records;
    records.reserve(selector_.classes().size());
    for (const auto& [k, cls] : selector_.classes()) {
        if (edits_.touches(sample_box(k))) {
            continue;  // an edit decides there, not the source
        }
        records.push_back({.level = k.level, .cls = static_cast<std::uint8_t>(cls), .x = k.x, .y = k.y, .z = k.z});
    }
    std::error_code ec;
    std::filesystem::create_directories(settings_.class_cache.parent_path(), ec);
    std::filesystem::path tmp = settings_.class_cache;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        const std::uint32_t head[2] = {classes_magic, classes_version};
        const std::uint64_t key = settings_.class_cache_key;
        const std::uint64_t count = records.size();
        out.write(reinterpret_cast<const char*>(head), sizeof(head));
        out.write(reinterpret_cast<const char*>(&key), sizeof(key));
        out.write(reinterpret_cast<const char*>(&count), sizeof(count));
        out.write(reinterpret_cast<const char*>(records.data()),
                  static_cast<std::streamsize>(records.size() * sizeof(ClassRecord)));
        if (!out) {
            return;  // a cache: losing it only costs time
        }
    }
    std::filesystem::rename(tmp, settings_.class_cache, ec);
    loaded_classes_ = selector_.classes().size();
}

TerrainBody::~TerrainBody() {
    for (Batch& batch : batches_) {
        batch.group->wait();
    }
    if (prefetch_) {
        prefetch_->cancel.store(true, std::memory_order_relaxed);
        prefetch_->group->wait();
    }
    if (collider_prefetch_) {
        collider_prefetch_->group->wait();
    }
}

void TerrainBody::set_payload(ChunkPayload payload) {
    wait();
    settings_.payload = std::move(payload);
}

void TerrainBody::set_viewers(std::span<const std::array<double, 3>> viewers) {
    viewers_.assign(viewers.begin(), viewers.end());
}

IsoMesher& TerrainBody::mesher(std::size_t thread) {
    return *meshers_[thread];
}

BoxClass TerrainBody::classify_key(const ChunkKey& key) const {
    const LatticeBox box = sample_box(key);
    if (edits_.touches(box)) {
        return BoxClass::surface;  // edited samples: only sampling can tell
    }
    return source_->classify(box);
}

void TerrainBody::classify(std::span<const ChunkKey> keys, std::span<BoxClass> out, JobSystem& jobs,
                           const std::atomic<bool>* cancel) const {
    // One key per job: a box's cost ranges from one interval evaluation to thousands (an empty box near the surface).
    jobs.parallel_for("voxel: classify", keys.size(), 1, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
                return;  // a cancelled prefetch: its classes are never used
            }
            out[i] = classify_key(keys[i]);
        }
    });
}

void TerrainBody::run_job(Job& job, IsoMesher& mesher, bool payload) const {
    VEACH_ZONE("voxel: chunk job");
    const ChunkNeighbors neighbors{.finer = job.slot.finer};
    const double t0 = now_ms();
    ChunkSamples samples;
    source_->sample(job.slot.key, mesher.face_samples_needed(neighbors), samples);
    edits_.overlay(samples);
    const double t1 = now_ms();
    ChunkRecord& r = job.record;
    r.slot = job.slot;
    if (samples.has_surface) {
        mesher.mesh(samples, neighbors, r.mesh);
    } else {
        r.mesh.clear();
        r.mesh.key = job.slot.key;
    }
    r.mesh_hash = mesh_hash(r.mesh);
    if (payload && settings_.payload && !r.mesh.indices.empty()) {
        r.payload = settings_.payload(r);
    }
    job.sample_ms = t1 - t0;
    job.mesh_ms = now_ms() - t1;
}

ChunkRecord TerrainBody::build(const ChunkSlot& slot) const {
    auto m = make_transvoxel_mesher(settings_.mesher);
    Job job{.slot = slot};
    run_job(job, *m);
    return std::move(job.record);
}

ChunkSamples TerrainBody::samples(const ChunkKey& key, std::uint8_t face_mask) const {
    ChunkSamples s;
    source_->sample(key, face_mask, s);
    edits_.overlay(s);
    return s;
}

void TerrainBody::collect(StreamStats* stats, bool all) {
    for (Batch& batch : batches_) {
        if (all || wait_for_jobs_) {
            batch.group->wait();
        }
        for (auto& job : batch.jobs) {
            if (!job || !job->done.load(std::memory_order_acquire)) {
                continue;  // not finished yet: next update
            }
            job->record.serial = ++serial_;
            if (stats != nullptr) {
                ++stats->completed;
                stats->empty += job->record.mesh.indices.empty() ? 1 : 0;
                stats->sample_ms += job->sample_ms;
                stats->mesh_ms += job->mesh_ms;
            }
            auto ref = std::make_shared<const ChunkRecord>(std::move(job->record));
            Entry& e = cache_[job->slot];
            if (e.record) {
                evicted_.push_back(e.record);  // the stale mesh it replaces
            }
            e = Entry{ref, false};
            ready_.push_back(std::move(ref));
            pending_.erase(job->slot);
            job.reset();
        }
    }
    std::erase_if(batches_,
                  [](const Batch& b) { return std::ranges::all_of(b.jobs, [](const auto& j) { return !j; }); });
}

void TerrainBody::wait() {
    collect(nullptr, true);
    if (prefetch_) {
        prefetch_->group->wait();
        finish_prefetch();
    }
    if (collider_prefetch_) {
        collider_prefetch_->group->wait();
        finish_collider_prefetch();
    }
}

void TerrainBody::stop() {
    if (prefetch_) {
        prefetch_->cancel.store(true, std::memory_order_relaxed);
        prefetch_->group->wait();
        prefetch_.reset();
        selector_.merge({});  // ends the hold, keeping what select() classified meanwhile
    }
    wait();
    save_classes();
}

void TerrainBody::finish_collider_prefetch() {
    collider_prefetch_->group->wait();
    absorb_collider_prefetch();
}

void TerrainBody::absorb_collider_prefetch() {
    if (!collider_prefetch_) {
        return;
    }
    ColliderPrefetch& p = *collider_prefetch_;
    bool all = true;
    for (std::size_t i = 0; i < p.keys.size(); ++i) {
        if (p.taken[i]) {
            continue;
        }
        if (!p.meshed[i].done.load(std::memory_order_acquire)) {
            all = false;
            continue;
        }
        ColliderAhead a{.cls = p.classes[i]};
        if (a.cls == BoxClass::surface) {
            a.chunk = {std::move(p.meshed[i].record.mesh), p.meshed[i].record.mesh_hash, false};
        }
        collider_ahead_.insert_or_assign(p.keys[i], std::move(a));
        p.taken[i] = true;
    }
    if (all) {
        collider_prefetch_.reset();  // every job has finished: the group's wait returns at once
    }
}

void TerrainBody::finish_prefetch() {
    last_prefetch_ms_ = now_ms() - prefetch_->start_ms;
    last_prefetched_ = static_cast<std::uint32_t>(prefetch_->classes.size());
    selector_.merge(std::move(prefetch_->classes));
    prefetch_.reset();
}

void TerrainBody::launch_prefetch(JobSystem& jobs) {
    // Ahead of each viewer along its motion since the last update, 1/6 and 0.4 s at 60 updates a second: a short
    // reach, so a prefetch finishes (and its classes land) a few times a second.
    std::vector<std::array<double, 3>> at = viewers_;
    if (led_viewers_.size() == viewers_.size()) {
        for (std::size_t v = 0; v < viewers_.size(); ++v) {
            const std::array<double, 3>& p = viewers_[v];
            const std::array<double, 3>& q = led_viewers_[v];
            const std::array<double, 3> d{p[0] - q[0], p[1] - q[1], p[2] - q[2]};
            if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 1e-6) {
                continue;
            }
            for (const double lead : {10.0, 25.0}) {
                at.push_back({p[0] + d[0] * lead, p[1] + d[1] * lead, p[2] + d[2] * lead});
            }
        }
    }
    led_viewers_ = viewers_;
    std::vector<ChunkKey> deferred = selector_.take_deferred();
    if (at == prefetched_ && deferred.empty()) {
        return;  // a still viewer: everything it needs is classified
    }
    prefetched_ = at;
    prefetch_ = std::make_unique<Prefetch>();
    prefetch_->viewers = std::move(at);
    prefetch_->deferred = std::move(deferred);
    prefetch_->lambda = lambda_;
    prefetch_->start_ms = now_ms();
    // Soon: the classes are needed within frames, ahead of the chunk jobs; but never run by a frame waiting on its own.
    prefetch_->group = std::make_unique<TaskGroup>(jobs, JobPriority::soon);
    selector_.hold(true);
    Prefetch* p = prefetch_.get();
    p->group->run("voxel: prefetch", [this, p, &jobs] {
        selector_.prefetch(
            p->viewers, p->deferred, p->lambda, settings_.hysteresis,
            [&](std::span<const ChunkKey> keys, std::span<BoxClass> out) { classify(keys, out, jobs, &p->cancel); },
            p->classes);
    });
}

void TerrainBody::launch(std::vector<ChunkSlot> slots, JobSystem& jobs) {
    if (slots.empty()) {
        return;
    }
    while (meshers_.size() < jobs.thread_count()) {
        meshers_.push_back(make_transvoxel_mesher(settings_.mesher));
    }
    Batch& batch = batches_.emplace_back();
    for (const ChunkSlot& slot : slots) {
        auto job = std::make_unique<Job>();
        job->slot = slot;
        pending_.insert(slot);
        batch.jobs.push_back(std::move(job));
    }
    batch.group = std::make_unique<TaskGroup>(jobs, JobPriority::streaming);
    for (auto& job : batch.jobs) {
        Job* j = job.get();
        batch.group->run("voxel: chunk", [this, j, &jobs] {
            run_job(*j, mesher(jobs.thread_index()));
            j->done.store(true, std::memory_order_release);
        });
    }
}

StreamStats TerrainBody::update(JobSystem& jobs) {
    VEACH_ZONE("voxel: terrain update");
    const double t0 = now_ms();
    StreamStats stats;
    stats.update = ++updates_;
    ready_.clear();
    evicted_.clear();
    collect(&stats, false);
    dirty_ = dirty_ || stats.completed > 0;
    // A finished prefetch's classes join the cache: classes are a pure function of the key, so this changes how fast
    // the selection is, never what it selects.
    if (prefetch_ && prefetch_->group->done()) {
        finish_prefetch();
    }
    // A loading screen hides the stream: its own lambda, never lowered to keep frames short.
    const double loading_lambda =
        settings_.loading_lambda > 0.0 ? std::min(settings_.loading_lambda, settings_.lambda) : settings_.lambda;
    if (loading_) {
        lambda_ = loading_lambda;
    }

    const std::uint64_t classified_before = selector_.classified();
    const double ts = now_ms();
    std::vector<ChunkSlot> target = selector_.select(
        viewers_, lambda_, settings_.hysteresis,
        [&](std::span<const ChunkKey> keys, std::span<BoxClass> out) { classify(keys, out, jobs); },
        !wait_for_jobs_ && settings_.asynchronous);
    stats.select_ms = now_ms() - ts;
    stats.classified = static_cast<std::uint32_t>(selector_.classified() - classified_before);
    stats.target = static_cast<std::uint32_t>(target.size());
    stats.lambda = lambda_;
    stats.full_lambda = loading_ ? loading_lambda : settings_.lambda;
    stats.deferred = selector_.last_waits();
    if (settings_.asynchronous && !prefetch_) {
        launch_prefetch(jobs);
    }
    stats.prefetching = prefetch_ != nullptr;
    stats.prefetch_ms = last_prefetch_ms_;
    stats.prefetched = last_prefetched_;

    // The same selection, everything drawn, nothing collected or edited since the last update: nothing to request,
    // launch or evict (what follows would find exactly that, at the cost of a pass over every chunk).
    if (!dirty_ && stale_ == 0 && target == previous_target_) {
        lambda_ = std::min(settings_.lambda, lambda_ * settings_.budget.recover);
        stats.drawn = static_cast<std::uint32_t>(drawn_.size());
        stats.cached = static_cast<std::uint32_t>(cache_.size());
        stats.update_ms = now_ms() - t0;
        return stats;
    }
    dirty_ = false;

    // Demand: what the selection asks for that the previous one did not.
    {
        std::unordered_set<ChunkKey, ChunkKeyHash> previous_keys;
        for (const ChunkSlot& s : previous_target_) {
            previous_keys.insert(s.key);
        }
        const std::unordered_set<ChunkSlot, ChunkSlotHash> previous(previous_target_.begin(), previous_target_.end());
        for (const ChunkSlot& s : target) {
            if (!previous.contains(s)) {
                ++stats.requests;
                stats.remeshes += previous_keys.contains(s.key) ? 1 : 0;
            }
        }
    }

    // Missing entries, coarse levels first (they cover the most), then nearest the viewers, then by key.
    std::vector<std::pair<double, ChunkSlot>> missing;
    for (const ChunkSlot& s : target) {
        const auto it = cache_.find(s);
        if ((it == cache_.end() || it->second.stale) && !pending_.contains(s)) {
            const auto o = chunk_origin(s.key);
            const double half = 0.5 * static_cast<double>(chunk_units(s.key.level));
            double best = 0.0;
            for (std::size_t v = 0; v < viewers_.size(); ++v) {
                double d2 = 0.0;
                for (std::size_t a = 0; a < 3; ++a) {
                    const double d = (static_cast<double>(o[a]) + half) * lod0_cell_meters - viewers_[v][a];
                    d2 += d * d;
                }
                best = v == 0 ? d2 : std::min(best, d2);
            }
            missing.emplace_back(best, s);
        }
    }
    std::ranges::sort(missing, [](const auto& a, const auto& b) {
        if (a.second.key.level != b.second.key.level) {
            return a.second.key.level > b.second.key.level;
        }
        if (a.first != b.first) {
            return a.first < b.first;
        }
        return a.second < b.second;
    });
    // At most jobs_per_frame launched an update, and (when updates do not wait for them) twice that in flight.
    // A loading screen: four times that (nothing waits on a frame).
    const std::size_t per_update = std::size_t{settings_.budget.jobs_per_frame} * (loading_ ? 4 : 1);
    const std::size_t room = 2 * per_update - std::min(pending_.size(), 2 * per_update);
    const std::size_t count = std::min({missing.size(), per_update, room});
    std::vector<ChunkSlot> now;
    now.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        now.push_back(missing[i].second);
    }
    stats.launched = static_cast<std::uint32_t>(count);
    stats.backlog = static_cast<std::uint32_t>(missing.size() - count);
    launch(std::move(now), jobs);
    if (!settings_.asynchronous) {
        collect(&stats, true);
    }

    // Never a hole: switch only to a complete selection.
    for (const ChunkSlot& s : target) {
        const auto it = cache_.find(s);
        stats.missing += it == cache_.end() || it->second.stale ? 1 : 0;
    }
    const bool complete = stats.missing == 0;
    if (complete) {
        drawn_.clear();
        drawn_.reserve(target.size());
        for (const ChunkSlot& s : target) {
            drawn_.push_back(cache_.at(s).record);
        }
        stale_ = 0;
    } else {
        ++stale_;
    }
    // A drawn set lagging past the budget's patience lowers the effective lambda, so the selection needs fewer fine
    // chunks and can complete; it recovers slowly once the stream keeps up (ADR 0053, 0079 rule 3).
    const TerrainStreamingBudget& b = settings_.budget;
    if (stale_ > b.patience && !loading_) {
        lambda_ = std::max(b.min_lambda, lambda_ * b.lower);
    } else if (stale_ == 0) {
        lambda_ = std::min(settings_.lambda, lambda_ * b.recover);
    }
    stats.stale = stale_;

    // Evict what neither the drawn set nor the selection uses (and nothing in flight).
    {
        std::unordered_set<ChunkSlot, ChunkSlotHash> keep(target.begin(), target.end());
        for (const ChunkRef& r : drawn_) {
            keep.insert(r->slot);
        }
        for (auto it = cache_.begin(); it != cache_.end();) {
            if (!keep.contains(it->first)) {
                if (it->second.record) {
                    evicted_.push_back(it->second.record);
                }
                it = cache_.erase(it);
            } else {
                ++it;
            }
        }
    }
    previous_target_ = std::move(target);
    stats.drawn = static_cast<std::uint32_t>(drawn_.size());
    stats.cached = static_cast<std::uint32_t>(cache_.size());
    stats.update_ms = now_ms() - t0;
    return stats;
}

std::uint64_t TerrainBody::drawn_hash() const {
    std::vector<std::uint64_t> hashes;
    hashes.reserve(drawn_.size());
    for (const ChunkRef& r : drawn_) {
        hashes.push_back(r->mesh_hash);
    }
    return combine_hashes(hashes);
}

WeldReport TerrainBody::weld() const {
    std::vector<const ChunkMesh*> meshes;
    meshes.reserve(drawn_.size());
    for (const ChunkRef& r : drawn_) {
        meshes.push_back(&r->mesh);
    }
    const OctreeBounds& o = settings_.octree;
    const std::int64_t e = chunk_units(o.root_level);
    LatticeBox domain;
    for (std::size_t a = 0; a < 3; ++a) {
        domain.lo[a] = o.root_min[a] * e;
        domain.hi[a] = (o.root_max[a] + 1) * e;
    }
    return weld_check(meshes, domain);
}

void TerrainBody::invalidate(const LatticeBox& box) {
    // Callers wait() first: no prefetch reads the classes while they change.
    selector_.invalidate(box);
    dirty_ = true;
    for (auto& [slot, entry] : cache_) {
        if (box_holds_sample(slot.key, box)) {
            entry.stale = true;
        }
    }
    for (auto& [key, chunk] : collider_meshes_) {
        if (box_holds_sample(key, box)) {
            chunk.stale = true;
        }
    }
    std::erase_if(collider_ahead_, [&](const auto& e) { return box_holds_sample(e.first, box); });
    prefetched_probes_.clear();
}

Result<EditResult> TerrainBody::apply(const BrushOp& op, JobSystem& jobs) {
    wait();  // jobs in flight read the store
    auto result = edits_.apply(op, *source_, jobs);
    if (result && !result->changed.empty()) {
        invalidate(result->box);
    }
    return result;
}

bool TerrainBody::restore(const OverrideRecord& record) {
    wait();
    const bool matched = edits_.restore(record, *source_);
    const auto o = chunk_origin(record.key);
    invalidate({o, {o[0] + chunk_cells - 1, o[1] + chunk_cells - 1, o[2] + chunk_cells - 1}});
    return matched;
}

namespace {

/// Distance from a point (LOD0 units) to a chunk's box.
double box_distance(const ChunkKey& k, const std::array<double, 3>& p) {
    const auto o = chunk_origin(k);
    const auto e = static_cast<double>(chunk_units(k.level));
    double d2 = 0.0;
    for (std::size_t a = 0; a < 3; ++a) {
        const auto lo = static_cast<double>(o[a]);
        const double d = p[a] < lo ? lo - p[a] : (p[a] > lo + e ? p[a] - lo - e : 0.0);
        d2 += d * d;
    }
    return std::sqrt(d2);
}

/// Distance from a segment to a chunk's box (convex in t: ternary search).
double segment_distance(const ChunkKey& k, const std::array<double, 3>& a, const std::array<double, 3>& b) {
    const auto at = [&](double t) {
        return box_distance(k, {a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1]), a[2] + t * (b[2] - a[2])});
    };
    double lo = 0.0, hi = 1.0;
    for (int i = 0; i < 40; ++i) {
        const double m1 = lo + (hi - lo) / 3.0, m2 = hi - (hi - lo) / 3.0;
        if (at(m1) <= at(m2)) {
            hi = m2;
        } else {
            lo = m1;
        }
    }
    return std::min({at(0.0), at(1.0), at(0.5 * (lo + hi))});
}

}  // namespace

void TerrainBody::prefetch_colliders(std::span<const ColliderProbe> probes, JobSystem& jobs) {
    absorb_collider_prefetch();
    if (settings_.asynchronous && !collider_prefetch_ && !probes.empty()) {
        launch_collider_prefetch(probes, jobs);
    }
}

void TerrainBody::launch_collider_prefetch(std::span<const ColliderProbe> probes, JobSystem& jobs) {
    // Probes within a meter (and a meter a second) of the last prefetch's: it already covers them.
    const auto near = [](const std::array<double, 3>& a, const std::array<double, 3>& b) {
        const double dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        return dx * dx + dy * dy + dz * dz < 1.0;
    };
    if (probes.size() == prefetched_probes_.size() &&
        std::ranges::equal(probes, prefetched_probes_, [&](const ColliderProbe& a, const ColliderProbe& b) {
            return near(a.position_m, b.position_m) && near(a.velocity_m_s, b.velocity_m_s);
        })) {
        return;
    }
    prefetched_probes_.assign(probes.begin(), probes.end());
    // The chunks within reach of each probe's path over the next second, with their neighbors (the rings).
    constexpr double ahead_s = 1.0;
    const double reach = settings_.collider_reach_m / lod0_cell_meters;
    const double ring = reach + 1.8 * chunk_cells;
    std::set<ChunkKey> swath;
    for (const ColliderProbe& p : probes) {
        std::array<double, 3> a{}, b{};
        for (std::size_t i = 0; i < 3; ++i) {
            a[i] = p.position_m[i] / lod0_cell_meters;
            b[i] =
                (p.position_m[i] + p.velocity_m_s[i] * (settings_.collider_lookahead_s + ahead_s)) / lod0_cell_meters;
        }
        std::array<std::int64_t, 3> lo{}, hi{};
        for (std::size_t i = 0; i < 3; ++i) {
            lo[i] = floor_div(static_cast<std::int64_t>(std::floor(std::min(a[i], b[i]) - ring)), chunk_cells);
            hi[i] = floor_div(static_cast<std::int64_t>(std::floor(std::max(a[i], b[i]) + ring)), chunk_cells);
        }
        for (std::int64_t z = lo[2]; z <= hi[2]; ++z) {
            for (std::int64_t y = lo[1]; y <= hi[1]; ++y) {
                for (std::int64_t x = lo[0]; x <= hi[0]; ++x) {
                    const ChunkKey k{0, static_cast<std::int32_t>(x), static_cast<std::int32_t>(y),
                                     static_cast<std::int32_t>(z)};
                    if (segment_distance(k, a, b) <= ring) {
                        swath.insert(k);
                    }
                }
            }
        }
    }
    std::erase_if(collider_ahead_, [&](const auto& e) { return !swath.contains(e.first); });
    auto p = std::make_unique<ColliderPrefetch>();
    for (const ChunkKey& k : swath) {
        const auto m = collider_meshes_.find(k);
        const bool meshed = m != collider_meshes_.end() && !m->second.stale;
        const auto c = collider_classes_.find(k);
        const bool known = c != collider_classes_.end() && c->second != BoxClass::surface;
        if (!meshed && !known && !collider_ahead_.contains(k)) {
            p->keys.push_back(k);
        }
    }
    if (p->keys.empty()) {
        return;
    }
    // Nearest the first probe first, and a few dozen at a time: a step that needs one still in flight waits for the
    // batch, which stays short.
    {
        const ColliderProbe& first = probes.front();
        const auto d2 = [&](const ChunkKey& k) {
            const auto o = chunk_origin(k);
            double s = 0.0;
            for (std::size_t a = 0; a < 3; ++a) {
                const double c =
                    (static_cast<double>(o[a]) + 0.5 * chunk_cells) * lod0_cell_meters - first.position_m[a];
                s += c * c;
            }
            return s;
        };
        std::ranges::sort(p->keys, [&](const ChunkKey& x, const ChunkKey& y) {
            const double dx = d2(x), dy = d2(y);
            return dx != dy ? dx < dy : x < y;
        });
        constexpr std::size_t batch = 48;
        if (p->keys.size() > batch) {
            p->keys.resize(batch);
        }
    }
    while (meshers_.size() < jobs.thread_count()) {
        meshers_.push_back(make_transvoxel_mesher(settings_.mesher));
    }
    p->classes.assign(p->keys.size(), BoxClass::surface);
    p->meshed = std::vector<Job>(p->keys.size());
    p->taken.assign(p->keys.size(), false);
    // Normal priority: a step waits for whatever this has not meshed yet, so it goes before the streaming and the
    // selection prefetch (the main thread may run its chunks while waiting on its own: work it would do anyway).
    p->group = std::make_unique<TaskGroup>(jobs, JobPriority::normal);
    ColliderPrefetch* raw = p.get();
    for (std::size_t i = 0; i < raw->keys.size(); ++i) {
        raw->group->run("voxel: collider prefetch", [this, raw, i, &jobs] {
            raw->classes[i] = source_->classify_shallow(sample_box(raw->keys[i]));
            if (raw->classes[i] == BoxClass::surface || edits_.touches(sample_box(raw->keys[i]))) {
                raw->meshed[i].slot = {raw->keys[i], 0};
                run_job(raw->meshed[i], mesher(jobs.thread_index()), false);
                raw->classes[i] = BoxClass::surface;  // only the mesh is used where edits decide
            }
            raw->meshed[i].done.store(true, std::memory_order_release);
        });
    }
    collider_prefetch_ = std::move(p);
}

namespace {

/// The LOD0 chunks within reach of each probe's path over the lookahead (`wanted`, each false: not known to hold a
/// surface yet), and those with their neighbors, which feed the rings (`needed`).
void collider_keys(std::span<const ColliderProbe> probes, const TerrainSettings& settings,
                   std::map<ChunkKey, bool>& wanted, std::map<ChunkKey, bool>& needed) {
    const double reach = settings.collider_reach_m / lod0_cell_meters;
    for (const ColliderProbe& p : probes) {
        std::array<double, 3> a{}, b{};
        for (std::size_t i = 0; i < 3; ++i) {
            a[i] = p.position_m[i] / lod0_cell_meters;
            b[i] = (p.position_m[i] + p.velocity_m_s[i] * settings.collider_lookahead_s) / lod0_cell_meters;
        }
        std::array<std::int64_t, 3> lo{}, hi{};
        for (std::size_t i = 0; i < 3; ++i) {
            lo[i] = floor_div(static_cast<std::int64_t>(std::floor(std::min(a[i], b[i]) - reach)), chunk_cells);
            hi[i] = floor_div(static_cast<std::int64_t>(std::floor(std::max(a[i], b[i]) + reach)), chunk_cells);
        }
        for (std::int64_t z = lo[2]; z <= hi[2]; ++z) {
            for (std::int64_t y = lo[1]; y <= hi[1]; ++y) {
                for (std::int64_t x = lo[0]; x <= hi[0]; ++x) {
                    const ChunkKey k{0, static_cast<std::int32_t>(x), static_cast<std::int32_t>(y),
                                     static_cast<std::int32_t>(z)};
                    if (!wanted.contains(k) && segment_distance(k, a, b) <= reach) {
                        wanted.emplace(k, false);
                    }
                }
            }
        }
    }
    needed = wanted;
    for (const auto& [k, unused] : wanted) {
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    needed.emplace(ChunkKey{0, k.x + dx, k.y + dy, k.z + dz}, false);
                }
            }
        }
    }
}

}  // namespace

std::pair<std::uint32_t, std::uint32_t> TerrainBody::colliders_ready(std::span<const ColliderProbe> probes) const {
    std::map<ChunkKey, bool> wanted, needed;
    collider_keys(probes, settings_, wanted, needed);
    std::uint32_t ready = 0;
    for (const auto& [k, unused] : needed) {
        const auto c = collider_classes_.find(k);
        const auto m = collider_meshes_.find(k);
        const bool known = (c != collider_classes_.end() && c->second != BoxClass::surface) ||
                           (m != collider_meshes_.end() && !m->second.stale) || collider_ahead_.contains(k);
        ready += known ? 1 : 0;
    }
    return {static_cast<std::uint32_t>(needed.size()), ready};
}

ColliderStats TerrainBody::update_colliders(std::span<const ColliderProbe> probes, std::uint64_t tick,
                                            JobSystem& jobs) {
    VEACH_ZONE("voxel: colliders");
    ColliderStats stats;
    std::map<ChunkKey, bool> wanted, needed;  // key -> may hold a surface
    collider_keys(probes, settings_, wanted, needed);
    std::vector<ChunkKey> keys;
    for (const auto& [k, unused] : needed) {
        keys.push_back(k);
    }
    // The source's class of each chunk is a pure function of its key: classify each once while it stays needed (a
    // surface chunk's bound recurses classify_depth levels, far more work than a step has). Edits still decide live.
    // What a collider prefetch made ahead of the probes: a chunk's source class and LOD0 mesh are pure functions of its
    // key and the edits, so taking them changes nothing but how long this step takes.
    absorb_collider_prefetch();
    // A key this step needs that the prefetch in flight holds: let it finish (a few dozen chunks, run here too).
    if (collider_prefetch_) {
        const std::vector<ChunkKey>& held = collider_prefetch_->keys;
        if (std::ranges::any_of(keys, [&](const ChunkKey& k) {
                return !collider_classes_.contains(k) && std::ranges::find(held, k) != held.end();
            })) {
            finish_collider_prefetch();
        }
    }
    std::vector<ChunkKey> unknown;
    for (const ChunkKey& k : keys) {
        if (collider_classes_.contains(k)) {
            continue;
        }
        if (const auto a = collider_ahead_.find(k); a != collider_ahead_.end() && !edits_.touches(sample_box(k))) {
            collider_classes_.emplace(k, a->second.cls);
        } else {
            unknown.push_back(k);
        }
    }
    std::vector<BoxClass> fresh(unknown.size(), BoxClass::surface);
    jobs.parallel_for("voxel: classify colliders", unknown.size(), 8, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            fresh[i] = source_->classify_shallow(sample_box(unknown[i]));
        }
    });
    for (std::size_t i = 0; i < unknown.size(); ++i) {
        collider_classes_.emplace(unknown[i], fresh[i]);
    }
    std::erase_if(collider_classes_, [&](const auto& e) { return !needed.contains(e.first); });
    std::vector<BoxClass> classes(keys.size(), BoxClass::surface);
    for (std::size_t i = 0; i < keys.size(); ++i) {
        classes[i] = edits_.touches(sample_box(keys[i])) ? BoxClass::surface : collider_classes_.at(keys[i]);
    }
    std::vector<ChunkKey> to_mesh;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        needed[keys[i]] = classes[i] == BoxClass::surface;
        if (const auto w = wanted.find(keys[i]); w != wanted.end()) {
            w->second = classes[i] == BoxClass::surface;
        }
        const auto it = collider_meshes_.find(keys[i]);
        if (classes[i] == BoxClass::surface && (it == collider_meshes_.end() || it->second.stale)) {
            if (const auto a = collider_ahead_.find(keys[i]);
                a != collider_ahead_.end() && a->second.cls == BoxClass::surface) {
                collider_meshes_[keys[i]] = std::move(a->second.chunk);
                collider_ahead_.erase(a);
                ++stats.meshed;
                continue;
            }
            to_mesh.push_back(keys[i]);
        }
    }
    // LOD0 meshes, one chunk per job, results in indexed slots.
    while (meshers_.size() < jobs.thread_count()) {
        meshers_.push_back(make_transvoxel_mesher(settings_.mesher));
    }
    std::vector<Job> meshed(to_mesh.size());
    jobs.parallel_for("voxel: collider meshes", to_mesh.size(), 1, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            meshed[i].slot = {to_mesh[i], 0};
            run_job(meshed[i], mesher(jobs.thread_index()), false);  // colliders draw nothing: no render payload
        }
    });
    for (Job& j : meshed) {
        collider_meshes_[j.slot.key] = {std::move(j.record.mesh), j.record.mesh_hash, false};
    }
    stats.meshed += static_cast<std::uint32_t>(to_mesh.size());
    std::erase_if(collider_meshes_, [&](const auto& e) {
        const auto it = needed.find(e.first);
        return it == needed.end() || !it->second;
    });

    // Each wanted chunk's collider: its triangles, then its neighbors' triangles touching its box (ADR 0083).
    ColliderUpdate update{.tick = tick, .install_tick = tick + settings_.collider_delay_ticks};
    for (const auto& [k, surface] : wanted) {
        const auto own = collider_meshes_.find(k);
        if (!surface || own == collider_meshes_.end() || own->second.mesh.indices.empty()) {
            continue;
        }
        ++stats.wanted;
        // A ring only changes when its chunk's mesh or a neighbor's does: skip the weld while every input hash is the
        // one it was built from and the collider is still installed.
        std::uint64_t inputs = absorb(hash_id("veach:voxel.collider"), own->second.hash);
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0 && dz == 0) {
                        continue;
                    }
                    if (const auto it = collider_meshes_.find({0, k.x + dx, k.y + dy, k.z + dz});
                        it != collider_meshes_.end() && !it->second.mesh.indices.empty()) {
                        inputs = absorb(inputs, it->second.hash);
                    }
                }
            }
        }
        if (const auto r = ring_inputs_.find(k);
            r != ring_inputs_.end() && r->second == inputs && installed_.contains(k)) {
            continue;
        }
        ring_inputs_[k] = inputs;
        ColliderMesh c{.key = k};
        std::map<std::array<std::int64_t, 3>, std::uint32_t> index;
        const auto vertex = [&](const std::array<std::int64_t, 3>& p) {
            const auto [it, inserted] = index.emplace(p, static_cast<std::uint32_t>(c.positions.size()));
            if (inserted) {
                c.positions.push_back(p);
            }
            return it->second;
        };
        const auto o = chunk_origin(k);
        const std::int64_t e = chunk_units(0);
        const auto touches = [&](const std::array<std::int64_t, 3>& p) {
            bool on_face = false;
            for (std::size_t a = 0; a < 3; ++a) {
                const std::int64_t lo = o[a] * fixed_one, hi = (o[a] + e) * fixed_one;
                if (p[a] < lo || p[a] > hi) {
                    return false;
                }
                on_face = on_face || p[a] == lo || p[a] == hi;
            }
            return on_face;
        };
        std::uint64_t h = absorb(hash_id("veach:voxel.collider"), own->second.hash);
        for (int pass = 0; pass < 2; ++pass) {
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const bool self = dx == 0 && dy == 0 && dz == 0;
                        if (self != (pass == 0)) {
                            continue;
                        }
                        const auto it = collider_meshes_.find({0, k.x + dx, k.y + dy, k.z + dz});
                        if (it == collider_meshes_.end()) {
                            continue;
                        }
                        const ChunkMesh& m = it->second.mesh;
                        for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
                            const auto& a = m.fixed[m.indices[t]];
                            const auto& b = m.fixed[m.indices[t + 1]];
                            const auto& d = m.fixed[m.indices[t + 2]];
                            if (self || touches(a) || touches(b) || touches(d)) {
                                c.indices.insert(c.indices.end(), {vertex(a), vertex(b), vertex(d)});
                            }
                        }
                        if (!self && !m.indices.empty()) {  // a neighbor without triangles feeds no ring
                            h = absorb(h, it->second.hash);
                        }
                    }
                }
            }
            if (pass == 0) {
                c.own_triangles = static_cast<std::uint32_t>(c.indices.size() / 3);
            }
        }
        c.hash = absorb(h, c.indices.size());
        const auto installed = installed_.find(k);
        if (installed == installed_.end() || installed->second != c.hash) {
            installed_[k] = c.hash;
            update.install.push_back(std::move(c));
        }
    }
    for (auto it = installed_.begin(); it != installed_.end();) {
        const auto w = wanted.find(it->first);
        const auto own = collider_meshes_.find(it->first);
        if (w == wanted.end() || !w->second || own == collider_meshes_.end() || own->second.mesh.indices.empty()) {
            update.remove.push_back(it->first);
            ring_inputs_.erase(it->first);
            it = installed_.erase(it);
        } else {
            ++it;
        }
    }
    stats.installed = static_cast<std::uint32_t>(update.install.size());
    stats.removed = static_cast<std::uint32_t>(update.remove.size());
    if (sink_ != nullptr && (!update.install.empty() || !update.remove.empty())) {
        sink_->submit(std::move(update));
    }
    if (settings_.asynchronous && !collider_prefetch_ && !probes.empty()) {
        launch_collider_prefetch(probes, jobs);
    }
    return stats;
}

}  // namespace veach::voxel
