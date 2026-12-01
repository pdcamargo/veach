// The weather in the particles (veach/space/weather_particles.hpp, ADR 0119).

#include <veach/space/weather_particles.hpp>

#include <veach/render/fog.hpp>
#include <veach/space/lightning.hpp>

#include <veach/space/universe.hpp>
#include <veach/space/weather_module.hpp>
#include <veach/space/weather_override.hpp>

#include "clouds_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <vector>

namespace veach::space {

namespace {

/// Where a point of a frame is on a body: the body, and the pose of the frame in the body's fixed frame.
struct BodyPlace {
    const RealizedBody* body = nullptr;
    FramePose fixed_from_frame;
};

std::optional<BodyPlace> place_of(const World& world, const UniverseWorld& universe, Entity frame) {
    if (!universe.ready()) {
        return std::nullopt;
    }
    // The nearest frame up the tree that belongs to a body.
    for (Entity f = frame; f;) {
        if (const RealizedBody* b = universe.body_of_frame(f.id())) {
            Result<FramePose> pose = frame_pose(world, frame, universe.fixed_frame(b->index));
            if (!pose) {
                return std::nullopt;
            }
            return BodyPlace{b, *pose};
        }
        f = frame_of(world, f);
    }
    return std::nullopt;
}

/// The canonical wind at a point of any frame (ADR 0112), in that frame's axes: the air's velocity there, so in an
/// inertial frame the air turns with its body.
class ParticleWeatherWind final : public WindSampler {
public:
    ParticleWeatherWind(const UniverseWorld& universe, Weather& weather) : universe_(&universe), weather_(&weather) {}

