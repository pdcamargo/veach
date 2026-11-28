# Moonlight and planetshine: light reflected by bodies, and suns lit per receiver

**Status:** Implemented
**Area:** render, space
**Owner:** dev lead

## Summary

A sunlit body lights the others: the moon lights its planet's night side, and the lit planet lights its moon's dark
side and anything on it. The engine takes any number of reflecting bodies from a module as data (where they are, their
size and albedo, the sunlight on them), lights every surface with at most two of them as sphere-shaped lights whose
brightness follows the phase seen from that surface, and scatters moonlight in a planet's night sky. A planet's suns
are lit per surface too, so a moon in the sun is lit while the camera is on the night side (VCH-150). Backlog VCH-157.

## Motivation

On the slice's night side the ground was black and the full moon overhead a black disc: the toolbox gave the renderer
one sun light scaled by what reaches the camera, and nothing for the moon's light. From the moon, its dark side was
black under a full planet, and the ambient table, which above a planet's air clamps to the view from its top, lit
anything far above the planet as if a hemisphere of lit ground were below it. A full Moon gives 0.1 to 0.3 lux on Earth,
the full Earth about 10 lux on the Moon; auto-exposure (ADR 0082) shows both.

## Requirements

- A module MUST be able to describe any number of bodies that reflect light: center, radius, albedo per channel, the
  direction to the sun that lights each and its illuminance there (eclipses included). The engine MUST NOT know what a
  body is (ADR 0042).
- A reflected light's illuminance at a surface MUST follow its phase angle seen from that surface, its albedo and its
  angular size: a Lambertian sphere, (2/3) a E (R/d)² Φ(α).
- A body MUST NOT light itself, and a planet whose air is the sky MUST NOT light what is inside that air (its ambient
  table holds that light); its reflected light MUST take over from the table above the air without a step.
- The renderer MUST light each frame with at most two reflected bodies: the sky's planet when it reflects, and the
  brightest other at the camera; none in daylight inside a planet's air, where everything in view is sunlit or seen
  through the day sky.
- A reflected light seen from inside a planet's air MUST pass through that air and set behind its horizon.
- Moonlight MUST be scattered by a planet's air (the night sky's color, its ambient light, haze) when it is at least a
  thousandth of the brightest direct light at the camera; never by day.
- A planet's sun MUST be lit per surface: the air's transmittance toward it from that surface, the planet's limb and the
  eclipses there, not what reaches the camera.
- The added GPU cost SHOULD stay near zero: no new pass, no trigonometry in the light loop, nothing by day but the
  sun's own evaluation (measured: 0.25 to 0.45 ms of shading at 1440p on a screen of terrain, from register
  pressure).
- Photo mode MUST be unchanged.

## API sketch

```cpp
// A module's extractor: every body that reflects light (camera-relative km, as PlanetSky).
render::ReflectedBody moon;
moon.center = math::vec3((moon_position - camera) * 1e-3);
moon.radius = 1737.4f;
moon.albedo = math::vec3(0.12f);           // Bond albedo per channel, air included
moon.sun_direction = math::vec3(to_sun);   // from the body
moon.sun_illuminance = math::vec3(lux);    // at the body, eclipses applied
out.sky.reflectors.push_back(moon);

// A planet's sun, lit per receiver by the PlanetSky's sun 0 (radiance stays what reaches the camera).
light.sky_sun = 0;

// The model, for tests and tools.
render::reflected_light(body, point);      // illuminance, direction, angular radius, phase angle
render::lambert_phase(alpha); render::lit_fraction(alpha);
space::planet_albedo(record);              // a planet's albedo with its air, per channel
```

The renderer calls `render::resolve_reflected_light(world)` after every extractor. The slice's tour adds views 10
to 12 (moonlight on the night side, planetshine on the moon from orbit and on its ground); `VEACH_SLICE_TOUR=n` starts
the tour at view n without the flight.

## Acceptance criteria

- **reflected.AC1** — The Lambert phase law is 1 at full, 1/π at a quarter and 0 at new, and monotonic; our full Moon
  gives 0.21 lux and the full Earth seen from the Moon 7.1 lux; a body gives nothing on itself and fades in over 5 % of
  its radius; the sky's planet gives nothing inside its air and all of its light at twice the air's top radius.
- **reflected.AC2** — On the GPU: a box 20,000 km above a planet's night side, out of its shadow, is lit by the sun
  while the camera on the night side gets none (black before, VCH-150); a box lit by one reflected body is brighter at
  full than at a crescent and unlit at new, and a box on the body's own surface is unlit.
- **reflected.AC3** — The frame lights with the sky's planet and the brightest other body (at most two), adds a
  directional light for each with its radiance at the camera through the air (none when the planet hides it), and adds
  moonlight to the night sky as a sun without a disk; in daylight inside the air it adds none.
- **reflected.AC4** — An Earth-like air over 0.3 ground gives a planet albedo near 0.3, bluer than red; no air gives the
  ground's.
- **reflected.AC5** — The slice on the null RHI gives the renderer every body but the star as a reflector, its home as
  the sky's planet, two reflected lights, and its sun as the sky's sun 0.
- **reflected.AC6** — Reflected light casts no shadow map.
- **reflected.AC7** — Screenshots before and after, at s = 1: the night side under a full and a crescent moon, the
  moon's dark side lit by the planet from orbit and on its ground; the GPU cost measured.

## Out of scope

- Shadows from reflected light: the body's own geometry lies in its light's path, so the sun's cascades cannot be
  reused as they are (a caster range ending at the body's surface would be needed); VCH-157's follow-up.
- A wide light's soft terminator and its share in the ambient light of an airless body (a sphere light's diffuse
  integral instead of a directional one): the planet seen from the slice's moon is 11° across; VCH-157.
- Opposition surge and the Moon's backscattering (its phase curve falls faster than Lambert's): VCH-157.
- Ring shine, light between more than two bodies at once, night lights (VCH-149).

## Open questions

None.

## Links

- ADRs: [0102](../../adr/0102-reflected-light.md), [0063](../../adr/0063-astronomical-rendering.md),
  [0096](../../adr/0096-ambient-light-and-occlusion.md), [0095](../../adr/0095-sun-shadows.md),
  [0082](../../adr/0082-amendments-from-sp-14.md), [0042](../../adr/0042-space-toolbox-layering.md)
- Backlog: VCH-157, VCH-150
- Findings: [screenshots and GPU cost](../../research/reflected-light/README.md)
