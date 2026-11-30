// Stable error codes. Each code MUST have a matching "## <slug>" section in
// docs/reference/errors.md (enforced by tests/core/test_error.cpp).
// Never rename or reuse a slug: tools and docs link to it.
//
// VEACH_ERROR(enumerator, "slug", "one-line summary")

VEACH_ERROR(internal, "core.internal", "An engine invariant was violated")
VEACH_ERROR(io_failed, "core.io_failed", "A file could not be read or written")

VEACH_ERROR(cli_unknown_flag, "cli.unknown_flag", "An unknown command-line flag was passed")
VEACH_ERROR(cli_invalid_value, "cli.invalid_value", "A command-line flag received an invalid value")
VEACH_ERROR(cli_conflicting_flags, "cli.conflicting_flags", "Two command-line flags contradict each other")

VEACH_ERROR(project_not_found, "project.not_found", "The project directory or veach.project.json was not found")
VEACH_ERROR(data_parse_failed, "data.parse_failed", "A JSON data file is not valid JSON")
VEACH_ERROR(data_unknown_field, "data.unknown_field", "A JSON data file contains a field the type does not have")
VEACH_ERROR(data_type_mismatch, "data.type_mismatch", "A JSON value has the wrong type for its field")

VEACH_ERROR(engine_init_failed, "engine.init_failed", "An engine initialization step failed")

VEACH_ERROR(ecs_unreflected_component, "ecs.unreflected_component",
            "A component was registered without reflection data")
VEACH_ERROR(ecs_unknown_component, "ecs.unknown_component", "A component name does not name a reflected component")
VEACH_ERROR(ecs_unknown_entity, "ecs.unknown_entity", "An entity id or path does not name a live entity")
VEACH_ERROR(mcp_unknown_tool, "mcp.unknown_tool", "An MCP client called a tool that does not exist")
VEACH_ERROR(mcp_invalid_arguments, "mcp.invalid_arguments", "An MCP tool call has missing or ill-typed arguments")
VEACH_ERROR(mcp_duplicate_tool, "mcp.duplicate_tool", "A module registered an MCP tool name that is already taken")
VEACH_ERROR(mcp_invalid_tool, "mcp.invalid_tool", "A module registered an MCP tool with a bad name, schema or handler")
VEACH_ERROR(ecs_unknown_phase, "ecs.unknown_phase", "A system was attached to a phase that does not exist")
VEACH_ERROR(ecs_not_a_frame, "ecs.not_a_frame", "An entity given as a reference frame has no ReferenceFrame")
VEACH_ERROR(ecs_frame_has_transform, "ecs.frame_has_transform",
            "A ReferenceFrame entity also has a Transform, which the frame ignores")
VEACH_ERROR(ecs_handoff_name_conflict, "ecs.handoff_name_conflict",
            "A handoff would put an entity next to a sibling with the same name")

VEACH_ERROR(platform_init_failed, "platform.init_failed", "The platform backend failed to initialize")
VEACH_ERROR(platform_window_failed, "platform.window_failed", "The OS window could not be created")
VEACH_ERROR(input_unknown_action, "input.unknown_action", "A script or tool named an input action that is not bound")
VEACH_ERROR(input_unknown_axis, "input.unknown_axis", "An analog axis name in a project or tool is not a veach::Axis")
VEACH_ERROR(input_unknown_key, "input.unknown_key",
            "An input binding or injected event names a key that does not exist")

VEACH_ERROR(asset_not_found, "asset.not_found", "An asset path does not exist")
VEACH_ERROR(asset_no_loader, "asset.no_loader", "No loader is registered for an asset's file extension")
VEACH_ERROR(asset_load_failed, "asset.load_failed", "A loader failed to load an asset")
VEACH_ERROR(asset_meta_invalid, "asset.meta_invalid", "An asset's .meta sidecar is malformed")