    [[nodiscard]] math::dvec3 wind_at(const World& world, Entity frame, const math::dvec3& position) const override {
        const std::optional<BodyPlace> place = place_of(world, *universe_, frame);
        if (!place || !place->body->atmosphere) {
            return math::dvec3(0.0);
        }
        const math::dvec3 p = place->fixed_from_frame.point(position);
        const double r = math::length(p);
        if (r <= 0.0) {
            return math::dvec3(0.0);
        }
        const double height = std::max(r - weather_->ground_radius(place->body->index, p), 0.0);
        const WeatherModel::Air air = weather_->air(place->body->index, p, height, universe_->tick());
        if (air.density <= 0.0) {
            return math::dvec3(0.0);
        }
        // The air at p moves at `wind` in the body frame; seen from `frame`, with the body frame's own motion.
        return place->fixed_from_frame.inverse().velocity_of(p, air.wind);
    }

private:
    const UniverseWorld* universe_;
    Weather* weather_;
};

enum class Falling : std::uint8_t { none, rain, snow, dust, ash };

Falling falling_of(const std::string& kind) {
    if (kind == "rain") {
        return Falling::rain;
    }
    if (kind == "snow") {
        return Falling::snow;
    }
    if (kind == "dust") {
        return Falling::dust;
    }
    if (kind == "ash") {
        return Falling::ash;
    }
    return Falling::none;
}

const char* name_of(Falling f) {
    switch (f) {
        case Falling::rain: return "rain";
        case Falling::snow: return "snow";
        case Falling::dust: return "dust";
        case Falling::ash: return "ash";
        case Falling::none: break;
    }
    return "none";
}

/// The look and the forces of what falls; the terminal speed (m/s) its drag gives under 1 g.
void style(Falling f, ParticleEmitter& e, ParticleForces& forces, ParticleLook& look) {
    e.axes = ParticleAxes::up;
    e.shape = ParticleShape::box;
    e.wrap = true;
    e.spread = 0.0f;
    e.inherit_velocity = 0.0f;
    forces = {};
    look = {};
    look.shadows = true;
    look.lit = 1.0f;
    look.softness = 0.0f;
    look.sort = false;  // thousands of small particles of one color: their order does not show
    // Streaks along the fall in the world: counting the camera's motion, a chase camera swung around the craft turned
    // the rain sideways (the 2026-11-30 playtest).
    look.camera_motion = 0.0f;
    switch (f) {
        case Falling::rain:
            forces.drag = 1.4f;  // terminal 7 m/s
            e.velocity = {0.0f, -7.0f, 0.0f};
            e.speed_jitter = 0.15f;
            e.lifetime = 3.0f;
            look.facing = ParticleFacing::velocity;
            // Streaks a pixel or two wide and a third of a meter long (a camera's exposure of falling drops): thinner
            // and fainter ones vanished under a bright sky. Drops mirror the sky: lighter than the ground.
            look.size_start = look.size_mid = look.size_end = 0.013f;
            look.color_start = look.color_mid = look.color_end = {0.85f, 0.88f, 0.92f};
            look.alpha_start = look.alpha_mid = look.alpha_end = 0.4f;
            look.stretch = 0.05f;
            break;
        case Falling::snow:
            forces.drag = 8.0f;  // terminal 1.2 m/s
            forces.turbulence = 1.5f;
            forces.turbulence_scale = 3.0f;
            e.velocity = {0.0f, -1.2f, 0.0f};
            e.speed_jitter = 0.3f;
            e.lifetime = 10.0f;
            look.size_start = look.size_mid = look.size_end = 0.015f;  // flakes a few pixels wide: visible
            look.size_jitter = 0.4f;
            look.color_start = look.color_mid = look.color_end = {0.9f, 0.92f, 0.95f};
            look.alpha_start = 0.0f;
            look.alpha_mid = look.alpha_end = 0.85f;
            look.mid = 0.05f;
            look.hardness = 0.4f;
            break;
        case Falling::ash:
            forces.drag = 6.0f;
            forces.turbulence = 1.0f;
            forces.turbulence_scale = 4.0f;
            e.velocity = {0.0f, -1.5f, 0.0f};
            e.lifetime = 10.0f;
            look.size_start = look.size_mid = look.size_end = 0.03f;
            look.size_jitter = 0.5f;
            look.color_start = look.color_mid = look.color_end = {0.12f, 0.11f, 0.1f};
            look.alpha_start = 0.0f;
            look.alpha_mid = look.alpha_end = 0.9f;
            look.mid = 0.05f;
            break;
        case Falling::dust:
            forces.gravity = 0.05f;  // suspended: the wind carries it
            forces.drag = 3.0f;
            forces.turbulence = 2.0f;
            forces.turbulence_scale = 6.0f;
            e.velocity = {0.0f, 0.0f, 0.0f};
            e.lifetime = 8.0f;
            look.size_start = 0.3f;
            look.size_mid = 0.6f;
            look.size_end = 0.8f;
            look.size_jitter = 0.4f;
            look.color_start = look.color_mid = look.color_end = {0.62f, 0.5f, 0.36f};
            look.alpha_start = 0.0f;
            look.alpha_mid = 0.12f;
            look.alpha_end = 0.0f;
            look.mid = 0.4f;
            look.softness = 1.0f;
            look.sort = true;
            break;
        case Falling::none: break;
    }
}

/// The splashes' emitter, look and forces (WeatherSplashes): droplets thrown up and out of where a drop lands, a
/// fifth of a second in the air, thin streaks along their flight.
void splash_style(double radius, ParticleEmitter& e, ParticleForces& forces, ParticleLook& look) {
    e.shape = ParticleShape::surface;
    e.axes = ParticleAxes::up;
    e.wrap = false;
    const auto r = static_cast<float>(std::max(radius, 1.0));
    e.extent = math::vec3(r, 1.5f * r, r);  // tall: a chase camera is meters above the ground
    e.velocity = {0.0f, 1.8f, 0.0f};
    e.spread = 0.4f;
    e.speed_jitter = 0.45f;
    e.inherit_velocity = 0.0f;
    e.lifetime = 0.16f;
    e.lifetime_jitter = 0.4f;
    forces = {};
    look = {};
    look.facing = ParticleFacing::velocity;
    look.camera_motion = 0.0f;
    look.stretch = 0.03f;
    look.size_start = look.size_mid = look.size_end = 0.015f;
    look.size_jitter = 0.3f;
    look.color_start = look.color_mid = look.color_end = {0.95f, 0.97f, 1.0f};
    look.alpha_start = 0.85f;
    look.alpha_mid = 0.7f;
    look.alpha_end = 0.0f;
    look.mid = 0.5f;
    look.lit = 1.0f;
    look.shadows = false;
    look.softness = 0.0f;
    look.sort = false;
}

/// The active camera and where it is on a body, or nullopt.
struct CameraPlace {
    BodyPlace place;
    math::dvec3 position{0.0};  ///< body-fixed, m
};
std::optional<CameraPlace> camera_place(const World& world, const UniverseWorld& universe) {
    Entity camera;
    world.each([&](Entity e, const Camera& c, const FrameTransform&) {
        if (!camera && c.active) {
            camera = e;
        }
    });
    if (!camera) {
        return std::nullopt;
    }
    const std::optional<BodyPlace> place = place_of(world, universe, frame_of(world, camera));
    if (!place) {
        return std::nullopt;
    }
    return CameraPlace{*place, place->fixed_from_frame.point(camera.get<FrameTransform>().translation)};
}

std::uint64_t strike_hash(std::uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;
    return x;
}

/// The storms' strokes around the camera (StormLightning): each half second, each 2 km cell of a lattice fixed to the
/// body within the radius strikes with a chance from the storm its drawn clouds have there.
class StrikeSchedule {
public:
    static constexpr std::int64_t slot_ticks = 30;  ///< half a second
    static constexpr double cell_m = 2000.0;

