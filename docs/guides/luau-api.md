# The `@veach` Luau API (v0)

Scripts are Luau, always `--!strict` ([ADR 0007](../adr/0007-scripting-luau.md)). They see only this curated
module — never raw Flecs. Spec: [scripting-luau-api-v0](../specs/scripting-luau-api-v0/spec.md).
Implementation: `engine/script/src/script_runtime.cpp`. Types: `types/veach.d.luau` (generated).

```lua
--!strict
local veach = require("@veach")

local Greeting = veach.component("Greeting", { text = "" })

veach.system("Greet", "Simulation", veach.query(Greeting), function(_entity, greeting)
	veach.log.info(`{greeting.text} — frame {veach.time.frame()}`)
end)

local greeter = veach.spawn("greeter")
greeter:set(Greeting, { text = "Hello from Luau" })
```

`build/debug/apps/lab/veach-lab --script scripts/hello.luau --frames 3 --headless` runs this
(`apps/lab/scripts/hello.luau`).

## Reference

### `require("@veach")`

The only module in v0. Any other name fails with `script.unknown_module`.

### `veach.component(name, defaults) -> Component<T>`

Defines a script component. The **defaults table defines the fields and their types**:

| Default value | Field type | Stored as |
|---|---|---|
| `true` / `false` | `boolean` | `bool` |
| a number | `number` | `f64` |
| a string | `string` | `std::string` |
| `vector.create(x, y, z)` | `vector` | `veach::math::vec3` |

When a default value can't express the type you need, use an **explicit type** instead of a plain default:

```lua
local Health = veach.component("Health", {
	hp = veach.f32(100),                  -- number, stored as f32 (default 100)
	level = veach.i32(1),                 -- number, stored as i32
	armor = veach.u32(),                  -- number, stored as u32 (default 0)
	precise = veach.f64(0.5),             -- number, stored as f64 (what a plain number gives)
	offset = veach.vec3(),                -- vector (default 0, 0, 0)
	target = veach.entity(),              -- Entity?, starts as nil
	nickname = veach.optional(""),        -- string?, starts absent
	shield = veach.optional(veach.f32()), -- number?, stored as an optional f32
	alive = true,                         -- inferred: boolean
})
```

| Explicit type | Luau type | Stored as |
|---|---|---|
| `veach.f32(default?)`, `veach.f64(default?)` | `number` | `f32`, `f64` |
| `veach.i32(default?)`, `veach.u32(default?)` | `number` | `i32`, `u32` |
| `veach.vec3(default?)` | `vector` | `veach::math::vec3` |
| `veach.entity()` | `Entity?` | an entity reference; reads as `nil` when unset or once the entity is despawned |
| `veach.optional(inner)` | `T?` for the inner type | a reflected `{ present, value }` struct; `nil` means absent |

Each explicit type checks as the value it stores, so strict-mode inference is the same as with plain defaults:
`Health` is a `Component<{ hp: number, ..., target: Entity?, nickname: string? }>`. In JSON data files, entity
fields are entity paths (`"level::player"`) or `null`, and optional fields are a value or `null`.

Nested tables are not supported yet (`script.unsupported_field`). The component is a
real reflected Flecs component (fields sorted by name), visible to tools like any C++ one.
Defining the same name again with identical fields returns the existing component; different
fields, or a name already used by a C++ component or entity, fail with `script.component_conflict`.

A `Component<T>` is a read-only table `{ name: string, defaults: T }`.

### `veach.query(A [, B, C, D]) -> Query<A, ...>`

One to four components. Only used as the third argument of `veach.system`.

### `veach.system(name, phase, query, fn)`

Registers a system. `fn(entity, a, b, ...)` is called once per entity matching the query,
every time `phase` runs. `phase` is one of `"Startup"`, `"Input"`, `"Simulation"`,
`"PostSimulation"`, `"TransformPropagation"`, `"PreExtract"`, `"Extract"`, `"Render"`,
`"Shutdown"` (see [ecs-and-phases](../specs/ecs-and-phases/spec.md)); a typo fails with
`ecs.unknown_phase` and a suggestion. Simulation phases run once per fixed 1/60 s step.

System names are global: a duplicate fails with `script.duplicate_system`.

