#pragma once

// Lightning inside the renderer (lightning.cpp): the module's registration.

#include <veach/ecs/flecs.hpp>

namespace veach::render {

/// Registers Lightning and the fixed step that ages and removes strokes (RenderModule).
void register_lightning(World& world);

}  // namespace veach::render