    void step(World world, const UniverseWorld& universe, Weather& weather) {
        StormLightning settings;
        world.each([&](const StormLightning& s) { settings = s; });
        const std::int64_t tick = universe.tick();
        const std::int64_t slot = tick / slot_ticks;
        if (!started_ || slot < slot_ || slot - slot_ > 4) {
            slot_ = slot - 1;  // a jump: strike from now on
            started_ = true;
        }
        const std::optional<CameraPlace> cam = settings.enabled ? camera_place(world, universe) : std::nullopt;
        for (; slot_ < slot; ++slot_) {
            if (cam && cam->place.body->atmosphere) {
                strike(world, universe, weather, settings, *cam, slot_ + 1);
            }
        }
        // Thunder: heard when the sound arrives; the stroke goes two seconds later (after the iteration: the table is
        // locked while it runs).
        std::vector<Entity> spent;
        world.each([&](Entity e, Thunder& t) {
            const std::int64_t arrives = t.tick + static_cast<std::int64_t>(t.delay_s * 60.0);
            t.heard = tick >= arrives;
            if (tick >= arrives + 120 || tick < t.tick) {
                spent.push_back(e);
            }
        });
        for (Entity e : spent) {
            e.destruct();
        }
    }

private:
    void strike(World world, const UniverseWorld& universe, Weather& weather, const StormLightning& settings,
                const CameraPlace& cam, std::int64_t slot) {
        const std::uint32_t body = cam.place.body->index;
        const double s_a = universe.system().scale.s_a;
        const math::dvec3 up = math::normalize(cam.position);
        const math::dvec3 ground = up * weather.ground_radius(body, cam.position);
        math::dvec3 e1 = math::cross(up, math::dvec3(0.0, 1.0, 0.0));
        if (math::dot(e1, e1) < 1e-8) {
            e1 = math::dvec3(1.0, 0.0, 0.0);
        }
        e1 = math::normalize(e1);
        const math::dvec3 e2 = math::cross(up, e1);
        const int reach = static_cast<int>(std::ceil(std::max(settings.radius, 0.0) / cell_m));
        std::set<std::tuple<std::int64_t, std::int64_t, std::int64_t>> cells;
        for (int j = -reach; j <= reach; ++j) {
            for (int i = -reach; i <= reach; ++i) {
                const math::dvec3 g = ground + e1 * (i * cell_m) + e2 * (j * cell_m);
                if (math::length(g - ground) > settings.radius) {
                    continue;
                }
                cells.insert({static_cast<std::int64_t>(std::floor(g.x / cell_m)),
                              static_cast<std::int64_t>(std::floor(g.y / cell_m)),
                              static_cast<std::int64_t>(std::floor(g.z / cell_m))});
            }
        }
        if (seed_ == 0) {
            seed_ = universe.system().realized_hash() | 1u;  // the system's, once
        }
        const std::uint64_t seed = seed_;
        for (const auto& [cx, cy, cz] : cells) {
            std::uint64_t h = strike_hash(seed ^ strike_hash(static_cast<std::uint64_t>(cx) * 0x9E3779B97F4A7C15ull ^
                                                             static_cast<std::uint64_t>(cy) * 0xC2B2AE3D27D4EB4Full ^
                                                             static_cast<std::uint64_t>(cz) * 0x165667B19E3779F9ull ^
                                                             static_cast<std::uint64_t>(slot) * 0x27D4EB2F165667C5ull));
            const auto unit = [&h]() {
                h = strike_hash(h + 0x9E3779B97F4A7C15ull);
                return static_cast<double>(h >> 11) * (1.0 / 9007199254740992.0);
            };
            const double chance = unit();
            if (chance > 0.006 * settings.rate) {
                continue;  // most cells never strike: no weather to sample
            }
            const math::dvec3 corner(static_cast<double>(cx) * cell_m, static_cast<double>(cy) * cell_m,
                                     static_cast<double>(cz) * cell_m);
            const math::dvec3 inside = corner + math::dvec3(unit(), unit(), unit()) * cell_m;
            const math::dvec3 dir = math::normalize(inside);
            const math::dvec3 at = dir * weather.ground_radius(body, inside);
            const WeatherSample w = weather_under_clouds(world, weather, body, at, 2.0, universe.tick(), s_a);
            const double storm = w.storm_kind == Storm::thunderstorm || w.storm_kind == Storm::tropical_cyclone ||
                                         (w.storm > 0.0 && w.precipitation > 3.0)
                                     ? w.storm
                                     : 0.0;
            // A full storm strikes each cell about once a minute (0.006 a half second x storm squared).
            if (chance > 0.006 * settings.rate * storm * storm) {
                continue;
            }
            const bool to_ground = unit() < settings.ground_share;
            const double base = std::max(w.cloud_base, 300.0 * s_a);
            const double top = std::max(w.cloud_top, base + 500.0 * s_a);
            const double distance = math::length(at - cam.position);
            Entity e = world.entity().child_of(universe.fixed_frame(body));
            e.set(Transform{.translation = at});
            e.set(Lightning{.cloud_to_ground = to_ground,
                            .height_m = static_cast<float>(to_ground ? base : base + 0.4 * (top - base)),
                            .intensity = static_cast<float>(0.6 + 0.8 * unit()),
                            .duration = static_cast<float>(0.45 + 0.4 * unit()),
                            .age = -static_cast<float>(unit() * 0.5),  // somewhere in its half second
                            .remove = false,
                            .seed = static_cast<std::uint32_t>(h >> 32)});
            e.set(
                Thunder{.tick = slot * slot_ticks,
                        .distance_m = distance,
                        .delay_s = distance / 343.0,
                        .loudness = std::clamp(
                            std::pow(1.0 - std::min(distance / 25000.0, 1.0), 2.0) * (to_ground ? 1.0 : 0.6), 0.0, 1.0),
                        .cloud_to_ground = to_ground});
        }
    }