The component values passed to `fn` are **copies**. To change a component, write it back with `entity:set`.

### `veach.spawn(name?) -> Entity` / `veach.spawn({ name = ..., parent = e }) -> Entity`

Spawns an entity. Its id is valid immediately (so you can call `:set` on it); its name, parent and
components appear when the current invocation succeeds. With a `parent`, the entity is its child (its
`Transform` is relative to the parent, and its name is scoped to it: `rig::eye`). See
[transforms](../specs/transforms/spec.md).

### `Entity` methods

| Method | Effect |
|---|---|
| `e:id() -> number` | The entity id. |
| `e:get(C) -> T?` | The component value, or `nil`. Reads the world **now**. |
| `e:set(C, value)` | Records a write. Fields missing from `value` take the component's defaults. Unknown fields or wrong types fail with `script.invalid_value` and a suggestion. |
| `e:has(C) -> boolean` | Whether the entity has the component now. |
| `e:remove(C)` | Records a removal. |
| `e:despawn()` | Records a deletion. |
| `e:parent() -> Entity?` | The parent, or `nil` at the root. Reads the world now. |
| `e:children() -> { Entity }` | The children, in id order. Reads the world now. |

Entities compare with `==`, print as `Entity(<id> '<name>')` and `typeof(e) == "Entity"`.

### `veach.input`

Actions, never keys. Bind them in `veach.project.json`: key actions under `"input"` (one or two keys, mouse
buttons or gamepad buttons each; names are `veach::Key` constants, and the schema lists them), analog actions
under `"axes"` (a `source` among `mouse_x`, `mouse_y`, `mouse_wheel_x`, `mouse_wheel_y`, `gamepad_left_x`,
`gamepad_left_y`, `gamepad_right_x`, `gamepad_right_y`, `gamepad_left_trigger`, `gamepad_right_trigger`, and/or
two keys as a digital fallback):

```json
"input": { "jump": ["space", "gamepad_south"], "fire": ["mouse_left"], "mouse_look": ["mouse_right"] },
"axes": {
  "move_x": { "source": "gamepad_left_x", "negative": "a", "positive": "d", "dead_zone": 0.15 },
  "look_x": { "source": "mouse_x", "sensitivity": 0.0025 },
  "look_y": { "source": "mouse_y", "sensitivity": 0.0025, "invert": false },
  "throttle": { "source": "gamepad_right_trigger", "positive": "w" }
}
```

| Function | Result |
|---|---|
| `down(action) -> boolean` | Held this frame. |
| `pressed(action) -> boolean` / `released(action)` | Went down / up this frame (true for the whole frame: read them in `"Input"` to act once). |
| `axis(action) -> number` | An analog action: `sensitivity` × the dead-zoned source, plus 1 while `positive` is held and −1 while `negative` is, negated if `invert`. On a 1/65536 grid. |
| `axis(negative, positive) -> number` | −1, 0 or 1 from two held key actions. |
| `gamepads() -> number` | How many gamepads are connected. |

