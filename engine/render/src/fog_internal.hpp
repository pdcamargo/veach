#pragma once

// Fog inside the renderer (fog.cpp): the module's registration.

#include <veach/render/renderer.hpp>

namespace veach::render {

/// Registers Fog and FogState, provides the FogSystem service and adds the fixed step that moves the state
/// (RenderModule).
void register_fog(World& world);

}  // namespace veach::render
