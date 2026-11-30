// The canonical sea in the renderer (veach/runtime/ocean.hpp).

#include <veach/runtime/ocean.hpp>

#include <veach/core/hash.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/frames.hpp>
#include <veach/ecs/interpolation.hpp>
#include <veach/ecs/services.hpp>
#include <veach/ecs/transform.hpp>
#include <veach/render/renderer.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>

namespace veach {

namespace {

constexpr double half_pi = 1.5707963267948966192313216916398;
/// Higher than any crest of the canonical band (its Hs is 6.7 m at 20 m/s, about 15 m at the 40 m/s cap).
constexpr double max_wave_height_m = 30.0;

// The GPU evaluates the canonical bands as veach::water defines them.
static_assert(render::ocean_band_grid[0] == water::canonical_bands[0].grid);
static_assert(render::ocean_band_grid[1] == water::canonical_bands[1].grid);
static_assert(render::ocean_band_radius[0] == water::canonical_bands[0].radius);
static_assert(render::ocean_band_radius[1] == water::canonical_bands[1].radius);
static_assert(render::ocean_band_grid[2] == water::visual_bands[0].grid);
static_assert(render::ocean_band_grid[3] == water::visual_bands[1].grid);
static_assert(render::ocean_band_radius[2] == water::visual_bands[0].radius);
static_assert(render::ocean_band_radius[3] == water::visual_bands[1].radius);

/// A band's waves, dense over |ix|, |iy| <= radius in (iy, ix) order, as the GPU reads them.
std::vector<render::OceanWave> dense_waves(const water::BandSpectrum& band) {
    const std::int32_t r = band.layout.radius;
    const auto side = static_cast<std::size_t>(2 * r + 1);
    std::vector<render::OceanWave> out(side * side);
    for (const water::Wave& w : band.waves) {
        render::OceanWave& g = out[static_cast<std::size_t>(w.iy + r) * side + static_cast<std::size_t>(w.ix + r)];
        g.h0 = {static_cast<float>(w.h0.re), static_cast<float>(w.h0.im), static_cast<float>(w.h0_minus.re),
                static_cast<float>(w.h0_minus.im)};
        g.m = w.m;
    }
    return out;
}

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
    f.gravity = d.waves.gravity;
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
    // Waves are drawn only where a pixel can show them: within 8 km, or the camera's height, of the footpoint (at
    // most a few sea-state cells at any scale); from higher than 30 km only the footpoint's sea state (its slopes are
    // the glint's roughness). The rest of the rings is the same sea without the waves' displacement.
    const double wave_reach = std::min(reach, std::max(8000.0, f.camera_height_m) / d.radius_m);
    for (const double fraction : {0.25, 0.5, 1.0}) {
        if (f.camera_height_m > 30000.0) {
            break;
        }
        const double theta = std::min(wave_reach * fraction, 3.0);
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
            slot.waves.at(b) = dense_waves(spectrum->bands.at(b));
        }
        // The visual band, drawn once per sea state and kept (VCH-155 phase 5).
        auto& visual = visual_[slot.key];
        if (!visual.waves) {
            const auto bands = water::draw_visual_bands(d.waves, key.face, spectrum->wind_speed, spectrum->wind_angle);
            visual.waves = std::make_shared<const std::array<std::vector<render::OceanWave>, 2>>(
                std::array<std::vector<render::OceanWave>, 2>{dense_waves(bands[0]), dense_waves(bands[1])});
            double drawn = 0.0;
            for (std::size_t b = 0; b < 2; ++b) {
                visual.variance.at(b) = static_cast<float>(water::slope_variance(spectrum->bands.at(b)));
                visual.variance.at(b + 2) = static_cast<float>(water::slope_variance(bands.at(b)));
            }
            for (std::size_t b = 0; b < 4; ++b) {
                drawn += visual.variance.at(b);
            }
            visual.variance[4] =
                static_cast<float>(std::max(water::total_slope_variance(spectrum->wind_speed) - drawn, 0.0));
        }
        visual.frame = frame_;
        slot.visual = visual.waves;
        slot.slope_variance = visual.variance;
        slot.wind_speed = static_cast<float>(spectrum->wind_speed);
        slot.wind_angle = static_cast<float>(spectrum->wind_angle);
        slot.significant_height_m = static_cast<float>(spectrum->significant_height_m);
        slot.peak_wavelength_m = static_cast<float>(spectrum->peak_wavelength_m);
        f.slots.push_back(std::move(slot));
    }

