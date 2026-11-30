#include <veach/runtime/grass.hpp>

#include <veach/core/profile.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/reflection.hpp>
#include <veach/ecs/services.hpp>
#include <veach/ecs/transform.hpp>
#include <veach/render/renderer.hpp>

namespace veach {

GrassModule::GrassModule(World& world) {
    world.module<GrassModule>("veach::grass");
    world.component<Grass>()
        .member(&Grass::enabled, "enabled")
        .member(&Grass::thin_m, "thin_m")
        .member(&Grass::density, "density")
        .member(&Grass::wind, "wind")
        .add<Scriptable>();
    world.component<GrassInteractor>()
        .member(&GrassInteractor::enabled, "enabled")
        .member(&GrassInteractor::radius_m, "radius_m")
        .member(&GrassInteractor::strength, "strength")
        .member(&GrassInteractor::reach_m, "reach_m")
        .member(&GrassInteractor::downwash, "downwash")
        .add<Scriptable>();

    // The bodies pressing the grass this frame, in render space (the renderer's trample map, ADR 0137).
    if (auto* renderer = find_services(world) ? find_services(world)->find<render::Renderer>() : nullptr) {
        renderer->add_extractor("grass", [](const World& w, render::RenderWorld& out) {
            VEACH_ZONE("grass: extract");
            render::RenderSpaceMap space(w, out.space);
            w.each([&](Entity, const GrassInteractor& body, const FrameTransform& pose) {
                if (!body.enabled || body.radius_m <= 0.0f || body.strength <= 0.0f) {
                    return;
                }
                const std::optional<math::vec3> at = space.point(pose.frame, pose.translation);
                if (!at) {
                    return;
                }
                out.grass_bodies.push_back({.position = *at,
                                            .radius_m = body.radius_m,
                                            .strength = body.strength,
                                            .reach_m = body.reach_m,
                                            .downwash = body.downwash});
            });
        });
    }
}

}  // namespace veach
