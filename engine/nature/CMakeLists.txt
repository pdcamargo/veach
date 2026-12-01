# veach::nature (docs/specs/procedural-models/spec.md, ADR 0117): procedural plants, grass and rocks from a generator
# id, parameters and a seed. Canonical code (ADR 0043): it never links ecs, rhi or render; veach::runtime's
# NatureModule draws its models through the MeshStore. Its materials are engine/nature/shaders/nature_materials.slang,
# registered in an app with veach_add_nature_materials() (cmake/VeachShaders.cmake).
veach_add_engine_library(nature
    SOURCES
        src/blades.cpp
        src/build.cpp
        src/grass.cpp
        src/model.cpp
        src/mushroom.cpp
        src/plant.cpp
        src/presets.cpp
        src/rock.cpp
        src/scatter.cpp
    PUBLIC_DEPS veach::core nlohmann_json::nlohmann_json)
# Generation is noise and trigonometry per vertex: optimized in Debug as procgen is (results are unchanged, the strict
# floating-point flags still apply). Clang only: MSVC's /O2 conflicts with /RTC1.
if(NOT MSVC)
    target_compile_options(veach_nature PRIVATE $<$<CONFIG:Debug>:-O2>)
endif()
