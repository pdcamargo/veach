#pragma once

// Impostors (ADR 0149, docs/guides/scatter.md): a model drawn far away as one quad facing the viewer, colored from an
// atlas of the model baked from impostor_frames x impostor_frames directions over the upper hemisphere (hemi-
// octahedral, Brucks 2018): its albedo and coverage, its shading normal and how much light it lets through. The
// renderer bakes a model's mesh with its own materials when a module asks (RenderWorld::impostor_bakes), reads the
// atlas back, and hands it to the module, which adds it to the MeshStore like any texture and draws quads made by
// impostor_quad with a material that samples it (nature's NatureImpostor). Visual tier: never read by gameplay.
//
//   auto state = std::make_shared<veach::render::ImpostorBakeState>();
//   out.impostor_bakes.push_back({.mesh = lod0, .materials = materials, .sphere = sphere, .state = state});
//   ... frames later: if (state->done()) { auto atlas = state->take(); store.add_texture(std::move(atlas->albedo)); }

#include <veach/asset/texture.hpp>
#include <veach/core/error.hpp>
#include <veach/core/ids.hpp>
#include <veach/core/math.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace veach::render {

struct MeshData;

/// Frames per side of the hemi-octahedral grid (shaders/veach/impostor.slang's impostor_frames).
inline constexpr std::uint32_t impostor_frames = 8;
/// Texels per frame in the atlas's finest mip (the atlas is impostor_frames x this on a side).
inline constexpr std::uint32_t impostor_frame_texels = 64;
/// The bake renders at this many times the atlas's resolution; each atlas texel averages its samples (coverage).
inline constexpr std::uint32_t impostor_bake_scale = 2;
/// The atlas's mips: down to frames of 4 texels (coarser ones would mix neighboring frames).
inline constexpr std::uint32_t impostor_mips = 5;

/// What a bake makes: albedo (sRGB) with coverage in alpha, and the shading normal in the model's space (xyz * 0.5 +
/// 0.5) with the share of light its surface lets through in alpha. Both impostor_mips levels, rgba8.
struct ImpostorAtlas {
    TextureAsset albedo;
    TextureAsset normal;
};

/// A bake's progress, shared between the module that asked and the renderer. Thread-safe.
class ImpostorBakeState {
public:
    /// The renderer recorded the bake: it will not record it again.
    [[nodiscard]] bool submitted() const;
    void set_submitted();
    /// The atlas came back (or the bake failed): done() stays true.
    [[nodiscard]] bool done() const;
    void finish(Result<ImpostorAtlas> atlas);
    /// The atlas, once; afterwards null.
    [[nodiscard]] std::optional<Result<ImpostorAtlas>> take();

private:
    mutable std::mutex mutex_;
    bool submitted_ = false;
    bool done_ = false;
    std::optional<Result<ImpostorAtlas>> result_;
};

/// A model to bake: its mesh (MeshStore or cooked) with its materials per slot, and the sphere (object space: center
/// and radius) around it that each frame covers. Asked every frame until the state says submitted.
struct ImpostorBake {
    AssetId mesh;
    std::vector<AssetId> materials;
    math::vec4 sphere{0.0f, 0.0f, 0.0f, 1.0f};
    std::shared_ptr<ImpostorBakeState> state;
};

/// Frame (i, j)'s direction (model space, +Y up, unit): the hemi-octahedral grid's corners, as the shaders decode it.
[[nodiscard]] math::vec3 impostor_frame_direction(std::uint32_t i, std::uint32_t j);

/// Appends one impostor quad to `data`: a model whose capture is centered at `center` with radius `radius` (object
/// space of the mesh), standing along `up` with its x axis along `x_axis` (the model's own axes in that space). Its
/// four vertices carry that (shaders/veach/impostor.slang); `slot` is the material slot (an impostor material).
void impostor_quad(MeshData& data, const math::vec3& center, const math::vec3& up, const math::vec3& x_axis,
                   float radius, std::uint32_t slot);

/// The atlas from a bake's two render targets, read back (rgba8, impostor_frames x impostor_frame_texels x
/// impostor_bake_scale texels on a side, rows top to bottom; albedo sRGB-encoded): each texel the coverage-weighted
/// mean of its samples, the color of uncovered texels grown in from their neighbors (no dark fringes where filtering
/// reaches them), mips kept inside each frame. Fails with render.mesh_invalid on sizes that do not match.
[[nodiscard]] Result<ImpostorAtlas> impostor_atlas(std::span<const std::byte> albedo,
                                                   std::span<const std::byte> normal);

}  // namespace veach::render
