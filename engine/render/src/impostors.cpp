// Impostors (veach/render/impostors.hpp, ADR 0149): the bake's CPU side. The bake itself is the scene renderer's
// impostor pass (scene_renderer.cpp, realtime_visibility.slang's impostor_bake_*).

#include <veach/render/impostors.hpp>

#include <veach/render/mesh_store.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace veach::render {

bool ImpostorBakeState::submitted() const {
    const std::scoped_lock lock(mutex_);
    return submitted_;
}

void ImpostorBakeState::set_submitted() {
    const std::scoped_lock lock(mutex_);
    submitted_ = true;
}

bool ImpostorBakeState::done() const {
    const std::scoped_lock lock(mutex_);
    return done_;
}

void ImpostorBakeState::finish(Result<ImpostorAtlas> atlas) {
    const std::scoped_lock lock(mutex_);
    done_ = true;
    result_ = std::move(atlas);
}

std::optional<Result<ImpostorAtlas>> ImpostorBakeState::take() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(result_, std::nullopt);
}

math::vec3 impostor_frame_direction(std::uint32_t i, std::uint32_t j) {
    // impostor_decode (shaders/veach/impostor.slang) at the grid's corner (i, j).
    const float last = static_cast<float>(impostor_frames - 1);
    const math::vec2 e = math::vec2(static_cast<float>(i), static_cast<float>(j)) / last * 2.0f - 1.0f;
    const math::vec2 p = math::vec2(e.x + e.y, e.x - e.y) * 0.5f;
    const float y = std::max(1.0f - std::abs(p.x) - std::abs(p.y), 0.0f);
    return math::normalize(math::vec3(p.x, y, p.y));
}

void impostor_quad(MeshData& data, const math::vec3& center, const math::vec3& up, const math::vec3& x_axis,
                   float radius, std::uint32_t slot) {
    const auto first = static_cast<std::uint32_t>(data.vertices.size());
    for (const auto& [u, v] :
         std::array<std::array<float, 2>, 4>{{{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}}}) {
        MeshVertex vertex;
        // The corner of an upright square facing the model's z: triangles with an area, so the mesh's bounds and its
        // meshlets' spheres are those of the quads (the shader recovers the center from the corner).
        const math::vec3 p = center + (x_axis * (2.0f * u - 1.0f) + up * (2.0f * v - 1.0f)) * radius;
        vertex.position = {p.x, p.y, p.z};
        vertex.normal = {up.x, up.y, up.z};
        vertex.tangent = {x_axis.x, x_axis.y, x_axis.z, radius};
        vertex.uv = {u, v};
        data.vertices.push_back(vertex);
    }
    // Wound so the side the shader turns toward the viewer is the front (impostor_corner).
    data.indices.insert(data.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    if (!data.triangle_slots.empty() || slot != 0) {
        data.triangle_slots.resize(data.indices.size() / 3 - 2, 0u);
        data.triangle_slots.insert(data.triangle_slots.end(), {slot, slot});
    }
    // Turned toward the viewer, a corner moves at most the square's diagonal, plus its lift (impostor_lift).
    data.impostor_reach = std::max(data.impostor_reach, radius * (2.83f + 0.4f));
}

namespace {

struct Texel {
    math::vec3 color{0.0f};   ///< linear
    math::vec3 normal{0.0f};  ///< unit where covered
    float share = 0.0f;       ///< transmission
    float alpha = 0.0f;       ///< coverage
};

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

std::byte linear_to_srgb_byte(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<std::byte>(static_cast<std::uint32_t>(std::lround(s * 255.0f)));
}

std::byte unorm_byte(float c) {
    return static_cast<std::byte>(static_cast<std::uint32_t>(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f)));
}

/// Gives uncovered texels the mean color, normal and share of their covered (or already grown) neighbors in the same
/// frame, `rounds` times: bilinear filtering at a silhouette then blends toward the model's own color, not black.
void grow(std::vector<Texel>& level, std::uint32_t size, std::uint32_t frame, std::uint32_t rounds) {
    std::vector<std::uint8_t> known(level.size());
    for (std::size_t i = 0; i < level.size(); ++i) {
        known[i] = level[i].alpha > 0.0f ? 1 : 0;
    }
    for (std::uint32_t r = 0; r < rounds; ++r) {
        std::vector<std::uint8_t> next = known;
        std::vector<Texel> out = level;
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const std::size_t i = std::size_t{y} * size + x;
                if (known[i] != 0) {
                    continue;
                }
                const std::uint32_t fx = x / frame * frame;
                const std::uint32_t fy = y / frame * frame;
                Texel sum;
                float n = 0.0f;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = static_cast<int>(x) + dx;
                        const int ny = static_cast<int>(y) + dy;
                        if (nx < static_cast<int>(fx) || ny < static_cast<int>(fy) ||
                            nx >= static_cast<int>(fx + frame) || ny >= static_cast<int>(fy + frame)) {
                            continue;
                        }
                        const std::size_t j = static_cast<std::size_t>(ny) * size + static_cast<std::size_t>(nx);
                        if (known[j] == 0) {
                            continue;
                        }
                        sum.color += level[j].color;
                        sum.normal += level[j].normal;
                        sum.share += level[j].share;
                        n += 1.0f;
                    }
                }
                if (n > 0.0f) {
                    out[i].color = sum.color / n;
                    out[i].normal =
                        math::length(sum.normal) > 1e-6f ? math::normalize(sum.normal) : math::vec3(0, 1, 0);
                    out[i].share = sum.share / n;
                    next[i] = 1;
                }
            }
        }
        level = std::move(out);
        known = std::move(next);
    }
}

}  // namespace

