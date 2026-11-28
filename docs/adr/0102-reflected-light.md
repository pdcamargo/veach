# 0102: Light reflected by bodies as per-receiver sphere lights from data; a planet's suns lit per receiver

Date: 2026-11-28

## Status

Accepted. Extends [0063](0063-astronomical-rendering.md) (N suns, distant bodies) and amends
[0096](0096-ambient-light-and-occlusion.md) (the ambient table above the air). Built as VCH-157, with VCH-150
([spec](../specs/reflected-light/spec.md), [screenshots and GPU cost](../research/reflected-light/README.md)).

## Context

The space toolbox gave the renderer one sun light, scaled by the sun's visible fraction and the air's transmittance at
the camera. From the planet's night side that is zero, so the sunlit full moon overhead drew as a black disc
(VCH-150), and nothing lit the night side: the moon's light did not exist. From the moon, its dark side was black under
a full planet. And the ambient table clamps to the top of the air above it (0096), so anything far above a planet, the
moon included, received the light of a whole lit hemisphere below it. A full Moon gives 0.1 to 0.3 lux on Earth, the
full Earth about 10 lux on the Moon; the slice's moon (1,254 km at 66,000 km) gives its planet 8 lux and gets 220 lux
back. The engine must stay generic (0042): the toolbox knows the bodies, the engine only light.

## Decision

1. **Reflecting bodies are data.** A module fills `ResolvedSky::reflectors` with `render::ReflectedBody`: center
   (camera-relative km), radius, albedo per channel (a Lambertian sphere's, its air included), the direction from it to
   its sun and that sun's illuminance there with eclipses applied (`veach/render/reflected_light.hpp`). The space
   toolbox gives every body but the star: a planet's albedo from its air column over its ground
   (`space::planet_albedo`: the ground through the air twice plus half the scattered light), an airless body's Bond
   albedo from B1, grey; the sun at each body by physical distance, dimmed by the other bodies' disks in front of it
   (a lunar eclipse).
2. **The model is a Lambertian sphere, evaluated at each lit point.** E = (2/3) a E_sun (R/d)² Φ(α), Φ the Lambert
   phase law at the phase angle seen from that point, from the direction of the body's center (`reflected_at` in
   `veach/sky_lights.slang`, `render::reflected_light` its CPU twin). It fades to nothing on and within 5 % of the
   body's radius (a body does not light itself). For the planet whose air is the sky it is nothing inside the air and
   rises to all of it at twice the air's top radius, while the ambient table's light fades out over the same range
   and falls as (top / r)² beyond the air in any case. Seen from inside the air, a reflected light passes through it
   and sets behind the horizon by its disk, as a sun does (item 5).
