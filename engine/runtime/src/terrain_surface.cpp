// A body's terrain surface (terrain_surface.hpp): slot rules to per-vertex weights, and the TerrainMaterial record.

#include <veach/runtime/terrain_surface.hpp>

#include <veach/core/jobs.hpp>
#include <veach/core/log.hpp>
#include <veach/render/mesh_store.hpp>
#include <veach/rhi/types.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>

namespace veach {

namespace {

/// 0 at e0, 1 at e1, smooth in between (canonical: + - * / only).
double ramp(double x, double e0, double e1) {
    if (e1 <= e0) {
        return x >= e1 ? 1.0 : 0.0;
    }
    if (x <= e0) {
        return 0.0;
    }
    if (x >= e1) {
        return 1.0;
    }
    const double t = (x - e0) / (e1 - e0);
    return t * t * (3.0 - 2.0 * t);
}

}  // namespace

double TerrainWindow::at(double x) const {
    return ramp(x, lo0, lo1) * (1.0 - ramp(x, hi0, hi1));
}

Result<std::shared_ptr<const TerrainSurface>> TerrainSurface::make(std::shared_ptr<const TerrainLayerLibrary> library,
                                                                   TerrainSurfaceDesc desc) {
    if (library == nullptr || desc.slots.empty() || desc.slots.size() > terrain_surface_slots) {
        return make_error(ErrorCode::render_mesh_invalid,
                          std::format("terrain surface '{}' has {} slots{}", desc.name, desc.slots.size(),
                                      library == nullptr ? " and no layer library" : ""),
                          std::format("Give a library and 1 to {} slots: a chunk vertex carries {} weights.",
                                      terrain_surface_slots, terrain_surface_slots));
    }
    for (const TerrainSlot& s : desc.slots) {
        if (s.layer >= library->layers().size()) {
            return make_error(ErrorCode::render_mesh_invalid,
                              std::format("terrain surface '{}' uses layer {}; the library has {}", desc.name, s.layer,
                                          library->layers().size()),
                              "Find layers by name with TerrainLayerLibrary::find.");
        }
    }
    for (std::size_t s = 0; s < desc.slots.size(); ++s) {
        const auto far = std::ranges::count_if(desc.slots[s].rules,
                                               [](const TerrainRule& r) { return r.strength * r.depth.at(0.0) > 0.0; });
        if (far > static_cast<std::ptrdiff_t>(terrain_far_rules)) {
            log::warn("terrain",
                      "terrain surface '{}': slot {} has {} rules that show on untouched ground; far terrain "
                      "evaluates the first {} (ADR 0104)",
                      desc.name, s, far, terrain_far_rules);
        }
    }
    return std::make_shared<const TerrainSurface>(std::move(library), std::move(desc));
}

TerrainSurface::TerrainSurface(std::shared_ptr<const TerrainLayerLibrary> library, TerrainSurfaceDesc desc)
    : library_(std::move(library)), desc_(std::move(desc)) {}

void TerrainSurface::weights(std::span<const TerrainVertexInput> vertices, std::span<std::array<float, 6>> out) const {
    std::vector<std::array<float, 2>> fields(vertices.size(), std::array<float, 2>{0.0f, 0.0f});
    if (desc_.fields) {
        std::vector<math::dvec3> positions(vertices.size());
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            positions[i] = vertices[i].position;
        }
        desc_.fields(positions, fields);
    }
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const TerrainVertexInput& v = vertices[i];
        const math::dvec3& p = v.position;
        double altitude = 0.0;
        math::dvec3 up(0.0, 1.0, 0.0);
        if (desc_.up == TerrainUp::radial) {
            const double r = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
            altitude = r - desc_.datum_m;
            up = r > 0.0 ? p / r : up;
        } else {
            altitude = p.y - desc_.datum_m;
        }
        const math::dvec3 n(v.normal.x, v.normal.y, v.normal.z);
        const double n_length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        const double cos_up = n_length > 0.0 ? (n.x * up.x + n.y * up.y + n.z * up.z) / n_length : 1.0;
        const double slope = 1.0 - cos_up;
        std::array<double, 6> w{};
        double total = 0.0;
        for (std::size_t s = 0; s < desc_.slots.size(); ++s) {
            for (const TerrainRule& rule : desc_.slots[s].rules) {
                w[s] = std::max(w[s], rule.strength * rule.altitude.at(altitude) * rule.slope.at(slope) *
                                          rule.depth.at(v.depth) * rule.field0.at(fields[i][0]) *
                                          rule.field1.at(fields[i][1]));
            }
            total += w[s];
        }
        for (std::size_t s = 0; s < 6; ++s) {
            out[i][s] = total > 0.0 ? static_cast<float>(w[s] / total) : 0.0f;
        }
    }
}

