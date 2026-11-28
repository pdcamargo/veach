// The canonical sea in the renderer (veach/runtime/ocean.hpp).

#include <veach/runtime/ocean.hpp>

#include <veach/core/hash.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>

namespace veach {

namespace {

constexpr double half_pi = 1.5707963267948966192313216916398;

// The GPU evaluates the canonical bands as veach::water defines them.
static_assert(render::ocean_band_grid[0] == water::canonical_bands[0].grid);
static_assert(render::ocean_band_grid[1] == water::canonical_bands[1].grid);
static_assert(render::ocean_band_radius[0] == water::canonical_bands[0].radius);
static_assert(render::ocean_band_radius[1] == water::canonical_bands[1].radius);

std::uint64_t bits(double v) {
    return std::bit_cast<std::uint64_t>(v);
}

}  // namespace

render::OceanFrame OceanFrames::build(const water::Ocean& ocean, const OceanView& view) {
    const water::OceanDesc& d = ocean.desc();
    render::OceanFrame f;
    f.surface = view.surface;
    f.radius_m = d.radius_m;
    const double distance = std::sqrt(math::dot(view.camera_body_fixed, view.camera_body_fixed));
    const math::dvec3 n = distance > 0.0 ? view.camera_body_fixed / distance : math::dvec3(0.0, 1.0, 0.0);
    f.camera_direction = n;
    f.camera_height_m = distance - d.radius_m;
    // The footpoint, camera-relative: the camera minus its height along the radial.
    f.footpoint = view.camera_render - math::vec3(view.render_from_body * (n * (distance - d.radius_m)));
    f.render_from_body = math::mat3(view.render_from_body);
    f.tick = view.tick;
    f.fraction = view.fraction;
    f.choppiness = static_cast<float>(d.waves.choppiness);
    f.blend_band_m = d.blend_band_m;
    f.sea_cells = d.sea_state.cells;
    for (std::uint32_t i = 0; i < water::chart_faces; ++i) {
        const water::ChartFace& face = water::chart_face(i);
        f.faces.at(i) = {face.normal, face.s, face.t};
    }

    // The sea states of the cells whose bilinear quads the rings touch (water::Ocean::sea_state's corners), per face:
    // the bounding box of the corners of the footpoint and of points on the rings.
    const std::uint32_t cells = d.sea_state.cells;
    const double reach = render::ocean_ring_reach(d.radius_m, f.camera_height_m) / d.radius_m;
    const std::uint64_t settings = veach::hash(d.waves.seed, bits(d.waves.gravity), bits(d.waves.fetch_m),
                                               bits(d.waves.swell), bits(d.waves.spread), bits(d.waves.choppiness));
    const math::dvec3 helper = std::abs(n.y) < 0.9 ? math::dvec3(0.0, 1.0, 0.0) : math::dvec3(1.0, 0.0, 0.0);
    const math::dvec3 e1 = math::normalize(math::cross(helper, n));
    const math::dvec3 e2 = math::cross(n, e1);
    constexpr std::uint32_t none = ~0u;
    std::array<std::array<std::uint32_t, 4>, water::chart_faces> box{};  // i min, i max, j min, j max
    box.fill({none, 0u, none, 0u});
    const auto corner = [&](double angle) {
        const double u = std::clamp((angle + half_pi / 2.0) / half_pi * static_cast<double>(cells) - 0.5, 0.0,
                                    static_cast<double>(cells - 1));
        const auto i0 = static_cast<std::uint32_t>(std::floor(u));
        return cells > 1 ? std::min(i0, cells - 2) : 0u;
    };
    const auto touch = [&](const math::dvec3& p) {
        const water::ChartBlend blend = water::chart_blend(p, d.blend_band_m / d.radius_m);
        for (std::uint32_t k = 0; k < blend.count; ++k) {
            const water::ChartWeight& w = blend.faces.at(k);
            auto& b = box.at(w.face);
            const std::uint32_t i = corner(w.angles.x);
            const std::uint32_t j = corner(w.angles.y);
            b[0] = b[0] == none ? i : std::min(b[0], i);
            b[1] = std::max(b[1], std::min(i + 1, cells - 1));
            b[2] = b[2] == none ? j : std::min(b[2], j);
            b[3] = std::max(b[3], std::min(j + 1, cells - 1));
        }
    };
    touch(n);
    for (const double fraction : {0.25, 0.5, 1.0}) {
        const double theta = std::min(reach * fraction, 3.0);
        for (int k = 0; k < 48; ++k) {
            const double phi = 6.283185307179586 * k / 48.0;
            touch(n * std::cos(theta) + (e1 * std::cos(phi) + e2 * std::sin(phi)) * std::sin(theta));
        }
    }
    std::map<water::SeaKey, std::vector<float>> slots;
    for (std::uint32_t face = 0; face < water::chart_faces; ++face) {
        const auto& b = box.at(face);
        if (b[0] == none) {
            continue;
        }
        const auto state = ocean.face_sea_state(face, view.tick);
        for (std::uint32_t j = b[2]; j <= b[3]; ++j) {
            for (std::uint32_t i = b[0]; i <= b[1]; ++i) {
                for (const water::KeyWeight& k : (*state)[std::size_t{j} * cells + i]) {
                    if (k.key.speed != 0 && k.weight > 0.0 && !slots.contains(k.key)) {
                        slots[k.key] = std::vector<float>(std::size_t{cells} * cells, 0.0f);
                    }
                }
            }
        }
    }
    for (auto& [key, weights] : slots) {
        const auto state = ocean.face_sea_state(key.face, view.tick);
        for (std::size_t c = 0; c < weights.size(); ++c) {
            double w = 0.0;
            for (const water::KeyWeight& k : (*state)[c]) {
                w += k.key == key ? k.weight : 0.0;
            }
            weights[c] = static_cast<float>(w);
        }
        render::OceanFrame::Slot slot;
        slot.key = veach::hash(settings, key.face, key.speed, key.direction);
        slot.face = key.face;
        slot.weights = std::move(weights);
        const auto spectrum = ocean.spectrum(key);
        for (std::size_t b = 0; b < 2; ++b) {
            const water::BandSpectrum& band = spectrum->bands.at(b);
            const std::int32_t r = band.layout.radius;
            const auto side = static_cast<std::size_t>(2 * r + 1);
            std::vector<render::OceanWave>& out = slot.waves.at(b);
            out.assign(side * side, {});
            for (const water::Wave& w : band.waves) {
                render::OceanWave& g =
                    out[static_cast<std::size_t>(w.iy + r) * side + static_cast<std::size_t>(w.ix + r)];
                g.h0 = {static_cast<float>(w.h0.re), static_cast<float>(w.h0.im), static_cast<float>(w.h0_minus.re),
                        static_cast<float>(w.h0_minus.im)};
                g.m = w.m;
            }
        }
        f.slots.push_back(std::move(slot));
    }

    for (const water::TideRaiser& r : ocean.tide_raisers(view.tick)) {
        f.raisers.emplace_back(math::vec3(r.direction), static_cast<float>(r.amplitude_m));
    }
    if (d.mask && d.mask->cells > 0) {
        const std::uint64_t h = d.mask->hash();
        if (!mask_ || h != mask_hash_) {
            auto reach_bits = std::make_shared<std::vector<std::uint32_t>>(d.mask->reach.begin(), d.mask->reach.end());
            mask_ = std::move(reach_bits);
            mask_hash_ = h;
        }
        f.mask = mask_;
        f.mask_cells = d.mask->cells;
        f.mask_key = mask_hash_;
    }
    f.probes = view.probes;
    return f;
}

bool water_in_reach(const water::Ocean& ocean, const math::dvec3& camera_body_fixed) {
    const water::OceanDesc& d = ocean.desc();
    const double distance = std::sqrt(math::dot(camera_body_fixed, camera_body_fixed));
    if (distance <= 0.0) {
        return false;
    }
    const math::dvec3 n = camera_body_fixed / distance;
    if (ocean.has_water(n)) {
        return true;
    }
    const double reach = std::min(render::ocean_ring_reach(d.radius_m, distance - d.radius_m) / d.radius_m, 3.0);
    const math::dvec3 helper = std::abs(n.y) < 0.9 ? math::dvec3(0.0, 1.0, 0.0) : math::dvec3(1.0, 0.0, 0.0);
    const math::dvec3 e1 = math::normalize(math::cross(helper, n));
    const math::dvec3 e2 = math::cross(n, e1);
    // Rings no farther apart than half a mask cell, so a coast within reach is found.
    const double cell = d.mask && d.mask->cells > 0 ? half_pi / static_cast<double>(d.mask->cells) : reach;
    const int rings = std::clamp(static_cast<int>(std::ceil(reach / (0.5 * cell))), 1, 64);
    for (int r = 1; r <= rings; ++r) {
        const double theta = reach * r / rings;
        const int around = std::clamp(static_cast<int>(std::ceil(6.283185307179586 * theta / (0.5 * cell))), 8, 256);
        for (int k = 0; k < around; ++k) {
            const double phi = 6.283185307179586 * k / around;
            if (ocean.has_water(n * std::cos(theta) + (e1 * std::cos(phi) + e2 * std::sin(phi)) * std::sin(theta))) {
                return true;
            }
        }
    }
    return false;
}

void apply_camera_medium(const water::Ocean& ocean, const math::dvec3& camera_body_fixed, std::int64_t tick,
                         std::uint64_t body_frame, render::RenderView::CameraMedium& medium) {
    if (medium.kind == Medium::interior) {
        return;
    }
    const std::optional<double> height = ocean.height_at(camera_body_fixed, tick);
    if (!height) {
        return;
    }
    const double r = std::sqrt(math::dot(camera_body_fixed, camera_body_fixed));
    const double depth = ocean.desc().radius_m + *height - r;
    if (depth > 0.0) {
        medium.kind = Medium::water;
        medium.body = body_frame;
        medium.depth_m = static_cast<float>(depth);
    }
}

}  // namespace veach
