# 0113: Every feature is a reusable component; apps compose, they don't implement

Date: 2026-11-28

## Status

Accepted (the owner's decision). Adds non-negotiable 14 to [ARCHITECTURE.md](../ARCHITECTURE.md#non-negotiables).
Refines [0019](0019-veach-modules-and-services.md) (modules and services) and [0042](0042-space-toolbox-layering.md)
(layering).

## Context

Veach is an engine and a toolbox for planet-exploration games, not a general-purpose engine, but every game built on
it must be able to reuse what the toolbox does. The engine's building blocks follow that (physics scenes and rigid
bodies, the universe and its bodies, terrain viewers, camera and render settings are components). The first slice's
gameplay did not: the craft and pilot are created through the physics C++ API and held inside the slice module; flight,
the assist, frame handoffs, landing and digging live in `apps/slice`; the character controller has no component;
water and weather are query services with no component that opts a body in. A second game would copy that code, and an
agent driving Veach over MCP or Luau cannot compose it. The owner: "this is a toolbox and an engine; it doesn't need to
make games that aren't planet exploration, but particles, being able to make stuff buoyant, being dragged by wind and
stuff like that, needs to be a reusable piece."

## Decision

1. **A feature ships as components first.** Anything a game might want — a behavior (floats, feels the wind, walks,
   flies with an assist, digs), an effect (particles, decals), a simulation hook — is a reflected, Scriptable component
   (or a small set of them) plus the module that runs it. A game uses it by adding the component to an entity, from
   C++, Luau or MCP, with the same API for humans and AI. The C++ API underneath stays available for engine and toolbox
   code, but a feature is not done until its component exists.
2. **Apps compose; they don't implement.** Code under `apps/` wires components together and holds game-specific rules
   and tuning. Anything another game would want moves down: into `space/` when it is about planets and space, into
   `engine/` when it is generic.
3. **Services stay services, with components to opt in.** Data queries such as the weather at a point or the water
   height are services; what a body does with them (buoyancy, wind drag, rain on a surface) is a component.
4. **Reviews check it.** A change that adds gameplay or an effect without a component is incomplete; the dev lead's
   review asks "can another game reuse this by adding a component?"

## Consequences

- VCH-173 brings the slice into line: `Character`, `Buoyancy`, `WindDrag`, `Craft`/`FlightAssist` (to `space/`) and a
  dig action; the slice becomes a thin composition.
- New systems start from their components: the particle system (GPU, with a CPU path where needed) is a `ParticleEmitter`
  and friends from the first commit; clouds, rain and water effects follow the same rule.
- Slightly more design up front per feature: the component's fields are an API games depend on.

## Alternatives considered

- **API first, components later:** what happened with the slice; the later step tends not to come, and agents cannot
  use what has no component.
- **A general-purpose engine:** not the product; the rule is about reuse across planet-exploration games, not about
  covering other genres.
