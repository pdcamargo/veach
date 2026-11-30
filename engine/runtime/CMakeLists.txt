veach_add_engine_library(runtime
    SOURCES
        src/assembly.cpp
        src/config.cpp
        src/engine.cpp
        src/frames_tool.cpp
        src/loading.cpp
        src/mcp_server.cpp
        src/grass.cpp
        src/mcp_tools.cpp
        src/nature.cpp
        src/ocean.cpp
        src/particles.cpp
        src/physics_tools.cpp
        src/replay.cpp
        src/scatter.cpp
        src/terrain.cpp
        src/terrain_layers.cpp
        src/terrain_surface.cpp
        src/terrain_colliders.cpp
    PUBLIC_DEPS veach::ecs veach::platform veach::asset veach::script veach::rhi veach::render veach::voxel
        veach::physics veach::water veach::nature veach::parts
    PCH <flecs.h> <nlohmann/json.hpp>)
