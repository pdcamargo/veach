add_executable(veach-tests
    main.cpp
    asset_tests.cpp
    backdrop_tests.cpp  # VCH-133: the space backdrop
    core_tests.cpp
    determinism_tests.cpp
    ecs_tests.cpp
    gpu_driven_tests.cpp  # VCH-071, VCH-073: indirect work and readback
    gpu_driven_renderer_tests.cpp  # VCH-138: the GPU-driven real-time renderer
    taa_tests.cpp  # VCH-144: temporal anti-aliasing
    render_scale_tests.cpp  # VCH-201: render scale and dynamic resolution
    ambient_light_tests.cpp  # VCH-140: ambient light and occlusion
    sky_occlusion_tests.cpp  # VCH-141: large-scale sky occlusion
    bloom_tests.cpp  # VCH-148: bloom
    reflected_light_tests.cpp  # VCH-157: moonlight and planetshine
    dark_adaptation_tests.cpp  # VCH-165: limited dark adaptation and a tight glare
    gpu_texture_tests.cpp
    lifecycle_tests.cpp
    physics_tests.cpp
    platform_tests.cpp
    procgen_sandbox_tests.cpp
    procgen_stage_tests.cpp
    procgen_tests.cpp
    erosion_tests.cpp  # VCH-175: erosion at generation, field maps, cached regions
    hydrology_tests.cpp  # VCH-155: lakes and rivers from drainage, the coastline
    realtime_tests.cpp
    render_tests.cpp
    rhi_tests.cpp
    rhi_texture_tests.cpp  # docs/specs/rhi-textures/spec.md
    runtime_mesh_tests.cpp
    hot_reload_tests.cpp
    input_tests.cpp
    jobs_tests.cpp
    scene_tests.cpp
    script_tests.cpp
    frames_tests.cpp
    interpolation_tests.cpp
    sky_tests.cpp
    atmosphere_tests.cpp  # VCH-131: the planet atmosphere
    sp10_atmosphere_tests.cpp  # spike SP-10 (VCH-086)
    sp14_depth_tests.cpp  # spike SP-14 (VCH-090)
    sp16_msaa_tests.cpp  # spike SP-16 (VCH-092): MSAA in tile memory, Metal only
    sun_shadows_tests.cpp  # VCH-142: sun shadows
    space_gen_tests.cpp
    space_realization_tests.cpp  # VCH-115: the realization layer
    biome_tests.cpp  # VCH-158: biomes and terrain features
    weather_tests.cpp  # VCH-154: the canonical weather
    clouds_tests.cpp  # VCH-186: volumetric clouds
    surface_weather_tests.cpp  # VCH-187: weather on the ground
    fog_tests.cpp  # VCH-227: fog (ADR 0150)
    particles_tests.cpp  # VCH-174: particles
    text_overlay_tests.cpp  # VCH-192: the screen-space text overlay
    loading_tests.cpp  # VCH-197: the loading screen
    slice_tests.cpp  # VCH-115: the first slice, end to end (links the slice app's module)
    mcp_tools_tests.cpp
    nature_tests.cpp  # VCH-152: procedural plants, rocks and grass
    ship_tests.cpp  # VCH-206: ships from generated parts at sockets
    scatter_tests.cpp  # VCH-159: scatter placement, cover, canopies, harvest edits
    foliage_tests.cpp  # VCH-204: foliage that holds still and reads green (ADR 0133)
    grass_tests.cpp  # VCH-215: grass as geometric blades on world tiles (ADR 0140)
    space_tests.cpp
    transform_tests.cpp
    voxel_tests.cpp
    terrain_material_tests.cpp
    terrain_distance_tests.cpp  # far terrain and LOD cross-fades (ADR 0104)
    voxel_terrain_tests.cpp
    water_tests.cpp)  # VCH-155: canonical water
if(WIN32)
    target_sources(veach-tests PRIVATE dx12_tests.cpp)  # DX12 on WARP in hosted CI (ADR 0033)
endif()
target_link_libraries(veach-tests PRIVATE veach::veach veach::space veach::voxel veach-slice-lib doctest::doctest veach_bc7enc)
# Shaders for RHI tests (tests/rhi_tests.cpp): <test_shaders.hpp>.
veach_add_shader(veach-tests shaders/raster_states.slang ENTRIES vs_main:vertex fs_main:fragment)
veach_add_shader(veach-tests shaders/atmosphere_probe.slang ENTRIES transmittance_probe:compute)
veach_add_shader(veach-tests shaders/sphere_probe.slang ENTRIES sphere_probe:compute shadow_probe:compute)
veach_add_shader(veach-tests shaders/indirect_cull.slang ENTRIES cull:compute write_args:compute count_threads:compute)
veach_add_shader(veach-tests shaders/indirect_draw.slang ENTRIES vs_main:vertex fs_main:fragment)
veach_add_shader(veach-tests shaders/texture_kinds.slang ENTRIES write_volume:compute write_faces:compute
    sample_volume:compute sample_layers:compute sample_cube:compute)
