# Clouds and the aurora

Volumetric clouds and the aurora ([spec](../specs/clouds/spec.md), [ADR 0121](../adr/0121-volumetric-clouds-and-aurora.md),
[ADR 0123](../adr/0123-clouds-look-round-2.md)).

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

To force the weather the clouds show (and the rain, the readouts and `weather_at` with it), use the toolbox's
`WeatherOverride` ([weather guide](weather.md#forcing-the-weather)): it is blended over the maps per frame, over its
region and its fade.

`Aurora` sets the aurora: `intensity` (a bright display is 1), `activity` (0 quiet to 1 a storm: brighter, ovals
reaching lower latitudes), `oval_latitude` (degrees), `speed`, `green` and `red`. On a planet the toolbox fills
intensity and activity from the star and the body; the component's values win where they are 0 or more.

## What drives them

- **The weather.** The toolbox samples the canonical weather (ADR 0112) into a whole-body map and a finer one around
  the camera: cover, kind, rain, storm and heights, every 10 and 2 minutes of game clock (or when the camera nears
  the near map's edge), rebuilt on background jobs and installed six frames later (ADR 0126; time warp makes them due
  every few frames). The clouds' shadow map is drawn every other frame (`VEACH_CLOUDS_SHADOW_EVERY_FRAME=1`: every
  frame). Clear weather draws no cloud; rain falls from the darker, thicker
  columns. The weather's moving systems wind what the clouds show into spirals (a low's shield into a comma, a
  tropical cyclone's bands into arms): `space::cloud_weather_place`. Rain and snow particles read the same place
  through `space::weather_under_clouds`, so they fall only under clouds drawn raining and never above their tops;
  gameplay reads the weather where it is. Where it rains a deck closes under the clouds (overcast from 3 mm/h:
  `space::cloud_drawn_cover`, `rain_deck` in the shader) while the towers above keep their gaps, and the map around the camera crowds its texels toward the
  camera (370 m there on the ground at s = 0.1) so a storm a few km wide is drawn where it rains.
- **The wind** at the clouds' height over the camera carries the shapes, tick by tick (a recording replays it).
- **Scale.** Heights and widths follow s_a, so a s = 0.01 planet's cumulus are as round as Earth's.

## How it is drawn

The march runs at half the internal resolution per axis (it follows the render scale) with its own temporal history,
and is composited into the scene's radiance before temporal AA ([ADR 0132](../adr/0132-clouds-and-transparents-before-temporal-aa.md)):
after the surfaces that write depth (water), before what blends over them (particles, which fade behind nearer
clouds) and before temporal AA, which resolves leaves and craft against the clouds themselves (no outline, no trail).
Over the sky the composite writes the clouds' own motion, so they do not smear while the camera travels; its history
drops texels something in front hid. The clouds dim the space backdrop's share, so the stars after temporal AA are
hidden behind them, and auto-exposure meters them; the aurora's light is taken out of metering after temporal AA
(`clouds: aurora share`). A two-level shadow map on the
ground under the camera shadows the sun and moons on everything the real-time renderer shades and dims the sky's
light under the clouds (`cloud_light` in `veach/atmosphere.slang`); the aerial-perspective volume reads it too, so the
air under an overcast is grey and dim. From above, the layer along the limb fades into the haze (a soft silhouette,
the air in front marched per pixel), and the march never strides past a thin deck. Far pixels read the formations' mips, so clouds
never alias into speckle. From 6 to 12 times the cloud tops up the layer is 2D: the cover's structure thresholded into
crisp masses, their relief shaded toward the light, their thickness textured. Rain shafts hang under raining columns.
Multiple scattering is a sum of octaves: bases and far sides are lit by the sky, thin edges toward the light glow. The
aurora's light is kept apart from the clouds': neither auto-exposure nor mesopic vision touches it.

## Storms: rain haze, the base, lightning

([ADR 0145](../adr/0145-weather-on-the-ground-and-in-the-storm.md)) Under raining clouds the falling rain hazes the
air: the aerial-perspective volume adds its extinction (0.4 x (mm/h)^0.6 per km: about 2.5 km of visibility in
10 mm/h), lit as the air around it, below the layer's lower part, from the rain the cloud shadow map carries per
column (its fourth channel). `Clouds.rain_haze` scales it (0: none). The rain shafts no longer close the view
straight up at small scales: the haze is the visibility, the shafts are the curtains. A storm's base (the rain deck
under cumulonimbus) has pouches hanging from it and thick and thin patches, so it reads in greys.

Lightning is `veach::Lightning` on an entity at the stroke's ground point (to the ground) or under the flash (in the
cloud): `height_m` up to where it leaves the cloud, `intensity`, `duration`, `age` (the module advances it),
`remove` and `seed`. The renderer draws the channel (`lightning_channel`: midpoint displacement with branches; a core
and a glow, at least a few pixels wide, through cloud and rain a little) with the particles, and the brightest flash
lights the clouds around it from inside and the scene (the SkyFrame's flash block). The toolbox strikes from its
storms (`space::StormLightning { enabled, rate, radius, ground_share }`: each 2 km cell within the radius, each half
second, by a counter hash of the cell and the time, with a chance from the storm the drawn clouds have there) and
puts `space::Thunder { tick, distance_m, delay_s, loudness, cloud_to_ground, heard }` next to each stroke for games:
play the clap when `heard` turns true. Visual tier: the same run strikes the same, nothing in the simulation reads it.

```luau
veach.spawn("storms"):set(c.StormLightning, { rate = 3, ground_share = 0.5 })   -- more strokes, more to the ground
veach.system("Thunder", "Simulation", veach.query(c.Thunder), function(_e, t)           -- a game's thunder
	if t.heard then --[[ play it once, t.loudness loud ]] end
end)
```

## Debugging

- `VEACH_CLOUDS_DEBUG=weather` draws the weather the clouds read (red cover, green kind, blue rain) instead of them;
  `cover` the 2D layer's share of cloud as a hue (blue little, green half, red full; whitened where it rains), `raw` the
  weather's cover, `rain` its rain.
- `VEACH_CLOUDS_LOG=1` logs the layer's heights and every light the clouds see with its elevation and heading (how to
  find the moon for a night shot).
- `render_graph_plan` and `gpu_timings` over MCP show the `clouds:` passes.
- Screenshots: `apps/lab/scripts/clouds_realtime.luau` (the golden), the planet lab with `PlanetCamera` anywhere.
