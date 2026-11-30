#pragma once

// The ground's weather inside the renderer (surface_weather.cpp): the module's registration and its extractor.

#include <veach/render/renderer.hpp>

namespace veach::render {

/// Registers SurfaceWeather and SurfaceWeatherState, provides the SurfaceWeatherSystem service and adds the fixed step
/// that moves the state (RenderModule).
void register_surface_weather(World& world);

}  // namespace veach::render