    bool started_ = false;
    std::int64_t slot_ = 0;
    std::uint64_t seed_ = 0;
};

/// What falls on the ground under the camera, for the ground's weather (veach::SurfaceWeather, ADR 0145): the drawn
/// clouds' weather on the ground below the camera wherever it is (flying over a storm, the ground under it is wet),
/// with the forced weather sped up by its ground_speed; on the first step, a time skip or a jump, the state the
/// canonical weather's last twelve hours left there.
class GroundWeatherSource final : public SurfaceWeatherSource {
public:
    GroundWeatherSource(const UniverseWorld& universe, Weather& weather) : universe_(&universe), weather_(&weather) {}

    [[nodiscard]] std::optional<SurfaceWeatherInput> sample(const World& world) override {
        Entity camera;
        world.each([&](Entity e, const Camera& c, const FrameTransform&) {
            if (!camera && c.active) {
                camera = e;
            }
        });
        if (!camera) {
            return std::nullopt;
        }
        const std::optional<BodyPlace> place = place_of(world, *universe_, frame_of(world, camera));
        if (!place) {
            return std::nullopt;
        }
        const std::uint32_t body = place->body->index;
        const math::dvec3 p = place->fixed_from_frame.point(camera.get<FrameTransform>().translation);
        const double r = math::length(p);
        if (r <= 0.0) {
            return std::nullopt;
        }
        const math::dvec3 up = p / r;
        const math::dvec3 ground = up * weather_->ground_radius(body, p);
        const std::int64_t tick = universe_->tick();
        SurfaceWeatherInput in;
        if (place->body->atmosphere) {
            const double s_a = universe_->system().scale.s_a;
            const WeatherSample s = weather_under_clouds(world, *weather_, body, ground, 2.0, tick, s_a);
            in = input_of(s);
            for (const ActiveWeatherOverride& o : weather_overrides(world, *universe_, body)) {
                const double w = override_weight(o, ground, place->body->radius);
                in.speed = std::max(in.speed, static_cast<float>(1.0 + (o.ground_speed - 1.0) * w));
            }
        }
        // Time warp: the step stands for the clock's ticks since the last one.
        const bool jumped = !started_ || body != body_ || std::abs(tick - tick_) > std::int64_t{3600} * 60 ||
                            math::length(ground - ground_) > 20000.0;
        in.elapsed_s = started_ && !jumped ? static_cast<double>(std::max<std::int64_t>(tick - tick_, 0)) / 60.0 : 0.0;
        if (jumped && place->body->atmosphere) {
            in.history = history(body, ground, tick);
        }
        started_ = true;
        body_ = body;
        tick_ = tick;
        ground_ = ground;
        return in;
    }

private:
    static SurfaceWeatherInput input_of(const WeatherSample& s) {
        SurfaceWeatherInput in;
        in.temperature = static_cast<float>(s.surface_temperature_c);
        switch (s.precipitation_kind) {
            case Precipitation::rain:
            case Precipitation::sleet:
            case Precipitation::acid_rain:
            case Precipitation::methane_rain: in.rain = static_cast<float>(s.precipitation); break;
            case Precipitation::snow:
            case Precipitation::methane_snow:
            case Precipitation::carbon_dioxide_snow: in.snowfall = static_cast<float>(s.precipitation); break;
            case Precipitation::none: break;
        }
        return in;
    }