3. **At most two per frame** (`render::resolve_reflected_light`, run after every extractor): the sky's planet when it
   reflects (its light reaches every receiver above its air wherever the camera is: the moon's dark side seen from the
   planet's ground), then the brightest other at the camera. Each becomes a directional `RenderLight` with
   `reflected = k`, its angular radius as `size`, and its radiance at the camera through the air as `radiance`; the
   shading replaces that radiance per receiver. In the light record the tag rides in `direction.w` (k + 1 for a sky
   sun, -(k + 1) for a reflected body). A body other than the sky's planet under 1e-7 of the brightest sun at the
   camera is no light (planets seen as stars). Inside a planet's air in daylight, when every reflected light at the
   camera is under a thousandth of the direct light there, none is used: what is in view is sunlit, or seen through
   the day sky (a half moon's dark side by day), so the day frame pays nothing.
4. **Moonlight is scattered by the air** when it is at least a thousandth of the brightest direct light at the camera:
   it joins the `PlanetSky` as a sun with `reflected = true` (no disk is drawn, the body is; no occluder eclipses it),
   so the night sky turns blue under a bright moon, its ambient table gives moonlit air's ambient light, and its haze
   is lit. By day it is two millionths of the sun and stays out: no cost.
5. **A planet's suns are lit per receiver (VCH-150).** A directional light with `sky_sun = k` takes sun k of the
   `PlanetSky` at the top of the air and multiplies, at each lit point, the transmittance through the air toward it
   (from the point, or from where the ray enters the air above it), the fraction of its disk the planet leaves (the disk
   setting behind the limb; a point below the sphere's radius sees past a sphere just under itself) and the occluders'
   eclipses there (`light_irradiance_at`). `radiance` stays what reaches the camera, which photo mode uses (it does not
   evaluate a planet's sky per receiver) and which chooses the shadowed lights.
6. **Reflected light casts no shadow map.** The body's own geometry lies between its light and every receiver; the
   sun's cascades would need a caster range ending at the body's surface. At night the sun's maps are not drawn (its
   radiance at the camera is zero), so the frame is cheaper than by day.
7. **Exposure is unchanged** (0082): auto-exposure adapts to a moonlit night as to any scene within EV100 -4 to 18;
   ground under the slice's 8-lux full moon is about EV100 2.6, a moonless night stays at the floor.

## Consequences

- The slice's night side under a full or crescent moon is lit from the moon's direction with a blue moonlit sky; the
  full moon is a bright disc from the night side; the moon's dark side is lit by the planet from orbit and on its
  ground; the planet seen from the moon is lit by phase. A craft far above the planet no longer gets a hemisphere of
  lit ground.
- Sunset light on far ground comes from that ground's own path through the air, not the camera's.
- GPU: no new pass. The shade pass costs 0.25 to 0.45 ms more at 1440p on a screen of terrain by day on the M5 Max,
  from the light loop's register pressure (the code compiled out costs nothing; compiled in but never run costs the
  same), and about as much at night, where the sun's shadow maps are no longer drawn
  ([measurements](../research/reflected-light/README.md)). The evaluation uses no trigonometry: a disk's visible
  fraction past a sphere is linear in how far its center is outside the sphere's edge (within a few percent of the
  exact overlap the sky uses), acos is a polynomial, and the sky's arrays are read by constant indices; the exact
  version cost 0.5 to 0.8 ms. A sky sun's light record carries its illuminance at the top of the air in `position`.
- A moonlit night adapts to look like dusk: physically right for a long exposure, darker to the eye. A
  low-light exposure bias is a look decision for the owner (the findings show both).
- The moon's light uses B1's Bond albedo (0.27 for the slice's moon) while its terrain renders its regolith near 0.12:
  the light is about twice what its look implies until both come from one source (VCH-157).
- Limits: Lambert's phase law (the real Moon backscatters, brighter near full, darker at quarter); a directional light
  for a disk up to 11 degrees across (no soft terminator); no shadows from moonlight; at most two bodies.
- Revisit if: a scene needs shadows from a moon (clip the cascade's casters at the body), bodies much closer than ten
  radii (a sphere light's diffuse integral), or more than two bright reflectors matter at once.

## Alternatives considered

- **The moon as a scene `DirectionalLight` set by the module:** one value for every receiver, so no phase or distance
  per point, it lights its own surface, and it would take the second set of shadow maps by day.
- **Reusing the sun's cascades for the brightest reflected light:** drawn as tried, the body's own terrain shadowed
  everything it lit (the planet's chunks shadowed the moon's ground); fixing it needs a caster range per light.
- **The planet's light from the ambient table above the air:** the table is the view from the top of the air, a
  hemisphere of local ground; from afar the disk's phase averages the whole lit face, which only the sphere model gives.
- **Keeping the sun's camera-side scaling and adding a per-body visibility:** the per-receiver evaluation is one
  transmittance read and one disk test per light, and it also fixes far ground at sunset.
- **Every body as a light:** cost grows with bodies; the third brightest at any receiver is negligible next to the two.
- **The sky's exact disk-overlap test (`disk_visible`) per light:** right to the last percent, but its trigonometry in
  the light loop cost the shade pass 0.2 to 0.3 ms more than the linear fraction, executed or not.