    for (const water::TideRaiser& r : ocean.tide_raisers(view.tick)) {
        f.raisers.emplace_back(math::vec3(r.direction), static_cast<float>(r.amplitude_m));
    }
    if (d.mask && d.mask->cells > 0) {
        // The mask is immutable: hash it (a pass over every cell) only when the ocean holds a different one.
        const bool same = mask_ && mask_source_ == d.mask;
        const std::uint64_t h = same ? mask_hash_ : d.mask->hash();
        mask_source_ = d.mask;
        if (!mask_ || h != mask_hash_) {
            // Where water reaches, then the ground above sea level (float bits): the coastline seen from far away.
            auto reach_bits = std::make_shared<std::vector<std::uint32_t>>(d.mask->reach.begin(), d.mask->reach.end());
            for (const float g : d.mask->ground_m) {
                reach_bits->push_back(std::bit_cast<std::uint32_t>(g));
            }
            mask_ = std::move(reach_bits);
            mask_hash_ = h;
        }
        f.mask = mask_;
        f.mask_cells = d.mask->cells;
        f.mask_key = mask_hash_;
    }
    f.probes = view.probes;
    // Sea states not drawn for a while are let go.
    ++frame_;
    std::erase_if(visual_, [&](const auto& v) { return frame_ - v.second.frame > 600; });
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
    // Well above the still level no wave reaches the camera: the waves' grids (a few per sea state at the point, every
    // tick) are not evaluated for nothing.
    const double distance = std::sqrt(math::dot(camera_body_fixed, camera_body_fixed));
    if (distance <= 0.0 ||
        distance - ocean.desc().radius_m - ocean.tide_at(camera_body_fixed / distance, tick) > max_wave_height_m) {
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

namespace {

/// What OceanModule keeps between frames: each OceanBody's sea, rebuilt when its component changes.
struct OceanBodies {
    struct Entry {
        std::uint64_t key = 0;
        std::shared_ptr<const water::Ocean> ocean;
    };
    std::map<std::uint64_t, Entry> seas;
    OceanFrames frames;
};

std::uint64_t key_of(const OceanBody& b) {
    return veach::hash(bits(b.radius), bits(b.wind_speed), bits(b.wind_heading), static_cast<std::uint64_t>(b.seed),
                       bits(b.gravity));
}

}  // namespace

OceanModule::OceanModule(World& world) {
    world.module<OceanModule>();
    world.component<OceanBody>()
        .member(&OceanBody::radius, "radius")
        .member(&OceanBody::wind_speed, "wind_speed")
        .member(&OceanBody::wind_heading, "wind_heading")
        .member(&OceanBody::seed, "seed")
        .member(&OceanBody::gravity, "gravity")
        .add<Scriptable>();
    auto* renderer = services(world).find<render::Renderer>();
    if (renderer == nullptr) {
        return;  // no renderer (a server): the component is only data
    }
    auto state = std::make_shared<OceanBodies>();
    renderer->add_extractor("ocean_bodies", [state](const World& w, render::RenderWorld& out) {
        if (out.views.empty()) {
            return;
        }
        render::RenderView& view = out.views.front();
        const std::int64_t tick = static_cast<std::int64_t>(w.get<Time>().fixed_step);
        const std::pair<std::int64_t, double> shown = render_tick(w);  // the waves at the moment the frame shows
        const Entity render_frame = out.space.frame != 0 ? Entity(w, out.space.frame) : Entity{};
        bool drawn = false;
        w.each([&](Entity e, const OceanBody& body, const FrameTransform& at) {
            OceanBodies::Entry& entry = state->seas[e.id()];
            const std::uint64_t key = key_of(body);
            if (!entry.ocean || entry.key != key) {
                water::OceanDesc d;
                d.radius_m = std::max(body.radius, 1.0);
                d.waves.seed = static_cast<std::uint64_t>(body.seed);
                d.waves.gravity = body.gravity;
                d.wind =
                    std::make_shared<water::SteadyWind>(body.wind_speed, body.wind_heading * 3.14159265358979 / 180.0);
                entry.ocean = std::make_shared<const water::Ocean>(std::move(d));
                entry.key = key;
            }
            if (drawn) {
                return;  // one sea per view
            }
            const Entity from = at.frame != 0 ? Entity(w, at.frame) : Entity{};
            const Result<FramePose> pose = frame_pose(w, from, render_frame);
            if (!pose) {
                return;
            }
            // The body's center and axes in render space's frame; the camera in the body's (unrotated) frame.
            const math::dvec3 center = pose->point(at.translation);
            const math::dmat3 axes = pose->rotation * math::dmat3(math::mat3_cast(at.rotation()));
            const math::dvec3 camera = out.space.origin + math::dvec3(view.position);
            const math::dvec3 body_fixed = math::transpose(axes) * (camera - center);
            if (math::length(body_fixed) > 64.0 * entry.ocean->desc().radius_m) {
                return;
            }
            apply_camera_medium(*entry.ocean, body_fixed, tick, e.id(), view.medium);
            render::OceanFrame frame = state->frames.build(*entry.ocean, {.camera_body_fixed = body_fixed,
                                                                          .render_from_body = axes,
                                                                          .camera_render = view.position,
                                                                          .tick = shown.first,
                                                                          .fraction = static_cast<float>(shown.second),
                                                                          .surface = e.id()});
            w.each([&](const OceanLook& look) { frame.look = look; });
            out.emplace<render::OceanFrame>(std::move(frame));
            drawn = true;
        });
    });
    renderer->add_feature(std::make_unique<render::OceanSurface>());
}

}  // namespace veach