Sticks read −1..1 and triggers 0..1, and hold their position; +Y is up (stick pushed away, mouse moved up).
Mouse motion (window points) and the wheel (notches) are **relative**: an axis on them holds the motion since
the last fixed step, so read them in `"Simulation"` (the frame's first step sees all of it, later steps 0) or
in `"Input"` (once per frame). For mouse look, set `sensitivity` to radians per point and add the value to the
camera's yaw and pitch; do not multiply by `veach.time.delta()`.

To capture the cursor for mouse look, put `RelativeMouse` on the window and take it off to free it:

```lua
veach.system("MouseLook", "Input", veach.query(c.Window), function(e, _w)
	if veach.input.pressed("mouse_look") then
		e:set(c.RelativeMouse, { enabled = true })
	elseif veach.input.released("mouse_look") then
		e:remove(c.RelativeMouse)
	end
end)
```

An unknown action raises `input.unknown_action` with a suggestion. The lab's `scripts/dev/fly_camera.luau` is a
complete example (keys, mouse look and a gamepad). Agents press keys, move axes and connect gamepads with the
MCP tool `send_input`. Spec: [input](../specs/input/spec.md).

### `veach.quat`

Quaternions are `{ x, y, z, w }` tables (the `rotation` field of `Transform`). These helpers use glm, so they
match C++ exactly. Conventions: right-handed, +Y up, −Z forward, radians.

| Function | Result |
|---|---|
| `identity()` | No rotation. |
| `from_axis_angle(axis: vector, angle)` | `angle` radians about `axis` (counter-clockwise looking down the axis). |
| `from_euler(yaw, pitch, roll?)` | Yaw about +Y, then pitch about the turned +X (positive looks up), then roll. |
| `mul(a, b)` | `a * b`: rotates by `b` first, then by `a`. |
| `rotate(q, v: vector) -> vector` | `v` rotated by `q`. `rotate(q, vector.create(0, 0, -1))` is where `q` looks. |
| `inverse(q)`, `normalize(q)` | |
| `look_rotation(forward: vector, up: vector?)` | The rotation that turns −Z to `forward`, keeping +Y close to `up`. |

### Positions and reference frames: `veach.position`, `veach.frames`

Positions are doubles relative to a reference frame ([ADR 0045](../adr/0045-large-world-positions-and-reference-frames.md),
[ADR 0046](../adr/0046-64-bit-values-across-luau-json-mcp.md), [frames](../specs/frames/spec.md)). In Luau they are a
`Position` userdata, which is what `Transform.translation` (and every other double vector field) holds; `vector` stays
float32 for offsets, directions, velocities and shapes.

| Expression | Result |
|---|---|
| `veach.position(x, y, z)`, `veach.position(v: vector)` | A `Position` (three doubles; a vector converts exactly) |
| `p.x`, `p.y`, `p.z` | Numbers, exact (Luau numbers are doubles). A `Position` is immutable. |
| `p + v`, `p - v` (`v: vector`) | A `Position`: moved by an offset |
| `p - q` | A `vector`: the difference computed in double, then float32, so it stays precise however far both are from the origin |
| `p == q`, `tostring(p)` | Exact comparison; `Position(149597870700.125, 2, 3)` with round-trip digits |

`p + q` and scaling a `Position` are errors (in the type checker, and at run time with a hint). Writing a `vector`
where a `Position` belongs fails with `script.invalid_value`: use `veach.position(...)`. A `Position` default declares a
double field in a script component: `veach.component("Waypoint", { at = veach.position(0, 0, 0) })`.

A frame is an entity with `ReferenceFrame` (`kind` `"inertial" | "rotating"`, `up` `"axis_y" | "radial"`, `position`,
`orientation`, `linear_velocity`, `angular_velocity`, relative to its parent frame). Children of a frame live in it.
`FrameSpin` (`tilt`, `rate`, `phase`) spins a frame from exact tick time. `nil` is the root world.

| Function | Result |
|---|---|
| `veach.frames.of(e) -> Entity?` | The frame `e` lives in (its nearest frame ancestor; for a frame, its parent frame) |
| `veach.frames.convert(p, from?, to?) -> Position` | `p` given in frame `from`, expressed in frame `to`, composed in double through their common ancestor |
| `veach.frames.offset(a, b) -> vector` | Where `b` is relative to `a`, in the frame `a` lives in |
| `veach.frames.up(frame?, p) -> vector` | "Up" at `p`: +Y in the root and `axis_y` frames, away from the origin in `radial` (body) frames |

```lua
local ship = veach.spawn("ship")
ship:set(veach.components.ReferenceFrame, { kind = "inertial", up = "axis_y",
	position = veach.position(1.496e11, 0, 0), orientation = veach.quat.identity(),
	linear_velocity = veach.position(0, 0, 29780), angular_velocity = veach.position(0, 0, 0) })
local pilot = veach.spawn({ name = "pilot", parent = ship } :: veach.SpawnOptions)
pilot:set(veach.components.Transform, { translation = veach.position(0, 1.8, 0),
	rotation = veach.quat.identity(), scale = vector.one })
```

`ReferenceFrame`'s velocities are double vectors too, so they are `Position` values in Luau (read them with `.x`,
`.y`, `.z`). Moving an entity between frames without a jump (the handoff) is C++ for now: `veach::handoff`.

### `veach.log.debug / info / warn / error(message: string)`