    /// The canonical weather's last twelve hours at `ground`, every quarter hour.
    [[nodiscard]] SurfaceWeatherState history(std::uint32_t body, const math::dvec3& ground, std::int64_t tick) const {
        constexpr std::int64_t step = std::int64_t{15} * 60 * 60;  // a quarter hour of ticks
        constexpr int steps = 48;
        const std::shared_ptr<const WeatherModel> model = weather_->model(body);
        SurfaceWeatherState state;
        for (int i = steps; i >= 1; --i) {
            const WeatherSample s = model->sample(model->at(tick - i * step), ground, 2.0);
            state = step_surface_weather(state, input_of(s), static_cast<double>(step) / 60.0);
        }
        return state;
    }

    const UniverseWorld* universe_;
    Weather* weather_;
    bool started_ = false;
    std::uint32_t body_ = 0;
    std::int64_t tick_ = 0;
    math::dvec3 ground_{0.0};
};

/// The fog (veach::Fog, ADR 0150) at the camera: how foggy from the hour (radiation fog forms through the night,
/// peaks around dawn, burns off by late morning and starts again at dusk), the air's humidity, rain and wind, and the
/// canonical weather's own fog; its floor the valley floors around the camera (or the sea), anchored on the body.
class FogWeatherSource final : public FogSource {
public:
    FogWeatherSource(const UniverseWorld& universe, Weather& weather) : universe_(&universe), weather_(&weather) {}

