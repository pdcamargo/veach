#!/bin/sh
# The local gate before a push (AGENTS.md, ADR 0137). GitHub-hosted CI runs every CPU test on every branch; the one
# thing it cannot do is a real Apple GPU, so this gate does that and little else: an incremental build, the tests
# labeled `gpu` on this Mac's GPU (VEACH_REQUIRE_GPU=1, so a skip fails), repo hygiene and formatting.
# tools/push.sh runs it and then pushes; it is also the git pre-push hook (git config core.hooksPath tools/githooks).
#
#   VEACH_TESTS=auto  (default) by what the pushed commits change, from VEACH_GATE_BASE (the hook sets it; otherwise
#                     the branch's upstream, else origin/main) to HEAD:
#                       only docs                  hygiene and formatting, no build
#                       nothing in GPU_PATHS       build, hygiene, formatting
#                       GPU_PATHS                  ... and the fast GPU set
#                       FULL_GPU_PATHS             ... and the full GPU set
#   VEACH_TESTS=gpu   the fast GPU set: ctest -L gpu -LE full
#   VEACH_TESTS=full  the full GPU set, with the heavy tests labeled `full` (Bistro): ctest -L gpu
#   VEACH_TESTS=all   every test, CPU ones included (what CI runs, plus the real GPU): ctest
#   VEACH_TESTS=none  build, hygiene, formatting
#
# VEACH_GATE_JOBS sets ctest's parallelism (default 4: the machine is shared). Another preset with
# VEACH_PREPUSH_PRESET=asan; skip the GPU requirement with VEACH_REQUIRE_GPU=0.
set -eu
cd "$(git rev-parse --show-toplevel)"
preset="${VEACH_PREPUSH_PRESET:-debug}"
jobs="${VEACH_GATE_JOBS:-4}"
tests="${VEACH_TESTS:-auto}"

# What a GPU test can see: the renderer, the GPU layer and their shaders, what feeds them (assets, materials, the
# runtime's render setup, the features that draw), the lab that renders every golden, the goldens and their harness,
# image comparison, and the build (a Slang or metal-cpp bump). A changed test file with GPU test cases counts too.
GPU_PATHS='^(engine/(render|rhi|asset|nature|water)/|engine/runtime/(src|include/veach/runtime)/(engine|config|mcp_server|ocean|particles|nature|scatter|loading|terrain[a-z_]*)\.|space/(src|include/veach/space)/(clouds|backdrop|ocean)|apps/lab/|tests/(golden|shaders|mcp|support|cmake)/|tests/CMakeLists\.txt$|tools/veach-cli/src/imgdiff|cmake/|CMakeLists\.txt$|CMakePresets\.json$)|\.slang$'
# The renderer itself: also the heavy GPU tests (Bistro).
FULL_GPU_PATHS='^engine/(render|rhi)/|\.slang$'
DOCS='^docs/|\.md$|^LICENSE'

if [ "$(uname -s)" = "Darwin" ]; then
    export VEACH_REQUIRE_GPU="${VEACH_REQUIRE_GPU:-1}"
fi

build=1
if [ "$tests" = "auto" ]; then
    base="${VEACH_GATE_BASE:-}"
    if [ -z "$base" ]; then
        base=$(git rev-parse --verify -q '@{u}' 2>/dev/null || git merge-base HEAD origin/main 2>/dev/null || true)
    fi
    if [ -z "$base" ] || ! changed=$(git diff --name-only "$base" HEAD 2>/dev/null); then
        echo "pre-push: no base to compare with: the fast GPU set"
        tests=gpu
    else
        gpu_tests=$(printf '%s\n' "$changed" | grep -E '^tests/.*\.cpp$' | while read -r f; do
            [ -f "$f" ] && grep -l 'doctest::test_suite("gpu")' "$f" || true
        done)
        if printf '%s\n' "$changed" | grep -qE "$FULL_GPU_PATHS"; then
            tests=full
        elif [ -n "$gpu_tests" ] || printf '%s\n' "$changed" | grep -qE "$GPU_PATHS"; then
            tests=gpu
        else
            tests=none
            if ! printf '%s\n' "$changed" | grep -qvE "$DOCS"; then
                build=0
            fi
        fi
        echo "pre-push: $(printf '%s\n' "$changed" | grep -c .) files changed since $(git rev-parse --short "$base")"
    fi
fi

# ctest in parallel, then what failed once more, one at a time: on a machine other builds load, a GPU test can time
# out waiting for Metal's shader compiler. What fails alone too fails the gate.
run_tests() {
    if ctest --preset "$preset" -j "$jobs" "$@"; then
        return 0
    fi
    echo "pre-push: retrying the failed tests one at a time ($(uptime | sed 's/.*load/load/'))"
    ctest --preset "$preset" --rerun-failed
}

if [ "$build" = 1 ]; then
    echo "pre-push: build ($preset)"
    cmake --preset "$preset" >/dev/null
    cmake --build --preset "$preset"
fi
case "$tests" in
    none) echo "pre-push: no tests (nothing a GPU test sees changed; CI runs the CPU tests)" ;;
    gpu)
        echo "pre-push: fast GPU tests (VEACH_REQUIRE_GPU=${VEACH_REQUIRE_GPU:-0})"
        run_tests -L gpu -LE full
        ;;
    full)
        echo "pre-push: full GPU tests (VEACH_REQUIRE_GPU=${VEACH_REQUIRE_GPU:-0})"
        run_tests -L gpu
        ;;
    all)
        echo "pre-push: every test (VEACH_REQUIRE_GPU=${VEACH_REQUIRE_GPU:-0})"
        run_tests
        ;;
    *)
        echo "pre-push: VEACH_TESTS must be auto, gpu, full, all or none (got '$tests')" >&2
        exit 2
        ;;
esac
echo "pre-push: hygiene"
python3 tools/scripts/check_repo.py
echo "pre-push: formatting"
format=clang-format
command -v "$format" >/dev/null 2>&1 || format=/opt/homebrew/opt/llvm/bin/clang-format
git ls-files '*.cpp' '*.hpp' '*.h' '*.mm' '*.inl' | xargs "$format" --dry-run --Werror
echo "pre-push: ok"
