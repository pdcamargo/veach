#pragma once

// Grass (docs/specs/grass/spec.md, ADR 0137): fields of geometric blades the scatter lays as tiles (a cover set whose
// items are veach:blades@1), bent by the wind and flattened by bodies. Components every app can use (ADR 0113); the
// engine imports GrassModule with the renderer.
//
//   frame.set(veach::Grass{.thin_m = 9.0f});                       // on a body's frame entity, beside Scatter
//   pilot.set(veach::GrassInteractor{.radius_m = 0.5f});            // flattens the blades around it
//   craft.set(veach::GrassInteractor{.radius_m = 9.0f, .strength = 0.8f, .reach_m = 14.0f, .downwash = true});
//
// Visual tier: the blades are made on the GPU every frame and nothing in gameplay reads them.

#include <veach/ecs/flecs.hpp>

namespace veach {

/// How a body's grass is drawn: on its frame entity (Scriptable). Without one, the defaults.
struct Grass {
    bool enabled = true;
    /// The camera distance where half the blades remain; nearer every blade, farther fewer and wider ones as the
    /// square of the distance (the blades on screen stay about as many as the pixels can hold). Render scale and
    /// Scatter::lod_scale move it as they move every LOD.
    float thin_m = 18.0f;
    float density = 1.0f;  ///< scales every tile's share of growing blades (a look or budget knob)
    float wind = 1.0f;     ///< scales the blades' response to the wind
};

/// A body that presses the grass (Scriptable): blades within `radius_m` of it bend away into the trample map while it
/// is at most `reach_m` above the ground, and stand back up over a few seconds once it has passed. A craft's
/// `downwash` blows them outward over its disc, more the lower it hovers.
struct GrassInteractor {
    bool enabled = true;
    float radius_m = 0.6f;
    float strength = 1.0f;  ///< 1 lays them nearly flat
    float reach_m = 1.2f;
    bool downwash = false;
};

struct GrassModule {
    explicit GrassModule(World& world);
};

}  // namespace veach
