# Error reference

Every Veach error has a stable code (the `[slug]` at the end of the message, or the `code` field in JSON logs). Codes never change meaning and are never reused. Each section says what the error means and how to fix it.

The list is defined in `engine/core/include/veach/core/error_codes.inl`. `tests/core_tests.cpp` fails if a code has no section here.

## core.internal

**An engine invariant was violated.**

An engine bug, not a usage error. The message names the failed invariant and source location. Report it with the log (run with `--log-format json` to attach machine-readable output).

## core.io_failed

**A file could not be read or written.**

Check that the path exists and is readable or writable. Relative paths are resolved against the project directory, not the working directory.

## cli.unknown_flag

**An unknown command-line flag was passed.**

The hint suggests the closest known flag. `--help` lists every core flag. Flags are the same for every Veach app.

## cli.invalid_value

**A command-line flag received an invalid value.**

The message shows the value received; the hint lists accepted values. Numbers must be non-negative integers.

## cli.conflicting_flags

**Two command-line flags contradict each other.**

Pass only one of the conflicting flags (for example `--headless` or `--window`, not both).

## project.not_found

**The project directory or veach.project.json was not found.**

`--project` must point at a directory containing `veach.project.json`, or at the file itself.

## data.parse_failed

**A JSON data file is not valid JSON.**

The file is not valid JSON. The message includes the line and column. JSON allows no comments and no trailing commas.

## data.unknown_field

**A JSON data file contains a field the type does not have.**

The field does not exist on the reflected type. The hint suggests the closest field. The generated schema in `schemas/` lists every field; editors that understand `$schema` autocomplete them.

## data.type_mismatch

**A JSON value has the wrong type for its field.**

The value has the wrong JSON type, or an enum value is not one of the constants (the hint lists them).

## engine.init_failed

**An engine initialization step failed.**

An init step failed; the message names the step and the underlying error. Steps that had completed were shut down in reverse order.

## ecs.unreflected_component

**A component was registered without reflection data.**

Add reflection for every listed component: `world.component<T>().member(&T::field, "field")` for each field. Tags (empty structs) need none. Reflection is mandatory: tools, scripts, schemas and MCP cannot see unreflected data.

## ecs.unknown_phase

**A system was attached to a phase that does not exist.**

Phases are fixed: Startup, Input, Simulation, PostSimulation, TransformPropagation, PreExtract, Extract, Render, Shutdown. The hint suggests the closest one.

## ecs.not_a_frame

**An entity given as a reference frame has no ReferenceFrame.**

`frame_pose`, `handoff`, `veach.frames.convert` and `veach.frames.up` take a frame: an entity with `ReferenceFrame`, or nil (C++: a null `Entity`) for the root world. Pass the frame itself, not an entity inside it (`veach.frames.of(e)` finds that). See [docs/specs/frames/spec.md](../specs/frames/spec.md).

## ecs.frame_has_transform

**A ReferenceFrame entity also has a Transform, which the frame ignores.**

A frame's pose relative to its parent frame is its `ReferenceFrame` (`position`, `orientation`); its children start from the identity. Remove the `Transform`, and move the frame by writing `ReferenceFrame`. Put a mesh for the frame (a ship's hull) on a child entity.

## ecs.handoff_name_conflict

**A handoff would put an entity next to a sibling with the same name.**

Names are unique among siblings. Rename the entity, or the sibling in the target frame, before handing it off.

## platform.init_failed

**The platform backend failed to initialize.**

SDL could not start (usually: no display). Run with `--headless` in CI, over SSH or in containers.

## platform.window_failed

**The OS window could not be created.**

The OS refused to create the window. Check the size in `veach.project.json`, or run `--headless`.

## input.unknown_action

**A script or tool named an input action that is not bound.**

Actions come from `"input"` in `veach.project.json` (or `veach::bind_action` in C++). The hint suggests the
closest bound action. Add the action to the project file, or fix the name. See
[input](../specs/input/spec.md).

## input.unknown_key

**An input binding or injected event names a key that does not exist.**

Key names are the constants of `veach::Key`: `a`–`z`, `digit0`–`digit9`, `space`, `enter`, `escape`, `tab`,
`backspace`, the arrows `left`/`right`/`up`/`down`, `left_shift`, `right_ctrl`…, `f1`–`f12`, the mouse
buttons `mouse_left`, `mouse_right`, `mouse_middle`, and the gamepad buttons `gamepad_south`, `gamepad_east`,
`gamepad_west`, `gamepad_north`, `gamepad_left_shoulder`, `gamepad_dpad_up`…. The hint suggests the closest one.

