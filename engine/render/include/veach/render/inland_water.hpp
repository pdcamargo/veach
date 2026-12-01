#pragma once

// Lakes and rivers on the GPU (docs/adr/0151-lakes-and-rivers-from-drainage.md, docs/guides/water.md): surfaces of
// fresh water drawn in the transparent stage after the sea, from meshes a module builds once per patch of water (the
// toolbox: one per eroded region with rivers and lakes). Each mesh lies at the water's surface (its level per vertex,
// flat over a lake, falling along a river) and reaches a little under the banks: the terrain hides it there, so the
// shoreline is wherever the drawn ground meets the water, per pixel. The look: the sky's reflection and the sun's
// glint off calm water with ripples that drift with the wind on lakes and run with the current on rivers (a flow map
// of two phases), refraction of the bottom through water that absorbs by its depth, its own color and clarity, foam
// where a river runs fast, and the last centimeters fading into the ground.
//
//   render::InlandWaterFrame frame;
//   frame.patches.push_back({.key = mesh_key, .mesh = mesh, .origin = origin_render, .render_from_body = rotation});
//   out.emplace<render::InlandWaterFrame>(std::move(frame));   // in an extractor; InlandWaterSurface draws it
//
// Visual tier: the canonical water (where it is, how deep, its flow) is the generator's (space::PlanetTerrain::
// inland_water); this only draws it.

#include <veach/core/math.hpp>
#include <veach/render/renderer.hpp>
#include <veach/render/scene.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace veach::render {

/// One patch's surface: vertices in the body's axes relative to the patch's origin, and triangles.
struct InlandWaterMesh {
    /// Three per vertex: (position relative to the origin, m; the water's depth there, m, negative under a bank),
    /// (the body's up there; the flow's speed, m/s), (the flow's direction, unit, body axes; 1 on a river, 0 on a
    /// lake).
    std::vector<math::vec4> vertices;
    std::vector<std::uint32_t> indices;
};

struct InlandWaterFrame {
    std::uint64_t surface = 0;  ///< a stable key for temporal AA (forward_surface_id)
    struct Patch {
        std::uint64_t key = 0;  ///< identifies the mesh: a new key uploads it
        std::shared_ptr<const InlandWaterMesh> mesh;
        math::vec3 origin{0.0f};            ///< render space, camera-relative
        math::mat3 render_from_body{1.0f};  ///< rotation: body axes into render space's
    };
    std::vector<Patch> patches;
    double seconds = 0.0;   ///< the water's time (the ripples' and the current's phase)
    InlandWaterLook look;   ///< the InlandWaterLook component's, when a world has one
    math::vec3 wind{0.0f};  ///< the wind at the water, body axes, m/s: the lakes' ripples
};

class InlandWaterSurface final : public RenderFeature {
public:
    InlandWaterSurface();
    ~InlandWaterSurface() override;
    InlandWaterSurface(const InlandWaterSurface&) = delete;
    InlandWaterSurface& operator=(const InlandWaterSurface&) = delete;
    InlandWaterSurface(InlandWaterSurface&&) = delete;
    InlandWaterSurface& operator=(InlandWaterSurface&&) = delete;

    [[nodiscard]] std::string_view name() const override { return "veach.inland_water"; }
    [[nodiscard]] Result<> prepare(rhi::Device& device) override;
    void record(RenderGraph& graph, const FrameContext& frame) override;
    void record_transparent(RenderGraph& graph, const FrameContext& frame, const TransparentStage& stage) override;
    [[nodiscard]] bool reads_opaque_copy() const override { return true; }
    /// After the sea (which draws at 0): a river's mouth meets the sea's surface already drawn.
    [[nodiscard]] int transparent_order() const override { return 1; }

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace veach::render
