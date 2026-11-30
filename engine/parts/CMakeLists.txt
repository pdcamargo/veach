# veach::parts (ADR 0134, 0135; docs/specs/parts/spec.md): objects assembled from generated parts at sockets: the part
# generator contract, sections and the hard-surface mesher with four LODs, convex hulls per section, sockets,
# mirroring, fit and overlap checks, mass aggregation. Canonical code (ADR 0043): it never links ecs, rhi or render;
# veach::runtime's AssemblyModule draws assemblies. Its models are veach::nature's Model, so the MeshStore path is
# shared. The ShipHull material is engine/parts/shaders/ship_hull.slang, registered in an app with
# veach_add_part_materials() (cmake/VeachShaders.cmake).
veach_add_engine_library(parts
    SOURCES
        src/assembly.cpp
        src/mesher.cpp
        src/params.cpp
    PUBLIC_DEPS veach::core veach::nature nlohmann_json::nlohmann_json)
# Meshing is trigonometry per vertex: optimized in Debug as nature is (results are unchanged, the strict
# floating-point flags still apply). Clang only: MSVC's /O2 conflicts with /RTC1.
if(NOT MSVC)
    target_compile_options(veach_parts PRIVATE $<$<CONFIG:Debug>:-O2>)
endif()