Logs under category `script`. Anything logged at `error` makes the process exit with code 1.

### `veach.call(name: string, arguments: { [string]: any }?) -> any`

Calls a read-only query a module registered (`veach/script/script_functions.hpp`): the same functions agents call as
MCP tools, with the same arguments and results. Arguments are a table (strings for 64-bit values such as ticks, ADR
0046); the result comes back as a table. An unknown name is `script.unknown_function` with a did-you-mean.

In apps with a universe (`UniverseModule`), the space toolbox's weather ([guide](weather.md)):

```luau
local w = veach.call("weather_at", { latitude = 12.5, longitude = -40, height = 10 })
veach.log.info(`{w.condition}: wind {w.wind.speed} m/s from {w.wind.from_deg}, {w.precipitation_mm_h} mm/h`)
local f = veach.call("forecast", { latitude = 12.5, longitude = -40, count = 8, step_hours = 3 })
local systems = veach.call("weather_systems", {})
```

In every app, the particle emitters ([guide](particles.md)): `veach.call("particles", { entity = "dust" })`.

### `veach.time`

| Function | Returns |
|---|---|
| `veach.time.frame()` | Current frame number, starting at 1. |
| `veach.time.delta()` | Seconds covered by the current phase: exactly 1/60 in simulation phases; the frame's delta in per-frame phases (1/60 in headless runs). |
| `veach.time.elapsed()` | Simulated seconds since start (fixed steps × 1/60). |

There is no wall-clock time in the API, on purpose (determinism).

### `veach.components.<Name>`

C++ components tagged `veach::Scriptable` (all fields Luau-representable). The engine exposes:

- `Window` (`title`, `width`, `height`, `mode: "windowed" | "fullscreen"`, `vsync`)
- `RelativeMouse` (`enabled`), on a window: captures the cursor and reports mouse motion as deltas (mouse look)
- `Transform` (`translation: Position`, `rotation: { x, y, z, w }` quaternion, `scale: vector`), relative to the
  parent; see [Positions and reference frames](#positions-and-reference-frames-veachposition-veachframes)
- `ReferenceFrame` and `FrameSpin`: reference frames (above)
- `Camera` (`fov_y` radians, `near_plane` meters, `active`, `ev100` exposure, or 0 to derive it from `aperture`
  f-number, `shutter` seconds and `iso`); see [render-views](../specs/render-views/spec.md) and
  [ADR 0037](../adr/0037-exposure-and-agx.md)
- `SceneInstance` (`path` of a glTF asset): spawns the scene as children
- `DirectionalLight` (`color`, `illuminance` lux, `angle` apparent diameter in radians), `PointLight` (`color`,
  `intensity` cd, `radius` m), `SpotLight` (`color`, `intensity`, `inner_angle`, `outer_angle`, `radius`). Photo mode
  honors `angle` and `radius` (soft shadows); in real time the two brightest directional lights cast shadow maps
  (`SunShadows`) and every other light is punctual and unshadowed. See
  [ADR 0036](../adr/0036-lights-in-photometric-units.md).
- `SunShadows` (`suns`, `distance` m, `cascades`, `resolution`): on a camera, its real-time sun shadows: how many
  of the brightest directional lights cast (0 to 2; 0 turns them off), where the last cascade ends, how many cascades
  (1 to 4) and how many texels a side; see [sun-shadows](../specs/sun-shadows/spec.md).
- `PhotoMode` (`samples_per_frame`, `max_bounces`): on a camera, renders its view with the reference path tracer,
  accumulating while nothing changes; see [photo-mode](../specs/photo-mode/spec.md). It needs hardware ray tracing.
- `SkyVisibility` (`visibility` 0..1, `reach` m): on a camera, how open its surroundings are to the sky. Air and
  surfaces nearer than `reach` get the sky's light times `visibility` (no aerial-perspective haze in a cave or a
  cabin, less ambient light), rising to all of it at twice the reach. Without it the camera is in the open; set it
  to `{ visibility = 0, reach = 10 }` inside an interior. See [planet-atmosphere](../specs/planet-atmosphere/spec.md).
