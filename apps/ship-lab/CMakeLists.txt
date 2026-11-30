# The ship lab (VCH-206, docs/guides/ships.md): ships from generated parts (veach::AssemblyModule, the toolbox's
# ShipModule) side by side, edited live. The module is a library so the tests can drive it.
add_library(veach-ship-lab-lib STATIC src/ship_lab.cpp)
target_link_libraries(veach-ship-lab-lib PUBLIC veach::veach veach::space)
target_include_directories(veach-ship-lab-lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
set_target_properties(veach-ship-lab-lib PROPERTIES FOLDER "apps")
veach_apply_warnings(veach-ship-lab-lib)

veach_add_app(veach-ship-lab SOURCES src/main.cpp DEPS veach-ship-lab-lib)
target_compile_definitions(veach-ship-lab PRIVATE VEACH_SHIP_LAB_PROJECT_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

veach_add_part_materials(veach-ship-lab-lib)
veach_add_scene_shaders(veach-ship-lab-lib NAMESPACE ship_lab_shaders)
veach_shader_library(veach-ship-lab-lib NAMESPACE ship_lab_shaders)