namespace {

/// The layer table's shape (terrain_material.slang): per slot four texels of look, a rule count, then the far rules;
/// the globals; three rows of strata beds (when there are beds) at least a texel per bed and one more wide.
constexpr std::uint32_t table_look = 4;
constexpr std::uint32_t table_rule_texels = 5;
constexpr std::uint32_t table_slots_width = table_look + 1 + terrain_far_rules * table_rule_texels;
constexpr std::uint32_t table_strata_rows = 3;
/// The most beds a surface's strata carry (the table's width).
constexpr std::size_t table_max_beds = 4095;

float sign_not_zero(double x) {
    return x < 0.0 ? -1.0f : 1.0f;
}

}  // namespace

math::vec2 terrain_octahedral_uv(math::dvec3 d) {
    const double l1 = std::abs(d.x) + std::abs(d.y) + std::abs(d.z);
    d = l1 > 0.0 ? d / l1 : math::dvec3(0.0, 1.0, 0.0);
    double u = d.x;
    double v = d.z;
    if (d.y < 0.0) {
        u = (1.0 - std::abs(d.z)) * sign_not_zero(d.x);
        v = (1.0 - std::abs(d.x)) * sign_not_zero(d.z);
    }
    return {static_cast<float>(u * 0.5 + 0.5), static_cast<float>(v * 0.5 + 0.5)};
}

math::dvec3 terrain_octahedral_direction(math::vec2 uv) {
    double u = static_cast<double>(uv.x) * 2.0 - 1.0;
    double v = static_cast<double>(uv.y) * 2.0 - 1.0;
    const double y = 1.0 - std::abs(u) - std::abs(v);
    if (y < 0.0) {
        const double fu = (1.0 - std::abs(v)) * sign_not_zero(u);
        const double fv = (1.0 - std::abs(u)) * sign_not_zero(v);
        u = fu;
        v = fv;
    }
    return math::normalize(math::dvec3(u, y, v));
}