- `AmbientOcclusion` (`enabled`, `radius` m, `intensity`, `sky_distance` m): on a camera, the real-time renderer's
  screen-space ambient occlusion, which darkens the sky's ambient light in creases, under overhangs and against walls
  (never direct light), and the large-scale sky occlusion, which takes out the sky the scene hides (a street's
  buildings, a cave's ceiling) out to `sky_distance` from the camera. On without it (1.5 m, intensity 1, 200 m);
  `intensity` 0 turns the first off, `sky_distance` 0 the second, `enabled = false` both. See
  [ambient-light](../specs/ambient-light/spec.md) and [sky-occlusion](../specs/sky-occlusion/spec.md).
- `Bloom` (`intensity`, `radius`, `falloff`, `source_max_stops`): on a camera, the real-time renderer's bloom, the
  glare that makes a cave's opening, the sun's disk and glints read as light. `intensity` is the share of each pixel's
  light spread around it (0.04; 0 turns it off), `radius` the widest blur as a fraction of the image height (0.12),
  the same at every resolution; each octave of distance carries 2^-`falloff` of the glow of the one inside it (1, a
  tight glare; 0, equal energy per octave, a wide halo), and a pixel more than `source_max_stops` over white glows as
  one that bright (8; 0: no limit). On without it; photo mode never blooms. See [bloom](../specs/bloom/spec.md).
- `DarkAdaptation` (`mode`, `knee_ev100`, `strength`, `max_stops`, `mesopic`, `highlight_percent`,
  `highlight_max_pull`): on a camera, how dark a dark scene looks under auto-exposure. `mode` `"limited"` (default) is
  an eye's: below an adapted EV100 of `knee_ev100` (8) the image stays `strength` (0.4) of each stop darker, at most
  `max_stops` (4.5), so a moonlit night reads as night and a cave stays dark but readable; a small bright area in view
  (`highlight_percent`, 0.9995 of the metered pixels below it) may darken the exposure by up to `highlight_max_pull`
  stops (2), so earthshine stays faint beside its crescent; under 5 nits pixels take the rods' blue-grey look
  (`mesopic`, 0..1). `"full"` adapts like a long exposure, as before. See
  [dark adaptation](../specs/dark-adaptation/spec.md).
- `Sky` (on any one entity; none means the defaults): `mode` `"physical"` (default), `"constant"` (`color` in nits)
  or `"none"`; the physical sky's `time_of_day` (hours, solar time), `latitude` (degrees), `day_of_year`, `north`
  (radians: north is -Z turned about +Y), `sun_illuminance` (lux at the top of the atmosphere), `ground_albedo`,
  `rayleigh`, `mie` and `ozone` (density multipliers), `mie_g`, `aerial_perspective`, and `drives_sun` (the sky's
  sun replaces the scene's directional lights). See [physical-sky](../specs/physical-sky/spec.md).

  ```lua
  veach.spawn("sky"):set(veach.components.Sky, { time_of_day = 19.5, latitude = 48.9 })
  camera:set(veach.components.Sky, { mode = "none" }) -- a closed room lit by its own lights
  ```
- `SpaceBackdrop` (on any one entity; none means the defaults): the stars, galactic band and nebulae beyond every
  body. `exposure_compensation` (stops above physical in deep space, default 4) and `exposure_follow` (0..1, how
  much a brighter camera exposure dims it, default 0.1; 1 is physical) are the creator's look under a dark sky; a
  lit sky in front takes the boost back by itself (gone by day, whole in space and at night, the brightest stars
  back first at dusk), so nothing needs switching by time of day; `visible = false` hides it; a nonzero `seed`
  makes one for a scene with no module that provides it (the space toolbox derives each system's own). See [space-backdrop](../specs/space-backdrop/spec.md).

  ```lua
  camera:set(veach.components.SpaceBackdrop, { seed = 7, visible = true, exposure_compensation = 4, exposure_follow = 0.1 })
  ```
- `ScreenText` (on any entity, no Transform needed): a block of text over the finished frame, in an 8x8 bitmap font
  with a dark panel behind it and a drop shadow under every glyph. `text` (lines split by `"\n"`; printable ASCII and
  `°`, anything else draws a box), `anchor` (`"top_left"` default, `"top"`, `"top_right"`, `"left"`, `"center"`,
  `"right"`, `"bottom_left"`, `"bottom"`, `"bottom_right"`), `offset` (`{ x, y }` pixels inward from that corner or
  edge, default 16, 16), `scale` (pixels per font pixel; 0, the default, picks 1 at 720p, 2 at 1080p...), `color`
  (display-referred), `opacity`, `background` (the panel's opacity, 0.55; 0: none) and `visible`. Blocks draw in
  entity-id order. See [text overlay](../specs/text-overlay/spec.md).

  ```lua
  veach.spawn("hud"):set(veach.components.ScreenText, { text = "ALT 1.2 km\n-12 °C", anchor = "top_right" })
  ```

```lua
local camera = veach.spawn("camera")
camera:set(veach.components.Transform, {
	translation = veach.position(1.5, -0.05, 2.6),
	rotation = { x = 0, y = 0.258819, z = 0, w = 0.965926 }, -- 30° about +Y
	scale = vector.create(1, 1, 1),
})
camera:set(veach.components.Camera, { fov_y = math.rad(50), near_plane = 0.1, active = true })
```

Changing a window:

```lua
local Window = veach.components.Window
veach.system("Retitle", "Input", veach.query(Window), function(e, w)
	if veach.time.frame() == 1 then
		e:set(Window, { title = "Hello", width = w.width, height = w.height, mode = w.mode, vsync = w.vsync })
	end
end)
```

Changing `Window` changes the real OS window ([platform-and-windows](../specs/platform-and-windows/spec.md)).
Enums are their constant names as strings.

## Hot reload

A windowed run reloads changed scripts every 250 ms (`"hot_reload": false` in `veach.project.json` turns it
off); a headless run reloads when asked (MCP `reload`). A reloaded script runs again **as if fresh**: its
systems are replaced by name, and the entities its top level spawned are despawned and spawned again, so state
kept on them resets. Entities your systems spawned later are kept. If the new version fails (syntax or
runtime error), nothing changes and the old version keeps running. Changing a `veach.component`'s fields needs
a restart. Spec: [hot-reload](../specs/hot-reload/spec.md).

## Semantics

- **Transactions.** Every *invocation* — running a script's top level, or one run of one
  system — records its writes (`spawn`, `set`, `remove`, `despawn`) into a command buffer.
  It is applied if the invocation returns normally and **discarded** if it raises.
  - A failing top level applies nothing: no writes, and none of its systems are registered.
    (Components it defined stay defined.)
  - A failing system run discards only that run's writes (for every entity of the batch); the
    system runs again next time. Errors are logged with code `script.runtime_error`.
- **Reads vs writes.** `get` and `has` see the world as it was when the invocation started;
  your own writes become visible after it returns.
- **Batching.** C++ calls into Luau once per system run with the whole query result; the
  per-entity loop runs inside Luau. There is no per-entity query API — put what you read in
  the query.
- **Load time only.** `veach.component` and `veach.system` only work while a script's top
  level runs (`script.load_time_only` otherwise).
- **Sandbox.** Each script runs in its own sandboxed environment; globals and builtin libraries are read-only.
- **Errors** carry a stable code and usually a fix, e.g.
  `unknown component 'Greting' — Did you mean 'Greeting'? [script.unknown_component]`.
  All codes: [../reference/errors.md](../reference/errors.md).
- **Exit code.** An app exits 0 only if nothing was logged at error level during the run,
  so a script error in any frame fails CI.

## Type checking

`types/veach.d.luau` is generated from reflection (`veach types --out types/veach.d.luau`, see
[building.md](building.md#regenerating-generated-files)) and committed. The root `.luaurc` maps
the `@veach` alias to it and sets strict mode:

```json
{ "languageMode": "strict", "aliases": { "veach": "./types/veach.d" } }
```

Run the checker built from the pinned Luau:

```sh
build/debug/_deps/luau-build/luau-analyze apps/lab/scripts/hello.luau
ctest --preset debug -R luau-analyze      # every .luau under apps/
```

The types catch misspelled phases, wrong field types and unknown fields at edit time; the
runtime checks the same things with actionable errors.

Not in v0 (see the backlog): input actions from Luau, parent/child relationships, nested
table fields, `Behavior` components with `on_update`, hot reload.
