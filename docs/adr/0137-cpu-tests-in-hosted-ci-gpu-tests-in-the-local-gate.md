# 0137: CPU tests run in hosted CI on every branch; the local gate runs only the GPU tests

Date: 2026-11-30

## Status

Accepted. Supersedes the gate's test sets and push rules in [ADR 0034](0034-pre-push-gate-no-gpu-runner.md); its
decision against a self-hosted runner stands.

## Context

ADR 0034's gate ran every test, serially, on the developer's Mac before each push: the build, then about 470 CTest
tests including the end-to-end slice replays and the canonical terrain suites, so a gate took most of an hour.
Several agents now work in parallel on the owner's laptop, each with its own worktree and build, and each gate
loaded the whole machine.

Almost none of that work needs the Mac. Hosted macOS runners have no Metal 3 (their GPU is paravirtual), so only
the GPU tests need a real Apple GPU: the goldens and other lab renders, the MCP GPU tests, and about fifty unit tests
that take a `test::gpu_device()`. Everything else, CPU unit tests, lab runs on the null RHI, generated files,
luau-analyze, already ran on GitHub's runners. The repository is public, so standard hosted runners cost no
minutes; the limit is concurrency (about five macOS jobs at a time). Windows already runs every test, the DX12
goldens included, on WARP ([ADR 0033](0033-dx12-on-warp-in-ci.md)).

## Decision

- **GPU tests are labeled `gpu`.** CTest tests that render or need a Metal or DX12 device (every `veach_golden_test`,
  the same-image tests, the MCP GPU tests, the lab runs on `--rhi metal` or `--rhi dx12`) get the label through
  `veach_gpu_test()` in `tests/CMakeLists.txt`. Unit test cases that take a GPU device are in the doctest suite
  `gpu`: `TEST_CASE("..." * doctest::test_suite("gpu"))`; `tests/cmake/doctest_gpu_labels.cmake` runs after
  doctest's discovery and labels them. `check_repo.py` (rule 13) fails a test case that takes a device (directly
  or through a helper in its file) without the suite. `full` stays the label of the heavy tests (Bistro).
- **CI verifies the CPU, on every branch.** `ci.yml` runs on pushes to any branch, with one concurrency group per
  ref and `cancel-in-progress`. Every run: lint, a **macOS Debug job with every test not labeled `gpu`**
  (`ctest -LE gpu --parallel 3`: slice replays, canonical terrain suites and `full` CPU tests included), and
  Windows with every test (WARP, `VEACH_REQUIRE_GPU=1`). Runs on `main` and manual runs add ASan + UBSan and the
  leak check, also with `-LE gpu`; branches leave them out, because they hold the macOS runners longest. The
  docs-only skip stays: `tools/ci/code_changed.sh` compares with the last green commit on the branch, else on
  main, that HEAD contains. Only main saves the compiler cache; branches restore it. The LFS include list and its
  cache are unchanged; a branch restores main's LFS cache.
- **The local gate runs what CI cannot.** `tools/scripts/pre-push.sh` (run by `tools/push.sh` and by the
  `pre-push` hook) decides from the pushed commits (from the remote's commit, else the upstream, else
  `origin/main`):
  - only docs: hygiene and formatting;
  - nothing a GPU test sees: also an incremental build;
  - a path a GPU test sees (`GPU_PATHS` in the script: the renderer, the RHI, shaders, assets, materials and
    nature, the runtime's render setup, the space features that draw, the lab, goldens and their harness,
    imgdiff, the build): also the fast GPU set, `ctest -L gpu -LE full`, with `VEACH_REQUIRE_GPU=1`;
  - `engine/render/`, `engine/rhi/` or a `.slang` file: the full GPU set, `ctest -L gpu` (Bistro included).

  `VEACH_TESTS=gpu|full|all|none` (`tools/push.sh --gpu|--full|--all`) overrides it; `all` runs every test
  locally, the old gate. ctest runs with `-j 4` (`VEACH_GATE_JOBS`), then reruns what failed once, one at a time:
  with other agents building, GPU tests time out waiting for Metal's shader compiler (seven of 88 at a load
  average of 25, all passing alone). A test that fails alone fails the gate.
- **How work lands.** Agents push their own branch (`git push origin <branch>`) to get the CPU suite on CI, run
  their area's tests locally while working, and the GPU set only when they touch rendering. The dev lead merges a
  branch to `main` when its CI is green and the gate has passed on the merged result; `main`'s run adds the
  sanitizers and the leak check.

## Consequences

- A gate that touches no rendering is a build and two checks; a rendering gate runs the GPU tests (about 90 on
  macOS) in parallel instead of every test in series. The owner's laptop stops carrying the CPU suite.
- CPU failures surface on CI after the push instead of before it, and a branch is not proven until its CI run is
  green. Agents and the dev lead must watch the run (`gh run watch --interval 90`) before merging.
- An ASan, UBSan or leak regression on a branch is caught on `main` after the merge, not before. A branch can get
  those jobs with a manual run (`gh workflow run ci.yml --ref <branch>`).
- `GPU_PATHS` is a list to maintain: a new rendering area that is not under it would skip the GPU set. When in
  doubt, `tools/push.sh --gpu`.
- More pushes use more runner concurrency: about two macOS-heavy jobs per branch push. If queues grow, the next
  step is to run branches only on request.

## Alternatives considered

- **Keep the full local gate (ADR 0034):** every push proven before it leaves the machine, but an hour of the whole
  laptop per gate, times every agent.
- **A tag per test file instead of per test case:** simpler to write, but most GPU files also hold CPU cases that
  would then only run locally.
- **A single `unit-gpu` CTest entry running `veach-tests -ts=gpu`:** no discovery change, but one test with one
  timeout, no parallelism, and the CPU listing would still need the suite excluded.
- **Sanitizers on every branch:** catches more before merging, but triples the macOS jobs per push against a
  concurrency of five.
