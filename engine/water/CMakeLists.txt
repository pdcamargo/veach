# veach::water (docs/specs/water/spec.md, ADR 0110): the canonical sea of a round body: waves from the wind, tides,
# sea level and the ocean mask, queried at any point and tick. Canonical code (ADR 0043): it never links rhi or
# render; the GPU draws the same waves from the data veach::runtime hands the renderer (veach/render/ocean.hpp).
veach_add_engine_library(water
    SOURCES
        src/ocean.cpp
        src/waves.cpp
    PUBLIC_DEPS veach::core)
