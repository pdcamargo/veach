#include <veach/runtime/engine.hpp>
#include <veach/runtime/grass.hpp>
#include <veach/runtime/mcp_server.hpp>
#include <veach/runtime/mcp_tools.hpp>
#include <veach/runtime/particles.hpp>

#include "frames_tool.hpp"
#include "physics_tools.hpp"

#include <veach/asset/asset_server.hpp>
#include <veach/asset/scene.hpp>
#include <veach/asset/texture.hpp>
#include <veach/core/assert.hpp>
#include <veach/core/env.hpp>
#include <veach/core/jobs.hpp>
#include <veach/core/log.hpp>
#include <veach/core/profile.hpp>
#include <veach/ecs/components.hpp>
#include <veach/ecs/reflection.hpp>
#include <veach/platform/clock.hpp>
#include <veach/platform/fs.hpp>
#include <veach/platform/platform.hpp>
#include <veach/platform/platform_module.hpp>
#include <veach/render/renderer.hpp>
#include <veach/rhi/rhi.hpp>
#include <veach/script/luau_types.hpp>
#include <veach/script/script_asset.hpp>
#include <veach/script/script_functions.hpp>
#include <veach/script/script_runtime.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <thread>

namespace veach {

namespace {

std::atomic<bool> interrupt_requested{false};

extern "C" void on_interrupt(int /*signal*/) {
    interrupt_requested.store(true);
}

constexpr const char* engine_version = "0.1.0";

/// Lets agents capture complete traces of short headless runs: start the app
/// with --wait-for-profiler, then start tracy-capture (docs/guides/profiling.md).
Result<> wait_for_profiler() {
#if VEACH_PROFILER_ENABLED
    log::info("engine", "waiting for a Tracy capture to connect on localhost (up to 30 s)");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!TracyIsConnected) {
        if (std::chrono::steady_clock::now() > deadline) {
            return make_error(ErrorCode::engine_init_failed, "no Tracy capture connected within 30 s",
                              "Start tracy-capture after the app, e.g. tracy-capture -o trace.tracy -f");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    log::info("engine", "Tracy connected");
    return {};
#else
    log::warn("engine", "--wait-for-profiler ignored: this build has no Tracy (use the 'profile' preset)");
    return {};
#endif
}

/// The Tracy server fetches zone names lazily; give it a moment before the
/// process exits so the capture is complete (TRACY_NO_EXIT is unreliable here).
void linger_for_profiler() {
#if VEACH_PROFILER_ENABLED
    if (TracyIsConnected) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
#endif
}

}  // namespace

Engine::Engine(AppInfo app, int argc, const char* const* argv) {
    std::vector<std::string_view> args;
    for (int i = 1; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }
    auto resolved = resolve_config(app, args);
    if (resolved) {
        config_ = std::move(*resolved);
    } else {
        config_.app = std::move(app);
        config_error_ = std::move(resolved.error());
    }
}

Engine::Engine(EngineConfig config) : config_(std::move(config)) {}

Engine::~Engine() {
    shutdown();
}

World& Engine::world() {
    VEACH_ASSERT(world_ != nullptr, "the world exists only between init() and shutdown()");
    return *world_;
}

Result<> Engine::run_step(std::string name, const std::function<Result<std::string>()>& init,
                          std::function<void()> teardown) {
    VEACH_ZONE_TEXT("init step", name.data(), name.size());
    auto detail = init();
    if (!detail) {
        // Keep the cause's code in the message: it is the actionable one (and what tools match on).
        return make_error(ErrorCode::engine_init_failed,
                          std::format("init step '{}' failed: {} (cause: {})", name, detail.error().message,
                                      slug(detail.error().code)),
                          detail.error().hint);
    }
    log::info("engine", "init {}{}", name, detail->empty() ? "" : " (" + *detail + ")");
    steps_.push_back({std::move(name), std::move(teardown)});
    return {};
}

Result<> Engine::init() {
    VEACH_ZONE("Engine::init");
    if (config_error_) {
        return std::unexpected(*config_error_);
    }
    const ProjectConfig& project = config_.project;
    const auto started = std::chrono::steady_clock::now();

    auto step = run_step(
        "core",
        [&]() -> Result<std::string> {
            report_crashes_on_stderr();
            log::configure({.format = project.log_format,
                            .min_level = project.log_level,
                            .console = config_.log_to_console,
                            .console_stderr = config_.mcp});
            error_sink_ = log::add_sink([this](const log::Record& r) {
                if (r.level == log::Level::error) {
                    ++errors_;
                }
            });
            if (config_.wait_for_profiler) {
                if (auto connected = wait_for_profiler(); !connected) {
                    return std::unexpected(connected.error());
                }
            }
            return std::format("veach {}, {} logs, project '{}'", engine_version,
                               project.log_format == log::Format::json ? "json" : "human",
                               config_.project_dir.generic_string());
        },
        [this] { log::remove_sink(error_sink_); });
    if (!step) {
        return step;
    }

    step = run_step(
        "jobs",
        [&]() -> Result<std::string> {
            jobs_ = std::make_unique<JobSystem>(project.jobs);
            services_.provide<JobSystem>(*jobs_);
            services_.provide<FrameStats>(frame_stats_);
            services_.provide<SimulationHolds>(holds_);
            const std::uint32_t threads = jobs_->thread_count();
            return threads == 1
                       ? std::string("1 thread, no workers")
                       : std::format("{} threads: main + {} worker{}", threads, threads - 1, threads == 2 ? "" : "s");
        },
        [this] {
            services_.revoke<FrameStats>();
            services_.revoke<JobSystem>();
            jobs_.reset();  // joins the workers
        });
    if (!step) {
        return step;
    }

    step = run_step(
        "platform",
        [&]() -> Result<std::string> {
            auto platform = create_platform(project.headless ? PlatformBackend::headless : PlatformBackend::sdl);
            if (!platform) {
                return std::unexpected(platform.error());
            }
            platform_ = std::move(*platform);
            services_.provide<Platform>(*platform_);
            return std::string(platform_->name());
        },
        [this] {
            services_.revoke<Platform>();
            platform_.reset();
        });
    if (!step) {
        return step;
    }

    step = run_step(
        "ecs",
        [&]() -> Result<std::string> {
            world_ = std::make_unique<World>();
            attach_services(*world_, &services_);
            mcp_tools_ = std::make_unique<McpTools>();
            services_.provide<McpTools>(*mcp_tools_);  // before any module, so every module can add MCP tools
            script_functions_ = std::make_unique<ScriptFunctions>();
            services_.provide<ScriptFunctions>(*script_functions_);  // and functions for Luau (veach.call)
            world_->import<CoreModule>();
            register_frames_tool(*mcp_tools_);
            register_physics_tools(*mcp_tools_);
            phases_.register_phases(*world_);
            world_->import<PlatformModule>();
            world_->set<Time>({});
            world_->set<Random>({.seed = project.seed, .rng = Rng(project.seed)});
            if (project.rest) {
                world_->import<flecs::stats>();
                world_->set<flecs::Rest>({});
                log::info("engine",
                          "Flecs REST API on http://localhost:27750 (explorer: https://www.flecs.dev/explorer)");
            }
            world_->entity("primary_window").set<Window>(project.window).add<PrimaryWindow>();
            for (const ActionBinding& binding : project.input) {
                bind_action(*world_, binding.action, binding.primary, binding.secondary);
            }
            for (const AxisActionBinding& binding : project.axes) {
                bind_axis(*world_, binding.action, binding.binding);
            }
            sync_windows(*world_);
            return std::format("flecs {}.{}.{}, seed {}", FLECS_VERSION_MAJOR, FLECS_VERSION_MINOR, FLECS_VERSION_PATCH,
                               project.seed);
        },
        [this] {
            services_.revoke<McpTools>();
            mcp_tools_.reset();  // handlers may hold module state that lives with the world
            services_.revoke<ScriptFunctions>();
            script_functions_.reset();
            world_.reset();
        });
    if (!step) {
        return step;
    }

    step = run_step(
        "assets",
        [&]() -> Result<std::string> {
            world_->import<AssetModule>();
            assets_ = std::make_unique<AssetServer>(*world_, config_.project_dir);
            assets_->add_loader(std::make_unique<GltfLoader>());
            assets_->add_loader(std::make_unique<Ktx2Loader>());
            services_.provide<AssetServer>(*assets_);
            return std::format("root '{}'", config_.project_dir.generic_string());
        },
        [this] {
            services_.revoke<AssetServer>();
            assets_.reset();
        });
    if (!step) {
        return step;
    }

    step = run_step(
        "script",
        [&]() -> Result<std::string> {
            scripts_ = std::make_unique<ScriptRuntime>(*world_);
            assets_->add_loader(std::make_unique<ScriptLoader>());
            services_.provide<ScriptRuntime>(*scripts_);
            // A reloaded script that already ran runs again as if fresh (docs/specs/hot-reload/spec.md).
            assets_->on_reloaded([this](AssetId, AssetTypeKey type, const void* data) -> Result<> {
                if (type != asset_type_key<ScriptAsset>() || !scripts_) {
                    return {};
                }
                auto reloaded = scripts_->reload(*static_cast<const ScriptAsset*>(data));
                if (!reloaded) {
                    log::error("script", reloaded.error());
                }
                return reloaded;
            });
            return std::string("luau");
        },
        [this] {
            services_.revoke<ScriptRuntime>();
            scripts_->shutdown();
            scripts_.reset();
        });
    if (!step) {
        return step;
    }

    step = run_step(
        "rhi",
        [&]() -> Result<std::string> {
#if defined(NDEBUG)
            constexpr bool validation = false;
#else
            constexpr bool validation = true;  // API validation errors become error logs (exit code 1)
#endif
            auto device = rhi::create_device(
                {.backend = project.rhi, .validation = validation, .frames_in_flight = project.frames_in_flight});
            if (!device) {
                return std::unexpected(device.error());
            }
            device_ = std::move(*device);
            services_.provide<rhi::Device>(*device_);
            const Entity window = world_->lookup("primary_window");
            const NativeWindowHandle handle = native_window_handle(*world_, window);
            if (handle.kind != NativeWindowHandle::Kind::none) {
                auto surface = device_->create_surface(handle, {handle.width, handle.height, project.window.vsync});
                if (!surface) {
                    return std::unexpected(surface.error());
                }
                surface_ = *surface;
                log::debug("engine", "platform produced a valid native window handle; RHI surface {} created",
                           surface->value);
            }
            const auto& caps = device_->capabilities();
            return std::format("{}, device '{}', hardware RT: {}", rhi::to_string(device_->backend()), caps.device_name,
                               caps.hardware_ray_tracing ? "yes" : "no");
        },
        [this] {
            services_.revoke<rhi::Device>();
            if (surface_.is_valid()) {
                device_->destroy_surface(surface_);
                surface_ = {};
            }
            device_.reset();
        });
    if (!step) {
        return step;
    }

    step = run_step(
        "render",
        [&]() -> Result<std::string> {
            renderer_ = std::make_unique<render::Renderer>(*device_);
            if (surface_.is_valid()) {
                const NativeWindowHandle handle = native_window_handle(*world_, world_->lookup("primary_window"));
                renderer_->set_surface(surface_, handle.width, handle.height);
            }
            services_.provide<render::Renderer>(*renderer_);
            services_.provide<render::MeshStore>(renderer_->meshes());
            world_->import<render::RenderModule>();
            world_->import<ParticleModule>();  // particles are components every app can use (ADR 0113, 0119)
            world_->import<GrassModule>();     // so are grass's look and its interactors (ADR 0140)
            return std::string("render graph; extraction is the only ECS crossing");
        },
        [this] {
            services_.revoke<render::MeshStore>();
            services_.revoke<render::Renderer>();
            renderer_.reset();
        });
    if (!step) {
        return step;
    }

    step = run_step(
        "modules",
        [&]() -> Result<std::string> {
            world_->import<LoadingModule>();  // before the modules: they add their loading checks
            for (const auto& import_module : modules_) {
                import_module(*world_);
            }
            if (auto reflected = check_reflection(*world_); !reflected) {
                return std::unexpected(reflected.error());
            }
            return std::format("{} user module{}", modules_.size(), modules_.size() == 1 ? "" : "s");
        },
        [] {});
    if (!step) {
        return step;
    }

    const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started);
    log::info("engine", "ready in {:.1f} ms", elapsed.count());
    return {};
}

Result<> Engine::start() {
    VEACH_ZONE("Engine::start");
    // The startup script, then the project's dev scripts (tools that work on any scene), in order.
    std::vector<std::string> startup;
    if (!config_.project.script.empty()) {
        startup.push_back(config_.project.script);
    }
    startup.insert(startup.end(), config_.project.dev_scripts.begin(), config_.project.dev_scripts.end());
    for (const std::string& path : startup) {
        const auto handle = assets_->load<ScriptAsset>(path);
        auto script = assets_->wait(handle);
        if (!script) {
            return std::unexpected(script.error());
        }
        if (auto executed = scripts_->execute(**script); !executed) {
            return executed;
        }
        log::info("engine", "{} '{}' loaded", path == config_.project.script ? "startup script" : "dev script", path);
    }
    run_phase(PhaseId::startup, 0.0);
    if (!config_.record.empty()) {
        auto recorder =
            ReplayRecorder::open(config_.record, {std::string(engine_version), config_.app.name, config_.project.script,
                                                  config_.project.seed, fixed_delta_seconds});
        if (!recorder) {
            return std::unexpected(recorder.error());
        }
        recorder_ = std::move(*recorder);
        log::info("engine", "recording to '{}'", config_.record.string());
    }
    if (!config_.replay.empty()) {
        auto log = read_replay(config_.replay);
        if (!log) {
            return std::unexpected(log.error());
        }
        if (log->header.fixed_step != fixed_delta_seconds) {
            return make_error(ErrorCode::replay_invalid,
                              std::format("the recording's fixed step is {} s; this engine steps {} s",
                                          log->header.fixed_step, fixed_delta_seconds),
                              "Replay it with the engine that recorded it.");
        }
        replay_ = std::move(*log);
        platform_->set_replaying(true);
        log::info("engine", "replaying '{}' ({} frames)", config_.replay.string(), replay_->frames.size());
    }
    started_ = true;
    last_frame_time_ = clock::now_seconds();
    std::signal(SIGINT, on_interrupt);
    return {};
}

void Engine::run_phase(PhaseId phase, double delta) {
    world_->get_mut<Time>().delta = delta;
    phases_.run(*world_, phase, static_cast<float>(delta));
}

void Engine::record_edit(std::string tool, std::string arguments) {
    if (recorder_) {
        pending_edits_.push_back({std::move(tool), std::move(arguments)});
    }
}

bool Engine::frame() {
    VEACH_ZONE("frame");
    const ProjectConfig& project = config_.project;
    const bool unpaced = project.headless && (project.frames > 0 || config_.mcp);
    const double frame_start = clock::now_seconds();
    if (frame_start_ > 0.0) {
        frame_stats_.frame_ms = (frame_start - frame_start_) * 1e3;  // the previous frame, pacing included
        write_frame_stats();
    }
    frame_start_ = frame_start;

    // Windowed frames show the poses between the last two steps (RenderInterpolation, ADR 0139) and come at the
    // display's rate; headless frames step once and show the step, as always.
    RenderInterpolation settings;  // on any entity (the first), else the defaults
    world_->each([&](const RenderInterpolation& r) { settings = r; });
    const bool interpolate = !project.headless && settings.enabled;
    const double period = frame_period(settings, interpolate);
    double frame_delta = fixed_delta_seconds;
    std::uint32_t steps = 1;
    if (!project.headless) {
        const double now = clock::now_seconds();
        frame_delta = std::min(now - last_frame_time_, 0.25);
        last_frame_time_ = now;
        // A frame within a millisecond of the pace is exactly one: the display's vsync jitters frame times by a
        // little, and an accumulator fed the raw times turns that into frames of none and two steps at 60 Hz (a
        // visible stutter), or a blend that wobbles at 120.
        if (std::abs(frame_delta - period) < 0.001) {
            frame_delta = period;
        }
        steps = fixed_.advance(frame_delta);
    }
    // Recordings name the primary window 0: the platform's own window ids differ between runs and backends.
    const auto primary_window = [&]() -> std::uint32_t {
        const WindowPlatformState* state = world_->entity("primary_window").try_get<WindowPlatformState>();
        return state != nullptr ? state->id : 0u;
    };
    const ReplayFrame* replayed = nullptr;
    if (replay_ && frame_ < replay_->frames.size()) {
        replayed = &replay_->frames[frame_];
        steps = replayed->steps;
        // The MCP edits made before this frame while recording, through the same tools.
        if (!replayed->edits.empty()) {
            McpServer server(*this);
            for (const ReplayEdit& edit : replayed->edits) {
                const nlohmann::json response = server.handle(
                    {{"jsonrpc", "2.0"},
                     {"id", 1},
                     {"method", "tools/call"},
                     {"params", {{"name", edit.tool}, {"arguments", nlohmann::json::parse(edit.arguments)}}}});
                if (response.contains("error") || response.at("result").value("isError", false)) {
                    log::error("engine", Error{ErrorCode::replay_invalid,
                                               std::format("frame {}: the recorded edit '{}' failed: {}", frame_,
                                                           edit.tool, response.dump()),
                                               "Replay with the project and assets the recording was made with."});
                }
            }
        }
        for (PlatformEvent e : replayed->events) {
            if (e.window == 0) {
                e.window = primary_window();
            }
            platform_->inject(e);
        }
    }

    if (!project.headless && project.hot_reload) {
        const double now = clock::now_seconds();
        if (now - last_reload_poll_ >= 0.25) {
            last_reload_poll_ = now;
            static_cast<void>(hot_reload());
        }
    }

    ++frame_;
    world_->get_mut<Time>().frame = frame_;
    if (!config_.screenshot.empty() && frame_ == project.frames) {
        renderer_->request_screenshot(config_.screenshot);
    } else if (!config_.screenshot.empty() && frame_ < project.frames) {
        // VEACH_SCREENSHOT_FRAMES=n: the n - 1 frames before the last too, as PATH-1 .. PATH-(n-1) counted back from
        // it (frame-to-frame comparisons of one run: flicker, docs/guides/rendering.md); VEACH_SCREENSHOT_STEP=k: only
        // every k-th of them (a sequence over a long run: a landing).
        static const std::uint64_t extra = [] {
            const auto v = env("VEACH_SCREENSHOT_FRAMES");
            return v ? std::strtoull(v->c_str(), nullptr, 10) : 0ull;
        }();
        static const std::uint64_t step = [] {
            const auto v = env("VEACH_SCREENSHOT_STEP");
            return std::max<std::uint64_t>(v ? std::strtoull(v->c_str(), nullptr, 10) : 1ull, 1ull);
        }();
        const std::uint64_t back = project.frames - frame_;
        if (back + 1 <= extra && back % step == 0) {
            std::filesystem::path path = config_.screenshot;
            path.replace_filename(std::format("{}-{}{}", path.stem().string(), back, path.extension().string()));
            renderer_->request_screenshot(path);
        }
    }
    world_->frame_begin(static_cast<float>(frame_delta));

    run_phase(PhaseId::input, frame_delta);
    for (std::uint32_t i = 0; i < steps; ++i) {
        // A loading screen or a world being built holds the simulation (loading.hpp); a replay repeats its steps.
        if (replayed == nullptr && holds_.held()) {
            steps = i;
            break;
        }
        VEACH_ZONE("fixed step");
        run_phase(PhaseId::simulation, fixed_delta_seconds);
        run_phase(PhaseId::post_simulation, fixed_delta_seconds);
        run_phase(PhaseId::transform_propagation, fixed_delta_seconds);
        if (i == 0) {
            consume_relative_axes(*world_);  // mouse motion counts once, in the frame's first step
        }
        ++fixed_steps_;
        Time& time = world_->get_mut<Time>();
        time.fixed_step = fixed_steps_;
        time.elapsed = static_cast<double>(fixed_steps_) * fixed_delta_seconds;
        if (interpolate) {
            interpolation_.record_step(*world_, fixed_steps_);
        }
    }
    if (recorder_ || replayed != nullptr) {
        StateHash state = simulation_hash(*world_);
        if (recorder_) {
            std::vector<PlatformEvent> events = platform_->applied_events();
            for (PlatformEvent& e : events) {
                if (e.window == primary_window()) {
                    e.window = 0;
                }
            }
            recorder_->write({frame_, steps, std::move(events), state, std::move(pending_edits_)});
            pending_edits_.clear();
        }
        if (replayed != nullptr && state.total != replayed->state.total) {
            std::string component = "(none recorded)";
            for (const auto& [name, hash] : replayed->state.components) {
                if (const auto it = state.components.find(name); it == state.components.end() || it->second != hash) {
                    component = name;
                    break;
                }
            }
            for (const auto& [name, hash] : state.components) {
                if (component == "(none recorded)" && !replayed->state.components.contains(name)) {
                    component = name;
                }
            }
            log::error("engine", Error{ErrorCode::replay_diverged,
                                       std::format("the replay's simulation state differs from the recording at "
                                                   "frame {}, first in {}",
                                                   frame_, component),
                                       "Something in simulation is not a function of the seed, the script and "
                                       "the recorded input (wall clock, an unseeded random number, MCP edits)."});
            return false;
        }
    }
    run_phase(PhaseId::pre_extract, frame_delta);
    {
        // The moment this frame shows: the last step, or (blending) `alpha` of the way to it from the one before.
        const double alpha = interpolate ? std::clamp(fixed_.alpha(), 0.0, 1.0) : 1.0;
        const double elapsed = world_->get<Time>().elapsed - (1.0 - alpha) * fixed_delta_seconds;
        world_->set(RenderTime{
            .alpha = alpha, .elapsed = elapsed, .delta = std::max(elapsed - shown_elapsed_, 0.0), .frame = frame_});
        shown_elapsed_ = elapsed;
        if (interpolate) {
            VEACH_ZONE("interpolate poses");
            static_cast<void>(interpolation_.apply(*world_, alpha, settings));
        }
    }
    run_phase(PhaseId::extract, frame_delta);
    run_phase(PhaseId::render, frame_delta);
    if (interpolate) {
        interpolation_.restore(*world_);
    }
    if (project.rest) {
        world_->run_pipeline(0, static_cast<float>(frame_delta));  // Flecs builtins: REST, stats
    }

    world_->frame_end();
    VEACH_FRAME_MARK();
    frame_stats_.frame = frame_;
    frame_stats_.steps = steps;
    frame_stats_.wait_ms = renderer_ ? renderer_->last_wait_ms() : 0.0;
    frame_stats_.cpu_ms = (clock::now_seconds() - frame_start) * 1e3 - frame_stats_.wait_ms;
    frame_stats_.gpu_ms = device_ ? device_->last_frame_gpu_ms() : 0.0;

    if (!unpaced) {
        // At most one frame per fixed step without blending (more frames would repeat images); blending, one per
        // refresh of the display (or RenderInterpolation::max_fps). The OS oversleeps by up to a few milliseconds
        // (18.7 ms frames on an M5 Max, VCH-170), and every late frame feeds the step accumulator: sleep to 2 ms
        // before the frame is due, then yield until it is.
        const double next = last_frame_time_ + period;
        std::this_thread::sleep_for(std::chrono::duration<double>(std::max(0.0, next - 0.002 - clock::now_seconds())));
        while (clock::now_seconds() < next) {
            std::this_thread::yield();
        }
    }

    if (project.frames > 0 && frame_ >= project.frames) {
        return false;
    }
    if (interrupt_requested.load()) {
        log::info("engine", "interrupted (SIGINT)");
        return false;
    }
    return !world_->should_quit();
}

double Engine::frame_period(const RenderInterpolation& settings, bool interpolate) {
    if (!interpolate) {
        return fixed_delta_seconds;
    }
    // The display's refresh rate, asked again every second (the window may move to another display).
    const double now = clock::now_seconds();
    if (platform_ && now - refresh_checked_ >= 1.0) {
        refresh_checked_ = now;
        const WindowPlatformState* state = world_->entity("primary_window").try_get<WindowPlatformState>();
        refresh_hz_ = state != nullptr ? platform_->refresh_rate(state->id) : 0.0;
    }
    // One refresh, or 1 / max_fps; unknown: 60, as without blending.
    const double base = settings.max_fps > 0.0f ? 1.0 / std::max(static_cast<double>(settings.max_fps), 1.0)
                        : refresh_hz_ >= 30.0   ? 1.0 / refresh_hz_
                                                : fixed_delta_seconds;
    // A whole number of them, by what a frame costs (the GPU's time or the main thread's, the median of the last
    // pacing_window frames): an even 8.3 ms, or an even 16.7 ms, on a 120 Hz display, never frames alternating
    // between the two (VCH-194). Slower as soon as the cost passes the period; faster only with a tenth to spare,
    // and not before a hold that doubles each time a faster pace did not last (an orbit at 8.0 ms of GPU went back and
    // forth between 120 and 60 every few frames), from 2 s up to 32 s, back to 2 s after 10 s at one pace.
    pacing_costs_.at(pacing_next_++ % pacing_costs_.size()) = std::max(frame_stats_.gpu_ms, frame_stats_.cpu_ms);
    std::array<double, pacing_window> sorted = pacing_costs_;
    std::ranges::nth_element(sorted, sorted.begin() + pacing_window / 2);
    const double cost = sorted.at(pacing_window / 2) * 1e-3;
    const auto most = static_cast<std::uint32_t>(std::max(std::ceil(fixed_delta_seconds / base - 1e-6), 1.0));
    const std::uint32_t before = pacing_refreshes_;
    if (cost > static_cast<double>(pacing_refreshes_) * base * 0.97) {
        pacing_refreshes_ = static_cast<std::uint32_t>(std::ceil(cost / (base * 0.97)));
    } else if (pacing_refreshes_ > 1 && pacing_hold_ == 0 &&
               cost < static_cast<double>(pacing_refreshes_ - 1) * base * 0.9) {
        --pacing_refreshes_;
    }
    pacing_refreshes_ = std::clamp(pacing_refreshes_, 1u, most);
    if (pacing_refreshes_ > before) {
        pacing_hold_ = pacing_backoff_;  // slower: hold before trying faster again, longer each time
        pacing_backoff_ = std::min(pacing_backoff_ * 2, std::uint32_t{1920});
        pacing_steady_ = 0;
    } else if (pacing_refreshes_ < before || ++pacing_steady_ >= 600) {
        pacing_steady_ = pacing_refreshes_ < before ? 0 : pacing_steady_;
        if (pacing_steady_ >= 600) {
            pacing_backoff_ = 120;  // a pace that lasted: the next hold starts short
        }
    }
    pacing_hold_ = pacing_hold_ > 0 ? pacing_hold_ - 1 : 0;
    return base * static_cast<double>(pacing_refreshes_);
}

void Engine::write_frame_stats() {
    if (!frame_csv_checked_) {
        frame_csv_checked_ = true;
        if (const auto path = env("VEACH_FRAME_CSV"); path && !path->empty()) {
            frame_csv_ = std::make_unique<std::ofstream>(*path);
            if (!*frame_csv_) {
                log::warn("engine", "VEACH_FRAME_CSV: cannot write '{}'", *path);
                frame_csv_.reset();
            } else {
                *frame_csv_ << "frame,steps,frame_ms,cpu_ms,wait_ms,gpu_ms,scale,width,height,label\n";
            }
        }
    }
    if (frame_csv_) {
        // The primary view's render scale and output size (dynamic resolution, ADR 0130), 1 and 0 x 0 without one.
        const render::RenderScaleStatus scale =
            renderer_ ? renderer_->render_scale_status() : render::RenderScaleStatus{};
        *frame_csv_ << std::format("{},{},{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{},{},{}\n", frame_stats_.frame,
                                   frame_stats_.steps, frame_stats_.frame_ms, frame_stats_.cpu_ms, frame_stats_.wait_ms,
                                   frame_stats_.gpu_ms, scale.scale, scale.output_width, scale.output_height,
                                   frame_stats_.label);
    }
}

bool Engine::step(std::uint64_t count) {
    for (std::uint64_t i = 0; i < count; ++i) {
        if (!frame()) {
            return false;
        }
    }
    return true;
}

std::vector<ReloadResult> Engine::hot_reload(std::optional<std::string_view> path) {
    VEACH_ZONE("hot reload");
    if (path) {
        return {assets_->reload(*path)};
    }
    return assets_->reload_changed();
}

void Engine::render_frame() {
    VEACH_ZONE("render frame");
    world_->frame_begin(static_cast<float>(fixed_delta_seconds));
    run_phase(PhaseId::pre_extract, fixed_delta_seconds);
    run_phase(PhaseId::extract, fixed_delta_seconds);
    run_phase(PhaseId::render, fixed_delta_seconds);
    world_->frame_end();
}

void Engine::shutdown() {
    if (steps_.empty()) {
        return;
    }
    VEACH_ZONE("Engine::shutdown");
    frame_csv_.reset();  // VEACH_FRAME_CSV complete before anything slow
    if (started_) {
        run_phase(PhaseId::shutdown, 0.0);
        started_ = false;
        log::info("engine", "stopped after {} frame{} ({} fixed steps)", frame_, frame_ == 1 ? "" : "s", fixed_steps_);
    }
    // Every job finishes before anything it might read (assets, scripts, the world) is torn down.
    if (jobs_) {
        jobs_->wait_idle();
        log::debug("engine", "jobs drained");
    }
    while (!steps_.empty()) {
        Step step = std::move(steps_.back());
        steps_.pop_back();
        log::info("engine", "shutdown {}", step.name);
        step.teardown();
    }
    std::signal(SIGINT, SIG_DFL);
    if (config_.wait_for_profiler) {
        linger_for_profiler();
    }
}

int Engine::run() {
    if (config_.show_help) {
        std::fputs(usage(config_.app).c_str(), stdout);
        return 0;
    }
    if (auto initialized = init(); !initialized) {
        log::error("engine", initialized.error());
        shutdown();
        return 1;
    }
    if (!config_.write_types.empty()) {
        const std::string types = generate_luau_types(*world_);
        auto written = fs::write_file(config_.write_types, types);
        if (!written) {
            log::error("engine", written.error());
        } else {
            log::info("engine", "wrote Luau types to {}", config_.write_types.generic_string());
        }
        shutdown();
        return written ? 0 : 1;
    }
    if (auto started = start(); !started) {
        log::error("engine", started.error());
        shutdown();
        return 1;
    }
    if (config_.mcp) {
        McpServer server(*this);
        server.run(std::cin, std::cout);
    } else {
        while (frame()) {
        }
    }
    const std::uint64_t errors = errors_.load();
    shutdown();
    if (errors > 0) {
        std::fprintf(stdout, "%s: %llu error%s logged; exit code 1\n", config_.app.name.c_str(),
                     static_cast<unsigned long long>(errors), errors == 1 ? "" : "s");
        return 1;
    }
    return 0;
}

}  // namespace veach