    [[nodiscard]] std::optional<FogInput> sample(const World& world) override {
        Entity camera;
        world.each([&](Entity e, const Camera& c, const FrameTransform&) {
            if (!camera && c.active) {
                camera = e;
            }
        });
        if (!camera) {
            return std::nullopt;
        }
        const std::optional<BodyPlace> place = place_of(world, *universe_, frame_of(world, camera));
        if (!place || !place->body->atmosphere) {
            return std::nullopt;
        }
        const std::uint32_t body = place->body->index;
        const math::dvec3 p = place->fixed_from_frame.point(camera.get<FrameTransform>().translation);
        const double r = math::length(p);
        if (r <= 0.0) {
            return std::nullopt;
        }
        const RealizedBody& b = *place->body;
        if (body != body_) {
            nodes_.clear();
        }
        const math::dvec3 up = p / r;
        const double ground = weather_->ground_radius(body, p);
        const std::int64_t tick = universe_->tick();
        const double s_a = universe_->system().scale.s_a;
        const WeatherSample w = weather_under_clouds(world, *weather_, body, up * ground, 2.0, tick, s_a);
        const UniverseWorld::LocalSun sun = universe_->local_sun(body, p, tick);

        FogInput in;
        const double humid = std::clamp((w.humidity - 0.3) / 0.5, 0.0, 1.0);
        const double rain = w.precipitation_kind == Precipitation::none ? 0.0 : smoothstep(0.3, 6.0, w.precipitation);
        const double calm = smoothstep(14.0, 5.0, math::length(w.wind_10m));
        double amount = hour_fog(sun.local_solar_time) * (0.2 + 0.8 * humid) * calm + 0.35 * rain;
        amount = std::max(amount, w.fog);
        in.amount = static_cast<float>(std::clamp(amount, 0.0, 1.0));
        // The floor: high above the ground the last one stays (from orbit the layer is a film either way).
        if (r - ground < 20000.0) {
            floor_m_ = floor_at(body, b, up);
        }
        in.floor_m = static_cast<float>(floor_m_);
        in.jump = !started_ || body != body_ || std::abs(tick - tick_) > std::int64_t{3600} * 60 ||
                  math::length(p - position_) > 20000.0;
        started_ = true;
        body_ = body;
        tick_ = tick;
        position_ = p;
        return in;
    }

private:
    static double smoothstep(double a, double b, double x) {
        const double t = std::clamp((x - a) / (b - a), 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    }

    /// How foggy the hour makes it (local solar time, hours), 0 to 1: building through the night, thickest from about
    /// 05:00 to 07:00, gone by late morning, starting again from 17:00.
    static double hour_fog(double t) {
        const auto lerp = [](double a, double b, double k) {
            return a + (b - a) * k;
        };
        if (t < 4.0) {
            return lerp(0.45, 0.75, smoothstep(0.0, 4.0, t));
        }
        if (t < 7.0) {
            return lerp(0.75, 1.0, smoothstep(4.0, 6.0, t));
        }
        if (t < 11.0) {
            return lerp(1.0, 0.05, smoothstep(7.0, 10.5, t));
        }
        if (t < 17.0) {
            return 0.05;
        }
        return lerp(0.05, 0.45, smoothstep(17.0, 21.5, t));
    }

    /// The layer's floor (m above the radius) under the camera: trilinear over a lattice anchored on the body, each
    /// node's value the valley floors around it (the mean of the lowest samples of two rings), never below the sea.
    double floor_at(std::uint32_t body, const RealizedBody& b, const math::dvec3& up) {
        const math::dvec3 g = up * b.radius / node_m;
        const math::dvec3 base = math::floor(g);
        const math::dvec3 f = g - base;
        double sum = 0.0;
        for (int k = 0; k < 8; ++k) {
            const std::array<std::int64_t, 3> key{static_cast<std::int64_t>(base.x) + (k & 1),
                                                  static_cast<std::int64_t>(base.y) + ((k >> 1) & 1),
                                                  static_cast<std::int64_t>(base.z) + (k >> 2)};
            const double w = ((k & 1) != 0 ? f.x : 1.0 - f.x) * (((k >> 1) & 1) != 0 ? f.y : 1.0 - f.y) *
                             ((k >> 2) != 0 ? f.z : 1.0 - f.z);
            auto it = nodes_.find(key);
            if (it == nodes_.end()) {
                if (nodes_.size() > 4096) {
                    nodes_.clear();
                }
                const math::dvec3 at(static_cast<double>(key[0]), static_cast<double>(key[1]),
                                     static_cast<double>(key[2]));
                it = nodes_.emplace(key, valley_floor(body, b, math::normalize(at))).first;
            }
            sum += w * it->second;
        }
        return sum;
    }

    /// The valley floors around `up`: the mean of the lowest quarter of the ground over two rings (600 m and 1.4 km)
    /// and the center, in m above the radius; the sea's level where it is higher.
    double valley_floor(std::uint32_t body, const RealizedBody& b, const math::dvec3& up) const {
        const math::dvec3 e1 =
            math::normalize(math::cross(std::abs(up.y) < 0.9 ? math::dvec3(0, 1, 0) : math::dvec3(1, 0, 0), up));
        const math::dvec3 e2 = math::cross(up, e1);
        std::array<double, 17> h{};
        h[0] = weather_->ground_radius(body, up * b.radius) - b.radius;
        for (int i = 0; i < 16; ++i) {
            const double a = static_cast<double>(i) * (2.0 * 3.141592653589793 / 8.0) + (i >= 8 ? 0.39 : 0.0);
            const double d = i < 8 ? 600.0 : 1400.0;
            const math::dvec3 dir = math::normalize(up * b.radius + (e1 * std::cos(a) + e2 * std::sin(a)) * d);
            h.at(static_cast<std::size_t>(i) + 1) = weather_->ground_radius(body, dir * b.radius) - b.radius;
        }
        std::ranges::sort(h);
        const double low = (h[0] + h[1] + h[2] + h[3]) / 4.0;
        const auto planet = universe_->planet(body);
        const std::optional<double> sea = planet ? planet->sea_level_m() : std::nullopt;
        return sea ? std::max(low, *sea) : low;
    }

    static constexpr double node_m = 800.0;  ///< the floor lattice's spacing

    const UniverseWorld* universe_;
    Weather* weather_;
    std::map<std::array<std::int64_t, 3>, double> nodes_;
    double floor_m_ = 0.0;
    bool started_ = false;
    std::uint32_t body_ = 0;
    std::int64_t tick_ = 0;
    math::dvec3 position_{0.0};
};

}  // namespace

WeatherParticlesModule::WeatherParticlesModule(World& world) {
    world.module<WeatherParticlesModule>();
    world.component<WeatherParticles>()
        .member(&WeatherParticles::rain_rate, "rain_rate")
        .member(&WeatherParticles::snow_rate, "snow_rate")
        .member(&WeatherParticles::airborne_rate, "airborne_rate")
        .member(&WeatherParticles::max_rate, "max_rate")
        .member(&WeatherParticles::override_mm_h, "override_mm_h")
        .member(&WeatherParticles::override_kind, "override_kind")
        .member(&WeatherParticles::kind, "kind")
        .add<Scriptable>();
    world.component<StormLightning>()
        .member(&StormLightning::enabled, "enabled")
        .member(&StormLightning::rate, "rate")
        .member(&StormLightning::radius, "radius")
        .member(&StormLightning::ground_share, "ground_share")
        .add<Scriptable>();
    world.component<Thunder>()
        .member(&Thunder::tick, "tick")
        .member(&Thunder::distance_m, "distance_m")
        .member(&Thunder::delay_s, "delay_s")
        .member(&Thunder::loudness, "loudness")
        .member(&Thunder::cloud_to_ground, "cloud_to_ground")
        .member(&Thunder::heard, "heard")
        .add<Scriptable>();
    world.component<WeatherSplashes>()
        .member(&WeatherSplashes::rate, "rate")
        .member(&WeatherSplashes::max_rate, "max_rate")
        .member(&WeatherSplashes::radius, "radius")
        .member(&WeatherSplashes::override_mm_h, "override_mm_h")
        .member(&WeatherSplashes::rain, "rain")
        .add<Scriptable>();

    Services& registry = services(world);
    const auto* universe = registry.find<UniverseWorld>();
    auto* weather = registry.find<Weather>();
    if (universe == nullptr || weather == nullptr) {
        return;
    }
    if (auto* particles = registry.find<ParticleSystem>()) {
        particles->set_wind(std::make_shared<ParticleWeatherWind>(*universe, *weather));
    }
    if (auto* ground = registry.find<SurfaceWeatherSystem>()) {
        ground->set_source(std::make_shared<GroundWeatherSource>(*universe, *weather));
    }
    if (auto* fog = registry.find<FogSystem>()) {
        fog->set_source(std::make_shared<FogWeatherSource>(*universe, *weather));
    }

    // Lightning: the storms' strokes around the camera, and their thunder.
    auto strikes = std::make_shared<StrikeSchedule>();
    world.system("StormLightningStep")
        .kind<phase::PostSimulation>()
        .immediate()
        .run([universe, weather, strikes](Iter& it) {
            if (universe->ready()) {
                strikes->step(it.world(), *universe, *weather);
            }
        });

    // The splashes: the rain under the clouds at the entity, as droplets where it lands.
    world.system<WeatherSplashes, const FrameTransform>("WeatherSplashesStep")
        .kind<phase::PostSimulation>()
        .each([universe, weather](Iter& it, std::size_t row, WeatherSplashes& ws, const FrameTransform& pose) {
            Entity e = it.entity(row);
            if (!e.has<ParticleEmitter>()) {
                return;
            }
            const World w = it.world();
            double rain = 0.0;
            if (ws.override_mm_h >= 0.0) {
                rain = ws.override_mm_h;
            } else if (const auto place = place_of(w, *universe, frame_of(w, e))) {
                const math::dvec3 p = place->fixed_from_frame.point(pose.translation);
                const double height = std::max(math::length(p) - weather->ground_radius(place->body->index, p), 0.0);
                const WeatherSample s = weather_under_clouds(w, *weather, place->body->index, p, height,
                                                             universe->tick(), universe->system().scale.s_a);
                const bool liquid = s.precipitation_kind == Precipitation::rain ||
                                    s.precipitation_kind == Precipitation::sleet ||
                                    s.precipitation_kind == Precipitation::acid_rain ||
                                    s.precipitation_kind == Precipitation::methane_rain;
                rain = liquid ? s.precipitation : 0.0;
            }
            ParticleEmitter emitter = e.get<ParticleEmitter>();
            bool changed = emitter.shape != ParticleShape::surface;
            if (changed) {
                ParticleForces forces;
                ParticleLook look;
                splash_style(ws.radius, emitter, forces, look);
                e.set<ParticleForces>(forces);
                e.set<ParticleLook>(look);
            }
            const auto rate = static_cast<float>(std::clamp(rain * ws.rate, 0.0, ws.max_rate));
            changed = changed || emitter.rate != rate || emitter.enabled != (rate > 0.0f);
            emitter.rate = rate;
            emitter.enabled = rate > 0.0f;
            ws.rain = rain;
            if (changed) {
                e.set<ParticleEmitter>(emitter);
            }
        });

    world.system<WeatherParticles, const FrameTransform>("WeatherParticlesStep")
        .kind<phase::PostSimulation>()
        .each([universe, weather](Iter& it, std::size_t row, WeatherParticles& wp, const FrameTransform& pose) {
            Entity e = it.entity(row);
            if (!e.has<ParticleEmitter>()) {
                return;
            }
            const World w = it.world();
            Falling falling = Falling::none;
            double amount = 0.0;  // mm/h, or the airborne share
            if (wp.override_mm_h >= 0.0) {
                falling = falling_of(wp.override_kind);
                amount = wp.override_mm_h;
            } else if (const auto place = place_of(w, *universe, frame_of(w, e))) {
                const math::dvec3 p = place->fixed_from_frame.point(pose.translation);
                const double height = std::max(math::length(p) - weather->ground_radius(place->body->index, p), 0.0);
                // What falls is what the drawn clouds let fall (they are the weather's, wound by its systems).
                const WeatherSample s = weather_under_clouds(w, *weather, place->body->index, p, height,
                                                             universe->tick(), universe->system().scale.s_a);
                switch (s.precipitation_kind) {
                    case Precipitation::rain:
                    case Precipitation::sleet:
                    case Precipitation::acid_rain:
                    case Precipitation::methane_rain:
                        falling = Falling::rain;
                        amount = s.precipitation;
                        break;
                    case Precipitation::snow:
                    case Precipitation::methane_snow:
                    case Precipitation::carbon_dioxide_snow:
                        falling = Falling::snow;
                        amount = s.precipitation;
                        break;
                    case Precipitation::none:
                        if (s.airborne_kind != Airborne::none && s.airborne > 0.0) {
                            falling = s.airborne_kind == Airborne::ash ? Falling::ash : Falling::dust;
                            amount = s.airborne;
                        }
                        break;
                }
            }
            double rate = 0.0;
            switch (falling) {
                case Falling::rain: rate = amount * wp.rain_rate; break;
                case Falling::snow: rate = amount * wp.snow_rate; break;
                case Falling::dust:
                case Falling::ash: rate = amount * wp.airborne_rate; break;
                case Falling::none: break;
            }
            ParticleEmitter emitter = e.get<ParticleEmitter>();
            const std::string kind = name_of(falling);
            bool changed = kind != wp.kind;
            if (changed) {
                ParticleForces forces;
                ParticleLook look;
                style(falling, emitter, forces, look);
                e.set<ParticleForces>(forces);
                e.set<ParticleLook>(look);
                wp.kind = kind;
            }
            const auto clamped = static_cast<float>(std::clamp(rate, 0.0, wp.max_rate));
            changed = changed || emitter.rate != clamped || emitter.enabled != (falling != Falling::none);
            emitter.rate = clamped;
            emitter.enabled = falling != Falling::none;
            if (changed) {
                e.set<ParticleEmitter>(emitter);
            }
        });
}

}  // namespace veach::space
