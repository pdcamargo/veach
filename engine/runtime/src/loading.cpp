// The loading screen (veach/runtime/loading.hpp, docs/specs/loading-screen/spec.md, ADR 0127).

#include <veach/runtime/loading.hpp>

#include <veach/core/env.hpp>
#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/core/time.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/phases.hpp>
#include <veach/ecs/services.hpp>
#include <veach/platform/clock.hpp>
#include <veach/platform/platform.hpp>
#include <veach/render/renderer.hpp>
#include <veach/render/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <memory>
#include <unordered_map>

namespace veach {

void LoadingChecks::add(std::string name, std::string label, LoadingCheck check) {
    remove(name);
    entries_.push_back({std::move(name), std::move(label), std::move(check)});
}

void LoadingChecks::remove(std::string_view name) {
    std::erase_if(entries_, [&](const Entry& e) { return e.name == name; });
}

Entity begin_loading(World& world, std::string_view title) {
    // At the root, even when a module starts it from its own scope.
    const flecs::entity scope = world.set_scope(0);
    Entity e = world.entity("loading");
    world.set_scope(scope);
    LoadingScreen s = e.has<LoadingScreen>() ? *e.try_get<LoadingScreen>() : LoadingScreen{};
    s.title = std::string(title);
    s.ready = false;
    s.hold = true;
    s.progress = 0.0f;  // a new place: its own figure (the cover stays up)
    e.set(s);
    return e;
}

bool loading(const World& world) {
    bool any = false;
    world.each([&](const LoadingScreen& s) { any = any || !s.ready; });
    return any;
}

std::string loading_text(const LoadingScreen& screen) {
    constexpr int bar = 32;
    const float p = std::clamp(screen.progress, 0.0f, 1.0f);
    const int filled = static_cast<int>(std::floor(p * static_cast<float>(bar)));
    std::string out = screen.title;
    out += "\n\n[";
    out.append(static_cast<std::size_t>(filled), '#');
    out.append(static_cast<std::size_t>(bar - filled), '.');
    out += std::format("] {:3d} %", static_cast<int>(std::floor(p * 100.0f)));
    if (!screen.ready && !screen.status.empty()) {
        out += "\n\n" + screen.status;
    }
    return out;
}

namespace {

constexpr std::int32_t cover_layer = 1'000'000;  ///< over any HUD
constexpr std::uint32_t settle_evaluations = 3;  ///< every check ready this many frames in a row
constexpr math::vec3 cover_color{0.015f, 0.02f, 0.035f};

/// Per loading entity: what the LoadingScreen component does not keep.
struct State {
    double started = 0.0;  ///< wall clock
    std::uint32_t settled = 0;
    double logged_at = 0.0;                     ///< s.seconds of the last progress line
    std::set<std::string, std::less<>> waited;  ///< the checks this loading has waited on (the progress figure)
    float progress = 0.0f;                      ///< the figure last written (a lower one: restarted)
    double fade = 0.0;                          ///< 0 to 1 once ready
    bool logged = false;
    Entity cover, text;
};

struct Loading {
    std::unordered_map<std::uint64_t, State> states;
    bool headless = true;
    /// VEACH_LOADING_SHOTS=dir: the screen 2 s in (loading-<n>.png) and the first frame after it (ready-<n>.png).
    std::string shots;
    std::uint32_t shot = 0;
    /// VEACH_LOADING_QUIT=n: quit once the nth loading screen has faded out (time-to-playable measurements).
    std::uint32_t quit_after = 0;
    std::uint32_t finished = 0;
};

std::string hold_name(Entity e) {
    return std::format("loading {}", e.id());
}

void destroy_overlay(State& s) {
    if (s.cover.is_valid() && s.cover.is_alive()) {
        s.cover.destruct();
    }
    if (s.text.is_valid() && s.text.is_alive()) {
        s.text.destruct();
    }
    s.cover = {};
    s.text = {};
}

}  // namespace

LoadingModule::LoadingModule(World& world) {
    world.module<LoadingModule>();
    world.component<LoadingScreen>()
        .member(&LoadingScreen::title, "title")
        .member(&LoadingScreen::hold, "hold")
        .member(&LoadingScreen::cover, "cover")
        .member(&LoadingScreen::fade_s, "fade_s")
        .member(&LoadingScreen::timeout_s, "timeout_s")
        .member(&LoadingScreen::ready, "ready")
        .member(&LoadingScreen::progress, "progress")
        .member(&LoadingScreen::status, "status")
        .member(&LoadingScreen::seconds, "seconds")
        .member(&LoadingScreen::frames, "frames")
        .add<Scriptable>()
        .add<DisplayOnly>();  // its times are wall clock: never part of the replayed state

    Services* registry = find_services(world);
    if (registry == nullptr) {
        return;  // a bare world: no Engine, nothing to hold
    }
    auto checks = std::make_shared<LoadingChecks>();
    registry->provide<LoadingChecks>(*checks);
    auto state = std::make_shared<Loading>();
    const Platform* platform = registry->find<Platform>();
    state->headless = platform == nullptr || platform->backend() == PlatformBackend::headless;
    state->shots = env("VEACH_LOADING_SHOTS").value_or("");
    if (const auto quit = env("VEACH_LOADING_QUIT")) {
        state->quit_after = static_cast<std::uint32_t>(std::strtoul(quit->c_str(), nullptr, 10));
    }

    // The hold follows the component at once: a game that starts loading in a step holds the frame's next step.
    world.observer<const LoadingScreen>("LoadingHold").event(flecs::OnSet).each([](Entity e, const LoadingScreen& s) {
        if (auto* holds = services(e.world()).find<SimulationHolds>()) {
            if (s.hold && !s.ready) {
                holds->hold(hold_name(e));
            } else {
                holds->release(hold_name(e));
            }
        }
    });
    world.observer<const LoadingScreen>("LoadingDone")
        .event(flecs::OnRemove)
        .each([state](Entity e, const LoadingScreen&) {
            if (auto* holds = services(e.world()).find<SimulationHolds>()) {
                holds->release(hold_name(e));
            }
            if (const auto it = state->states.find(e.id()); it != state->states.end()) {
                destroy_overlay(it->second);
                state->states.erase(it);
            }
        });

    // Each frame, before the steps: the checks, the screen's text and cover, and the end of loading.
    world.system("LoadingScreen").kind<phase::Input>().immediate().run([checks, state](Iter& it) {
        VEACH_ZONE("loading screen");
        World w = it.world();
        std::vector<Entity> screens;
        w.each([&](Entity e, const LoadingScreen&) { screens.push_back(e); });
        if (screens.empty()) {
            return;
        }
        // The checks, once for every screen.
        bool all_ready = true;
        std::vector<std::pair<const LoadingChecks::Entry*, LoadingProgress>> results;
        std::string status;
        for (const LoadingChecks::Entry& c : checks->entries()) {
            LoadingProgress p = c.check(w);
            if (!p.ready) {
                all_ready = false;
                status += std::format("{}{}{}{}", status.empty() ? "" : "\n", c.label, p.detail.empty() ? "" : ": ",
                                      p.detail);
            }
            results.emplace_back(&c, std::move(p));
        }
        const double now = clock::now_seconds();
        const double dt = static_cast<double>(it.delta_time());
        for (Entity e : screens) {
            LoadingScreen s = *e.try_get<LoadingScreen>();
            auto [found, fresh] = state->states.try_emplace(e.id());
            State& st = found->second;
            if (fresh) {
                st.started = now;
            }
            if (!s.ready) {
                // The figure: the mean over the checks this screen has waited on (one with nothing to do never
                // counts, so a start does not open at half).
                if (s.progress < st.progress) {
                    st.waited.clear();  // restarted (begin_loading): a new place
                }
                double fraction = 0.0;
                for (const auto& [c, p] : results) {
                    if (!p.ready) {
                        st.waited.insert(c->name);
                    }
                    fraction += st.waited.contains(c->name) ? std::clamp(p.fraction, 0.0, 1.0) : 0.0;
                }
                fraction = st.waited.empty() ? 1.0 : fraction / static_cast<double>(st.waited.size());
                st.fade = 0.0;  // restarted while fading out (a jump): covered again
                st.logged = false;
                st.settled = all_ready ? st.settled + 1 : 0;
                ++s.frames;
                // Wall clock in a window; frames of a fixed step headless, so a timeout never depends on timing there.
                s.seconds = state->headless ? static_cast<double>(s.frames) * fixed_delta_seconds : now - st.started;
                s.progress = std::max(s.progress, static_cast<float>(fraction));
                st.progress = s.progress;
                s.status = status;
                if (s.seconds - st.logged_at >= 2.0) {
                    if (!state->shots.empty() && st.logged_at < 2.0) {
                        if (auto* renderer = services(w).find<render::Renderer>()) {
                            renderer->request_screenshot(std::format("{}/loading-{}.png", state->shots, state->shot));
                        }
                    }
                    st.logged_at = s.seconds;
                    std::string line = status;
                    std::ranges::replace(line, '\n', ';');
                    log::info("loading", "{:.0f} % after {:.1f} s: {}", 100.0f * s.progress, s.seconds, line);
                }
                const bool timed_out = s.timeout_s > 0.0 && s.seconds >= s.timeout_s;
                if (st.settled >= settle_evaluations || timed_out) {
                    s.ready = true;
                    s.progress = 1.0f;
                    if (timed_out && !all_ready) {
                        log::warn("loading", "'{}' timed out after {:.1f} s, still loading: {}", s.title, s.seconds,
                                  status);
                    }
                }
            }
            if (s.ready && !st.logged) {
                st.logged = true;
                log::info("loading", "'{}' ready in {:.2f} s ({} frames)", s.title,
                          state->headless ? static_cast<double>(s.frames) * fixed_delta_seconds : now - st.started,
                          s.frames);
            }
            if (s.ready) {
                st.fade = s.fade_s > 0.0 ? std::min(1.0, st.fade + dt / s.fade_s) : 1.0;
            }
            // The cover and its text.
            const float opacity = static_cast<float>(1.0 - st.fade * st.fade * (3.0 - 2.0 * st.fade));
            if (s.cover && opacity > 0.0f) {
                if (!st.cover.is_valid() || !st.cover.is_alive()) {
                    st.cover = w.entity().child_of(e).set_name("cover");
                    st.text = w.entity().child_of(e).set_name("text");
                }
                st.cover.set(ScreenFill{.color = cover_color, .opacity = opacity, .layer = cover_layer});
                st.text.set(ScreenText{.text = loading_text(s),
                                       .anchor = TextAnchor::center,
                                       .offset = {0.0f, 0.0f},
                                       .color = {0.85f, 0.88f, 0.92f},
                                       .opacity = opacity,
                                       .background = 0.0f,
                                       .layer = cover_layer + 1});
            } else {
                destroy_overlay(st);
            }
            if (s.ready && st.fade >= 1.0) {
                if (!state->shots.empty()) {
                    if (auto* renderer = services(w).find<render::Renderer>()) {
                        renderer->request_screenshot(std::format("{}/ready-{}.png", state->shots, state->shot++));
                    }
                }
                if (state->quit_after > 0 && ++state->finished >= state->quit_after) {
                    w.quit();
                }
                e.remove<LoadingScreen>();  // done: the observer releases the hold and drops the state
                continue;
            }
            e.set(s);
        }
    });
}

}  // namespace veach
