# 0127: A loading screen holds the simulation while the world around the viewers streams in

Date: 2026-11-29

## Status

Accepted. Amends [0126](0126-frames-never-wait-on-streaming.md) (windowed runs take what is done: still true in
play, now with a loading screen at a start and a jump). Spec: [loading screen](../specs/loading-screen/spec.md).

## Context

ADR 0126 made windowed frames never wait on streaming. The owner's playtest (2026-11-29) then showed the cost: a
windowed start drew trees on a flat sea for tens of seconds while the ground streamed in, and the canyon bookmark
looked crashed. Measured in a window (findings: [loading](../research/spikes/loading/README.md)):

- A cold start eroded the canyon regions for 35 s on the main thread, inside the startup script: no event was
  pumped, so macOS showed the app as not responding.
- The first selection's classification of the ground took 31 s at the canyon (16 s at the default start): a
  windowed run drew 8 root chunks until it finished; a headless one waited for it.
- Every chunk then costs 100 to 250 ms of sampling; the full selection at lambda 4 is 2,400 to 3,000 chunks.
- Quitting waited for a classification prefetch in flight: up to a minute.

The owner's direction (a product decision): a loading screen the first time and on jumps; everything around the
player first while it is up, the rest in the background.

## Decision

1. **Holds.** `SimulationHolds` (an Engine service): named holds; the Engine runs no fixed step while one is taken.
   Frames keep running, so the window responds. A replay ignores holds and repeats the recorded steps.
2. **LoadingScreen, a component** (ADR 0113): set it (C++, Luau, MCP, `begin_loading`) and the LoadingModule holds
   the simulation, asks every `LoadingChecks` check each frame, draws a cover and text (ScreenFill and ScreenText
   by layer, over any HUD), and fades out once every check is ready on three frames in a row (or past a timeout),
   then removes the component. Modules add their checks: terrain, scatter (engine), genesis, clouds, shore (space),
   the slice's colliders.
3. **What "ready" means for the ground: a settled selection at the loading lambda.** While loading, terrain streams
   at `loading_lambda` 2 (about a quarter of the chunks of lambda 4; the viewer's own ground is LOD0 either way)
   with four times the jobs; afterwards ADR 0079's recovery brings lambda 4 back in the background, behind the LOD
   fades. Waiting for the full selection was 2 to 3 times the chunks for detail that streams in during the first
   seconds of play anyway.
4. **Genesis on jobs in a window.** Setting a Universe in a windowed run generates its bodies' terrains on
   background jobs under a hold and finishes the build when they are done; headless runs build in the observer, as
   before, so tests and recordings are unchanged.
5. **Speed where it was spent**, none of it changing a result: a box classification specializes the program to
   the box and reuses its range passes (31 s to 5 s at the canyon); veach:cells and veach:spots hash a cell once per
   batch (chunk sampling about 45 % faster); a windowed run keeps the ground's box classes on disk
   (`.veach/cache/classes`, keyed by the terrain hash), so a place seen before skips the classification; quitting
   cancels a classification prefetch.

## Consequences

- Headless runs never get a loading screen from the slice and build synchronously: every committed hash and golden
  is unchanged. The engine's loading screen still works headless (deterministic: streaming waits there).
- A windowed recording holds its first steps; its replay repeats the recorded steps exactly.
- After the cover goes, the far ground refines for a few seconds (lambda 2 to 4) with the LOD fade.
- Terrain sampling (100 to 250 ms a chunk) is now the cost of a start: VCH-198.
- A new streaming system that a start should wait for adds a loading check.
