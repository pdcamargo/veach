# The planet lab (docs/specs/biomes/spec.md, VCH-158): a generated planet with its biomes and terrain features, edited
# live. The module is a library so the tests can drive it.
add_library(veach-planet-lab-lib STATIC src/planet_lab.cpp src/weather_overlay.cpp)
target_link_libraries(veach-planet-lab-lib PUBLIC veach::veach veach::space)
target_include_directories(veach-planet-lab-lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
set_target_properties(veach-planet-lab-lib PROPERTIES FOLDER "apps")
veach_apply_warnings(veach-planet-lab-lib)

veach_add_app(veach-planet-lab SOURCES src/main.cpp DEPS veach-planet-lab-lib)
target_compile_definitions(veach-planet-lab PRIVATE VEACH_PLANET_LAB_PROJECT_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

veach_add_terrain_material(veach-planet-lab-lib)
veach_add_nature_materials(veach-planet-lab-lib)  # the scatter's plants and rocks (ADR 0117, ADR 0124)
veach_add_nature_materials(veach-planet-lab-lib)
veach_add_scene_shaders(veach-planet-lab-lib NAMESPACE planet_lab_shaders)
veach_shader_library(veach-planet-lab-lib NAMESPACE planet_lab_shaders)