VEACH_ERROR(script_compile_failed, "script.compile_failed", "A Luau script has a syntax error")
VEACH_ERROR(script_runtime_error, "script.runtime_error", "A Luau script raised an error; its writes were discarded")
VEACH_ERROR(script_unknown_component, "script.unknown_component", "A script used a component name that does not exist")
VEACH_ERROR(script_duplicate_system, "script.duplicate_system", "Two scripts registered a system with the same name")
VEACH_ERROR(script_load_time_only, "script.load_time_only", "A load-time-only function was called from inside a system")
VEACH_ERROR(script_unknown_module, "script.unknown_module", "require() was called with an unknown module")
VEACH_ERROR(script_component_conflict, "script.component_conflict",
            "A script redefined a component with different fields")
VEACH_ERROR(script_invalid_value, "script.invalid_value", "A Luau value does not match the component's field type")
VEACH_ERROR(script_unsupported_field, "script.unsupported_field",
            "A component field type cannot be represented in Luau")
VEACH_ERROR(script_unknown_function, "script.unknown_function",
            "veach.call() named a script function no module registered")
VEACH_ERROR(script_invalid_function, "script.invalid_function",
            "A module registered a script function with a bad or taken name, or no handler")
VEACH_ERROR(procgen_budget_exceeded, "procgen.budget_exceeded",
            "A generator hook ran past its safepoint, wall-clock or memory budget")
VEACH_ERROR(procgen_graph_invalid, "procgen.graph_invalid",
            "A field graph is malformed: an unknown node type, a bad port, a length without a unit class, a cycle")
VEACH_ERROR(procgen_stage_invalid, "procgen.stage_invalid",
            "A generation stage cannot be registered: a duplicate id and version, a malformed id, a tier violation")
VEACH_ERROR(procgen_stage_failed, "procgen.stage_failed", "A generation stage failed; nothing of its output was kept")
VEACH_ERROR(procgen_erosion_invalid, "procgen.erosion_invalid",
            "An erosion run's grid or settings are out of range: too few nodes, a wrong count, unsorted strata")
VEACH_ERROR(
    procgen_map_invalid, "procgen.map_invalid",
    "A field map is malformed, or a cached one is unreadable: a degenerate chart, a wrong size, a ragged border")
VEACH_ERROR(physics_shape_invalid, "physics.shape_invalid",
            "A physics shape or terrain collider cannot be built: bad dimensions, indices or triangles")
VEACH_ERROR(physics_capacity, "physics.capacity",
            "A physics scene is full: more bodies, body pairs or contacts than its settings allow")
VEACH_ERROR(physics_not_on_lattice, "physics.not_on_lattice",
            "Terrain colliders were sent to a physics scene whose origin is not a lattice point")
VEACH_ERROR(physics_invalid_transfer, "physics.invalid_transfer",
            "A body cannot move to that physics scene: unknown scene, or a frame change with other bodies there")
VEACH_ERROR(physics_collider_tick, "physics.collider_tick",
            "Terrain colliders were made for another tick than the physics world is at")
VEACH_ERROR(biome_invalid, "biome.invalid",
            "A biome or planet type file is malformed: an unknown field, a bad window, a parameter out of range")
VEACH_ERROR(biome_unknown, "biome.unknown",
            "A biome, planet type or feature kind that no file or build defines was named")
VEACH_ERROR(universe_settings_invalid, "universe.settings_invalid",
            "A universe's creator settings are out of range or were changed after it was realized")
VEACH_ERROR(universe_system_invalid, "universe.system_invalid",
            "A universe names a system address or body that does not exist")
VEACH_ERROR(voxel_density_invalid, "voxel.density_invalid",
            "A terrain density source cannot be built: a missing program output or a setting out of range")
VEACH_ERROR(
    voxel_brush_invalid, "voxel.brush_invalid",
    "A brush op cannot be applied: an unknown kind or version, a radius out of range, a sequence number out of order")
