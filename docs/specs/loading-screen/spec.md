# Loading screen

**Status:** Implemented
**Area:** runtime
**Owner:** dev lead (the owner set the direction: a loading screen at the first start and after a jump)

## Summary

A `LoadingScreen` component says "the world around the viewers is not ready yet". While one is up the simulation
holds, the streaming systems put what the viewers need first, and a cover with a title, what is still loading and a
progress bar hides the half-built world. Once every loading check is ready it fades out and the rest streams in the
background, as in play (ADR 0126). Every app has it, from C++, Luau and MCP.

## Motivation

Since frames stopped waiting on streaming (ADR 0126), a windowed start showed trees on a flat sea for tens of seconds
while the ground streamed in, and the canyon bookmark took so long that the owner thought the game had crashed
(playtest 2026-11-29). The owner's direction: a loading screen the first time the game loads and on bookmark or
teleport jumps; everything around the player loads first while it is up, the rest moves to the background. Backlog
VCH-197; ADR 0127.

## Requirements

- An entity with a `LoadingScreen` that is not `ready` and has `hold` MUST hold the simulation: the Engine runs no
  fixed step while any `SimulationHolds` hold is taken. Frames MUST keep running (input and window events, streaming,
  rendering), so the window never stops responding. The hold MUST take effect at once when the component is set
  (a game that starts loading in a step holds the frame's next step).
- A replay MUST ignore holds and repeat the recorded steps.
- `LoadingChecks` (a service) MUST hold named checks, each answering ready or not, a fraction and a detail. The
  engine's: the terrain (every body's selection settled: drawn, nothing missing or deferred, no classification in
  flight, at its target lambda, its far field map baked) and the scatter (every cell near the viewers placed, the far
  regions and tree impostors built). The space toolbox's: the universe's genesis, the clouds' weather maps, the shore
  bake. A game MAY add its own (the slice: the colliders under the craft).
- The screen MUST be ready after every check answered ready on three frames in a row, or after `timeout_s` (wall
  clock in a window, fixed frames headless) with a warning naming what was still loading.
- While loading, the screen MUST draw a `ScreenFill` cover over everything (layer 1,000,000) and a centered
  `ScreenText` over it: the title, a bar with the percentage, and a line per check still loading. `cover = false`
  holds without drawing.
- The progress figure MUST never fall; it is the mean over the checks this loading has waited on.
- Once ready the cover MUST fade out over `fade_s` while the simulation runs, then the component and its overlay go.
- `begin_loading(world, title)` MUST start a loading screen on the root entity `loading`, or restart the one up
  (a jump while loading, or the start of a game once its site is known), resetting its figure.
- While a loading screen is up, the terrain streams at `TerrainSettings::loading_lambda` (2) with four times the
  chunk jobs, the scatter places four times the cells a batch; after it, the full lambda comes back in the
  background.
- A windowed run MUST generate a universe's bodies (erosion included) on background jobs under a hold, so a cold
  start keeps drawing and pumping events; headless runs build synchronously, as before.
- Headless runs MUST stay deterministic: nothing waits on wall time, streaming there is synchronous (ADR 0126).

## API sketch

```cpp
// veach/runtime/loading.hpp
struct LoadingScreen {
    std::string title = "Loading";
    bool hold = true, cover = true;
    double fade_s = 0.6, timeout_s = 180.0;
    bool ready = false; float progress = 0; std::string status; double seconds = 0; std::uint32_t frames = 0;
};
struct LoadingProgress { bool ready = true; double fraction = 1.0; std::string detail; };
class LoadingChecks { public: void add(std::string name, std::string label, LoadingCheck check); };
class SimulationHolds { public: void hold(std::string); void release(const std::string&); bool held() const; };
Entity begin_loading(World& world, std::string_view title = "Loading");
bool loading(const World& world);
std::string loading_text(const LoadingScreen& screen);
```

```lua
veach.spawn("loading"):set(c.LoadingScreen, { title = "Landing at the canyon" })
```

## Acceptance criteria

- **loading.AC1** — A loading screen holds the fixed steps while a check is not ready (frames keep running and the
  checks are asked each one); once ready the steps run again and the hold is released.
- **loading.AC2** — The cover (a ScreenFill) and its text (title, then what is left) draw above a HUD by layer, fade
  out once ready, and the component and its overlay go.
- **loading.AC3** — The text has the title, a bar with the percentage and the status; the figure never falls while
  loading, and a restart resets it.
- **loading.AC4** — Past its timeout (in fixed frames headless) the screen is ready anyway and the log names what was
  still loading.
- **loading.AC5** — `LoadingScreen` is Scriptable: a startup script starts one and the steps hold.
- **loading.AC6** — A terrain body in loading mode settles at the loading lambda, then, out of it, recovers the full
  lambda with more chunks.
- **loading.AC7** — A terrain body's class cache restores the box classes: the same drawn set with no box
  classified; a cache for another source is ignored.
- **loading.AC8** — ScreenFill and ScreenText are extracted by layer, then entity id; hidden ones are not.

Verified by hand in a window (no automated window tests): the slice's bookmarks start behind the cover and open on
the ground streamed in (screenshots in [the findings](../../research/spikes/loading/README.md)).

## Out of scope

- A mesh cache on disk (chunks are about 100 KB each; the class cache covers the classification only).
- Faster terrain sampling itself (the interpreter is the cost now): VCH-198.
- Art: a logo, a picture behind the bar.

## Open questions

None.

## Links

- ADRs: [0127](../../adr/0127-loading-screen-holds-the-simulation.md), [0126](../../adr/0126-frames-never-wait-on-streaming.md)
- Backlog: VCH-197, VCH-196, VCH-198
- Guides: [playing the slice](../../guides/playing-the-slice.md)