TextureAsset TerrainSurface::table(const std::array<float, 4>* field_ranges) const {
    const TerrainStrata& strata = desc_.strata;
    const std::size_t beds = strata.thickness_m > 0.0 ? std::min(strata.beds.size(), table_max_beds) : std::size_t{0};
    const std::uint32_t rows = terrain_surface_slots + 1 + (beds > 0 ? table_strata_rows : 0u);
    const std::uint32_t table_width = std::max(table_slots_width, static_cast<std::uint32_t>(beds + 1));
    std::vector<math::vec4> texels(std::size_t{table_width} * rows, math::vec4(0.0f));
    const auto at = [&](std::uint32_t row, std::uint32_t column) -> math::vec4& {
        return texels[std::size_t{row} * table_width + column];
    };
    const auto window = [](const TerrainWindow& w) {
        return math::vec4(w.lo0, w.lo1, w.hi0, w.hi1);
    };
    for (std::uint32_t s = 0; s < desc_.slots.size(); ++s) {
        const TerrainSlot& slot = desc_.slots[s];
        const TerrainLayerInfo& info = library_->layers()[slot.layer];
        const float near_tile = info.tile_m;
        const float far_tile = terrain_tile(info.tile_m * 2.7f);  // rarely a whole multiple of the near tile
        // The scan's mean in both modes: a palette slot repaints whatever the scales give (its mean far away) by its
        // luminance over the scan's, so from orbit it shows exactly its palette color.
        at(s, 0) = math::vec4(near_tile, far_tile, static_cast<float>(slot.layer), slot.use_palette ? 1.0f : 0.0f);
        at(s, 1) = math::vec4(info.mean_color, info.mean_luminance);
        at(s, 2) = math::vec4(slot.palette, slot.palette_contrast);
        at(s, 3) = math::vec4(info.mean_roughness * slot.roughness_scale, slot.roughness_scale, info.mean_height,
                              slot.normal_strength);
        // Far rules: depth is 0 on untouched ground, so its window folds into the strength; rules it shuts are left
        // out.
        std::uint32_t count = 0;
        for (const TerrainRule& rule : slot.rules) {
            const auto strength = static_cast<float>(rule.strength * rule.depth.at(0.0));
            if (strength <= 0.0f || count == terrain_far_rules) {
                continue;
            }
            const std::uint32_t c = table_look + 1 + count * table_rule_texels;
            at(s, c) = window(rule.altitude);
            at(s, c + 1) = window(rule.slope);
            at(s, c + 2) = window(rule.field0);
            at(s, c + 3) = window(rule.field1);
            at(s, c + 4) = math::vec4(strength, 0.0f, 0.0f, 0.0f);
            ++count;
        }
        at(s, table_look) = math::vec4(static_cast<float>(count), beds > 0 ? std::clamp(slot.strata, 0.0f, 1.0f) : 0.0f,
                                       std::clamp(slot.rock, 0.0f, 1.0f), 0.0f);
    }
    constexpr std::uint32_t g = terrain_surface_slots;
    at(g, 0) = math::vec4(desc_.fade_start, desc_.fade_end, desc_.ao_strength, desc_.normal_scale);
    // Far terrain: 0 off, 1 radial, 2 flat; whether it needs the field map.
    const bool fields = static_cast<bool>(desc_.fields);
    float mode = desc_.up == TerrainUp::radial ? 1.0f : 2.0f;
    if (fields && (desc_.up != TerrainUp::radial || desc_.field_map_size == 0)) {
        mode = 0.0f;
    }
    at(g, 1) = math::vec4(static_cast<float>(desc_.datum_m), static_cast<float>(desc_.field_map_height_m), mode,
                          fields ? 1.0f : 0.0f);
    at(g, 2) = math::vec4(desc_.far_from_m, desc_.far_to_m, static_cast<float>(desc_.field_map_size), 0.0f);
    if (field_ranges != nullptr) {
        at(g, 3) = math::vec4((*field_ranges)[0], (*field_ranges)[1], (*field_ranges)[2], (*field_ranges)[3]);
    }
    // The strata: where they start, each bed's height, how many; the debris rule. Then per bed its soft color and
    // where its hard part starts, its hard color, and the running sum of the colors below it (in beds), so a pixel
    // averages the beds it spans in two reads (terrain_strata_mean).
    if (beds > 0) {
        at(g, 4) = math::vec4(static_cast<float>(strata.bottom_m), static_cast<float>(strata.thickness_m),
                              static_cast<float>(beds), strata.talus_beds);
        at(g, 5) = math::vec4(strata.bare.lo0, strata.bare.lo1, strata.talus_light, 0.0f);
        math::vec3 sum(0.0f);
        for (std::uint32_t k = 0; k < beds; ++k) {
            const TerrainBed& bed = strata.beds[k];
            const float a = std::clamp(bed.hard_from, 0.0f, 1.0f);
            at(g + 1, k) = math::vec4(bed.soft, a);
            at(g + 2, k) = math::vec4(bed.hard, 0.0f);
            at(g + 3, k) = math::vec4(sum, 0.0f);
            sum += bed.soft * a + bed.hard * (1.0f - a);
        }
        at(g + 3, static_cast<std::uint32_t>(beds)) = math::vec4(sum, 0.0f);
    }
    const TerrainRockDetail& rock = desc_.rock;
    at(g, 6) = math::vec4(rock.block_m, rock.block_height, rock.ledge_m, rock.tilt);
    at(g, 7) = math::vec4(rock.faces.lo0, rock.faces.lo1, rock.crack, 0.0f);
    TextureAsset t;
    t.format = TextureFormat::rgba32_float;
    t.width = table_width;
    t.height = rows;
    t.mips.emplace_back(texels.size() * sizeof(math::vec4));
    std::memcpy(t.mips[0].data(), texels.data(), t.mips[0].size());
    return t;
}

MaterialAsset TerrainSurface::material_asset(AssetId table, AssetId field_map) const {
    MaterialAsset m;
    m.name = desc_.name.empty() ? "terrain" : desc_.name;
    m.kind = "TerrainMaterial";
    m.metallic = 0.0f;
    m.roughness = 0.9f;
    m.normal_texture = table;
    if (field_map != AssetId{}) {
        m.base_color_texture = field_map;  // far terrain's fields (none until attach_field_map)
    }
    m.array_textures = {arrays_[0], arrays_[1]};
    m.custom = math::vec4(static_cast<float>(desc_.slots.size()), desc_.macro_strength, desc_.height_blend,
                          desc_.triplanar_sharpness);
    m.max_anisotropy = rhi::terrain_anisotropy;  // ADR 0090
    return m;
}

Result<AssetId> TerrainSurface::material(render::MeshStore& store) const {
    const std::scoped_lock lock(mutex_);
    if (store_ == &store) {
        return material_;
    }
    auto arrays = library_->textures(store);
    if (!arrays) {
        return std::unexpected(arrays.error());
    }
    auto table_id = store.add_texture(table());
    if (!table_id) {
        return std::unexpected(table_id.error());
    }
    arrays_ = *arrays;
    table_ = *table_id;
    material_ = store.add_material(material_asset(table_, AssetId{}));
    store_ = &store;
    return material_;
}

