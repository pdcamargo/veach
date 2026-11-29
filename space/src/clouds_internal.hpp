#pragma once

// The toolbox's clouds (space/src/clouds.cpp, docs/specs/clouds/spec.md): the renderer's CloudFrame from the canonical
// weather of the sky's body. UniverseModule registers the extractor.

#include <veach/core/jobs.hpp>
#include <veach/render/clouds.hpp>
#include <veach/render/renderer.hpp>
#include <veach/space/clouds.hpp>

#include <veach/veach.hpp>

#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

namespace veach::space {

class UniverseWorld;
struct StarSystem;

/// A weather map being built on a background job (VCH-170): installed a fixed number of extractions after it was
/// launched (waiting for it only if it is late), so headless runs stay frame-exact and windowed ones never stall.
struct CloudMapBuild {
    std::vector<render::CloudColumn> columns;
    std::int64_t tick = 0;
    std::uint64_t ready_at = 0;  ///< the extraction that installs it
    math::dvec3 center{0.0, 1.0, 0.0}, e1{1.0, 0.0, 0.0}, e2{0.0, 0.0, 1.0};
    double extent = 0.0;
    std::unique_ptr<TaskGroup> group;  ///< last: destroyed (and so waited for) before what its job writes
};

/// What the clouds' extractor keeps between frames: the weather maps and the wind's drift.
struct CloudExtraction {
    std::uint32_t body = std::numeric_limits<std::uint32_t>::max();
    const StarSystem* system = nullptr;
    render::CloudDrift drift;
    std::shared_ptr<const std::vector<render::CloudColumn>> cube;
    std::int64_t cube_tick = 0;
    std::uint64_t cube_key = 0;
    std::shared_ptr<const std::vector<render::CloudColumn>> local;
    std::int64_t local_tick = 0;
    std::uint64_t local_key = 0;
    math::dvec3 local_center{0.0, 1.0, 0.0};
    math::dvec3 local_e1{1.0, 0.0, 0.0};
    math::dvec3 local_e2{0.0, 0.0, 1.0};
    double local_extent = 0.0;
    std::uint64_t serial = 0;
    std::uint64_t extractions = 0;
    std::unique_ptr<CloudMapBuild> cube_build, local_build;  ///< last: their jobs finish before the rest goes
};

/// The CloudFrame of the sky's body (the nearest with air): its canonical weather's coverage, kind, rain, storms and
/// heights on a whole-body map and a finer one around the camera, the wind at the clouds' height carrying their
/// shapes, and the aurora's data from the star and the body. The Clouds and Aurora components override.
void extract_clouds(const World& world, const UniverseWorld& u, CloudExtraction& x, render::RenderWorld& out);

}  // namespace veach::space
