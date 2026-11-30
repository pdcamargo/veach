#pragma once

// A planet's scatter from its biomes (VCH-159, ADR 0124; guide: docs/guides/scatter.md): every biome's scatter sets
// become the engine's scatter layers (veach/runtime/scatter.hpp), and the planet's canonical terrain (PlanetTerrain:
// the same programs as the voxel terrain) answers where the ground is and how much each set grows at a point: its
// rules (slope, altitude, temperature, moisture, as surface slots read them) times its biome's weight there.
// Canonical (ADR 0043): placement on Mac, Windows and a server agrees bit for bit.

#include <veach/runtime/scatter.hpp>
#include <veach/space/biomes.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace veach::space {

class PlanetScatter final : public ScatterSource {
public:
    /// The scatter of the body `planet` describes, seeded by `seed` (the body's terrain seed). Species seeds are
    /// hash(seed, set, item): each planet's oaks differ, one planet's match.
    /// `palette`: the body is drawn in palette colors (sets for "palette" grow, "scanned" ones do not).
    PlanetScatter(std::shared_ptr<const PlanetTerrain> planet, std::uint64_t seed, bool palette);

    [[nodiscard]] double radius_m() const override { return radius_; }
    [[nodiscard]] std::uint64_t seed() const override { return seed_; }
    [[nodiscard]] std::span<const ScatterLayerSpec> layers() const override { return layers_; }
    void radii(std::span<const math::dvec3> directions, std::span<double> out) const override;
    void weights(const nature::ScatterCell& cell, std::span<const nature::ScatterPoint> points, std::size_t layer_count,
                 std::span<double> out) const override;
    /// The voxel terrain's distance field (what its chunks and colliders are meshed from), caves included.
    bool distances(std::span<const math::dvec3> points, std::span<double> out) const override;

private:
    struct Layer {
        std::string biome;
        std::vector<TerrainRule> rules;
    };
    std::shared_ptr<const PlanetTerrain> planet_;
    std::uint64_t seed_ = 0;
    double radius_ = 0.0;
    std::vector<ScatterLayerSpec> layers_;
    std::vector<Layer> rules_;
};

}  // namespace veach::space
