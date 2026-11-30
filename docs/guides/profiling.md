# Profiling with Tracy

Veach is instrumented with [Tracy](https://github.com/wolfpld/tracy) v0.15.0 from day one
([ADR 0014](../adr/0014-profiling-tracy.md)). Performance claims in commits and PRs must cite numbers from a capture —
not estimates.

## Build

```sh
cmake --preset profile && cmake --build --preset profile    # RelWithDebInfo + VEACH_TRACY=ON
```

Without `VEACH_TRACY` the macros in `<veach/core/profile.hpp>` compile to nothing.
The client is built with `TRACY_ONLY_LOCALHOST` and `TRACY_NO_BROADCAST`, so it only accepts
connections from the same machine.

## Zones

| Zone | Where |
|---|---|
| `Engine::init`, `init step` (text: step name) | each init step |
| `Engine::start`, `Engine::shutdown` | startup script + Startup phase; teardown |
| `frame` (plus a frame mark per frame) | one main-loop iteration |
| `fixed step` | one 1/60 s simulation step |
| `phase` (text: phase name) | each phase run |
| `PollPlatform`, `SyncWindows` | platform systems in `Input` |
| `script.execute`, `script.system` (text: script / system name) | Luau top level; each script system run |
| `AssetServer::load` | asset loads |
| `Renderer::extract`, `extractor` (text: name), `Renderer::render` | extraction and render |

Add zones with `VEACH_ZONE("literal")`, or `VEACH_ZONE_TEXT("literal", text, size)` for a runtime label.

## Headless capture (agents, CI)

1. Build the command-line tools from the **same Tracy version** (the network protocol must match).
   After configuring the `profile` preset the source is in the CPM cache:

   ```sh
   TRACY=$(ls -d .cpm-cache/tracy/*/ | head -1)
   cmake -S "$TRACY/capture"   -B build/tracy-capture   -DCMAKE_BUILD_TYPE=Release && cmake --build build/tracy-capture
   cmake -S "$TRACY/csvexport" -B build/tracy-csvexport -DCMAKE_BUILD_TYPE=Release && cmake --build build/tracy-csvexport
   ```

   (`brew install tracy` also works, but only if it installs v0.15.0.)

2. Start the app with `--wait-for-profiler`, **then** the capture. The app blocks in init (up to 30 s)
   until a capture connects, so short `--frames` runs are recorded from the first zone. At exit it lingers
   500 ms so the capture can fetch zone names. Without that, every name in the CSV is `???`.
   (`TRACY_NO_EXIT=1` did not keep the client alive in our tests on macOS, and `tracy-capture` only connects
   to a client that is already listening. That is why the order matters.)

   ```sh
   build/profile/apps/lab/veach-lab --headless --frames 600 --wait-for-profiler &
   sleep 1
   build/tracy-capture/tracy-capture -o trace.tracy -f      # -f overwrites; exits when the app disconnects
   wait
   ```

   `tracy-capture` options (from its usage text): `-o output.tracy [-a address] [-p port] [-f] [-s seconds] [-m memlimit]`.
   It connects to `127.0.0.1:8086` by default.

   Verified on 2026-11-24 (Apple M5 Max, `profile` preset, 600 headless frames of the lab): `frame` mean
   ≈ 4.4 µs, `fixed step` ≈ 1.8 µs, `script.system` (the hello-world Greet system) ≈ 0.84 µs per run.
   `Engine::init` includes the time spent waiting for the capture to connect.

3. Export to CSV and read it as text:

   ```sh
   build/tracy-csvexport/tracy-csvexport trace.tracy > zones.csv           # one row per zone
   build/tracy-csvexport/tracy-csvexport -f phase trace.tracy              # only zones whose name contains "phase"
   build/tracy-csvexport/tracy-csvexport -u -f script.system trace.tracy   # every individual zone event
   build/tracy-csvexport/tracy-csvexport -F trace.tracy                    # frame statistics
   ```

## Reading the CSV

Default (aggregated) columns:

| Column | Meaning |
|---|---|
| `name`, `src_file`, `src_line` | zone and where it is declared |
| `total_ns` | total time in the zone over the capture |
| `total_perc` | share of the capture's total time |
| `counts` | number of zone events |
| `mean_ns`, `min_ns`, `max_ns`, `std_ns` | per-event statistics |

`-t[=P]` adds `percentile_ns` and `truncated_mean_ns`; `-e` reports self times (children excluded).
With `-u` the columns are `name, src_file, src_line, ns_since_start, exec_time_ns, thread, value`.

Example: per-frame cost of the simulation is the `mean_ns` of the `fixed step` row;
a script system's cost is the `script.system` row (use `-u` to see each run).
Compare like with like: same preset (`profile`), same `--frames`, same machine, and quote the
command you ran next to the numbers.

## GPU time

Tracy records CPU zones only. GPU time comes from the render graph, which times every pass with GPU timestamps:
over MCP, `gpu_timings` returns the last completed frame's time per pass, in execution order, and the device's
frame time ([mcp-server](../specs/mcp-server/spec.md)). Measure in a release or `profile` build on a real GPU; the
null RHI reports why it has no timings.

For a number to compare, let the engine take the median itself: `VEACH_GPU_TIMINGS=samples[,warmup]` (warmup
defaults to 120 frames) makes the renderer log one `gpu_timings {"frames", "total_ms", "passes": {...}, "means": {...}}` line with
the median GPU ms of every pass over `samples` frames after frame `warmup`, while frames run back to back, and its mean
(a pass drawn every few frames, a cached shadow cascade, has a median of 0: its mean is its share of a frame). Reading
`gpu_timings` over MCP between single steps leaves the GPU idle, and an Apple GPU left idle clocks down: every pass,
even untouched ones, then looks two to three times slower. The same holds when the CPU is the bottleneck, so compare
builds at the same CPU cost per frame, or say what each one's was. `docs/research/gpu-driven/scripts/timings.py`
drives a run this way, and resizes the window over MCP first.

For a pass's worst frames, which medians and means hide (a cascade redrawn every few frames), `VEACH_GPU_PASS_CSV=path`
writes every completed frame's passes, one `frame,pass,gpu_ms` row each.

## Frame times per frame (VEACH_FRAME_CSV)

Every app writes one row per frame to a CSV when `VEACH_FRAME_CSV=path` is set: `frame, steps, frame_ms, cpu_ms,
wait_ms, gpu_ms, scale, width, height, label`. `frame_ms` is wall clock from one frame's start to the next (pacing and waits included);
`cpu_ms` is the main thread's work (the frame minus the time `Renderer::render` spent blocked on the GPU for a free
frame slot or the next drawable, `wait_ms`, and minus pacing); `gpu_ms` is the GPU's time for the last completed
frame; `scale` is the primary view's render scale (dynamic resolution, ADR 0130) and `width` x `height` its output's;
`label` is whatever the app put in the `FrameStats` service's `label` this frame. Windowed frames blend between
fixed steps and are paced to a whole number of the display's refreshes (ADR 0139): on a 120 Hz display `steps`
alternates 0 and 1 at 120 fps, and `frame_ms` is an even 8.3 or 16.7. The same numbers are the
`FrameStats` service (`services(world).find<veach::FrameStats>()`), the last finished frame's, for a HUD.