bool TerrainSurface::needs_field_map() const {
    return desc_.fields && desc_.up == TerrainUp::radial && desc_.field_map_size > 0;
}

void TerrainSurface::bake_field_rows(std::uint32_t first, std::uint32_t count,
                                     std::span<std::array<float, 4>> out) const {
    const std::uint32_t n = desc_.field_map_size;
    std::vector<math::dvec3> positions(std::size_t{n} * 2);
    std::vector<std::array<float, 2>> values(positions.size());
    for (std::uint32_t row = first; row < first + count && row < n; ++row) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const math::vec2 uv((static_cast<float>(i) + 0.5f) / static_cast<float>(n),
                                (static_cast<float>(row) + 0.5f) / static_cast<float>(n));
            const math::dvec3 d = terrain_octahedral_direction(uv);
            positions[2 * i] = d * desc_.datum_m;
            positions[2 * i + 1] = d * (desc_.datum_m + desc_.field_map_height_m);
        }
        desc_.fields(positions, values);
        for (std::uint32_t i = 0; i < n; ++i) {
            out[std::size_t{row} * n + i] = {values[2 * i][0], values[2 * i][1], values[2 * i + 1][0],
                                             values[2 * i + 1][1]};
        }
    }
}

Result<> TerrainSurface::attach_field_map(render::MeshStore& store, std::span<const std::array<float, 4>> raw) const {
    const std::scoped_lock lock(mutex_);
    const std::uint32_t n = desc_.field_map_size;
    if (store_ != &store || raw.size() != std::size_t{n} * n) {
        return make_error(
            ErrorCode::render_mesh_invalid,
            std::format("terrain surface '{}': a field map of {} texels for a {}x{} map", desc_.name, raw.size(), n, n),
            "Call material(store) first, then attach the map bake_field_rows filled.");
    }
    // Each field's range over both shells, then 8 bits across it.
    std::array<float, 2> lo{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    std::array<float, 2> hi{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
    for (const auto& t : raw) {
        for (std::size_t c = 0; c < 4; ++c) {
            lo[c % 2] = std::min(lo[c % 2], t[c]);
            hi[c % 2] = std::max(hi[c % 2], t[c]);
        }
    }
    const std::array<float, 2> range{std::max(hi[0] - lo[0], 1e-6f), std::max(hi[1] - lo[1], 1e-6f)};
    TextureAsset map;
    map.format = TextureFormat::rgba8_unorm;
    map.width = n;
    map.height = n;
    map.mips.emplace_back(raw.size() * 4);
    for (std::size_t i = 0; i < raw.size(); ++i) {
        for (std::size_t c = 0; c < 4; ++c) {
            const float x = std::clamp((raw[i][c] - lo[c % 2]) / range[c % 2], 0.0f, 1.0f);
            map.mips[0][i * 4 + c] = static_cast<std::byte>(static_cast<std::uint8_t>(std::lround(x * 255.0f)));
        }
    }
    auto map_id = store.add_texture(std::move(map));
    if (!map_id) {
        return std::unexpected(map_id.error());
    }
    const std::array<float, 4> ranges{lo[0], range[0], lo[1], range[1]};
    auto table_id = store.add_texture(table(&ranges));
    if (!table_id) {
        return std::unexpected(table_id.error());
    }
    if (Result<> r = store.update_material(material_, material_asset(*table_id, *map_id)); !r) {
        return r;
    }
    static_cast<void>(store.remove_texture(table_));
    table_ = *table_id;
    return {};
}

TerrainFieldBake::TerrainFieldBake(std::shared_ptr<const TerrainSurface> surface, JobSystem& jobs)
    : surface_(std::move(surface)), group_(std::make_unique<TaskGroup>(jobs, JobPriority::background)) {
    const std::uint32_t n = surface_->desc().field_map_size;
    raw_.resize(std::size_t{n} * n);
    constexpr std::uint32_t band = 16;
    const std::uint32_t bands = (n + band - 1) / band;
    left_.store(bands, std::memory_order_release);
    const auto start = std::chrono::steady_clock::now();
    for (std::uint32_t b = 0; b < bands; ++b) {
        group_->run("terrain: field map", [this, b, start] {
            surface_->bake_field_rows(b * band, band, raw_);
            const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
            seconds_.store(took.count(), std::memory_order_release);  // the last band's is the bake's
            left_.fetch_sub(1, std::memory_order_acq_rel);
        });
    }
}

TerrainFieldBake::~TerrainFieldBake() {
    group_->wait();
}

std::vector<std::array<float, 4>> TerrainFieldBake::take() {
    group_->wait();
    return std::move(raw_);
}

}  // namespace veach