Result<ImpostorAtlas> impostor_atlas(std::span<const std::byte> albedo, std::span<const std::byte> normal) {
    const std::uint32_t size = impostor_frames * impostor_frame_texels;
    const std::uint32_t baked = size * impostor_bake_scale;
    const std::size_t bytes = std::size_t{baked} * baked * 4;
    if (albedo.size() < bytes || normal.size() < bytes) {
        return make_error(
            ErrorCode::render_mesh_invalid,
            std::format("an impostor bake read back {} and {} bytes, {} expected", albedo.size(), normal.size(), bytes),
            "The bake's targets are rgba8 of impostor_frames x impostor_frame_texels x "
            "impostor_bake_scale texels on a side.");
    }
    std::array<float, 256> decode{};
    for (std::size_t i = 0; i < decode.size(); ++i) {
        decode.at(i) = srgb_to_linear(static_cast<float>(i) / 255.0f);
    }
    const auto byte_at = [](std::span<const std::byte> s, std::size_t i) {
        return std::to_integer<std::uint32_t>(s[i]);
    };

    // The finest mip: each texel the coverage-weighted mean of its bake samples.
    std::vector<std::vector<Texel>> levels;
    {
        std::vector<Texel> level(std::size_t{size} * size);
        constexpr float samples = static_cast<float>(impostor_bake_scale * impostor_bake_scale);
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                Texel t;
                for (std::uint32_t sy = 0; sy < impostor_bake_scale; ++sy) {
                    for (std::uint32_t sx = 0; sx < impostor_bake_scale; ++sx) {
                        const std::size_t i =
                            (std::size_t{y * impostor_bake_scale + sy} * baked + (x * impostor_bake_scale + sx)) * 4;
                        const float w = static_cast<float>(byte_at(albedo, i + 3)) / 255.0f;
                        if (w <= 0.0f) {
                            continue;
                        }
                        t.color += w * math::vec3(decode.at(byte_at(albedo, i)), decode.at(byte_at(albedo, i + 1)),
                                                  decode.at(byte_at(albedo, i + 2)));
                        t.normal += w * (math::vec3(static_cast<float>(byte_at(normal, i)),
                                                    static_cast<float>(byte_at(normal, i + 1)),
                                                    static_cast<float>(byte_at(normal, i + 2))) /
                                             127.5f -
                                         1.0f);
                        t.share += w * static_cast<float>(byte_at(normal, i + 3)) / 255.0f;
                        t.alpha += w;
                    }
                }
                if (t.alpha > 0.0f) {
                    t.color /= t.alpha;
                    t.share /= t.alpha;
                    t.normal = math::length(t.normal) > 1e-6f ? math::normalize(t.normal) : math::vec3(0, 1, 0);
                    t.alpha /= samples;
                }
                level[std::size_t{y} * size + x] = t;
            }
        }
        levels.push_back(std::move(level));
    }
    // Coarser mips, each texel the coverage-weighted mean of four, never across a frame's edge (frames are a power of
    // two texels wide).
    for (std::uint32_t k = 1; k < impostor_mips; ++k) {
        const std::uint32_t from = size >> (k - 1);
        const std::uint32_t to = size >> k;
        const std::vector<Texel>& fine = levels.back();
        std::vector<Texel> level(std::size_t{to} * to);
        for (std::uint32_t y = 0; y < to; ++y) {
            for (std::uint32_t x = 0; x < to; ++x) {
                Texel t;
                for (std::uint32_t s = 0; s < 4; ++s) {
                    const Texel& f = fine[std::size_t{y * 2 + s / 2} * from + (x * 2 + s % 2)];
                    t.color += f.alpha * f.color;
                    t.normal += f.alpha * f.normal;
                    t.share += f.alpha * f.share;
                    t.alpha += f.alpha;
                }
                if (t.alpha > 0.0f) {
                    t.color /= t.alpha;
                    t.share /= t.alpha;
                    t.normal = math::length(t.normal) > 1e-6f ? math::normalize(t.normal) : math::vec3(0, 1, 0);
                    t.alpha *= 0.25f;
                }
                level[std::size_t{y} * to + x] = t;
            }
        }
        levels.push_back(std::move(level));
    }

    // Coverage kept in every mip (ADR 0133): averaged coverage drops below the alpha test's cutoff where a crown thins
    // out, so a tree a few texels tall would vanish. Each coarser mip's alpha is scaled per frame so the share of its
    // texels passing the cutoff is the finest mip's.
    {
        constexpr float cutoff = 0.5f;
        const std::uint32_t frame0 = impostor_frame_texels;
        for (std::uint32_t f = 0; f < impostor_frames * impostor_frames; ++f) {
            const std::uint32_t fx = f % impostor_frames;
            const std::uint32_t fy = f / impostor_frames;
            const auto passing = [&](const std::vector<Texel>& level, std::uint32_t k, float scale) {
                const std::uint32_t n = frame0 >> k;
                const std::uint32_t s = size >> k;
                std::uint32_t count = 0;
                for (std::uint32_t y = 0; y < n; ++y) {
                    for (std::uint32_t x = 0; x < n; ++x) {
                        count += level[std::size_t{fy * n + y} * s + (fx * n + x)].alpha * scale >= cutoff ? 1u : 0u;
                    }
                }
                return static_cast<float>(count) / static_cast<float>(n * n);
            };
            const float target = passing(levels[0], 0, 1.0f);
            for (std::uint32_t k = 1; k < impostor_mips; ++k) {
                float lo = 0.25f;
                float hi = 8.0f;
                for (int step = 0; step < 16; ++step) {
                    const float mid = 0.5f * (lo + hi);
                    (passing(levels[k], k, mid) < target ? lo : hi) = mid;
                }
                const std::uint32_t n = frame0 >> k;
                const std::uint32_t s = size >> k;
                for (std::uint32_t y = 0; y < n; ++y) {
                    for (std::uint32_t x = 0; x < n; ++x) {
                        Texel& t = levels[k][std::size_t{fy * n + y} * s + (fx * n + x)];
                        t.alpha = std::min(t.alpha * hi, 1.0f);
                    }
                }
            }
        }
    }

    ImpostorAtlas atlas;
    atlas.albedo.format = TextureFormat::rgba8_srgb;
    atlas.normal.format = TextureFormat::rgba8_unorm;
    atlas.albedo.width = atlas.albedo.height = size;
    atlas.normal.width = atlas.normal.height = size;
    for (std::uint32_t k = 0; k < impostor_mips; ++k) {
        const std::uint32_t s = size >> k;
        std::vector<Texel>& level = levels[k];
        grow(level, s, impostor_frame_texels >> k, 4);
        std::vector<std::byte> a(std::size_t{s} * s * 4);
        std::vector<std::byte> n(std::size_t{s} * s * 4);
        for (std::size_t i = 0; i < level.size(); ++i) {
            const Texel& t = level[i];
            a[i * 4 + 0] = linear_to_srgb_byte(t.color.x);
            a[i * 4 + 1] = linear_to_srgb_byte(t.color.y);
            a[i * 4 + 2] = linear_to_srgb_byte(t.color.z);
            a[i * 4 + 3] = unorm_byte(t.alpha);
            const math::vec3 m = math::length(t.normal) > 1e-6f ? t.normal : math::vec3(0.0f, 1.0f, 0.0f);
            n[i * 4 + 0] = unorm_byte(m.x * 0.5f + 0.5f);
            n[i * 4 + 1] = unorm_byte(m.y * 0.5f + 0.5f);
            n[i * 4 + 2] = unorm_byte(m.z * 0.5f + 0.5f);
            n[i * 4 + 3] = unorm_byte(t.share);
        }
        atlas.albedo.mips.push_back(std::move(a));
        atlas.normal.mips.push_back(std::move(n));
    }
    return atlas;
}

}  // namespace veach::render
