// veach: canonical
// A planet's scatter from its biomes (veach/space/scatter.hpp, ADR 0124).

#include <veach/space/scatter.hpp>

#include <veach/core/hash.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace veach::space {

PlanetScatter::PlanetScatter(std::shared_ptr<const PlanetTerrain> planet, std::uint64_t seed, bool palette)
    : planet_(std::move(planet)), seed_(seed), radius_(planet_->radius_m()) {
    for (const PlanetTerrain::ScatterSet& set : planet_->scatter_sets()) {
        const ScatterSpec& spec = *set.spec;
        if ((spec.colors == "palette" && !palette) || (spec.colors == "scanned" && palette)) {
            continue;
        }
        ScatterLayerSpec layer;
        layer.name = set.biome + "/" + spec.id;
        layer.placement.id = hash_id(layer.name);
        layer.placement.density = spec.density;
        layer.placement.spacing_m = spec.spacing_m;
        layer.placement.cluster_m = spec.cluster_m;
        layer.placement.cluster_cover = spec.cluster_cover;
        layer.placement.cluster_edge = spec.cluster_edge;
        layer.placement.cluster_floor = spec.cluster_floor;
        if (!spec.cluster_with.empty()) {
            layer.placement.cluster_id = hash_id(set.biome + "/" + spec.cluster_with);
        }
        layer.placement.cluster_outside = spec.cluster_outside;
        layer.placement.cover = spec.cover;
        layer.placement.patch_m = spec.patch_m;
        for (std::size_t i = 0; i < spec.items.size(); ++i) {
            const ScatterItem& item = spec.items[i];
            layer.placement.items.push_back({.weight = item.weight,
                                             .size_m = item.size_m,
                                             .align = item.align,
                                             .sink_m = item.sink_m,
                                             .variants = item.variants,
                                             .footprint = item.footprint,
                                             .bury = item.bury,
                                             .max_slope_deg = item.max_slope_deg});
            ScatterItemSpec draw;
            draw.preset = item.preset;
            draw.generator = item.generator;
            draw.params = item.params.empty() ? std::string{} : item.params.dump();
            // A handmade model is drawn by a later scatter version (VCH-159 follow-up); its placement already counts.
            draw.seed = hash(seed_, layer.placement.id, i);
            draw.collides = item.collides;
            draw.harvestable = item.harvestable;
            draw.wind = static_cast<float>(item.wind);
            draw.blend_m = static_cast<float>(item.blend_m);
            draw.draw_m = static_cast<float>(item.draw_m);
            layer.items.push_back(std::move(draw));
        }
        layers_.push_back(std::move(layer));
        rules_.push_back({set.biome, set.rules});
    }
}

void PlanetScatter::radii(std::span<const math::dvec3> directions, std::span<double> out) const {
    // Heights are the terrain's at a lattice point near the position: first on the datum, then refined at the ground
    // found there (as planet_point does), so a steep slope is sampled where its ground is.
    std::vector<math::dvec3> at(directions.size());
    for (std::size_t i = 0; i < directions.size(); ++i) {
        at[i] = directions[i] * radius_;
    }
    const std::vector<float> first = planet_->heights(at);
    for (std::size_t i = 0; i < directions.size(); ++i) {
        at[i] = directions[i] * (radius_ + static_cast<double>(first[i]));
    }
    const std::vector<float> second = planet_->heights(at);
    for (std::size_t i = 0; i < directions.size(); ++i) {
        out[i] = radius_ + static_cast<double>(second[i]);
    }
    // The ground is where the voxel terrain's distance crosses zero (negative solid): what its chunks and colliders
    // are meshed from. The biome height is the field before what only the density adds (eroded regions, the finish
    // band), so two Newton steps along the radius land on the drawn surface; a point far off (or not finite) keeps
    // its height and takes no further step. Each step is one batch over the points still stepping (VCH-198).
    const voxel::ProgramDensity* density = planet_->density().get();
    if (density == nullptr) {
        return;
    }
    std::vector<std::size_t> stepping(directions.size());
    for (std::size_t i = 0; i < directions.size(); ++i) {
        stepping[i] = i;
    }
    std::vector<std::array<double, 3>> points;
    std::vector<double> d;
    for (int step = 0; step < 2 && !stepping.empty(); ++step) {
        points.resize(stepping.size());
        d.resize(stepping.size());
        for (std::size_t k = 0; k < stepping.size(); ++k) {
            const math::dvec3 p = directions[stepping[k]] * out[stepping[k]];
            points[k] = {p.x, p.y, p.z};
        }
        density->distances(points, d);
        std::size_t kept = 0;
        for (std::size_t k = 0; k < stepping.size(); ++k) {
            if (std::abs(d[k]) < 50.0) {
                out[stepping[k]] -= d[k];
                stepping[kept++] = stepping[k];
            }
        }
        stepping.resize(kept);
    }
}

bool PlanetScatter::distances(std::span<const math::dvec3> points, std::span<double> out) const {
    const voxel::ProgramDensity* density = planet_->density().get();
    if (density == nullptr) {
        return false;
    }
    std::vector<std::array<double, 3>> at(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        at[i] = {points[i].x, points[i].y, points[i].z};
    }
    density->distances(at, out);
    return true;
}

void PlanetScatter::weights(const nature::ScatterCell& /*cell*/, std::span<const nature::ScatterPoint> points,
                            std::size_t layer_count, std::span<double> out) const {
    std::vector<math::dvec3> at(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        at[i] = points[i].direction * points[i].radius_m;
    }
    const std::vector<TerrainPoint> ground = planet_->query(at);
    // In lakes and rivers, on the last meter of their banks and near them (ADR 0151: open banks, the trees standing
    // back) nothing grows either.
    const std::vector<InlandWater> water =
        planet_->has_inland_water() ? planet_->water_over(at) : std::vector<InlandWater>(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        const TerrainPoint& g = ground[i];
        const double altitude = points[i].radius_m - radius_;
        // Under the sea (ADR 0115) nothing of the land grows: seabed sets are a later kind (VCH-155). Nor at a cave
        // that follows the ground where it opens, or within 1.5 m of it (ADR 0152): a mouth's lip, a skylight's rim.
        if (const std::optional<double> sea = planet_->sea_level_m();
            (sea && altitude < *sea - 0.2) || water[i].depth_m > -1.0 || water[i].bank > 0.11 || g.cave_open_m > -1.5) {
            for (std::size_t l = 0; l < layer_count; ++l) {
                out[i * layer_count + l] = 0.0;
            }
            continue;
        }
        for (std::size_t l = 0; l < layer_count; ++l) {
            double w = 0.0;
            if (l < rules_.size()) {
                double biome = 0.0;
                for (const TerrainPoint::Weight& b : g.biomes) {
                    if (b.biome == rules_[l].biome) {
                        biome = b.weight;
                    }
                }
                if (biome > 0.0) {
                    double best = 0.0;
                    for (const TerrainRule& r : rules_[l].rules) {
                        best = std::max(best, r.strength * r.altitude.at(altitude) * r.slope.at(points[i].slope) *
                                                  r.depth.at(0.0) * r.field0.at(g.temperature_c) *
                                                  r.field1.at(g.moisture));
                    }
                    w = best * biome;
                }
            }
            out[i * layer_count + l] = w;
        }
    }
}

}  // namespace veach::space
