# Clouds and the aurora

Volumetric clouds and the aurora ([spec](../specs/clouds/spec.md), [ADR 0121](../adr/0121-volumetric-clouds-and-aurora.md)).

## Turning them on

On a planet of the space toolbox the clouds are the canonical weather's ([weather](weather.md)): nothing to add. In
any other scene, put a `Clouds` component on any entity: the Sky's flat world gets a layer of clouds under the same
weather everywhere.

```lua
veach.spawn("clouds"):set(c.Clouds, { coverage = 0.45 })              -- scattered cumulus
veach.spawn("clouds"):set(c.Clouds, { coverage = 1, kind = 0.45, precipitation = 0.75,
                                      base = 500, thickness = 4500 }) -- a dark deck before rain
```

Every weather field of `Clouds` below 0 means "the weather's": `coverage` (0 clear to 1 overcast), `coverage_bias`
(added to the weather's), `kind` (0 stratus, 0.5 cumulus, 1 cumulonimbus), `precipitation` (0 to 1: darker, lower,
sagging bases), `base` and `thickness` (m). The look: `density`, `shape_scale`, `cirrus` (0 to 1), `wind_speed` and
`wind_heading` (degrees from north toward east, where it blows to), `shadows` and `shadow_strength`, `evolution` (how
fast shapes form and boil), `quality` (march steps). `enabled = false` removes them, on a planet too.

`Aurora` sets the aurora: `intensity` (a bright display is 1), `activity` (0 quiet to 1 a storm: brighter, ovals
reaching lower latitudes), `oval_latitude` (degrees), `speed`, `green` and `red`. On a planet the toolbox fills
intensity and activity from the star and the body; the component's values win where they are 0 or more.

## What drives them

- **The weather.** The toolbox samples the canonical weather (ADR 0112) into a whole-body map and a finer one around
  the camera: cover, kind, rain, storm and heights. Clear weather draws no cloud; rain falls from the darker, thicker
  columns, which particles and gameplay read from the same weather.
- **The wind** at the clouds' height over the camera carries the shapes, tick by tick (a recording replays it).
- **Scale.** Heights and widths follow s_a, so a s = 0.01 planet's cumulus are as round as Earth's.

## How it is drawn

The march runs at a quarter of the pixels with its own temporal history and is composited after temporal AA and the
space backdrop, so clouds hide the stars and the aurora and auto-exposure meters them. A two-level shadow map on the
ground under the camera shadows the sun and moons on everything the real-time renderer shades and dims the sky's
light under the clouds (`cloud_light` in `veach/atmosphere.slang`). From far away (above 40 to 80 times the cloud
tops) the layer is a 2D slab with the formations' outlines while a pixel resolves them.

## Debugging

- `VEACH_CLOUDS_DEBUG=weather` draws the weather the clouds read (red cover, green kind, blue rain) instead of them.
- `render_graph_plan` and `gpu_timings` over MCP show the `clouds:` passes.
- Screenshots: `apps/lab/scripts/clouds_realtime.luau` (the golden), the planet lab with `PlanetCamera` anywhere.