The slice's benchmark (VCH-170, [findings](../research/spikes/perf/README.md)) uses it: `VEACH_SLICE_BENCH=flight`
flies a scripted session from the ground start (sit, take off, fly low and fast, climb to orbit, coast, warp to
1,000x and 10,000x, descend, land, warp on the ground) and labels each part; `tools/scripts/slice_bench.py` runs it
and the bookmarks through `bench.sh` and prints avg / p99 / max per part:

```sh
tools/scripts/slice_bench.py                                  # headless, build/release, every scene
tools/scripts/slice_bench.py --window --scenes flight,coast   # windowed (2560x1440, paced by the display)
tools/scripts/slice_bench.py --report --out build/slice-bench # summarize CSVs again
```

## Time to playable (loading screens)

A loading screen ([spec](../specs/loading-screen/spec.md)) logs what it waits for every 2 s and `ready in <s>` when it
is done. `VEACH_LOADING_QUIT=n` quits once the nth loading screen has faded out, and `VEACH_LOADING_SHOTS=dir` writes
the screen 2 s in (`loading-<n>.png`) and the first frame after it (`ready-<n>.png`): together, one windowed run per
bookmark measures its time to playable and shows what the player sees then. `VEACH_TERRAIN_TRACE=1` logs every
terrain body's streaming numbers twice a second (target, drawn, missing and deferred chunks, the classification
prefetch, the CPU time spent sampling and meshing). The cold start of a bookmark is the same run with
`apps/slice/.veach/cache` removed. Findings: [loading](../research/spikes/loading/README.md).