veach_add_shader(veach-tests shaders/sampler_states.slang ENTRIES compare_depth:compute sample_grad:compute)
veach_add_shader(veach-tests shaders/blend_states.slang ENTRIES vs_main:vertex fs_main:fragment)
veach_add_shader(veach-tests shaders/msaa_triangle.slang ENTRIES vs_main:vertex fs_main:fragment)
# The scene shaders with StandardMaterial, the terrain's and the nature kinds, for the renderer tests (gpu_driven_renderer_tests.cpp).
veach_add_terrain_material(veach-tests)  # terrain_material_tests.cpp
veach_add_nature_materials(veach-tests)  # foliage_tests.cpp
veach_add_scene_shaders(veach-tests NAMESPACE test_shaders)
veach_shader_library(veach-tests NAMESPACE test_shaders)
target_compile_definitions(veach-tests PRIVATE VEACH_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_include_directories(veach-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(veach-tests PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-tests)
veach_deploy_d3d12(veach-tests)
add_subdirectory(sp06)  # Spike SP-06 (VCH-082): its tests join veach-tests; its bench is veach-bench-sp06
add_subdirectory(sp12)  # Spike SP-12 (VCH-088): dig and collide; its tests join veach-tests; its bench is veach-bench-sp12
add_subdirectory(sp13)  # Spike SP-13 (VCH-089): walk, hover, land; its tests join veach-tests; its bench is veach-bench-sp13
add_subdirectory(seams)  # The seams sweep: octant planes, poles, chunk corners; its tests join veach-tests; its bench is veach-bench-seams

include("${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake")
# Discovery is doctest's, then doctest_gpu_labels.cmake labels `gpu` the test cases in the gpu test suite
# (TEST_CASE("..." * doctest::test_suite("gpu")), ADR 0137): the local gate runs that label on a real GPU, CI the rest.
set(_veach_doctest_discovery "${CMAKE_CURRENT_BINARY_DIR}/doctest_add_tests.cmake")
file(CONFIGURE OUTPUT "${_veach_doctest_discovery}" @ONLY CONTENT
    "include(\"${_DOCTEST_DISCOVER_TESTS_SCRIPT}\")\ninclude(\"${CMAKE_CURRENT_SOURCE_DIR}/cmake/doctest_gpu_labels.cmake\")\n")
set(_DOCTEST_DISCOVER_TESTS_SCRIPT "${_veach_doctest_discovery}")
# veach_gpu_test(<test>...): the tests need a GPU (a Metal or DX12 device, a golden image): label them `gpu`.
# A GPU test gets at least _veach_gpu_min_timeout seconds: after a shader change, the first run of a scene compiles its
# pipelines from a cold Metal cache (the driver turns each metallib into GPU code once, then caches it), and with four
# tests at a time competing for the compiler that took a golden about 106 s, past the 120 s it had (they passed on a
# retry). On a loaded machine (other builds running) a golden's run with Metal's shader validation, which compiles its
# own variants, took over 280 s, and GPU unit tests up to 370 s: as long as the unit tests get. A hang still ends at the
# limit, with the lab's log (golden_test.cmake).
set(_veach_gpu_min_timeout 900)
function(veach_gpu_test)
    set_property(TEST ${ARGN} APPEND PROPERTY LABELS gpu)
    foreach(_test IN LISTS ARGN)
        get_property(_timeout TEST "${_test}" PROPERTY TIMEOUT)
        if(NOT _timeout OR _timeout LESS _veach_gpu_min_timeout)
            set_property(TEST "${_test}" PROPERTY TIMEOUT ${_veach_gpu_min_timeout})
        endif()
    endforeach()
endfunction()
# The end-to-end slice replays (orbit to a dug hole) take minutes in Debug on CI's runners, and sanitized builds run
# the heavier canonical tests about ten times slower (VCH-131 makes them faster). Test cases in the doctest suite
# `slow` (the slice's whole flights, at 880 to 900 s on CI before a ship flew them) get 2400 s
# (cmake/doctest_gpu_labels.cmake).
# Erosion regions (ADR 0118) are generated once per build tree and read back by every later test process.
doctest_discover_tests(veach-tests TEST_PREFIX "unit: " PROPERTIES TIMEOUT 900
                       ENVIRONMENT "VEACH_CACHE_DIR=${CMAKE_BINARY_DIR}/generated-cache")

# ---- Integration checks (acceptance criteria that need the real binaries) ----

set(_hello "Hello from Luau — frame 1.*Hello from Luau — frame 2.*Hello from Luau — frame 3.*shutdown core")
add_test(NAME "lab: hello world exits 0"
    COMMAND veach-lab --script scripts/hello.luau --frames 3 --headless)
add_test(NAME "lab: hello world output"
    COMMAND veach-lab --script scripts/hello.luau --frames 3 --headless)
set_tests_properties("lab: hello world output" PROPERTIES
    PASS_REGULAR_EXPRESSION "${_hello}"
    FAIL_REGULAR_EXPRESSION "\\] error ")
add_test(NAME "lab: json logs" COMMAND veach-lab --frames 1 --headless --log-format json)
set_tests_properties("lab: json logs" PROPERTIES PASS_REGULAR_EXPRESSION "\\{\"t\":[0-9.]+,\"level\":\"info\",\"cat\":\"script\",\"msg\":\"Hello from Luau")
add_test(NAME "lab: --help" COMMAND veach-lab --help)
set_tests_properties("lab: --help" PROPERTIES PASS_REGULAR_EXPRESSION "--frames N")

# Spike SP-04 (VCH-080): the Sol orrery read from Luau on the null RHI, so Windows CI runs it too. At J2000.0 the Earth
# is 0.98332 AU from the Sun and the sun stands 18.1 degrees over Paris at 12:06 local solar time.
add_test(NAME "lab: SP-04 orrery from Luau" COMMAND veach-lab --script scripts/sp04_orrery.luau --frames 3 --headless)
set_tests_properties("lab: SP-04 orrery from Luau" PROPERTIES
    PASS_REGULAR_EXPRESSION "earth \\(around emb\\) at tick 378683424000: 0\\.98332.*sun from earth at 48\\.8566, 2\\.3522: elevation 18\\.09"
    FAIL_REGULAR_EXPRESSION "\\] error ")

# rtmesh.AC4 on every platform: a mesh made at run time, updated on frame 2, drawn on the null RHI.
add_test(NAME "lab: runtime mesh on the null RHI"
    COMMAND veach-lab --script scripts/runtime_mesh_realtime.luau --frames 3 --headless)
set_tests_properties("lab: runtime mesh on the null RHI" PROPERTIES FAIL_REGULAR_EXPRESSION "\\] error ")

# voxel.AC10 on every platform: the engine-backed terrain view streams a planet at orbit with no open edges.
add_test(NAME "lab: terrain view streams a planet on the null RHI"
    COMMAND veach-lab --script scripts/terrain_descent.luau --frames 30 --headless)
set_tests_properties("lab: terrain view streams a planet on the null RHI" PROPERTIES
    PASS_REGULAR_EXPRESSION "checkpoint orbit: .*, 0 open"
    FAIL_REGULAR_EXPRESSION "\\] error ")

file(GLOB_RECURSE _luau_scripts RELATIVE "${PROJECT_SOURCE_DIR}" CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/apps/*.luau" "${PROJECT_SOURCE_DIR}/tests/scripts/*.luau"
    "${PROJECT_SOURCE_DIR}/tests/procgen/*.luau")
add_test(NAME "luau-analyze: scripts type-check under --!strict"
    COMMAND Luau.Analyze.CLI ${_luau_scripts} types/veach.d.luau
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")

# The lab's own types (engine + lab modules), generated by the app itself.
add_test(NAME "generated: apps/lab/types/veach.d.luau is up to date"
    COMMAND "${CMAKE_COMMAND}" -DCOMMAND=$<TARGET_FILE:veach-lab> -DOUT=${CMAKE_CURRENT_BINARY_DIR}/lab.d.luau
            -DCOMMITTED=${PROJECT_SOURCE_DIR}/apps/lab/types/veach.d.luau
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_lab_types.cmake")
# The slice's (engine + space + slice modules): veach-slice --write-types apps/slice/types/veach.d.luau.
add_test(NAME "generated: apps/slice/types/veach.d.luau is up to date"
    COMMAND "${CMAKE_COMMAND}" -DCOMMAND=$<TARGET_FILE:veach-slice> -DOUT=${CMAKE_CURRENT_BINARY_DIR}/slice.d.luau
            -DCOMMITTED=${PROJECT_SOURCE_DIR}/apps/slice/types/veach.d.luau
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_lab_types.cmake")
# The planet lab's (engine + space + lab modules): veach-planet-lab --write-types apps/planet-lab/types/veach.d.luau.
add_test(NAME "generated: apps/planet-lab/types/veach.d.luau is up to date"
    COMMAND "${CMAKE_COMMAND}" -DCOMMAND=$<TARGET_FILE:veach-planet-lab> -DOUT=${CMAKE_CURRENT_BINARY_DIR}/planet-lab.d.luau
            -DCOMMITTED=${PROJECT_SOURCE_DIR}/apps/planet-lab/types/veach.d.luau
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_lab_types.cmake")
# The plant lab's (engine + nature + plant lab modules): veach-plant-lab --write-types apps/plant-lab/types/veach.d.luau.
add_test(NAME "generated: apps/plant-lab/types/veach.d.luau is up to date"
    COMMAND "${CMAKE_COMMAND}" -DCOMMAND=$<TARGET_FILE:veach-plant-lab> -DOUT=${CMAKE_CURRENT_BINARY_DIR}/plant-lab.d.luau
            -DCOMMITTED=${PROJECT_SOURCE_DIR}/apps/plant-lab/types/veach.d.luau
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_lab_types.cmake")
# nature.AC5: the plant lab starts headless on the null RHI and generates every specimen of its default file.
add_test(NAME "plant lab: starts and generates every specimen"
    COMMAND veach-plant-lab --frames 3 --headless)
set_tests_properties("plant lab: starts and generates every specimen" PROPERTIES
    PASS_REGULAR_EXPRESSION "26 specimens from specimens.json"
    FAIL_REGULAR_EXPRESSION "\\] error ")
# biomes.AC10: the planet lab starts headless on the null RHI, lowers the slice planet's biomes and rebuilds it when
# a switch changes (the script turns the volcanoes off on frame 1).
add_test(NAME "planet lab: starts, lowers the biomes and rebuilds on a switch"
    COMMAND veach-planet-lab --script scripts/planet_lab_switch.luau --frames 4 --headless)
set_tests_properties("planet lab: starts, lowers the biomes and rebuilds on a switch" PROPERTIES
    PASS_REGULAR_EXPRESSION "rebuilt b1 \\(1 rebuilds\\)"
    FAIL_REGULAR_EXPRESSION "\\] error "
    # The temperate world erodes its canyon and range regions on a cold cache (about 30 s alone, more under load).
    TIMEOUT 600)
# The slice's startup script at s = 0.01 on the null RHI: the universe realizes, the craft spawns in orbit.
add_test(NAME "slice: s = 0.01 starts in orbit on the null RHI"
    COMMAND veach-slice --script scripts/slice_s0.01.luau --frames 30 --headless)
set_tests_properties("slice: s = 0.01 starts in orbit on the null RHI" PROPERTIES
    PASS_REGULAR_EXPRESSION "landing site on b1 at .* local solar time [0-9][0-9]:[0-9][0-9]"
    FAIL_REGULAR_EXPRESSION "\\] error ")

add_test(NAME "generated: types/veach.d.luau is up to date"
    COMMAND veach-cli types --check types/veach.d.luau
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
add_test(NAME "generated: schemas/ are up to date"
    COMMAND veach-cli schemas --check schemas
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    add_test(NAME "repo: hygiene (backlog ids, veach names in apps, CLAUDE.md)"
        COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/tools/scripts/check_repo.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
    # MCP server (docs/specs/mcp-server/spec.md): the lab app driven purely over stdio.
    add_test(NAME "mcp: tools over stdio (null RHI)"
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                --lab $<TARGET_FILE:veach-lab> protocol
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
    # reload.AC5: hot reload triggered and observed over MCP (on a temp project, so the repo is untouched).
    add_test(NAME "mcp: hot reload (null RHI)"
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                --lab $<TARGET_FILE:veach-lab> reload
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
    # input.AC5: the lab's fly camera script, driven only through MCP send_input.
    add_test(NAME "replay: fly camera recorded over MCP replays headless (null RHI)"
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                --lab $<TARGET_FILE:veach-lab> replay
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
    add_test(NAME "replay: a windowed recording replays headless"
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                --lab $<TARGET_FILE:veach-lab> replay_windowed
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
    set_tests_properties("replay: a windowed recording replays headless" PROPERTIES
        SKIP_REGULAR_EXPRESSION "VEACH_WINDOW_UNAVAILABLE")
    add_test(NAME "mcp: fly camera through send_input (null RHI)"
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                --lab $<TARGET_FILE:veach-lab> fly
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
    # input.AC15-AC16: mouse look and a gamepad on the fly camera, through send_input, recorded and replayed.
    add_test(NAME "mcp: analog axes through send_input, recorded and replayed (null RHI)"
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                --lab $<TARGET_FILE:veach-lab> axes
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
    if(APPLE)
        add_test(NAME "mcp: golden through MCP (GPU)"
            COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                    --lab $<TARGET_FILE:veach-lab> --imgdiff $<TARGET_FILE:veach-cli>
                    --golden "${PROJECT_SOURCE_DIR}/tests/golden/triangle_raytraced.png"
                    --out "${CMAKE_CURRENT_BINARY_DIR}/mcp/triangle.png" golden
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
        set_tests_properties("mcp: golden through MCP (GPU)" PROPERTIES SKIP_REGULAR_EXPRESSION "VEACH_GPU_UNAVAILABLE")
        veach_gpu_test("mcp: golden through MCP (GPU)")
    endif()
    # photo.AC2: photo_mode over MCP matches the golden run; accumulation restarts and converges.
    if(APPLE OR WIN32)
        if(APPLE)
            set(_pt_rhi metal)
        else()
            set(_pt_rhi dx12)
        endif()
        add_test(NAME "mcp: photo_mode (${_pt_rhi})"
            COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                    --lab $<TARGET_FILE:veach-lab> --imgdiff $<TARGET_FILE:veach-cli> --rhi ${_pt_rhi}
                    --golden "${PROJECT_SOURCE_DIR}/tests/golden/cornell_box.png"
                    --out "${CMAKE_CURRENT_BINARY_DIR}/mcp/photo_mode" photo_mode
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
        set_tests_properties("mcp: photo_mode (${_pt_rhi})" PROPERTIES SKIP_REGULAR_EXPRESSION "VEACH_GPU_UNAVAILABLE"
            TIMEOUT 1200)
        veach_gpu_test("mcp: photo_mode (${_pt_rhi})")
        # rt.AC5: gpu_timings lists every render-graph pass of the frame with its GPU time.
        add_test(NAME "mcp: per-pass gpu_timings (${_pt_rhi})"
            COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                    --lab $<TARGET_FILE:veach-lab> --rhi ${_pt_rhi} gpu_timings
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
        set_tests_properties("mcp: per-pass gpu_timings (${_pt_rhi})" PROPERTIES
            SKIP_REGULAR_EXPRESSION "VEACH_GPU_UNAVAILABLE")
        veach_gpu_test("mcp: per-pass gpu_timings (${_pt_rhi})")
    endif()
    if(APPLE)
        # sky.AC2/AC5: the noon sky is blue; Sky set over MCP changes it the next frame (physical-sky spec).
        add_test(NAME "mcp: sky set over MCP (metal)"
            COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                    --lab $<TARGET_FILE:veach-lab> --out "${CMAKE_CURRENT_BINARY_DIR}/mcp/sky" sky
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
        set_tests_properties("mcp: sky set over MCP (metal)" PROPERTIES
            SKIP_REGULAR_EXPRESSION "VEACH_GPU_UNAVAILABLE" TIMEOUT 600 LABELS "gpu;full" RESOURCE_LOCK bistro)
        # backdrop.AC9: a midday sky hides the space backdrop, a night sky shows it (space-backdrop spec).
        add_test(NAME "mcp: a lit sky hides the space backdrop (metal)"
            COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                    --lab $<TARGET_FILE:veach-lab> --out "${CMAKE_CURRENT_BINARY_DIR}/mcp/backdrop_sky" backdrop_sky
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
        set_tests_properties("mcp: a lit sky hides the space backdrop (metal)" PROPERTIES
            SKIP_REGULAR_EXPRESSION "VEACH_GPU_UNAVAILABLE")
        veach_gpu_test("mcp: a lit sky hides the space backdrop (metal)")
    endif()
    if(WIN32)
        add_test(NAME "mcp: golden through MCP (dx12)"
            COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/mcp/test_mcp_lab.py"
                    --lab $<TARGET_FILE:veach-lab> --imgdiff $<TARGET_FILE:veach-cli> --rhi dx12
                    --golden "${PROJECT_SOURCE_DIR}/tests/golden/triangle_raytraced.png"
                    --out "${CMAKE_CURRENT_BINARY_DIR}/mcp/triangle.png" golden
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
        set_tests_properties("mcp: golden through MCP (dx12)" PROPERTIES SKIP_REGULAR_EXPRESSION "VEACH_GPU_UNAVAILABLE")
        veach_gpu_test("mcp: golden through MCP (dx12)")
    endif()
endif()

# Golden images: one shared set, run on this platform's GPU backend (ADR 0031), DX12 on WARP in hosted CI
# (ADR 0033). Skipped on GPUs that can't run them, unless VEACH_REQUIRE_GPU=1.
set(_golden_dir "${PROJECT_SOURCE_DIR}/tests/golden")
# The twilight goldens (atmosphere.AC7): name:scale:EV100, all with this view (the lab's SP-10 spike).
set(_twilight_goldens "planet_twilight_s1:1:-2" "planet_twilight_s0.01:0.01:8")
set(_twilight_env VEACH_SP10=earth VEACH_SP10_ALTITUDE=300 VEACH_SP10_SUN_ELEVATION=-10 VEACH_SP10_SUN_AZIMUTH=0
    VEACH_SP10_YAW=180 VEACH_SP10_PITCH=30 VEACH_SP10_FOV=90 VEACH_SP10_STEPS=16 VEACH_SP10_SIZE=480x270)
# veach_golden_test(<name> <script> <golden> <rhi> [FRAMES n] [MAX_MEAN x] [MAX_P999 x] [MAX_OUTLIERS n]
#                   [NO_RAY_TRACING] [TAA] [TIMEOUT s] [ENV VAR=value...])
# Goldens render without temporal AA (one frame's shading) unless TAA is given (golden_test.cmake, ADR 0061).
# TIMEOUT is CTest's (default and least _veach_gpu_min_timeout: a cold shader cache); each lab run gets 15 s less, so a
# hang prints its log (golden_test.cmake).
function(veach_golden_test name script golden rhi)
    # ENV: VAR=value pairs the lab runs with (the SP-10 spike's planet sky is set up from the environment).
    cmake_parse_arguments(ARG "NO_RAY_TRACING;TAA" "FRAMES;MAX_MEAN;MAX_P999;MAX_OUTLIERS;TIMEOUT" "ENV" ${ARGN})
    if(NOT ARG_TIMEOUT OR ARG_TIMEOUT LESS _veach_gpu_min_timeout)
        set(ARG_TIMEOUT ${_veach_gpu_min_timeout})
    endif()
    math(EXPR lab_timeout "${ARG_TIMEOUT} - 15")
    if(NOT ARG_FRAMES)
        set(ARG_FRAMES 3)
    endif()
    if(NOT ARG_MAX_MEAN)
        set(ARG_MAX_MEAN 0.01)
    endif()
    # imgdiff's per-pixel defaults (99.9th percentile 0.25, no pixel above 0.5) apply unless a test loosens them.
    set(extra "")
    if(DEFINED ARG_MAX_P999)
        list(APPEND extra -DMAX_P999=${ARG_MAX_P999})
    endif()
    if(DEFINED ARG_MAX_OUTLIERS)
        list(APPEND extra -DMAX_OUTLIERS=${ARG_MAX_OUTLIERS})
    endif()
    set(out_name "${script}.${rhi}")  # per script: several scripts may share a golden
    if(ARG_ENV)
        string(REPLACE ";" "|" env_list "${ARG_ENV}")
        list(APPEND extra "-DLAB_ENV=${env_list}")
        set(out_name "${golden}.${rhi}")  # the environment makes the image: one script may serve several goldens
    endif()
    if(ARG_NO_RAY_TRACING)
        list(APPEND extra -DNO_RAY_TRACING=1)
        set(out_name "${script}.${rhi}.no_rt")
    endif()
    if(ARG_TAA)
        list(APPEND extra -DTAA=1)
    endif()
    add_test(NAME "${name}"
        COMMAND "${CMAKE_COMMAND}" -DLAB=$<TARGET_FILE:veach-lab> -DIMGDIFF=$<TARGET_FILE:veach-cli> -DRHI=${rhi}
                -DSCRIPT=scripts/${script}.luau -DGOLDEN=${_golden_dir}/${golden}.png
                -DOUT=${CMAKE_CURRENT_BINARY_DIR}/golden/${out_name}.png -DMAX_MEAN=${ARG_MAX_MEAN}
                -DFRAMES=${ARG_FRAMES} -DLAB_TIMEOUT=${lab_timeout} ${extra}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/golden_test.cmake")
    set_tests_properties("${name}" PROPERTIES SKIP_REGULAR_EXPRESSION "VEACH_GPU_UNAVAILABLE" TIMEOUT ${ARG_TIMEOUT})
    veach_gpu_test("${name}")
endfunction()

# The real-time renderer (docs/specs/realtime-renderer/spec.md) and photo mode (docs/specs/photo-mode/spec.md) on one
# backend.
function(veach_scene_goldens rhi)
    set(suffix "")
    if(NOT rhi STREQUAL "metal")
        set(suffix ", ${rhi}")
    endif()
    # rt.AC3: the real-time renderer's images.
    veach_golden_test("golden: cornell box (realtime${suffix})" cornell_box_realtime cornell_box_realtime ${rhi})
    set(helmet_limits "")
    if(rhi STREQUAL "dx12")
        # ADR 0031: WARP filters the helmet's minified BC7 textures (explicit gradients) a little differently from
        # Apple GPUs (measured before the reset: mean 0.0108, 99.9th percentile 0.30, 2 pixels above 0.5).
        set(helmet_limits MAX_MEAN 0.02 MAX_P999 0.4 MAX_OUTLIERS 8)
    endif()
    veach_golden_test("golden: flight helmet (realtime${suffix})" flight_helmet_realtime flight_helmet_realtime ${rhi}
        ${helmet_limits})
    # rt.AC2: the same image with ray tracing turned off: the real-time renderer never needs it.
    veach_golden_test("golden: flight helmet (realtime, no ray tracing${suffix})" flight_helmet_realtime
        flight_helmet_realtime ${rhi} NO_RAY_TRACING ${helmet_limits})
    # photo.AC1: photo mode's reference images.
    veach_golden_test("golden: cornell box (photo mode${suffix})" cornell_box cornell_box ${rhi} FRAMES 4)
    set(helmet_photo_timeout "")
    if(rhi STREQUAL "dx12")
        # On WARP the helmet takes long (cooking 15 textures, then path tracing on the CPU).
        set(helmet_photo_timeout TIMEOUT 600)
    endif()
    veach_golden_test("golden: flight helmet (photo mode${suffix})" flight_helmet flight_helmet ${rhi} FRAMES 4
        ${helmet_photo_timeout})
    # Runtime meshes (docs/specs/runtime-meshes/spec.md): a generated heightfield that changes on frame 2.
    veach_golden_test("golden: runtime mesh (realtime${suffix})" runtime_mesh_realtime runtime_mesh_realtime ${rhi})
    veach_golden_test("golden: runtime mesh (photo mode${suffix})" runtime_mesh runtime_mesh ${rhi} FRAMES 4
        TIMEOUT 600)
    # rt.AC8 (VCH-108): upright thin triangles in a smooth surface, with its normals, shade like the surface.
    veach_golden_test("golden: thin triangles (realtime${suffix})" thin_triangles_realtime thin_triangles_realtime ${rhi})
    # frames.AC8: double positions and camera-relative extraction. The Cornell box and its camera 1 AU out in the root
    # world, inside a frame 0.1 ly out, and inside a turned frame 1 AU out seen from the root world.
    veach_golden_test("golden: cornell box 1 AU out (frames${suffix})" frames_1au cornell_box_realtime ${rhi})
    veach_golden_test("golden: cornell box in a frame 0.1 ly out (frames${suffix})" frames_far_frame
        cornell_box_realtime ${rhi})
    # rhi.AC18: the RHI's blend modes (docs/specs/rhi-textures/spec.md). WARP's image differs evenly from Apple GPUs'
    # (mean FLIP 0.017, worst pixel 0.062, none above 0.5 in CI run 46116983794): blend rounding, not a wrong mode.
    set(blend_limits "")
    if(rhi STREQUAL "dx12")
        set(blend_limits MAX_MEAN 0.025)
    endif()
    veach_golden_test("golden: blend modes (${rhi})" blend_modes blend_modes ${rhi} ${blend_limits})
    veach_golden_test("golden: cornell box in a turned frame, seen from the root (frames${suffix})" frames_across
        cornell_box_realtime ${rhi})
endfunction()
if(APPLE)
    veach_golden_test("golden: background" hello background metal)
    veach_golden_test("golden: triangle (raster)" triangle_raster triangle_raster metal)
    veach_golden_test("golden: triangle (raytraced)" triangle_raytraced triangle_raytraced metal)
    veach_golden_test("golden: triangle (camera, raster)" triangle_camera_raster triangle_camera metal)
    veach_golden_test("golden: triangle (camera, raytraced)" triangle_camera_raytraced triangle_camera metal)
    veach_scene_goldens(metal)
    # backdrop.AC7: the space backdrop alone (stars, band, nebulae), small.
    veach_golden_test("golden: space backdrop" space_backdrop_small space_backdrop metal)
    # terrain_materials.AC5: hills, cliffs, snow and a dug hole drawn with TerrainMaterial over the procedural layers (no
    # local assets: the scans never reach CI).
    veach_golden_test("golden: terrain materials" terrain_materials terrain_materials metal FRAMES 4)
    # visual_ocean.AC6: a sea (OceanBody) over the terrain-materials hills: waves, glint, refraction, depth fade, foam.
    veach_golden_test("golden: ocean" ocean_realtime ocean_realtime metal FRAMES 6)
    # clouds.AC7: scattered cumulus over the Sky's flat world toward a late sun, their shadows, cirrus (Clouds alone).
    veach_golden_test("golden: clouds" clouds_realtime clouds_realtime metal FRAMES 8)
    # particles.AC6: a lit dust plume and an ash plume over the terrain-materials hills: sorted, soft, shadowed. The
    # counting sort keeps no order inside a depth bucket, so two runs differ by a few FLIP thousandths.
    veach_golden_test("golden: particles" particles_puffs particles_puffs metal FRAMES 150)
    # taa.AC3: temporal AA after 24 frames of a turning helmet and a panning camera, in front of the stars.
    veach_golden_test("golden: temporal AA in motion" taa_motion taa_motion metal TAA FRAMES 24)
    # rscale.AC5: temporal AA upsampling from 75% of the output (RenderScale, ADR 0130): the turning helmet in front of
    # the stars, after 24 frames, matches the native image within a mean FLIP of 0.03 (measured 0.019; a few edge
    # pixels of the turning helmet differ most: 99.9th percentile 0.35, 4 pixels above 0.5), and the screenshot is at
    # the output's size.
    add_test(NAME "render scale: 75% upsampled matches native"
        COMMAND "${CMAKE_COMMAND}" -DLAB=$<TARGET_FILE:veach-lab> -DIMGDIFF=$<TARGET_FILE:veach-cli> -DRHI=metal
                -DSCRIPT_A=scripts/taa_motion.luau -DSCRIPT_B=scripts/taa_motion.luau -DENV_B=VEACH_RENDER_SCALE=0.75
                -DFRAMES=24 -DMAX_MEAN=0.03 -DMAX_P999=0.45 -DMAX_OUTLIERS=20
                -DOUT=${CMAKE_CURRENT_BINARY_DIR}/golden/render_scale
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/same_image_test.cmake")
    set_tests_properties("render scale: 75% upsampled matches native" PROPERTIES
        SKIP_REGULAR_EXPRESSION "VEACH_GPU_UNAVAILABLE" TIMEOUT 240)
    veach_gpu_test("render scale: 75% upsampled matches native")
    # taa.AC4: the history survives the render origin's 64 m jump: the frame right after it matches the same strafe
    # where the origin stays put (mean FLIP 0.004 measured; 0.019 when the jump is not undone and the history lost).
    add_test(NAME "taa: the history survives a render-origin jump"
        COMMAND "${CMAKE_COMMAND}" -DLAB=$<TARGET_FILE:veach-lab> -DIMGDIFF=$<TARGET_FILE:veach-cli> -DRHI=metal
                -DSCRIPT_A=scripts/taa_origin_still.luau -DSCRIPT_B=scripts/taa_origin_jump.luau -DFRAMES=12
                -DMAX_MEAN=0.008 -DOUT=${CMAKE_CURRENT_BINARY_DIR}/golden/taa_origin
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/same_image_test.cmake"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
    set_tests_properties("taa: the history survives a render-origin jump" PROPERTIES
        SKIP_REGULAR_EXPRESSION "VEACH_GPU_UNAVAILABLE")
    veach_gpu_test("taa: the history survives a render-origin jump")
    # atmosphere.AC7: a planet's sky 10 degrees into twilight, opposite the sun, through SP-10's lab path with the
    # engine's 16 march steps (ADR 0094). At s = 1 it is all multiple scattering, a few 1e-7 per lux of sun: fp16
    # tables drew it in flat bands (mean FLIP 0.22 against the golden). At s = 0.01 the planet's shadow crosses lit air
    # close by: a sun lighting whole steps or none drew arcs (0.055).
    foreach(_twilight ${_twilight_goldens})
        string(REPLACE ":" ";" _twilight "${_twilight}")
        list(GET _twilight 0 _name)
        list(GET _twilight 1 _scale)
        list(GET _twilight 2 _ev)
        veach_golden_test("golden: planet sky at twilight (s = ${_scale})" hello ${_name} metal
            ENV ${_twilight_env} VEACH_SP10_SCALE=${_scale} VEACH_SP10_EV=${_ev})
    endforeach()
    # rtmesh.AC4: a mesh made at run time (and updated on frame 2), in real time and in photo mode.
    # sky.AC4, rt.AC3: Bistro under the physical sky at noon and at sunset (Metal only: Bistro is too heavy for WARP).
    # In a fresh worktree the first Bistro run cooks its textures (minutes) and the others would cook the same cache at
    # once: one at a time (RESOURCE_LOCK, with the MCP sky test that loads it too), with time to cook.
    foreach(_time noon sunset)
        veach_golden_test("golden: bistro at ${_time} (realtime)" bistro_${_time} bistro_${_time} metal TIMEOUT 600)
        set_property(TEST "golden: bistro at ${_time} (realtime)" APPEND PROPERTY LABELS full)
        set_property(TEST "golden: bistro at ${_time} (realtime)" PROPERTY RESOURCE_LOCK bistro)
    endforeach()
    # frames.AC8: inside a frame 0.1 ly out, the image is the one at the origin, bit for bit.
    add_test(NAME "frames: a scene in a far frame renders byte-identically to the origin"
        COMMAND "${CMAKE_COMMAND}" -DLAB=$<TARGET_FILE:veach-lab> -DRHI=metal
                -DSCRIPT_A=scripts/cornell_box_realtime.luau -DSCRIPT_B=scripts/frames_far_frame.luau
                -DOUT=${CMAKE_CURRENT_BINARY_DIR}/golden/frames_far_frame_exact
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/same_image_test.cmake"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/apps/lab")
    set_tests_properties("frames: a scene in a far frame renders byte-identically to the origin" PROPERTIES
        SKIP_REGULAR_EXPRESSION "VEACH_GPU_UNAVAILABLE")
    veach_gpu_test("frames: a scene in a far frame renders byte-identically to the origin")
    # sky.AC6: lights and no sky: one warning (a warning, not an error: the run still exits 0).
    add_test(NAME "lab: a scene with lights and no sky warns"
        COMMAND veach-lab --rhi metal --headless --frames 3 --script scripts/cornell_box.luau)
    set_tests_properties("lab: a scene with lights and no sky warns" PROPERTIES
        PASS_REGULAR_EXPRESSION "warn  render: the scene has lights but no sky"
        SKIP_REGULAR_EXPRESSION "rhi\\.backend_unavailable")
    veach_gpu_test("lab: a scene with lights and no sky warns")
    # photo.AC3: a NaN light: photo mode leaves the samples out but fails the run (render.nonfinite_samples).
    add_test(NAME "lab: NaN samples are errors"
        COMMAND veach-lab --rhi metal --headless --frames 3 --script scripts/nonfinite_light.luau)
    set_tests_properties("lab: NaN samples are errors" PROPERTIES
        PASS_REGULAR_EXPRESSION "path-traced samples were NaN or infinite.*render\\.nonfinite_samples"
        SKIP_REGULAR_EXPRESSION "rhi\\.backend_unavailable")
    veach_gpu_test("lab: NaN samples are errors")
    # photo.AC4: without ray tracing photo mode is an error that names the fix, and the camera renders in real time.
    add_test(NAME "lab: photo mode without ray tracing is reported"
        COMMAND "${CMAKE_COMMAND}" -E env VEACH_DISABLE_RAY_TRACING=1
                $<TARGET_FILE:veach-lab> --rhi metal --headless --frames 3 --script scripts/cornell_box.luau)
    set_tests_properties("lab: photo mode without ray tracing is reported" PROPERTIES
        PASS_REGULAR_EXPRESSION "photo mode: '[^']+' has no hardware ray tracing.*real-time renderer instead"
        SKIP_REGULAR_EXPRESSION "does not support Metal 3|no Metal device")
    veach_gpu_test("lab: photo mode without ray tracing is reported")
    set(_update "")
    foreach(_golden "hello:background:3" "triangle_raster:triangle_raster:3" "triangle_raytraced:triangle_raytraced:3"
            "triangle_camera_raster:triangle_camera:3" "cornell_box:cornell_box:4" "flight_helmet:flight_helmet:4"
            "cornell_box_realtime:cornell_box_realtime:3" "flight_helmet_realtime:flight_helmet_realtime:3"
            "bistro_noon:bistro_noon:3" "bistro_sunset:bistro_sunset:3"
            "runtime_mesh_realtime:runtime_mesh_realtime:3" "runtime_mesh:runtime_mesh:4"
            "thin_triangles_realtime:thin_triangles_realtime:3" "blend_modes:blend_modes:3"
            "space_backdrop_small:space_backdrop:3" "taa_motion:taa_motion:24:taa"
            "terrain_materials:terrain_materials:4" "ocean_realtime:ocean_realtime:6"
            "clouds_realtime:clouds_realtime:8")
        string(REPLACE ":" ";" _golden "${_golden}")
        list(GET _golden 0 _script)
        list(GET _golden 1 _image)
        list(GET _golden 2 _frames)
        # Temporal AA off except in temporal goldens (golden_test.cmake).
        set(_taa VEACH_DISABLE_TAA=1)
        list(LENGTH _golden _fields)
        if(_fields GREATER 3)
            set(_taa VEACH_DISABLE_TAA=0)
        endif()
        list(APPEND _update COMMAND "${CMAKE_COMMAND}" -E env MTL_SHADER_VALIDATION=0 ${_taa} $<TARGET_FILE:veach-lab>
                --rhi metal --headless --frames ${_frames} --script scripts/${_script}.luau
                --screenshot "${_golden_dir}/${_image}.png")
    endforeach()
    foreach(_twilight ${_twilight_goldens})
        string(REPLACE ":" ";" _twilight "${_twilight}")
        list(GET _twilight 0 _name)
        list(GET _twilight 1 _scale)
        list(GET _twilight 2 _ev)
        list(APPEND _update COMMAND "${CMAKE_COMMAND}" -E env MTL_SHADER_VALIDATION=0 VEACH_DISABLE_TAA=1 ${_twilight_env}
                VEACH_SP10_SCALE=${_scale} VEACH_SP10_EV=${_ev} $<TARGET_FILE:veach-lab> --rhi metal --headless
                --frames 3 --script scripts/hello.luau --screenshot "${_golden_dir}/${_name}.png")
    endforeach()
    # Shader validation off, as in golden_test.cmake: with it, Metal's ray-query results vary run to run.
    add_custom_target(update-goldens ${_update}
        COMMENT "Regenerating golden images in tests/golden/ (review the diff before committing)"
        VERBATIM)
elseif(WIN32)
    veach_golden_test("golden: background (dx12)" hello background dx12)
    veach_golden_test("golden: triangle (raster, dx12)" triangle_raster triangle_raster dx12)
    veach_golden_test("golden: triangle (raytraced, dx12)" triangle_raytraced triangle_raytraced dx12)
    veach_golden_test("golden: triangle (camera, raster, dx12)" triangle_camera_raster triangle_camera dx12)
    veach_golden_test("golden: triangle (camera, raytraced, dx12)" triangle_camera_raytraced triangle_camera dx12)
    veach_scene_goldens(dx12)
    # backdrop.AC7 on DX12 (WARP): the bake and the composite run and log no error. The image is Metal's golden only:
    # a star exactly on a cell edge may land in another pixel with another GPU's float rounding.
    add_test(NAME "lab: the space backdrop renders (dx12)"
        COMMAND veach-lab --rhi dx12 --headless --frames 3 --script scripts/space_backdrop_small.luau)
    set_tests_properties("lab: the space backdrop renders (dx12)" PROPERTIES
        SKIP_REGULAR_EXPRESSION "rhi\\.backend_unavailable")
    veach_gpu_test("lab: the space backdrop renders (dx12)")
    # terrain_materials.AC5 on DX12 (WARP): the terrain material compiles, binds its arrays and table, and logs no error.
    add_test(NAME "lab: terrain materials render (dx12)"
        COMMAND veach-lab --rhi dx12 --headless --frames 4 --script scripts/terrain_materials.luau)
    set_tests_properties("lab: terrain materials render (dx12)" PROPERTIES
        SKIP_REGULAR_EXPRESSION "rhi\\.backend_unavailable")
    veach_gpu_test("lab: terrain materials render (dx12)")
    # visual_ocean.AC6 on DX12 (WARP): the ocean's passes compile, bind and draw without an error.
    add_test(NAME "lab: the ocean renders (dx12)"
        COMMAND veach-lab --rhi dx12 --headless --frames 4 --script scripts/ocean_realtime.luau)
    set_tests_properties("lab: the ocean renders (dx12)" PROPERTIES
        SKIP_REGULAR_EXPRESSION "rhi\\.backend_unavailable")
    veach_gpu_test("lab: the ocean renders (dx12)")
    # clouds.AC7 on DX12 (WARP): the clouds' passes compile, bind and run without an error.
    add_test(NAME "lab: the clouds render (dx12)"
        COMMAND veach-lab --rhi dx12 --headless --frames 4 --script scripts/clouds_realtime.luau)
    set_tests_properties("lab: the clouds render (dx12)" PROPERTIES
        SKIP_REGULAR_EXPRESSION "rhi\\.backend_unavailable")
    veach_gpu_test("lab: the clouds render (dx12)")
    add_test(NAME "lab: NaN samples are errors (dx12)"
        COMMAND veach-lab --rhi dx12 --headless --frames 3 --script scripts/nonfinite_light.luau)
    set_tests_properties("lab: NaN samples are errors (dx12)" PROPERTIES
        PASS_REGULAR_EXPRESSION "path-traced samples were NaN or infinite.*render\\.nonfinite_samples")
    veach_gpu_test("lab: NaN samples are errors (dx12)")
    # Two frames in flight under load (dx12.AC6). A debug-layer error makes the exit code 1.
    add_test(NAME "dx12: ray-traced soak"
        COMMAND veach-lab --rhi dx12 --headless --frames 300 --script scripts/triangle_raytraced.luau)
    set_tests_properties("dx12: ray-traced soak" PROPERTIES TIMEOUT 900)
    veach_gpu_test("dx12: ray-traced soak")
    # A window, a swapchain, present and a resize on frame 10 (dx12.AC8), on the runner's desktop.
    add_test(NAME "lab: windowed DX12 run"
        COMMAND "${CMAKE_COMMAND}" -DLAB=$<TARGET_FILE:veach-lab> -DFRAMES=30
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/windowed_test.cmake")
    veach_gpu_test("lab: windowed DX12 run")
endif()
# Same triangle, two renderers: the committed goldens must agree with each other (no GPU needed).
add_test(NAME "golden: raster and ray-traced goldens agree"
    COMMAND veach-cli imgdiff "${PROJECT_SOURCE_DIR}/tests/golden/triangle_raster.png"
            "${PROJECT_SOURCE_DIR}/tests/golden/triangle_raytraced.png" --max-mean 0.005)

# Leak checks (macOS `leaks`, ADR 0016). Not under ASan: leaks cannot inspect sanitized processes.
if(VEACH_LEAK_CHECK)
    if(NOT APPLE OR VEACH_SANITIZE)
        message(FATAL_ERROR "VEACH_LEAK_CHECK needs macOS and no VEACH_SANITIZE (use the 'leaks' preset)")
    endif()
    set(_leak_check sh "${PROJECT_SOURCE_DIR}/tools/scripts/leak-check.sh")
    # Without the end-to-end slice replays and the canonical terrain suites (as the asan test preset), which take most
    # of the time under `leaks`; CI's macOS Debug job and Windows run them.
    add_test(NAME "leaks: unit tests" COMMAND ${_leak_check} $<TARGET_FILE:veach-tests>
        "--test-case-exclude=*the slice at s =*,*biomes.AC*,*water.AC9*,*backdrop.AC6*,*sp13.AC3*")
    # The whole unit suite under `leaks`: 115 s on CI's runner before the frames and procgen tests joined; past 600 s
    # once the scatter tests joined.
    set_tests_properties("leaks: unit tests" PROPERTIES TIMEOUT 1200)
    add_test(NAME "leaks: lab headless run"
        COMMAND ${_leak_check} $<TARGET_FILE:veach-lab> --script scripts/hello.luau --frames 3 --headless)
endif()

# Benchmarks: built with the tests, run by hand (not part of ctest).
add_executable(veach-bench-script bench/script_bench.cpp)
target_link_libraries(veach-bench-script PRIVATE veach::veach)
set_target_properties(veach-bench-script PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-script)

# Transform propagation over 100k entities: flat, wide and deep hierarchies (docs/specs/frames/spec.md).
add_executable(veach-bench-transforms bench/transform_bench.cpp)
target_link_libraries(veach-bench-transforms PRIVATE veach::veach)
set_target_properties(veach-bench-transforms PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-transforms)

# veach::physics: ms per step of SP-11's pile per body and thread count, on the engine's job system (physics.AC11).
add_executable(veach-bench-physics bench/physics_bench.cpp)
target_link_libraries(veach-bench-physics PRIVATE veach::physics)
set_target_properties(veach-bench-physics PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-physics)

# veach::JobSystem: ms and speedup of the canonical 10^7-item workload per thread count (ADR 0073).
add_executable(veach-bench-jobs bench/jobs_bench.cpp)
target_link_libraries(veach-bench-jobs PRIVATE veach::core)
set_target_properties(veach-bench-jobs PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-jobs)

# veach::dmath: ns/call against the platform libm and 10^7-input hashes (docs/research/spikes/sp-02-dmath.md).
add_executable(veach-bench-dmath bench/dmath_bench.cpp)
target_link_libraries(veach-bench-dmath PRIVATE veach::core)
target_include_directories(veach-bench-dmath PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(veach-bench-dmath PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-dmath)
# VCH-078: dmath is bit-equal over 10^7 inputs per function. Windows CI checks the hashes committed from the Mac; about
# a minute in a Debug build, so it is in the full set and skipped under sanitizers and leak checks.
if(NOT VEACH_SANITIZE AND NOT VEACH_LEAK_CHECK)
    add_test(NAME "dmath: 10^7-input hashes match the committed ones" COMMAND veach-bench-dmath --hash-only)
    set_tests_properties("dmath: 10^7-input hashes match the committed ones" PROPERTIES LABELS full TIMEOUT 900)
endif()
# Spike SP-03 (VCH-079), throwaway: a Luau Position userdata vs vector (propagation: veach-bench-transforms).
add_executable(veach-bench-sp03-position bench/sp03_position_bench.cpp)
target_link_libraries(veach-bench-sp03-position PRIVATE Luau.VM Luau.Compiler)
set_target_properties(veach-bench-sp03-position PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-sp03-position)
# Spike SP-05 (VCH-081), throwaway: 100,000 systems through S1 and B1, histograms, violations, systems/s, hashes
# across thread counts and scales (docs/research/spikes/sp-05-system-statistics.md).
add_executable(veach-bench-sp05-systems bench/sp05_system_stats.cpp)
target_link_libraries(veach-bench-sp05-systems PRIVATE veach_space_gen)
set_target_properties(veach-bench-sp05-systems PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-sp05-systems)
# Spike SP-04 (VCH-080), throwaway: cost of bodies on rails and the findings tables (docs/research/spikes/sp-04-orrery-clock.md).
add_executable(veach-bench-sp04 bench/sp04_orrery_bench.cpp)
target_link_libraries(veach-bench-sp04 PRIVATE veach::space)
target_include_directories(veach-bench-sp04 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(veach-bench-sp04 PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-sp04)
# Spike SP-08 (VCH-084), throwaway: marching cubes + Transvoxel against surface nets + skirts: counts, ms per chunk, seam
# checks, hashes, and a lab project for screenshots (docs/research/spikes/sp-08-mesher.md).
add_executable(veach-bench-sp08-mesher bench/sp08_mesher_bench.cpp)
target_link_libraries(veach-bench-sp08-mesher PRIVATE veach::voxel)
target_include_directories(veach-bench-sp08-mesher PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(veach-bench-sp08-mesher PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-sp08-mesher)
# Spike SP-07 (VCH-083), throwaway: climate hook cells/s and per-call overhead in the Luau procgen sandbox
# (docs/research/spikes/sp-07-luau-generator.md).
add_executable(veach-bench-sp07 bench/sp07_luau_generator_bench.cpp)
target_link_libraries(veach-bench-sp07 PRIVATE veach::veach veach_space_gen)
target_include_directories(veach-bench-sp07 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(veach-bench-sp07 PRIVATE VEACH_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(veach-bench-sp07 PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-sp07)
# engine/procgen (procgen.AC11): the CPU interpreter's samples/s on cube faces and lattice chunks, 1 and N threads.
add_executable(veach-bench-procgen bench/procgen_bench.cpp)
target_link_libraries(veach-bench-procgen PRIVATE veach::procgen)
target_compile_definitions(veach-bench-procgen PRIVATE VEACH_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(veach-bench-procgen PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-procgen)
# engine/voxel (voxel.AC11): chunks/s of the streaming jobs on 1, 4 and all threads, SP-09's 100 m benchmark.
add_executable(veach-bench-terrain bench/terrain_bench.cpp)
target_link_libraries(veach-bench-terrain PRIVATE veach::voxel)
target_include_directories(veach-bench-terrain PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(veach-bench-terrain PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-terrain)
# space (VCH-160, VCH-161): the slice planet's biome terrain, its streaming cost in a governed descent and a CPU preview
# of a place's relief and profile.
add_executable(veach-bench-planet bench/planet_bench.cpp)
target_link_libraries(veach-bench-planet PRIVATE veach::space veach_space_gen)
set_target_properties(veach-bench-planet PROPERTIES FOLDER "tests")
veach_apply_warnings(veach-bench-planet)