## input.unknown_axis

**An analog axis name in a project or tool is not a `veach::Axis`.**

The `source` of an entry under `"axes"` in `veach.project.json`, or the `axis` of MCP `send_input`, must be one
of `mouse_x`, `mouse_y`, `mouse_wheel_x`, `mouse_wheel_y`, `gamepad_left_x`, `gamepad_left_y`,
`gamepad_right_x`, `gamepad_right_y`, `gamepad_left_trigger`, `gamepad_right_trigger`. The hint suggests the
closest one. See [input](../specs/input/spec.md).

## asset.not_found

**An asset path does not exist.**

The path is relative to the project directory. The hint suggests a similarly named file in the same folder.

## asset.no_loader

**No loader is registered for an asset's file extension.**

No registered loader claims the file extension for the requested asset type. Register one with `AssetServer::add_loader()`.

## asset.load_failed

**A loader failed to load an asset.**

The loader rejected the file; the message carries the loader's reason.

## asset.meta_invalid

**An asset's .meta sidecar is malformed.**

The `.meta` sidecar is not valid JSON or has a malformed `id`. Restore it from version control. Deleting it mints a new id, which breaks references to the asset.

## script.compile_failed

**A Luau script has a syntax error.**

Luau syntax error. The message has `file:line`. Run `luau-analyze` on the file for full diagnostics.

## script.runtime_error

**A Luau script raised an error; its writes were discarded.**

A script raised an error. For a script's top level, nothing it did was applied: no components written, no systems registered. For a system, that run's writes were discarded and the system runs again next time. The process exits with code 1 at the end of the run.

## script.unknown_component

**A script used a component name that does not exist.**

The component name is not defined. Define it with `veach.component(name, defaults)` or use a C++ component from `veach.components`. The hint suggests the closest name.

## script.duplicate_system

**Two scripts registered a system with the same name.**

System names are global across scripts. Rename one of them.

## script.load_time_only

**A load-time-only function was called from inside a system.**

`veach.component` and `veach.system` can only be called while a script's top level runs, not from inside a system.

## script.unknown_module

**require() was called with an unknown module.**

Only `require("@veach")` exists in v0.

## script.component_conflict

**A script redefined a component with different fields.**

A script component with this name already exists with different fields, or the name is taken by a C++ component or entity. Use a different name or make the definitions identical.

## script.invalid_value

**A Luau value does not match the component's field type.**

A value written from Luau does not match the field's type, or names a field that does not exist (the hint suggests the closest one). Field types: boolean, number, string, vector, or an enum constant name.

## script.unsupported_field

**A component field type cannot be represented in Luau.**

The field type cannot be represented in Luau (arrays, maps, opaque types other than strings). Script component fields may be boolean, number, string or vector.

## script.unknown_function

**veach.call() named a script function no module registered.**

`veach.call(name, args)` reaches functions modules register in the `ScriptFunctions` service (`weather_at`,
`forecast`, `weather_systems` in apps with a universe). The hint suggests the closest name or lists the registered
ones; an app without the module that provides a function doesn't have it.

## script.invalid_function

**A module registered a script function with a bad or taken name, or no handler.**

