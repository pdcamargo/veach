# veach::voxel (docs/adr/0065-engine-areas-for-the-toolbox.md, docs/specs/voxel-terrain/spec.md, guide:
# docs/guides/voxel-terrain.md): density chunks on a body-local lattice, the CPU meshers, octree LOD selection,
# streaming with a budget, brush edits and the edit store, and the LOD0 collider meshes handed to physics. Canonical
# code (ADR 0043). It never links rhi or render (tools/scripts/check_repo.py): the render bridge is in
# engine/runtime (terrain.hpp), and physics implements voxel::ColliderSink.
veach_add_engine_library(voxel
    SOURCES
        src/density.cpp
        src/edit.cpp
        src/lod.cpp
        src/marching_cubes.cpp
        src/octree.cpp
        src/samples.cpp
        src/surface_nets.cpp
        src/terrain.cpp
    PUBLIC_DEPS veach::core veach::procgen)
# Terrain sampling evaluates dozens of noise octaves per sample: unoptimized, a debug planet takes minutes to stream
# and its tests time out. Debug builds optimize this area as they do Jolt (VeachDependencies.cmake); results are
# unchanged, since the strict floating-point flags still apply (ADR 0043). MSVC's /O2 conflicts with /RTC1, which is in
# CMAKE_CXX_FLAGS_DEBUG, so this directory swaps /Od /Ob0 /RTC1 for /O2 /Ob2 as Jolt's does: a directory's targets
# take the value the variable has at the end of its CMakeLists. Unoptimized on MSVC, the erosion and terrain tests
# each ran past their 900 s timeout on Windows CI.
if(MSVC)
    string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    string(REPLACE "/Od" "/O2" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    string(REPLACE "/Ob0" "/Ob2" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
else()
    target_compile_options(veach_voxel PRIVATE $<$<CONFIG:Debug>:-O2>)
endif()
