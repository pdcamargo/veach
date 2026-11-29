# The plant lab (VCH-163, docs/guides/procedural-nature.md): procedural plants, rocks and ground cover from
# veach::NatureModule, side by side, edited live. The module is a library so the tests can drive it.
add_library(veach-plant-lab-lib STATIC src/plant_lab.cpp)
target_link_libraries(veach-plant-lab-lib PUBLIC veach::veach)
target_include_directories(veach-plant-lab-lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
set_target_properties(veach-plant-lab-lib PROPERTIES FOLDER "apps")
veach_apply_warnings(veach-plant-lab-lib)

veach_add_app(veach-plant-lab SOURCES src/main.cpp DEPS veach-plant-lab-lib)
target_compile_definitions(veach-plant-lab PRIVATE VEACH_PLANT_LAB_PROJECT_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

veach_add_nature_materials(veach-plant-lab-lib)
veach_add_scene_shaders(veach-plant-lab-lib NAMESPACE plant_lab_shaders)
veach_shader_library(veach-plant-lab-lib NAMESPACE plant_lab_shaders)
