#pragma once

// The loading screen (docs/specs/loading-screen/spec.md, ADR 0127): "the world around the viewers is not ready yet".
// A game sets a LoadingScreen on an entity at its start and after a jump (a teleport, a bookmark): while it is up the
// simulation holds (no fixed steps: nothing falls through ground that is not there yet), the streaming systems put
// everything the viewers need first, and a cover with a title, what is still loading and a progress bar hides the
// half-built world. Once every check is ready it fades out and the component goes; the rest streams in the background
// (ADR 0126). The window keeps pumping events the whole time: frames run, only the steps are held.
//
//   veach::begin_loading(world, "Landing at the canyon");       // C++
//   veach.spawn("loading"):set(c.LoadingScreen, { title = "Landing at the canyon" })   -- Luau
//
// What "ready" means is a list of checks (LoadingChecks, a service): the engine's own are the terrain (every body's
// selection final and drawn, no hole, at full detail, its far field map baked) and the scatter (every cell near the
// viewers placed, the far regions and tree impostors built); the space toolbox adds the universe's genesis, the clouds'
// weather maps and the shores; a game adds its own (the slice: colliders under the craft). Headless runs stream
// synchronously, so a loading screen there is deterministic: what is ready after n frames never depends on timing.
//
// SimulationHolds is the mechanism underneath: named holds the Engine checks before every fixed step. A recording
// keeps the steps each frame ran, so a replay repeats a held start exactly.

#include <veach/ecs/flecs.hpp>

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace veach {

/// The world around the viewers is loading. Scriptable, display only (never part of the replayed state). Set it to
/// start a loading screen; the LoadingModule writes the state fields and removes the component once it has faded out.
struct LoadingScreen {
    std::string title = "Loading";  ///< the screen's first line
    bool hold = true;               ///< no fixed steps until ready
    bool cover = true;              ///< draw the cover and its text (false: wait and hold, show the world)
    double fade_s = 0.6;            ///< the cover fades out over this once ready, s
    /// Ready anyway after this long (wall clock), with a warning naming what was still loading; 0: wait forever.
    double timeout_s = 180.0;
    // ---- written by the LoadingModule ----
    bool ready = false;        ///< every check ready (the cover is fading out)
    float progress = 0.0f;     ///< 0 to 1, never decreasing
    std::string status;        ///< what is still loading, a line per check
    double seconds = 0.0;      ///< loading so far, wall clock (once ready: how long it took)
    std::uint32_t frames = 0;  ///< frames drawn while loading
};

/// One check's state.
struct LoadingProgress {
    bool ready = true;
    double fraction = 1.0;  ///< 0 to 1: how far along (for the progress figure)
    std::string detail;     ///< shown while not ready ("1,204 / 3,030 chunks")
};
using LoadingCheck = std::function<LoadingProgress(World&)>;

/// What a loading screen waits for. A service of the LoadingModule; modules add their checks when imported.
class LoadingChecks {
public:
    /// `name` identifies the check (a second add replaces it); `label` is what the screen calls it ("Ground").
    void add(std::string name, std::string label, LoadingCheck check);
    void remove(std::string_view name);

    struct Entry {
        std::string name;
        std::string label;
        LoadingCheck check;
    };
    [[nodiscard]] const std::vector<Entry>& entries() const { return entries_; }

private:
    std::vector<Entry> entries_;
};

/// Named holds on the simulation: while any is taken the Engine runs no fixed step (frames still run: input, streaming,
/// rendering). A service the Engine provides. A replay ignores holds: it repeats the recorded steps.
class SimulationHolds {
public:
    void hold(std::string name) { holds_.insert(std::move(name)); }
    void release(const std::string& name) { holds_.erase(name); }
    [[nodiscard]] bool held() const { return !holds_.empty(); }
    [[nodiscard]] const std::set<std::string>& names() const { return holds_; }

private:
    std::set<std::string> holds_;
};

/// Starts a loading screen, or restarts the one up (a jump while loading): on the entity named "loading", made if
/// missing. Keeps the progress figure. Returns the entity.
Entity begin_loading(World& world, std::string_view title = "Loading");
/// True while any entity has a LoadingScreen that is not ready yet.
[[nodiscard]] bool loading(const World& world);

/// The loading screen's text (title, bar, status lines) for a state: a pure function, for tests and other overlays.
[[nodiscard]] std::string loading_text(const LoadingScreen& screen);

struct LoadingModule {
    explicit LoadingModule(World& world);
};

}  // namespace veach