`ScriptFunctions::add` refuses names that are not 1-64 characters of `A-Z a-z 0-9 _ .`, names already registered,
and functions without a handler. Rename it (prefixed with the module's area if it could clash) or register it from
one module only. Guide: [extending](../guides/extending.md#k-an-mcp-tool).

## procgen.budget_exceeded

**A generator hook ran past its safepoint, wall-clock or memory budget.**

A Luau generator hook in the procgen sandbox ([ADR 0052](../adr/0052-procgen-runtime.md)) was stopped and its outputs
were discarded. The message says which budget: **safepoints** (loop iterations, calls and returns; deterministic, so
the same hook fails the same way on every machine), **wall clock** (a hang guard that differs between machines) or
**memory**. Usually a loop never ends or a table grows without end. If the work is genuinely that large, split it
into several calls (per cube face or per row) or raise the budget in `SandboxOptions`.

## procgen.graph_invalid

**A field graph is malformed: an unknown node type, a bad port, a length without a unit class, a cycle.**

A field graph ([procgen spec](../specs/procgen/spec.md), [guide](../guides/procgen.md)) failed to load or compile. The
message names the graph and the node; the hint says the fix. Common causes: a node type without its version
(`veach:fbm` instead of `veach:fbm@1`) or a version this build does not have; a length written as a bare number
(write `{"planet_m": 3000000}` or `{"m": 3}`); a length whose unit class does not match the position it samples
(`planet_m` lengths go with `p_planet`, `m` lengths with `p_local`); a port wired to the wrong kind of value (a
position input into a scalar port); a cycle. Unknown fields and parameters are `data.unknown_field`, invalid JSON
`data.parse_failed`.

## procgen.stage_invalid

**A generation stage cannot be registered: a duplicate id and version, a malformed id, a tier violation.**

`StageRegistry::add` refused a stage ([ADR 0051](../adr/0051-staged-generation-pipeline.md)). Stage ids are
`namespace:name` (lowercase, digits, `_`, `.` and `-`); each (id, version) is registered once, so a changed output
needs a new version beside the old one ([ADR 0055](../adr/0055-universe-identity-and-versioning.md)). Data flows only
down the determinism tiers ([ADR 0043](../adr/0043-determinism-tiers-and-strict-floating-point.md)): a canonical stage
cannot read a replay or visual one.

## procgen.stage_failed

**A generation stage failed; nothing of its output was kept.**

A stage function returned an error, or one of its inputs failed. The message names the stage, its version and the
address, followed by the original error, whose hint still applies. Nothing is cached, so fixing the input or the
stage and asking again re-runs it.

## procgen.erosion_invalid

**An erosion run's grid or settings are out of range: too few nodes, a wrong count, unsorted strata.**

`veach::procgen::erode` ([ADR 0118](../adr/0118-terrain-from-generated-erosion-maps.md)) refused its input before
running. The message names what: fewer than 5 x 5 nodes or a height count that is not width x height, a height that
is not finite, a negative rate, `uplift` or `held` with a value count other than one per node, or strata not sorted
by `bottom_m`. For a planet type's `erosion` block the same checks surface as `biome.invalid` naming the region.

## procgen.map_invalid

**A field map is malformed, or a cached one is unreadable: a degenerate chart, a wrong size, a ragged border.**

A field map (`veach/procgen/field_map.hpp`, read by `veach:map@1` nodes, [ADR 0118](../adr/0118-terrain-from-generated-erosion-maps.md))
was refused. The message names the problem: a chart whose cell or size is zero or whose axes are not orthonormal, a
channel whose value count is not width x height, a value that is not finite, or a channel whose outer two rings of
nodes are not all its `outside` value (a map must fade into the program around it; taper the data to the outside
value at its border). From a cache file it means the file is truncated or was written by another format: delete the
cache directory named in the message and the data is generated again, the same bits as before.

## physics.shape_invalid

**A physics shape or terrain collider cannot be built: bad dimensions, indices or triangles.**

Jolt refused a shape ([physics spec](../specs/physics/spec.md), [guide](../guides/physics.md)); the message names the
shape or the terrain chunk and Jolt's reason. For a terrain collider, hand over the mesher's mesh as it is: fixed-point
vertices (lattice units × 2^fixed_bits), three indices per triangle, each naming a vertex, and one adjacency byte per
triangle or none. A body or character without a shape fails the same way.

## physics.capacity

**A physics scene is full: more bodies, body pairs or contacts than its settings allow.**

A scene is sized when it is made (`SceneSettings::max_bodies`, `max_body_pairs`, `max_contact_constraints`). Adding a
body past `max_bodies` fails; a step that finds more pairs or contacts than the scene holds logs this error and drops
the excess, so the simulation is no longer the one a bigger scene would run. Raise the limit named in the message.

## physics.not_on_lattice

**Terrain colliders were sent to a physics scene whose origin is not a lattice point.**

Terrain collider vertices must land on the canonical mesh's lattice positions exactly
([ADR 0077](../adr/0077-amendments-from-sp-12.md) decision 6), so a scene that holds them sits on a lattice point with
the frame's axes. Create it with `SceneSettings::lattice_origin`, or re-anchor it with
`set_origin(scene, LatticePoint)`; `set_origin(scene, dvec3)` leaves the lattice.

## physics.invalid_transfer

**A body cannot move to that physics scene: unknown scene, or a frame change with other bodies there.**

`PhysicsWorld::transfer` (or `add_body`, `add_character`) named a scene that does not exist, or asked a scene that
holds other bodies to change its parent frame. Only an empty scene changes frames (a free-flight scene that follows
one craft through a handoff altitude); move the other bodies first, or transfer into a scene already in that frame.
The ECS binding logs it too when a `RigidBody` is not a direct child of a frame with a `PhysicsScene`.

## physics.collider_tick

**Terrain colliders were made for another tick than the physics world is at.**

`TerrainColliders` (the bridge from a voxel `TerrainBody` to a physics scene) received an update whose install tick
is not the physics world's `tick() + 2`: `TerrainBody::update_colliders` was called with another clock. The colliders
still install before step `tick() + 2`; pass `physics.tick()` so that both areas agree on when they land (ADR 0077,
K = 2).
## biome.invalid

**A biome or planet type file is malformed: an unknown field, a bad window, a parameter out of range.**

Biomes and planet types are JSON files ([biomes spec](../specs/biomes/spec.md), [guide](../guides/biomes.md)): the
toolbox's built-ins in `space/biomes/` and a project's own in `biomes/`. The message names the file, the id and the
field; the hint says what is allowed there (an unknown field gets a did-you-mean). Common causes: a window that does
not rise (`"above": [0.3, 0.1]`), a feature parameter its kind does not have, a length without a unit class
(`{"planet_m": ...}` or `{"m": ...}`; heights also take `{"relief": ...}`), a planet type whose biomes need more than
six surface layers (one body shows six, VCH-146), a hook without `hook_outputs`. A failing reload keeps the previous
catalog: the planet does not change until the file is fixed.

## biome.unknown

**A biome, planet type or feature kind that no file or build defines was named.**

A planet type lists a biome id that no file defines, a feature names a kind this build lacks (kinds are versioned,
`space:canyons@1`), `extends` names a missing id, `Universe.planet_type` or the planet lab's `planet_type` names no
type, or no planet type's `when` holds for a body. The message suggests the closest id; the `planet_biomes` MCP tool
lists the catalog.

## universe.settings_invalid

**A universe's creator settings are out of range or were changed after it was realized.**

The realization layer (`space/`, [first slice](../specs/first-slice/spec.md)) checks the `Universe` component: the
seed is a decimal 64-bit integer in a string, `scale` (s_p) is in [0.01, 1], `orbit_scale` is 0 (s_o = s_p) or in
[s_p, 1] ([ADR 0068](../adr/0068-amendments-from-sp-05.md)), the exponents are in [0, 1] and the gravity and day
multipliers are above 0. Setting `Universe` again with other values after the system was realized keeps the first
system: scale and seed are genesis ([ADR 0055](../adr/0055-universe-identity-and-versioning.md)). Fix the value
named in the message, or start a new run for a new universe.

## universe.system_invalid

**A universe names a system address or body that does not exist.**

`Universe.system` must be a system address, `S:` and 16 hex digits with a zero body field
([ADR 0050](../adr/0050-universe-addresses-and-seeds.md)), and `Universe.home`, when set, the name of one of its
planets or moons (`b1`, `b2`, ...). The `generate_system` MCP tool lists a system's bodies.

## voxel.density_invalid

**A terrain density source cannot be built: a missing program output or a setting out of range.**

`ProgramDensity::make` ([voxel spec](../specs/voxel-terrain/spec.md), [guide](../guides/voxel-terrain.md)) refused its
field program or settings. The message names the output or setting. `density_output` and `material_output` must name
outputs of the compiled program (the hint lists them); a sphere needs a positive `radius_m`; `classify_depth` is 0 to
7.

## voxel.brush_invalid

**A brush op cannot be applied: an unknown kind or version, a radius out of range, a sequence number out of order.**

`TerrainBody::apply` or `EditStore::apply` refused a brush op ([ADR 0054](../adr/0054-terrain-edits-and-water.md)).
Radii are 1 mm to `max_brush_radius_mm` (16 m): split a larger edit into several ops. Ops apply in sequence order per
body: a `seq` must be larger than the last one applied (0 lets the store number it). Nothing was changed.

## voxel.base_mismatch

**An edited chunk's regenerated base samples differ from the base its override record was made on.**

`EditStore::restore` regenerated a chunk's samples and their hash is not the record's `base_hash`
([ADR 0054](../adr/0054-terrain-edits-and-water.md)): the generator changed (a stage or graph version that is not
pinned) or a determinism rule was broken. The record was restored anyway, because override samples are absolute;
the seam between edited and regenerated samples may show. Pin the generator version the body was edited with.

## rhi.backend_unavailable

**The requested RHI backend is not available on this platform.**

The backend does not exist on this OS (Metal is macOS only, DX12 Windows only), no GPU meets the feature floor
([ADR 0003](../adr/0003-platforms-and-hardware-target.md)), or a feature needs a capability the device lacks: photo
mode needs hardware ray tracing (`VEACH_DISABLE_RAY_TRACING=1` turns it off on purpose). `null` works everywhere.
Golden tests treat this error as a skip, unless `VEACH_REQUIRE_GPU=1`.

## rhi.not_implemented

**The requested RHI feature is not available on this backend.**

For example, a shader library without code for this backend (no DXIL or metallib for an entry point), or a format
the backend can't use for a texture. The message names what is missing and the hint says how to provide it.

## rhi.invalid_surface

**The native window handle given to the RHI is invalid.**

Surfaces need a window from the SDL platform backend. Headless runs have no native window, so the engine does not create a surface for them.

## rhi.invalid_descriptor

**A shader used a descriptor handle that names no live resource of its kind.**

Debug builds check every `DescriptorHandle` a shader dereferences (ADR 0027): a handle never set (0), past the
end of the heap, of the wrong kind (a buffer handle used as a texture), or kept after its resource was destroyed.
The shader goes on with the kind's null descriptor, and the message names the first bad handle and the frame.
Set every handle a shader can read, including in records it may only read behind a flag, and use
`device.null_descriptor(kind)` for "no resource". DX12 checks in the shader; on Metal, Metal's shader validation
(on in debug builds) reports the same mistakes as `rhi.gpu_error`.

## rhi.invalid_texture

**A texture description cannot be created on every backend.**

Block-compressed textures (BC7) need a width and height that are multiples of 4: D3D12 cannot copy into an
unaligned top level. The texture cooker resizes images to meet this, so the error means a texture made in code.
Round its size up to a multiple of 4.

The other cases ([ADR 0090](../adr/0090-rhi-texture-kinds-updates-and-raster-state.md)): a size, layer count or
depth that does not fit the `TextureType` (a cube is square with 6 layers, a cube array 6 per cube, only `d3` has
depth, only arrays and cubes have layers), more mips than the full chain, a 3D texture in BC7 or depth, a BC7
render target, or a storage texture in BC7, sRGB or depth. A view (`descriptor(texture, view, range)`) or a copy
region (`resolve_region`, `render::upload_texture`) that does not lie inside the texture, or a BC7 region that
cuts a 4x4 block, is reported with the same code and the numbers it was given.

## rhi.invalid_pipeline

**A pipeline description is inconsistent.**

A graphics pipeline that tests or writes depth needs `depth_format` (the render pass's depth attachment format,
`depth32_float`), and `depth_format` must be a depth format; so does a depth bias. Blending (`blend[i]` other
than `opaque`) needs a color target there that is not an integer format. Every backend checks this before creating
the pipeline, so a pipeline that works on one works on all.

## rhi.invalid_sampler

**A sampler description is out of range or inconsistent.**

`max_anisotropy` is 1 (off) to 16, and anisotropic filtering needs `Filter::linear`. Terrain and material samplers
use `rhi::terrain_anisotropy` (8). Every backend checks this before creating the sampler.

## rhi.gpu_error

**The GPU reported an error while executing commands.**

Logged when a submission completes with an error, for example a page fault, a timeout or a validation failure in
an encoder. The message names the submission. Run a debug build, where Metal API validation is on, to get the
API call that caused it. The run exits with code 1.

## replay.invalid

**A recording cannot be replayed with this run.**

The file is missing, malformed or from another recording format, or the run asks for something the recording
contradicts: a different `--script` or `--seed` (a replay takes both from the recording; leave them out). Record
again with `--record` (docs/specs/record-replay/spec.md).

## replay.diverged

**A replay's simulation state differs from the recording's.**

Every frame of a recording carries a hash of the simulation state (every entity's Scriptable components); the
replay stops at the first frame whose state differs and names the component. Something in simulation is not a
function of the seed, the script and the recorded input: wall-clock time, an unseeded random number, iteration
order of an unordered container, or world edits made over MCP while recording (not recorded yet).

## render.screenshot_failed

**A screenshot could not be captured or written.**

`--screenshot` needs a GPU backend (`--rhi metal`; the null backend draws nothing) and `--frames N`, because it
captures the last frame. The message says which of these was missing, or why the PNG could not be written.

## render.graph_invalid

**A render graph pass declared an impossible resource access.**

For example, a pass reads a transient texture that no earlier pass writes. The message names the pass and the
resource. `RenderGraph::describe()` (logged at debug level) shows the compiled order and barriers.

## render.history_lost

**Path-traced pixels read back something other than the accumulation they last wrote.**

Photo mode's path tracer keeps a running mean per pixel and stores the sample count next to it. Every frame checks
that each pixel reads back the count it wrote, and that the mean is finite and not negative. A mismatch means
the accumulation memory was lost or overwritten between frames (a synchronization, residency or aliasing bug),
which shows as dark blocks that fade slowly. The message gives the number of pixels and the frame. Rerun with
`MTL_SHADER_VALIDATION=1` (Metal) or the D3D12 debug layer, or take a GPU capture of that frame.

## render.nonfinite_samples

**The path tracer produced NaN or infinite samples.**

Photo mode leaves them out of the image, so one bad sample cannot blacken a pixel for good, but they are counted and
logged with the frame: a NaN means a bug in a material, a light or the path tracer (a division by a zero pdf,
the normal of a degenerate triangle, a NaN light intensity). The run exits with code 1.

## render.nonfinite_pixels

**The real-time renderer wrote NaN or infinite radiance.**

With auto-exposure on (spike SP-14, [findings](../research/spikes/sp-14-exposure-depth.md)), the exposure pass checks
every pixel of the pre-exposed HDR target and logs the count with the frame. Infinity means a radiance above the fp16
maximum (65,504) reached the target unclamped, such as the sun's disk at a dark exposure; NaN means a bug in a material,
a light or the sky (a division by zero, a degenerate normal). The run exits with code 1. Reproduce headless with the
same frame count and look at the frame named.

## render.readback_dropped

**A GPU readback was dropped because its frame was never submitted.**

`ReadbackQueue::read()` records a copy into the frame's render graph ([spec](../specs/gpu-driven-rhi/spec.md)). If
that graph is not submitted, usually because it failed to compile (the error logged just before says why), the copy
never runs and the callback gets this error instead of bytes. Fix the graph error; the next frame's readbacks work.

## render.mesh_invalid

**A runtime mesh submitted to the MeshStore is malformed.**

`MeshStore::add()`, `update()` and `build_runtime_mesh()` check what a module submits
([runtime meshes](../specs/runtime-meshes/spec.md)): vertices and whole triangles, every index inside the vertex
array, finite positions, one slot per triangle (or none) and at most 256 material slots. The message names the first
problem and its values. Nothing is stored; an update keeps drawing the previous data.

## render.mesh_unknown

**A MeshStore call named a mesh or material it does not hold.**

`update()`, `remove()`, `update_material()` and `remove_material()` take the id that `add()` or `add_material()`
returned. The id was never made by this store, or was already removed. Ids are never reused.

## ecs.unknown_component

**A component name does not name a reflected component.**

Used by tools (MCP `get_component`, `set_component`, `query_entities`). Names are the component's short name
(`Window`, `TriangleDemo`) or its full path (`veach::platform::Window`). The hint suggests the closest one;
`tools/list` shows them all in the schema's `enum`.

## ecs.unknown_entity

**An entity id or path does not name a live entity.**

Entities are addressed by numeric id (from `query_entities` or `spawn_entity`) or by path (`primary_window`,
`lab::spinner`). The entity may have been despawned.

## mcp.unknown_tool

**An MCP client called a tool that does not exist.**

The hint suggests the closest tool name; `tools/list` returns every tool with its schema.

## mcp.invalid_arguments

**An MCP tool call has missing or ill-typed arguments.**

The message names the argument. Each tool's `inputSchema` (from `tools/list`) describes the expected arguments.

## mcp.duplicate_tool

**A module registered an MCP tool name that is already taken.**

`McpTools::add` refuses a name that a built-in tool (`eval`, `step_frames`...) or another module already uses. Rename
the tool, prefixed with the module's area (`physics_raycast`), or register it from one module only.

## mcp.invalid_tool

**A module registered an MCP tool with a bad name, schema or handler.**

Names are 1-64 characters of `A-Z a-z 0-9 _ - .` (Veach uses snake_case), the input schema is a JSON Schema with
`"type": "object"`, and the handler is set. Guide: [extending](../guides/extending.md#k-an-mcp-tool).

## nature.unknown_generator

**A procedural model names a generator no one registered.**

`ProceduralModel.generator` (or a preset's) must be a registered id, `<namespace>:<name>@<version>`: the engine's are
`veach:plant@1`, `veach:rock@1` and `veach:grass@1`; a game registers more in `NatureModels::generators()`. The message
suggests the closest id. Guide: [procedural nature](../guides/procedural-nature.md).

## nature.invalid_params

**A procedural model's parameters are malformed or out of range.**

The message names the parameter by its path (`leaves.size_m`), what it was and the range; unknown keys get a
did-you-mean. `ProceduralModel.params` is a JSON object merged over the preset's. Every parameter and its range:
[procedural nature](../guides/procedural-nature.md).

## parts.unknown_generator

**A part names a part generator no one registered.**

A part's `generator` (in an `Assembly`'s root or parts, or a ship record's hull and slots) must be a registered id,
`<namespace>:<name>@<version>`; the toolbox's ship parts are `space:hull.dart@1`, `space:wing.swept@1` and the others
in the [ships guide](../guides/ships.md); a game registers more in `Assemblies::generators()`. The message suggests the
closest id.

## parts.invalid_params

**A part's parameters or a paint are malformed or out of range.**

The message names the parameter, what it was and the range; unknown keys get a did-you-mean. Every generator lists
its parameters with `describe` (the `parts_list` MCP tool). Paint keys: `base`, `secondary`, `accent`, `emissive`,
`glass` (linear colors), `emissive_nits`, `metallic`, `roughness`, `wear`, `dirt`, `panel_m` (0.1 to 8 m), `pattern`,
`decals`, `stripes` (0 to 3), `livery` (0 to 15). Guide: [ships](../guides/ships.md#paint-and-the-hull-material).

## parts.invalid_part

**A part generator returned sections the mesher cannot loft.**

A section needs at least two stations. A bug in the generator, not in the record: fix the generator (and bump its
version if it was released).

## parts.unknown_socket

**An assembly fills a socket its parent part does not have.**

Slots are paths through the socket tree: `wing.l` is a socket of the root, `wing.l/tip` a socket of the part in
`wing.l`. The parent must hold a part, and the message suggests the closest socket path. Every slot appears once.

## parts.socket_mismatch

**A part does not fit its socket's kind or size, or breaks the socket pair's symmetry.**

A generator fits socket kinds and size classes (`fits`); a part's `size` parameter is its size class and must equal
the socket's. The hint lists the generators that fit. A socket with a mirrored twin takes the same part on both sides:
write `{"slot": "wing.r", "mirror": "wing.l"}` unless the parent marks the pair `asymmetric_allowed`.

## parts.missing_part

**A required socket is empty, or a mirror names an empty slot.**

A hull marks the sockets a ship cannot do without (`required`: its cockpit, its main engines). The hint lists the
generators that fit the socket. A mirror entry must name a slot that holds a part, and that slot's socket must be this
socket's twin.

## parts.part_overlap

**Two parts of an assembly overlap.**

Parts that do not hang from one another (siblings, or parts on different branches) may not interpenetrate beyond a few
centimeters; a part and its parent meet at the parent's collar and are not checked. Make one of them smaller (its
length, span or radius), or leave one socket empty.

## ship.invalid_record

**A ship record is malformed or names an unknown type, style or tier.**

A record is `{format, type, style: {family, seed, paint}, hull, slots, requires}` (ADR 0134); `type` is one of the
ship types (`space:fighter`, `space:shuttle`, `space:hauler`, `space:explorer`), `style.family` a style family
(`space:style.industrial@1`, `space:style.sleek@1`), every part's `tier` one of `C`, `B`, `A`, `S` or `U` (unique,
which also names its `unique` part), and `set` a known set. The message names the field and the hint the choices.
Guide: [ships](../guides/ships.md).

## scatter.unknown_body

**A scatter call names a body that has no scatter.**

`ScatterBodies::remove_instance` (a harvest) was given a frame entity no `ScatterSource` was added for. The space
toolbox adds one for every terrain body it builds from biomes; a game adds its own with `ScatterBodies::add`. Guide:
[scatter](../guides/scatter.md).
