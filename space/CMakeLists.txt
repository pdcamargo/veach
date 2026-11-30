# The space toolbox (docs/adr/0042-space-toolbox-layering.md): a layer on top of the engine. It links the engine like
# any game does; the engine never links it, and tools/scripts/check_repo.py fails if engine/ names it. Today it holds
# spike code (docs/research/spikes/) that the real toolbox replaces: SP-04's universe clock and bodies on rails
# (ADR 0047, 0048, 0049) here, SP-05's generation stages in gen/. Canonical files carry a `// veach: canonical` header
# (ADR 0043).
add_library(veach_space STATIC
    src/atmosphere.cpp  # spike SP-10 (VCH-086)
    src/biome_terrain.cpp # VCH-158: biomes and features lowered to field graphs, the point query
    src/biomes.cpp        # VCH-158: the biome catalog (built-in and project files)
    src/biome_module.cpp  # VCH-158: biome files as assets, hot reload, the planet MCP tools
    "${CMAKE_CURRENT_BINARY_DIR}/builtin_biomes.cpp"
    src/backdrop.cpp      # VCH-133: the system's space backdrop
    src/clock.cpp
    src/clouds.cpp        # VCH-186: the clouds from the canonical weather
    src/erosion.cpp       # VCH-175: erosion regions at generation, cached (ADR 0118)
    src/flight.cpp        # VCH-115: governor, handoff bands, assisted flight
    src/mcp_tools.cpp
    src/ocean.cpp         # VCH-155: a body's sea: sea level, the ocean mask, tides from the rails
    src/orbit.cpp
    src/orrery.cpp
    src/presets.cpp
    src/realization.cpp   # VCH-115: the realization layer (ADR 0049, 0088)
    src/scatter.cpp       # VCH-159: biome scatter sets as the engine's scatter layers
    src/ship_module.cpp   # VCH-206: Ship, ShipGenerate, ShipInfo, ShipStats, the ship MCP tools
    src/ship_parts.cpp    # VCH-206: the ship part generators (ADR 0135)
    src/ships.cpp         # VCH-206: records, styles, types, space:ship@1, rules, validation (ADR 0134)
    "${CMAKE_CURRENT_BINARY_DIR}/builtin_ships.cpp"
    src/sun.cpp
    src/surface.cpp       # VCH-130: terrain materials per body (biomes, climate, palettes)
    src/terrain.cpp       # VCH-115: terrain fields per body
    src/universe.cpp      # VCH-115: UniverseModule
    src/walk.cpp          # VCH-199: a character on foot, third person
    src/sim_cells.cpp     # VCH-154: the sim-cell grid (ADR 0057)
    src/weather.cpp       # VCH-154: the canonical weather
    src/weather_module.cpp # VCH-154: the weather service, its MCP tools and Luau functions
    src/weather_override.cpp # VCH-171: forced weather over the canonical one (ADR 0131)
    src/weather_particles.cpp) # VCH-174: the wind and precipitation in the particles (ADR 0119)
add_library(veach::space ALIAS veach_space)

# The built-in biomes, planet types and hooks (space/biomes/), compiled in: every app has them without files.
file(GLOB _builtin_biomes CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/biomes/*.json"
     "${CMAKE_CURRENT_SOURCE_DIR}/biomes/*.luau")
list(SORT _builtin_biomes)
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/builtin_biomes.cpp"
    COMMAND "${CMAKE_COMMAND}" "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/builtin_biomes.cpp" "-DFILES=${_builtin_biomes}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/biomes/embed.cmake"
    DEPENDS ${_builtin_biomes} "${CMAKE_CURRENT_SOURCE_DIR}/biomes/embed.cmake"
    COMMENT "Embedding the built-in biomes"
    VERBATIM)
# The built-in ship data (space/ships/: styles, types, rules), compiled in.
file(GLOB _builtin_ships CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ships/*.json")
list(SORT _builtin_ships)
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/builtin_ships.cpp"
    COMMAND "${CMAKE_COMMAND}" "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/builtin_ships.cpp" "-DFILES=${_builtin_ships}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/ships/embed.cmake"
    DEPENDS ${_builtin_ships} "${CMAKE_CURRENT_SOURCE_DIR}/ships/embed.cmake"
    COMMENT "Embedding the built-in ship data"
    VERBATIM)
# Ship generation is trigonometry per vertex: optimized in Debug as engine/nature and engine/parts are (results are
# unchanged, the strict floating-point flags still apply). Clang only: MSVC's /O2 conflicts with /RTC1.
if(NOT MSVC)
    set_source_files_properties(src/ship_parts.cpp src/ships.cpp PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Debug>:-O2>")
endif()
target_include_directories(veach_space PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(veach_space PUBLIC veach::veach)
set_target_properties(veach_space PROPERTIES FOLDER "space")
veach_apply_warnings(veach_space)

add_subdirectory(gen)  # spike SP-05 (VCH-081): generation stages S1 and B1
target_link_libraries(veach_space PUBLIC veach_space_gen)