VEACH_ERROR(voxel_base_mismatch, "voxel.base_mismatch",
            "An edited chunk's regenerated base samples differ from the base its override record was made on")

VEACH_ERROR(rhi_backend_unavailable, "rhi.backend_unavailable",
            "The requested RHI backend is not available on this platform")
VEACH_ERROR(rhi_not_implemented, "rhi.not_implemented", "The requested RHI feature is not available on this backend")
VEACH_ERROR(rhi_gpu_error, "rhi.gpu_error", "The GPU reported an error while executing commands")
VEACH_ERROR(render_screenshot_failed, "render.screenshot_failed", "A screenshot could not be captured or written")
VEACH_ERROR(render_graph_invalid, "render.graph_invalid", "A render graph pass declared an impossible resource access")
VEACH_ERROR(replay_invalid, "replay.invalid", "A recording cannot be replayed with this run")
VEACH_ERROR(replay_diverged, "replay.diverged", "A replay's simulation state differs from the recording's")
VEACH_ERROR(render_history_lost, "render.history_lost",
            "Path-traced pixels read back something other than the accumulation they last wrote")
VEACH_ERROR(render_nonfinite_samples, "render.nonfinite_samples", "The path tracer produced NaN or infinite samples")
VEACH_ERROR(render_nonfinite_pixels, "render.nonfinite_pixels", "The real-time renderer wrote NaN or infinite radiance")
VEACH_ERROR(render_mesh_invalid, "render.mesh_invalid", "A runtime mesh submitted to the MeshStore is malformed")
VEACH_ERROR(render_mesh_unknown, "render.mesh_unknown", "A MeshStore call named a mesh or material it does not hold")
VEACH_ERROR(render_readback_dropped, "render.readback_dropped",
            "A GPU readback was dropped because its frame was never submitted")
VEACH_ERROR(rhi_invalid_surface, "rhi.invalid_surface", "The native window handle given to the RHI is invalid")
VEACH_ERROR(rhi_invalid_descriptor, "rhi.invalid_descriptor",
            "A shader used a descriptor handle that names no live resource of its kind")
VEACH_ERROR(rhi_invalid_texture, "rhi.invalid_texture", "A texture description cannot be created on every backend")
VEACH_ERROR(rhi_invalid_pipeline, "rhi.invalid_pipeline", "A pipeline description is inconsistent")
VEACH_ERROR(rhi_invalid_sampler, "rhi.invalid_sampler", "A sampler description is out of range or inconsistent")
VEACH_ERROR(nature_unknown_generator, "nature.unknown_generator",
            "A procedural model names a generator no one registered")
VEACH_ERROR(nature_invalid_params, "nature.invalid_params",
            "A procedural model's parameters are malformed or out of range")
VEACH_ERROR(parts_unknown_generator, "parts.unknown_generator", "A part names a part generator no one registered")
VEACH_ERROR(parts_invalid_params, "parts.invalid_params",
            "A part's parameters or a paint are malformed or out of range")
VEACH_ERROR(parts_invalid_part, "parts.invalid_part", "A part generator returned sections the mesher cannot loft")
VEACH_ERROR(parts_unknown_socket, "parts.unknown_socket", "An assembly fills a socket its parent part does not have")
VEACH_ERROR(parts_socket_mismatch, "parts.socket_mismatch",
            "A part does not fit its socket's kind or size, or breaks the socket pair's symmetry")
VEACH_ERROR(parts_missing_part, "parts.missing_part", "A required socket is empty, or a mirror names an empty slot")
VEACH_ERROR(parts_part_overlap, "parts.part_overlap", "Two parts of an assembly overlap")
VEACH_ERROR(ship_invalid_record, "ship.invalid_record",
            "A ship record is malformed or names an unknown type, style or tier")
VEACH_ERROR(scatter_unknown_body, "scatter.unknown_body", "A scatter call names a body that has no scatter")
